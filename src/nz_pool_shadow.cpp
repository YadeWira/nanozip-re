// nz_pool_shadow.cpp -- see nz_pool_shadow.h. The BWT part is A transliteration of FUN_0807da90 (serial
// path) and the callees that write the pool, over 32-bit offsets into the
// pool image so that the original's pointer arithmetic, unaligned reads and
// overlapping copies behave the same.
//
// What is replayed literally:
//   - the reversal and the 1 KB circular wrap (byte by byte, as rep movsb);
//   - the count tables at cnt (memset 0x41000, the 16-bit class-0 histogram,
//     the three per-class first-byte tables, their prefix sums and the
//     decrements of the class-0 placement);
//   - the class-0 bucket sort: FUN_08077820 (3-way radix quicksort on 4-byte
//     words read backwards, insertion sort below 0x14 comparing five words,
//     stops at depth 20 bytes) with its explicit stack shared by all pending
//     buckets, and FUN_080776f0 (the shell sort it falls back to when that
//     stack passes 0x1fd entries) -- the order of ties beyond 20 bytes, which
//     is what survives in the SA area, depends on both;
//   - the induction of classes 1..3 (`*bucket[buf[v]]++ = v + 1`, skipping
//     n-1);
//   - the 4-way merge's control flow: segments, the gap check and FUN_0807b960
//     (the compaction that memmoves the class lists up against class 3), the
//     tie groups copied into the L area as scratch, the tail phase, and the
//     20 zero words after the SA.
// What is computed instead of replayed:
//   - the L column and the primary index: the merge produces the rotation
//     order, so the final L region is the BWT of the block whatever the sort
//     of each tie group did on the side (checked against the original);
//   - the deep sorts of tie groups (FUN_0807cb60 via FUN_080803b0 and the
//     tail) work on a copy on the original's stack unless the group holds more
//     than 0x10000 entries; only then do they reorder pool memory in place.
//     That case, and blocks under 1 KB (sorted in place by FUN_0807cb60 from
//     the start), are reported as unsupported (return value kUnsupported).
#include "nz_pool_shadow.h"

#include <algorithm>
#include <cstdio>
#include <new>
#include "nz_env.h"
#include <cstring>
#include <memory>
#include <vector>

namespace nzr::bwtemu {
namespace {

constexpr std::uint32_t kUnsupported = 0xfffffffeu;

struct Img {
    std::uint8_t* m;
    std::uint32_t rd(std::uint32_t o) const { std::uint32_t v; std::memcpy(&v, m + o, 4); return v; }
    void wr(std::uint32_t o, std::uint32_t v) { std::memcpy(m + o, &v, 4); }
    std::uint8_t b(std::uint32_t o) const { return m[o]; }
    void wb(std::uint32_t o, std::uint8_t v) { m[o] = v; }
    std::uint16_t h(std::uint32_t o) const { std::uint16_t v; std::memcpy(&v, m + o, 2); return v; }
};

// The FUN_08077820 job object: count at +0x1c, entries (n, key, arr) from +0x20,
// the depth stop at +0x1820.
struct SortJob {
    std::uint32_t cnt = 0;
    std::uint32_t e[600][3];
    std::uint32_t stop = 0;
    void push(std::uint32_t n, std::uint32_t k, std::uint32_t a) {
        e[cnt][0] = n; e[cnt][1] = k; e[cnt][2] = a; ++cnt;
    }
};

// The five-word compare of FUN_08077820/FUN_080776f0: key of entry x is the
// u32 at key+x, then key+x-4 ... key+x-16. True when x sorts before y.
inline bool Less5(const Img& M, std::uint32_t key, std::uint32_t x, std::uint32_t y) {
    for (std::uint32_t d = 0; d < 20u; d += 4u) {
        const std::uint32_t a = M.rd(key + x - d), b = M.rd(key + y - d);
        if (a != b) return a < b;
    }
    return false;
}

struct Gaps {   // FUN_080760c0's table
    std::uint32_t v[21];
    constexpr Gaps() : v() {
        v[0] = 1;
        for (int i = 1; i < 20; ++i) v[i] = v[i - 1] * 3u + 1u;
        v[20] = 0xffffffffu;
    }
};
constexpr Gaps kGaps{};
#define g_gaps kGaps.v
inline void InitGaps() {}

// FUN_080776f0: shell sort of arr[0..n) with the five-word compare.
void ShellSort(Img& M, std::uint32_t n, std::uint32_t key, std::uint32_t arr) {
    if (n < 2u) return;
    int g = 1;
    if (g_gaps[1] < n) {
        do { ++g; } while (g_gaps[g] < n);
    }
    do {
        --g;
        const std::uint32_t h = g_gaps[g];
        for (std::uint32_t i = h; i < n; ++i) {
            const std::uint32_t v = M.rd(arr + 4u * i);
            std::uint32_t j = i;
            while (j >= h) {
                const std::uint32_t w = M.rd(arr + 4u * (j - h));
                if (!Less5(M, key, v, w)) break;
                M.wr(arr + 4u * j, w);
                j -= h;
            }
            M.wr(arr + 4u * j, v);
        }
    } while (g != 0);
}

// The element-wise block swap the original unrolls (swap a[i] <-> b[i], i up).
inline void VecSwap(Img& M, std::uint32_t a, std::uint32_t b, std::uint32_t k) {
    for (std::uint32_t i = 0; i < k; ++i) {
        const std::uint32_t t = M.rd(a + 4u * i);
        M.wr(a + 4u * i, M.rd(b + 4u * i));
        M.wr(b + 4u * i, t);
    }
}

// FUN_08077820, serial mode (mode 2: never hands work back to the job list).
void Sort0(Img& M, SortJob& J, std::uint32_t n, std::uint32_t key, std::uint32_t arr) {
    auto K = [&](std::uint32_t slot) { return M.rd(key + M.rd(slot)); };
    for (;;) {
        // LAB_0807785a
        while (n < 0x14u) {
            bool part = false;
            while (1u < n) {
                // insertion sort, five-word compare
                for (std::uint32_t i = 1; i < n; ++i) {
                    const std::uint32_t x = M.rd(arr + 4u * i);
                    std::uint32_t j = i;
                    while (j > 0u) {
                        const std::uint32_t y = M.rd(arr + 4u * (j - 1u));
                        if (!Less5(M, key, x, y)) break;
                        M.wr(arr + 4u * j, y);
                        --j;
                    }
                    M.wr(arr + 4u * j, x);
                }
                if (J.cnt == 0u) return;
                --J.cnt;
                n = J.e[J.cnt][0]; key = J.e[J.cnt][1]; arr = J.e[J.cnt][2];
                if (0x13u < n) { part = true; break; }
            }
            if (part) break;
            if (J.cnt == 0u) return;
            --J.cnt;
            n = J.e[J.cnt][0]; key = J.e[J.cnt][1]; arr = J.e[J.cnt][2];
        }
        // LAB_08077a09: pivot
        std::uint32_t c = arr + 4u * (n - 1u);   // piVar9
        std::uint32_t uVar4 = n >> 1;
        std::uint32_t uVar5 = K(c);
        std::uint32_t uVar7 = K(arr + 4u * uVar4);
        std::uint32_t uVar2 = K(arr);
        if (uVar7 < uVar2) {
            if (uVar7 < uVar5) { uVar7 = uVar5; if (uVar2 < uVar5) uVar7 = uVar2; }
        } else if (uVar5 < uVar7) { uVar7 = uVar5; if (uVar5 < uVar2) uVar7 = uVar2; }
        std::uint32_t a_eq = arr;   // local_14
        std::uint32_t b = arr;      // piVar6
        std::uint32_t d_eq = c;     // local_18
        std::uint32_t piv = uVar7;  // local_3c
        if (n >= 0x80u) {
            uVar5 = K(arr + 4u * ((n >> 4) + uVar4));
            uVar2 = K(arr + 4u * ((n >> 3) + uVar4));
            std::uint32_t u4 = K(arr + 4u * (uVar4 + (n >> 2)));
            if (uVar2 < u4) {
                if (uVar2 < uVar5) { uVar2 = u4; if (uVar5 < u4) uVar2 = uVar5; }
            } else if (uVar5 < uVar2) { uVar2 = u4; if (u4 < uVar5) uVar2 = uVar5; }
            uVar5 = K(arr + 4u * (n >> 4));
            piv = K(arr + 4u * (n >> 3));
            u4 = K(arr + 4u * (n >> 2));
            if (piv < u4) {
                if (piv < uVar5) { piv = u4; if (uVar5 < u4) piv = uVar5; }
            } else if (uVar5 < piv) { piv = u4; if (u4 < uVar5) piv = uVar5; }
            bool take7 = true;
            if (piv < uVar7) {
                if (uVar2 <= piv) take7 = false;
                else { piv = uVar2; if (uVar2 <= uVar7) take7 = false; }
            } else {
                if (piv <= uVar2) take7 = false;
                else { piv = uVar2; if (uVar7 <= uVar2) take7 = false; }
            }
            if (take7) piv = uVar7;
        }
        // partition (LAB_08077b8b ... LAB_08077bea)
        for (;;) {
            // B8B
            std::uint32_t v = K(b);
            bool to_bea = false, to_bd8 = false;
            if (piv <= v) {
                if (v != piv) {
                    bool b50 = false;
                    for (;;) {
                        const std::uint32_t w = K(c);
                        if (w <= piv) {
                            if (w < piv) { b50 = true; break; }
                            const std::uint32_t t = M.rd(d_eq);
                            M.wr(d_eq, M.rd(c));
                            d_eq -= 4u;
                            M.wr(c, t);
                        }
                        const bool stop = c <= b;
                        c -= 4u;
                        if (stop) { d_eq += 4u; to_bea = true; break; }
                    }
                    if (to_bea) break;
                    if (b50) {
                        if (c <= b) break;   // goto BEA
                        const std::uint32_t t = M.rd(b);
                        M.wr(b, M.rd(c));
                        M.wr(c, t);
                        c -= 4u;
                    }
                } else {
                    const std::uint32_t t = M.rd(a_eq);
                    M.wr(a_eq, M.rd(b));
                    a_eq += 4u;
                    M.wr(b, t);
                }
            }
            // B80
            const bool stop = c <= b;
            b += 4u;
            if (stop) { to_bd8 = true; }
            if (to_bd8) { d_eq += 4u; break; }
        }
        // BEA
        const std::uint32_t X = (b - arr) >> 2;          // uVar7
        const std::uint32_t iVar3 = (a_eq - arr) >> 2;
        const std::uint32_t iVar12 = (d_eq - arr) >> 2;
        const std::uint32_t less = X - iVar3;            // uVar5
        std::uint32_t s = std::min(less, X);
        if (s != 0u) VecSwap(M, arr, arr + 4u * (X - s), s);
        const std::uint32_t right_eq = n - iVar12;        // uVar2
        const std::uint32_t greater = iVar12 - ((c + 4u - arr) >> 2);   // uVar4
        s = std::min(greater, right_eq);
        if (s != 0u) VecSwap(M, arr + 4u * X, arr + 4u * (n - s), s);
        const std::uint32_t eq = right_eq + iVar3;
        const std::uint32_t lo_eq = less + eq;
        const std::uint32_t gt = n - lo_eq;
        if (1u < eq && key - 4u != J.stop) J.push(eq, key - 4u, arr + 4u * less);
        if (gt < less) {
            if (1u < gt) J.push(gt, key, arr + 4u * lo_eq);
            n = less;
        } else {
            if (1u < less) J.push(less, key, arr);
            arr = arr + 4u * lo_eq;
            n = gt;
        }
        while (0x1fdu < J.cnt) {
            ShellSort(M, n, key, arr);
            --J.cnt;
            n = J.e[J.cnt][0]; key = J.e[J.cnt][1]; arr = J.e[J.cnt][2];
        }
    }
}

// FUN_08078020 (serial: the single job drains its whole stack).
void RunJob(Img& M, SortJob& J) {
    if (J.cnt == 0u) return;
    --J.cnt;
    Sort0(M, J, J.e[J.cnt][0], J.e[J.cnt][1], J.e[J.cnt][2]);
}

// FUN_0807b960: packs the lists of classes 2, 1, 0 up against class 3's head.
// P: four list pointers (any order; the class of each is read from its head
// entry), R: remaining counts by class. Returns class 0's pointer.
std::uint32_t Compact(Img& M, std::uint32_t P[4], const std::uint32_t R[4]) {
    int idx[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) idx[M.rd(P[i]) & 3u] = i;
    std::uint32_t at = P[idx[3]];
    for (int c = 2; c >= 0; --c) {
        at -= R[c] * 4u;
        if (P[idx[c]] != at) {
            std::memmove(M.m + at, M.m + P[idx[c]], (std::size_t)R[c] * 4u);
        }
        P[idx[c]] = at;
    }
    return P[idx[0]];
}

// Rotation order of the reversed block (key of e: buf[e-1], buf[e-2], ...,
// circular), as the merge produces it: by prefix doubling over the forward
// block (the rotation starting at (n-e)%n).
void RotationOrder(const std::uint8_t* buf, std::uint32_t n, std::vector<std::uint32_t>& sa,
                   std::vector<std::uint32_t>& rank) {
    // forward block f[i] = buf[n-1-i]; rotation of e = forward rotation (n-e)%n
    std::vector<std::uint32_t> rk(n), tmp(n), sa2(n), cnt;
    sa.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) rk[i] = buf[n - 1u - i];
    // initial sort by first byte
    cnt.assign(257, 0);
    for (std::uint32_t i = 0; i < n; ++i) ++cnt[rk[i] + 1u];
    for (int i = 1; i < 257; ++i) cnt[i] += cnt[i - 1];
    for (std::uint32_t i = 0; i < n; ++i) sa[cnt[rk[i]]++] = i;
    std::uint32_t classes = 256;
    for (std::uint32_t k = 1; k < n; k <<= 1) {
        // sort by (rk[i], rk[i+k]) using the order of sa shifted
        for (std::uint32_t i = 0; i < n; ++i) sa2[i] = (sa[i] + n - (k % n)) % n;
        cnt.assign(classes + 1u, 0);
        for (std::uint32_t i = 0; i < n; ++i) ++cnt[rk[i] + 1u];
        for (std::uint32_t i = 1; i <= classes; ++i) cnt[i] += cnt[i - 1];
        for (std::uint32_t i = 0; i < n; ++i) sa[cnt[rk[sa2[i]]]++] = sa2[i];
        tmp[sa[0]] = 0;
        std::uint32_t c = 0;
        for (std::uint32_t i = 1; i < n; ++i) {
            const std::uint32_t a = sa[i], p = sa[i - 1];
            if (rk[a] != rk[p] || rk[(a + k) % n] != rk[(p + k) % n]) ++c;
            tmp[a] = c;
        }
        rk.swap(tmp);
        classes = c + 1u;
        if (classes == n) break;
    }
    // map forward rotation i back to e = (n - i) % n
    // rank by e (equal rotations share it)
    rank.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) rank[(n - i) % n] = rk[i];
    for (std::uint32_t i = 0; i < n; ++i) sa[i] = (n - sa[i]) % n;
}

}  // namespace

std::uint32_t OrigBwtEmu(std::uint8_t* pool, std::uint32_t pool_size, std::uint32_t in_off,
                         std::uint32_t n, bool stop_at_merge, const std::uint8_t* Lcol,
                         std::uint32_t Lprimary) {
    (void)pool_size;
    InitGaps();
    Img M{pool};
    const std::uint32_t buf = in_off;
    const std::uint32_t cnt = in_off + ((n + 0x400u + 7u) & ~7u);
    const std::uint32_t sa = cnt + 0x100000u;
    if (n < 2u) {
        if (n != 0u) {
            M.wr(sa, 0);
            M.wb(buf + 0x400u + n, M.b(buf));
            return 0;
        }
        return 0;
    }
    // reverse
    for (std::uint32_t lo = buf, hi = buf + n - 1u; lo < hi; ++lo, --hi) {
        const std::uint8_t t = M.b(lo); M.wb(lo, M.b(hi)); M.wb(hi, t);
    }
    // wrap: rep movsb forward then backward
    for (std::uint32_t i = 0; i < 0x400u; ++i) M.wb(buf + n + i, M.b(buf + i));
    for (std::uint32_t i = 0; i < 0x400u; ++i) M.wb(buf - 1u - i, M.b(buf + n - 1u - i));
    if (n < 0x400u) {   // FUN_0807cb60 sorts the whole block in place: only L is replayed
        if (Lcol != nullptr) std::memcpy(M.m + buf + n + 0x400u, Lcol, n);
        return kUnsupported;
    }

    const std::uint32_t n0 = (n + 3u) >> 2;   // uVar13
    std::memset(M.m + cnt, 0, 0x41000u);
    auto inc = [&](std::uint32_t o) { M.wr(o, M.rd(o) + 1u); };
    {
        std::uint32_t u24 = M.b(buf - 2u);
        std::uint32_t p = buf - 1u;
        for (std::uint32_t q = n >> 2; q != 0u; --q) {
            const std::uint32_t b3 = M.b(p);
            inc(cnt + 0x40400u + 4u * M.b(p + 1u));
            inc(cnt + 4u * (u24 + b3 * 0x100u));
            u24 = M.b(p + 3u);
            inc(cnt + 0x40800u + 4u * M.b(p + 2u));
            inc(cnt + 0x40c00u + 4u * u24);
            p += 4u;
        }
        std::uint32_t t14 = 0x300u;
        std::uint32_t t43 = (std::uint32_t)M.b(p - 1u) << 8;
        for (std::uint32_t j = 0; j < (n & 3u); ++j) {
            const std::uint32_t bb = M.b(p++);
            t14 = ((t14 + 0x100u) & 0x300u) | bb;
            t43 = (t43 >> 8) | (bb << 8);
            inc(cnt + 0x40000u + 4u * t14);
            if (t14 <= 0xffu) inc(cnt + 4u * t43);
        }
    }
    // inclusive prefix of the 16-bit table until it reaches n0
    std::uint32_t pend = cnt + 4u;   // puVar26
    {
        std::uint32_t s = M.rd(cnt);
        while (s < n0) {
            s += M.rd(pend);
            M.wr(pend, s);
            pend += 4u;
        }
    }
    // class-0 placement, positions descending
    for (std::uint32_t v = 4u * n0; v != 0u;) {
        v -= 4u;
        const std::uint32_t slot = cnt + 4u * M.h(buf + v - 2u);
        const std::uint32_t c = M.rd(slot) - 1u;
        M.wr(slot, c);
        M.wr(sa + 4u * c, v);
    }
    // bucket sort of class 0
    {
        std::unique_ptr<SortJob> Jp(new SortJob);
        SortJob& J = *Jp;
        J.cnt = 0;
        J.stop = buf - 0x18u;
        const std::uint32_t key = buf - 4u;
        if (1u < n0) {
            std::uint32_t p = pend - 4u;
            std::uint32_t end = n0;
            std::uint32_t start;
            do {
                start = M.rd(p);
                p -= 4u;
                if (1u < end - start) {
                    J.push(end - start, key, sa + 4u * start);
                    if (J.cnt >= 0x100u) RunJob(M, J);
                }
                end = start;
            } while (1u < start);
        }
        RunJob(M, J);
        RunJob(M, J);
    }
    // induction of classes 1..3
    std::uint32_t L30[4];
    L30[0] = sa;
    {
        std::uint32_t s = n0;
        if (n0 < n) {
            std::uint32_t p = cnt + 0x40400u;
            do {
                const std::uint32_t t = M.rd(p);
                M.wr(p, s);
                p += 4u;
                s += t;
            } while (s < n);
        }
        std::uint32_t rp = sa;   // puVar26: read pointer into class c-1's list
        std::uint32_t tab = cnt + 0x40000u;
        std::uint32_t bucket[256];
        for (std::uint32_t c = 1; c <= 3u; ++c) {
            L30[c] = sa + 4u * M.rd(tab + 0x400u);
            for (int bb = 255; bb >= 0; --bb) bucket[bb] = sa + 4u * M.rd(tab + 0x400u + 4u * bb);
            std::uint32_t left = ((n + 3u) - c) >> 2;
            auto place = [&](std::uint32_t e) {
                const std::uint8_t by = M.b(buf + e);
                M.wr(bucket[by], e + 1u);
                bucket[by] += 4u;
            };
            if ((n & 3u) == c) {
                const std::uint32_t last = n - 1u;
                std::uint32_t q = rp;
                for (;;) {
                    const std::uint32_t e = M.rd(q);
                    q += 4u;
                    if (e == last) break;
                    place(e);
                }
                left = (left + 1u) - ((q - rp) >> 2);
                rp = q;
            }
            for (std::uint32_t i = 0; i < left; ++i) {
                place(M.rd(rp));
                rp += 4u;
            }
            tab += 0x400u;
        }
    }
    if (stop_at_merge) return 0;

    // ---- the merge (LAB_0807ebef) ----
    for (std::uint32_t i = 0; i < 20u; ++i) M.wr(sa + 4u * (n + i), 0);
    const std::uint32_t Lstart = buf + n + 0x400u;
    std::uint32_t H[4] = {L30[0], L30[1], L30[2], L30[3]};
    std::uint32_t R[4];
    R[0] = (L30[1] - L30[0]) >> 2;
    R[1] = (L30[2] - L30[1]) >> 2;
    R[2] = (L30[3] - L30[2]) >> 2;
    R[3] = n - ((L30[3] - sa) >> 2);
    std::uint32_t C[4] = {0, 0, 0, 0}, S[4] = {0, 0, 0, 0}, T[4] = {0, 0, 0, 0};
    std::uint32_t Lp = Lstart, prev = 0;
    std::uint32_t cntdown = 0, tw = 0;
    bool unsupported = false;
    const std::uint32_t kb = buf - 4u;
    auto lessE = [&](std::uint32_t x, std::uint32_t y) { return Less5(M, kb, x, y); };
    auto w14 = [&](std::uint32_t e) { return M.rd(buf + e - 0x14u); };

    for (;;) {
        // ED97: insertion sort of the heads
        C[M.rd(H[0]) & 3u] = H[0];
        for (int i = 1; i < 4; ++i) {
            const std::uint32_t x = H[i];
            const std::uint32_t ex = M.rd(x);
            C[ex & 3u] = x;
            int j = i;
            while (j > 0 && lessE(ex, M.rd(H[j - 1]))) { H[j] = H[j - 1]; --j; }
            H[j] = x;
        }
        const std::uint32_t gap = C[0] - Lp;
        if (gap <= 0xfffu) { Compact(M, H, R); continue; }
        std::uint32_t mn = std::min(std::min(R[0], R[1]), std::min(R[2], R[3]));
        mn = std::min(mn, gap);
        cntdown = mn - 2u;
        S[0] = C[0]; S[1] = C[1]; S[2] = C[2]; S[3] = C[3];
        std::uint32_t e = M.rd(H[0]);
        tw = ~w14(e);
        std::uint32_t eax = H[0];
        std::uint32_t ebx = Lp;
        enum { kSeg, kTail, kGroup } outcome = kSeg;
        std::uint32_t next74 = 0, w = 0;
        for (;;) {
            // F087
            Lp = ebx;
            H[0] = eax + 4u;
            next74 = eax + 4u;
            w = w14(e);
            bool reinsert = false;
            if (tw == w) {
                // F937: full 20-byte tie with prev?
                bool full = true;
                for (std::uint32_t d = 0x10u; d >= 4u; d -= 4u) {
                    if (M.rd(buf + e - d) != M.rd(buf + prev - d)) { full = false; break; }
                }
                if (full) {
                    if (w14(M.rd(next74)) == tw || w14(M.rd(H[1])) == tw || w14(M.rd(H[2])) == tw ||
                        prev == 0u || w14(M.rd(H[3])) == tw || cntdown + 1u <= 0xfu || e == 0u) {
                        H[0] = eax;   // FB51
                        outcome = kGroup;
                        break;
                    }
                    // the pair: prev and e
                    M.wb(ebx, M.b(buf + e));
                    C[1] = e; C[0] = prev;
                    const std::uint8_t cl = M.b(ebx), al = M.b(ebx - 1u);
                    if (cl != al) {
                        int cmp = 0;
                        for (std::uint32_t d = 0x14u; d <= 0x24u; d += 4u) {
                            const std::uint32_t a = M.rd(buf + prev - d), bb = M.rd(buf + e - d);
                            if (a != bb) { cmp = a > bb ? 1 : -1; break; }
                        }
                        if (cmp > 0) { M.wb(ebx - 1u, cl); M.wb(ebx, al); }
                        // cmp == 0: FUN_080803b0 batches the pair on its stack copy
                    }
                    reinsert = true;
                }
            }
            if (!reinsert) {
                // F0C4
                if (e == 0u) {
                    M.wb(ebx, M.b(buf));
                } else {
                    M.wb(ebx, M.b(buf + e));
                }
                if (cntdown == 0u) {
                    // F1EE
                    H[0] -= 4u;
                    bool flag = false;
                    for (int i = 0; i < 4; ++i) {
                        const std::uint32_t p = H[i];
                        const std::uint32_t c = M.rd(p) & 3u;
                        R[c] -= (p - S[c]) >> 2;
                        flag |= R[i] <= 0x7fu;
                    }
                    prev = e;
                    outcome = flag ? kTail : kSeg;
                    break;
                }
                tw = w;
                prev = e;
            }
            // REINSERT
            {
                const std::uint32_t x = M.rd(H[0]);
                if (lessE(x, M.rd(H[2]))) {
                    if (!lessE(x, M.rd(H[1]))) std::swap(H[0], H[1]);
                } else if (lessE(x, M.rd(H[3]))) {
                    const std::uint32_t t0 = H[0];
                    H[0] = H[1]; H[1] = H[2]; H[2] = t0;
                } else {
                    const std::uint32_t t0 = H[0];
                    H[0] = H[1]; H[1] = H[2]; H[2] = H[3]; H[3] = t0;
                }
            }
            eax = H[0];
            e = M.rd(eax);
            ++ebx;
            --cntdown;
        }
        if (outcome == kSeg) continue;
        if (outcome == kGroup) {
            // FB51
            const std::uint32_t k0 = M.rd(buf + e - 0x14u), k1 = M.rd(buf + e - 0x10u),
                                k2 = M.rd(buf + e - 0xcu), k3 = M.rd(buf + e - 8u),
                                k4 = M.rd(buf + e - 4u);
            auto keyeq = [&](std::uint32_t x) {
                return M.rd(buf + x - 0x14u) == k0 && M.rd(buf + x - 0x10u) == k1 &&
                       M.rd(buf + x - 0xcu) == k2 && M.rd(buf + x - 8u) == k3 &&
                       M.rd(buf + x - 4u) == k4;
            };
            std::uint32_t total = 0;
            int i = 0;
            for (; i < 4; ++i) {
                std::uint32_t p = H[i];
                const std::uint32_t c = M.rd(p) & 3u;
                C[c] = p;
                R[c] -= (p - S[c]) >> 2;
                std::uint32_t lim = R[c];
                const std::uint32_t Rc = R[c];
                std::uint32_t count = 0;
                for (;;) {
                    std::uint32_t found = 0, step = 1;
                    while (step + count <= lim && keyeq(M.rd(p + 4u * (step - 1u)))) {
                        found = step;
                        step *= 2u;
                    }
                    if (found == 0u) break;
                    count += found;
                    p += 4u * found;
                    const std::uint32_t t = count + step;
                    if (t < lim) lim = t;
                }
                if (Rc <= count + 16u) break;
                total += count;
                T[c] = count;
            }
            for (int j = i + 1; j <= 3; ++j) {
                const std::uint32_t p = H[j];
                const std::uint32_t c = M.rd(p) & 3u;
                C[c] = p;
                R[c] -= (p - S[c]) >> 2;
            }
            // FD47
            {
                const std::uint32_t c = prev & 3u;
                int j = 0;
                while ((M.rd(H[j]) & 3u) != c) ++j;
                H[j] -= 4u;
                C[c] -= 4u;
                R[c] += 1u;
                T[c] += 1u;
            }
            Lp = Lp - 1u;
            if (i <= 3) {
                outcome = kTail;
            } else {
                const std::uint32_t scr0 = (Lp + 3u) & ~3u;
                std::uint32_t at = scr0;
                std::uint32_t c = 0;
                do {
                    const std::uint32_t k = T[c];
                    if (k != 0u) {
                        std::uint32_t m = k;
                        if (c == 0u) {
                            std::memmove(M.m + at, M.m + C[0], (std::size_t)k * 4u);
                        } else {
                            if (C[0] <= at + 4u * k + 4u) {
                                Compact(M, C, R);
                                std::int32_t room = ((std::int32_t)(C[0] - at) >> 2) - 1;
                                m = std::min((std::uint32_t)room, k);
                            }
                            std::memcpy(M.m + at, M.m + C[c], (std::size_t)m * 4u);
                        }
                        C[c] += 4u * m;
                        at += 4u * m;
                        R[c] -= m;
                        T[c] = k - m;
                    }
                    c += (T[c] == 0u) ? 1u : 0u;
                } while (c <= 3u);
                H[0] = C[0]; H[1] = C[1]; H[2] = C[2]; H[3] = C[3];
                if (total + 1u > 0x10000u) unsupported = true;   // FUN_0807cb60 on the scratch
                Lp = Lp + total + 1u;
                continue;
            }
        }
        // F255: the tail
        Compact(M, H, R);
        std::uint32_t total = 0;
        for (int i = 0; i < 4; ++i) total += R[i];
        if (total > 0x10000u) unsupported = true;   // FUN_0807cb60 in place
        break;
    }
    // the L column and the primary index
    std::uint32_t primary = 0;
    if (Lcol != nullptr) {
        std::memcpy(M.m + Lstart, Lcol, n);
        primary = Lprimary;
    } else {
        std::vector<std::uint32_t> ord, rank;
        RotationOrder(M.m + buf, n, ord, rank);
        for (std::uint32_t i = 0; i < n; ++i) {
            M.wb(Lstart + i, M.b(buf + ord[i]));
            // a periodic block: rotation 0 equals others; the original reports the
            // last of them (FUN_0807cb60 moves entry 0 to the end of its group)
            if (rank[ord[i]] == rank[0]) primary = i;
        }
    }
    return unsupported ? kUnsupported : primary;
}

}  // namespace nzr::bwtemu

namespace nzr::opt_enc {

namespace {
bool ShadowDisabled() {
    const char* e = NZ_ENV("NZOPT_P14_SHADOW");
    return e != nullptr && e[0] == '0';
}
}  // namespace

bool PoolShadow::Enable(std::uint32_t block_size) {
    if (ShadowDisabled()) return false;
    const std::uint64_t pool = static_cast<std::uint64_t>(block_size) * 5u + 0x100487u;
    if (pool > kMaxPool) return false;
    bs = block_size;
    // calloc'd: the pages the passes never touch are never made resident
    try {
        nz::CallocVec(static_cast<std::size_t>(kIn + pool + 0x1000u)).swap(img);
    } catch (const std::bad_alloc&) {
        img.clear();
        return false;
    }
    alt_is_in = false;
    return true;
}

void PoolShadow::Write(std::uint64_t off, const std::uint8_t* p, std::size_t n) {
    if (img.empty() || p == nullptr || n == 0u) return;
    const std::uint64_t a = kIn + off;
    if (a >= img.size()) return;
    const std::size_t room = img.size() - static_cast<std::size_t>(a);
    std::memmove(img.data() + a, p, n < room ? n : room);
}

void PoolShadow::Bwt(const std::uint8_t* in, std::uint32_t n, const std::uint8_t* L, std::uint32_t primary) {
    if (img.empty() || n == 0u) return;
    const std::uint64_t need = kIn + ((static_cast<std::uint64_t>(n) + 0x407u) & ~static_cast<std::uint64_t>(7u)) +
                              0x100000u + static_cast<std::uint64_t>(n) * 4u + 80u;
    if (need > img.size()) return;
    Write(0, in, n);   // the block the BWT sorts sits at `in`
    nzr::bwtemu::OrigBwtEmu(img.data(), static_cast<std::uint32_t>(img.size()), kIn, n, false, L, primary);
    // FUN_080dbc30(in, in + n + 0x400, n): the L column back to the front
    std::memmove(img.data() + kIn, img.data() + kIn + n + 0x400u, n);
}

std::uint32_t* PoolShadow::BwtScratch(std::uint32_t n) {
    if (img.empty() || n < 0x400u) return nullptr;
    // the same layout and room test as Bwt(): sa = cnt + 0x100000, n words + 20
    const std::uint64_t sa = kIn + ((static_cast<std::uint64_t>(n) + 0x407u) & ~static_cast<std::uint64_t>(7u)) +
                             0x100000u;
    const std::uint64_t need = sa + static_cast<std::uint64_t>(n) * 4u + 80u;
    if (need > img.size()) return nullptr;
    return reinterpret_cast<std::uint32_t*>(img.data() + sa);
}

void PoolShadow::DumpIf(const char* tag) {
    const char* pre = NZ_ENV("NZOPT_SHADOW_DUMP");
    if (pre == nullptr || img.empty()) return;
    static int k = 0;
    char path[512];
    std::snprintf(path, sizeof path, "%s%s_%d.bin", pre, tag, k++);
    if (FILE* f = std::fopen(path, "wb")) { std::fwrite(img.data(), 1, img.size(), f); std::fclose(f); }
}

}  // namespace nzr::opt_enc
