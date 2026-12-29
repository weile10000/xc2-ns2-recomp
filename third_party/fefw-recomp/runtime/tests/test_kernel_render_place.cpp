// SPDX-License-Identifier: GPL-3.0-or-later
// [sched] render_place = auto: the core choice on made-up CPUs, and the per-processor registry between processes.
#include "test_framework.h"

#include <cstdint>
#include <cstdio>
#include <string>

#include "../src/kernel/host_place_pick.h"

#pragma comment(lib, "advapi32.lib")   // the security descriptor calls of registry_unopenable_name_counts_as_held

NXTEST_GROUP(kernel_render_place)

namespace {

using nxrt::kernel::CpuRegistry;
using nxrt::kernel::PlaceInput;
using nxrt::kernel::pick_render_core;

// `n` physical cores of `threads` processors each, starting at processor `first`, efficiency class `eff`.
void add_cores(PlaceInput& in, int first, int n, int threads, int eff) {
    for (int i = 0; i < n; ++i) in.cores.push_back({((1ull << threads) - 1) << (first + i * threads), eff});
}
void set_console(PlaceInput& in, std::initializer_list<int> procs) {
    in.n_console = 0;
    for (int p : procs) in.console[in.n_console++] = 1ull << p;
}
uint64_t pick(const PlaceInput& in, const char* what) {
    std::string why;
    const uint64_t core = pick_render_core(in, &why);
    std::printf("    %s: core %llx (%s)\n", what, (unsigned long long)core, why.c_str());
    return core;
}

// Ryzen 9 7900X3D: 12 cores x 2, two L3 domains; the pool leaves processor 0's core out, main sits on the other CCD.
PlaceInput x3d() {
    PlaceInput in;
    add_cores(in, 0, 12, 2, 0);
    in.l3 = {0xfffull, 0xfff000ull};
    set_console(in, {12, 10, 8, 6, 4, 2});
    in.allowed = 0xffffffull;
    return in;
}
// 8 cores x 2, one L3; console cores on cores 1..6.
PlaceInput eight() {
    PlaceInput in;
    add_cores(in, 0, 8, 2, 0);
    in.l3 = {0xffffull};
    set_console(in, {12, 10, 8, 6, 4, 2});
    in.allowed = 0xffffull;
    return in;
}

}  // namespace

NXTEST(picks_the_free_core_beside_the_builder) {
    CHECK_EQ(pick(x3d(), "7900X3D"), 0x3ull);            // the only free core of the console cores' L3 domain; five more are free elsewhere
    CHECK_EQ(pick(eight(), "8 cores"), 0xc000ull);       // core 7 before processor 0's core
}

// Review 1, finding 2: SMT off, console cores on three of four cores. Processor 0 is the machine's last free processor: not taken.
NXTEST(four_cores_leave_processor_0_alone) {
    PlaceInput in;
    add_cores(in, 0, 4, 1, 0);
    in.l3 = {0xfull};
    in.allowed = 0xfull;
    set_console(in, {3, 2, 1});
    CHECK_EQ(pick(in, "4C/4T, 3 console cores"), 0ull);
    set_console(in, {3, 2, 1, 1, 2, 3});
    CHECK_EQ(pick(in, "4C/4T, 6 console cores on 3"), 0ull);
    PlaceInput smt;                                       // 4 cores x 2 (the stand-in): console cores on the siblings of cores 1..3
    add_cores(smt, 0, 4, 2, 0);
    smt.l3 = {0xffull};
    smt.allowed = 0xffull;
    set_console(smt, {6, 4, 2, 3, 5, 7});
    CHECK_EQ(pick(smt, "4C/8T, 6 console cores on 3"), 0ull);
    set_console(smt, {6, 4, 2});
    CHECK_EQ(pick(smt, "4C/8T, 3 console cores"), 0ull);
}

// Review 1, finding 3: a core another nxrt process uses is not free.
NXTEST(reserved_cores_are_not_taken) {
    PlaceInput in = x3d();
    in.reserved = 0x3ull;
    CHECK_EQ(pick(in, "7900X3D, core 0 reserved"), 0ull);
    in = eight();
    in.reserved = 0x4000ull;                              // one processor of core 7 is enough
    CHECK_EQ(pick(in, "8 cores, core 7 reserved"), 0ull);  // processor 0's core would be the last free one
    in = eight();
    set_console(in, {10, 8, 6, 4, 2});                    // five console cores: cores 6 and 7 free
    in.n_console = 5;
    in.reserved = 0x3000ull;
    CHECK_EQ(pick(in, "8 cores, core 6 reserved"), 0xc000ull);
}

// Review 1, finding 4: [sched] host_cpus narrows what the render thread may use.
NXTEST(host_cpus_limits_the_choice) {
    PlaceInput in = x3d();
    in.allowed = 0xfffffcull;                             // host_cpus without processors 0-1
    CHECK_EQ(pick(in, "7900X3D, host_cpus fffffc"), 0ull);
    in = eight();
    in.allowed = 0x3fffull;                               // host_cpus without core 7
    CHECK_EQ(pick(in, "8 cores, host_cpus 3fff"), 0ull);
    in = eight();
    in.allowed = 0x7fffull;                               // half of core 7: not a whole core
    CHECK_EQ(pick(in, "8 cores, host_cpus 7fff"), 0ull);
    in = x3d();
    in.allowed = 0xfffull;                                // host_cpus fff: six console cores on the six cores
    set_console(in, {10, 8, 6, 4, 2, 0});
    CHECK_EQ(pick(in, "7900X3D, host_cpus fff"), 0ull);
}

NXTEST(efficiency_cores_are_not_taken) {
    PlaceInput in;                                        // 8 P cores x 2 + 8 E cores, one L3
    add_cores(in, 0, 8, 2, 1);
    add_cores(in, 16, 8, 1, 0);
    in.l3 = {0xffffffull};
    in.allowed = 0xffffffull;
    set_console(in, {12, 10, 8, 6, 4, 2});
    CHECK_EQ(pick(in, "8P+8E"), 0xc000ull);
    PlaceInput six;                                       // 6 P cores x 2 + 4 E cores: console cores on P1..P5 and one E core
    add_cores(six, 0, 6, 2, 1);
    add_cores(six, 12, 4, 1, 0);
    six.l3 = {0xffffull};
    six.allowed = 0xffffull;
    set_console(six, {10, 8, 6, 4, 2, 12});
    CHECK_EQ(pick(six, "6P+4E"), 0ull);                   // only processor 0's core is a free P core
}

// Two registries stand for two processes: what one holds, the other sees and cannot take. Processors 62 and 63, which no machine here has.
NXTEST(registry_between_processes) {
    const uint64_t m = 3ull << 62;
    CpuRegistry a, b;
    if (a.others() & m) {
        nxtest::skip("processors 62/63 are held by another nxrt process");
        return;
    }
    CHECK_EQ(a.hold(m), m);
    CHECK_EQ(a.others() & m, 0ull);
    CHECK_EQ(b.others() & m, m);
    CHECK_EQ(b.hold(1ull << 63), 0ull);
    CHECK_EQ(a.hold(1ull << 63), 1ull << 63);             // already its own
    a.release(1ull << 63);
    CHECK_EQ(b.others() & m, 1ull << 62);
    CHECK_EQ(b.hold(1ull << 63), 1ull << 63);
    CHECK_EQ(a.others() & m, 1ull << 63);
}

// Review 2, finding 2: a mutex this process may not open (an elevated nxrt process's) is a held processor, not a free one.
NXTEST(registry_unopenable_name_counts_as_held) {
    const int p = 61;
    char name[48];
    nxrt::kernel::cpu_registry_name(p, name, sizeof name);
    CpuRegistry r;
    if (r.others() >> p & 1) {
        nxtest::skip("processor 61 is held by another nxrt process");
        return;
    }
    CHECK(!nxrt::kernel::nxrt_mutex_held(name));
    ACL acl;                                              // an empty DACL: nobody may open the object
    REQUIRE(InitializeAcl(&acl, sizeof acl, ACL_REVISION));
    SECURITY_DESCRIPTOR sd;
    REQUIRE(InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION));
    REQUIRE(SetSecurityDescriptorDacl(&sd, TRUE, &acl, FALSE));
    SECURITY_ATTRIBUTES sa = {sizeof sa, &sd, FALSE};
    HANDLE m = CreateMutexA(&sa, FALSE, name);
    REQUIRE(m != nullptr);
    HANDLE o = OpenMutexA(SYNCHRONIZE, FALSE, name);
    const DWORD err = o ? 0 : GetLastError();
    if (o) CloseHandle(o);
    std::printf("    OpenMutexA on the locked name: %s, error %lu\n", o ? "opened" : "refused", static_cast<unsigned long>(err));
    CHECK_EQ(err, static_cast<DWORD>(ERROR_ACCESS_DENIED));
    CHECK(nxrt::kernel::nxrt_mutex_held(name));
    CHECK_EQ(r.others() >> p & 1, 1ull);
    CHECK_EQ(r.hold(1ull << p), 0ull);
    CloseHandle(m);
    CHECK_EQ(r.others() >> p & 1, 0ull);
}
