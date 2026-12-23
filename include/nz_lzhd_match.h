// nz_lzhd_match.h -- what the lzhd compressors' source files share internally:
// the word loads, the match compare, the offset classes and the pieces of the
// -cdp/-cdP/-cDp/-cDP match side (nz_lzhd_parallel.cpp).
#pragma once
#include "nz_lzhd_encoder.h"

#include <cstring>

namespace nzr::lzhd_enc {

inline std::uint32_t LoadU32(const std::uint8_t* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
inline std::uint16_t LoadU16(const std::uint8_t* p) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }
inline std::uint32_t BitLen1(std::uint32_t v) {   // 31 - clz(v), 0 for v == 0 (the original's masked bsr)
    return v != 0u ? 31u - static_cast<std::uint32_t>(__builtin_clz(v)) : 0u;
}

// The word-wise compare every matcher here uses: bytes equal from `a`/`b` up to
// `limit` (exclusive, on `a`), counted the original's way (whole words, then the
// low half / low byte tests on the differing word).
inline std::uint32_t MatchLen(const std::uint8_t* a, const std::uint8_t* b, const std::uint8_t* limit) {
    const std::uint8_t* s = a;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    // 8 bytes at a time while a whole 8-byte word fits before `limit` (issue #3
    // item 3): the first differing byte, which is what the word tests below
    // find, so the same length; and no read further past `limit` than theirs.
    while (limit - s >= 8) {
        std::uint64_t x, y;
        std::memcpy(&x, s, 8); std::memcpy(&y, b, 8);
        if (x != y) return static_cast<std::uint32_t>(s - a) + (static_cast<std::uint32_t>(__builtin_ctzll(x ^ y)) >> 3);
        s += 8; b += 8;
    }
#endif
    for (;;) {
        if (limit <= s) return static_cast<std::uint32_t>(limit - a);
        const std::uint32_t x = LoadU32(s) ^ LoadU32(b);
        if (x != 0u) {
            const bool lo0 = (x & 0xffffu) == 0u;
            const std::uint8_t* stop = s + (lo0 ? 2u : 0u) + ((((x >> (lo0 ? 16u : 0u)) & 0xffu) == 0u) ? 1u : 0u);
            if (limit < stop) stop = limit;
            return static_cast<std::uint32_t>(stop - a);
        }
        s += 4; b += 4;
    }
}

// How much longer than 4 a match must be for its distance, -cd and -cD.
inline std::uint32_t LzOffsetClass(std::uint32_t d) { return (0x4ffu < d ? 1u : 0u) + (0x63ffu < d ? 1u : 0u); }
inline std::uint32_t HdsOffsetClass(std::uint32_t d) {
    return (0x3ffu < d ? 1u : 0u) + (0x3fffu < d ? 1u : 0u) + (0x7fffffu < d ? 1u : 0u);
}

constexpr std::uint32_t kHdsK = 0x104070bu;   // -cD's rolling hash multiplier
const std::uint32_t* HdsOutTable();           // DAT_08171d40: c * K^256

// FUN_0805c530 (nz_lzhd_encoder.cpp).
std::uint32_t ProbeLong(Finder& f, const std::uint8_t* base, std::uint32_t size, std::uint32_t pos,
                        std::uint32_t vend, std::uint32_t remaining, std::uint32_t h, std::uint32_t& off);

// Where the first round of finder jobs stops in the `p` variants: 4/5 of the chunk.
inline std::uint32_t LazyLimit(std::uint32_t n) {
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(n) * 0xcccccccdu) >> 32u) & 0xfffffffcu;
}
std::uint32_t OptLimit(std::uint32_t n, bool lzhds);   // ... and in the `P` ones, 3/4

// Fill State::matches for the `n` bytes at the window cursor.
void FindMatchesLz(State& st, std::uint32_t n, std::uint32_t limit);
void FindMatchesHds(State& st, std::uint32_t n, std::uint32_t limit);

// `threads` counts the caller; null when that leaves nobody else.
std::shared_ptr<Crew> MakeCrew(unsigned threads);

// The `P` variants' chosen path, step by step.
class OptPath {
public:
    struct Step { std::uint32_t sel, len; bool literal; };
    void Begin(State& st, std::uint32_t n, bool lzhds);
    Step Next(std::uint32_t at);   // the step that starts at byte `at` of the chunk
private:
    void Round(std::uint32_t at, std::uint32_t len, std::uint32_t extra, bool fresh);
    State* st_ = nullptr;
    std::uint32_t n_ = 0, pos_ = 0, limit_ = 0, seg_ = 0, cur_ = 0;
    bool lzhds_ = false;
    std::uint8_t lens_[256];
};

}  // namespace nzr::lzhd_enc
