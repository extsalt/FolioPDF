#pragma once

#include "core/DocumentTypes.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace folio {

struct DiscoveredFile {
    std::string path;
    uint64_t    pathHash    = 0;
    std::string fileName;
    std::string folder;
    uint64_t    fileSize    = 0;
    int64_t     modifiedUtc = 0;
};

struct MetadataBatchItem {
    int64_t     docId       = 0;
    int32_t     pageCount   = 0;
    float       aspectRatio = 0.707f;
    std::string fileName;
    std::string tags;
    std::string title;
    std::string author;
    std::string subject;
    std::string keywords;
    std::string creator;
    std::string bodyText;
    uint8_t     setFlags    = 0;
    uint8_t     clearFlags  = 0;
    bool        updateFts   = true;
};

struct FtsHit {
    int64_t     docId = 0;
    double      score = 0.0;
    std::string snippet;
};

struct FolderCount {
    std::string folder;
    int         count = 0;
};

struct TagCount {
    std::string tag;
    int         count = 0;
};

class DatabaseStore {
public:
    DatabaseStore() = default;
    ~DatabaseStore();

    DatabaseStore(const DatabaseStore&) = delete;
    DatabaseStore& operator=(const DatabaseStore&) = delete;

    bool open(const std::string& dbPath);
    void close();

    /// Loads entire library into compact POD entries + contiguous StringArena.
    bool loadCatalog(std::vector<DocumentEntry>& outEntries, StringArena& outArena);

    /// Batch inserts/updates discovered files in one WAL transaction.
    /// Returns IDs of documents that are new or whose size/mtime changed and need re-indexing.
    std::vector<int64_t> upsertDiscoveredBatch(const std::vector<DiscoveredFile>& batch);

    /// Updates PDF metadata, flags, and FTS5 full-text index for a single document.
    bool updateMetadataAndText(int64_t docId,
                               int32_t pageCount,
                               float aspectRatio,
                               const std::string& title,
                               const std::string& author,
                               const std::string& subject,
                               const std::string& keywords,
                               const std::string& creator,
                               const std::string& bodyText,
                               uint8_t setFlags,
                               uint8_t clearFlags = 0);

    /// High-throughput batched metadata + FTS5 update inside a single WAL transaction.
    int updateMetadataAndTextBatch(const std::vector<MetadataBatchItem>& items);

    bool markThumbnailReady(int64_t docId, bool ready = true);
    bool setStarred(int64_t docId, bool starred);
    bool setTags(int64_t docId, const std::string& tagsCsv);
    bool setNotes(int64_t docId, const std::string& notes);
    bool updateReadingProgress(int64_t docId, int32_t lastPage, float scrollFrac, int64_t openedUtc);
    bool removeDocument(int64_t docId);
    int  removeMissingDocuments(const std::vector<int64_t>& ids);

    std::optional<DocumentDetails> getDetails(int64_t docId);
    std::vector<int64_t> getPendingMetadataIds(int limit = 2000);
    std::vector<int64_t> getPendingDeepTextIds(int limit = 5000);

    /// Fast index-only full-text search (skips expensive snippet extraction across hundreds of rows).
    std::vector<FtsHit> searchFullText(const std::string& ftsMatch, int limit = 250);

    /// Fetches highlighted snippet for a single matched document on demand.
    std::string fetchSnippet(int64_t docId, const std::string& ftsMatch);

    /// Returns top folders by PDF count for sidebar navigation.
    std::vector<FolderCount> topFolders(int limit = 18);

    /// Returns all distinct tags with usage counts.
    std::vector<TagCount> allTags();

    /// Scan roots & app settings key-value store.
    void saveSetting(const std::string& key, const std::string& value);
    std::string loadSetting(const std::string& key, const std::string& defaultVal = "");

private:
    bool initSchema();
    bool execSql(const char* sql);

    sqlite3*   m_db = nullptr;
    std::mutex m_mutex;
};

} // namespace folio
