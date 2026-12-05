#pragma once

#include "core/DatabaseStore.hpp"
#include "core/DocumentTypes.hpp"
#include "core/FileScanner.hpp"
#include "core/SearchEngine.hpp"

#include <QFileSystemWatcher>
#include <QObject>
#include <QPixmap>
#include <QString>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace folio {

class LibraryController : public QObject {
    Q_OBJECT
public:
    explicit LibraryController(QObject* parent = nullptr);
    ~LibraryController() override;

    bool initialize(const QString& customDataDir = QString());
    void shutdown();

    void startScan(const QStringList& customRoots = {}, bool skipSystemJunk = true);
    void stopScan();
    bool isScanning() const noexcept { return m_scanning.load(); }

    SearchExecutionResult search(const SearchFilter& filter);

    const std::vector<DocumentEntry>& entries() const noexcept { return m_entries; }
    const StringArena& arena() const noexcept { return m_arena; }
    const DocumentEntry* entryAt(int32_t catalogIndex) const noexcept;
    int32_t findCatalogIndexById(int64_t docId) const noexcept;
    IndexStats stats() const;

    QString thumbnailFilePath(uint64_t pathHash) const;
    QPixmap requestThumbnail(int64_t docId, uint64_t pathHash, const QSize& targetSize);
    void prioritizeDocument(int64_t docId);

    std::optional<DocumentDetails> getDetails(int64_t docId);
    void toggleStar(int64_t docId);
    void updateTags(int64_t docId, const QString& tagsCsv);
    void updateNotes(int64_t docId, const QString& notes);
    void recordReadingProgress(int64_t docId, int32_t pageIndex, float scrollFrac);
    void removeFromLibrary(int64_t docId);
    void pruneMissingFiles();

    std::vector<FolderCount> topFolders(int limit = 16);
    std::vector<TagCount> allTags();

    QString dataDirectory() const noexcept { return m_dataDir; }

signals:
    void catalogReloaded();
    void documentUpdated(int64_t docId);
    void thumbnailReady(int64_t docId, uint64_t pathHash, const QImage& image);
    void scanProgressChanged(const folio::IndexStats& stats);
    void scanFinished(const folio::IndexStats& stats);

private slots:
    void onWatchedDirChanged(const QString& dirPath);
    void onLiveRefreshTick();

private:
    void reloadCatalogFromDb();
    void startMetadataWorker();
    void stopMetadataWorker();
    void enqueueMetadataIds(const std::vector<int64_t>& ids, bool highPriority = false);
    void setupHotFolderWatchers();

    QString        m_dataDir;
    QString        m_thumbDir;
    DatabaseStore  m_db;
    FileScanner    m_scanner;

    std::vector<DocumentEntry> m_entries;
    StringArena                m_arena;
    std::unordered_map<int64_t, int32_t> m_idToIndex;

    std::thread       m_scanThread;
    std::atomic<bool> m_scanning{false};
    std::atomic<bool> m_cancelScan{false};
    std::atomic<bool> m_catalogDirty{false};
    QTimer            m_liveRefreshTimer;

    // Two-pass prioritized metadata & deep text worker
    std::thread                 m_metaThread;
    std::mutex                  m_metaMutex;
    std::condition_variable     m_metaCv;
    std::deque<int64_t>         m_coverQueue;     // Pass 1: Cover + metadata + 3-page preview text
    std::unordered_set<int64_t> m_coverQueuedSet;
    std::deque<int64_t>         m_deepQueue;      // Pass 2: Full 40-page FTS5 indexing
    std::unordered_set<int64_t> m_deepQueuedSet;
    std::atomic<bool>           m_stopMeta{false};
    std::atomic<bool>           m_metaBusy{false};

    std::mutex                  m_thumbReqMutex;
    std::unordered_set<int64_t> m_thumbLoadingSet;

    mutable std::mutex m_statsMutex;
    IndexStats         m_stats;

    QFileSystemWatcher m_watcher;
};

} // namespace folio
