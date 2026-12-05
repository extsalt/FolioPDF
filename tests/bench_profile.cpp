#include "core/DatabaseStore.hpp"
#include "core/FileScanner.hpp"
#include "core/PdfEngine.hpp"
#include "core/SearchEngine.hpp"
#include "core/SimdKernels.hpp"

#include <QApplication>
#include <QDir>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace folio;
using clk = std::chrono::steady_clock;

static double msSince(clk::time_point t0) {
    return std::chrono::duration<double, std::milli>(clk::now() - t0).count();
}

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    PdfEngine::initialize();

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== FolioPDF Performance Profiler ===\n";
    auto cpu = simd::cpuFeatures();
    std::cout << "CPU SIMD: SSE4.2=" << cpu.sse42 << " AVX2=" << cpu.avx2 << "\n\n";

    // 1. Real FileScanner Benchmark on C:\Users\ganes and D:\ root folders
    {
        FileScanner scanner;
        std::vector<DiscoveredFile> found;
        std::atomic<bool> cancel{false};
        ScanProgress lastSp{};
        ScanOptions opts;
        opts.roots = {"C:\\Users\\ganes\\Downloads", "C:\\Users\\ganes\\Documents", "D:\\"};
        // Just measure Downloads + Documents first cleanly
        opts.roots = {"C:\\Users\\ganes\\Downloads", "C:\\Users\\ganes\\Documents"};
        auto t0 = clk::now();
        scanner.scan(opts, cancel,
                     [&](std::vector<DiscoveredFile>&& b) {
                         found.insert(found.end(),
                                      std::make_move_iterator(b.begin()),
                                      std::make_move_iterator(b.end()));
                     },
                     [&](const ScanProgress& sp) { lastSp = sp; });
        double dt = msSince(t0);
        std::cout << "[1. FileScanner] Downloads+Documents: " << lastSp.filesVisited
                  << " files, " << found.size() << " PDFs in " << dt << " ms ("
                  << (lastSp.filesVisited / (dt / 1000.0)) << " files/s)\n";

        // Inspect real PDFs found (up to 25) to measure PDFium + JPEG + DB breakdown
        QTemporaryDir tmp;
        DatabaseStore db;
        db.open(tmp.filePath("real_bench.db").toStdString());
        auto changed = db.upsertDiscoveredBatch(found);

        const int sampleCount = std::min<int>(25, static_cast<int>(changed.size()));
        double sumFullExtractMs = 0.0;
        double sumThumbOnlyMs = 0.0;
        double sumJpegSaveMs = 0.0;
        double sumDbCommitMs = 0.0;

        for (int i = 0; i < sampleCount; ++i) {
            auto det = db.getDetails(changed[static_cast<size_t>(i)]);
            if (!det) continue;

            auto ta = clk::now();
            QImage tImg = PdfEngine::renderPageThumbnail(det->path, 0, 280);
            sumThumbOnlyMs += msSince(ta);

            auto tb = clk::now();
            PdfExtractResult ex = PdfEngine::inspectAndExtract(det->path, 280, 40, 196608);
            sumFullExtractMs += msSince(tb);

            auto tc = clk::now();
            if (!ex.thumbnail.isNull()) {
                ex.thumbnail.save(tmp.filePath(QString("t_%1.jpg").arg(i)), "JPEG", 88);
            }
            sumJpegSaveMs += msSince(tc);

            auto td = clk::now();
            db.updateMetadataAndText(det->id, ex.pageCount, ex.aspectRatio,
                                     ex.title, ex.author, ex.subject, ex.keywords,
                                     ex.creator, ex.bodyText,
                                     DocFlagTextIndexed | DocFlagThumbReady);
            sumDbCommitMs += msSince(td);
        }

        if (sampleCount > 0) {
            std::cout << "[2. Real PDF Indexing Breakdown (" << sampleCount << " PDFs)]\n"
                      << "    Thumb-only avg:     " << (sumThumbOnlyMs / sampleCount) << " ms/pdf\n"
                      << "    Full extract avg:   " << (sumFullExtractMs / sampleCount) << " ms/pdf (40p text + thumb)\n"
                      << "    JPEG encode+write:  " << (sumJpegSaveMs / sampleCount) << " ms/pdf\n"
                      << "    Single-row SQLite:  " << (sumDbCommitMs / sampleCount) << " ms/pdf\n";
        }

        // Benchmark Reader open + 1 page render + 20-page search
        if (!found.empty()) {
            PdfReaderDocument rdoc;
            auto tr0 = clk::now();
            rdoc.open(found[0].path);
            double openMs = msSince(tr0);
            auto tr1 = clk::now();
            QImage p0 = rdoc.renderPage(0, 1200, 1600, 0, false);
            double renderMs = msSince(tr1);
            auto tr2 = clk::now();
            QImage p0Dark = rdoc.renderPage(0, 1200, 1600, 0, true);
            double renderDarkMs = msSince(tr2);
            auto tr3 = clk::now();
            rdoc.findPagesContaining("the");
            double findMs = msSince(tr3);
            std::cout << "[3. Reader (" << found[0].fileName << ", " << rdoc.pageCount() << "p)]\n"
                      << "    open=" << openMs << " ms, render1200x1600=" << renderMs
                      << " ms, render+AVX2dark=" << renderDarkMs
                      << " ms, findAllPages=" << findMs << " ms\n";
        }
        db.close();
    }

    // 4. Synthetic 50,000-Document Scale Benchmark (DB + Catalog + SearchEngine + FTS5)
    {
        QTemporaryDir tmp;
        DatabaseStore db;
        db.open(tmp.filePath("scale50k.db").toStdString());

        constexpr int N_DOCS = 20000;
        std::vector<DiscoveredFile> synth;
        synth.reserve(N_DOCS);
        for (int i = 0; i < N_DOCS; ++i) {
            DiscoveredFile f;
            f.folder = "D:\\Archive\\Bucket_" + std::to_string(i % 120);
            f.fileName = "Engineering_Spec_" + std::to_string(i) + "_RevA.pdf";
            f.path = f.folder + "\\" + f.fileName;
            f.pathHash = simd::hash64(f.path);
            f.fileSize = 100000ULL + (i % 500) * 4096ULL;
            f.modifiedUtc = 1700000000LL + i;
            synth.push_back(std::move(f));
        }

        auto tIns = clk::now();
        auto ids = db.upsertDiscoveredBatch(synth);
        double coldUpsertMs = msSince(tIns);

        auto tReIns = clk::now();
        auto ids2 = db.upsertDiscoveredBatch(synth);
        double warmUpsertMs = msSince(tReIns);

        // Seed 2,000 documents with hefty body text into FTS5 to test real snippet/FTS latency
        constexpr int N_FTS = 2000;
        std::string sampleBody;
        for (int k = 0; k < 250; ++k) {
            sampleBody += "High performance systems engineering memory layout cache locality vectorization index compression. ";
        }
        auto tFtsSeed = clk::now();
        std::vector<MetadataBatchItem> ftsBatch;
        ftsBatch.reserve(64);
        for (int i = 0; i < N_FTS; ++i) {
            MetadataBatchItem item;
            item.docId = ids[static_cast<size_t>(i)];
            item.pageCount = 24;
            item.aspectRatio = 0.707f;
            item.fileName = "Engineering_Spec_" + std::to_string(i) + "_RevA.pdf";
            item.title = "Spec " + std::to_string(i);
            item.author = "Author " + std::to_string(i % 50);
            item.bodyText = sampleBody + (i % 10 == 0 ? " quantum entanglement superconducting qubit." : "");
            item.setFlags = DocFlagTextIndexed | DocFlagThumbReady;
            ftsBatch.push_back(std::move(item));
            if (ftsBatch.size() >= 64) {
                db.updateMetadataAndTextBatch(ftsBatch);
                ftsBatch.clear();
            }
        }
        if (!ftsBatch.empty()) db.updateMetadataAndTextBatch(ftsBatch);
        double ftsSeedMs = msSince(tFtsSeed);

        std::vector<DocumentEntry> entries;
        StringArena arena;
        auto tLoad = clk::now();
        db.loadCatalog(entries, arena);
        double loadMs = msSince(tLoad);

        SearchFilter sfEmpty;
        auto rEmpty = SearchEngine::execute(entries, arena, db, sfEmpty);

        SearchFilter sfMeta;
        sfMeta.rawQuery = "spec_19999";
        auto tS0 = clk::now();
        auto ftsTest = db.searchFullText("spec_19999*", 250);
        double ftsOnlyMs = msSince(tS0);
        auto rMeta = SearchEngine::execute(entries, arena, db, sfMeta);

        SearchFilter sfFtsCommon;
        sfFtsCommon.rawQuery = "memory"; // Matches ALL 2,000 FTS rows!
        auto rFtsCommon = SearchEngine::execute(entries, arena, db, sfFtsCommon);

        SearchFilter sfFtsRare;
        sfFtsRare.rawQuery = "superconducting";
        auto rFtsRare = SearchEngine::execute(entries, arena, db, sfFtsRare);

        SearchFilter sfTag;
        sfTag.collection = SmartCollection::TagFilter;
        sfTag.tagFilter = "research";
        auto rTag = SearchEngine::execute(entries, arena, db, sfTag);

        const double ramMb = (entries.capacity() * sizeof(DocumentEntry) + arena.memoryBytes()) / (1024.0 * 1024.0);
        std::cout << "\n[4. 20k Catalog / 2k Full-Text FTS5 Benchmark]\n"
                  << "    Cold upsert 20k rows: " << coldUpsertMs << " ms\n"
                  << "    Warm upsert 20k rows: " << warmUpsertMs << " ms\n"
                  << "    2k batch FTS write:   " << ftsSeedMs << " ms (" << (ftsSeedMs / N_FTS) << " ms/doc)\n"
                  << "    loadCatalog 20k:      " << loadMs << " ms (RAM=" << ramMb << " MB)\n"
                  << "    Search empty (sort):  " << rEmpty.elapsedMs << " ms\n"
                  << "    FTS spec_19999* only: " << ftsOnlyMs << " ms\n"
                  << "    Search rare meta:     " << rMeta.elapsedMs << " ms (hits=" << rMeta.rows.size() << ")\n"
                  << "    Search FTS common:    " << rFtsCommon.elapsedMs << " ms (hits=" << rFtsCommon.rows.size() << ")\n"
                  << "    Search FTS rare:      " << rFtsRare.elapsedMs << " ms (hits=" << rFtsRare.rows.size() << ")\n"
                  << "    Search tag filter:    " << rTag.elapsedMs << " ms\n";

        db.close();
    }

    PdfEngine::shutdown();
    return 0;
}
