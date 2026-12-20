#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NativeRandom — Phase 34.5-06 (REVIEW R-25, R-44)
//
// In-house random numbers so a render gives the same bytes on every compiler
// and standard library. std::mt19937 itself is portable, but the
// std::*_distribution classes and std::shuffle are not: libstdc++, libc++
// and MSVC turn the same engine output into different values.
//
//   Rng          xoshiro256** seeded through SplitMix64 (Vigna, public domain)
//   bounded(n)   unbiased integer in [0, n) (Lemire's multiply + rejection)
//   shuffle      Fisher–Yates from the back, using bounded()
//   content_seed FNV-1a 64 over the float bit patterns of a buffer, so the
//                same input always gets the same seed (all supported targets
//                are little-endian IEEE-754, so the bytes match everywhere)
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp::ar_rand {

class Rng {
public:
    explicit Rng(std::uint64_t seed) noexcept
    {
        std::uint64_t x = seed;
        for (auto& w : s_) w = splitmix64(x);
    }

    std::uint64_t next_u64() noexcept
    {
        const std::uint64_t result = rotl(s_[1] * 5u, 7) * 9u;
        const std::uint64_t t      = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3]  = rotl(s_[3], 45);
        return result;
    }

    /** Uniform double in [0, 1) with 53 random bits. */
    double uniform01() noexcept
    {
        return (double) (next_u64() >> 11) * 0x1.0p-53;
    }

    /** Uniform double in [a, b). */
    double uniform(double a, double b) noexcept { return a + (b - a) * uniform01(); }

    /** Unbiased integer in [0, n); n == 0 returns 0. */
    std::uint64_t bounded(std::uint64_t n) noexcept
    {
        if (n == 0) return 0;
        std::uint64_t hi, lo;
        mul128(next_u64(), n, hi, lo);
        if (lo < n) {
            const std::uint64_t t = (0 - n) % n;
            while (lo < t) mul128(next_u64(), n, hi, lo);
        }
        return hi;
    }

private:
    std::uint64_t s_[4] {};

    static std::uint64_t rotl(std::uint64_t x, int k) noexcept
    {
        return (x << k) | (x >> (64 - k));
    }

    // 64 × 64 → 128-bit product without __int128 (MSVC has none).
    static void mul128(std::uint64_t a, std::uint64_t b,
                       std::uint64_t& hi, std::uint64_t& lo) noexcept
    {
        const std::uint64_t a_lo = a & 0xffffffffu, a_hi = a >> 32;
        const std::uint64_t b_lo = b & 0xffffffffu, b_hi = b >> 32;
        const std::uint64_t p0 = a_lo * b_lo;
        const std::uint64_t p1 = a_lo * b_hi;
        const std::uint64_t p2 = a_hi * b_lo;
        const std::uint64_t p3 = a_hi * b_hi;
        const std::uint64_t mid = (p0 >> 32) + (p1 & 0xffffffffu) + (p2 & 0xffffffffu);
        lo = (mid << 32) | (p0 & 0xffffffffu);
        hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    }

    static std::uint64_t splitmix64(std::uint64_t& x) noexcept
    {
        std::uint64_t z = (x += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
};

/** Fisher–Yates shuffle; the same seed gives the same order everywhere. */
template <class T>
void shuffle(std::vector<T>& v, Rng& rng)
{
    for (std::size_t i = v.size(); i > 1; --i) {
        const auto j = (std::size_t) rng.bounded((std::uint64_t) i);
        using std::swap;
        swap(v[i - 1], v[j]);
    }
}

namespace detail {
constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ull;
constexpr std::uint64_t kFnvPrime  = 0x100000001b3ull;

inline void fnv_bytes(std::uint64_t& h, const void* data, std::size_t n) noexcept
{
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= kFnvPrime;
    }
}
} // namespace detail

/** FNV-1a 64 of a string (used to give each op its own seed). */
inline std::uint64_t hash_string(std::string_view s) noexcept
{
    std::uint64_t h = detail::kFnvOffset;
    detail::fnv_bytes(h, s.data(), s.size());
    return h;
}

/** FNV-1a 64 over the shape and float bit patterns of a buffer. */
inline std::uint64_t content_seed(const juce::AudioBuffer<float>& buf) noexcept
{
    std::uint64_t h = detail::kFnvOffset;
    const std::int32_t shape[2] = { buf.getNumChannels(), buf.getNumSamples() };
    detail::fnv_bytes(h, shape, sizeof shape);
    for (int c = 0; c < buf.getNumChannels(); ++c)
        detail::fnv_bytes(h, buf.getReadPointer(c),
                          sizeof(float) * (std::size_t) buf.getNumSamples());
    return h;
}

} // namespace autoremix::dsp::ar_rand
