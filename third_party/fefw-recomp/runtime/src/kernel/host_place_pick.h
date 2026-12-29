// SPDX-License-Identifier: GPL-3.0-or-later
// [sched] render_place = auto: which physical core the render thread gets (host_place.cpp), and the per-processor registry that keeps
// two nxrt processes off each other's cores. Header-only and free of the runtime's state, so tests/test_kernel_render_place.cpp can
// feed it made-up CPUs.
#pragma once
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace nxrt::kernel {

struct PlaceCore {
    uint64_t mask = 0;   // every processor (SMT sibling) of one physical core, group 0
    int eff = 0;         // EfficiencyClass: higher = faster (hybrid CPUs)
};

struct PlaceInput {
    std::vector<PlaceCore> cores;    // the machine's physical cores
    std::vector<uint64_t> l3;        // its L3 cache domains (one mask of everything when unknown)
    uint64_t console[16] = {};       // the console cores' ideal processors (one bit each)
    int n_console = 0;
    uint64_t allowed = 0;            // processors the render thread may use: the process affinity, cut to [sched] host_cpus when that is set
    uint64_t reserved = 0;           // processors other nxrt processes use (their console cores and render cores)
};

// A whole physical core (all its SMT siblings) for the render thread, 0 when it is better left to Windows; `why` says what was looked at.
// The core: inside `allowed`, not used by a console core, not reserved by another nxrt process, not an efficiency core, in the L3 domain
// that holds most console cores (that is where the builder's command data is). A core other than processor 0's is preferred (processor 0
// takes the interrupts). Processor 0's core is taken only when another free core remains for the system and the runtime's other threads
// (7900X3D: measured, 1% low 69-81 -> 97-99); as the last free core of the machine it is not (4 cores: measured, 1% low 96 -> 82).
// Console cores that share physical cores (SMT siblings or the same processor used twice: 4-core CPUs) leave nothing to spare either.
inline uint64_t pick_render_core(const PlaceInput& in, std::string* why) {
    auto core_of = [&](uint64_t bit) -> uint64_t {
        for (const PlaceCore& c : in.cores)
            if (c.mask & bit) return c.mask;
        return bit;
    };
    uint64_t console = 0, console_phys = 0;
    int distinct = 0;
    for (int i = 0; i < in.n_console; ++i) {
        console |= in.console[i];
        const uint64_t core = core_of(in.console[i]);
        if (!(console_phys & core)) ++distinct;
        console_phys |= core;
    }
    uint64_t dom = 0;
    int best = -1;
    for (uint64_t d : in.l3) {
        int n = 0;
        for (uint64_t m = d & console; m; m &= m - 1) ++n;
        if (n > best) best = n, dom = d;
    }
    char b[200];
    snprintf(b, sizeof b, "L3 domain %llx holds %d console cores, console cores on physical cores %llx, usable %llx, reserved by other nxrt processes %llx",
             (unsigned long long)dom, best, (unsigned long long)console_phys, (unsigned long long)in.allowed, (unsigned long long)in.reserved);
    *why = b;
    if (distinct < in.n_console) {
        *why += "; console cores share physical cores";
        return 0;
    }
    int max_eff = -1;
    for (const PlaceCore& c : in.cores)
        if ((c.mask & in.allowed) && c.eff > max_eff) max_eff = c.eff;
    auto is_free = [&](const PlaceCore& c) {
        return c.mask && !(c.mask & ~in.allowed) && !(c.mask & console_phys) && !(c.mask & in.reserved) && c.eff == max_eff;
    };
    const uint64_t cpu0 = core_of(1);
    uint64_t pick = 0, fallback = 0;
    int free_cores = 0;
    for (const PlaceCore& c : in.cores) {
        if (!is_free(c)) continue;
        ++free_cores;
        if (c.mask & ~dom) continue;
        if (c.mask & cpu0) fallback = c.mask;
        else if (!pick || c.mask < pick) pick = c.mask;      // the lowest: the same answer whatever order the system lists cores in
    }
    if (pick) return pick;
    if (fallback && free_cores >= 2) return fallback;
    if (fallback) *why += "; only processor 0's core is free";
    return 0;
}

// The registry: a named mutex per processor in use (console cores' physical cores, the render core), held while the process lives.
// Another nxrt process sees the name and stays off the processor.
// True when the named mutex exists. A name that cannot be opened for any reason but "not found" counts as held: ERROR_ACCESS_DENIED is the
// mutex of an elevated nxrt process, and calling its processor free would make the caller pick a core it can never take (review 2).
inline bool nxrt_mutex_held(const char* name) {
    if (HANDLE m = OpenMutexA(SYNCHRONIZE, FALSE, name)) {
        CloseHandle(m);
        return true;
    }
    return GetLastError() != ERROR_FILE_NOT_FOUND;
}

inline void cpu_registry_name(int p, char* out, size_t n) { snprintf(out, n, "Local\\nxrt_cpu_%d", p); }

struct CpuRegistry {
    uint64_t own = 0;
    HANDLE held[64] = {};

    // Takes the processors of `mask` that nobody holds; returns the ones it got (also those it already had).
    uint64_t hold(uint64_t mask) {
        uint64_t got = 0;
        for (int p = 0; p < 64; ++p) {
            if (!(mask >> p & 1)) continue;
            if (own >> p & 1) { got |= 1ull << p; continue; }
            char name[48];
            cpu_registry_name(p, name, sizeof name);
            HANDLE m = CreateMutexA(nullptr, FALSE, name);
            if (!m) continue;
            if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(m); continue; }
            held[p] = m;
            own |= 1ull << p;
            got |= 1ull << p;
        }
        return got;
    }
    void release(uint64_t mask) {
        for (int p = 0; p < 64; ++p)
            if ((mask & own) >> p & 1) {
                CloseHandle(held[p]);
                held[p] = nullptr;
                own &= ~(1ull << p);
            }
    }
    // Processors held by somebody else.
    uint64_t others() const {
        uint64_t out = 0;
        for (int p = 0; p < 64; ++p) {
            if (own >> p & 1) continue;
            char name[48];
            cpu_registry_name(p, name, sizeof name);
            if (nxrt_mutex_held(name)) out |= 1ull << p;
        }
        return out;
    }
    ~CpuRegistry() { release(own); }
};

}  // namespace nxrt::kernel
