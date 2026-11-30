// SPDX-License-Identifier: GPL-3.0-or-later
// The decisions a mirror_capture bind makes before it touches Vulkan: whether the range fits one
// chunk, which chunk it starts in, and the offset/available pair the caller hands to the binding.
// Pure, so the escape cases are covered by tests instead of by playing the game and reading a counter.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace nxrt::nvn {

// Why a bind stayed in the pool instead of being served from the copy. The order is the order the
// checks run in; the caller counts each one separately (g_cap_esc), so new values go at the end.
enum class BindEscape : uint8_t {
    None = 0,
    NoPool,     // no pool covered the address, or the size resolved to zero
    TooBig,     // past the page cap, or the range runs past the chunk it starts in
    NoMirror,   // the pool has no copy, or the range runs past its pages
    NoChunk,    // the chunk covering the first page has no buffer yet
};

struct BindPlan {
    BindEscape escape = BindEscape::NoPool;
    uint64_t size = 0;         // the size used: a zero request resolves to what the pool had left
    uint64_t first_page = 0;
    uint64_t last_page = 0;
    size_t chunk = 0;
    uint64_t chunk_lo = 0;
    uint64_t chunk_hi = 0;
    uint64_t offset = 0;       // poff - chunk_lo, the dstOffset of the binding
    uint64_t avail = 0;        // chunk_hi - poff, what is left of the chunk from here
    bool ok() const { return escape == BindEscape::None; }
};

// A zero request means "whatever is available from this address", not "nothing".
inline uint64_t bind_plan_size(uint64_t requested, uint64_t avail) { return requested ? requested : avail; }

// The chunk a page index starts in. Pages are 4 KiB and a chunk holds one granule, so several pages
// share one chunk; the caller resolves the buffer for this index before asking for the bounds.
inline size_t bind_plan_chunk_of(uint64_t first_page, uint64_t page_bytes, uint64_t granule) {
    return granule ? static_cast<size_t>(first_page * page_bytes / granule) : 0;
}

// [ci * granule, min(pool_bytes, ci * granule + granule + overlap)). `overlap` is zero when the copy
// is off; the capture path passes max(kMirrorCaptureOverlap, import_overlap()) so a binding that
// crosses a stride boundary still lands in one chunk.
inline void bind_chunk_bounds(size_t ci, uint64_t granule, uint64_t pool_bytes, uint64_t overlap,
                              uint64_t* lo, uint64_t* hi) {
    const uint64_t a = static_cast<uint64_t>(ci) * granule;
    const uint64_t b = std::min<uint64_t>(pool_bytes, a + granule + overlap);
    *lo = a;
    *hi = b > a ? b : a;
}

// The whole decision, with the Vulkan calls left to the caller. `has_chunk(first_page)` reports
// whether the chunk that page starts in has a buffer; it is a callable so this stays independent of
// the pool type. The caller has already resolved the address, so a missing pool or an unknown owner
// is its own NoPool and never reaches here.
template <class ChunkFn>
inline BindPlan plan_bind(uint64_t poff, uint64_t requested_size, uint64_t avail, uint64_t pool_bytes,
                          uint64_t npages, uint64_t page_bytes, uint64_t granule, uint64_t overlap,
                          uint64_t max_pages, ChunkFn&& has_chunk) {
    BindPlan p;
    p.size = bind_plan_size(requested_size, avail);
    if (!p.size || !page_bytes) return p;                    // stays NoPool
    p.first_page = poff / page_bytes;
    p.last_page = (poff + p.size - 1) / page_bytes;
    if (p.last_page - p.first_page + 1 > max_pages) { p.escape = BindEscape::TooBig; return p; }
    if (!npages || p.last_page >= npages) { p.escape = BindEscape::NoMirror; return p; }
    if (!has_chunk(p.first_page)) { p.escape = BindEscape::NoChunk; return p; }
    p.chunk = bind_plan_chunk_of(p.first_page, page_bytes, granule);
    bind_chunk_bounds(p.chunk, granule, pool_bytes, overlap, &p.chunk_lo, &p.chunk_hi);
    if (poff < p.chunk_lo || poff + p.size > p.chunk_hi) { p.escape = BindEscape::TooBig; return p; }
    p.offset = poff - p.chunk_lo;
    p.avail = p.chunk_hi - poff;
    p.escape = BindEscape::None;
    return p;
}

}  // namespace nxrt::nvn
