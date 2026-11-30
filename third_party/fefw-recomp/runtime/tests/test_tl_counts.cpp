// SPDX-License-Identifier: GPL-3.0-or-later
// TlCounts (include/nxrt/tl_counts.h): a counter set every guest thread writes into its own block, so a hot call costs a relaxed load and
// store instead of a locked add on a line shared by every core. The read side sums every block ever made, including threads that exited.
#include "test_framework.h"

#include <cstdint>
#include <thread>
#include <vector>

#include "nxrt/tl_counts.h"

NXTEST_GROUP(tl_counts)

namespace {

struct TagA {};
struct TagB {};
nxrt::TlCounts<4, TagA> g_counts;      // file scope: the blocks of threads that exited stay in it, as in the runtime
nxrt::TlCounts<2, TagB> g_other;

}  // namespace

NXTEST(counts_sum_and_clear) {
    g_counts.clear();
    for (int i = 0; i < 3; i++) g_counts.add(0);
    for (int i = 0; i < 2; i++) g_counts.add(1);
    CHECK_EQ(g_counts.sum(0), 3ull);
    CHECK_EQ(g_counts.sum(1), 2ull);
    CHECK_EQ(g_counts.sum(2), 0ull);
    CHECK_EQ(g_counts.sum(3), 0ull);
    CHECK_EQ(g_counts.total(), 5ull);
    g_counts.clear();
    CHECK_EQ(g_counts.total(), 0ull);
}

NXTEST(a_second_counter_set_is_independent) {
    g_other.clear();
    g_other.add(0);
    g_other.add(1);
    CHECK_EQ(g_other.total(), 2ull);
    CHECK_EQ(g_counts.total(), 0ull);      // the previous test cleared it, and nothing has counted since
}

NXTEST(threads_count_into_their_own_blocks) {
    g_counts.clear();
    constexpr int kThreads = 4;
    constexpr int kEach = 1000;
    std::vector<std::thread> v;
    for (int t = 0; t < kThreads; t++) v.emplace_back([] { for (int i = 0; i < kEach; i++) g_counts.add(2); });
    for (auto& t : v) t.join();
    CHECK_EQ(g_counts.sum(2), static_cast<uint64_t>(kThreads) * kEach);
    CHECK_EQ(g_counts.sum(0), 0ull);
}

NXTEST(counts_of_an_exited_thread_stay) {
    g_counts.clear();
    std::thread([] { for (int i = 0; i < 5; i++) g_counts.add(3); }).join();
    CHECK_EQ(g_counts.sum(3), 5ull);      // the block outlives the thread: a read still counts it
    g_counts.clear();                     // and a reset zeroes it, though the block stays allocated
    CHECK_EQ(g_counts.sum(3), 0ull);
}
