// SPDX-License-Identifier: GPL-3.0-or-later
// Pure pool import/destruction policy helpers shared between nvn_gpu_pool.cpp and unit tests.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace nxrt::nvn::be::gpu {

constexpr uint32_t kVendorNvidia = 0x10DE;

// Auto decision for unviewed (VAMM / MapPhysicalMemory) chunking when [nvn] pool_chunk_unviewed is unset.
// NVIDIA always chunks; non-NVIDIA (AMD/Intel) chunks under mirror_capture using disjoint 32 MiB host slices. Combined
// with 12 MiB mirror overlap (covering 4K NV12 0xBDD800 SSBOs with 0 escapes) and cross-chunk transfer/SSBO handling,
// this eliminates the RX 6800 XT 4K DLC film flicker (verified 2026-12-02: 60.0 fps, 0 escapes, 0 errors) while fixing
// #162/#163 by default without whole-pool VAMM pinning.
inline bool pool_chunk_unviewed_auto(uint32_t vendor_id, bool mirror_capture) {
    return vendor_id == kVendorNvidia || mirror_capture;
}

// True when a non-NVIDIA disjoint unviewed span [s0, s1) would overlap at least one already-imported chunk.
template <class ChunkImportedFn>
inline bool pool_span_overlaps_disjoint_chunk(bool viewed, uint64_t clen, uint64_t stride, uint32_t vendor_id,
                                              uint64_t s0, uint64_t s1, size_t chunk_count,
                                              ChunkImportedFn&& chunk_imported) {
    if (viewed || !stride || clen != stride || vendor_id == kVendorNvidia || s1 <= s0 || chunk_count == 0) {
        return false;
    }
    const uint64_t k0 = s0 / stride;
    const uint64_t k1 = std::min<uint64_t>((s1 - 1) / stride + 1, static_cast<uint64_t>(chunk_count));
    for (uint64_t k = k0; k < k1; ++k) {
        if (chunk_imported(static_cast<size_t>(k))) return true;
    }
    return false;
}

// True when [off, off + size) lies inside the pool but crosses past the end of its starting chunk.
inline bool pool_range_crosses_chunk(uint64_t off, uint64_t size, uint64_t stride, uint64_t clen, uint64_t pool_size) {
    if (!size || !stride || off >= pool_size || size > pool_size - off) return false;
    const uint64_t k = off / stride;
    const uint64_t k_off = k * stride;
    const uint64_t k_end = clen >= pool_size - k_off ? pool_size : k_off + clen;
    return off + size > k_end;
}

// Only spread chunk frees when a pool actually has multiple chunks/spans; single-chunk pools are already deferred by destroy_pool_gpu.
inline bool pool_destroy_should_spread(bool shutting_down, bool backend_active, size_t chunk_count, size_t span_count) {
    return !shutting_down && backend_active && (chunk_count + span_count > 1);
}

}  // namespace nxrt::nvn::be::gpu
