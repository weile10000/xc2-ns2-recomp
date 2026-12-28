// SPDX-License-Identifier: GPL-3.0-or-later
// Semantics adapted from SuperMarioWonderRecomp runtime/src/kernel.cpp and svc_process.cpp (MIT, Copyright (c) 2026 BelmanteGu); see THIRD_PARTY_NOTICES.md.
// Memory SVC group (include/nxrt/svc.h): heap, MapMemory/UnmapMemory, QueryMemory, permission and attribute calls, shared,
// transfer and physical memory views in the alias region. The address space and the Horizon vm map are in include/nxrt/memory.h.
#include <windows.h>

#include <algorithm>
#include <bit>

#include <cstddef>
#include <cstring>
#include <functional>
#include <map>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/game.h"
#include "nxrt/write_watch.h"
#include "nxrt/ftrace.h"
#include "nxrt/abi.h"
#include "nxrt/gauge.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "nxrt/services.h"
#include "nxrt/svc.h"

namespace nxrt {
namespace {

constexpr const char* kTag = "svc";
constexpr uint64_t kHeapGranule = 0x200000;        // SetHeapSize: size must be a multiple of 2 MiB
constexpr uint64_t kHeapOverhead = 0x4000000;       // same overhead GetInfo(UsedMemorySize) adds to the heap
constexpr uint64_t kMaxHeapSvc = 0x100000000ull;   // SetHeapSize: larger than 4 GiB is refused
constexpr uint64_t kPageMask = mem::kPage - 1;
constexpr uint32_t kPermR = 1;                     // svc permission bits, same as mem::vm_set perm bits (bit0 R, bit1 W)
constexpr uint32_t kPermRW = 3;

inline unsigned long long U(uint64_t v) { return v; }

// Names of the Horizon memory states, so the MapPhysicalMemory diagnostic below says who owns a range instead of a number.
const char* mem_state_name(uint32_t s) {
    switch (s) {
        case mem::kMemFree: return "free";
        case mem::kMemIo: return "io";
        case mem::kMemStatic: return "static";
        case mem::kMemCode: return "code";
        case mem::kMemCodeData: return "code-data";
        case mem::kMemHeap: return "heap";
        case mem::kMemShared: return "shared";
        case mem::kMemStack: return "stack";
        case mem::kMemThreadLocal: return "thread-local";
        case mem::kMemTransfer: return "transfer";
        case mem::kMemAlias: return "alias";
        case mem::kMemInaccessible: return "inaccessible";
        default: return "?";
    }
}

// Guards the heap size, the MapMemory list and the alias-region windows below.
std::mutex g_mu;
uint64_t g_heap_cur = 0;                           // bytes; meaningful while mem::heap_exists()

// MapMemory mappings: dst (stack region) is a view of src (heap) that stays writable only through dst.
struct MapRec {
    uint64_t dst, src, size;
    uint32_t src_state, src_perm;   // what the source was before the map (heap, or CodeData for a module's static buffer): UnmapMemory puts it back
};
std::vector<MapRec> g_maps;
// Ranges given the PermissionLocked attribute (SetMemoryAttribute, 16.0.0+): start -> size. The SDK's rtld locks each module's
// RELRO after making it read-only; the kernel then refuses SetMemoryPermission there and QueryMemory reports the attribute.
std::map<uint64_t, uint64_t> g_perm_locked;
constexpr uint32_t kAttrUncached = 0x08, kAttrPermissionLocked = 0x10;   // svc::MemoryAttribute bits
bool overlaps_perm_locked(uint64_t addr, uint64_t size) {   // call with g_mu held
    auto it = g_perm_locked.upper_bound(addr);
    if (it != g_perm_locked.begin()) {
        auto p = std::prev(it);
        if (p->first + p->second > addr) return true;
    }
    return it != g_perm_locked.end() && it->first < addr + size;
}

// Host views in the alias region made by MapSharedMemory and MapTransferMemory, keyed by their address (MapPhysicalMemory: g_phys).
enum class WinKind : uint8_t { Shared, Transfer };
struct Window {
    uint64_t size;
    WinKind kind;
    uint64_t saved;  // Shared: the object's own buffer while mapped. Transfer: the owner's address.
};
std::map<uint64_t, Window> g_windows;

uint64_t heap_now() { return mem::heap_exists() ? g_heap_cur : 0; }  // call with g_mu held

// Every byte of [addr, addr+size) lies inside [base, base+len). size is non-zero (callers reject zero sizes first).
bool within(uint64_t addr, uint64_t size, uint64_t base, uint64_t len) {
    return size <= len && addr >= base && addr - base <= len - size;
}
bool in_stack(uint64_t addr, uint64_t size) { return within(addr, size, mem::kStackBase, mem::kStackSize); }
bool in_heap(uint64_t addr, uint64_t size, uint64_t heap) { return within(addr, size, mem::kHeapBase, heap); }
// Every block of [addr, addr + size) is a module's .data/.bss (CodeData or AliasCodeData): states the kernel lets a process reprotect
// (mesosphere: KMemoryState_FlagCanReprotect; the SDK's rtld makes each module's RELRO read-only with SetMemoryPermission).
bool all_code_data(uint64_t addr, uint64_t size) {
    constexpr uint32_t kMemAliasCodeData = 0x09;   // svc::MemoryState_AliasCodeData (not in mem::)
    if (addr + size < addr) return false;
    for (uint64_t a = addr, end = addr + size; a < end;) {
        const mem::VmInfo b = mem::vm_query(a);
        if (b.state != mem::kMemCodeData && b.state != kMemAliasCodeData) return false;
        a = b.addr + b.size;
    }
    return true;
}

// The map region: where MapSharedMemory / MapTransferMemory / MapPhysicalMemory destinations may be, the ASLR region GetInfo reports
// (svc_info.cpp: 0x8000000 + 0x7FF8000000). The SDK picks random free addresses in it (StackGuardManager::MapAtRandomAddress) and retries
// on a refusal, so any address the host can give out exactly is accepted.
constexpr uint64_t kMapRegionBase = 0x0008000000ull, kMapRegionSize = 0x7FF8000000ull;
// The guest layout owns [kMainBase, kKernelBase + kKernelSize) (images, HLE thunks, heap view, stacks, kernel region): only the alias
// region of that span and everything below the main image is open for map calls.
bool in_map_region(uint64_t addr, uint64_t size) {
    // Drop init()'s placeholder alias guard before any host view or MapPhysicalMemory granule checks MEM_FREE.
    mem::release_alias_guard();
    // The HLE thunk slots are placeholders that are never mapped, so a map call must not take them (VirtualAlloc would succeed).
    if (within(addr, size, mem::kHleBase, mem::kHleSize)) return false;
    // Everything from the ASLR region up to the SDK modules is open, not only what lies below the main image: the retail 3.0.1
    // sdk asks for MapSharedMemory at a randomly picked address and picked 0x7455cb0000, in the gap between main's image and the
    // SDK base (HANDOVER 90). alias_alloc() still refuses anything the host already has mapped (the images, the heap view, the
    // stacks, the kernel region), so the guard that matters stays.
    return within(addr, size, kMapRegionBase, mem::kSdkBase - kMapRegionBase) || within(addr, size, mem::alias_base(), mem::kAliasSize);
}

std::map<uint64_t, uint64_t> g_reserve_base;   // window address -> base of its host reservation (differs when addr is not 64 KiB aligned)

// ---- gauges (include/nxrt/gauge.h): every callback takes g_mu, the lock of the state it reads ----
// Removes its gauge when the file's statics are torn down (declared after the containers above, so it goes first).
struct GaugeHook {
    const char* name;
    GaugeHook(const char* n, std::function<int64_t()> f) : name(n) { gauge_register(n, std::move(f)); }
    ~GaugeHook() { gauge_unregister(name); }
};
GaugeHook gauge_heap_bytes("mem.heap_bytes", [] {   // SetHeapSize value (guest heap in use)
    std::lock_guard lk(g_mu);
    return static_cast<int64_t>(heap_now());
});
GaugeHook gauge_maps("mem.maps", [] {   // MapMemory mappings still live (the list only shrinks on UnmapMemory)
    std::lock_guard lk(g_mu);
    return static_cast<int64_t>(g_maps.size());
});
GaugeHook gauge_map_bytes("mem.map_bytes", [] {
    std::lock_guard lk(g_mu);
    uint64_t n = 0;
    for (const MapRec& r : g_maps) n += r.size;
    return static_cast<int64_t>(n);
});
GaugeHook gauge_windows("mem.windows", [] {   // MapSharedMemory / MapTransferMemory / MapPhysicalMemory views live in the alias region
    std::lock_guard lk(g_mu);
    return static_cast<int64_t>(g_windows.size());
});
GaugeHook gauge_window_bytes("mem.window_bytes", [] {
    std::lock_guard lk(g_mu);
    uint64_t n = 0;
    for (const auto& kv : g_windows) n += kv.second.size;
    return static_cast<int64_t>(n);
});
GaugeHook gauge_alias_reservations("mem.alias_reservations", [] {   // host reservations behind those windows
    std::lock_guard lk(g_mu);
    return static_cast<int64_t>(g_reserve_base.size());
});

// ---- host reservations released off the guest thread -------------------------------------------------------------------
// UnmapPhysicalMemory of a whole pool releases one host reservation per 64 KiB granule: XC2 NS2 unmaps its 640 MiB mesh pools in one
// call, 10241 VirtualFree(MEM_RELEASE) of ~6.3 us each (each one flushes the address translations of every core), 64.6 of the call's
// 69.2 ms on the game's presenting thread (a ~70 ms frame, 2026-11-20). The bookkeeping (g_phys, the vm map, the write tracker) stays in
// the call; for an unmap of 4 MiB or more the VirtualFree calls go to this thread (a smaller one releases at once). The guest does not touch pages it unmapped. Everything that reserves host memory in
// the alias region (map_physical_memory, alias_alloc) waits for the queue first, so a granule is never reserved again before it is free.
std::mutex g_rel_mu;
std::condition_variable g_rel_cv, g_rel_done_cv;
std::vector<uint64_t> g_rel_queue;   // granule bases to release
bool g_rel_busy = false;             // the thread holds a batch taken off the queue

void release_thread() {
    std::vector<uint64_t> batch;
    for (;;) {
        {
            std::unique_lock lk(g_rel_mu);
            g_rel_busy = false;
            g_rel_done_cv.notify_all();
            g_rel_cv.wait(lk, [] { return !g_rel_queue.empty(); });
            batch.swap(g_rel_queue);
            g_rel_busy = true;
        }
        for (uint64_t g : batch)
            if (!VirtualFree(reinterpret_cast<void*>(g), 0, MEM_RELEASE))
                NXLOG_E(kTag, "UnmapPhysicalMemory: releasing %llx failed, error %lu", U(g), static_cast<unsigned long>(GetLastError()));
        batch.clear();
    }
}

void release_later(uint64_t g) {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(release_thread).detach(); });
    std::lock_guard lk(g_rel_mu);
    g_rel_queue.push_back(g);
    g_rel_cv.notify_one();
}

// Returns once every queued release is done. Cheap when nothing is queued.
void release_wait() {
    std::unique_lock lk(g_rel_mu);
    g_rel_done_cv.wait(lk, [] { return g_rel_queue.empty() && !g_rel_busy; });
}

// Reserves and commits [addr, addr+size) at exactly addr. A host reservation starts on a 64 KiB boundary, so a page-aligned address is
// served by reserving the enclosing 64 KiB range and committing the pages. False when any of it is taken by something else.
bool alias_alloc(uint64_t addr, uint64_t size) {
    const uint64_t base = addr & ~(mem::kAllocGranularity - 1);
    const uint64_t end = (addr + size + mem::kAllocGranularity - 1) & ~(mem::kAllocGranularity - 1);
    release_wait();   // a granule unmapped just before may still be reserved
    void* p = VirtualAlloc(reinterpret_cast<void*>(base), static_cast<SIZE_T>(end - base), MEM_RESERVE, PAGE_READWRITE);
    if (!p) return false;
    if (reinterpret_cast<uint64_t>(p) != base ||
        !VirtualAlloc(reinterpret_cast<void*>(addr), static_cast<SIZE_T>(size), MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree(p, 0, MEM_RELEASE);
        return false;
    }
    g_reserve_base[addr] = base;
    return true;
}

// Releases a window made by alias_alloc (its base address, whole allocation).
void alias_free(uint64_t addr) {
    uint64_t base = addr;
    auto it = g_reserve_base.find(addr);
    if (it != g_reserve_base.end()) {
        base = it->second;
        g_reserve_base.erase(it);
    }
    if (!VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE)) {
        NXLOG_E(kTag, "VirtualFree(%llx) failed, error %lu", U(base), static_cast<unsigned long>(GetLastError()));
    }
}

// Logs the refused call with its argument values and sets the result code.
void fail(::Ctx* c, const char* what, uint32_t rc, uint64_t a, uint64_t b, uint64_t d) {
    NXLOG_W(kTag, "%s returned 0x%X (args %llx, %llx, %llx)", what, rc, U(a), U(b), U(d));
    svc_ret(c, rc);
}

// ---- SetHeapSize (0x01) ------------------------------------------------------------------------------------------------------
void set_heap_size(::Ctx* c) {
    const uint64_t size = reg(c, 1);
    NXLOG_I("svc", "SetHeapSize(0x%llx)", static_cast<unsigned long long>(size));
    if (size % kHeapGranule) {
        fail(c, "SetHeapSize", kernel::kInvalidSize, size, 0, 0);
        return;
    }
    // Switch 1 kernels refuse more than 4 GiB; Switch 2 applications set heaps of several GiB (only nxrt's heap region bounds them)
    const bool s2 = game::info().platform == game::Platform::Switch2;
    if ((!s2 && size > kMaxHeapSvc) || size > mem::kHeapMax) {
        fail(c, "SetHeapSize", kernel::kOutOfMemory, size, 0, 0);
        return;
    }
    {   // the kernel's resource limit: heap + module images + overhead must fit the physical memory it advertises (GetInfo TotalMemorySize)
        uint64_t images = 0;
        for (Module* m : modules()) images += m->size();
        if (size + images + kHeapOverhead > svc_total_memory()) {
            fail(c, "SetHeapSize", kernel::kOutOfMemory, size, images, svc_total_memory());
            return;
        }
    }
    std::lock_guard lk(g_mu);
    if (!mem::heap_exists()) {
        if (!mem::heap_create(0)) {
            fail(c, "SetHeapSize", kernel::kOutOfMemory, size, 0, 0);
            return;
        }
        g_heap_cur = 0;  // a fresh heap (first call, or after mem::shutdown)
    }
    const uint64_t old = g_heap_cur;
    if (size > old && !mem::heap_commit(old, size - old)) {
        fail(c, "SetHeapSize (commit)", kernel::kOutOfMemory, size, old, 0);
        return;
    }
    if (size < old && !mem::heap_decommit(size, old - size)) {
        fail(c, "SetHeapSize (decommit)", kernel::kInvalidMemoryState, size, old, 0);
        return;
    }
    // Only the changed tail is touched in the vm map, so permissions set by SetMemoryPermission on the rest survive.
    if (size > old) mem::vm_set(mem::kHeapBase + old, size - old, mem::kMemHeap, kPermRW);
    if (size < old) mem::vm_set(mem::kHeapBase + size, old - size, mem::kMemFree, 0);
    g_heap_cur = size;
    reg(c, 1) = mem::kHeapBase;
    NXLOG_I(kTag, "SetHeapSize: guest heap %llu MiB, host commit %llu MiB (%s)", static_cast<unsigned long long>(size >> 20),
            static_cast<unsigned long long>(mem::heap_committed() >> 20),
            mem::heap_committed() >= size ? "all eager" : "the rest commits on first touch, [memory] heap_commit_mb");
    NXLOG_D(kTag, "SetHeapSize(%llx) -> %llx (was %llx)", U(size), U(mem::kHeapBase), U(old));
    svc_ret(c, kernel::kOk);
}

// ---- SetMemoryPermission (0x02) ----------------------------------------------------------------------------------------------
void set_memory_permission(::Ctx* c) {
    const uint64_t addr = reg(c, 0), size = reg(c, 1);
    const uint32_t perm = static_cast<uint32_t>(reg(c, 2));
    if (addr & kPageMask) {
        fail(c, "SetMemoryPermission", kernel::kInvalidAddress, addr, size, perm);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "SetMemoryPermission", kernel::kInvalidSize, addr, size, perm);
        return;
    }
    if (perm != 0 && perm != kPermR && perm != kPermRW) {
        fail(c, "SetMemoryPermission", kernel::kInvalidPermission, addr, size, perm);
        return;
    }
    std::lock_guard lk(g_mu);
    const bool inside = in_heap(addr, size, heap_now()) || in_stack(addr, size) || all_code_data(addr, size);
    if (!inside || !mem::is_mapped(addr, size) || overlaps_perm_locked(addr, size)) {
        fail(c, "SetMemoryPermission", kernel::kInvalidMemoryState, addr, size, perm);
        return;
    }
    const mem::Prot p = perm == 0 ? mem::Prot::None : (perm == kPermR ? mem::Prot::R : mem::Prot::RW);
    if (!mem::protect(addr, size, p)) {
        fail(c, "SetMemoryPermission (protect)", kernel::kInvalidMemoryState, addr, size, perm);
        return;
    }
    mem::vm_set(addr, size, mem::vm_query(addr).state, perm);
    NXLOG_D(kTag, "SetMemoryPermission(%llx, %llx, %u)", U(addr), U(size), perm);
    svc_ret(c, kernel::kOk);
}

// ---- SetMemoryAttribute (0x03) -----------------------------------------------------------------------------------------------
// The mask and value checks are mesosphere's: the bits are Uncached (8) and PermissionLocked (16); PermissionLocked can only be set.
// Uncached is a no-op here. PermissionLocked needs module .data/.bss (CodeData, mesosphere FlagCanPermissionLock) and is recorded.
void set_memory_attribute(::Ctx* c) {
    const uint64_t addr = reg(c, 0), size = reg(c, 1);
    const uint32_t mask = static_cast<uint32_t>(reg(c, 2)), value = static_cast<uint32_t>(reg(c, 3));
    if (addr & kPageMask) {
        fail(c, "SetMemoryAttribute", kernel::kInvalidAddress, addr, size, mask);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "SetMemoryAttribute", kernel::kInvalidSize, addr, size, mask);
        return;
    }
    constexpr uint32_t kSupported = kAttrUncached | kAttrPermissionLocked;
    if ((mask | value) != mask || (mask | value | kSupported) != kSupported ||
        (mask & kAttrPermissionLocked) != (value & kAttrPermissionLocked)) {
        fail(c, "SetMemoryAttribute", kernel::kInvalidCombination, addr, mask, value);
        return;
    }
    if (addr + size < addr) {
        fail(c, "SetMemoryAttribute", kernel::kInvalidMemoryState, addr, mask, value);
        return;
    }
    if (mask & kAttrPermissionLocked) {
        std::lock_guard lk(g_mu);
        if (!all_code_data(addr, size) || overlaps_perm_locked(addr, size)) {
            fail(c, "SetMemoryAttribute (permission lock)", kernel::kInvalidMemoryState, addr, mask, value);
            return;
        }
        g_perm_locked.emplace(addr, size);
    }
    NXLOG_D(kTag, "SetMemoryAttribute(%llx, %llx, mask %u, value %u)", U(addr), U(size), mask, value);
    svc_ret(c, kernel::kOk);
}

// ---- SetGpuMemoryAttribute (0x80, Switch 2) ----------------------------------------------------------------------------------
// Switch 2 kernels add GPU memory attribute calls (0x80-0x82). Guest memory is plain host memory here and the GPU is the host's
// Vulkan device, so there is no attribute to change: log the arguments (the layout is not documented yet) and succeed.
void set_gpu_memory_attribute(::Ctx* c) {
    NXLOG_D(kTag, "SetGpuMemoryAttribute(%llx, %llx, %llx, %llx)", U(reg(c, 0)), U(reg(c, 1)), U(reg(c, 2)), U(reg(c, 3)));
    svc_ret(c, kernel::kOk);
}

// ---- MapMemory (0x04) / UnmapMemory (0x05) -----------------------------------------------------------------------------------
void map_memory(::Ctx* c) {
    const uint64_t dst = reg(c, 0), src = reg(c, 1), size = reg(c, 2);
    if ((dst | src) & kPageMask) {
        fail(c, "MapMemory", kernel::kInvalidAddress, dst, src, size);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "MapMemory", kernel::kInvalidSize, dst, src, size);
        return;
    }
    static const uint16_t zid = ft::zone_id("MapMemory.pages");
    ft::Scope zs(zid, 1000000, static_cast<uint32_t>(size >> 12));
    uint64_t tq0 = ft::now_ns();
    std::lock_guard lk(g_mu);
    ft::event(ft::zone_id("mm.lock"), tq0, ft::now_ns(), 0); tq0 = ft::now_ns();
    // The source is heap memory or the .data/.bss of a loaded module (state CodeData): the SDK maps thread stacks that live in its
    // own static data (MapAliasStack of a static buffer), which the console allows.
    const mem::VmInfo sv = mem::vm_query(src);
    const bool src_code_data = sv.state == mem::kMemCodeData && src >= sv.addr && src + size <= sv.addr + sv.size;
    // The source is heap memory, a module's .data/.bss (CodeData) or - retail 3.0.1 - memory VAMM handed out in the alias region:
    // the game maps its thread stacks out of the region nn::os::AllocateAddressRegion gave it, not out of the heap
    // (MapMemory(0x7c8b9a4000, 0x30c1340000, 0x40000) refused with 0xD401, HANDOVER 90).
    const bool src_vamm = within(src, size, mem::alias_base(), mem::kAliasSize);
    if (!in_stack(dst, size) || !(in_heap(src, size, heap_now()) || src_code_data || src_vamm) || !mem::is_mapped(src, size)) {
        fail(c, "MapMemory (range)", kernel::kInvalidMemoryState, dst, src, size);
        return;
    }
    ft::event(ft::zone_id("mm.checks"), tq0, ft::now_ns(), 0); tq0 = ft::now_ns();
    // The destination must be free in the vm map, as on hardware: mapping over a live block would break its bookkeeping.
    const mem::VmInfo d = mem::vm_query(dst);
    if (d.state != mem::kMemFree || d.addr + d.size < dst + size) {
        fail(c, "MapMemory (destination in use)", kernel::kInvalidMemoryState, dst, src, size);
        return;
    }
    if (!mem::commit(dst, size, mem::Prot::RW)) {
        fail(c, "MapMemory (commit)", kernel::kOutOfMemory, dst, src, size);
        return;
    }
    ft::event(ft::zone_id("mm.commit"), tq0, ft::now_ns(), 0); tq0 = ft::now_ns();
    std::memcpy(reinterpret_cast<void*>(dst), reinterpret_cast<const void*>(src), size);
    ft::event(ft::zone_id("mm.memcpy"), tq0, ft::now_ns(), 0); tq0 = ft::now_ns();
    const mem::VmInfo src_before = mem::vm_query(src);
    mem::vm_set(src, size, src_before.state, 0);  // the source is no-access while mapped; before the host pages are (mem::is_mapped trusts the map)
    if (!mem::protect(src, size, mem::Prot::None)) {
        mem::vm_set(src, size, src_before.state, src_before.perm);
        mem::decommit(dst, size);
        fail(c, "MapMemory (protect source)", kernel::kInvalidMemoryState, dst, src, size);
        return;
    }
    ft::event(ft::zone_id("mm.protect"), tq0, ft::now_ns(), 0); tq0 = ft::now_ns();
    mem::vm_set(dst, size, mem::kMemStack, kPermRW);
    ft::event(ft::zone_id("mm.vmset"), tq0, ft::now_ns(), 0);
    g_maps.push_back(MapRec{dst, src, size, src_before.state, src_before.perm});
    NXLOG_D(kTag, "MapMemory(dst %llx, src %llx, size %llx)", U(dst), U(src), U(size));
    svc_ret(c, kernel::kOk);
}

void unmap_memory(::Ctx* c) {
    const uint64_t dst = reg(c, 0), src = reg(c, 1), size = reg(c, 2);
    if ((dst | src) & kPageMask) {
        fail(c, "UnmapMemory", kernel::kInvalidAddress, dst, src, size);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "UnmapMemory", kernel::kInvalidSize, dst, src, size);
        return;
    }
    std::lock_guard lk(g_mu);
    for (size_t i = 0; i < g_maps.size(); i++) {
        MapRec& r = g_maps[i];
        // A whole mapping, or its first or last part (the rest stays mapped).
        const bool prefix = dst == r.dst && src == r.src && size <= r.size;
        const bool suffix = size <= r.size && dst + size == r.dst + r.size && src + size == r.src + r.size;
        if (!prefix && !suffix) continue;
        // The source is no-access while mapped: it must be made writable before the copy back.
        if (!mem::protect(src, size, mem::Prot::RW)) {
            fail(c, "UnmapMemory (protect source)", kernel::kInvalidMemoryState, dst, src, size);
            return;
        }
        std::memcpy(reinterpret_cast<void*>(src), reinterpret_cast<const void*>(dst), size);
        // Stop QueryMemory advertising the destination before its pages go away.
        mem::vm_set(dst, size, mem::kMemFree, 0);
        if (!mem::decommit(dst, size)) NXLOG_E(kTag, "UnmapMemory: decommit(%llx, %llx) failed", U(dst), U(size));
        if (r.src_perm != kPermRW) {   // the copy back needed it writable; the source had less (SetMemoryPermission before the map)
            const mem::Prot back = r.src_perm == 0 ? mem::Prot::None : (r.src_perm == kPermR ? mem::Prot::R : mem::Prot::RW);
            if (back != mem::Prot::RW && !mem::protect(src, size, back)) NXLOG_E(kTag, "UnmapMemory: protect(%llx, %llx) failed", U(src), U(size));
        }
        mem::vm_set(src, size, r.src_state, r.src_perm);
        if (prefix) {
            r.dst += size;
            r.src += size;
        }
        r.size -= size;
        if (r.size == 0) g_maps.erase(g_maps.begin() + static_cast<std::ptrdiff_t>(i));
        NXLOG_D(kTag, "UnmapMemory(dst %llx, src %llx, size %llx)", U(dst), U(src), U(size));
        svc_ret(c, kernel::kOk);
        return;
    }
    fail(c, "UnmapMemory (no such mapping)", kernel::kInvalidMemoryState, dst, src, size);
}

// ---- QueryMemory (0x06) ------------------------------------------------------------------------------------------------------
// Writes the 0x28-byte MemoryInfo at x0; x1 (PageInfo) is 0.
struct MemoryInfo {
    uint64_t base_address;
    uint64_t size;
    uint32_t type;
    uint32_t attribute;
    uint32_t permission;
    uint32_t ipc_refcount;
    uint32_t device_refcount;
    uint32_t padding;
};
static_assert(sizeof(MemoryInfo) == 0x28, "MemoryInfo is 0x28 bytes");

void query_memory(::Ctx* c) {
    const uint64_t out = reg(c, 0), addr = reg(c, 2);
    if (!out) {
        fail(c, "QueryMemory", kernel::kInvalidAddress, out, addr, 0);
        return;
    }
    const mem::VmInfo vi = mem::vm_query(addr);
    MemoryInfo info{};
    info.base_address = vi.addr;
    info.size = vi.size;
    info.type = vi.state;
    info.permission = vi.perm;
    {
        std::lock_guard lk(g_mu);
        if (vi.state != mem::kMemFree && overlaps_perm_locked(vi.addr, vi.size)) info.attribute |= kAttrPermissionLocked;
    }
    std::memcpy(reinterpret_cast<void*>(out), &info, sizeof info);
    reg(c, 1) = 0;
    NXLOG_D(kTag, "QueryMemory(%llx) -> base %llx size %llx type %u perm %u", U(addr), U(vi.addr), U(vi.size), vi.state,
            vi.perm);
    svc_ret(c, kernel::kOk);
}

// ---- MapSharedMemory (0x13) / UnmapSharedMemory (0x14) ----------------------------------------------------------------------
// The guest picks the address in the alias region. The object's buffer is copied to it and the object then works on that view
// (s->host = addr), so services write straight into the guest's copy. Unmap copies the view back into the object's own buffer.
void map_shared_memory(::Ctx* c) {
    const uint32_t h = static_cast<uint32_t>(reg(c, 0));
    const uint64_t addr = reg(c, 1), size = reg(c, 2);
    const uint32_t perm = static_cast<uint32_t>(reg(c, 3));
    auto s = kernel::handle_as<kernel::KSharedMemory>(h);
    if (!s) {
        fail(c, "MapSharedMemory (handle)", kernel::kInvalidHandle, h, addr, size);
        return;
    }
    if (addr & kPageMask) {
        fail(c, "MapSharedMemory", kernel::kInvalidAddress, addr, size, h);
        return;
    }
    if (size == 0 || (size & kPageMask) || size > s->size) {
        fail(c, "MapSharedMemory", kernel::kInvalidSize, addr, size, s->size);
        return;
    }
    std::lock_guard lk(g_mu);
    if (!in_map_region(addr, size) || !alias_alloc(addr, size)) {
        fail(c, "MapSharedMemory (address)", kernel::kInvalidMemoryState, addr, size, h);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(addr), reinterpret_cast<const void*>(s->host), size);
    g_windows[addr] = Window{size, WinKind::Shared, s->host};
    s->host = addr;
    mem::vm_set(addr, size, mem::kMemShared, perm);
    NXLOG_D(kTag, "MapSharedMemory(handle %x, addr %llx, size %llx, perm %u)", h, U(addr), U(size), perm);
    svc_ret(c, kernel::kOk);
}

void unmap_shared_memory(::Ctx* c) {
    const uint32_t h = static_cast<uint32_t>(reg(c, 0));
    const uint64_t addr = reg(c, 1), size = reg(c, 2);
    auto s = kernel::handle_as<kernel::KSharedMemory>(h);
    if (!s) {
        fail(c, "UnmapSharedMemory (handle)", kernel::kInvalidHandle, h, addr, size);
        return;
    }
    if (addr & kPageMask) {
        fail(c, "UnmapSharedMemory", kernel::kInvalidAddress, addr, size, h);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "UnmapSharedMemory", kernel::kInvalidSize, addr, size, h);
        return;
    }
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(addr);
    if (it == g_windows.end() || it->second.kind != WinKind::Shared || it->second.size != size || s->host != addr) {
        fail(c, "UnmapSharedMemory (not mapped here)", kernel::kInvalidMemoryState, addr, size, h);
        return;
    }
    // Copy the view back into the object's own buffer (kept since MapSharedMemory), then point the object at it again.
    std::memcpy(reinterpret_cast<void*>(it->second.saved), reinterpret_cast<const void*>(addr), size);
    s->host = it->second.saved;
    alias_free(addr);
    g_windows.erase(it);
    mem::vm_set(addr, size, mem::kMemFree, 0);
    NXLOG_D(kTag, "UnmapSharedMemory(handle %x, addr %llx, size %llx)", h, U(addr), U(size));
    svc_ret(c, kernel::kOk);
}

// ---- CreateSharedMemory (0x50) -----------------------------------------------------------------------------------------------
// x1 size (rounded up to a page), w2 owner permission, w3 remote permission (not enforced); handle in x1.
void create_shared_memory(::Ctx* c) {
    const uint64_t size = reg(c, 1);
    if (size == 0) {
        fail(c, "CreateSharedMemory", kernel::kInvalidSize, size, 0, 0);
        return;
    }
    if (size > mem::kKernelSize) {
        fail(c, "CreateSharedMemory", kernel::kOutOfMemory, size, 0, 0);
        return;
    }
    const uint64_t rounded = (size + kPageMask) & ~kPageMask;
    const uint64_t host = mem::alloc_kernel(rounded);
    if (!host) {
        fail(c, "CreateSharedMemory (alloc)", kernel::kOutOfMemory, size, 0, 0);
        return;
    }
    auto s = std::make_shared<kernel::KSharedMemory>();
    s->size = rounded;
    s->host = host;
    const uint32_t h = kernel::handle_add(s);
    if (!h) {
        fail(c, "CreateSharedMemory (handle table full)", kernel::kOutOfResource, size, 0, 0);
        return;
    }
    reg(c, 1) = h;
    NXLOG_D(kTag, "CreateSharedMemory(size %llx) -> handle %x", U(rounded), h);
    svc_ret(c, kernel::kOk);
}

// ---- CreateTransferMemory (0x15) ---------------------------------------------------------------------------------------------
// x1 owner address, x2 size, w3 permission (recorded by the guest, not enforced); handle in x1.
void create_transfer_memory(::Ctx* c) {
    auto tm = std::make_shared<kernel::KTransferMemory>();
    tm->addr = reg(c, 1);
    tm->size = reg(c, 2);
    const uint32_t h = kernel::handle_add(tm);
    if (!h) {
        fail(c, "CreateTransferMemory (handle table full)", kernel::kOutOfResource, tm->addr, tm->size, 0);
        return;
    }
    reg(c, 1) = h;
    NXLOG_D(kTag, "CreateTransferMemory(addr %llx, size %llx) -> handle %x", U(tm->addr), U(tm->size), h);
    svc_ret(c, kernel::kOk);
}

// ---- MapTransferMemory (0x51) / UnmapTransferMemory (0x52) -------------------------------------------------------------------
// The owner's bytes are copied to the view on map and copied back on unmap (the owner cannot touch them while it is mapped).
void map_transfer_memory(::Ctx* c) {
    const uint32_t h = static_cast<uint32_t>(reg(c, 0));
    const uint64_t addr = reg(c, 1), size = reg(c, 2);
    const uint32_t perm = static_cast<uint32_t>(reg(c, 3));
    auto tm = kernel::handle_as<kernel::KTransferMemory>(h);
    if (!tm) {
        fail(c, "MapTransferMemory (handle)", kernel::kInvalidHandle, h, addr, size);
        return;
    }
    if (addr & kPageMask) {
        fail(c, "MapTransferMemory", kernel::kInvalidAddress, addr, size, h);
        return;
    }
    if (size == 0 || (size & kPageMask) || size > tm->size) {
        fail(c, "MapTransferMemory", kernel::kInvalidSize, addr, size, tm->size);
        return;
    }
    std::lock_guard lk(g_mu);
    if (!in_map_region(addr, size) || !mem::is_mapped(tm->addr, size) || !alias_alloc(addr, size)) {
        fail(c, "MapTransferMemory (address or owner)", kernel::kInvalidMemoryState, addr, tm->addr, size);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(addr), reinterpret_cast<const void*>(tm->addr), size);
    g_windows[addr] = Window{size, WinKind::Transfer, tm->addr};
    mem::vm_set(addr, size, mem::kMemTransfer, perm);
    NXLOG_D(kTag, "MapTransferMemory(handle %x, addr %llx, size %llx, perm %u)", h, U(addr), U(size), perm);
    svc_ret(c, kernel::kOk);
}

void unmap_transfer_memory(::Ctx* c) {
    const uint32_t h = static_cast<uint32_t>(reg(c, 0));
    const uint64_t addr = reg(c, 1), size = reg(c, 2);
    auto tm = kernel::handle_as<kernel::KTransferMemory>(h);
    if (!tm) {
        fail(c, "UnmapTransferMemory (handle)", kernel::kInvalidHandle, h, addr, size);
        return;
    }
    if (addr & kPageMask) {
        fail(c, "UnmapTransferMemory", kernel::kInvalidAddress, addr, size, h);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "UnmapTransferMemory", kernel::kInvalidSize, addr, size, h);
        return;
    }
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(addr);
    if (it == g_windows.end() || it->second.kind != WinKind::Transfer || it->second.size != size ||
        it->second.saved != tm->addr) {
        fail(c, "UnmapTransferMemory (not mapped here)", kernel::kInvalidMemoryState, addr, size, h);
        return;
    }
    if (!mem::is_mapped(tm->addr, size)) {
        fail(c, "UnmapTransferMemory (owner gone)", kernel::kInvalidMemoryState, addr, tm->addr, size);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(tm->addr), reinterpret_cast<const void*>(addr), size);
    alias_free(addr);
    g_windows.erase(it);
    mem::vm_set(addr, size, mem::kMemFree, 0);
    NXLOG_D(kTag, "UnmapTransferMemory(handle %x, addr %llx, size %llx)", h, U(addr), U(size));
    svc_ret(c, kernel::kOk);
}

// ---- MapPhysicalMemory (0x2C) / UnmapPhysicalMemory (0x2D) -------------------------------------------------------------------
// Page granular, as on the console (mesosphere KPageTable::MapPhysicalMemory / UnmapPhysicalMemory): map backs only the pages of the
// range that are not mapped yet (a fully mapped range succeeds), unmap releases only the mapped pages; every other page of the range must
// be free. nn::os's virtual address memory manager (VAMM) depends on it: it maps and unmaps sub-ranges of the regions it reserved.
// Host side: one reservation per 64 KiB granule, its mapped pages in a 16-bit mask; pages are committed and decommitted individually
// (fresh pages read as zero, like the kernel's cleared pages) and the granule is released when its last page goes.
std::map<uint64_t, uint16_t> g_phys;   // granule base -> mask of the physical pages mapped in it (bit n = page n of the granule)
// The pages set in g_phys, kept up to date by map and unmap. The limit check used to add them up over the whole map on every call: with
// XC2 NS2's ~2.5 GiB of mesh pools that is ~40k granules, ~1 ms per call, and the game maps a new pool in ~70 calls on its main thread
// (a ~70 ms frame mid-game, 2026-11-20).
uint64_t g_phys_pages = 0;

// The physical pages this process may map: the system resource size (GetInfo 16, [process] system_resource_size). VAMM maps its
// address region granule by granule and keeps asking until MapPhysicalMemory refuses, which is what a console does once the pool
// is used up; without this bound the retail 3.0.1 build mapped ~49 GB of "physical" pages for the 0xF00000000 address region it
// asked for (HANDOVER 90).
uint64_t physical_limit() {
    // The pool the pages come from is the application's own (GetInfo TotalMemorySize), not the system resource: the system
    // resource size only switches VAMM on (nxnative's XC2 NS2 profile: sys_resource 0x6000000 = the 96 MB the NPDM declares,
    // app_pool 0x240000000 = 9 GiB, mem_map_limit on = "the map stops at the pool"). Bounding by the system resource made a
    // 1.6 GB mapping fail and the game abort in ThreadManagerImplByHorizon::GetThreadAvailableCoreMask (HANDOVER 90).
    return svc_total_memory();
}
constexpr uint64_t kGranule = mem::kAllocGranularity;
constexpr uint64_t kGranulePages = kGranule / mem::kPage;

// [memory] vamm_run_reserve (default off): MapPhysicalMemory reserves each run of new granules of a call as ONE host
// reservation (cut at every kRunBytes of address) instead of one per 64 KiB granule. GetWriteWatch cannot cross two reservations, so with one per granule the capture's
// write-watch poll pays one call for every granule that holds a tracked page (~1,500 a frame in XC1DE NS2); inside a long reservation
// one call covers a whole span. A run stays reserved until its last granule is unmapped: a granule unmapped before that is decommitted
// (its pages fault, as released ones do) and can be mapped again, but the host address stays taken for anything else (alias_alloc
// there fails). g_phys_runs: reservation base -> size and the granules of it that hold mapped pages. A granule outside every run is
// its own reservation, as without the key.
// The longest reservation. Not the whole call: VirtualQuery walks every page of the block it answers for (write-watch arming asks it per
// range; a 640 MiB pool in one reservation cost 5 ms a query and the game ran at 54 fps), and a reservation lives
// until its last granule is unmapped.
constexpr uint64_t kRunBytes = 2ull << 20;
struct PhysRun {
    uint64_t size = 0;
    uint64_t live = 0;
};
std::map<uint64_t, PhysRun> g_phys_runs;
void (*g_unmap_hook_for_tests)() = nullptr;   // called by an unmap between its bookkeeping and the decommit of emptied granules
std::map<uint64_t, PhysRun>::iterator run_of(uint64_t g) {
    auto it = g_phys_runs.upper_bound(g);
    if (it == g_phys_runs.begin()) return g_phys_runs.end();
    --it;
    return g < it->first + it->second.size ? it : g_phys_runs.end();
}
static_assert(kGranulePages == 16, "the page mask of a granule is 16 bits");

uint16_t page_bits(uint64_t g, uint64_t lo, uint64_t hi) {   // the pages of granule g inside [lo, hi)
    const uint64_t a = lo > g ? lo : g, e = hi < g + kGranule ? hi : g + kGranule;
    if (a >= e) return 0;
    const uint64_t first = (a - g) / mem::kPage, n = (e - a) / mem::kPage;
    return static_cast<uint16_t>(((1u << n) - 1u) << first);
}
bool granule_free(uint64_t g) {   // nothing of the host's (or another window's) in the granule
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(reinterpret_cast<void*>(g), &mi, sizeof mi)) return false;
    return mi.State == MEM_FREE && reinterpret_cast<uint64_t>(mi.BaseAddress) + mi.RegionSize >= g + kGranule;
}
GaugeHook gauge_physical_bytes("mem.physical_bytes", [] {   // MapPhysicalMemory pages mapped now
    std::lock_guard lk(g_mu);
    return static_cast<int64_t>(g_phys_pages * mem::kPage);
});

void map_physical_memory(::Ctx* c) {
    const uint64_t addr = reg(c, 0), size = reg(c, 1);
    if (addr & kPageMask) {
        fail(c, "MapPhysicalMemory", kernel::kInvalidAddress, addr, size, 0);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "MapPhysicalMemory", kernel::kInvalidSize, addr, size, 0);
        return;
    }
    std::lock_guard lk(g_mu);
    release_wait();   // under g_mu, so no unmap queues more meanwhile: granules unmapped before are free on the host again
    const bool run_reserve = config_get_bool("memory", "vamm_run_reserve", false);
    const uint64_t end = addr + size;
    if (end < addr || !in_map_region(addr, size)) {
        fail(c, "MapPhysicalMemory (outside the map region)", kernel::kInvalidMemoryState, addr, size, 0);
        return;
    }
    // check first (nothing changes on a refusal): each page is mapped physical memory already, or free
    for (uint64_t g = addr & ~(kGranule - 1); g < end; g += kGranule) {
        const uint16_t want = page_bits(g, addr, end);
        auto it = g_phys.find(g);
        const uint16_t add = static_cast<uint16_t>(want & ~(it == g_phys.end() ? 0 : it->second));
        if (!add) continue;
        bool ok = it != g_phys.end() || run_of(g) != g_phys_runs.end() || granule_free(g);
        uint64_t busy_page = g;
        for (uint64_t i = 0; ok && i < kGranulePages; ++i) {
            const uint64_t page = g + i * mem::kPage;
            if ((add & (1u << i)) && mem::vm_query(page).state != mem::kMemFree) {
                busy_page = page;
                ok = false;
            }
        }
        if (!ok) {
            // Name what is in the way. "range holds other memory" alone cannot tell our own earlier VAMM setup from a
            // mapping the guest really made there: the title runs the allocator setup twice, 60 GiB each (HANDOVER
            // 90.5c/90.8), and on 2026-11-19 11:00 the title died at 5.4 s on 0x22d5800000 before the first frame.
            const bool host_busy = it == g_phys.end() && run_of(g) == g_phys_runs.end() && !granule_free(g);
            if (host_busy) {
                MEMORY_BASIC_INFORMATION mbi{};
                if (VirtualQuery(reinterpret_cast<const void*>(busy_page), &mbi, sizeof mbi) == sizeof mbi) {
                    NXLOG_W(kTag,
                            "MapPhysicalMemory: %llx is not host-free (asked %llx+%llx; host block %p+%llx alloc %p state 0x%lx protect 0x%lx type 0x%lx)",
                            U(busy_page), U(addr), U(size), mbi.BaseAddress, static_cast<unsigned long long>(mbi.RegionSize),
                            mbi.AllocationBase, static_cast<unsigned long>(mbi.State), static_cast<unsigned long>(mbi.Protect),
                            static_cast<unsigned long>(mbi.Type));
                } else {
                    NXLOG_W(kTag, "MapPhysicalMemory: %llx is not host-free (asked %llx+%llx)", U(busy_page), U(addr), U(size));
                }
            } else {
                const mem::VmInfo why = mem::vm_query(busy_page);
                NXLOG_W(kTag, "MapPhysicalMemory: %llx is held by a %s block %llx+%llx (asked %llx+%llx)", U(busy_page),
                        mem_state_name(why.state), U(why.addr), U(why.size), U(addr), U(size));
            }
            fail(c, "MapPhysicalMemory (range holds other memory)", kernel::kInvalidMemoryState, addr, size, 0);
            return;
        }
    }
    if (const uint64_t lim = physical_limit()) {
        const uint64_t mapped = g_phys_pages * mem::kPage;
        uint64_t want_bytes = 0;
        for (uint64_t g = addr & ~(kGranule - 1); g < end; g += kGranule) {
            auto it = g_phys.find(g);
            const uint16_t add = static_cast<uint16_t>(page_bits(g, addr, end) & ~(it == g_phys.end() ? 0 : it->second));
            want_bytes += static_cast<uint64_t>(std::popcount(add)) * mem::kPage;
        }
        if (mapped + want_bytes > lim) {
            fail(c, "MapPhysicalMemory (system resource exhausted)", kernel::kOutOfMemory, addr, size, 0);
            return;
        }
    }
    for (uint64_t g = addr & ~(kGranule - 1); g < end; g += kGranule) {
        const uint16_t want = page_bits(g, addr, end);
        auto it = g_phys.find(g);
        if (it == g_phys.end()) {
            auto run = run_of(g);
            uint64_t bytes = run == g_phys_runs.end() ? kGranule : 0;   // 0: reserved already (an emptied granule of a live run)
            if (bytes && run_reserve)   // every new granule that follows in this call (all checked free above) goes into the same reservation
                for (uint64_t n = g + kGranule; n < end && n % kRunBytes != 0 && g_phys.find(n) == g_phys.end() && run_of(n) == g_phys_runs.end(); n += kGranule) bytes += kGranule;
            // MEM_WRITE_WATCH: the write tracker reads which pages the CPU wrote (GetWriteWatch) instead of making them read-only; a
            // protection change under a live GPU import of these pages hung the NVIDIA GPU once the CPU and GPU overlapped (write_watch.cpp)
            if (bytes && VirtualAlloc(reinterpret_cast<void*>(g), static_cast<SIZE_T>(bytes), MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE) != reinterpret_cast<void*>(g)) {
                NXLOG_E(kTag, "MapPhysicalMemory: reserving %llx failed, error %lu", U(g), static_cast<unsigned long>(GetLastError()));
                svc_ret(c, kernel::kOutOfMemory);
                return;
            }
            if (bytes > kGranule) {
                run = g_phys_runs.emplace(g, PhysRun{bytes, 0}).first;
                mem::ww::vamm_reservation(g, bytes, true);
            }
            if (run != g_phys_runs.end()) ++run->second.live;
            it = g_phys.emplace(g, uint16_t{0}).first;
        }
        const uint16_t add = static_cast<uint16_t>(want & ~it->second);
        if (add) mem::ww::forget(g, kGranule, false);   // tracked copies of these pages (nvn pool mirrors) are stale from here
        for (uint64_t i = 0; i < kGranulePages; ++i) {
            if (!(add & (1u << i))) continue;
            uint64_t n = 1;   // a run of pages committed at once
            while (i + n < kGranulePages && (add & (1u << (i + n)))) ++n;
            const uint64_t a = g + i * mem::kPage;
            if (!VirtualAlloc(reinterpret_cast<void*>(a), static_cast<SIZE_T>(n * mem::kPage), MEM_COMMIT, PAGE_READWRITE)) {
                NXLOG_E(kTag, "MapPhysicalMemory: committing %llx failed, error %lu", U(a), static_cast<unsigned long>(GetLastError()));
                if (it->second == 0) {   // nothing of this granule is mapped: its reservation goes again
                    const auto run = run_of(g);
                    if (run == g_phys_runs.end()) {
                        VirtualFree(reinterpret_cast<void*>(g), 0, MEM_RELEASE);
                    } else if (--run->second.live == 0) {
                        mem::ww::vamm_reservation(run->first, run->second.size, false);
                        VirtualFree(reinterpret_cast<void*>(run->first), 0, MEM_RELEASE);
                        g_phys_runs.erase(run);
                    }
                    g_phys.erase(it);
                }
                svc_ret(c, kernel::kOutOfMemory);
                return;
            }
            mem::vm_set(a, n * mem::kPage, mem::kMemAlias, kPermRW);
            it->second = static_cast<uint16_t>(it->second | (((1u << n) - 1) << i));
            g_phys_pages += n;
            i += n - 1;
        }
    }
    NXLOG_D(kTag, "MapPhysicalMemory(addr %llx, size %llx)", U(addr), U(size));
    svc_ret(c, kernel::kOk);
}

void unmap_physical_memory(::Ctx* c) {
    const uint64_t addr = reg(c, 0), size = reg(c, 1);
    if (addr & kPageMask) {
        fail(c, "UnmapPhysicalMemory", kernel::kInvalidAddress, addr, size, 0);
        return;
    }
    if (size == 0 || (size & kPageMask)) {
        fail(c, "UnmapPhysicalMemory", kernel::kInvalidSize, addr, size, 0);
        return;
    }
    std::unique_lock unmap(mem::ww::unmap_mutex());   // before g_mu: a GPU capture may be copying these pages
    std::lock_guard lk(g_mu);
    const uint64_t end = addr + size;
    if (end < addr || !in_map_region(addr, size)) {
        fail(c, "UnmapPhysicalMemory (outside the map region)", kernel::kInvalidMemoryState, addr, size, 0);
        return;
    }
    // check first: each page of the range is mapped physical memory or free
    for (uint64_t g = addr & ~(kGranule - 1); g < end; g += kGranule) {
        auto it = g_phys.find(g);
        const uint16_t other = static_cast<uint16_t>(page_bits(g, addr, end) & ~(it == g_phys.end() ? 0 : it->second));
        for (uint64_t i = 0; i < kGranulePages; ++i)
            if ((other & (1u << i)) && mem::vm_query(g + i * mem::kPage).state != mem::kMemFree) {
                fail(c, "UnmapPhysicalMemory (range holds other memory)", kernel::kInvalidMemoryState, addr, size, 0);
                return;
            }
    }
    // Only a large unmap (a whole pool) hands its releases to the release thread: a small one releases at once, as before, so its pages
    // fault right after the call like the console's. kDeferGranules: 4 MiB.
    constexpr uint64_t kDeferGranules = 64;
    const bool defer = ((end + kGranule - 1) / kGranule) - (addr / kGranule) >= kDeferGranules;
    std::vector<uint64_t> emptied;   // granules without a mapped page left whose run reservation stays (ascending)
    for (uint64_t g = addr & ~(kGranule - 1); g < end; g += kGranule) {
        auto it = g_phys.find(g);
        if (it == g_phys.end()) continue;
        const uint16_t drop = static_cast<uint16_t>(page_bits(g, addr, end) & it->second);
        if (!drop) continue;
        mem::ww::forget(g, kGranule, false);   // armed pages read-write again and counted written before they go away
        it->second = static_cast<uint16_t>(it->second & ~drop);
        g_phys_pages -= static_cast<uint64_t>(std::popcount(drop));
        if (it->second == 0) {
            mem::vm_set(g, kGranule, mem::kMemFree, 0);   // before the host pages go (mem::is_mapped trusts the map); the other pages were free already
            const auto run = run_of(g);
            if (run != g_phys_runs.end()) {   // [memory] vamm_run_reserve: the reservation goes with its last granule; until then decommit
                if (--run->second.live == 0) {
                    mem::ww::vamm_reservation(run->first, run->second.size, false);
                    if (defer) release_later(run->first);
                    else VirtualFree(reinterpret_cast<void*>(run->first), 0, MEM_RELEASE);
                    emptied.erase(std::remove_if(emptied.begin(), emptied.end(), [&](uint64_t e) { return e >= run->first && e < run->first + run->second.size; }),
                                  emptied.end());
                    g_phys_runs.erase(run);
                } else {
                    emptied.push_back(g);
                }
            } else if (defer) {
                release_later(g);   // the host reservation goes on the release thread
            } else {
                VirtualFree(reinterpret_cast<void*>(g), 0, MEM_RELEASE);
            }
            g_phys.erase(it);
            continue;
        }
        for (uint64_t i = 0; i < kGranulePages; ++i)
            if (drop & (1u << i)) {
                mem::vm_set(g + i * mem::kPage, mem::kPage, mem::kMemFree, 0);
                VirtualFree(reinterpret_cast<void*>(g + i * mem::kPage), static_cast<SIZE_T>(mem::kPage), MEM_DECOMMIT);
                mem::ww::forget(g + i * mem::kPage, mem::kPage, false);
            }
    }
    if (g_unmap_hook_for_tests && !emptied.empty()) g_unmap_hook_for_tests();
    for (size_t i = 0; i < emptied.size();) {   // decommitted, one call per stretch (a decommit may cross granules of one reservation)
        size_t j = i + 1;
        const auto run = run_of(emptied[i]);
        while (j < emptied.size() && emptied[j] == emptied[j - 1] + kGranule && run_of(emptied[j]) == run) ++j;
        VirtualFree(reinterpret_cast<void*>(emptied[i]), static_cast<SIZE_T>((j - i) * kGranule), MEM_DECOMMIT);
        // Forgotten again, now that the pages are gone: the write tracker may have armed one between the forget in the loop above and
        // this decommit (arm saw it committed), and the reservation lives on, so GetWriteWatch still answers for it and nothing else
        // would drop a tracked copy of memory that reads as zero after the next map. From here arm refuses the pages (not committed).
        mem::ww::forget(emptied[i], (j - i) * kGranule, false);
        i = j;
    }
    NXLOG_D(kTag, "UnmapPhysicalMemory(addr %llx, size %llx)", U(addr), U(size));
    svc_ret(c, kernel::kOk);
}

// ---- cache maintenance (0x2A, 0x2B): nothing to do on the host -------------------------------------------------------------
void flush_entire_data_cache(::Ctx* c) {
    NXLOG_D(kTag, "FlushEntireDataCache: no-op");
    svc_ret(c, kernel::kOk);
}

void flush_data_cache(::Ctx* c) {
    NXLOG_D(kTag, "FlushDataCache(%llx, %llx): no-op", U(reg(c, 0)), U(reg(c, 1)));
    svc_ret(c, kernel::kOk);
}

}  // namespace

uint64_t svc_current_heap_size() {
    std::lock_guard lk(g_mu);
    return heap_now();
}

// See nxrt/svc.h. The guest's own allocator owns [kHeapBase, kHeapBase + what SetHeapSize granted); this grows the kernel's view of the
// heap above that, which is where a block for a caller outside the guest can live: the guest never allocates there, and svcMapMemory
// still accepts the block as heap memory (its thread stacks are mapped out of it, so "inside the heap" is what that check needs).
uint64_t svc_heap_extend(uint64_t bytes) {
    if (!mem::heap_exists()) return 0;
    std::lock_guard lk(g_mu);
    const uint64_t old = g_heap_cur;
    bytes = (bytes + mem::kPage - 1) & ~(mem::kPage - 1);
    if (!bytes) return 0;
    if (old + bytes > mem::heap_reserved()) {
        NXLOG_E(kTag, "heap extend by %llu MiB: %llu of the %llu MiB section are already in use", static_cast<unsigned long long>(bytes >> 20),
                static_cast<unsigned long long>(old >> 20), static_cast<unsigned long long>(mem::heap_reserved() >> 20));
        return 0;
    }
    if (!mem::heap_commit(old, bytes)) {
        NXLOG_E(kTag, "heap extend by %llu MiB at %llx: commit failed", static_cast<unsigned long long>(bytes >> 20),
                static_cast<unsigned long long>(mem::kHeapBase + old));
        return 0;
    }
    mem::vm_set(mem::kHeapBase + old, bytes, mem::kMemHeap, kPermRW);
    g_heap_cur = old + bytes;
    NXLOG_W(kTag, "heap extended by %llu MiB at %llx: the kernel's heap view is now %llu MiB (the guest asked for %llu)",
            static_cast<unsigned long long>(bytes >> 20), static_cast<unsigned long long>(mem::kHeapBase + old),
            static_cast<unsigned long long>(g_heap_cur >> 20), static_cast<unsigned long long>((g_heap_cur - bytes) >> 20));
    return mem::kHeapBase + old;
}

void svc_register_memory_group() {
    svc_register(0x01, set_heap_size);
    svc_register(0x02, set_memory_permission);
    svc_register(0x03, set_memory_attribute);
    svc_register(0x80, set_gpu_memory_attribute);
    svc_register(0x04, map_memory);
    svc_register(0x05, unmap_memory);
    svc_register(0x06, query_memory);
    svc_register(0x13, map_shared_memory);
    svc_register(0x14, unmap_shared_memory);
    svc_register(0x15, create_transfer_memory);
    svc_register(0x2A, flush_entire_data_cache);
    svc_register(0x2B, flush_data_cache);
    svc_register(0x2C, map_physical_memory);
    svc_register(0x2D, unmap_physical_memory);
    svc_register(0x50, create_shared_memory);
    svc_register(0x51, map_transfer_memory);
    svc_register(0x52, unmap_transfer_memory);
}

// Tests only: releases every alias-region window and forgets the MapMemory list and the heap size. The heap itself and
// the vm map are reset by mem::shutdown().
void svc_memory_set_unmap_hook_for_tests(void (*fn)()) { g_unmap_hook_for_tests = fn; }

void svc_memory_reset_for_tests() {
    release_wait();
    std::lock_guard lk(g_mu);
    for (auto& kv : g_windows) alias_free(kv.first);
    g_windows.clear();
    for (auto& kv : g_phys)
        if (run_of(kv.first) == g_phys_runs.end()) VirtualFree(reinterpret_cast<void*>(kv.first), 0, MEM_RELEASE);
    for (auto& kv : g_phys_runs) {
        mem::ww::vamm_reservation(kv.first, kv.second.size, false);
        VirtualFree(reinterpret_cast<void*>(kv.first), 0, MEM_RELEASE);
    }
    g_phys_runs.clear();
    g_phys.clear();
    g_phys_pages = 0;
    g_maps.clear();
    g_perm_locked.clear();
    g_heap_cur = 0;
}

}  // namespace nxrt

