#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace folio {

struct NumericRange {
    uint64_t minVal = 0;
    uint64_t maxVal = UINT64_MAX;
};

/// Parsed structured search query supporting Everything-style operators:
///   folder:downloads  author:knuth  tag:ml  size:>10mb  pages:<20
///   starred  unread  "exact phrase"  free terms...
struct ParsedQuery {
    std::vector<std::string> freeTermsLower;   // All lowercased terms for SIMD + FTS5
    std::vector<std::string> exactPhrasesLower;
    std::vector<std::string> folderTermsLower;
    std::vector<std::string> authorTermsLower;
    std::vector<std::string> tagTermsLower;
    std::optional<NumericRange> sizeBytes;
    std::optional<NumericRange> pageRange;
    std::optional<bool> requireStarred;
    std::optional<bool> requireUnread;

    bool hasContentQuery() const noexcept {
        return !freeTermsLower.empty() || !exactPhrasesLower.empty();
    }

    bool isEmpty() const noexcept {
        return freeTermsLower.empty() && exactPhrasesLower.empty() &&
               folderTermsLower.empty() && authorTermsLower.empty() &&
               tagTermsLower.empty() && !sizeBytes.has_value() &&
               !pageRange.has_value() && !requireStarred.has_value() &&
               !requireUnread.has_value();
    }

    /// Builds an FTS5 MATCH query string for full-text SQLite search.
    std::string toFts5MatchString() const;
};

ParsedQuery parseSearchQuery(const std::string& raw);

} // namespace folio
