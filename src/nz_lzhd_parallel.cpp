// nz_lzhd_parallel.cpp -- the match side of -cdp / -cdP / -cDp / -cDP
// (nz_lzhd_parallel, nz_lzhd_parallel_extra, nz_lzhds_parallel,
// nz_lzhds_parallel_extra). The streams they write are plain -cd / -cD ones; what
// changes is how the matches are found and chosen:
//
//  - finding: a pass over the chunk fills a table with the best match at each
//    position. The hash space is split into P partitions, P the largest power of
//    two not above the thread count, each with its own tables of window / P: one
//    job per partition in the original (FUN_08068d10 for -cd, FUN_08067760 for
//    -cD). A partition only looks at the positions whose hash falls in it and
//    skips over its own matches.
//  - choosing: `p` looks two positions ahead (FUN_080600a0, FUN_08063520), `P`
//    prices the chunk and takes the cheapest path (FUN_0806aa60, FUN_0806a1f0),
//    in one segment per thread.
//
// So the bytes depend on -t, as the original's do, though here not on scheduling:
// the partitions never touch each other's tables and the choice starts once they
// are all done. (The original's look-ahead can read the first positions of the
// second round of jobs before they are written, so its own p archives now and
// then come out in two versions; what we write is the one without that race.)
#include "nz_lzhd_match.h"
#include "nz_threads.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>

namespace nzr::lzhd_enc {

namespace {

// Four rep offsets, first one whose two bytes match wins: `index + length * 4`,
// 0 for none.
inline std::uint32_t RepProbe(const std::uint8_t* p, const std::uint32_t* rep, std::uint32_t remaining,
                              const std::uint8_t* lowest) {
    for (std::uint32_t i = 0; i < 4u; ++i) {
        const std::uint8_t* q = p + static_cast<std::int32_t>(rep[i]);
        if (q < lowest) continue;
        if (LoadU16(q) == LoadU16(p)) return i + 4u * (remaining < 3u ? 2u : MatchLen(p + 2, q + 2, p + remaining) + 2u);
    }
    return 0u;
}

// What the scan of one partition leaves for a match: an entry at every position it
// covers down to the minimum length, one shorter each time.
inline void Enter(std::uint16_t* lens, std::uint32_t* dists, std::uint32_t len, std::uint32_t dist, std::uint32_t minlen) {
    for (; minlen <= len; --len) { *lens++ = static_cast<std::uint16_t>(len); *dists++ = dist; }
}

}  // namespace

// ---------------------------------------------------------------- the threads
// A few threads that wait between chunks: a chunk is well under a millisecond of
// work, too little to start threads for. Jobs must not throw (they do not
// allocate). With no thread to be had the caller does it all.
class Crew {
public:
    explicit Crew(unsigned helpers) {
        for (unsigned i = 0; i < helpers; ++i) if (!TrySpawn(threads_, [this] { Loop(); })) break;
    }
    ~Crew() {
        { std::lock_guard<std::mutex> lk(mu_); stop_ = true; }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    Crew(const Crew&) = delete;
    Crew& operator=(const Crew&) = delete;

    void Run(unsigned jobs, const std::function<void(unsigned)>& fn) {
        if (jobs < 2u || threads_.empty()) { for (unsigned i = 0; i < jobs; ++i) fn(i); return; }
        {
            std::lock_guard<std::mutex> lk(mu_);
            fn_ = &fn; jobs_ = jobs; next_ = 0; left_ = jobs;
        }
        const unsigned others = std::min<unsigned>(jobs - 1u, static_cast<unsigned>(threads_.size()));
        if (others == threads_.size()) wake_.notify_all(); else for (unsigned i = 0; i < others; ++i) wake_.notify_one();
        std::unique_lock<std::mutex> lk(mu_);
        Work(lk);
        done_.wait(lk, [this] { return left_ == 0u; });
        fn_ = nullptr;
    }

private:
    void Work(std::unique_lock<std::mutex>& lk) {
        while (next_ < jobs_) {
            const unsigned i = next_++;
            const std::function<void(unsigned)>* const fn = fn_;
            lk.unlock();
            (*fn)(i);
            lk.lock();
            if (--left_ == 0u) done_.notify_one();
        }
    }
    void Loop() {
        std::unique_lock<std::mutex> lk(mu_);
        for (;;) {
            wake_.wait(lk, [this] { return stop_ || next_ < jobs_; });
            if (stop_) return;
            Work(lk);
        }
    }
    std::vector<std::thread> threads_;
    std::mutex mu_;
    std::condition_variable wake_, done_;
    const std::function<void(unsigned)>* fn_ = nullptr;
    unsigned jobs_ = 0, next_ = 0, left_ = 0;
    bool stop_ = false;
};
std::shared_ptr<Crew> MakeCrew(unsigned threads) { return threads < 2u ? nullptr : std::make_shared<Crew>(threads - 1u); }

static void RunJobs(State& st, unsigned jobs, const std::function<void(unsigned)>& fn) {
    if (st.crew) st.crew->Run(jobs, fn);
    else for (unsigned i = 0; i < jobs; ++i) fn(i);
}

// The chunk's hashes, once for every partition, and which positions are whose.
static void Prepare(State& st, std::uint32_t n, std::uint32_t mul) {
    const std::uint8_t* const p = st.win.base + st.win.pos;
    st.words.resize(0x8000u); st.hashes.resize(0x8000u); st.by_part.resize(0x8000u);
    std::uint32_t* const v = st.words.data();
    std::uint32_t* const h = st.hashes.data();
    for (std::uint32_t i = 0; i < n; ++i) { v[i] = LoadU32(p + i); h[i] = (v[i] >> 19u) ^ (v[i] * mul); }
    const std::uint32_t P1 = st.parts - 1u;
    st.matches.Begin(st.parts);
    std::fill(st.part_at, st.part_at + 17, n);
    st.part_at[0] = 0u;
    if (st.parts == 1u) { for (std::uint32_t i = 0; i < n; ++i) st.by_part[i] = static_cast<std::uint16_t>(i); return; }
    std::uint32_t count[17] = {0};
    for (std::uint32_t i = 0; i < n; ++i) ++count[(h[i] & P1) + 1u];
    for (std::uint32_t k = 0; k < st.parts; ++k) count[k + 1u] += count[k];
    std::copy(count, count + 17, st.part_at);
    for (std::uint32_t i = 0; i < n; ++i) st.by_part[count[h[i] & P1]++] = static_cast<std::uint16_t>(i);
}

// ---------------------------------------------------------------- FUN_08068d10
// One bucket of four, kept roughly sorted by the byte that follows the match, so
// the walk goes from the newest entry towards the side the mismatch points to.
static std::uint32_t BucketSearch(Finder& f, std::uint8_t& counter, const Window& w, std::uint32_t pos,
                                  std::uint32_t remaining, std::uint32_t idx, std::uint32_t& off) {
    const std::uint32_t tag = (idx >> ((32u - f.shift) & 31u)) & f.tagmask;
    const std::uint32_t sh = f.shift & 31u;
    std::uint32_t best = 0;
    if (!f.table2.empty() && 0xf0u <= static_cast<std::uint8_t>(tag + idx)) {
        const std::uint32_t l = ProbeLong(f, w.base, w.size, pos, w.end, remaining, idx, off);
        if (8u <= l) return l;
    }
    std::uint32_t* const b = &f.table[idx & f.bmask];
    const auto tagged = [&](std::uint32_t e) { return (e & f.tagmask) == tag; };
    int at = -1;
    std::uint32_t cur = 0;
    for (int i = 0; i < 4; ++i)
        if (tagged(b[i]) && (at < 0 || cur < b[i])) { at = i; cur = b[i]; }
    if (at < 0) { at = 3; cur = b[3]; }

    const std::uint8_t* const p = w.base + pos;
    // dir: which way the last comparison pointed; back: the other way, once the
    // step in that direction was taken (0 while nothing was compared)
    int dir = 0, back = 0;
    bool shift = false;
    if (cur != 0u) {
        shift = true;
        if (tagged(cur)) {
            std::uint32_t cpos = cur >> sh;
            for (;;) {
                if (!(w.end <= cpos || cpos < pos)) { shift = cpos != 0u; break; }
                const std::uint8_t* const cand = w.base + cpos;
                const std::uint32_t l = MatchLen(cand, p, cand + std::min(remaining, f.win - cpos));
                const int d = (p[l] < cand[l]) ? -1 : 1;
                if (best < l) {
                    off = static_cast<std::uint32_t>(p - cand);
                    best = l;
                    if (0x3fu < l || remaining <= l) return best;   // not entered in the bucket
                }
                if (dir != 0 && dir != d) { back = d; shift = cpos != 0u; break; }
                if (at + d < 0 || 3 < at + d) { dir = back = d; shift = cpos != 0u; break; }
                const std::uint32_t e = b[at + d];
                at += d;
                back = -d;
                if (e == 0u) { shift = false; break; }
                dir = d;
                if (!tagged(e)) break;
                cpos = e >> sh;
            }
        }
    }
    int slot = at;
    if (shift) {
        const int from = counter & 3;
        if (from < at) {
            slot = at - ((dir >= 0 && back < 0) ? 1 : 0);
            for (int i = from; i < slot; ++i) b[i] = b[i + 1];
        } else if (at < from) {
            slot = at + ((dir <= 0 && back > 0) ? 1 : 0);
            for (int i = from; slot < i; --i) b[i] = b[i - 1];
        }
    }
    ++counter;
    b[slot] = (pos << sh) + tag;
    return best;
}

static void ScanLz(State& st, std::uint32_t k, std::uint32_t n, std::uint32_t limit) {
    const Window& w = st.win;
    const std::uint32_t P1 = st.parts - 1u;
    std::uint16_t* const lens = st.matches.len.data() + k * MatchTable::kStride;
    std::uint32_t* const dists = st.matches.dist.data() + k * MatchTable::kStride;
    std::fill(lens, lens + n + 2u, std::uint16_t{0});
    // The original runs the chunk in two rounds of jobs, up to `limit` and from
    // there to the end, and the replacement counter starts from the finder
    // object's -- never written back -- in each.
    std::uint8_t counter = 0;
    bool second = false;
    Finder& f = st.FinderAt(k);
    std::uint32_t free_at = 0;
    constexpr std::uint32_t kAhead = 12;
    const std::uint32_t qend = st.part_at[k + 1u];
    for (std::uint32_t q = st.part_at[k]; q < qend; ++q) {
        // the buckets of the positions to come, then what they point at: most of the
        // time here went into waiting for these loads
        if (q + kAhead < qend) {
            const std::uint32_t a = st.by_part[q + kAhead];
            __builtin_prefetch(&f.table[(st.hashes[a] + (st.words[a] & P1)) & f.bmask], 1);
            const std::uint32_t b = st.by_part[q + kAhead / 2u];
            __builtin_prefetch(w.base + (f.table[(st.hashes[b] + (st.words[b] & P1)) & f.bmask] >> f.shift));
        }
        const std::uint32_t i = st.by_part[q], remaining = n - i;
        if (i < free_at) continue;
        if (!second && limit <= i) { second = true; counter = 0; }
        if (remaining < 4u) break;
        std::uint32_t off = 0;
        const std::uint32_t len = BucketSearch(f, counter, w, w.pos + i, remaining, st.hashes[i] + (st.words[i] & P1), off);
        off += static_cast<std::uint32_t>(static_cast<std::int32_t>(off) >> 31) & w.size;
        const std::uint32_t minlen = 4u + LzOffsetClass(off);
        if (len < minlen) continue;
        Enter(lens + i, dists + i, len, off, minlen);
        free_at = i + len;
    }
}
void FindMatchesLz(State& st, std::uint32_t n, std::uint32_t limit) {
    Prepare(st, n, 0x923249u);
    RunJobs(st, st.parts, [&](unsigned k) { ScanLz(st, k, n, limit); });
}

// ---------------------------------------------------------------- FUN_08067760
// The chain walk of FUN_08061d00 (see HdsEncodeChunk), entering `pos` first.
static std::uint32_t ChainSearch(HdsFinder& f, std::uint32_t& depth, const Window& w, std::uint32_t pos,
                                 std::uint32_t remaining, std::uint32_t idx, std::uint32_t& dist) {
    const std::uint8_t* const p = w.base + pos;
    const std::uint32_t cur = LoadU32(p), tag = cur & f.tag;
    std::uint32_t old = f.head[idx];
    f.head[idx] = tag | pos;
    f.chain[f.cmask & pos] = old;
    if (tag != (f.tag & old) || old == 0u) return 0u;
    std::uint32_t cand = f.mask & old;
    const std::uint8_t* q = w.base + cand;
    if (cur != LoadU32(q) || (cand < w.end && pos <= cand)) return 0u;
    std::int32_t budget = static_cast<std::int32_t>(depth >> 2u) + 1;
    depth += (depth < 0x40u) ? 1u : 0u;
    std::uint32_t best = 0;
    do {
        const std::uint32_t lim = std::min(f.win - cand, remaining);
        std::uint32_t k = 4;
        do { if (p[k] != q[k]) break; ++k; } while (k < lim);
        if (best < k) {
            dist = static_cast<std::uint32_t>(p - q);
            if (best != 0u) depth = std::min<std::uint32_t>(depth + (((3u - best) + k) >> 2u), 0x400u);
            best = k;
            if (0x80u < k || remaining <= k) return best;
        }
        budget >>= (0x10u < best) ? 1 : 0;
        do {
            if (--budget < 1 || f.cmask < pos - (f.mask & old)) return best;
            old = f.chain[old & f.cmask];
            if (old == 0u) return best;
            cand = f.mask & old;
            if (pos <= cand && cand < w.end) return best;
            if (tag != (f.tag & old)) { depth -= depth >> 2u; return best; }
            q = w.base + cand;
        } while (LoadU32(q + (best - 3u)) != LoadU32(p + (best - 3u)));
    } while (cur == LoadU32(q));
    depth >>= 1u;
    return best;
}

// `kLast`: the last partition, which also carries the 256-byte rolling hash and so
// looks at every position; the others only at their own.
template <bool kLast>
static void ScanHds(State& st, std::uint32_t k, std::uint32_t n, std::uint32_t limit) {
    Hds& hd = *st.hds;
    HdsFinder& f = hd.FinderAt(k);
    const Window& w = st.win;
    const std::uint8_t* const base = w.base;
    const std::uint32_t P1 = st.parts - 1u;
    const std::uint32_t* const words = st.words.data();
    const std::uint32_t* const hashes = st.hashes.data();
    std::uint16_t* const lens = st.matches.len.data() + k * MatchTable::kStride;
    std::uint32_t* const dists = st.matches.dist.data() + k * MatchTable::kStride;
    std::fill(lens, lens + n + 2u, std::uint16_t{0});
    std::uint32_t depth = 0;            // as `counter` above: from the object's (0) in each round
    bool second = false;
    const std::uint32_t* const T = HdsOutTable();
    std::uint32_t* const lrt = hd.lr.table.data();
    const std::uint32_t lrmask = hd.lr.mask;
    std::uint32_t hash = 0;
    if (kLast) for (std::uint32_t i = 0; i < 0x100u; ++i) hash = hash * kHdsK + base[w.pos + i];
    const auto roll = [&](std::uint32_t p) { hash = (base[p + 0x100u] - T[base[p]]) + hash * kHdsK; };

    std::uint32_t free_at = 0;
    constexpr std::uint32_t kAhead = 12;
    const std::uint32_t q0 = kLast ? 0u : st.part_at[k], q1 = kLast ? n : st.part_at[k + 1u];
    for (std::uint32_t q = q0; q < q1; ++q) {
        const std::uint32_t i = kLast ? q : st.by_part[q];
        if (q + kAhead < q1) {
            const std::uint32_t a = kLast ? q + kAhead : st.by_part[q + kAhead];
            if (!kLast || (hashes[a] & P1) == k) __builtin_prefetch(f.head.data() + ((hashes[a] + (words[a] & P1)) & f.hmask), 1);
            const std::uint32_t b = kLast ? q + kAhead / 2u : st.by_part[q + kAhead / 2u];
            if (!kLast || (hashes[b] & P1) == k)
                __builtin_prefetch(base + (f.head[(hashes[b] + (words[b] & P1)) & f.hmask] & f.mask));
        }
        if (i < free_at) continue;
        if (!second && limit <= i) { second = true; depth = 0; }
        const std::uint32_t remaining = n - i, pos = w.pos + i;
        std::uint32_t len = 0, dist = 0;
        if (4u < remaining && (!kLast || (hashes[i] & P1) == k))
            len = ChainSearch(f, depth, w, pos, remaining, (hashes[i] + (words[i] & P1)) & f.hmask, dist);
        if (kLast) {
            std::uint32_t& slot = lrt[lrmask & hash];
            const std::uint32_t e = slot;
            if ((pos & 0xffu) == 0u) slot = (pos >> 8u) + (hash & 0xffc00000u);
            if ((hash & 0xffc00000u) == (e & 0xffc00000u)) {
                const std::uint32_t cpos = (e & 0x3fffffu) << 8u;
                const std::uint32_t lim = std::min(remaining, w.size - cpos);
                std::uint32_t l = 0;
                do { if (base[pos + l] != base[cpos + l]) break; ++l; } while (l < lim);
                if (len < l && 4u < l && (w.end <= cpos || cpos < pos)) {
                    len = l;
                    dist = (cpos < pos) ? pos - cpos : pos + w.size - cpos;
                }
            }
            roll(pos);
            __builtin_prefetch(lrt + (lrmask & hash));
        }
        dist += (static_cast<std::int32_t>(dist) < 0) ? w.size : 0u;
        const std::uint32_t minlen = 4u + HdsOffsetClass(dist);
        if (len < minlen) continue;
        Enter(lens + i, dists + i, len, dist, minlen);
        free_at = i + len;
        // the matched bytes' own entries, sparse in long matches
        std::uint32_t at = i + 1u, count = len - 1u;
        do {
            if (0x3fu < count) {
                const std::uint32_t step = (0x3ffu < count - 0x17u) ? 0x20cu : 0x17u;
                at += step; count -= step;
            }
            if ((hashes[at] & P1) == k) {
                const std::uint32_t p = w.pos + at;
                std::uint32_t& hp = f.head[(hashes[at] + (words[at] & P1)) & f.hmask];
                f.chain[p & f.cmask] = hp;
                hp = (words[at] & f.tag) | p;
            }
            ++at; --count;
        } while (count != 0u);
        if (kLast) {
            if (len - 1u < 0x100u) {
                for (std::uint32_t p = pos + 1u; p != pos + len; ++p) {
                    if ((p & 0xffu) == 0u) lrt[lrmask & hash] = (p >> 8u) + (hash & 0xffc00000u);
                    roll(p);
                }
            } else {
                hash = 0;
                for (std::uint32_t r = 0; r < 0x100u; ++r) hash = hash * kHdsK + base[pos + len + r];
            }
        }
    }
}
void FindMatchesHds(State& st, std::uint32_t n, std::uint32_t limit) {
    Prepare(st, n, 1u);
    // the last partition first: it is the longest job
    const unsigned last = st.parts - 1u;
    RunJobs(st, st.parts, [&](unsigned j) { if (j == 0u) ScanHds<true>(st, last, n, limit); else ScanHds<false>(st, j - 1u, n, limit); });
}

// ---------------------------------------------------------------- FUN_0806aa60 / FUN_0806a1f0
// The cheapest path over one segment: node i holds the price of reaching byte i,
// the step that reached it and the rep offsets from there. Prices of an earlier
// run stay in the nodes; each run starts one epoch (1 << 21) lower, so they all
// read as "worse than anything", and the nodes are only wiped every 0x800 runs.
void OptParser::Run(const Window& w, const MatchTable& t, std::uint32_t chunk_pos, std::uint32_t at, std::uint32_t len,
                    std::uint32_t limit, const std::uint8_t* lens, bool fresh, bool lzhds) {
    end = 0;
    if (fresh) for (std::uint32_t& r : node[0].rep) r = 0xffffffffu;
    if (len == 0u) return;
    if (--epoch < 0) {
        epoch = 0x7ff;
        for (std::size_t i = 1; i < node.size(); ++i) node[i].cost = 0xffffffffu;
    }
    node[0].cost = static_cast<std::uint32_t>(epoch) << 21u;
    const std::uint32_t lit_price = lzhds ? 4u : 6u, rep_price = lzhds ? 0xcu : 10u, bias = lzhds ? 0x204u : 0x104u;
    const std::uint8_t* const lowest = w.mem.data();
    std::uint32_t idx = 0, far = 0, remaining = len;
    while (remaining != 0u && at + idx < limit) {
        Node& s = node[idx];
        const std::uint32_t pos = chunk_pos + at + idx;
        const std::uint8_t* const p = w.base + pos;
        const std::uint32_t rcode = RepProbe(p, s.rep, remaining, lowest);
        const std::uint32_t rlen = rcode >> 2u;
        const MatchTable::Entry m = t.At(at + idx);
        {
            const std::uint32_t c = (lens[*p] * 2u + lit_price + s.cost) | 1u;
            Node& d = node[idx + 1u];
            if (c < d.cost) { d.cost = c; d.back = static_cast<std::uint16_t>(idx); std::memcpy(d.rep, s.rep, sizeof(d.rep)); }
        }
        std::uint32_t covered = rlen;
        if (7u < rcode && 1u < remaining) {
            const std::uint32_t sel = rcode & 3u, r = s.rep[sel];
            if (r != 0xffffffffu && r + rlen + pos <= w.size) {
                far = std::max(far, idx + rlen);
                const std::uint32_t c = (sel * 4u + rep_price + s.cost) & 0xfffffffeu;
                std::uint32_t nr[4] = {r, s.rep[0], s.rep[1], s.rep[2]};
                if (sel < 3u) nr[3] = s.rep[3];
                if (sel < 2u) nr[2] = s.rep[2];
                if (sel == 0u) nr[1] = s.rep[1];
                const auto put = [&](std::uint32_t l) {
                    Node& d = node[idx + l];
                    d.cost = c; d.sel = sel; d.len = static_cast<std::uint16_t>(l); d.back = static_cast<std::uint16_t>(idx);
                    std::memcpy(d.rep, nr, sizeof(nr));
                };
                if (5u < rlen && c < node[idx + rlen].cost) { put(rlen); idx += rlen; remaining -= rlen; continue; }
                for (std::uint32_t l = rlen; c < node[idx + l].cost; --l) { put(l); if (l - 1u < 2u) break; }
            }
            covered = (r != 0xffffffffu ? rlen : 0u) + 1u;
        }
        const std::uint32_t minlen = 4u + (lzhds ? HdsOffsetClass(m.dist) : LzOffsetClass(m.dist));
        std::uint32_t l = std::min<std::uint32_t>(m.len, remaining);
        if (covered < l && minlen <= l) {
            far = std::max(far, idx + l);
            const std::uint32_t c = (BitLen1(m.dist + bias) * 4u + s.cost) & 0xfffffffeu;
            const std::uint32_t nr[4] = {0u - (m.dist - ((pos < m.dist) ? w.size : 0u)), s.rep[0], s.rep[1], s.rep[2]};
            const auto put = [&](std::uint32_t k) {
                Node& d = node[idx + k];
                d.cost = c; d.sel = m.dist + 3u; d.len = static_cast<std::uint16_t>(k); d.back = static_cast<std::uint16_t>(idx);
                std::memcpy(d.rep, nr, sizeof(nr));
            };
            if (0xfu < l) { put(l); idx += l; remaining -= l; continue; }
            const std::uint32_t low = std::max(minlen, covered + 3u);
            for (; c < node[idx + l].cost; ) { put(l); if (--l < low) break; }
        }
        ++idx; --remaining;
    }
    // turn the back links into forward ones
    end = std::max(far, idx);
    std::uint32_t next = end;
    for (std::uint32_t i = node[end].back; i != 0u; ) {
        const std::uint32_t before = node[i].back;
        node[i].back = static_cast<std::uint16_t>(next);
        next = i; i = before;
    }
    node[0].back = static_cast<std::uint16_t>(next);
}

// ---------------------------------------------------------------- FUN_08060b20 / FUN_08065bc0 (the path)
std::uint32_t OptLimit(std::uint32_t n, bool lzhds) { return (lzhds || 0x3ffu < n) ? (n >> 2u) * 3u : n; }

void OptPath::Begin(State& st, std::uint32_t n, bool lzhds) {
    st_ = &st; n_ = n; pos_ = st.win.pos; lzhds_ = lzhds;
    limit_ = OptLimit(n, lzhds);
    if (st.parsers.size() < st.threads) {
        st.parsers.resize(st.threads);
        for (OptParser& p : st.parsers) p.node.assign(0x8001u, OptParser::Node{});
    }
    // FUN_0805d600: the literal prices, from the code lengths of a sampled histogram
    std::uint32_t hist[256];
    std::fill(hist, hist + 256, 1u);
    const std::uint8_t* const p = st.win.base + pos_;
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(n) - 0x5c; i += 0x5c) {
        ++hist[p[i]]; ++hist[p[i + 0x17]]; ++hist[p[i + 0x2e]]; ++hist[p[i + 0x45]];
    }
    std::uint8_t codes[256];
    lzpf_enc::BuildCodeLengths(hist, 0x1fu, lens_, codes);
    // the first round stops at `limit_`, its last segment able to run past it
    Round(0u, limit_, n - limit_, true);
}

void OptPath::Round(std::uint32_t at, std::uint32_t len, std::uint32_t extra, bool fresh) {
    const std::uint32_t more = std::min(st_->threads - 1u, (len + 0x200u) >> 10u), segs = more + 1u, each = len / segs;
    const std::uint32_t first = len - more * each;
    RunJobs(*st_, segs, [&](unsigned i) {
        const std::uint32_t from = (i == 0u) ? at : at + first + (i - 1u) * each;
        st_->parsers[i].Run(st_->win, st_->matches, pos_, from, (i == 0u ? first : each) + (i == more ? extra : 0u), limit_, lens_,
                            i != 0u || fresh, lzhds_);
    });
    seg_ = 0; cur_ = 0;
}

OptPath::Step OptPath::Next(std::uint32_t at) {
    if (limit_ <= at) {
        // the second round: the rest of the chunk, from the rep offsets the
        // segment's path ENDS with (which may lie beyond `at`)
        const OptParser& s = st_->parsers[seg_];
        std::uint32_t reps[4];
        std::memcpy(reps, s.node[s.end].rep, sizeof(reps));
        std::memcpy(st_->parsers[0].node[0].rep, reps, sizeof(reps));
        limit_ = n_;
        Round(at, n_ - at, 0u, false);
    }
    while (cur_ == st_->parsers[seg_].end) { ++seg_; cur_ = 0; }
    const OptParser& s = st_->parsers[seg_];
    cur_ = s.node[cur_].back;
    const OptParser::Node& d = s.node[cur_];
    if (d.cost & 1u) return Step{0u, 1u, true};
    return Step{d.sel, d.len, false};
}

// ---------------------------------------------------------------- FUN_080600a0 / FUN_08060b20
std::uint32_t LzEncodeChunkVariant(State& st, std::uint32_t n) {
    Window& w = st.win;
    const std::uint8_t* const base = w.base;
    const std::uint8_t* const lowest = w.mem.data();
    std::uint8_t* const lit = st.lits.data();
    const bool lazy = st.mode == 1;
    st.tb.Reset();
    std::uint32_t nlit = 0, i = 0, since = 0;
    const auto copy_lits = [&](std::uint32_t run) { std::memcpy(lit + nlit, base + w.pos + i - run, run); nlit += run; };
    const auto token = [&](std::uint32_t sel, std::uint32_t len, std::uint32_t adj) {
        const std::uint32_t run = i - since;
        st.tb.tok.push_back(run); st.tb.tok.push_back(sel); st.tb.tok.push_back(len - adj);
        copy_lits(run);
        i += len; since = i;
    };
    if (lazy) {
        FindMatchesLz(st, n, 0x7ffu < n ? LazyLimit(n) : n);
        std::uint32_t rep[4] = {0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};
        while (i < n) {
            const std::uint32_t pos = w.pos + i, remaining = n - i;
            const std::uint32_t rcode = RepProbe(base + pos, rep, remaining, lowest);
            const MatchTable::Entry* const look = st.matches.Look(i);
            const MatchTable::Entry m = look[0];
            // right after a token (or at the start) the original has not looked at
            // this position's match yet when it weighs the rep: its length reads 0
            const std::uint32_t seen = (i == since) ? 0u : m.len;
            if (1u < remaining && 7u < rcode && seen * 4u <= rcode + 0x14u) {
                const std::uint32_t sel = rcode & 3u, len = rcode >> 2u, r = rep[sel];
                if (len + pos + r <= w.size && pos != 0u) {
                    for (std::uint32_t k = sel; k != 0u; --k) rep[k] = rep[k - 1u];
                    rep[0] = r;
                    token(sel, len, 2u);
                    continue;
                }
            }
            const std::uint32_t minlen = 4u + LzOffsetClass(m.dist);
            if (m.len < minlen || m.len < look[1].len || m.len + 2u < look[2].len) { ++i; continue; }
            rep[3] = rep[2]; rep[2] = rep[1]; rep[1] = rep[0];
            rep[0] = 0u - (m.dist - ((pos < m.dist) ? w.size : 0u));
            token(m.dist + 3u, m.len, minlen);
        }
    } else {
        FindMatchesLz(st, n, OptLimit(n, false));
        OptPath path;
        path.Begin(st, n, false);
        while (i < n) {
            const OptPath::Step s = path.Next(i);
            if (s.literal) { ++i; continue; }
            token(s.sel, s.len, s.sel < 4u ? 2u : 4u + LzOffsetClass(s.sel - 3u));
        }
    }
    const std::uint32_t tail = n - since;
    copy_lits(tail);
    st.tb.trailing_lit = tail;
    w.pos += n;
    return nlit;
}

}  // namespace nzr::lzhd_enc
