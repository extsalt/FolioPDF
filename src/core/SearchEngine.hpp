#pragma once

#include "core/DatabaseStore.hpp"
#include "core/DocumentTypes.hpp"
#include "core/QueryParser.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace folio {

struct SearchResultRow {
    int32_t     catalogIndex = -1;
    double      score        = 0.0;
    std::string snippet;
};

struct SearchExecutionResult {
    std::vector<SearchResultRow> rows;
    double elapsedMs = 0.0;
    bool   usedFts5  = false;
    bool   usedAvx2  = false;
};

/// Hybrid ultra-fast search engine:
///   1. Zero-alloc AVX2 SIMD in-memory scan across all catalog metadata
///   2. SQLite FTS5 BM25 full-text search with contextual snippets
class SearchEngine {
public:
    static SearchExecutionResult execute(const std::vector<DocumentEntry>& entries,
                                         const StringArena& arena,
                                         DatabaseStore& db,
                                         const SearchFilter& filter);
};

} // namespace folio
