// SPDX-License-Identifier: GPL-3.0-or-later
// S38: page write tracking (include/nxrt/write_watch.h).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/memory.h"
#include "nxrt/write_watch.h"
#include "test_framework.h"

NXTEST_GROUP(write_watch)

namespace {

namespace mem = nxrt::mem;
namespace ww = nxrt::mem::ww;
constexpr uint64_t kPg = 4096;
constexpr uint64_t kHeap = 64ull << 20;
constexpr uint64_t kPages = 64;

DWORD prot_of(uint64_t addr) {
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof mbi);
    return mbi.Protect & 0xff;
}

// A fresh heap with kPages committed pages at offset 0 and a region over them.
ww::Region* setup() {
    mem::shutdown();
    if (!mem::init() || !mem::heap_create(kHeap) || !mem::heap_commit(0, kPages * kPg)) return nullptr;
    return ww::region_create(mem::kHeapBase, kPages * kPg);
}

void teardown(ww::Region* r) {
    ww::region_destroy(r);
    mem::shutdown();
}

}  // namespace

NXTEST(arm_then_write_releases_the_page) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    CHECK_EQ(ww::region_pages(r), kPages);
    CHECK(ww::arm(r, 2, 4));
    CHECK(ww::all_valid(r, 2, 4));
    CHECK_EQ(prot_of(mem::kHeapBase + 3 * kPg), static_cast<DWORD>(PAGE_READONLY));
    std::vector<uint64_t> w;
    ww::take_written(r, w);
    CHECK(w.empty());
    const uint64_t before = ww::faults();
    *reinterpret_cast<volatile uint32_t*>(mem::kHeapBase + 3 * kPg + 8) = 0x1234;   // faults once, then goes through
    CHECK_EQ(*reinterpret_cast<volatile uint32_t*>(mem::kHeapBase + 3 * kPg + 8), 0x1234u);
    CHECK_EQ(ww::faults(), before + 1);
    CHECK(!ww::page_valid(r, 3));
    CHECK(ww::page_valid(r, 2) && ww::page_valid(r, 4) && ww::page_valid(r, 5));
    CHECK_EQ(prot_of(mem::kHeapBase + 3 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::take_written(r, w);
    CHECK(w.size() == 1 && w[0] == 3);
    ww::invalidate(r, 4, 1);                                  // the owner wrote it (GPU): not valid, still read-only
    CHECK(!ww::page_valid(r, 4));
    CHECK_EQ(prot_of(mem::kHeapBase + 4 * kPg), static_cast<DWORD>(PAGE_READONLY));
    CHECK(ww::arm(r, 2, 4));                                  // re-arming a mix of armed and released pages
    CHECK(ww::all_valid(r, 2, 4));
    teardown(r);
}

NXTEST(destroy_makes_pages_writable) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    CHECK(ww::arm(r, 0, kPages));
    ww::region_destroy(r);
    CHECK_EQ(prot_of(mem::kHeapBase), static_cast<DWORD>(PAGE_READWRITE));
    *reinterpret_cast<volatile uint32_t*>(mem::kHeapBase + 10 * kPg) = 7;      // no region: a plain write
    mem::shutdown();
}

NXTEST(file_read_into_armed_pages) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    char tmp[MAX_PATH], path[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    GetTempFileNameA(tmp, "nww", 0, path);
    std::vector<uint8_t> data(3 * kPg);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(i * 7);
    FILE* f = std::fopen(path, "wb");
    REQUIRE(f != nullptr);
    std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING * 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    uint8_t* dst = reinterpret_cast<uint8_t*>(mem::kHeapBase + 8 * kPg);
    CHECK(ww::arm(r, 8, 3));
    DWORD got = 0;
    SetFilePointer(h, 0, nullptr, FILE_BEGIN);
    CHECK(!ReadFile(h, dst, static_cast<DWORD>(data.size()), &got, nullptr));   // what the scope is for: the kernel cannot write read-only pages
    {
        const ww::OsWriteScope ws(dst, data.size());
        CHECK(!ww::arm(r, 8, 3));                              // no arming while the read is in progress
        SetFilePointer(h, 0, nullptr, FILE_BEGIN);
        CHECK(ReadFile(h, dst, static_cast<DWORD>(data.size()), &got, nullptr) && got == data.size());
    }
    CHECK(std::memcmp(dst, data.data(), data.size()) == 0);
    CHECK(!ww::page_valid(r, 8));
    CHECK(ww::arm(r, 8, 3));                                   // the scope ended
    CloseHandle(h);
    DeleteFileA(path);
    teardown(r);
}

NXTEST(memory_module_changes_are_respected) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    CHECK(ww::arm(r, 20, 2));
    CHECK(mem::protect(mem::kHeapBase + 20 * kPg, kPg, mem::Prot::R));   // the guest's own protection wins over the tracker's
    CHECK(!ww::page_valid(r, 20));
    CHECK(ww::page_valid(r, 21));
    CHECK_EQ(prot_of(mem::kHeapBase + 20 * kPg), static_cast<DWORD>(PAGE_READONLY));
    CHECK(!ww::arm(r, 20, 1));                                 // a page the guest made read-only is not armed
    CHECK(mem::protect(mem::kHeapBase + 20 * kPg, kPg, mem::Prot::RW));
    CHECK(ww::arm(r, 20, 1));
    CHECK(mem::heap_alias(0x10000, 0x10000) != 0);             // pages 16..31 get a second view: banned
    CHECK(ww::page_banned(r, 20));
    CHECK(!ww::page_valid(r, 20) && !ww::page_valid(r, 21));
    CHECK(!ww::arm(r, 16, 1));
    CHECK_EQ(prot_of(mem::kHeapBase + 21 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK(ww::arm(r, 2, 1));                                   // pages outside the alias still work
    teardown(r);
}

NXTEST(writer_thread_while_arming) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> writes{0};
    std::thread t([&] {
        uint32_t n = 0;
        while (!stop.load()) {
            for (uint64_t p = 0; p < 16; ++p) *reinterpret_cast<volatile uint32_t*>(mem::kHeapBase + p * kPg + (n % 1024) * 4) = n;
            ++n;
            writes.fetch_add(16);
        }
    });
    int armed = 0;
    for (int i = 0; i < 3000; ++i)
        armed += ww::arm(r, static_cast<uint64_t>(i % 13), 4) ? 1 : 0;
    for (int i = 0; i < 5000 && writes.load() == 0; ++i) Sleep(1);     // the writer may start late on a loaded machine
    stop.store(true);
    t.join();
    CHECK(armed > 0);
    CHECK(writes.load() > 0);
    // Invariant: a valid page is read-only; a page that is not armed is writable.
    for (uint64_t p = 0; p < 20; ++p) {
        const DWORD pr = prot_of(mem::kHeapBase + p * kPg);
        if (ww::page_valid(r, p)) CHECK_EQ(pr, static_cast<DWORD>(PAGE_READONLY));
        CHECK(pr == PAGE_READONLY || pr == PAGE_READWRITE);
    }
    for (uint64_t p = 0; p < 16; ++p) *reinterpret_cast<volatile uint32_t*>(mem::kHeapBase + p * kPg) = 1;   // every page still writable through faults
    for (uint64_t p = 0; p < 16; ++p) CHECK(!ww::page_valid(r, p));
    teardown(r);
}

namespace {

// The store sits in a non-inlined callee: clang-cl's SEH only models faults at call sites (see test_memory.cpp).
__declspec(noinline) void store_word(uint64_t addr) { *reinterpret_cast<volatile uint32_t*>(addr) = 0x55aa; }

// A write that may fault; true when the fault went past the tracker to the caller's own handler. (SEH needs a function without destructors.)
__declspec(noinline) bool write_passes_or_faults(uint64_t addr) {
    __try {
        store_word(addr);
        return false;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

}  // namespace

NXTEST(foreign_fault_passes_on_at_once) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    DWORD was = 0;
    REQUIRE(VirtualProtect(reinterpret_cast<void*>(mem::kHeapBase + 30 * kPg), kPg, PAGE_READONLY, &was));   // inside the region, not armed by us
    const uint64_t faults0 = ww::faults(), waits0 = ww::fault_waits();
    CHECK(write_passes_or_faults(mem::kHeapBase + 30 * kPg + 16));          // nobody is releasing: not ours, no waiting
    CHECK(write_passes_or_faults(mem::kHeapBase + 30 * kPg + 32));
    CHECK_EQ(ww::fault_waits(), waits0);
    CHECK_EQ(ww::faults(), faults0);
    CHECK_EQ(prot_of(mem::kHeapBase + 30 * kPg), static_cast<DWORD>(PAGE_READONLY));
    // an armed page next to it is still handled
    CHECK(ww::arm(r, 31, 1));
    CHECK(!write_passes_or_faults(mem::kHeapBase + 31 * kPg));
    CHECK_EQ(ww::faults(), faults0 + 1);
    // after a release has finished, a second fault on the same page (a late writer) finds it writable and goes on without waiting
    CHECK(!write_passes_or_faults(mem::kHeapBase + 31 * kPg + 4));
    teardown(r);
}

NXTEST(writers_race_for_the_same_armed_pages) {
    ww::Region* r = setup();
    REQUIRE(r != nullptr);
    std::atomic<bool> stop{false};
    std::atomic<int> failed{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&, t] {
            uint32_t n = static_cast<uint32_t>(t);
            while (!stop.load()) {
                for (uint64_t p = 0; p < 8; ++p)
                    if (write_passes_or_faults(mem::kHeapBase + p * kPg + (n % 1024) * 4)) failed.fetch_add(1);   // a fault the tracker did not handle
                ++n;
            }
        });
    // keep arming until the writers have really raced the arms (they start late on a loaded machine): at least 3000 arms and 20000 faults, or 5 s
    const uint64_t faults0 = ww::faults();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 3000 || (ww::faults() - faults0 < 20000 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5)); ++i) ww::arm(r, 0, 8);
    stop.store(true);
    for (auto& t : ts) t.join();
    CHECK_EQ(failed.load(), 0);
    CHECK(ww::faults() > faults0);
    teardown(r);
}

// ---- [memory] ww_hot_cold: VAMM pages, watched by GetWriteWatch, cold (read-only) when no write was seen for a while ----------
namespace {
constexpr uint64_t kGran = 64 * 1024;
constexpr uint64_t kVammGrans = 4;                     // one reservation per 64 KiB, as MapPhysicalMemory makes them
constexpr uint64_t kVammPages = kVammGrans * kGran / kPg;

// A write-watched alias-window pool of kVammPages pages and a region over it (null when the window cannot be had).
ww::Region* setup_vamm(uint64_t* base) {
    mem::shutdown();
    if (!mem::init()) return nullptr;
    mem::release_alias_guard();
    *base = mem::alias_base();
    for (uint64_t g = 0; g < kVammGrans; ++g) {
        void* a = reinterpret_cast<void*>(*base + g * kGran);
        if (VirtualAlloc(a, kGran, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE) != a) return nullptr;
        if (!VirtualAlloc(a, kGran, MEM_COMMIT, PAGE_READWRITE)) return nullptr;
    }
    return ww::region_create(*base, kVammPages * kPg);
}

void teardown_vamm(ww::Region* r, uint64_t base) {
    ww::region_destroy(r);
    for (uint64_t g = 0; g < kVammGrans; ++g) VirtualFree(reinterpret_cast<void*>(base + g * kGran), 0, MEM_RELEASE);
    mem::shutdown();
}

std::vector<uint64_t> poll(ww::Region* r) {
    std::vector<uint64_t> v;
    ww::capture_poll(r, v);
    std::sort(v.begin(), v.end());
    return v;
}
}  // namespace

NXTEST(vamm_hot_cold_pages) {
    nxrt::config_set("memory", "ww_hot_cold", "1");     // read once per process: no other test polls a VAMM region
    nxrt::config_set("memory", "ww_hot_polls", "4");
    uint64_t base = 0;
    ww::Region* r = setup_vamm(&base);
    REQUIRE(r != nullptr);
    REQUIRE(ww::region_is_vamm(r));
    ww::set_capture_owns_vamm(true);
    auto at = [&](uint64_t pg) { return reinterpret_cast<volatile uint32_t*>(base + pg * kPg + 16); };
    CHECK(ww::arm(r, 0, kVammPages));
    CHECK(poll(r).empty());
    *at(5) = 1;                                         // a watched page: no fault, reported by the next poll
    CHECK(poll(r) == std::vector<uint64_t>{5});
    for (int i = 0; i < 16; ++i) {                      // page 5 is written every poll; the others go cold after 4 quiet polls (decay every 8th)
        *at(5) = 2 + i;
        CHECK(poll(r) == std::vector<uint64_t>{5});
    }
    CHECK_EQ(prot_of(base + 5 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK_EQ(prot_of(base + 20 * kPg), static_cast<DWORD>(PAGE_READONLY));
    CHECK_EQ(prot_of(base + 63 * kPg), static_cast<DWORD>(PAGE_READONLY));
    ww::CaptureDiag d;
    ww::capture_diag(&d);
    CHECK(d.hot_cold);
    CHECK_EQ(d.armed, kVammPages);
    CHECK_EQ(d.cold, kVammPages - 1);

    // a write to a cold page faults once, the page is watched again and still armed and valid, and the next poll reports it once
    const uint64_t f0 = ww::faults();
    *at(20) = 77;
    CHECK_EQ(*at(20), 77u);
    CHECK_EQ(ww::faults(), f0 + 1);
    CHECK_EQ(prot_of(base + 20 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK(ww::all_valid(r, 20, 1));
    CHECK(poll(r) == std::vector<uint64_t>{20});
    CHECK(poll(r).empty());
    *at(20) = 78;                                       // watched now: no fault
    CHECK_EQ(ww::faults(), f0 + 1);
    CHECK(poll(r) == std::vector<uint64_t>{20});

    // a kernel write (ReadFile) into cold pages: fails without the scope, works with it (the pages are released: written, not armed)
    char tmp[MAX_PATH], path[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    GetTempFileNameA(tmp, "nwv", 0, path);
    std::vector<uint8_t> data(2 * kPg, 0x5a);
    FILE* f = std::fopen(path, "wb");
    REQUIRE(f != nullptr);
    std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    uint8_t* dst = reinterpret_cast<uint8_t*>(base + 30 * kPg);
    CHECK_EQ(prot_of(base + 30 * kPg), static_cast<DWORD>(PAGE_READONLY));
    DWORD got = 0;
    CHECK(!ReadFile(h, dst, static_cast<DWORD>(data.size()), &got, nullptr));
    {
        const ww::OsWriteScope ws(dst, data.size());
        SetFilePointer(h, 0, nullptr, FILE_BEGIN);
        CHECK(ReadFile(h, dst, static_cast<DWORD>(data.size()), &got, nullptr) && got == data.size());
    }
    CloseHandle(h);
    DeleteFileA(path);
    CHECK(std::memcmp(dst, data.data(), data.size()) == 0);
    CHECK(!ww::page_valid(r, 30) && !ww::page_valid(r, 31));
    CHECK_EQ(prot_of(base + 31 * kPg), static_cast<DWORD>(PAGE_READWRITE));

    // the owner gives a cold page back (release_written): writable, not armed
    CHECK_EQ(prot_of(base + 40 * kPg), static_cast<DWORD>(PAGE_READONLY));
    ww::release_written(r, 40);
    CHECK_EQ(prot_of(base + 40 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK(!ww::all_armed(r, 40, 1));
    *at(40) = 1;                                        // not armed: a plain write
    CHECK_EQ(ww::faults(), f0 + 1);

    // a GPU import over cold pages: writable at once, and never cold while it lives; cold again after it is freed
    ww::import_pin(base + 48 * kPg, 16 * kPg);
    CHECK_EQ(prot_of(base + 48 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK_EQ(prot_of(base + 63 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::import_pin(base + 56 * kPg, 8 * kPg);           // an overlapping import (a span over a chunk)
    for (int i = 0; i < 16; ++i) poll(r);
    CHECK_EQ(prot_of(base + 50 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::capture_diag(&d);
    CHECK_EQ(d.armed_pinned, 16u);
    ww::import_unpin(base + 48 * kPg, 16 * kPg);        // pages 56..63 are still under the second import
    for (int i = 0; i < 16; ++i) poll(r);
    CHECK_EQ(prot_of(base + 50 * kPg), static_cast<DWORD>(PAGE_READONLY));
    CHECK_EQ(prot_of(base + 60 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::import_unpin(base + 56 * kPg, 8 * kPg);
    for (int i = 0; i < 16; ++i) poll(r);
    CHECK_EQ(prot_of(base + 60 * kPg), static_cast<DWORD>(PAGE_READONLY));

    // forget (Map/UnmapPhysicalMemory) and destroy leave no page read-only
    ww::forget(base + 60 * kPg, kPg, false);
    CHECK_EQ(prot_of(base + 60 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::set_capture_owns_vamm(false);
    teardown_vamm(r, base);   // VirtualFree after region_destroy: check the protection between the two
}

NXTEST(vamm_destroy_makes_cold_pages_writable) {
    nxrt::config_set("memory", "ww_hot_cold", "1");
    nxrt::config_set("memory", "ww_hot_polls", "4");
    uint64_t base = 0;
    ww::Region* r = setup_vamm(&base);
    REQUIRE(r != nullptr);
    ww::set_capture_owns_vamm(true);
    CHECK(ww::arm(r, 0, kVammPages));
    for (int i = 0; i < 16; ++i) poll(r);
    CHECK_EQ(prot_of(base + 7 * kPg), static_cast<DWORD>(PAGE_READONLY));
    ww::region_destroy(r);
    CHECK_EQ(prot_of(base + 7 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    *reinterpret_cast<volatile uint32_t*>(base + 7 * kPg) = 3;   // no region: a plain write
    ww::set_capture_owns_vamm(false);
    for (uint64_t g = 0; g < kVammGrans; ++g) VirtualFree(reinterpret_cast<void*>(base + g * kGran), 0, MEM_RELEASE);
    mem::shutdown();
}

// Two regions over the same pages: cold in one would hide writes from it once the other made the page writable, so neither goes cold.
NXTEST(vamm_overlapping_regions_stay_watched) {
    nxrt::config_set("memory", "ww_hot_cold", "1");
    nxrt::config_set("memory", "ww_hot_polls", "4");
    uint64_t base = 0;
    ww::Region* a = setup_vamm(&base);
    REQUIRE(a != nullptr);
    ww::set_capture_owns_vamm(true);
    CHECK(ww::arm(a, 0, kVammPages));
    for (int i = 0; i < 16; ++i) poll(a);
    CHECK_EQ(prot_of(base + 7 * kPg), static_cast<DWORD>(PAGE_READONLY));   // alone: cold
    ww::Region* b = ww::region_create(base, kVammPages * kPg);
    REQUIRE(b != nullptr);
    CHECK_EQ(prot_of(base + 7 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    CHECK(ww::arm(b, 0, kVammPages));
    for (int i = 0; i < 16; ++i) { poll(a); poll(b); }
    CHECK_EQ(prot_of(base + 7 * kPg), static_cast<DWORD>(PAGE_READWRITE));
    ww::region_destroy(b);
    *reinterpret_cast<volatile uint32_t*>(base + 7 * kPg) = 3;
    CHECK(poll(a) == std::vector<uint64_t>{7});
    ww::region_destroy(a);
    ww::set_capture_owns_vamm(false);
    for (uint64_t g = 0; g < kVammGrans; ++g) VirtualFree(reinterpret_cast<void*>(base + g * kGran), 0, MEM_RELEASE);
    mem::shutdown();
}

// [memory] vamm_run_reserve: GetWriteWatch cannot cross two host reservations. capture_poll cuts its spans at the ends of
// the reservations the kernel announced (vamm_reservation), so a long one costs one query; a wrong announcement falls back to one query
// per granule and loses nothing.
NXTEST(vamm_poll_spans_stop_at_reservations) {
    mem::shutdown();
    REQUIRE(mem::init());
    mem::release_alias_guard();
    const uint64_t base = mem::alias_base();
    // reservations: A = 8 granules, B = 4 granules, then two of one granule each (as MapPhysicalMemory makes them without the key)
    const uint64_t sizes[] = {8 * kGran, 4 * kGran, kGran, kGran};
    uint64_t at_addr[4], total = 0;
    for (int i = 0; i < 4; ++i) {
        at_addr[i] = base + total;
        void* a = reinterpret_cast<void*>(at_addr[i]);
        REQUIRE(VirtualAlloc(a, sizes[i], MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE) == a);
        REQUIRE(VirtualAlloc(a, sizes[i], MEM_COMMIT, PAGE_READWRITE) != nullptr);
        total += sizes[i];
    }
    ww::vamm_reservation(at_addr[0], sizes[0], true);
    ww::vamm_reservation(at_addr[1], sizes[1], true);
    ww::Region* r = ww::region_create(base, total);
    REQUIRE(r != nullptr);
    REQUIRE(ww::region_is_vamm(r));
    const uint64_t pages = total / kPg;
    auto at = [&](uint64_t pg) { return reinterpret_cast<volatile uint32_t*>(base + pg * kPg + 8); };
    CHECK(ww::arm(r, 0, pages));
    CHECK(poll(r).empty());
    ww::CaptureDiag d;
    ww::capture_diag(&d);   // counters from here
    const std::vector<uint64_t> wrote = {0, 127, 128, 191, 200, pages - 1};   // both ends of A, the start and end of B, each single granule
    for (uint64_t pg : wrote) *at(pg) = 1;
    CHECK(poll(r) == wrote);
    ww::capture_diag(&d);
    CHECK_EQ(d.polls, 1u);
    CHECK_EQ(d.queries, 4u);   // one per reservation (16 with one query per granule)
    CHECK(poll(r).empty());    // reported once: the query reset the record

    // an announcement that is not true (two reservations called one): the span query fails, the per-granule pass finds the writes
    ww::vamm_reservation(at_addr[2], 2 * kGran, true);
    for (uint64_t pg : wrote) *at(pg) = 2;
    CHECK(poll(r) == wrote);
    ww::vamm_reservation(at_addr[2], 2 * kGran, false);

    // only a slice of A armed: unarmed pages are passed over, not reported
    ww::region_destroy(r);
    r = ww::region_create(base, total);
    REQUIRE(r != nullptr);
    CHECK(ww::arm(r, 4, 2));
    CHECK(ww::arm(r, 100, 2));
    *at(5) = 3;
    *at(50) = 3;
    *at(101) = 3;
    CHECK(poll(r) == (std::vector<uint64_t>{5, 101}));

    ww::region_destroy(r);
    ww::vamm_reservation(at_addr[0], sizes[0], false);
    ww::vamm_reservation(at_addr[1], sizes[1], false);
    for (int i = 0; i < 4; ++i) VirtualFree(reinterpret_cast<void*>(at_addr[i]), 0, MEM_RELEASE);
    mem::shutdown();
}
