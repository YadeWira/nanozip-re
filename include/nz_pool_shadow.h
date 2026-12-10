// nz_pool_shadow.h -- quirk 72: an image of the -co/-cO codec's memory pool.
//
// The original carves every block pass's buffers out of ONE mmap of
// `block_size * 5 + 0x100487` bytes that nothing ever clears (FUN_0808da10 and
// the callees it hands `codec + 0x44`): the reader's block at in = pool + 0x440,
// the second ping-pong buffer at in + block_size + 0x80, the BWT's reversal,
// count tables, class lists and L column, the bucket coder's work arrays -- and
// param14's two hash tables, which FUN_080bb3a0 places at align4(in + 2n) and
// never clears either. What param14 finds there on entry changes its output
// (an uncleared head entry whose tag matches the data is a candidate), so this
// image replays the writes of the passes, at the original's offsets, and
// param14 runs with its tables IN it.
//
// The BWT part is a transliteration of FUN_0807da90 (serial path) and the sort
// functions under it, over 32-bit offsets into the image; see the .cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "nz_calloc_vec.h"

namespace nzr::bwtemu {

// pool: the image; in_off: where the block starts (0x440 in the original's
// -co/-cO pool); n: block length. The image must hold the block at in_off and
// extend to at least sa + 4n + 80 where cnt = in + align8(n + 0x400) and
// sa = cnt + 0x100000 (all offsets into the image), and in_off >= 0x400.
// Returns the primary index. `L`/`primary`: when given (the BWT this port
// computes, identical to the original's), the final L region is written from
// them instead of being recomputed.
std::uint32_t OrigBwtEmu(std::uint8_t* pool, std::uint32_t pool_size, std::uint32_t in_off,
                         std::uint32_t n, bool stop_at_merge = false,
                         const std::uint8_t* L = nullptr, std::uint32_t primary = 0);

}  // namespace nzr::bwtemu

namespace nzr::opt_enc {

struct PoolShadow {
    static constexpr std::uint32_t kIn = 0x440u;            // in = pool + 0x440
    static constexpr std::uint64_t kMaxPool = 0x18000000u;  // 384 MB: blocks up to ~76 MB
    nz::CallocVec img;                                      // [pool, pool + size)
    std::uint32_t bs = 0;
    // Which buffer the next pass writes to: `codec + 0x4c`. The reader always
    // fills the lower one (in), so after it the alternate is the second buffer.
    bool alt_is_in = false;

    bool Enable(std::uint32_t block_size);
    bool On() const { return !img.empty(); }
    std::uint8_t* In() { return img.data() + kIn; }
    std::uint64_t Size() const { return img.size(); }
    // Bytes at in + off (off may be negative down to -0x440 as a wrapped value).
    void Write(std::uint64_t off, const std::uint8_t* p, std::size_t n);
    // Offset of the second ping-pong buffer.
    std::uint64_t BufB() const { return static_cast<std::uint64_t>(bs) + 0x80u; }
    std::uint64_t Alt() const { return alt_is_in ? 0u : BufB(); }
    // A pass that was taken wrote `n` bytes to the alternate buffer and the two
    // swapped roles.
    void TakePass(const std::uint8_t* p, std::size_t n) { Write(Alt(), p, n); alt_is_in = !alt_is_in; }
    // FUN_0805d1e0 + the L copy: `in` (n bytes) is the block the BWT sorts.
    void Bwt(const std::uint8_t* in, std::uint32_t n, const std::uint8_t* L, std::uint32_t primary);
    // Room for n + 1 words where FUN_0805d1e0 keeps its suffix array (cnt +
    // 1 MB): Bwt() rewrites all of it, so the encoder's own sort may use it
    // first instead of a block-sized allocation of its own. nullptr when the
    // image has no room for this block (Bwt() then leaves it alone too) or
    // the block is one the emulation does not sort there (n < 0x400).
    std::uint32_t* BwtScratch(std::uint32_t n);
    // NZOPT_SHADOW_DUMP=<prefix>: the whole image as <prefix><tag>_<k>.bin.
    void DumpIf(const char* tag);
};

}  // namespace nzr::opt_enc
