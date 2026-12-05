#include "core/LibraryController.hpp"
#include "core/PdfEngine.hpp"
#include "core/SimdKernels.hpp"

#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QMetaObject>
#include <QPixmapCache>
#include <QRunnable>
#include <QStandardPaths>
#include <QThreadPool>

#include <chrono>

namespace folio {

namespace {

class DiskThumbLoader : public QRunnable {
public:
    DiskThumbLoader(LibraryController* ctrl, int64_t docId, uint64_t hash, QString filePath, QSize size)
        : m_ctrl(ctrl), m_docId(docId), m_hash(hash), m_path(std::move(filePath)), m_size(size) {
        setAutoDelete(true);
    }

    void run() override {
        QImageReader reader(m_path);
        reader.setAutoTransform(true);
        if (reader.canRead()) {
            const QSize orig = reader.size();
            if (orig.isValid() && !m_size.isEmpty()) {
                reader.setScaledSize(orig.scaled(m_size, Qt::KeepAspectRatio));
            }
            QImage img = reader.read();
            if (!img.isNull()) {
                QMetaObject::invokeMethod(m_ctrl, [c = m_ctrl, id = m_docId, h = m_hash, img = std::move(img)]() {
                    emit c->thumbnailReady(id, h, img);
                }, Qt::QueuedConnection);
                return;
            }
        }
        QMetaObject::invokeMethod(m_ctrl, [c = m_ctrl, id = m_docId, h = m_hash]() {
            emit c->thumbnailReady(id, h, QImage());
        }, Qt::QueuedConnection);
    }

private:
    LibraryController* m_ctrl;
    int64_t  m_docId;
    uint64_t m_hash;
    QString  m_path;
    QSize    m_size;
};

class JpegThumbWriter : public QRunnable {
public:
    JpegThumbWriter(QImage img, QString outPath)
        : m_img(std::move(img)), m_outPath(std::move(outPath)) {
        setAutoDelete(true);
    }
    void run() override {
        if (!m_img.isNull()) {
            m_img.save(m_outPath, "JPEG", 85);
        }
    }

private:
    QImage  m_img;
    QString m_outPath;
};

} // namespace

LibraryController::LibraryController(QObject* parent) : QObject(parent) {
    QPixmapCache::setCacheLimit(48 * 1024);

    m_liveRefreshTimer.setInterval(650); // Throttled UI refresh during heavy machine scans
    connect(&m_liveRefreshTimer, &QTimer::timeout, this, &LibraryController::onLiveRefreshTick);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &LibraryController::onWatchedDirChanged);

    connect(this, &LibraryController::thumbnailReady, this,
            [this](int64_t docId, uint64_t pathHash, const QImage& img) {
                {
                    std::lock_guard lk(m_thumbReqMutex);
                    m_thumbLoadingSet.erase(docId);
                }
                if (!img.isNull()) {
                    const QString key = QString::number(pathHash, 16);
                    QPixmapCache::insert(key, QPixmap::fromImage(img));
                    emit documentUpdated(docId);
                }
            });
}

LibraryController::~LibraryController() {
    shutdown();
}

bool LibraryController::initialize(const QString& customDataDir) {
    PdfEngine::initialize();

    if (!customDataDir.isEmpty()) {
        m_dataDir = customDataDir;
    } else {
        m_dataDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (m_dataDir.isEmpty()) m_dataDir = QDir::homePath() + "/.foliopdf";
    }

    m_thumbDir = m_dataDir + "/thumbs";
    QDir().mkpath(m_dataDir);
    QDir().mkpath(m_thumbDir);

    const QString dbPath = m_dataDir + "/library.db";
    if (!m_db.open(dbPath.toStdString())) return false;

    reloadCatalogFromDb();
    startMetadataWorker();

    auto pendingCovers = m_db.getPendingMetadataIds(5000);
    if (!pendingCovers.empty()) {
        enqueueMetadataIds(pendingCovers, false);
    }
    auto pendingDeep = m_db.getPendingDeepTextIds(5000);
    if (!pendingDeep.empty()) {
        std::lock_guard lk(m_metaMutex);
        for (int64_t id : pendingDeep) {
            if (!m_coverQueuedSet.count(id) && m_deepQueuedSet.insert(id).second) {
                m_deepQueue.push_back(id);
            }
        }
        m_metaCv.notify_one();
    }

    setupHotFolderWatchers();
    return true;
}

void LibraryController::shutdown() {
    m_liveRefreshTimer.stop();
    stopScan();
    stopMetadataWorker();
    m_db.close();
    PdfEngine::shutdown();
}

void LibraryController::setupHotFolderWatchers() {
    const QStringList candidates = {
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
    };
    for (const QString& dir : candidates) {
        if (!dir.isEmpty() && QDir(dir).exists()) {
            m_watcher.addPath(dir);
        }
    }
}

void LibraryController::onWatchedDirChanged(const QString& dirPath) {
    if (m_scanning.load()) return;
    startScan({dirPath}, true);
}

void LibraryController::reloadCatalogFromDb() {
    m_db.loadCatalog(m_entries, m_arena);
    m_idToIndex.clear();
    m_idToIndex.reserve(m_entries.size());

    uint64_t totalBytes = 0;
    uint64_t indexed = 0;
    uint64_t thumbs = 0;
    for (int32_t i = 0; i < static_cast<int32_t>(m_entries.size()); ++i) {
        const auto& e = m_entries[static_cast<size_t>(i)];
        m_idToIndex[e.id] = i;
        totalBytes += e.fileSize;
        if (e.flags & DocFlagTextIndexed) ++indexed;
        if (e.flags & DocFlagThumbReady) ++thumbs;
    }

    {
        std::lock_guard lk(m_statsMutex);
        m_stats.pdfsDiscovered = m_entries.size();
        m_stats.pdfsIndexed = indexed;
        m_stats.thumbsReady = thumbs;
        m_stats.totalBytes = totalBytes;
    }

    emit catalogReloaded();
}

void LibraryController::startScan(const QStringList& customRoots, bool skipSystemJunk) {
    if (m_scanning.exchange(true)) return;
    m_cancelScan.store(false);
    m_catalogDirty.store(false);

    if (m_scanThread.joinable()) m_scanThread.join();

    ScanOptions opts;
    opts.skipSystemJunk = skipSystemJunk;
    for (const QString& r : customRoots) {
        if (!r.trimmed().isEmpty()) opts.roots.push_back(r.toStdString());
    }

    {
        std::lock_guard lk(m_statsMutex);
        m_stats.scanning = true;
        m_stats.filesScanned = 0;
        m_stats.scanElapsedSec = 0.0;
        m_stats.currentPath.clear();
    }

    m_liveRefreshTimer.start();

    m_scanThread = std::thread([this, opts]() {
        const auto t0 = std::chrono::steady_clock::now();

        m_scanner.scan(
            opts,
            m_cancelScan,
            [this](std::vector<DiscoveredFile>&& batch) {
                auto changedIds = m_db.upsertDiscoveredBatch(batch);
                if (!changedIds.empty()) {
                    enqueueMetadataIds(changedIds, false);
                }
                m_catalogDirty.store(true, std::memory_order_relaxed);
            },
            [this, t0](const ScanProgress& sp) {
                const auto t1 = std::chrono::steady_clock::now();
                IndexStats snap;
                {
                    std::lock_guard lk(m_statsMutex);
                    m_stats.filesScanned = sp.filesVisited;
                    m_stats.pdfsDiscovered = std::max<uint64_t>(m_stats.pdfsDiscovered, sp.pdfsFound);
                    m_stats.scanElapsedSec = std::chrono::duration<double>(t1 - t0).count();
                    m_stats.currentPath = sp.currentFolder;
                    snap = m_stats;
                }
                QMetaObject::invokeMethod(this, [this, snap]() {
                    emit scanProgressChanged(snap);
                }, Qt::QueuedConnection);
            });

        const auto t1 = std::chrono::steady_clock::now();
        {
            std::lock_guard lk(m_statsMutex);
            m_stats.scanning = false;
            m_stats.scanElapsedSec = std::chrono::duration<double>(t1 - t0).count();
            m_stats.currentPath.clear();
        }
        m_scanning.store(false);

        QMetaObject::invokeMethod(this, [this]() {
            m_liveRefreshTimer.stop();
            reloadCatalogFromDb();
            emit scanFinished(stats());
        }, Qt::QueuedConnection);
    });
}

void LibraryController::stopScan() {
    m_cancelScan.store(true);
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    m_scanning.store(false);
}

void LibraryController::onLiveRefreshTick() {
    if (m_catalogDirty.exchange(false)) {
        reloadCatalogFromDb();
    }
}

void LibraryController::startMetadataWorker() {
    m_stopMeta.store(false);
    m_metaThread = std::thread([this]() {
        std::vector<MetadataBatchItem> dbBatch;
        dbBatch.reserve(24);
        auto lastFlush = std::chrono::steady_clock::now();

        auto flushBatch = [&]() {
            if (dbBatch.empty()) return;
            m_db.updateMetadataAndTextBatch(dbBatch);
            dbBatch.clear();
            lastFlush = std::chrono::steady_clock::now();
        };

        while (!m_stopMeta.load()) {
            int64_t docId = 0;
            bool isDeepPass = false;
            {
                std::unique_lock lk(m_metaMutex);
                if (m_coverQueue.empty() && m_deepQueue.empty()) {
                    lk.unlock();
                    flushBatch();
                    lk.lock();
                }
                m_metaCv.wait(lk, [this]() {
                    return !m_coverQueue.empty() || !m_deepQueue.empty() || m_stopMeta.load();
                });
                if (m_stopMeta.load()) break;

                if (!m_coverQueue.empty()) {
                    docId = m_coverQueue.front();
                    m_coverQueue.pop_front();
                    m_coverQueuedSet.erase(docId);
                    isDeepPass = false;
                } else {
                    docId = m_deepQueue.front();
                    m_deepQueue.pop_front();
                    m_deepQueuedSet.erase(docId);
                    isDeepPass = true;
                }
                m_metaBusy.store(true);
            }

            auto details = m_db.getDetails(docId);
            if (!details.has_value()) continue;

            const QString thumbPath = thumbnailFilePath(details->pathHash);
            const bool needThumb = !isDeepPass && !QFileInfo::exists(thumbPath);

            // Pass 1: Fast cover + metadata + first 3 pages (~2x-4x faster thumbnails!)
            // Pass 2: Deep full-text extraction up to 40 pages
            const int maxPages   = isDeepPass ? 40 : 3;
            const size_t maxBytes = isDeepPass ? 196608 : 24576;

            PdfExtractResult res = PdfEngine::inspectAndExtract(
                details->path,
                needThumb ? 280 : 0,
                maxPages,
                maxBytes);

            if (!res.ok) {
                MetadataBatchItem bad;
                bad.docId = docId;
                bad.pageCount = 0;
                bad.setFlags = DocFlagCorrupt;
                bad.updateFts = false;
                dbBatch.push_back(std::move(bad));
            } else {
                uint8_t flags = isDeepPass ? DocFlagTextIndexed : 0;
                if (!res.thumbnail.isNull()) {
                    // Encode & write JPEG asynchronously on thread pool so PDFium never blocks on disk I/O
                    QThreadPool::globalInstance()->start(new JpegThumbWriter(res.thumbnail, thumbPath));
                    flags |= DocFlagThumbReady;
                } else if (QFileInfo::exists(thumbPath)) {
                    flags |= DocFlagThumbReady;
                }

                // Queue for deep full-text pass if document has >3 pages and this was Pass 1
                if (!isDeepPass) {
                    if (res.pageCount <= 3) {
                        flags |= DocFlagTextIndexed;
                    } else {
                        std::lock_guard lk(m_metaMutex);
                        if (m_deepQueuedSet.insert(docId).second) {
                            m_deepQueue.push_back(docId);
                        }
                    }
                }

                MetadataBatchItem item;
                item.docId       = docId;
                item.pageCount   = res.pageCount;
                item.aspectRatio = res.aspectRatio;
                item.fileName    = details->fileName;
                item.tags        = details->tags;
                item.title       = res.title;
                item.author      = res.author;
                item.subject     = res.subject;
                item.keywords    = res.keywords;
                item.creator     = res.creator;
                item.bodyText    = std::move(res.bodyText);
                item.setFlags    = flags;
                item.clearFlags  = DocFlagCorrupt;
                item.updateFts   = true;
                dbBatch.push_back(std::move(item));

                QImage thumbImg = res.thumbnail;
                const uint64_t hash = details->pathHash;
                const int32_t pc = res.pageCount;
                const float ar = res.aspectRatio;
                const std::string t = res.title;
                const std::string a = res.author;

                QMetaObject::invokeMethod(this, [this, docId, hash, pc, ar, t, a, thumbImg, flags]() {
                    const int32_t idx = findCatalogIndexById(docId);
                    if (idx >= 0) {
                        DocumentEntry& e = m_entries[static_cast<size_t>(idx)];
                        e.pageCount = pc;
                        e.aspectRatio = ar;
                        e.flags = static_cast<uint8_t>((e.flags & ~DocFlagCorrupt) | flags);
                        if (!t.empty()) e.title = m_arena.append(t);
                        if (!a.empty()) e.author = m_arena.append(a);
                    }
                    if (!thumbImg.isNull()) {
                        emit thumbnailReady(docId, hash, thumbImg);
                    } else {
                        emit documentUpdated(docId);
                    }
                }, Qt::QueuedConnection);
            }

            const auto now = std::chrono::steady_clock::now();
            if (dbBatch.size() >= 24 || (now - lastFlush) > std::chrono::milliseconds(250)) {
                flushBatch();
            }

            bool allEmpty = false;
            {
                std::lock_guard lk(m_metaMutex);
                allEmpty = m_coverQueue.empty() && m_deepQueue.empty();
                m_metaBusy.store(!allEmpty);
            }
            if (allEmpty) {
                flushBatch();
                QMetaObject::invokeMethod(this, [this]() {
                    emit scanProgressChanged(stats());
                }, Qt::QueuedConnection);
            }
        }
        flushBatch();
    });
}

void LibraryController::stopMetadataWorker() {
    m_stopMeta.store(true);
    m_metaCv.notify_all();
    if (m_metaThread.joinable()) {
        m_metaThread.join();
    }
}

void LibraryController::enqueueMetadataIds(const std::vector<int64_t>& ids, bool highPriority) {
    {
        std::lock_guard lk(m_metaMutex);
        for (int64_t id : ids) {
            if (m_coverQueuedSet.count(id)) {
                if (highPriority) {
                    auto it = std::find(m_coverQueue.begin(), m_coverQueue.end(), id);
                    if (it != m_coverQueue.end()) {
                        m_coverQueue.erase(it);
                        m_coverQueue.push_front(id);
                    }
                }
                continue;
            }
            m_coverQueuedSet.insert(id);
            if (highPriority) {
                m_coverQueue.push_front(id);
            } else {
                m_coverQueue.push_back(id);
            }
        }
    }
    m_metaCv.notify_one();
}

void LibraryController::prioritizeDocument(int64_t docId) {
    const int32_t idx = findCatalogIndexById(docId);
    if (idx < 0) return;
    const auto& e = m_entries[static_cast<size_t>(idx)];
    if (e.pageCount < 0 || (e.flags & DocFlagThumbReady) == 0) {
        enqueueMetadataIds({docId}, true);
    }
}

QString LibraryController::thumbnailFilePath(uint64_t pathHash) const {
    return m_thumbDir + "/" + QString("%1").arg(pathHash, 16, 16, QChar('0')) + ".jpg";
}

QPixmap LibraryController::requestThumbnail(int64_t docId, uint64_t pathHash, const QSize& targetSize) {
    const QString key = QString::number(pathHash, 16);
    QPixmap pm;
    if (QPixmapCache::find(key, &pm)) {
        return pm;
    }

    const QString file = thumbnailFilePath(pathHash);
    if (QFileInfo::exists(file)) {
        bool shouldDispatch = false;
        {
            std::lock_guard lk(m_thumbReqMutex);
            if (!m_thumbLoadingSet.count(docId)) {
                m_thumbLoadingSet.insert(docId);
                shouldDispatch = true;
            }
        }
        if (shouldDispatch) {
            QThreadPool::globalInstance()->start(new DiskThumbLoader(this, docId, pathHash, file, targetSize));
        }
    } else {
        prioritizeDocument(docId);
    }
    return {};
}

SearchExecutionResult LibraryController::search(const SearchFilter& filter) {
    return SearchEngine::execute(m_entries, m_arena, m_db, filter);
}

const DocumentEntry* LibraryController::entryAt(int32_t catalogIndex) const noexcept {
    if (catalogIndex < 0 || catalogIndex >= static_cast<int32_t>(m_entries.size())) return nullptr;
    return &m_entries[static_cast<size_t>(catalogIndex)];
}

int32_t LibraryController::findCatalogIndexById(int64_t docId) const noexcept {
    auto it = m_idToIndex.find(docId);
    return it == m_idToIndex.end() ? -1 : it->second;
}

IndexStats LibraryController::stats() const {
    std::lock_guard lk(m_statsMutex);
    IndexStats s = m_stats;
    s.indexingMetadata = m_metaBusy.load();
    return s;
}

std::optional<DocumentDetails> LibraryController::getDetails(int64_t docId) {
    return m_db.getDetails(docId);
}

void LibraryController::toggleStar(int64_t docId) {
    const int32_t idx = findCatalogIndexById(docId);
    if (idx < 0) return;
    DocumentEntry& e = m_entries[static_cast<size_t>(idx)];
    const bool newState = (e.flags & DocFlagStarred) == 0;
    if (newState) e.flags |= DocFlagStarred;
    else e.flags &= static_cast<uint8_t>(~DocFlagStarred);
    m_db.setStarred(docId, newState);
    emit documentUpdated(docId);
}

void LibraryController::updateTags(int64_t docId, const QString& tagsCsv) {
    const std::string utf8 = tagsCsv.trimmed().toStdString();
    m_db.setTags(docId, utf8);
    const int32_t idx = findCatalogIndexById(docId);
    if (idx >= 0) {
        m_entries[static_cast<size_t>(idx)].tags = m_arena.append(utf8);
    }
    emit documentUpdated(docId);
}

void LibraryController::updateNotes(int64_t docId, const QString& notes) {
    m_db.setNotes(docId, notes.toStdString());
    emit documentUpdated(docId);
}

void LibraryController::recordReadingProgress(int64_t docId, int32_t pageIndex, float scrollFrac) {
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    m_db.updateReadingProgress(docId, pageIndex, scrollFrac, now);
    const int32_t idx = findCatalogIndexById(docId);
    if (idx >= 0) {
        m_entries[static_cast<size_t>(idx)].lastPage = pageIndex;
        m_entries[static_cast<size_t>(idx)].scrollFrac = scrollFrac;
        m_entries[static_cast<size_t>(idx)].lastOpenedUtc = now;
    }
    emit documentUpdated(docId);
}

void LibraryController::removeFromLibrary(int64_t docId) {
    m_db.removeDocument(docId);
    reloadCatalogFromDb();
}

void LibraryController::pruneMissingFiles() {
    std::vector<int64_t> missing;
    for (const auto& e : m_entries) {
        const std::string p(m_arena.view(e.path));
        if (!QFileInfo::exists(QString::fromStdString(p))) {
            missing.push_back(e.id);
        }
    }
    if (!missing.empty()) {
        m_db.removeMissingDocuments(missing);
        reloadCatalogFromDb();
    }
}

std::vector<FolderCount> LibraryController::topFolders(int limit) {
    return m_db.topFolders(limit);
}

std::vector<TagCount> LibraryController::allTags() {
    return m_db.allTags();
}

} // namespace folio
