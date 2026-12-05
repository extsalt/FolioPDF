#include "core/DatabaseStore.hpp"
#include "core/FileScanner.hpp"
#include "core/PdfEngine.hpp"
#include "core/QueryParser.hpp"
#include "core/SearchEngine.hpp"
#include "core/SimdKernels.hpp"
#include "ui/MainWindow.hpp"

#include <QApplication>
#include <QDir>
#include <QMenuBar>
#include <QPainter>
#include <QPdfWriter>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <cassert>
#include <chrono>
#include <iostream>
#include <vector>

using namespace folio;

namespace {

void createSamplePdf(const QString& path, const QString& title, const QString& body) {
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setTitle(title);
    writer.setCreator("FolioPDF Test");
    QPainter painter(&writer);
    QFont f("Arial", 14);
    painter.setFont(f);
    painter.drawText(QRect(80, 80, 1200, 400), Qt::TextWordWrap, body);
    painter.end();
}

void testSimdKernels() {
    auto cpu = simd::cpuFeatures();
    std::cout << "[SIMD] SSE4.2=" << cpu.sse42 << " AVX2=" << cpu.avx2 << "\n";

    // Lowercase ASCII including boundary bytes ('@', 'A', 'Z', '[', UTF-8 high bytes)
    const std::string input = "Hello_WORLD! @[azAZ] 1234567890_ABCDEFGHIJKLMN_OPQRSTUVWXYZ_End";
    const std::string lower = simd::toLowerAsciiString(input);
    assert(lower == "hello_world! @[azaz] 1234567890_abcdefghijklmn_opqrstuvwxyz_end");

    // Case-insensitive substring search (short & >32 byte AVX2 paths)
    assert(simd::containsCaseInsensitive(input, "world"));
    assert(simd::containsCaseInsensitive(input, "abcdefghijklmn"));
    assert(simd::containsCaseInsensitive(input, "end"));
    assert(!simd::containsCaseInsensitive(input, "missing_token"));
    assert(simd::containsCaseInsensitive("abc", ""));

    // Hardware CRC32C hash stability & avalanche
    const uint64_t h1 = simd::hash64("C:\\Users\\Docs\\Paper_2026.pdf");
    const uint64_t h2 = simd::hash64("C:\\Users\\Docs\\Paper_2026.pdf");
    const uint64_t h3 = simd::hash64("C:\\Users\\Docs\\Paper_2025.pdf");
    assert(h1 == h2 && h1 != h3);

    // BGRA32 dark-mode inversion preserves Alpha channel
    std::vector<uint8_t> px(40 * 4, 0);
    for (size_t i = 0; i < 40; ++i) {
        px[i * 4 + 0] = 10;
        px[i * 4 + 1] = 20;
        px[i * 4 + 2] = 30;
        px[i * 4 + 3] = 255;
    }
    simd::invertBgraPage(px.data(), px.size());
    for (size_t i = 0; i < 40; ++i) {
        assert(px[i * 4 + 0] == 245);
        assert(px[i * 4 + 1] == 235);
        assert(px[i * 4 + 2] == 225);
        assert(px[i * 4 + 3] == 255);
    }

    // Benchmark AVX2 search over 20,000 simulated filenames
    std::vector<std::string> names;
    names.reserve(20000);
    for (int i = 0; i < 20000; ++i) {
        names.push_back("C:\\Users\\Research\\Papers\\2026\\Document_" + std::to_string(i) + "_Architecture_Notes.pdf");
    }
    const auto t0 = std::chrono::steady_clock::now();
    int hits = 0;
    for (const auto& s : names) {
        if (simd::containsCaseInsensitive(s, "19999_arch")) ++hits;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    assert(hits == 1);
    std::cout << "[SIMD] 20,000 path AVX2 scan completed in " << ms << " ms\n";
}

void testQueryParser() {
    auto q = parseSearchQuery("neural \"attention is all\" folder:downloads size:>5mb pages:10..50 starred");
    assert(q.freeTermsLower.size() == 1 && q.freeTermsLower[0] == "neural");
    assert(q.exactPhrasesLower.size() == 1 && q.exactPhrasesLower[0] == "attention is all");
    assert(q.folderTermsLower.size() == 1 && q.folderTermsLower[0] == "downloads");
    assert(q.sizeBytes.has_value() && q.sizeBytes->minVal == 5ULL * 1024ULL * 1024ULL + 1ULL);
    assert(q.pageRange.has_value() && q.pageRange->minVal == 10 && q.pageRange->maxVal == 50);
    assert(q.requireStarred.has_value() && *q.requireStarred);
    assert(!q.toFts5MatchString().empty());
    std::cout << "[QueryParser] Passed\n";
}

void testEndToEndScanPdfiumAndSearch() {
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());

    const QString pdf1 = tmpDir.filePath("Quantum_Computing_Notes.pdf");
    const QString pdf2 = tmpDir.filePath("Tax_Receipt_2026.pdf");
    createSamplePdf(pdf1, "Quantum Gates Primer", "Superposition and entanglement enable quantum speedups.");
    createSamplePdf(pdf2, "Annual Tax Filing", "Income statement and deductible expenses summary.");

    // Scan folder
    FileScanner scanner;
    std::vector<DiscoveredFile> discovered;
    std::atomic<bool> cancel{false};
    ScanOptions opts;
    opts.roots = {tmpDir.path().toStdString()};
    scanner.scan(opts, cancel,
                 [&](std::vector<DiscoveredFile>&& batch) {
                     discovered.insert(discovered.end(),
                                       std::make_move_iterator(batch.begin()),
                                       std::make_move_iterator(batch.end()));
                 },
                 nullptr);
    assert(discovered.size() == 2);

    // Store + FTS5 + PDFium extraction
    DatabaseStore db;
    assert(db.open(tmpDir.filePath("test.db").toStdString()));
    auto changedIds = db.upsertDiscoveredBatch(discovered);
    assert(changedIds.size() == 2);

    PdfEngine::initialize();
    for (int64_t id : changedIds) {
        auto det = db.getDetails(id);
        assert(det.has_value());
        PdfExtractResult ex = PdfEngine::inspectAndExtract(det->path, 200, 10, 65536);
        assert(ex.ok);
        assert(ex.pageCount == 1);
        assert(!ex.thumbnail.isNull());
        assert(!ex.bodyText.empty());
        assert(db.updateMetadataAndText(id, ex.pageCount, ex.aspectRatio,
                                        ex.title, ex.author, ex.subject,
                                        ex.keywords, ex.creator, ex.bodyText,
                                        DocFlagTextIndexed | DocFlagThumbReady));
    }

    // Load catalog and search inside PDF text
    std::vector<DocumentEntry> entries;
    StringArena arena;
    assert(db.loadCatalog(entries, arena));
    assert(entries.size() == 2);

    SearchFilter f;
    f.rawQuery = "entanglement";
    SearchExecutionResult res = SearchEngine::execute(entries, arena, db, f);
    assert(res.rows.size() == 1);
    assert(res.usedFts5);
    assert(arena.view(entries[res.rows[0].catalogIndex].fileName) == "Quantum_Computing_Notes.pdf");

    // Reader handle + search highlights
    PdfReaderDocument reader;
    assert(reader.open(pdf1.toStdString()));
    assert(reader.pageCount() == 1);
    auto matchPages = reader.findPagesContaining("entanglement");
    assert(matchPages.size() == 1 && matchPages[0] == 0);
    auto rects = reader.findOnPage(0, "entanglement");
    assert(!rects.empty());
    QImage rendered = reader.renderPage(0, 400, 560, 0, true);
    assert(!rendered.isNull());
    reader.close();

    PdfEngine::shutdown();
    db.close();
    std::cout << "[EndToEnd] Scan + PDFium + FTS5 + Reader passed (" << res.elapsedMs << " ms query)\n";
}

void testMinimalModeToggle() {
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());
    folio::ui::MainWindow win(nullptr, tmpDir.path(), false);
    win.show();
    assert(QTest::qWaitForWindowExposed(&win));

    assert(!win.isMinimalMode());
    assert(win.menuBar()->isVisible());
    assert(win.statusBar()->isVisible());

    // Enter Minimal Mode via Ctrl+H
    QTest::keyClick(&win, Qt::Key_H, Qt::ControlModifier);
    QApplication::processEvents();
    assert(win.isMinimalMode());
    assert(!win.menuBar()->isVisible());
    assert(!win.statusBar()->isVisible());

    // Exit Minimal Mode via Ctrl+H back to normal view!
    QTest::keyClick(&win, Qt::Key_H, Qt::ControlModifier);
    QApplication::processEvents();
    assert(!win.isMinimalMode());
    assert(win.menuBar()->isVisible());
    assert(win.statusBar()->isVisible());

    // Enter Minimal Mode again via Ctrl+H and exit via Escape!
    QTest::keyClick(&win, Qt::Key_H, Qt::ControlModifier);
    QApplication::processEvents();
    assert(win.isMinimalMode());
    QTest::keyClick(&win, Qt::Key_Escape);
    QApplication::processEvents();
    assert(!win.isMinimalMode());
    assert(win.menuBar()->isVisible());
    assert(win.statusBar()->isVisible());

    win.close();
    std::cout << "[UI] Minimal Mode Ctrl+H & Escape roundtrip passed\n";
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    testSimdKernels();
    testQueryParser();
    testEndToEndScanPdfiumAndSearch();
    testMinimalModeToggle();
    std::cout << "ALL FOLIO TESTS PASSED!\n";
    return 0;
}
