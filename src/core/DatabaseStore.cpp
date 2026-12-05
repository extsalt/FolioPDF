#include "core/DatabaseStore.hpp"
#include "core/SimdKernels.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

namespace folio {

namespace {

inline std::string colText(sqlite3_stmt* st, int col) {
    const unsigned char* txt = sqlite3_column_text(st, col);
    if (!txt) return {};
    int bytes = sqlite3_column_bytes(st, col);
    return std::string(reinterpret_cast<const char*>(txt), static_cast<size_t>(bytes));
}

struct ScopedStmt {
    sqlite3_stmt* stmt = nullptr;
    ~ScopedStmt() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

} // namespace

DatabaseStore::~DatabaseStore() {
    close();
}

bool DatabaseStore::open(const std::string& dbPath) {
    std::lock_guard lock(m_mutex);
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(dbPath.c_str(), &m_db, flags, nullptr) != SQLITE_OK) {
        if (m_db) {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }
    sqlite3_busy_timeout(m_db, 5000);
    execSql("PRAGMA journal_mode=WAL;");
    execSql("PRAGMA synchronous=NORMAL;");
    execSql("PRAGMA temp_store=MEMORY;");
    execSql("PRAGMA cache_size=-16384;"); // 16 MB cache cap for low memory footprint
    execSql("PRAGMA mmap_size=67108864;"); // 64 MB mmap
    return initSchema();
}

void DatabaseStore::close() {
    std::lock_guard lock(m_mutex);
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

bool DatabaseStore::execSql(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool DatabaseStore::initSchema() {
    const char* ddl = R"SQL(
        CREATE TABLE IF NOT EXISTS documents (
            id              INTEGER PRIMARY KEY AUTOINCREMENT,
            path            TEXT UNIQUE NOT NULL,
            path_hash       INTEGER NOT NULL,
            file_name       TEXT NOT NULL,
            folder          TEXT NOT NULL,
            file_size       INTEGER NOT NULL DEFAULT 0,
            modified_utc    INTEGER NOT NULL DEFAULT 0,
            last_opened_utc INTEGER NOT NULL DEFAULT 0,
            page_count      INTEGER NOT NULL DEFAULT -1,
            last_page       INTEGER NOT NULL DEFAULT 0,
            scroll_frac     REAL NOT NULL DEFAULT 0.0,
            aspect_ratio    REAL NOT NULL DEFAULT 0.707,
            flags           INTEGER NOT NULL DEFAULT 0,
            title           TEXT NOT NULL DEFAULT '',
            author          TEXT NOT NULL DEFAULT '',
            subject         TEXT NOT NULL DEFAULT '',
            keywords        TEXT NOT NULL DEFAULT '',
            creator         TEXT NOT NULL DEFAULT '',
            tags            TEXT NOT NULL DEFAULT '',
            notes           TEXT NOT NULL DEFAULT ''
        );

        CREATE INDEX IF NOT EXISTS idx_docs_modified ON documents(modified_utc DESC);
        CREATE INDEX IF NOT EXISTS idx_docs_folder   ON documents(folder);
        CREATE INDEX IF NOT EXISTS idx_docs_hash     ON documents(path_hash);

        CREATE VIRTUAL TABLE IF NOT EXISTS documents_fts USING fts5(
            title,
            author,
            file_name,
            tags,
            body_text,
            tokenize='unicode61 remove_diacritics 2'
        );

        CREATE TABLE IF NOT EXISTS settings (
            key   TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
    )SQL";
    return execSql(ddl);
}

bool DatabaseStore::loadCatalog(std::vector<DocumentEntry>& outEntries, StringArena& outArena) {
    std::lock_guard lock(m_mutex);
    outEntries.clear();
    outArena.clear();
    if (!m_db) return false;

    const char* sql =
        "SELECT id, path_hash, file_size, modified_utc, last_opened_utc, "
        "page_count, last_page, scroll_frac, aspect_ratio, flags, "
        "path, title, author, tags "
        "FROM documents ORDER BY modified_utc DESC;";

    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return false;

    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        DocumentEntry e;
        e.id            = sqlite3_column_int64(st.stmt, 0);
        e.pathHash      = static_cast<uint64_t>(sqlite3_column_int64(st.stmt, 1));
        e.fileSize      = static_cast<uint64_t>(sqlite3_column_int64(st.stmt, 2));
        e.modifiedUtc   = sqlite3_column_int64(st.stmt, 3);
        e.lastOpenedUtc = sqlite3_column_int64(st.stmt, 4);
        e.pageCount     = sqlite3_column_int(st.stmt, 5);
        e.lastPage      = sqlite3_column_int(st.stmt, 6);
        e.scrollFrac    = static_cast<float>(sqlite3_column_double(st.stmt, 7));
        e.aspectRatio   = static_cast<float>(sqlite3_column_double(st.stmt, 8));
        e.flags         = static_cast<uint8_t>(sqlite3_column_int(st.stmt, 9));

        const std::string pathStr   = colText(st.stmt, 10);
        const std::string titleStr  = colText(st.stmt, 11);
        const std::string authorStr = colText(st.stmt, 12);
        const std::string tagsStr   = colText(st.stmt, 13);

        e.path = outArena.append(pathStr);
        const size_t slash = pathStr.find_last_of("/\\");
        if (slash != std::string::npos) {
            e.folder = {e.path.offset, static_cast<uint32_t>(slash)};
            e.fileName = {e.path.offset + static_cast<uint32_t>(slash + 1),
                          static_cast<uint32_t>(pathStr.size() - slash - 1)};
        } else {
            e.folder = {0, 0};
            e.fileName = e.path;
        }
        e.title  = outArena.append(titleStr);
        e.author = outArena.append(authorStr);
        e.tags   = outArena.append(tagsStr);

        outEntries.push_back(e);
    }
    return true;
}

std::vector<int64_t> DatabaseStore::upsertDiscoveredBatch(const std::vector<DiscoveredFile>& batch) {
    std::vector<int64_t> changedIds;
    if (batch.empty()) return changedIds;

    std::lock_guard lock(m_mutex);
    if (!m_db) return changedIds;

    execSql("BEGIN IMMEDIATE TRANSACTION;");

    const char* selectSql = "SELECT id, file_size, modified_utc, page_count, flags FROM documents WHERE path = ?1;";
    const char* insertSql =
        "INSERT INTO documents(path, path_hash, file_name, folder, file_size, modified_utc, flags) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, 0);";
    const char* updateSql =
        "UPDATE documents SET file_size = ?1, modified_utc = ?2, page_count = -1, "
        "flags = (flags & ~6) WHERE id = ?3;";

    ScopedStmt selSt, insSt, updSt;
    if (sqlite3_prepare_v2(m_db, selectSql, -1, &selSt.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(m_db, insertSql, -1, &insSt.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(m_db, updateSql, -1, &updSt.stmt, nullptr) != SQLITE_OK) {
        execSql("ROLLBACK;");
        return changedIds;
    }

    for (const auto& f : batch) {
        sqlite3_reset(selSt.stmt);
        sqlite3_clear_bindings(selSt.stmt);
        sqlite3_bind_text(selSt.stmt, 1, f.path.data(), static_cast<int>(f.path.size()), SQLITE_STATIC);

        if (sqlite3_step(selSt.stmt) == SQLITE_ROW) {
            const int64_t id        = sqlite3_column_int64(selSt.stmt, 0);
            const uint64_t oldSize  = static_cast<uint64_t>(sqlite3_column_int64(selSt.stmt, 1));
            const int64_t oldMtime  = sqlite3_column_int64(selSt.stmt, 2);
            const int32_t pageCount = sqlite3_column_int(selSt.stmt, 3);
            const uint8_t flags     = static_cast<uint8_t>(sqlite3_column_int(selSt.stmt, 4));

            if (oldSize != f.fileSize || oldMtime != f.modifiedUtc) {
                sqlite3_reset(updSt.stmt);
                sqlite3_clear_bindings(updSt.stmt);
                sqlite3_bind_int64(updSt.stmt, 1, static_cast<sqlite3_int64>(f.fileSize));
                sqlite3_bind_int64(updSt.stmt, 2, f.modifiedUtc);
                sqlite3_bind_int64(updSt.stmt, 3, id);
                sqlite3_step(updSt.stmt);
                changedIds.push_back(id);
            } else if (pageCount < 0 || (flags & DocFlagTextIndexed) == 0) {
                if ((flags & DocFlagCorrupt) == 0) {
                    changedIds.push_back(id);
                }
            }
        } else {
            sqlite3_reset(insSt.stmt);
            sqlite3_clear_bindings(insSt.stmt);
            sqlite3_bind_text(insSt.stmt, 1, f.path.data(), static_cast<int>(f.path.size()), SQLITE_STATIC);
            sqlite3_bind_int64(insSt.stmt, 2, static_cast<sqlite3_int64>(f.pathHash));
            sqlite3_bind_text(insSt.stmt, 3, f.fileName.data(), static_cast<int>(f.fileName.size()), SQLITE_STATIC);
            sqlite3_bind_text(insSt.stmt, 4, f.folder.data(), static_cast<int>(f.folder.size()), SQLITE_STATIC);
            sqlite3_bind_int64(insSt.stmt, 5, static_cast<sqlite3_int64>(f.fileSize));
            sqlite3_bind_int64(insSt.stmt, 6, f.modifiedUtc);
            if (sqlite3_step(insSt.stmt) == SQLITE_DONE) {
                changedIds.push_back(sqlite3_last_insert_rowid(m_db));
            }
        }
    }

    execSql("COMMIT;");
    return changedIds;
}

bool DatabaseStore::updateMetadataAndText(int64_t docId,
                                          int32_t pageCount,
                                          float aspectRatio,
                                          const std::string& title,
                                          const std::string& author,
                                          const std::string& subject,
                                          const std::string& keywords,
                                          const std::string& creator,
                                          const std::string& bodyText,
                                          uint8_t setFlags,
                                          uint8_t clearFlags) {
    MetadataBatchItem item;
    item.docId       = docId;
    item.pageCount   = pageCount;
    item.aspectRatio = aspectRatio;
    item.title       = title;
    item.author      = author;
    item.subject     = subject;
    item.keywords    = keywords;
    item.creator     = creator;
    item.bodyText    = bodyText;
    item.setFlags    = setFlags;
    item.clearFlags  = clearFlags;
    item.updateFts   = true;
    return updateMetadataAndTextBatch({item}) == 1;
}

int DatabaseStore::updateMetadataAndTextBatch(const std::vector<MetadataBatchItem>& items) {
    if (items.empty()) return 0;
    std::lock_guard lock(m_mutex);
    if (!m_db) return 0;

    execSql("BEGIN IMMEDIATE TRANSACTION;");

    const char* updSql =
        "UPDATE documents SET page_count=?1, aspect_ratio=?2, title=?3, author=?4, "
        "subject=?5, keywords=?6, creator=?7, flags=((flags & ~?8) | ?9) "
        "WHERE id=?10;";
    const char* infoSql   = "SELECT file_name, tags FROM documents WHERE id=?1;";
    const char* delFtsSql = "DELETE FROM documents_fts WHERE rowid=?1;";
    const char* insFtsSql =
        "INSERT INTO documents_fts(rowid, title, author, file_name, tags, body_text) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6);";

    ScopedStmt updSt, infoSt, delFts, insFts;
    if (sqlite3_prepare_v2(m_db, updSql, -1, &updSt.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(m_db, infoSql, -1, &infoSt.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(m_db, delFtsSql, -1, &delFts.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(m_db, insFtsSql, -1, &insFts.stmt, nullptr) != SQLITE_OK) {
        execSql("ROLLBACK;");
        return 0;
    }

    int updated = 0;
    for (const auto& item : items) {
        sqlite3_reset(updSt.stmt);
        sqlite3_clear_bindings(updSt.stmt);
        sqlite3_bind_int(updSt.stmt, 1, item.pageCount);
        sqlite3_bind_double(updSt.stmt, 2, item.aspectRatio);
        sqlite3_bind_text(updSt.stmt, 3, item.title.data(), static_cast<int>(item.title.size()), SQLITE_STATIC);
        sqlite3_bind_text(updSt.stmt, 4, item.author.data(), static_cast<int>(item.author.size()), SQLITE_STATIC);
        sqlite3_bind_text(updSt.stmt, 5, item.subject.data(), static_cast<int>(item.subject.size()), SQLITE_STATIC);
        sqlite3_bind_text(updSt.stmt, 6, item.keywords.data(), static_cast<int>(item.keywords.size()), SQLITE_STATIC);
        sqlite3_bind_text(updSt.stmt, 7, item.creator.data(), static_cast<int>(item.creator.size()), SQLITE_STATIC);
        sqlite3_bind_int(updSt.stmt, 8, item.clearFlags);
        sqlite3_bind_int(updSt.stmt, 9, item.setFlags);
        sqlite3_bind_int64(updSt.stmt, 10, item.docId);
        if (sqlite3_step(updSt.stmt) != SQLITE_DONE) continue;
        ++updated;

        if (!item.updateFts) continue;

        std::string fileName = item.fileName;
        std::string tags     = item.tags;
        if (fileName.empty()) {
            sqlite3_reset(infoSt.stmt);
            sqlite3_bind_int64(infoSt.stmt, 1, item.docId);
            if (sqlite3_step(infoSt.stmt) == SQLITE_ROW) {
                fileName = colText(infoSt.stmt, 0);
                tags     = colText(infoSt.stmt, 1);
            }
        }

        sqlite3_reset(delFts.stmt);
        sqlite3_bind_int64(delFts.stmt, 1, item.docId);
        sqlite3_step(delFts.stmt);

        sqlite3_reset(insFts.stmt);
        sqlite3_clear_bindings(insFts.stmt);
        sqlite3_bind_int64(insFts.stmt, 1, item.docId);
        sqlite3_bind_text(insFts.stmt, 2, item.title.data(), static_cast<int>(item.title.size()), SQLITE_STATIC);
        sqlite3_bind_text(insFts.stmt, 3, item.author.data(), static_cast<int>(item.author.size()), SQLITE_STATIC);
        sqlite3_bind_text(insFts.stmt, 4, fileName.data(), static_cast<int>(fileName.size()), SQLITE_STATIC);
        sqlite3_bind_text(insFts.stmt, 5, tags.data(), static_cast<int>(tags.size()), SQLITE_STATIC);
        sqlite3_bind_text(insFts.stmt, 6, item.bodyText.data(), static_cast<int>(item.bodyText.size()), SQLITE_STATIC);
        sqlite3_step(insFts.stmt);
    }

    execSql("COMMIT;");
    return updated;
}

bool DatabaseStore::markThumbnailReady(int64_t docId, bool ready) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    const char* sql = ready
        ? "UPDATE documents SET flags = (flags | 2) WHERE id = ?1;"
        : "UPDATE documents SET flags = (flags & ~2) WHERE id = ?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st.stmt, 1, docId);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool DatabaseStore::setStarred(int64_t docId, bool starred) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    const char* sql = starred
        ? "UPDATE documents SET flags = (flags | 1) WHERE id = ?1;"
        : "UPDATE documents SET flags = (flags & ~1) WHERE id = ?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st.stmt, 1, docId);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool DatabaseStore::setTags(int64_t docId, const std::string& tagsCsv) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, "UPDATE documents SET tags=?1 WHERE id=?2;", -1, &st.stmt, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st.stmt, 1, tagsCsv.data(), static_cast<int>(tagsCsv.size()), SQLITE_STATIC);
    sqlite3_bind_int64(st.stmt, 2, docId);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool DatabaseStore::setNotes(int64_t docId, const std::string& notes) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, "UPDATE documents SET notes=?1 WHERE id=?2;", -1, &st.stmt, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st.stmt, 1, notes.data(), static_cast<int>(notes.size()), SQLITE_STATIC);
    sqlite3_bind_int64(st.stmt, 2, docId);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool DatabaseStore::updateReadingProgress(int64_t docId, int32_t lastPage, float scrollFrac, int64_t openedUtc) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    ScopedStmt st;
    const char* sql = "UPDATE documents SET last_page=?1, scroll_frac=?2, last_opened_utc=?3 WHERE id=?4;";
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(st.stmt, 1, lastPage);
    sqlite3_bind_double(st.stmt, 2, scrollFrac);
    sqlite3_bind_int64(st.stmt, 3, openedUtc);
    sqlite3_bind_int64(st.stmt, 4, docId);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool DatabaseStore::removeDocument(int64_t docId) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return false;
    execSql("BEGIN IMMEDIATE TRANSACTION;");
    {
        ScopedStmt st;
        if (sqlite3_prepare_v2(m_db, "DELETE FROM documents_fts WHERE rowid=?1;", -1, &st.stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st.stmt, 1, docId);
            sqlite3_step(st.stmt);
        }
    }
    bool ok = false;
    {
        ScopedStmt st;
        if (sqlite3_prepare_v2(m_db, "DELETE FROM documents WHERE id=?1;", -1, &st.stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st.stmt, 1, docId);
            ok = sqlite3_step(st.stmt) == SQLITE_DONE;
        }
    }
    execSql("COMMIT;");
    return ok;
}

int DatabaseStore::removeMissingDocuments(const std::vector<int64_t>& ids) {
    if (ids.empty()) return 0;
    std::lock_guard lock(m_mutex);
    if (!m_db) return 0;
    execSql("BEGIN IMMEDIATE TRANSACTION;");
    int removed = 0;
    ScopedStmt delFts, delDoc;
    sqlite3_prepare_v2(m_db, "DELETE FROM documents_fts WHERE rowid=?1;", -1, &delFts.stmt, nullptr);
    sqlite3_prepare_v2(m_db, "DELETE FROM documents WHERE id=?1;", -1, &delDoc.stmt, nullptr);
    for (int64_t id : ids) {
        if (delFts.stmt) {
            sqlite3_reset(delFts.stmt);
            sqlite3_bind_int64(delFts.stmt, 1, id);
            sqlite3_step(delFts.stmt);
        }
        if (delDoc.stmt) {
            sqlite3_reset(delDoc.stmt);
            sqlite3_bind_int64(delDoc.stmt, 1, id);
            if (sqlite3_step(delDoc.stmt) == SQLITE_DONE) ++removed;
        }
    }
    execSql("COMMIT;");
    return removed;
}

std::optional<DocumentDetails> DatabaseStore::getDetails(int64_t docId) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return std::nullopt;
    const char* sql =
        "SELECT id, path_hash, path, file_name, folder, title, author, subject, "
        "keywords, creator, tags, notes, file_size, modified_utc, last_opened_utc, "
        "page_count, last_page, scroll_frac, aspect_ratio, flags "
        "FROM documents WHERE id=?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_int64(st.stmt, 1, docId);
    if (sqlite3_step(st.stmt) != SQLITE_ROW) return std::nullopt;

    DocumentDetails d;
    d.id            = sqlite3_column_int64(st.stmt, 0);
    d.pathHash      = static_cast<uint64_t>(sqlite3_column_int64(st.stmt, 1));
    d.path          = colText(st.stmt, 2);
    d.fileName      = colText(st.stmt, 3);
    d.folder        = colText(st.stmt, 4);
    d.title         = colText(st.stmt, 5);
    d.author        = colText(st.stmt, 6);
    d.subject       = colText(st.stmt, 7);
    d.keywords      = colText(st.stmt, 8);
    d.creator       = colText(st.stmt, 9);
    d.tags          = colText(st.stmt, 10);
    d.notes         = colText(st.stmt, 11);
    d.fileSize      = static_cast<uint64_t>(sqlite3_column_int64(st.stmt, 12));
    d.modifiedUtc   = sqlite3_column_int64(st.stmt, 13);
    d.lastOpenedUtc = sqlite3_column_int64(st.stmt, 14);
    d.pageCount     = sqlite3_column_int(st.stmt, 15);
    d.lastPage      = sqlite3_column_int(st.stmt, 16);
    d.scrollFrac    = static_cast<float>(sqlite3_column_double(st.stmt, 17));
    d.aspectRatio   = static_cast<float>(sqlite3_column_double(st.stmt, 18));
    d.flags         = static_cast<uint8_t>(sqlite3_column_int(st.stmt, 19));
    return d;
}

std::vector<int64_t> DatabaseStore::getPendingMetadataIds(int limit) {
    std::lock_guard lock(m_mutex);
    std::vector<int64_t> ids;
    if (!m_db) return ids;
    const char* sql =
        "SELECT id FROM documents WHERE (flags & 8) = 0 AND (page_count < 0 OR (flags & 2) = 0) "
        "ORDER BY modified_utc DESC LIMIT ?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return ids;
    sqlite3_bind_int(st.stmt, 1, limit);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        ids.push_back(sqlite3_column_int64(st.stmt, 0));
    }
    return ids;
}

std::vector<int64_t> DatabaseStore::getPendingDeepTextIds(int limit) {
    std::lock_guard lock(m_mutex);
    std::vector<int64_t> ids;
    if (!m_db) return ids;
    const char* sql =
        "SELECT id FROM documents WHERE (flags & 8) = 0 AND (flags & 4) = 0 "
        "ORDER BY modified_utc DESC LIMIT ?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return ids;
    sqlite3_bind_int(st.stmt, 1, limit);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        ids.push_back(sqlite3_column_int64(st.stmt, 0));
    }
    return ids;
}

std::vector<FtsHit> DatabaseStore::searchFullText(const std::string& ftsMatch, int limit) {
    std::vector<FtsHit> hits;
    if (ftsMatch.empty()) return hits;

    std::lock_guard lock(m_mutex);
    if (!m_db) return hits;

    // Fast index-only ranking query: avoids calling snippet() on hundreds of rows
    const char* sql =
        "SELECT rowid, rank FROM documents_fts "
        "WHERE documents_fts MATCH ?1 "
        "ORDER BY rank LIMIT ?2;";

    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return hits;
    sqlite3_bind_text(st.stmt, 1, ftsMatch.data(), static_cast<int>(ftsMatch.size()), SQLITE_STATIC);
    sqlite3_bind_int(st.stmt, 2, limit);

    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        FtsHit h;
        h.docId = sqlite3_column_int64(st.stmt, 0);
        h.score = sqlite3_column_double(st.stmt, 1);
        hits.push_back(std::move(h));
    }
    return hits;
}

std::string DatabaseStore::fetchSnippet(int64_t docId, const std::string& ftsMatch) {
    if (docId <= 0 || ftsMatch.empty()) return {};
    std::lock_guard lock(m_mutex);
    if (!m_db) return {};
    const char* sql =
        "SELECT snippet(documents_fts, 4, '[', ']', ' ... ', 16) "
        "FROM documents_fts WHERE rowid = ?1 AND documents_fts MATCH ?2;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return {};
    sqlite3_bind_int64(st.stmt, 1, docId);
    sqlite3_bind_text(st.stmt, 2, ftsMatch.data(), static_cast<int>(ftsMatch.size()), SQLITE_STATIC);
    if (sqlite3_step(st.stmt) == SQLITE_ROW) {
        return colText(st.stmt, 0);
    }
    return {};
}

std::vector<FolderCount> DatabaseStore::topFolders(int limit) {
    std::lock_guard lock(m_mutex);
    std::vector<FolderCount> out;
    if (!m_db) return out;
    const char* sql =
        "SELECT folder, COUNT(*) AS cnt FROM documents WHERE folder != '' "
        "GROUP BY folder ORDER BY cnt DESC LIMIT ?1;";
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(st.stmt, 1, limit);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        out.push_back({colText(st.stmt, 0), sqlite3_column_int(st.stmt, 1)});
    }
    return out;
}

std::vector<TagCount> DatabaseStore::allTags() {
    std::lock_guard lock(m_mutex);
    std::map<std::string, int> counts;
    if (!m_db) return {};
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, "SELECT tags FROM documents WHERE tags != '';", -1, &st.stmt, nullptr) != SQLITE_OK)
        return {};
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        std::string csv = colText(st.stmt, 0);
        std::stringstream ss(csv);
        std::string item;
        while (std::getline(ss, item, ',')) {
            size_t b = item.find_first_not_of(" \t");
            size_t e = item.find_last_not_of(" \t");
            if (b != std::string::npos) {
                counts[item.substr(b, e - b + 1)]++;
            }
        }
    }
    std::vector<TagCount> out;
    out.reserve(counts.size());
    for (auto& [k, v] : counts) out.push_back({k, v});
    std::sort(out.begin(), out.end(), [](const TagCount& a, const TagCount& b) {
        return a.count > b.count;
    });
    return out;
}

void DatabaseStore::saveSetting(const std::string& key, const std::string& value) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return;
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO settings(key, value) VALUES(?1, ?2);", -1, &st.stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st.stmt, 1, key.data(), static_cast<int>(key.size()), SQLITE_STATIC);
        sqlite3_bind_text(st.stmt, 2, value.data(), static_cast<int>(value.size()), SQLITE_STATIC);
        sqlite3_step(st.stmt);
    }
}

std::string DatabaseStore::loadSetting(const std::string& key, const std::string& defaultVal) {
    std::lock_guard lock(m_mutex);
    if (!m_db) return defaultVal;
    ScopedStmt st;
    if (sqlite3_prepare_v2(m_db, "SELECT value FROM settings WHERE key=?1;", -1, &st.stmt, nullptr) != SQLITE_OK)
        return defaultVal;
    sqlite3_bind_text(st.stmt, 1, key.data(), static_cast<int>(key.size()), SQLITE_STATIC);
    if (sqlite3_step(st.stmt) == SQLITE_ROW) {
        return colText(st.stmt, 0);
    }
    return defaultVal;
}

} // namespace folio
