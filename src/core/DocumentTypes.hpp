#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

enum DocFlags : uint8_t {
    DocFlagNone        = 0,
    DocFlagStarred     = 1 << 0,
    DocFlagThumbReady  = 1 << 1,
    DocFlagTextIndexed = 1 << 2,
    DocFlagCorrupt     = 1 << 3,
    DocFlagMissing     = 1 << 4,
};

struct ArenaSlice {
    uint32_t offset = 0;
    uint32_t length = 0;
};

/// Compact, cache-friendly catalog entry (~72 bytes, zero per-entry heap allocs).
struct DocumentEntry {
    int64_t  id            = 0;
    uint64_t pathHash      = 0;
    uint64_t fileSize      = 0;
    int64_t  modifiedUtc   = 0;
    int64_t  lastOpenedUtc = 0;
    int32_t  pageCount     = -1; // -1 = not yet inspected
    int32_t  lastPage      = 0;
    float    scrollFrac    = 0.0f;
    float    aspectRatio   = 0.707f; // Default A4 portrait
    uint8_t  flags         = DocFlagNone;

    ArenaSlice path;
    ArenaSlice fileName; // Sub-slice of path
    ArenaSlice folder;   // Sub-slice of path
    ArenaSlice title;
    ArenaSlice author;
    ArenaSlice tags;
};

/// Contiguous byte arena storing all catalog strings with minimal heap overhead.
class StringArena {
public:
    StringArena() { m_buf.reserve(1 << 20); } // 1 MB initial reserve

    void clear() { m_buf.clear(); }

    ArenaSlice append(std::string_view sv) {
        if (sv.empty()) return {0, 0};
        const uint32_t off = static_cast<uint32_t>(m_buf.size());
        const uint32_t len = static_cast<uint32_t>(sv.size());
        m_buf.insert(m_buf.end(), sv.begin(), sv.end());
        return {off, len};
    }

    std::string_view view(ArenaSlice s) const noexcept {
        if (s.length == 0 || s.offset + s.length > m_buf.size()) return {};
        return std::string_view(m_buf.data() + s.offset, s.length);
    }

    size_t memoryBytes() const noexcept { return m_buf.capacity(); }

private:
    std::vector<char> m_buf;
};

/// Rich view struct returned on demand (e.g. for Inspector / DB updates).
struct DocumentDetails {
    int64_t     id            = 0;
    uint64_t    pathHash      = 0;
    std::string path;
    std::string fileName;
    std::string folder;
    std::string title;
    std::string author;
    std::string subject;
    std::string keywords;
    std::string creator;
    std::string tags;
    std::string notes;
    std::string snippet;       // Optional FTS5 highlighted snippet
    uint64_t    fileSize      = 0;
    int64_t     modifiedUtc   = 0;
    int64_t     lastOpenedUtc = 0;
    int32_t     pageCount     = -1;
    int32_t     lastPage      = 0;
    float       scrollFrac    = 0.0f;
    float       aspectRatio   = 0.707f;
    uint8_t     flags         = DocFlagNone;
};

enum class SmartCollection : uint8_t {
    AllDocuments = 0,
    Recent,
    Starred,
    Unread,
    InProgress,
    LargeFiles,   // >= 10 MB
    QuickReads,   // 1..15 pages
    FolderFilter,
    TagFilter,
};

enum class SortField : uint8_t {
    Relevance = 0,
    Name,
    ModifiedDesc,
    SizeDesc,
    PagesDesc,
    LastOpenedDesc,
};

struct SearchFilter {
    std::string     rawQuery;
    SmartCollection collection = SmartCollection::AllDocuments;
    std::string     folderPrefix;
    std::string     tagFilter;
    SortField       sortBy = SortField::ModifiedDesc;
    bool            sortAscending = false;
};

struct IndexStats {
    uint64_t filesScanned      = 0;
    uint64_t pdfsDiscovered    = 0;
    uint64_t pdfsIndexed       = 0;
    uint64_t thumbsReady       = 0;
    uint64_t totalBytes        = 0;
    double   scanElapsedSec    = 0.0;
    bool     scanning          = false;
    bool     indexingMetadata  = false;
    std::string currentPath;
};

} // namespace folio
