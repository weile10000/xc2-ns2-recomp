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

    // 1. Confirm on active slot 0 (Rex) enters SelectTarget (and shows +Move to Reserve drop target).
    shell::ShellInput in{};
    in.now_sec = 1.0;
    in.confirm = true;
    auto cmd = ctrl.handle_party_action(in, gate, 0, btns);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_EQ(ctrl.source_slot(), 0);
    EXPECT_TRUE(ctrl.show_reserve_drop_target(gate));
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // 2. Active <-> Active swap (0 <-> 1) works directly via Confirm on slot 1.
    in = {};
    in.now_sec = 1.5;
    in.confirm = true;
    ctrl.handle_party_action(in, gate, 1, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[0], 2u);
    EXPECT_EQ(ctrl.staged_plan()->target()[1], 1u);

    // Cancel in Review returns cleanly to Browse with zero submit.
    in = {};
    in.now_sec = 2.0;
    in.cancel = true;
    cmd = ctrl.handle_party_action(in, gate, 1, btns);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(SwapCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // 3. Reserve member + Confirm enters SelectTarget; pair with slot 0 -> Review (1 <-> 4 Leader swap).
    in = {};
    in.now_sec = 3.0;
    in.confirm = true;
    ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_TRUE(!ctrl.show_reserve_drop_target(gate));  // Reserve source never shows "+ Move to Reserve".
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

    // 5. Reserve <-> Reserve swap (3 <-> 4) is now supported directly!
    in = {};
    in.now_sec = 7.2;
    in.confirm = true;
    ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    in.now_sec = 7.3;
    ctrl.handle_party_action(in, gate, 4, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[3], 3u);
    EXPECT_EQ(ctrl.staged_plan()->target()[4], 6u);
    in = {};
    in.now_sec = 7.4;
    in.cancel = true;
    ctrl.handle_party_action(in, gate, 4, btns);

    // 6. Active member + X stages quick Move to Reserve (compacting active slots left).
    in = {};
    in.now_sec = 7.5;
    in.action_x = true;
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

    // 7. Active member + A -> select "+ Move to Reserve" drop item also stages Move to Reserve!
    in = {};
    in.now_sec = 7.7;
    in.confirm = true;
    ctrl.handle_party_action(in, gate, 2, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    RosterDisplayItem drop_item{};
    drop_item.kind = RosterItemKind::ReserveDrop;
    drop_item.roster_slot = ctrl.reserve_tail_slot(gate);
    in.now_sec = 7.8;
    ctrl.handle_party_item_action(in, gate, &drop_item, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[2], 0u);
    EXPECT_EQ(ctrl.staged_plan()->target()[5], 4u);
    in = {};
    in.now_sec = 7.9;
    in.cancel = true;
    ctrl.handle_party_action(in, gate, 2, btns);

    // 8. Quick Promote to Leader via Y on slot 3 (Morag) stages 3 <-> 0 directly.
    in = {};
    in.now_sec = 8.0;
    in.action_y = true;
    cmd = ctrl.handle_party_action(in, gate, 3, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[0], 6u);
}

void test_partitioned_two_active_empty_slot_and_story_guardrails() {
    const ReviewButtons btns = compute_review_buttons({1000.f, 100.f, 800.f, 800.f}, 1.0f, false);

    // Scenario A: 2 active + 3 reserve -> 3rd member can EITHER fill empty slot 03 OR swap with active 01/02!
    auto two_act = make_editable_gate(60);
    two_act.roster.members = {1, 2, 0, 4, 6, 3, 0, 0, 0, 0};  // Rex, Nia, [Empty] | Tora, Morag, Zeke
    two_act.roster.leader_id = 1;

    xc2::codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.roster = two_act.roster;
    const auto vm = shell::build_party_view_model(snap);

    PartySwapController ctrl;
    auto layout = build_party_roster_layout({280.f, 120.f, 700.f, 760.f}, 1.0f, false, vm, ctrl, two_act);
    EXPECT_EQ(layout.active_item_count, 3);
    EXPECT_EQ(static_cast<int>(layout.items.size()), 6);  // 3 active (2 occupied + 1 empty) + 3 reserve
    EXPECT_EQ(static_cast<int>(layout.items[2].kind), static_cast<int>(RosterItemKind::ActiveEmpty));
    EXPECT_TRUE(layout.divider_y > layout.items[2].rect.y + layout.items[2].rect.h);
    EXPECT_TRUE(layout.items[3].rect.y > layout.divider_y);

    // Reserve slot 3 (Tora) + A -> select empty slot 2 -> fills active slot 2!
    shell::ShellInput in{};
    in.now_sec = 10.0;
    in.confirm = true;
    ctrl.handle_party_item_action(in, two_act, &layout.items[3], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_TRUE(ctrl.can_pair_item(layout.items[2], two_act));  // can fill empty slot 03
    EXPECT_TRUE(ctrl.can_pair_item(layout.items[1], two_act));  // can ALSO swap with Nia!
    EXPECT_TRUE(ctrl.can_pair_item(layout.items[4], two_act));  // can ALSO swap with reserve Morag!

    in.now_sec = 10.5;
    ctrl.handle_party_item_action(in, two_act, &layout.items[2], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[2], 4u);  // Tora fills active slot 3!
    EXPECT_EQ(ctrl.staged_plan()->target()[3], 6u);  // Morag compacted to slot 4!
    in = {};
    in.now_sec = 10.6;
    in.cancel = true;
    ctrl.handle_party_action(in, two_act, 3, btns);

    // Reserve slot 3 (Tora) + A -> select active slot 1 (Nia) -> 1-for-1 replace keeping 2 active!
    in = {};
    in.now_sec = 11.0;
    in.confirm = true;
    ctrl.handle_party_item_action(in, two_act, &layout.items[3], btns);
    in.now_sec = 11.2;
    ctrl.handle_party_item_action(in, two_act, &layout.items[1], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[1], 4u);  // Tora replaces Nia
    EXPECT_EQ(ctrl.staged_plan()->target()[2], 0u);  // Still 2 active!
    EXPECT_EQ(ctrl.staged_plan()->target()[3], 2u);  // Nia moves to Tora's reserve slot
    in = {};
    in.now_sec = 11.3;
    in.cancel = true;
    ctrl.handle_party_action(in, two_act, 1, btns);

    // Start from EMPTY active slot 03 + A -> pick reserve slot 4 (Morag) -> pulls Morag into slot 03!
    in = {};
    in.now_sec = 12.0;
    in.confirm = true;
    ctrl.handle_party_item_action(in, two_act, &layout.items[2], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_TRUE(ctrl.source_is_empty_active());
    EXPECT_TRUE(ctrl.can_pair_item(layout.items[4], two_act));
    EXPECT_TRUE(!ctrl.can_pair_item(layout.items[0], two_act));  // Active member cannot fill active empty slot
    in.now_sec = 12.2;
    ctrl.handle_party_item_action(in, two_act, &layout.items[4], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[2], 6u);  // Morag joins slot 03!
    in = {};
    in.now_sec = 12.3;
    in.cancel = true;
    ctrl.handle_party_action(in, two_act, 4, btns);

    // Scenario B: 1 active + 4 reserve -> selecting empty slot 03 (index 2) + reserve normalizes cleanly to slot 02 (left-compacted)!
    auto one_act = make_editable_gate(61);
    one_act.roster.members = {6, 0, 0, 1, 2, 4, 3, 0, 0, 0};
    one_act.roster.leader_id = 6;
    snap.roster = one_act.roster;
    const auto vm_one = shell::build_party_view_model(snap);
    auto layout_one = build_party_roster_layout({280.f, 120.f, 700.f, 760.f}, 1.0f, false, vm_one, ctrl, one_act);

    // Active member + X when only 1 active -> strictly REFUSED (min 1 active guardrail).
    in = {};
    in.now_sec = 13.0;
    in.action_x = true;
    ctrl.handle_party_item_action(in, one_act, &layout_one.items[0], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Refused));

    // Active member + A when only 1 active -> enters SelectTarget (can swap with reserve), but NO "+ Move to Reserve" row!
    in = {};
    in.now_sec = 13.1;
    in.confirm = true;
    ctrl.handle_party_item_action(in, one_act, &layout_one.items[0], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    EXPECT_TRUE(!ctrl.show_reserve_drop_target(one_act));
    in = {};
    in.now_sec = 13.2;
    in.cancel = true;
    ctrl.handle_party_action(in, one_act, 0, btns);

    // Start from empty slot 03 (index 2) when 1 active -> pulls Rex (slot 3) into slot 02 (left-compacted, no hole!).
    in = {};
    in.now_sec = 13.5;
    in.confirm = true;
    ctrl.handle_party_item_action(in, one_act, &layout_one.items[2], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::SelectTarget));
    in.now_sec = 13.6;
    ctrl.handle_party_item_action(in, one_act, &layout_one.items[3], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[0], 6u);
    EXPECT_EQ(ctrl.staged_plan()->target()[1], 1u);
    EXPECT_EQ(ctrl.staged_plan()->target()[2], 0u);
    EXPECT_EQ(ctrl.staged_plan()->target()[3], 2u);
    in = {};
    in.now_sec = 13.7;
    in.cancel = true;
    ctrl.handle_party_action(in, one_act, 3, btns);

    // Scenario C: Story-forced departure -> solo party (1 active, 0 reserve).
    auto solo = make_editable_gate(62);
    solo.roster.members = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    solo.roster.leader_id = 1;
    snap.roster = solo.roster;
    const auto vm_solo = shell::build_party_view_model(snap);
    auto layout_solo = build_party_roster_layout({280.f, 120.f, 700.f, 760.f}, 1.0f, false, vm_solo, ctrl, solo);
    EXPECT_EQ(static_cast<int>(layout_solo.items.size()), 3);  // 3 fixed active slots, 0 reserve
    EXPECT_TRUE(layout_solo.reserve_empty_rect.w > 1.f);

    // Pressing A on sole active member or empty active slot MUST refuse cleanly (no dead SelectTarget).
    in = {};
    in.now_sec = 14.0;
    in.confirm = true;
    ctrl.handle_party_item_action(in, solo, &layout_solo.items[0], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Refused));

    ctrl.handle_party_item_action(in, solo, &layout_solo.items[1], btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Refused));

    // Scenario D: Story Chapter 1 leader lock (scenario 1010) blocks BOTH swapping leader AND moving leader to reserve!
    auto ch1 = make_editable_gate(63);
    ch1.roster.scenario = 1010;
    ch1.roster.members = {1, 2, 0, 0, 0, 0, 0, 0, 0, 0};
    ch1.roster.leader_id = 1;
    in = {};
    in.now_sec = 15.0;
    in.action_x = true;
    ctrl.handle_party_action(in, ch1, 0, btns);  // Try moving locked leader to reserve
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Browse));
    EXPECT_EQ(static_cast<int>(ctrl.last_result()), static_cast<int>(xc2::formation::Result::Locked));
    // Non-leader (slot 1) CAN still move to reserve in Ch.1 (leader stays Rex!).
    in.now_sec = 15.1;
    ctrl.handle_party_action(in, ch1, 1, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(SwapPhase::Review));
    EXPECT_EQ(ctrl.staged_plan()->target()[0], 1u);
    EXPECT_EQ(ctrl.staged_plan()->target()[3], 2u);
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
    test_partitioned_two_active_empty_slot_and_story_guardrails();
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
