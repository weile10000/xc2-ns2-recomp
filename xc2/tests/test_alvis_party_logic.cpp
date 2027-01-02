// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_party_logic.h (P5-3A Party Management).
// Verifies: 1<->4 leader projection, cancel zero-write, 20s timeout/epoch/roster drift invalidation,
// duplicate confirm executes strictly once, and read-only impact comparison.

#include "../src/alvis/xc2_alvis_party_logic.h"

#include <cstdio>

namespace {

using namespace xc2::alvis;
using namespace xc2::alvis::party_ui;

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                                \
    do {                                                                                                 \
        if (!(cond)) {                                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

#define EXPECT_EQ(actual, expected)                                                                      \
    do {                                                                                                 \
        const auto _a = (actual);                                                                        \
        const auto _e = (expected);                                                                      \
        if (!(_a == _e)) {                                                                               \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s (%lld vs %lld)\n", __FILE__, __LINE__, #actual,   \
                         #expected, static_cast<long long>(_a), static_cast<long long>(_e));             \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

PartyLiveGate make_editable_gate(uint64_t epoch = 100) {
    PartyLiveGate g{};
    g.in_game = true;
    g.is_torna = false;
    g.menu_open = false;
    g.epoch = epoch;
    auto& r = g.roster;
    r.scenario = 8000;
    r.leader_kind = 3;
    r.leader_id = 1;
    r.control = {1, 2, 3};
    r.unlocked = 3;
    r.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};  // Rex, Nia, Tora | Morag, Zeke
    r.gear[1].slot = 0; r.gear[1].blades = {1001, 1008, 0, 0, 0};
    r.gear[2].slot = 0; r.gear[2].blades = {1004, 0, 0, 0, 0};
    r.gear[4].slot = 0; r.gear[4].blades = {1005, 1006, 1007, 0, 0};
    r.gear[6].slot = 0; r.gear[6].blades = {1009, 1014, 0, 0, 0};
    r.gear[3].slot = 0; r.gear[3].blades = {1010, 0, 0, 0, 0};
    return g;
}

void test_swap_1_4_leader_and_cancel_zero_write() {
    const auto gate = make_editable_gate(10);
    const ReviewButtons btns = compute_review_buttons({1000.f, 100.f, 800.f, 800.f}, 1.0f, false);
    PartySwapController ctrl;

    // 1. Confirm on active slot 0 (Rex, with 3 active) stages Move to Reserve; X enters manual SelectTarget.
    shell::ShellInput in{};
    in.now_sec = 1.0;
    in.action_x = true;
    auto cmd = ctrl.handle_party_action(in, gate, 0, btns);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_EQ(ctrl.source_slot(), 0);
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // 2. Cancel in SelectTarget returns cleanly to Browse with zero submit.
    in = {};
    in.now_sec = 2.0;
    in.cancel = true;
    cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // 3. Reserve member + Confirm when party is full (3 active) enters SelectTarget; pair with slot 0 -> Review!
    in = {};
    in.now_sec = 3.0;
    in.confirm = true;
    ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    in.now_sec = 4.0;
    ctrl.handle_party_action(in, gate, 0, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_TRUE(ctrl.staged_plan().has_value());
    const auto after = ctrl.staged_plan()->target();
    EXPECT_EQ(after[0], 6u);  // Morag is now slot 01 Leader!
    EXPECT_EQ(after[3], 1u);  // Rex moved to slot 04 Reserve!
    EXPECT_EQ(ctrl.staged_plan()->projected().leader_id, 6u);
    EXPECT_EQ(ctrl.remaining_seconds(7.0), 17);

    // 4. Cancel in Review returns to Browse and NEVER submits.
    in = {};
    in.now_sec = 7.0;
    in.cancel = true;
    cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_TRUE(!ctrl.staged_plan().has_value());
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // 5. Active member + Confirm when active > 1 stages Move to Reserve (compacting active slots left).
    in = {};
    in.now_sec = 7.5;
    in.confirm = true;
    cmd = ctrl.handle_party_action(in, gate, 1, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_TRUE(ctrl.staged_plan().has_value());
    const auto after_leave = ctrl.staged_plan()->target();
    EXPECT_EQ(after_leave[0], 1u);
    EXPECT_EQ(after_leave[1], 4u);
    EXPECT_EQ(after_leave[2], 0u);
    EXPECT_EQ(after_leave[5], 2u);
    in = {};
    in.now_sec = 7.6;
    in.cancel = true;
    ctrl.handle_party_action(in, gate, 1, btns);

    // 6. When only 1 active member remains, Confirm on slot 0 is refused, while Confirm on reserve stages Join Active!
    auto solo = gate;
    solo.roster.members = {6, 0, 0, 1, 2, 4, 3, 0, 0, 0};
    solo.roster.leader_id = 6;
    in = {};
    in.now_sec = 7.7;
    in.confirm = true;
    ctrl.handle_party_action(in, solo, 0, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Refused));

    ctrl.handle_party_action(in, solo, 3, btns);  // Rex in reserve joins active slot 1!
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_TRUE(ctrl.staged_plan().has_value());
    const auto after_join = ctrl.staged_plan()->target();
    EXPECT_EQ(after_join[0], 6u);
    EXPECT_EQ(after_join[1], 1u);
    EXPECT_EQ(after_join[2], 0u);
    EXPECT_EQ(after_join[3], 2u);  // reserve compacted left!
    in = {};
    in.now_sec = 7.8;
    in.cancel = true;
    ctrl.handle_party_action(in, solo, 3, btns);

    // 7. Quick Promote to Leader via Y on slot 3 (Morag) stages 3 <-> 0 directly.
    in = {};
    in.now_sec = 8.0;
    in.action_y = true;
    cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[0], 6u);
}

void test_timeout_and_drift_never_write() {
    auto gate = make_editable_gate(20);
    const ReviewButtons btns = compute_review_buttons({1000.f, 100.f, 800.f, 800.f}, 1.0f, false);
    PartySwapController ctrl;

    EXPECT_TRUE(ctrl.stage_swap(0, 3, gate, 10.0));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));

    // Confirm AFTER 20s deadline must NOT submit!
    shell::ShellInput in{};
    in.now_sec = 30.1;
    in.confirm = true;
    auto cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_TRUE(cmd.kind != SwapCommandKind::SubmitPlan);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Refused));
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // Epoch drift invalidates staged plan before confirm.
    EXPECT_TRUE(ctrl.stage_swap(0, 3, gate, 40.0));
    gate.epoch = 21;
    in.now_sec = 41.0;
    cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_TRUE(cmd.kind != SwapCommandKind::SubmitPlan);
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // Story Chapter 1 leader lock rejects 1 <-> 4 cleanly with Locked.
    gate = make_editable_gate(22);
    gate.roster.scenario = 1010;
    EXPECT_TRUE(!ctrl.stage_swap(0, 3, gate, 50.0));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Locked));
}

void test_duplicate_confirm_submits_strictly_once() {
    const auto gate = make_editable_gate(30);
    const ReviewButtons btns = compute_review_buttons({1000.f, 100.f, 800.f, 800.f}, 1.0f, false);
    PartySwapController ctrl;

    EXPECT_TRUE(ctrl.stage_swap(0, 3, gate, 100.0));

    int submits = 0;
    shell::ShellInput in{};
    in.confirm = true;
    for (int i = 0; i < 5; ++i) {
        in.now_sec = 101.0 + i * 0.05;
        const auto cmd = ctrl.handle_party_action(in, gate, 3, btns);
        if (cmd.kind == SwapCommandKind::SubmitPlan) {
            ++submits;
            EXPECT_EQ(cmd.plan.from, 0u);
            EXPECT_EQ(cmd.plan.to, 3u);
            ctrl.note_submit_result(xc2::formation::Result::Pending);
        }
    }
    EXPECT_EQ(submits, 1);
    EXPECT_EQ(ctrl.submit_count(), 1u);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Pending));

    // Clicking Apply button while Pending also does NOT submit a second time.
    in = {};
    in.now_sec = 102.0;
    in.mouse_in_safe = true;
    in.mouse_click = true;
    in.mouse_x = btns.apply_btn.x + 10.f;
    in.mouse_y = btns.apply_btn.y + 10.f;
    const auto dup = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(dup.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(ctrl.submit_count(), 1u);

    // Native readback completes with Applied -> transitions cleanly back to Browse with Applied banner.
    ctrl.sync_live(gate, xc2::formation::Result::Applied, 102.5);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Applied));
}

void test_read_only_impact_comparison() {
    const auto gate = make_editable_gate(40);
    xc2::codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.is_torna = false;
    snap.roster = gate.roster;

    // Populate minimal driver/blade statuses and world::Index routes & checks.
    auto add_driver = [&](uint16_t did, std::array<uint16_t, 3> blades, uint8_t wt, uint32_t art_id) {
        auto& ds = snap.driver_status[did];
        ds.blades = blades;
        ds.lead_blade = blades[0];
        ds.arts[wt] = {art_id, 0, 0};
    };
    auto add_blade = [&](uint16_t bid, uint16_t owner, uint8_t elem, uint8_t wt) {
        auto& bs = snap.blade_status[bid];
        bs.state = 1;
        bs.owner_driver = owner;
        bs.bonded_driver = owner;
        bs.element = elem;
        bs.weapon_type = wt;
        bs.hana_element = elem;
        bs.hana_role = 2;
    };

    add_driver(1, {1001, 1008, 0}, 1, 10);
    add_driver(2, {1004, 0, 0}, 2, 20);
    add_driver(4, {1005, 1006, 1007}, 3, 30);
    add_driver(6, {1009, 1014, 0}, 4, 40);
    add_driver(3, {1010, 0, 0}, 5, 50);

    add_blade(1001, 1, 1, 1);  // Fire
    add_blade(1008, 1, 3, 1);  // Wind
    add_blade(1004, 2, 2, 2);  // Water
    add_blade(1005, 4, 4, 3);  // Earth
    add_blade(1006, 4, 1, 3);  // Fire
    add_blade(1007, 4, 6, 3);  // Ice
    add_blade(1009, 6, 1, 4);  // Fire
    add_blade(1014, 6, 2, 4);  // Water
    add_blade(1010, 3, 5, 5);  // Electric

    xc2::guide::world::Index db{};
    for (uint32_t w = 1; w <= 5; ++w) db.weapon_roles[w] = 1;
    for (uint32_t e = 1; e <= 8; ++e) db.hana_elements[e] = static_cast<uint8_t>(e);
    db.hana_roles[2] = 2;
    db.arts_by_weapon[{1, 1}] = {10};
    db.arts_by_weapon[{2, 2}] = {20};
    db.arts_by_weapon[{4, 3}] = {30};
    db.arts_by_weapon[{6, 4}] = {40};
    db.art_details[10].combo_mask = 1u << 0;  // Break
    db.art_details[20].combo_mask = 1u << 1;  // Topple
    db.art_details[30].combo_mask = 1u << 2;  // Launch
    db.art_details[40].combo_mask = 1u << 3;  // Smash (no Break on Morag -> chain drops 3 -> 0)
    db.blade_routes = {{1, 2, 3}, {1, 2, 1}, {2, 2, 1}};

    const xc2::formation::Plan plan{gate.epoch, gate.roster, 0, 3};
    const auto impact = compute_party_impact(&db, snap, plan);
    EXPECT_TRUE(impact.available && impact.db_loaded);
    EXPECT_EQ(impact.chain_before, 3u);
    EXPECT_EQ(impact.chain_after, 0u);
    EXPECT_TRUE(impact.elements_before > impact.elements_after);  // Lost Wind (3)
    EXPECT_EQ(impact.element_delta[3], -1);
    EXPECT_EQ(impact.routes_before, 3u);
    EXPECT_EQ(impact.routes_after, 2u);

    // Null db must mark db_loaded=false and partial_data=true (never fake zero coverage).
    const auto no_db = compute_party_impact(nullptr, snap, plan);
    EXPECT_TRUE(no_db.available && !no_db.db_loaded && no_db.partial_data);
}

}  // namespace

int main() {
    test_swap_1_4_leader_and_cancel_zero_write();
    test_timeout_and_drift_never_write();
    test_duplicate_confirm_submits_strictly_once();
    test_read_only_impact_comparison();
    if (g_failures) {
        std::fprintf(stderr, "test_alvis_party_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_alvis_party_logic: ALL PASS\n");
    return 0;
}
