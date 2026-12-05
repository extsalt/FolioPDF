#include "core/PdfEngine.hpp"
#include "core/SimdKernels.hpp"

#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdfview.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace folio {

namespace {

// PDFium's internal globals / Skia / font cache are safest behind a lightweight engine mutex.
std::mutex& pdfiumMutex() {
    static std::mutex mtx;
    return mtx;
}

bool g_pdfiumInitialized = false;

std::string utf16LeToUtf8(const unsigned short* buf, int maxUnits = -1) {
    if (!buf) return {};
    int len = 0;
    if (maxUnits < 0) {
        while (buf[len] != 0) ++len;
    } else {
        while (len < maxUnits && buf[len] != 0) ++len;
    }
    if (len == 0) return {};
    return QString::fromUtf16(reinterpret_cast<const char16_t*>(buf), len).trimmed().toStdString();
}

std::string readMetaTag(FPDF_DOCUMENT doc, const char* tag) {
    unsigned long bytes = FPDF_GetMetaText(doc, tag, nullptr, 0);
    if (bytes <= 2) return {};
    std::vector<unsigned short> buf(bytes / sizeof(unsigned short) + 1, 0);
    FPDF_GetMetaText(doc, tag, buf.data(), bytes);
    return utf16LeToUtf8(buf.data(), static_cast<int>(buf.size()));
}

QImage renderPageLocked(FPDF_DOCUMENT doc, int pageIndex, int widthPx, int heightPx, int rotation, bool darkInvert) {
    if (!doc || widthPx <= 0 || heightPx <= 0) return {};
    FPDF_PAGE page = FPDF_LoadPage(doc, pageIndex);
    if (!page) return {};

    QImage img(widthPx, heightPx, QImage::Format_ARGB32);
    if (img.isNull()) {
        FPDF_ClosePage(page);
        return {};
    }

    // Wrap QImage buffer directly via FPDFBitmap_CreateEx (zero extra pixel copy!)
    FPDF_BITMAP bmp = FPDFBitmap_CreateEx(
        widthPx,
        heightPx,
        FPDFBitmap_BGRA,
        img.bits(),
        static_cast<int>(img.bytesPerLine()));

    if (!bmp) {
        FPDF_ClosePage(page);
        return {};
    }

    FPDFBitmap_FillRect(bmp, 0, 0, widthPx, heightPx, 0xFFFFFFFF);
    FPDF_RenderPageBitmap(bmp, page, 0, 0, widthPx, heightPx, rotation & 3, FPDF_ANNOT | FPDF_LCD_TEXT);
    FPDFBitmap_Destroy(bmp);
    FPDF_ClosePage(page);

    if (darkInvert) {
        simd::invertBgraPage(img.bits(), static_cast<size_t>(img.sizeInBytes()));
    }
    return img;
}

void collectBookmarksLocked(FPDF_DOCUMENT doc, FPDF_BOOKMARK parent, std::vector<PdfBookmarkItem>& out, int depth) {
    if (depth > 12) return;
    FPDF_BOOKMARK bm = FPDFBookmark_GetFirstChild(doc, parent);
    int guard = 0;
    while (bm && guard++ < 2000) {
        PdfBookmarkItem item;
        unsigned long bytes = FPDFBookmark_GetTitle(bm, nullptr, 0);
        if (bytes > 2) {
            std::vector<unsigned short> buf(bytes / 2 + 1, 0);
            FPDFBookmark_GetTitle(bm, buf.data(), bytes);
            item.title = QString::fromUtf16(reinterpret_cast<const char16_t*>(buf.data()));
        }
        FPDF_DEST dest = FPDFBookmark_GetDest(doc, bm);
        if (!dest) {
            FPDF_ACTION act = FPDFBookmark_GetAction(bm);
            if (act) dest = FPDFAction_GetDest(doc, act);
        }
        if (dest) {
            item.pageIndex = FPDFDest_GetDestPageIndex(doc, dest);
        }
        collectBookmarksLocked(doc, bm, item.children, depth + 1);
        out.push_back(std::move(item));
        bm = FPDFBookmark_GetNextSibling(doc, bm);
    }
}

} // namespace

void PdfEngine::initialize() {
    std::lock_guard lock(pdfiumMutex());
    if (g_pdfiumInitialized) return;
    FPDF_LIBRARY_CONFIG cfg{};
    cfg.version = 2;
    cfg.m_pUserFontPaths = nullptr;
    cfg.m_pIsolate = nullptr;
    cfg.m_v8EmbedderSlot = 0;
    FPDF_InitLibraryWithConfig(&cfg);
    g_pdfiumInitialized = true;
}

void PdfEngine::shutdown() {
    std::lock_guard lock(pdfiumMutex());
    if (!g_pdfiumInitialized) return;
    FPDF_DestroyLibrary();
    g_pdfiumInitialized = false;
}

PdfExtractResult PdfEngine::inspectAndExtract(const std::string& path,
                                              int thumbWidthPx,
                                              int maxTextPages,
                                              size_t maxTextBytes) {
    PdfExtractResult res;
    std::lock_guard lock(pdfiumMutex());
    if (!g_pdfiumInitialized) return res;

    FPDF_DOCUMENT doc = FPDF_LoadDocument(path.c_str(), nullptr);
    if (!doc) return res;

    res.ok = true;
    res.pageCount = FPDF_GetPageCount(doc);
    res.title     = readMetaTag(doc, "Title");
    res.author    = readMetaTag(doc, "Author");
    res.subject   = readMetaTag(doc, "Subject");
    res.keywords  = readMetaTag(doc, "Keywords");
    res.creator   = readMetaTag(doc, "Creator");

    if (res.pageCount > 0) {
        double pw = 595.0, ph = 842.0;
        if (FPDF_GetPageSizeByIndex(doc, 0, &pw, &ph) && ph > 1.0 && pw > 1.0) {
            res.aspectRatio = std::clamp(static_cast<float>(pw / ph), 0.35f, 2.5f);
        }
        if (thumbWidthPx > 0) {
            const int thumbH = std::max(32, static_cast<int>(std::lround(thumbWidthPx / res.aspectRatio)));
            res.thumbnail = renderPageLocked(doc, 0, thumbWidthPx, thumbH, 0, false);
        }

        const int pagesToScan = std::min(res.pageCount, maxTextPages);
        res.bodyText.reserve(std::min<size_t>(maxTextBytes, 65536));
        for (int p = 0; p < pagesToScan && res.bodyText.size() < maxTextBytes; ++p) {
            FPDF_PAGE page = FPDF_LoadPage(doc, p);
            if (!page) continue;
            FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
            if (tp) {
                const int chars = FPDFText_CountChars(tp);
                if (chars > 0) {
                    const int capped = std::min(chars, 16384);
                    std::vector<unsigned short> buf(static_cast<size_t>(capped) + 1, 0);
                    int got = FPDFText_GetText(tp, 0, capped, buf.data());
                    if (got > 1) {
                        std::string utf8 = QString::fromUtf16(reinterpret_cast<const char16_t*>(buf.data()), got - 1).toStdString();
                        if (!utf8.empty()) {
                            if (!res.bodyText.empty()) res.bodyText.push_back('\n');
                            const size_t avail = maxTextBytes - res.bodyText.size();
                            if (utf8.size() > avail) utf8.resize(avail);
                            res.bodyText.append(utf8);
                        }
                    }
                }
                FPDFText_ClosePage(tp);
            }
            FPDF_ClosePage(page);
        }
    }

    FPDF_CloseDocument(doc);
    return res;
}

QImage PdfEngine::renderPageThumbnail(const std::string& path, int pageIndex, int targetWidthPx) {
    std::lock_guard lock(pdfiumMutex());
    if (!g_pdfiumInitialized) return {};
    FPDF_DOCUMENT doc = FPDF_LoadDocument(path.c_str(), nullptr);
    if (!doc) return {};
    const int count = FPDF_GetPageCount(doc);
    QImage out;
    if (pageIndex >= 0 && pageIndex < count) {
        double pw = 595.0, ph = 842.0;
        FPDF_GetPageSizeByIndex(doc, pageIndex, &pw, &ph);
        const double ratio = (ph > 1.0 && pw > 1.0) ? (pw / ph) : 0.707;
        const int h = std::max(32, static_cast<int>(std::lround(targetWidthPx / ratio)));
        out = renderPageLocked(doc, pageIndex, targetWidthPx, h, 0, false);
    }
    FPDF_CloseDocument(doc);
    return out;
}

// ============================================================================
// PdfReaderDocument
// ============================================================================

struct PdfReaderDocument::Impl {
    FPDF_DOCUMENT doc = nullptr;
    int pages = 0;
};

PdfReaderDocument::PdfReaderDocument() : m_impl(std::make_unique<Impl>()) {}

PdfReaderDocument::~PdfReaderDocument() {
    close();
}

bool PdfReaderDocument::open(const std::string& path, const std::string& password) {
    close();
    std::lock_guard lock(pdfiumMutex());
    if (!g_pdfiumInitialized) return false;
    m_impl->doc = FPDF_LoadDocument(path.c_str(), password.empty() ? nullptr : password.c_str());
    if (!m_impl->doc) return false;
    m_impl->pages = FPDF_GetPageCount(m_impl->doc);
    return true;
}

void PdfReaderDocument::close() {
    std::lock_guard lock(pdfiumMutex());
    if (m_impl && m_impl->doc) {
        FPDF_CloseDocument(m_impl->doc);
        m_impl->doc = nullptr;
        m_impl->pages = 0;
    }
}

bool PdfReaderDocument::isOpen() const noexcept {
    return m_impl && m_impl->doc != nullptr;
}

int PdfReaderDocument::pageCount() const noexcept {
    return m_impl ? m_impl->pages : 0;
}

QSizeF PdfReaderDocument::pageSizePoints(int pageIndex) const {
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc || pageIndex < 0 || pageIndex >= m_impl->pages) return {595.0, 842.0};
    double w = 595.0, h = 842.0;
    FPDF_GetPageSizeByIndex(m_impl->doc, pageIndex, &w, &h);
    return {w, h};
}

QImage PdfReaderDocument::renderPage(int pageIndex, int widthPx, int heightPx, int rotationQuarterTurns, bool darkInvert) {
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc || pageIndex < 0 || pageIndex >= m_impl->pages) return {};
    return renderPageLocked(m_impl->doc, pageIndex, widthPx, heightPx, rotationQuarterTurns, darkInvert);
}

std::vector<PdfBookmarkItem> PdfReaderDocument::bookmarks() {
    std::vector<PdfBookmarkItem> items;
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc) return items;
    collectBookmarksLocked(m_impl->doc, nullptr, items, 0);
    return items;
}

QString PdfReaderDocument::pageText(int pageIndex) {
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc || pageIndex < 0 || pageIndex >= m_impl->pages) return {};
    FPDF_PAGE page = FPDF_LoadPage(m_impl->doc, pageIndex);
    if (!page) return {};
    QString out;
    FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
    if (tp) {
        int chars = FPDFText_CountChars(tp);
        if (chars > 0) {
            std::vector<unsigned short> buf(static_cast<size_t>(chars) + 1, 0);
            int got = FPDFText_GetText(tp, 0, chars, buf.data());
            if (got > 1) {
                out = QString::fromUtf16(reinterpret_cast<const char16_t*>(buf.data()), got - 1);
            }
        }
        FPDFText_ClosePage(tp);
    }
    FPDF_ClosePage(page);
    return out;
}

QString PdfReaderDocument::textInNormalizedRect(int pageIndex, const QRectF& normRect, int rotationQuarterTurns) {
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc || pageIndex < 0 || pageIndex >= m_impl->pages) return {};
    FPDF_PAGE page = FPDF_LoadPage(m_impl->doc, pageIndex);
    if (!page) return {};
    QString out;
    FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
    if (tp) {
        constexpr int REF = 10000;
        double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        FPDF_DeviceToPage(page, 0, 0, REF, REF, rotationQuarterTurns & 3,
                          static_cast<int>(normRect.left() * REF),
                          static_cast<int>(normRect.top() * REF), &x1, &y1);
        FPDF_DeviceToPage(page, 0, 0, REF, REF, rotationQuarterTurns & 3,
                          static_cast<int>(normRect.right() * REF),
                          static_cast<int>(normRect.bottom() * REF), &x2, &y2);
        const double left = std::min(x1, x2);
        const double right = std::max(x1, x2);
        const double bottom = std::min(y1, y2);
        const double top = std::max(y1, y2);
        int needed = FPDFText_GetBoundedText(tp, left, top, right, bottom, nullptr, 0);
        if (needed > 0) {
            std::vector<unsigned short> buf(static_cast<size_t>(needed) + 1, 0);
            int copied = FPDFText_GetBoundedText(tp, left, top, right, bottom, buf.data(), needed + 1);
            if (copied > 0) {
                out = QString::fromUtf16(reinterpret_cast<const char16_t*>(buf.data())).trimmed();
            }
        }
        FPDFText_ClosePage(tp);
    }
    FPDF_ClosePage(page);
    return out;
}

std::vector<QRectF> PdfReaderDocument::findOnPage(int pageIndex, const QString& query, bool matchCase, int rotationQuarterTurns) {
    std::vector<QRectF> rects;
    if (query.isEmpty()) return rects;
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc || pageIndex < 0 || pageIndex >= m_impl->pages) return rects;

    FPDF_PAGE page = FPDF_LoadPage(m_impl->doc, pageIndex);
    if (!page) return rects;
    FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
    if (tp) {
        const auto* u16 = reinterpret_cast<FPDF_WIDESTRING>(query.utf16());
        const unsigned long flags = matchCase ? FPDF_MATCHCASE : 0;
        FPDF_SCHHANDLE sch = FPDFText_FindStart(tp, u16, flags, 0);
        if (sch) {
            constexpr int REF = 10000;
            while (FPDFText_FindNext(sch)) {
                int idx = FPDFText_GetSchResultIndex(sch);
                int cnt = FPDFText_GetSchCount(sch);
                int rCount = FPDFText_CountRects(tp, idx, cnt);
                for (int r = 0; r < rCount; ++r) {
                    double l = 0, t = 0, ri = 0, b = 0;
                    if (FPDFText_GetRect(tp, r, &l, &t, &ri, &b)) {
                        int dx1 = 0, dy1 = 0, dx2 = 0, dy2 = 0;
                        FPDF_PageToDevice(page, 0, 0, REF, REF, rotationQuarterTurns & 3, l, t, &dx1, &dy1);
                        FPDF_PageToDevice(page, 0, 0, REF, REF, rotationQuarterTurns & 3, ri, b, &dx2, &dy2);
                        const double rx1 = std::min(dx1, dx2) / static_cast<double>(REF);
                        const double ry1 = std::min(dy1, dy2) / static_cast<double>(REF);
                        const double rx2 = std::max(dx1, dx2) / static_cast<double>(REF);
                        const double ry2 = std::max(dy1, dy2) / static_cast<double>(REF);
                        rects.emplace_back(rx1, ry1, rx2 - rx1, ry2 - ry1);
                    }
                }
            }
            FPDFText_FindClose(sch);
        }
        FPDFText_ClosePage(tp);
    }
    FPDF_ClosePage(page);
    return rects;
}

std::vector<int> PdfReaderDocument::findPagesContaining(const QString& query, bool matchCase) {
    std::vector<int> pages;
    if (query.isEmpty()) return pages;
    std::lock_guard lock(pdfiumMutex());
    if (!m_impl || !m_impl->doc) return pages;

    const auto* u16 = reinterpret_cast<FPDF_WIDESTRING>(query.utf16());
    const unsigned long flags = matchCase ? FPDF_MATCHCASE : 0;

    for (int p = 0; p < m_impl->pages; ++p) {
        FPDF_PAGE page = FPDF_LoadPage(m_impl->doc, p);
        if (!page) continue;
        FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
        if (tp) {
            FPDF_SCHHANDLE sch = FPDFText_FindStart(tp, u16, flags, 0);
            if (sch) {
                if (FPDFText_FindNext(sch)) pages.push_back(p);
                FPDFText_FindClose(sch);
            }
            FPDFText_ClosePage(tp);
        }
        FPDF_ClosePage(page);
    }
    return pages;
}

} // namespace folio
