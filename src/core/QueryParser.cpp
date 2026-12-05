#include "core/QueryParser.hpp"
#include "core/SimdKernels.hpp"

#include <cctype>
#include <cstdlib>

namespace folio {

namespace {

uint64_t parseSizeValue(const std::string& s) {
    char* end = nullptr;
    double val = std::strtod(s.c_str(), &end);
    if (val <= 0) return 0;
    std::string unit = end ? simd::toLowerAsciiString(end) : "";
    if (unit == "kb" || unit == "k") return static_cast<uint64_t>(val * 1024.0);
    if (unit == "mb" || unit == "m") return static_cast<uint64_t>(val * 1024.0 * 1024.0);
    if (unit == "gb" || unit == "g") return static_cast<uint64_t>(val * 1024.0 * 1024.0 * 1024.0);
    return static_cast<uint64_t>(val);
}

NumericRange parseComparisonRange(const std::string& expr, bool isBytes) {
    NumericRange r;
    if (expr.empty()) return r;
    auto parseNum = [&](const std::string& sub) -> uint64_t {
        return isBytes ? parseSizeValue(sub) : static_cast<uint64_t>(std::strtoull(sub.c_str(), nullptr, 10));
    };
    if (expr.rfind(">=", 0) == 0) {
        r.minVal = parseNum(expr.substr(2));
    } else if (expr.rfind("<=", 0) == 0) {
        r.maxVal = parseNum(expr.substr(2));
    } else if (expr[0] == '>') {
        uint64_t v = parseNum(expr.substr(1));
        r.minVal = (v < UINT64_MAX) ? v + 1 : UINT64_MAX;
    } else if (expr[0] == '<') {
        uint64_t v = parseNum(expr.substr(1));
        r.maxVal = (v > 0) ? v - 1 : 0;
    } else {
        auto dash = expr.find("..");
        if (dash != std::string::npos) {
            r.minVal = parseNum(expr.substr(0, dash));
            r.maxVal = parseNum(expr.substr(dash + 2));
        } else {
            uint64_t v = parseNum(expr);
            r.minVal = v;
            r.maxVal = v;
        }
    }
    return r;
}

std::string sanitizeFtsToken(const std::string& tok) {
    std::string clean;
    clean.reserve(tok.size());
    for (unsigned char c : tok) {
        if (std::isalnum(c) || c == '_' || c >= 0x80) {
            clean.push_back(static_cast<char>(c));
        } else if (!clean.empty() && clean.back() != ' ') {
            clean.push_back(' ');
        }
    }
    return clean;
}

} // namespace

ParsedQuery parseSearchQuery(const std::string& raw) {
    ParsedQuery q;
    const size_t n = raw.size();
    size_t i = 0;

    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(raw[i]))) ++i;
        if (i >= n) break;

        if (raw[i] == '"') {
            ++i;
            size_t start = i;
            while (i < n && raw[i] != '"') ++i;
            std::string phrase = simd::toLowerAsciiString(raw.substr(start, i - start));
            if (!phrase.empty()) q.exactPhrasesLower.push_back(std::move(phrase));
            if (i < n && raw[i] == '"') ++i;
            continue;
        }

        size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(raw[i]))) ++i;
        std::string token = raw.substr(start, i - start);
        std::string lower = simd::toLowerAsciiString(token);

        if (lower == "starred" || lower == "is:starred") {
            q.requireStarred = true;
            continue;
        }
        if (lower == "unread" || lower == "is:unread") {
            q.requireUnread = true;
            continue;
        }

        const auto colon = lower.find(':');
        if (colon != std::string::npos && colon > 0 && colon + 1 < lower.size()) {
            const std::string key = lower.substr(0, colon);
            const std::string val = lower.substr(colon + 1);
            if (key == "folder" || key == "in" || key == "dir" || key == "path") {
                q.folderTermsLower.push_back(val);
                continue;
            }
            if (key == "author" || key == "by") {
                q.authorTermsLower.push_back(val);
                continue;
            }
            if (key == "tag" || key == "tags") {
                q.tagTermsLower.push_back(val);
                continue;
            }
            if (key == "size") {
                q.sizeBytes = parseComparisonRange(val, true);
                continue;
            }
            if (key == "pages" || key == "page") {
                q.pageRange = parseComparisonRange(val, false);
                continue;
            }
            if (key == "ext" && val == "pdf") {
                continue; // All indexed items are PDFs
            }
        }

        q.freeTermsLower.push_back(std::move(lower));
    }

    return q;
}

std::string ParsedQuery::toFts5MatchString() const {
    std::string out;
    auto appendPiece = [&](const std::string& s) {
        if (s.empty()) return;
        if (!out.empty()) out += " AND ";
        out += s;
    };

    for (const auto& phrase : exactPhrasesLower) {
        std::string cleaned = sanitizeFtsToken(phrase);
        if (!cleaned.empty()) {
            appendPiece("\"" + cleaned + "\"");
        }
    }
    for (const auto& term : freeTermsLower) {
        std::string cleaned = sanitizeFtsToken(term);
        if (cleaned.empty()) continue;
        // Split any inner spaces into prefix-matched tokens
        size_t pos = 0;
        while (pos < cleaned.size()) {
            while (pos < cleaned.size() && cleaned[pos] == ' ') ++pos;
            if (pos >= cleaned.size()) break;
            size_t end = pos;
            while (end < cleaned.size() && cleaned[end] != ' ') ++end;
            std::string sub = cleaned.substr(pos, end - pos);
            if (!sub.empty()) {
                appendPiece(sub + "*");
            }
            pos = end;
        }
    }
    return out;
}

} // namespace folio
