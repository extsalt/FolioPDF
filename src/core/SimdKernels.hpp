#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace folio::simd {

struct CpuFeatures {
    bool sse42 = false;
    bool avx2 = false;
};

/// Returns detected x86-64 SIMD capabilities (cached once on first call).
CpuFeatures cpuFeatures() noexcept;

/// Hardware CRC32C (or portable fallback) 64-bit hash for paths/cache keys.
uint64_t hash64(std::string_view data, uint64_t seed = 0x9E3779B97F4A7C15ULL) noexcept;

/// Fast branchless ASCII lowercase conversion (src and dst may alias).
void toLowerAscii(const char* src, char* dst, size_t len) noexcept;

/// Convenience helper returning lowercase ASCII string.
std::string toLowerAsciiString(std::string_view text);

/// Substring search where `needleLower` MUST already be ASCII lowercased.
bool containsCaseInsensitive(std::string_view haystack, std::string_view needleLower) noexcept;

/// Fast BGRA32 pixel RGB inversion for instant dark-mode PDF page rendering.
void invertBgraPage(uint8_t* pixels, size_t byteLen) noexcept;

/// Fast verification of %PDF- signature in first 1024 bytes of a file buffer.
bool hasPdfSignature(const uint8_t* data, size_t len) noexcept;

} // namespace folio::simd
