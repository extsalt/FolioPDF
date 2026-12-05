#include "core/SimdKernels.hpp"

#include <algorithm>
#include <cstring>

#if defined(FOLIO_HAS_X86_ASM)
extern "C" {
uint32_t asm_detect_cpu_features() noexcept;
uint64_t asm_crc32c_hw(uint64_t seed, const uint8_t* data, size_t len) noexcept;
void asm_avx2_lowercase_ascii(const uint8_t* src, uint8_t* dst, size_t len) noexcept;
int asm_avx2_ci_contains(const char* hay, size_t hlen, const char* needle_lower, size_t nlen) noexcept;
void asm_avx2_invert_bgra_page(uint8_t* pixels, size_t byte_len) noexcept;
}
#endif

namespace folio::simd {

namespace {

inline uint8_t foldAscii(uint8_t c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<uint8_t>(c | 0x20u) : c;
}

uint64_t fnv1aFallback(uint64_t seed, const uint8_t* data, size_t len) noexcept {
    uint64_t h = seed ^ 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

bool containsCiScalar(std::string_view hay, std::string_view needleLower) noexcept {
    if (needleLower.empty()) return true;
    if (hay.size() < needleLower.size()) return false;
    const size_t limit = hay.size() - needleLower.size() + 1;
    const uint8_t first = static_cast<uint8_t>(needleLower[0]);
    for (size_t i = 0; i < limit; ++i) {
        if (foldAscii(static_cast<uint8_t>(hay[i])) != first) continue;
        bool ok = true;
        for (size_t j = 1; j < needleLower.size(); ++j) {
            if (foldAscii(static_cast<uint8_t>(hay[i + j])) != static_cast<uint8_t>(needleLower[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

} // namespace

CpuFeatures cpuFeatures() noexcept {
    static const CpuFeatures cached = []() noexcept {
        CpuFeatures f{};
#if defined(FOLIO_HAS_X86_ASM)
        const uint32_t bits = asm_detect_cpu_features();
        f.sse42 = (bits & 1u) != 0;
        f.avx2 = (bits & 2u) != 0;
#endif
        return f;
    }();
    return cached;
}

uint64_t hash64(std::string_view data, uint64_t seed) noexcept {
#if defined(FOLIO_HAS_X86_ASM)
    if (cpuFeatures().sse42) {
        uint64_t h = asm_crc32c_hw(seed, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        // Mix with SplitMix64 finalizer so 64-bit distribution is uniform
        h ^= h >> 30;
        h *= 0xBF58476D1CE4E5B9ULL;
        h ^= h >> 27;
        h *= 0x94D049BB133111EBULL;
        h ^= h >> 31;
        return h;
    }
#endif
    return fnv1aFallback(seed, reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

void toLowerAscii(const char* src, char* dst, size_t len) noexcept {
    if (len == 0) return;
#if defined(FOLIO_HAS_X86_ASM)
    if (cpuFeatures().avx2 && len >= 32) {
        asm_avx2_lowercase_ascii(reinterpret_cast<const uint8_t*>(src),
                                 reinterpret_cast<uint8_t*>(dst), len);
        return;
    }
#endif
    for (size_t i = 0; i < len; ++i) {
        dst[i] = static_cast<char>(foldAscii(static_cast<uint8_t>(src[i])));
    }
}

std::string toLowerAsciiString(std::string_view text) {
    std::string out;
    out.resize(text.size());
    toLowerAscii(text.data(), out.data(), text.size());
    return out;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needleLower) noexcept {
    if (needleLower.empty()) return true;
    if (haystack.size() < needleLower.size()) return false;
#if defined(FOLIO_HAS_X86_ASM)
    if (cpuFeatures().avx2 && haystack.size() >= 32) {
        return asm_avx2_ci_contains(haystack.data(), haystack.size(),
                                    needleLower.data(), needleLower.size()) != 0;
    }
#endif
    return containsCiScalar(haystack, needleLower);
}

void invertBgraPage(uint8_t* pixels, size_t byteLen) noexcept {
    if (!pixels || byteLen == 0) return;
#if defined(FOLIO_HAS_X86_ASM)
    if (cpuFeatures().avx2 && byteLen >= 32) {
        asm_avx2_invert_bgra_page(pixels, byteLen);
        return;
    }
#endif
    for (size_t i = 0; i + 3 < byteLen; i += 4) {
        pixels[i + 0] ^= 0xFFu;
        pixels[i + 1] ^= 0xFFu;
        pixels[i + 2] ^= 0xFFu;
    }
}

bool hasPdfSignature(const uint8_t* data, size_t len) noexcept {
    if (!data || len < 5) return false;
    const size_t scanLen = std::min<size_t>(len, 1024);
    for (size_t i = 0; i + 5 <= scanLen; ++i) {
        if (data[i] == '%' && data[i + 1] == 'P' && data[i + 2] == 'D' &&
            data[i + 3] == 'F' && data[i + 4] == '-') {
            return true;
        }
    }
    return false;
}

} // namespace folio::simd
