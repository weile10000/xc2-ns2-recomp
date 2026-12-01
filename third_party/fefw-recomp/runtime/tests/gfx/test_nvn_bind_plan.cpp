// SPDX-License-Identifier: GPL-3.0-or-later
// The bind decisions of the pool copy (src/gfx/nvn/nvn_bind_plan.h): which chunk a range lands in,
// when it has to stay in the pool instead, and the offset/available pair the caller binds with.
#include <cstdint>

#include "nvn_bind_plan.h"
#include "test_framework.h"

NXTEST_GROUP(gfx_nvn_bind_plan)

using namespace nxrt::nvn;

namespace {

constexpr uint64_t kPage = 4096;
constexpr uint64_t MiB = 1ull << 20;
constexpr uint64_t kGranule = 32 * MiB;                    // import_stride(): one chunk per granule
constexpr uint64_t kOverlap = 8 * MiB;                     // max(kMirrorCaptureOverlap, import_overlap())
constexpr uint64_t kMaxPages = (64 * MiB) / kPage;         // kMaxBindPages
constexpr uint64_t kPool = 640 * MiB;
constexpr uint64_t kPages = kPool / kPage;

// A pool whose chunks all have a buffer, which is the ordinary case.
struct AllChunks {
    bool operator()(uint64_t) const { return true; }
};
struct NoChunks {
    bool operator()(uint64_t) const { return false; }
};

BindPlan bind(uint64_t poff, uint64_t size, uint64_t avail = 0, uint64_t pool = kPool,
              uint64_t npages = kPages) {
    return plan_bind(poff, size, avail, pool, npages, kPage, kGranule, kOverlap, kMaxPages, AllChunks{});
}

}  // namespace

NXTEST(a_range_inside_one_chunk_is_planned) {
    const BindPlan p = bind(0, kPage);
    CHECK_EQ(static_cast<int>(p.escape), static_cast<int>(BindEscape::None));
    CHECK_EQ(p.chunk, static_cast<size_t>(0));
    CHECK_EQ(p.offset, 0ull);
    CHECK_EQ(p.avail, kGranule + kOverlap);                // the whole first chunk is reachable
    CHECK_EQ(p.first_page, 0ull);
    CHECK_EQ(p.last_page, 0ull);
}

NXTEST(a_zero_request_takes_what_the_pool_has_left) {
    // resolve_in_pool() reports the tail of the range it matched; a caller that passed size 0 means
    // "all of it", and the plan must not read that as "nothing to bind".
    CHECK_EQ(bind(0, 0, kPage).size, kPage);
    CHECK_EQ(bind(0, 0, 0).escape, BindEscape::NoPool);     // nothing there either
}

NXTEST(a_range_that_crosses_a_stride_boundary_still_fits) {
    // This is what the 8 MiB tail overlap is for: a vertex buffer that starts near the end of one
    // granule and runs into the next is served by the chunk it starts in, not pushed back to the pool.
    const BindPlan p = bind(30 * MiB, 8 * MiB);
    CHECK_EQ(static_cast<int>(p.escape), static_cast<int>(BindEscape::None));
    CHECK_EQ(p.chunk, static_cast<size_t>(0));
    CHECK_EQ(p.offset, 30 * MiB);
    CHECK_EQ(p.avail, 10 * MiB);                           // 40 MiB chunk end minus 30 MiB
}

NXTEST(a_range_past_the_chunk_tail_escapes_as_too_big) {
    // 30 MiB + 12 MiB = 42 MiB, past the 32 + 8 MiB the first chunk covers.
    CHECK_EQ(bind(30 * MiB, 12 * MiB).escape, BindEscape::TooBig);
}

NXTEST(the_second_chunk_starts_one_granule_later) {
    const BindPlan p = bind(33 * MiB, kPage);
    CHECK_EQ(static_cast<int>(p.escape), static_cast<int>(BindEscape::None));
    CHECK_EQ(p.chunk, static_cast<size_t>(1));
    CHECK_EQ(p.chunk_lo, kGranule);
    CHECK_EQ(p.offset, MiB);
    CHECK_EQ(p.avail, kGranule + kOverlap - MiB);
}

NXTEST(a_binding_past_the_cap_or_the_chunk_stays_in_the_pool) {
    // Both of these are kEscBig in the runtime, so the counter cannot tell them apart: 64 MiB is
    // exactly the page cap (16384 pages) and escapes because it is past the chunk it starts in,
    // while one page more escapes at the cap itself. Two different reasons, one counter - worth
    // knowing before reading the number as "bindings too large for a chunk".
    CHECK_EQ(bind(0, 64 * MiB).escape, BindEscape::TooBig);
    CHECK_EQ(bind(0, 64 * MiB + kPage).escape, BindEscape::TooBig);
    // Just under the cap still fits the chunk, so the cap alone never fires for a 32 MiB granule.
    CHECK_EQ(bind(0, kGranule + kOverlap).escape, BindEscape::None);
}

NXTEST(a_range_past_the_mirror_pages_is_no_mirror) {
    CHECK_EQ(bind(0, 2 * kPage, 0, kPool, 1).escape, BindEscape::NoMirror);      // last page 1, one page only
    CHECK_EQ(bind(0, kPage, 0, kPool, 0).escape, BindEscape::NoMirror);          // no pages at all
}

NXTEST(a_chunk_without_a_buffer_is_no_chunk) {
    const BindPlan p = plan_bind(0, kPage, 0, kPool, kPages, kPage, kGranule, kOverlap, kMaxPages, NoChunks{});
    CHECK_EQ(p.escape, BindEscape::NoChunk);
}

NXTEST(chunk_bounds_stop_at_the_end_of_the_pool) {
    uint64_t lo = 0, hi = 0;
    // The last chunk of a 640 MiB pool: 19 * 32 MiB = 608 MiB, +32 +8 would be 648, so it clamps.
    bind_chunk_bounds(19, kGranule, kPool, kOverlap, &lo, &hi);
    CHECK_EQ(lo, 608 * MiB);
    CHECK_EQ(hi, kPool);
    // A pool smaller than one granule is its own bound.
    bind_chunk_bounds(0, kGranule, 16 * MiB, kOverlap, &lo, &hi);
    CHECK_EQ(lo, 0ull);
    CHECK_EQ(hi, 16 * MiB);
    // Without the capture overlap a chunk is exactly one granule.
    bind_chunk_bounds(0, kGranule, kPool, 0, &lo, &hi);
    CHECK_EQ(hi, kGranule);
}

NXTEST(the_chunk_index_follows_the_granule_size) {
    CHECK_EQ(bind_plan_chunk_of(0, kPage, kGranule), static_cast<size_t>(0));
    CHECK_EQ(bind_plan_chunk_of(kGranule / kPage - 1, kPage, kGranule), static_cast<size_t>(0));   // last page of chunk 0
    CHECK_EQ(bind_plan_chunk_of(kGranule / kPage, kPage, kGranule), static_cast<size_t>(1));       // first page of chunk 1
    CHECK_EQ(bind_plan_chunk_of(5, kPage, 0), static_cast<size_t>(0));                             // no granule: guard, not a crash
}

NXTEST(the_last_page_is_inclusive) {
    // One page at poff is page 1, not pages 1 and 2: an off-by-one here truncates the tail of every bind.
    const BindPlan p = bind(kPage, kPage);
    CHECK_EQ(p.first_page, 1ull);
    CHECK_EQ(p.last_page, 1ull);
    const BindPlan q = bind(kPage, 2 * kPage);
    CHECK_EQ(q.last_page, 2ull);
}

NXTEST(four_k_nv12_ssbo_crossing_32mib_fits_with_12mib_overlap) {
    // XC2 4K NV12 video frame buffer (3840x2160x1.5 = 12,441,600 B = 0xBDD800) at pool offset 0x1F68100 in a 114 MiB pool.
    // With 8 MiB overlap it exceeds the 40 MiB chunk tail (0x2800000) and escapes as TooBig; with 12 MiB overlap (44 MiB chunk
    // tail) it fits inside mirror chunk 0 without falling back to disjoint host chunks.
    const uint64_t pool_114m = 114 * MiB;
    const uint64_t pages_114m = pool_114m / kPage;
    const uint64_t off = 0x1F68100ull;
    const uint64_t sz = 0xBDD800ull;

    const BindPlan esc = plan_bind(off, sz, 0, pool_114m, pages_114m, kPage, kGranule, 8 * MiB, kMaxPages, AllChunks{});
    CHECK_EQ(esc.escape, BindEscape::TooBig);

    const BindPlan fit = plan_bind(off, sz, 0, pool_114m, pages_114m, kPage, kGranule, 12 * MiB, kMaxPages, AllChunks{});
    CHECK_EQ(static_cast<int>(fit.escape), static_cast<int>(BindEscape::None));
    CHECK_EQ(fit.chunk, static_cast<size_t>(0));
    CHECK_EQ(fit.offset, off);
    CHECK_EQ(fit.size, sz);
}
