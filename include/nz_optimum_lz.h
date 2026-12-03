// Native linux32 `-co` (nz_optimum1, method_p0==5) LZ/CM engine.
//
// Reverse-engineered from `work/linux32/nz`'s FUN_0809e600 ("compact" subengine,
// selected by the `nz_cm`-family dispatcher FUN_080aa850's mode==1 cold-start path
// whenever the per-block flag byte at obj+0x8b5ca is nonzero -- confirmed via GDB
// to be the ONLY path any real `-co` archive fixture takes, 48B through 15MB,
// across 4 independent RE sessions). Full architecture doc, GDB scripts, golden
// vectors and exact real addresses:
//   work/reports/decomp_optimum/optimum_lz_core_ARCHITECTURE.md
//
// Shape: a classic 32-bit binary range decoder (identical formula shape to
// nz_cm.cpp's ArithmeticDecoder, but NOT the same object -- this engine keeps its
// own state) drives, per output byte position:
//   - one range-coded "is-literal" dispatch bit (context keyed by a 4-bit
//     "matchmask" -- do the last 1..4 output bytes match what continuing a
//     rep0-distance copy would produce -- and the byte currently sitting at the
//     rep0-distance offset);
//   - if literal: a full byte via a 4-input context-mixing bit-tree (contexts:
//     order-1 on the previous byte, order-1 on the byte two positions back, and
//     two adaptive bit-tree walks seeded from the dispatch bit's own context);
//   - if match: a rep0-3 slot selector (cheap bit = "brand new distance", LZMA's
//     OPPOSITE polarity), then a length (Elias-gamma-shaped, implicit leading
//     bit + adaptive/raw extra bits), then -- only for a brand-new distance -- a
//     5-bit distance-slot plus slot-dependent footer bits (small direct table for
//     slot<3, a 4-bit "align" table for slot 3-5, plus further adaptive bits for
//     slot>=6), then a bulk ring-buffer copy.
//
// The engine's per-block output flows through a real, possibly-smaller-than-
// output CIRCULAR ring/dictionary window (capacity determined once per archive
// stream from the container's `method_p1` byte -- see
// NzOptimumLzWindowSizeFromP1 below, empirically confirmed against 20+ real
// archives spanning both the "linear" and "exponential" regimes of that byte's
// mantissa+exponent encoding) that PERSISTS, together with every adaptive
// probability table, across every sequential decr_param==1 block decoded by the
// same container/stream (only the range coder and the 4 rep-offsets reset at the
// start of each block) -- so callers must keep ONE NzOptimumLzDecoder instance
// alive for an entire stream's sequence of blocks, not construct a fresh one per
// block.
//
// Scope of this port: both the SINGLE-CONTAINER case (archive header flag
// 0x05) and the PARALLEL-CONTAINER case (flag 0x0f, >8MB, used by the
// multi-threaded encoder) are wired up. Confirmed empirically: a parallel
// stream's type-0 chunk record holds the exact same "sequence of block
// records" body the single-container path decodes after its own leading
// stream_tag varint (no extra stream_tag inside the chunk), and each
// parallel stream gets a FRESH NzOptimumLzDecoder (same "each encoder
// thread owned its own subengine instance" pattern already established for
// -cd/-cD's parallel branch), all sharing the one archive-wide window
// capacity derived from method_p1. See sfx_archive.cpp's
// DecodeOptimumBlockSequence (the extracted, reusable block-record decode
// loop) and the -co parallel branch inside TryParseLegacyCnArchive that
// calls it per stream, for both engines (method_p0==5 -co and method_p0==6 -cO).
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include "nz_calloc_vec.h"
#include <memory>
#include <functional>

namespace nzr {
namespace optimum {

// Derive the -co/-cO/-cc shared window/dictionary-size value from the
// container's `method_p1` byte. This is the exact same "mantissa (4 bits) +
// exponent (4 bits)" encoding sfx_archive.cpp's existing `cm_window_size`
// computation already implements for `-cc` (method 0x4b, p0==7); this session
// confirmed empirically (live GDB against 20+ freshly-generated `-co` archives,
// sizes 70000..5000000 bytes, spanning both the linear s==0 regime and the
// exponential s>=1 regime) that `-co` derives its ring capacity from the exact
// same byte using the exact same formula:
//   xp1 = method_p1 + 1
//   m   = xp1 & 0xf
//   s   = xp1 >> 4
//   if (s) m = (m + 16) << (s - 1)
//   window_size = m << 16
std::uint32_t NzOptimumLzWindowSizeFromP1(std::uint8_t method_p1);

// Persistent per-stream decode state. Construct ONE instance per container
// stream (not per block) and feed it every decr_param==1 block belonging to
// that stream, in order.
// One parse decision of the compact LZ engine: a literal byte, or a match given
// as the decoder sees it (slot group 0 = a new distance, 1..4 = rep0..rep3;
// `dist` = the distance in bytes, `len` the match length).
struct OptimumDecision {
    std::uint8_t is_literal = 0;
    std::uint8_t byte = 0;
    std::uint8_t sg = 0;
    std::uint32_t len = 0;
    std::uint32_t dist = 0;
};

class NzOptimumLzDecoder {
public:
    // the cost table's price of one bit at probability pf, in the coder's units
    static std::uint32_t PriceBit(std::uint32_t bit, std::uint32_t pf);
    explicit NzOptimumLzDecoder(std::uint32_t window_capacity);
    // The encoder's side of the same block loop: codes `dec` with the models in
    // their current state (the state advances exactly as a decode would) and
    // range-codes the result into `payload` (FUN_0806d8f0's coder, one final
    // byte). The window receives the block's bytes as in a decode.
    bool EncodeBlock(const OptimumDecision* dec, std::size_t ndec, std::uint32_t out_size,
                     std::vector<std::uint8_t>& payload);
    // Decode-side: keep the decisions of the last DecodeBlock (for the recode check).
    void RecordDecisions(bool on) { record_ = on; }
    const std::vector<OptimumDecision>& LastDecisions() const { return decisions_; }

    // Decode one block. `in`/`in_len` is this block's compressed payload
    // (the range-coder bitstream, starting at its very first byte -- no extra
    // header inside this call). Produces exactly `out_size` bytes into `out`
    // (caller-owned, >= out_size bytes) on success. Returns false on ANY
    // detected inconsistency (malformed bitstream, a match referencing outside
    // the valid window, a length that doesn't fit remaining space, truncated
    // input, ...) -- never partially trusts or partially emits output on
    // failure (this function does not touch `out` at all before it is certain
    // of success, except through the internal ring, which is discarded/rolled
    // back on failure).
    bool DecodeBlock(const std::uint8_t* in, std::uint32_t in_len,
                      std::uint8_t* out, std::uint32_t out_size);

    // Feed already-known output bytes into the window WITHOUT decoding, so a
    // later block's matches can reference them. Needed because in the original
    // the window is the shared accumulated-block buffer, advanced by every
    // block that writes into it (reference: `mem->data += size`), not just by
    // LZ blocks -- a decr_param==0 (BWT) block's post-param14/15 output lands
    // there too. This port's ring is otherwise only ever written by
    // DecodeBlock, so without this a later LZ match that reaches back into a
    // BWT block's output reads stale ring bytes and the block fails.
    //
    // Note the window carries each block's PRE-post-filter bytes: call this
    // before param2/param1/text-transform/dece run. Audio (decr_param==2)
    // blocks must NOT be fed -- the reference returns before touching the
    // window for those.
    void FeedWindow(const std::uint8_t* data, std::uint32_t len);

    // A STORED LZ block's bytes into the window (FUN_0809e4e0). Not FeedWindow:
    // the original copies them the way DecodeBlock writes its output, in chunks
    // of at most 0x8000 behind a headroom check each, so the cursor ends at
    // (pos + len) modulo the ring (when it starts on a 32 KB boundary) and the
    // scroll flag stays up. FeedWindow, given a block longer than the ring, keeps
    // only the last `capacity` bytes and leaves the cursor at `capacity`; the two
    // agree only when the block is written in place or the pieces happen to end
    // where the feed leaves the cursor.
    void StoreBlock(const std::uint8_t* data, std::uint32_t len);

    // The -co optimal parser (FUN_0806f8e0, the DAT_08183620 == 0 / -t1 path):
    // turn one block's bytes into the decision list the original's parser would
    // pick, using the models in their CURRENT state (pricing only reads them;
    // the price caches inside mem_ are the only thing it writes). The block's
    // bytes are appended to the window exactly as a decode would. Feed the
    // result to EncodeBlock to get the payload.
    bool ParseBlock(const std::uint8_t* data, std::uint32_t size,
                    std::vector<OptimumDecision>& out);

    // Parse AND code one block in the original's interleaved order: the parser
    // hands the coder one flush of decisions at a time and the coder advances
    // the models before the next flush is parsed, so prices track the model as
    // it adapts inside the block. This is the real encoder entry point.
    bool EncodeBlockParsed(const std::uint8_t* data, std::uint32_t size,
                           std::vector<std::uint8_t>& payload,
                           std::vector<OptimumDecision>* out_decisions);

    // Build the match finder NOW, before any block is parsed. The finder costs
    // several megabytes, so a plain decode never builds one and FeedWindow's
    // push into it is skipped while it is absent -- which is exactly wrong for
    // an encoder whose FIRST block is a BWT block: its bytes would enter the
    // window without entering the hash, and the LZ block after it could never
    // find a match reaching back into them. Call this once on the encoding
    // engine right after it is constructed.
    void EnableParser();

    // The match finder's binary tree is sized from the archive's BLOCK size, so
    // the encoder has to hand it the one it computed: left at the 1 MB default,
    // the tree is half the size on any larger block and its chains run out early
    // -- the finder then misses long matches the original finds.
    void SetBlockSize(std::uint32_t b) { if (b != 0u) blocksize_ = b; }
private:
    struct ParserState;
    std::shared_ptr<ParserState> parser_;
    // when set, RunBlock pulls the next decision from here instead of a list
    std::function<bool(OptimumDecision&)> feed_;
    // installed by the encoding pass; called at the top of every chunk
    std::function<void(std::uint32_t, std::uint32_t, std::uint32_t, bool)> chunk_begin_;
    // one flush of the DP from the current ring cursor and model state
    void StoreLiteralCost(std::uint32_t ctxLow, std::uint8_t lit, std::uint32_t cost);
    void RefreshMatchPrices(const OptimumDecision& d, std::uint32_t mm, std::uint8_t hist);
    // Stage one chunk for the parser at the window position the coder is about to
    // read it from. The engine splits a block into chunks of at most 0x8000 and
    // the original runs its parser once per chunk, so the two must step together.
    void BeginChunk(std::uint32_t off, std::uint32_t len, std::uint32_t ring_pos, bool reset_reps);
    bool ChunkExhausted() const;
    // The original's window feed also pushes what it appended into the match
    // finder (FUN_0806f530 -> FUN_08082fa0), which is how a later block's matches
    // can start inside a stored or filtered block. Called from FeedWindow with the
    // cursor as it was before the append.
    void FeedFinder(std::uint32_t cursor_before, std::uint32_t len);
    bool ParseNextFlush(std::vector<OptimumDecision>& out);
    void BeginParse(const std::uint8_t* data, std::uint32_t size);

    template <class IO> bool RunBlock(IO& io, const OptimumDecision* dec, std::size_t ndec,
                                      std::uint8_t* out, std::uint32_t out_size);
    std::vector<OptimumDecision> decisions_;
    bool record_ = false;
    // codec+0x3f738: raised by the engine's set-up reset (FUN_0806f4d0), cleared
    // by the first feed (FUN_0806f530) or encode (FUN_080737e0); param15 is
    // skipped while it is up.
    bool window_reset_pending_ = true;
public:

    // Cold-start the adaptive model again, keeping the window. The original
    // does this after a STORED LZ block (decr_param=1, param6=0): the next LZ
    // block of the stream decodes from a cold model. Measured on a 130 MB
    // `-co -p16` archive whose one stream with a stored block between two LZ
    // blocks decoded garbage from byte 0 with a byte-exact ring.
    void ResetModel();

    // The ring's capacity. param15's absolute offsets are ring positions, so the
    // post-filter needs it to map one back to the accumulated stream.
    std::uint32_t WindowCapacity() const;
    // The ring's bytes, position 0 first, capacity + 256 bytes of slack behind
    // it. param15 names its sources as RING positions (the encoder's long-range
    // index speaks in them, 256-aligned), and the ring is the only buffer whose
    // positions follow the original's cursor -- a flat accumulation of the same
    // bytes does not, because EnsureHeadroom abandons up to 32 KB at the ring's
    // end whenever a chunk does not fit before it.
    const std::uint8_t* WindowBase() const;
    // For the param15 encoder (FUN_08083570 reads them through the codec's
    // vtable): how much of the ring holds real bytes, whether it has wrapped,
    // whether the model was just cold-started (codec+0x3f738: set by the reset
    // that a stored LZ block triggers, cleared by the window feed; the block
    // analysis skips param15 while it is set -- the original's first BWT block
    // after an LZ block DOES take param15, so a fresh codec starts clear), and
    // the long-range index itself.
    std::uint32_t WindowFill() const { return ring_.cursor; }
    bool WindowScrolled() const { return ring_.scrolled_once; }
    bool WindowResetPending() const { return window_reset_pending_; }
    // The match-finder tree, which the reference also uses as param14's two
    // hash tables (quirk 72): 3 MB shared between the two passes, cleared by
    // neither. Lent to the param14 encoder so it starts where the reference's
    // does.
    std::uint32_t* ParserArena();
    std::size_t ParserArenaWords() const;
    // Quirk 72: run the finder's tree in `p` (the codec pool image's slice at
    // in + 2 * block + 0x100) instead of memory of its own.
    void SetParserTreeMemory(std::uint32_t* p, std::size_t words);
    const std::uint32_t* LongRangeTable() const;
    std::uint32_t LongRangeMask() const;


private:
    std::uint32_t* tree_ext_ = nullptr;
    std::size_t tree_ext_words_ = 0;

    struct Ring {
        std::uint32_t capacity = 0;
        nz::CallocVec storage;              // capacity + 512 bytes; logical
                                             // position p in [-256, capacity+256)
                                             // maps to storage[p + 256].
        std::uint32_t cursor = 0;           // next logical write position, 0..capacity
        bool scrolled_once = false;

        std::uint8_t* Base() { return storage.data() + 256; }
        const std::uint8_t* Base() const { return storage.data() + 256; }

        // FUN_080bd380: ensure >= `needed` bytes of headroom before `cursor`
        // runs into the ring's capacity; if not, wrap `cursor` back to 0 and
        // refresh the 256-byte "prefix mirror" (positions [-256,0), mirroring
        // the ring's current tail [capacity-256,capacity)) so short backward
        // context reads just after a wrap still see correct recent history.
        // Returns the (possibly just-reset) cursor.
        std::uint32_t EnsureHeadroom(std::uint32_t needed);
    };

    Ring ring_;
    // The match finder's tree is sized from the archive's BLOCK size. Every
    // fixture and every archive we encode so far is -m4m, whose block is 1 MB;
    // when the encoder chooses the block itself it must set this to match.
    std::uint32_t blocksize_ = 0x100000u;
    std::vector<std::uint8_t> mem_;  // the "compact" subengine's 0x3f700-byte state
};

}  // namespace optimum
}  // namespace nzr
