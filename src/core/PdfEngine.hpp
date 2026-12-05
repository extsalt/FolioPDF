#pragma once

#include <QImage>
#include <QRectF>
#include <QString>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace folio {

struct PdfExtractResult {
    bool        ok          = false;
    int32_t     pageCount   = 0;
    float       aspectRatio = 0.707f;
    std::string title;
    std::string author;
    std::string subject;
    std::string keywords;
    std::string creator;
    std::string bodyText;
    QImage      thumbnail;
};

struct PdfBookmarkItem {
    QString title;
    int     pageIndex = -1;
    std::vector<PdfBookmarkItem> children;
};

struct PdfPageSearchHit {
    int pageIndex = 0;
    std::vector<QRectF> normalizedRects; // [0..1] in top-left page coords
};

/// Global PDFium lifecycle + stateless extraction helpers.
class PdfEngine {
public:
    static void initialize();
    static void shutdown();

    /// Extracts metadata, text (up to maxPages / maxBytes), and cover thumbnail in one pass.
    static PdfExtractResult inspectAndExtract(const std::string& path,
                                              int thumbWidthPx = 280,
                                              int maxTextPages = 40,
                                              size_t maxTextBytes = 196608);

    /// Renders a single page thumbnail quickly (e.g. for on-demand Quick Look or cache miss).
    static QImage renderPageThumbnail(const std::string& path, int pageIndex, int targetWidthPx);
};

/// Persistent document handle for the interactive PDF Reader tab.
class PdfReaderDocument {
public:
    PdfReaderDocument();
    ~PdfReaderDocument();

    PdfReaderDocument(const PdfReaderDocument&) = delete;
    PdfReaderDocument& operator=(const PdfReaderDocument&) = delete;

    bool open(const std::string& path, const std::string& password = "");
    void close();

    bool isOpen() const noexcept;
    int  pageCount() const noexcept;
    QSizeF pageSizePoints(int pageIndex) const;

    /// Renders `pageIndex` into a BGRA/ARGB32 QImage at `widthPx x heightPx`.
    QImage renderPage(int pageIndex, int widthPx, int heightPx, int rotationQuarterTurns = 0, bool darkInvert = false);

    /// Extracts document outline (bookmarks) tree.
    std::vector<PdfBookmarkItem> bookmarks();

    /// Extracts plain UTF-8 text of a page.
    QString pageText(int pageIndex);

    /// Extracts text inside a normalized [0..1] selection rectangle on a page.
    QString textInNormalizedRect(int pageIndex, const QRectF& normRect, int rotationQuarterTurns = 0);

    /// Finds all occurrences of `query` on `pageIndex` and returns normalized [0..1] rects.
    std::vector<QRectF> findOnPage(int pageIndex, const QString& query, bool matchCase = false, int rotationQuarterTurns = 0);

    /// Finds pages containing `query` across the entire document.
    std::vector<int> findPagesContaining(const QString& query, bool matchCase = false);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace folio
