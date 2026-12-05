#include "core/SearchEngine.hpp"
#include "core/SimdKernels.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <unordered_map>

namespace folio {

namespace {

bool matchesStructuredPredicates(const DocumentEntry& e,
                                 const StringArena& arena,
                                 const SearchFilter& filter,
                                 const std::string& tagFilterLower,
                                 const ParsedQuery& pq) {
    switch (filter.collection) {
        case SmartCollection::AllDocuments:
            break;
        case SmartCollection::Recent:
            if (e.lastOpenedUtc <= 0) return false;
            break;
        case SmartCollection::Starred:
            if ((e.flags & DocFlagStarred) == 0) return false;
            break;
        case SmartCollection::Unread:
            if (e.lastOpenedUtc > 0 || e.lastPage > 0) return false;
            break;
        case SmartCollection::InProgress:
            if (e.pageCount <= 1 || (e.lastPage <= 0 && e.scrollFrac <= 0.01f) || e.lastPage >= e.pageCount - 1)
                return false;
            break;
        case SmartCollection::LargeFiles:
            if (e.fileSize < 10ULL * 1024ULL * 1024ULL) return false;
            break;
        case SmartCollection::QuickReads:
            if (e.pageCount <= 0 || e.pageCount > 15) return false;
            break;
        case SmartCollection::FolderFilter:
            if (!filter.folderPrefix.empty()) {
                std::string_view folder = arena.view(e.folder);
                if (folder.size() < filter.folderPrefix.size()) return false;
                if (folder.compare(0, filter.folderPrefix.size(), filter.folderPrefix) != 0) return false;
            }
            break;
        case SmartCollection::TagFilter:
            if (!tagFilterLower.empty()) {
                if (!simd::containsCaseInsensitive(arena.view(e.tags), tagFilterLower)) return false;
            }
            break;
    }

    if (pq.requireStarred.has_value() && ((*pq.requireStarred) != ((e.flags & DocFlagStarred) != 0)))
        return false;
    if (pq.requireUnread.has_value() && ((*pq.requireUnread) != (e.lastOpenedUtc == 0)))
        return false;

    if (pq.sizeBytes.has_value()) {
        if (e.fileSize < pq.sizeBytes->minVal || e.fileSize > pq.sizeBytes->maxVal) return false;
    }
    if (pq.pageRange.has_value()) {
        if (e.pageCount < 0) return false;
        const uint64_t pc = static_cast<uint64_t>(e.pageCount);
        if (pc < pq.pageRange->minVal || pc > pq.pageRange->maxVal) return false;
    }

    if (!pq.folderTermsLower.empty()) {
        std::string_view folder = arena.view(e.folder);
        for (const auto& fTerm : pq.folderTermsLower) {
            if (!simd::containsCaseInsensitive(folder, fTerm)) return false;
        }
    }
    if (!pq.authorTermsLower.empty()) {
        std::string_view author = arena.view(e.author);
        for (const auto& aTerm : pq.authorTermsLower) {
            if (!simd::containsCaseInsensitive(author, aTerm)) return false;
        }
    }
    if (!pq.tagTermsLower.empty()) {
        std::string_view tags = arena.view(e.tags);
        for (const auto& tTerm : pq.tagTermsLower) {
            if (!simd::containsCaseInsensitive(tags, tTerm)) return false;
        }
    }

    return true;
}

bool matchAllMetadataTerms(const DocumentEntry& e,
                           const StringArena& arena,
                           const ParsedQuery& pq,
                           double& outMetaScore) {
    std::string_view fileName = arena.view(e.fileName);
    std::string_view title    = arena.view(e.title);
    std::string_view author   = arena.view(e.author);
    std::string_view folder   = arena.view(e.folder);
    std::string_view tags     = arena.view(e.tags);

    double score = 0.0;
    auto checkTerm = [&](const std::string& termLower) -> bool {
        if (simd::containsCaseInsensitive(fileName, termLower)) {
            score += 10.0;
            return true;
        }
        if (!title.empty() && simd::containsCaseInsensitive(title, termLower)) {
            score += 9.0;
            return true;
        }
        if (!author.empty() && simd::containsCaseInsensitive(author, termLower)) {
            score += 6.0;
            return true;
        }
        if (!tags.empty() && simd::containsCaseInsensitive(tags, termLower)) {
            score += 5.0;
            return true;
        }
        if (simd::containsCaseInsensitive(folder, termLower)) {
            score += 3.0;
            return true;
        }
        return false;
    };

    for (const auto& p : pq.exactPhrasesLower) {
        if (!checkTerm(p)) return false;
    }
    for (const auto& t : pq.freeTermsLower) {
        if (!checkTerm(t)) return false;
    }
    outMetaScore = score;
    return true;
}

} // namespace

SearchExecutionResult SearchEngine::execute(const std::vector<DocumentEntry>& entries,
                                            const StringArena& arena,
                                            DatabaseStore& db,
                                            const SearchFilter& filter) {
    const auto t0 = std::chrono::steady_clock::now();
    SearchExecutionResult res;
    res.usedAvx2 = simd::cpuFeatures().avx2;

    const ParsedQuery pq = parseSearchQuery(filter.rawQuery);
    const std::string tagFilterLower = filter.tagFilter.empty()
                                           ? std::string()
                                           : simd::toLowerAsciiString(filter.tagFilter);

    // Fast path: full catalog in default ModifiedDesc order (entries are already ordered DESC by DB loadCatalog)
    if (pq.isEmpty() &&
        filter.collection == SmartCollection::AllDocuments &&
        filter.sortBy == SortField::ModifiedDesc &&
        !filter.sortAscending) {
        res.rows.resize(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            res.rows[i].catalogIndex = static_cast<int32_t>(i);
        }
        const auto t1 = std::chrono::steady_clock::now();
        res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    std::string ftsQuery;
    std::unordered_map<int64_t, double> ftsScoreMap;
    if (pq.hasContentQuery()) {
        ftsQuery = pq.toFts5MatchString();
        if (!ftsQuery.empty()) {
            auto hits = db.searchFullText(ftsQuery, 250);
            res.usedFts5 = true;
            ftsScoreMap.reserve(hits.size());
            for (const auto& h : hits) {
                ftsScoreMap.emplace(h.docId, h.score);
            }
        }
    }

    const int32_t count = static_cast<int32_t>(entries.size());
    const bool hasContentQ = pq.hasContentQuery();

    // Parallel SIMD scan across chunks only for very large catalogs (>= 40,000 entries)
    // to avoid OS thread-creation overhead on small/medium libraries.
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = (count >= 40000 && hw >= 2) ? std::min(hw, 8) : 1;

    if (threads == 1) {
        res.rows.reserve(static_cast<size_t>(count));
        for (int32_t i = 0; i < count; ++i) {
            const DocumentEntry& e = entries[static_cast<size_t>(i)];
            if (!matchesStructuredPredicates(e, arena, filter, tagFilterLower, pq)) continue;
            if (!hasContentQ) {
                res.rows.push_back({i, 0.0, {}});
                continue;
            }
            double metaScore = 0.0;
            const bool metaMatch = matchAllMetadataTerms(e, arena, pq, metaScore);
            auto ftsIt = ftsScoreMap.find(e.id);
            const bool ftsMatch = (ftsIt != ftsScoreMap.end());
            if (!metaMatch && !ftsMatch) continue;
            double total = metaScore;
            if (ftsMatch) total += 4.0 + std::max(0.0, -ftsIt->second);
            res.rows.push_back({i, total, {}});
        }
    } else {
        std::vector<std::vector<SearchResultRow>> partials(static_cast<size_t>(threads));
        std::vector<std::thread> workers;
        workers.reserve(static_cast<size_t>(threads));
        const int32_t chunk = (count + threads - 1) / threads;

        for (int t = 0; t < threads; ++t) {
            const int32_t start = t * chunk;
            const int32_t end   = std::min(count, start + chunk);
            workers.emplace_back([&, t, start, end]() {
                auto& local = partials[static_cast<size_t>(t)];
                local.reserve(static_cast<size_t>(std::max(0, end - start) / 4 + 16));
                for (int32_t i = start; i < end; ++i) {
                    const DocumentEntry& e = entries[static_cast<size_t>(i)];
                    if (!matchesStructuredPredicates(e, arena, filter, tagFilterLower, pq)) continue;
                    if (!hasContentQ) {
                        local.push_back({i, 0.0, {}});
                        continue;
                    }
                    double metaScore = 0.0;
                    const bool metaMatch = matchAllMetadataTerms(e, arena, pq, metaScore);
                    auto ftsIt = ftsScoreMap.find(e.id);
                    const bool ftsMatch = (ftsIt != ftsScoreMap.end());
                    if (!metaMatch && !ftsMatch) continue;
                    double total = metaScore;
                    if (ftsMatch) total += 4.0 + std::max(0.0, -ftsIt->second);
                    local.push_back({i, total, {}});
                }
            });
        }
        for (auto& w : workers) w.join();

        size_t totalHits = 0;
        for (const auto& p : partials) totalHits += p.size();
        res.rows.reserve(totalHits);
        for (auto& p : partials) {
            res.rows.insert(res.rows.end(),
                            std::make_move_iterator(p.begin()),
                            std::make_move_iterator(p.end()));
        }
    }

    auto cmp = [&](const SearchResultRow& a, const SearchResultRow& b) {
        const DocumentEntry& da  = entries[static_cast<size_t>(a.catalogIndex)];
        const DocumentEntry& dbE = entries[static_cast<size_t>(b.catalogIndex)];

        int dir = filter.sortAscending ? 1 : -1;
        switch (filter.sortBy) {
            case SortField::Relevance:
                if (hasContentQ && a.score != b.score) {
                    return a.score > b.score;
                }
                return da.modifiedUtc > dbE.modifiedUtc;
            case SortField::Name: {
                std::string_view na = arena.view(da.title).empty() ? arena.view(da.fileName) : arena.view(da.title);
                std::string_view nb = arena.view(dbE.title).empty() ? arena.view(dbE.fileName) : arena.view(dbE.title);
                return filter.sortAscending ? (na < nb) : (na > nb);
            }
            case SortField::ModifiedDesc:
                return dir < 0 ? (da.modifiedUtc > dbE.modifiedUtc) : (da.modifiedUtc < dbE.modifiedUtc);
            case SortField::SizeDesc:
                return dir < 0 ? (da.fileSize > dbE.fileSize) : (da.fileSize < dbE.fileSize);
            case SortField::PagesDesc:
                return dir < 0 ? (da.pageCount > dbE.pageCount) : (da.pageCount < dbE.pageCount);
            case SortField::LastOpenedDesc:
                if (da.lastOpenedUtc != dbE.lastOpenedUtc) {
                    return dir < 0 ? (da.lastOpenedUtc > dbE.lastOpenedUtc) : (da.lastOpenedUtc < dbE.lastOpenedUtc);
                }
                return da.modifiedUtc > dbE.modifiedUtc;
        }
        return false;
    };

    if (filter.collection == SmartCollection::Recent && !hasContentQ) {
        std::sort(res.rows.begin(), res.rows.end(), [&](const SearchResultRow& a, const SearchResultRow& b) {
            return entries[a.catalogIndex].lastOpenedUtc > entries[b.catalogIndex].lastOpenedUtc;
        });
    } else if (!(filter.sortBy == SortField::ModifiedDesc && !filter.sortAscending && !hasContentQ)) {
        // Note: entries are already ordered ModifiedDesc; if filtering preserved order, skip sort!
        std::sort(res.rows.begin(), res.rows.end(), cmp);
    }

    // Populate contextual snippets only for top 5 visible hits to keep FTS queries <10ms
    if (res.usedFts5 && !ftsQuery.empty()) {
        const size_t snipCap = std::min<size_t>(res.rows.size(), 5);
        for (size_t i = 0; i < snipCap; ++i) {
            const int64_t docId = entries[static_cast<size_t>(res.rows[i].catalogIndex)].id;
            if (ftsScoreMap.count(docId)) {
                res.rows[i].snippet = db.fetchSnippet(docId, ftsQuery);
            }
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace folio
