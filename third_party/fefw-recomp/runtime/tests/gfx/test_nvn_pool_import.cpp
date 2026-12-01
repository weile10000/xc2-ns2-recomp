// SPDX-License-Identifier: GPL-3.0-or-later
// Pool import / destruction policy and live Vulkan external-host-memory re-import tests (issues #162, #163).
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdlib>
#endif

#include "nvn_core.h"
#include "nvn_enums.h"
#include "nvn_gpu.h"
#include "nvn_gpu_internal.h"
#include "nvn_pool_policy.h"
#include "nxrt/gfx.h"
#include "test_framework.h"

NXTEST_GROUP(gfx_nvn_pool_import)

using nxrt::gfx::Device;
using nxrt::gfx::DeviceDesc;
using nxrt::gfx::ValidationStats;
using nxrt::nvn::be::MemoryPool;
using nxrt::nvn::be::Ref;
using nxrt::nvn::be::pool_register;
using nxrt::nvn::be::pool_unregister;
namespace gpu = nxrt::nvn::be::gpu;

namespace {

constexpr uint64_t MiB = 1ull << 20;

struct Rig {
    std::unique_ptr<Device> dev;
    uint64_t baseline_allocs = 0;
};

bool bring_up(Rig& r) {
    DeviceDesc dd;
    dd.validation = 1;
    dd.headless = 1;
    std::string err;
    r.dev = Device::create(dd, &err);
    if (!r.dev) {
        std::printf("    device: %s\n", err.c_str());
        return false;
    }
    CHECK(r.dev->validation_enabled());
    r.baseline_allocs = r.dev->memory_stats().allocations;
    if (!gpu::init_for_test(*r.dev, nullptr)) {
        std::printf("    back end did not start\n");
        return false;
    }
    return true;
}

void teardown(Rig& r) {
    if (!r.dev) return;
    gpu::finish();
    gpu::run_on_render_thread([] { gpu::flush_deferred_destroys(); });
    gpu::shutdown_for_test();
    const ValidationStats v = r.dev->validation_stats();
    std::printf("    validation: %llu errors, %llu warnings\n",
                static_cast<unsigned long long>(v.errors), static_cast<unsigned long long>(v.warnings));
    if (!v.first_error.empty()) std::printf("      first error: %s\n", v.first_error.c_str());
    CHECK_EQ(v.errors, 0ull);
    CHECK_EQ(v.warnings, 0ull);
    CHECK_EQ(r.dev->memory_stats().allocations, r.baseline_allocs);
    r.dev.reset();
}

void* alloc_page_aligned(size_t bytes) {
#ifdef _WIN32
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* p = nullptr;
    if (posix_memalign(&p, 4096, bytes) != 0) return nullptr;
    std::memset(p, 0, bytes);
    return p;
#endif
}

void free_page_aligned(void* p) {
    if (!p) return;
#ifdef _WIN32
    VirtualFree(p, 0, MEM_RELEASE);
#else
    std::free(p);
#endif
}

}  // namespace

NXTEST(chunk_unviewed_auto_enables_for_nvidia_and_mirror_capture) {
    // NVIDIA always allows unviewed chunking (even without mirror_capture).
    CHECK(gpu::pool_chunk_unviewed_auto(0x10DE, false));
    CHECK(gpu::pool_chunk_unviewed_auto(0x10DE, true));
    // Non-NVIDIA (AMD 0x1002, Intel 0x8086) enables disjoint unviewed chunking when mirror_capture is active,
    // staying whole-pool when mirror_capture is off.
    CHECK(!gpu::pool_chunk_unviewed_auto(0x1002, false));
    CHECK(gpu::pool_chunk_unviewed_auto(0x1002, true));
    CHECK(!gpu::pool_chunk_unviewed_auto(0x8086, false));
    CHECK(gpu::pool_chunk_unviewed_auto(0x8086, true));
}

NXTEST(span_overlap_guard_blocks_amd_when_chunk_imported) {
    const std::vector<bool> imported = {true, false, false, true};
    auto has_chunk = [&](size_t k) { return k < imported.size() && imported[k]; };
    const uint64_t stride = 32 * MiB;

    // Disjoint AMD span touching chunk 0 (imported) or chunk 3 (imported) must be skipped to avoid -1000072003.
    CHECK(gpu::pool_span_overlaps_disjoint_chunk(false, stride, stride, 0x1002, 0, 2 * stride, imported.size(), has_chunk));
    CHECK(gpu::pool_span_overlaps_disjoint_chunk(false, stride, stride, 0x1002, 2 * stride, 4 * stride, imported.size(), has_chunk));
    // Non-overlapping span across untouched chunks [1, 3) is allowed.
    CHECK(!gpu::pool_span_overlaps_disjoint_chunk(false, stride, stride, 0x1002, stride, 3 * stride, imported.size(), has_chunk));
    // Intel obeys the same disjoint guard.
    CHECK(gpu::pool_span_overlaps_disjoint_chunk(false, stride, stride, 0x8086, 0, 2 * stride, imported.size(), has_chunk));
    // NVIDIA, viewed pools (private section views), and overlapping-chunk mode do not trip the guard.
    CHECK(!gpu::pool_span_overlaps_disjoint_chunk(false, stride, stride, 0x10DE, 0, 2 * stride, imported.size(), has_chunk));
    CHECK(!gpu::pool_span_overlaps_disjoint_chunk(true, stride, stride, 0x1002, 0, 2 * stride, imported.size(), has_chunk));
    CHECK(!gpu::pool_span_overlaps_disjoint_chunk(false, stride + 8 * MiB, stride, 0x1002, 0, 2 * stride, imported.size(), has_chunk));
}

NXTEST(destroy_spread_skips_single_chunk_pool) {
    CHECK(!gpu::pool_destroy_should_spread(false, true, 0, 0));
    CHECK(!gpu::pool_destroy_should_spread(false, true, 1, 0));
    CHECK(!gpu::pool_destroy_should_spread(false, true, 0, 1));
    CHECK(gpu::pool_destroy_should_spread(false, true, 2, 0));
    CHECK(gpu::pool_destroy_should_spread(false, true, 1, 1));
    CHECK(!gpu::pool_destroy_should_spread(true, true, 4, 2));
    CHECK(!gpu::pool_destroy_should_spread(false, false, 4, 2));
}

NXTEST(range_crosses_chunk_detects_disjoint_and_film_boundaries) {
    const uint64_t stride = 32 * MiB;
    const uint64_t overlap = 8 * MiB;
    const uint64_t pool_size = 1024 * MiB;

    // Wholly inside chunk 0 or fitting inside the 8 MiB overlap tail when chunks overlap.
    CHECK(!gpu::pool_range_crosses_chunk(0, 16 * MiB, stride, stride, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(stride - 4096, 4096, stride, stride, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(stride - 4 * MiB, 8 * MiB, stride, stride + overlap, pool_size));
    // Longer than the 8 MiB overlap crosses even with overlapping chunks.
    CHECK(gpu::pool_range_crosses_chunk(stride - 4 * MiB, 16 * MiB, stride, stride + overlap, pool_size));

    // Disjoint chunks (clen == stride): crossing the 32 MiB boundary is detected, including XC2's 3840x2160
    // RGBA8 film texture storage at offset 0x0AB5A000 (+0x01FE0000 -> 0x0CB3A000 across 0x0C000000).
    CHECK(gpu::pool_range_crosses_chunk(stride - 4096, 8192, stride, stride, pool_size));
    CHECK(gpu::pool_range_crosses_chunk(0x0AB5A000ull, 0x01FE0000ull, stride, stride, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(0x0A000000ull, 0x01FE0000ull, stride, stride, pool_size));

    // Zero size, zero stride, or out-of-bounds ranges return false (handled as unresolved elsewhere).
    CHECK(!gpu::pool_range_crosses_chunk(0, 0, stride, stride, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(0, 4096, 0, 0, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(pool_size, 4096, stride, stride, pool_size));
    CHECK(!gpu::pool_range_crosses_chunk(pool_size - 4096, 8192, stride, stride, pool_size));
}

NXTEST(flush_deferred_destroys_drains_chained_closures_and_is_noop_off_render_thread) {
    Rig r;
    if (!bring_up(r)) {
        CHECK(false);
        return;
    }
    std::atomic<int> stage1{0};
    std::atomic<int> stage2{0};
    gpu::defer_destroy([&] {
        stage1.fetch_add(1);
        gpu::defer_destroy([&] { stage2.fetch_add(1); });
    });

    // Calling outside the render thread must safely no-op without deadlocking.
    gpu::flush_deferred_destroys();
    CHECK_EQ(stage1.load(), 0);
    CHECK_EQ(stage2.load(), 0);

    // Calling on the render thread drains both the outer closure and the closure it chained.
    gpu::run_on_render_thread([&] { gpu::flush_deferred_destroys(); });
    CHECK_EQ(stage1.load(), 1);
    CHECK_EQ(stage2.load(), 1);
    teardown(r);
}

NXTEST(same_host_va_pool_reimport_succeeds_without_dummy_fallback) {
    Rig r;
    if (!bring_up(r)) {
        CHECK(false);
        return;
    }
    if (!r.dev->features().external_memory_host) {
        teardown(r);
        nxtest::skip("VK_EXT_external_memory_host is not available on this GPU");
        return;
    }

    constexpr size_t kBytes = 64 * 1024;
    void* mem = alloc_page_aligned(kBytes);
    CHECK(mem != nullptr);
    if (!mem) {
        teardown(r);
        return;
    }

    const uint64_t addr = reinterpret_cast<uint64_t>(mem);
    for (int iter = 0; iter < 3; ++iter) {
        Ref<MemoryPool> p(new MemoryPool());
        p->base = static_cast<uint8_t*>(mem);
        p->gpu_base = addr;
        p->size = kBytes;
        p->flags = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
        pool_register(p.get());

        gpu::BufRef resolved;
        VkBuffer dummy = VK_NULL_HANDLE;
        gpu::run_on_render_thread([&] {
            dummy = gpu::dummy_buffer();
            resolved = gpu::resolve_buffer(addr, 4096);
        });
        CHECK(resolved.ok);
        CHECK(resolved.buffer != VK_NULL_HANDLE);
        CHECK(resolved.buffer != dummy);
        CHECK_EQ(resolved.offset, 0ull);
        CHECK_EQ(resolved.avail, static_cast<VkDeviceSize>(kBytes));

        pool_unregister(p.get());
        p->dead.store(true);
        // Drop the pool immediately before the next same-VA iteration without manually calling gpu::finish()
        // so deferred pool teardown + render-thread flush/retry paths are exercised cleanly.
        p = Ref<MemoryPool>();
    }

    teardown(r);
    free_page_aligned(mem);
}
