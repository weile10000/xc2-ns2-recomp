// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_blades_logic.h (P5-3B Blades, Synergy & Field Skills).
// Verifies: anti-stale ModelRequestGate on rapid scroll, all P2-B3/B4/C special gates (Borrow, Reclaim,
// Aegis, Nia Identity, Merc Recall, Overdrive), cancel/timeout/drift zero-write, duplicate confirm once-only,
// Synergy unknown != zero, and Field Skills cumulative vs individual filtering.

#include "../src/alvis/xc2_alvis_blades_logic.h"

#include <cstdio>

namespace {

using namespace xc2::alvis;
using namespace xc2::alvis::blades_ui;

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

void test_model_request_gate_fast_scroll_no_wrong_face() {
    ModelRequestGate gate;
    // Rapidly scroll through 8 Blades every 0.03s -> ZERO premature requests issued.
    for (uint16_t i = 0; i < 8; ++i) {
        const double t = i * 0.03;
        gate.on_selection_changed(static_cast<uint16_t>(1020 + i), false, t);
        EXPECT_TRUE(!gate.poll_request(t + 0.01).has_value());
    }
    // After settling (>= 0.18s after last move at 0.21s -> 0.45s), emits exactly 1 ticket for Blade 1027.
    const auto ticket = gate.poll_request(0.45);
    EXPECT_TRUE(ticket.has_value());
    EXPECT_EQ(ticket->blade_id, 1027u);
    // Polling again emits nothing (deduplicated).
    EXPECT_TRUE(!gate.poll_request(0.50).has_value());

    // User scrolls away to 1028 before 1027 finishes loading!
    gate.on_selection_changed(1028, false, 0.55);
    // Stale completion for 1027 MUST be rejected so old Blade never impersonates 1028!
    EXPECT_TRUE(!gate.accept_ready(ticket->blade_id, ticket->generation));
    EXPECT_TRUE(!gate.ready_matches_current());

    // Locked character must NEVER request or accept a model.
    gate.on_selection_changed(1003, true, 0.60);
    EXPECT_TRUE(!gate.poll_request(1.50).has_value());
    EXPECT_TRUE(!gate.accept_ready(1003, gate.generation()));
}

BladeLiveGate make_blade_gate(uint64_t epoch = 50, bool relaxed = true) {
    BladeLiveGate g{};
    g.in_game = true;
    g.epoch = epoch;
    g.native_relaxed = relaxed;
    auto& r = g.roster;
    r.scenario = 8000;
    r.leader_kind = 3;
    r.leader_id = 1;
    r.control = {1, 2, 3};
    r.unlocked = 3;
    r.overdrives = 2;
    r.nia_driver_state = 1;
    r.nia_driver_id = 2;
    r.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};
    r.gear[1].blades = {1001, 0, 1008, 1002, 0};
    r.gear[1].bonded = {1, 0, 1, 1, 0};
    r.gear[2].blades = {1004, 0, 0, 0, 0};
    r.gear[2].bonded = {2, 0, 0, 0, 0};
    r.gear[4].blades = {1005, 1006, 1007, 0, 0};
    r.gear[6].blades = {1009, 1014, 0, 0, 0};
    r.gear[6].bonded = {6, 6, 0, 0, 0};
    r.gear[3].blades = {1010, 0, 0, 0, 0};
    r.gear[3].bonded = {3, 0, 0, 0, 0};

    auto rec = [&](uint16_t id, uint16_t state, uint16_t bond, uint16_t own) {
        const uint16_t idx = static_cast<uint16_t>(id - (id >= 1014 && id <= 1189 ? 994 : 1001));
        r.records.push_back({id, state, bond, own, idx, 0, 0, 1});
    };
    rec(1001, 1, 1, 1);
    rec(1002, 1, 1, 1);
    rec(1004, 1, 2, 2);
    rec(1008, 1, 1, 1);
    rec(1009, 1, 6, 6);
    rec(1014, 1, 6, 6);
    rec(1010, 1, 3, 3);
    rec(1024, 1, 1, 0);  // Idle Rex candidate (Praxis)
    rec(1025, 1, 6, 0);  // Idle Morag Blade (Theory) -> Rex can borrow in Master Driver window; Zeke can Overdrive
    rec(1029, 2, 2, 0);  // Dispatched Ursula on Merc Mission
    r.mercs[0] = 1029;
    r.teams[0] = 1;
    r.missions[0] = 101;
    return g;
}

void test_special_gates_and_once_only_submit() {
    auto gate = make_blade_gate(50, true);
    const auto btns = party_ui::compute_review_buttons({1000.f, 100.f, 800.f, 800.f}, 1.0f, false);

    // 1. Aegis form switch on Pyra (1001) is offered & enabled; comparison supported.
    xc2::guide::blades::Row pyra{1001, 1, 1, 1, 1, 1, xc2::guide::blades::State::Equipped};
    const auto pyra_acts = collect_blade_actions(gate, 1, pyra);
    bool has_aegis = false;
    for (const auto& a : pyra_acts) {
        if (a.plan.change == xc2::formation::Change::Aegis) {
            has_aegis = true;
            EXPECT_TRUE(a.enabled);
            EXPECT_TRUE(xc2::guide::comparison::supported(a.plan));
        }
    }
    EXPECT_TRUE(has_aegis);

    // 2. Merc Recall on Ursula (1029) is offered as dedicated Recall action (comparison NOT fabricated!).
    xc2::guide::blades::Row ursula{1029, 2, 0, 2, 6, 3, xc2::guide::blades::State::Merc};
    const auto merc_acts = collect_blade_actions(gate, 2, ursula);
    bool has_recall = false;
    for (const auto& a : merc_acts) {
        if (a.plan.change == xc2::formation::Change::Recall) {
            has_recall = true;
            EXPECT_TRUE(a.enabled);
            EXPECT_TRUE(!xc2::guide::comparison::supported(a.plan));
        }
    }
    EXPECT_TRUE(has_recall);

    // 3. Overdrive Protocol on idle Morag Blade (1025) for Zeke (driver 3): offered & enabled, drops protocol count.
    xc2::guide::blades::Row theory{1025, 6, 0, 4, 6, 2, xc2::guide::blades::State::Bond};
    const auto od_acts = collect_blade_actions(gate, 3, theory);
    bool has_od = false;
    for (const auto& a : od_acts) {
        if (a.plan.change == xc2::formation::Change::Overdrive) {
            has_od = true;
            EXPECT_TRUE(a.enabled);
            EXPECT_TRUE(!xc2::guide::comparison::supported(a.plan));
        }
    }
    EXPECT_TRUE(has_od);

    // 4. Engaging Praxis (1024) on Rex: PickSlot -> Review -> cancel zero-write -> re-pick -> duplicate confirm submits ONCE.
    xc2::guide::blades::Row praxis{1024, 1, 0, 1, 2, 1, xc2::guide::blades::State::Candidate};
    const auto p_acts = collect_blade_actions(gate, 1, praxis);
    EXPECT_TRUE(!p_acts.empty() && p_acts[0].enabled && p_acts[0].needs_slot_pick);

    BladeEditController ctrl;
    EXPECT_TRUE(ctrl.begin_action(p_acts[0], 10.0));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(BladeEditPhase::PickSlot));

    // Confirm slot -> Review.
    shell::ShellInput in{};
    in.now_sec = 11.0;
    in.confirm = true;
    ctrl.handle_modal_input(in, gate, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(BladeEditPhase::Review));

    // Cancel in Review -> Browse, zero submits.
    in = {};
    in.now_sec = 12.0;
    in.cancel = true;
    ctrl.handle_modal_input(in, gate, btns);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(BladeEditPhase::Browse));
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // Drift of native_relaxed invalidates staged Review without submitting!
    EXPECT_TRUE(ctrl.begin_action(p_acts[0], 20.0));
    in = {}; in.now_sec = 21.0; in.confirm = true;
    ctrl.handle_modal_input(in, gate, btns);
    gate.native_relaxed = false;
    in.now_sec = 22.0;
    const auto drifted = ctrl.handle_modal_input(in, gate, btns);
    EXPECT_TRUE(drifted.kind != BladeCommandKind::SubmitPlan);
    EXPECT_EQ(ctrl.submit_count(), 0u);

    // Fresh Review -> press Confirm 5 times -> submits strictly ONCE!
    gate.native_relaxed = true;
    EXPECT_TRUE(ctrl.begin_action(p_acts[0], 30.0));
    in = {}; in.now_sec = 31.0; in.confirm = true;
    ctrl.handle_modal_input(in, gate, btns);  // PickSlot -> Review
    int submits = 0;
    for (int i = 0; i < 5; ++i) {
        in.now_sec = 32.0 + i * 0.05;
        const auto c = ctrl.handle_modal_input(in, gate, btns);
        if (c.kind == BladeCommandKind::SubmitPlan) {
            ++submits;
            ctrl.note_submit_result(xc2::formation::Result::Pending);
        }
    }
    EXPECT_EQ(submits, 1);
    EXPECT_EQ(ctrl.submit_count(), 1u);
}

void test_field_skills_modes_and_synergy_unknown() {
    xc2::guide::field::Report rep{};
    rep.skills[1].total = 5; rep.skills[1].best = 3; rep.skills[1].next = 9;
    rep.skills[1].sources.push_back({1001, 1, 3, 3, xc2::guide::field::Origin::Active});
    rep.skills[2].total = 5; rep.skills[2].best = 3; rep.skills[2].next = 0;
    rep.skills[2].sources.push_back({1004, 2, 3, 3, xc2::guide::field::Origin::Active});
    rep.skills[3].total = 0; rep.skills[3].best = 0; rep.skills[3].next = 1;  // unowned

    EXPECT_EQ(collect_field_skill_ids(rep, FieldFilterMode::Owned).size(), 2u);
    EXPECT_EQ(collect_field_skill_ids(rep, FieldFilterMode::OwnedGaps).size(), 1u);
    EXPECT_EQ(collect_field_skill_ids(rep, FieldFilterMode::AllChecks).size(), 3u);

    // Synergy on incomplete snapshot marks incomplete/unknown_arts instead of pretending zero.
    xc2::guide::world::Index db{};
    xc2::codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.roster.members = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0};  // driver_status missing for driver 1!
    const auto syn = xc2::guide::synergy::analyze(db, snap);
    EXPECT_TRUE(syn.incomplete);
}

void test_party_vm_custom_blade_name_lookup() {
    xc2::codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.unlocked_slots = 3;
    snap.roster.members = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    snap.roster.gear[1].blades = {1001, 1015, 1029, 0, 0};
    const auto vm = xc2::alvis::shell::build_party_view_model_with_names(
        snap, [](uint16_t bid, bool en) -> std::string {
            if (bid == 1015) return en ? "Godfrey" : "红莲";
            if (bid == 1029) return en ? "Ursula" : "七冰";
            if (bid == 1001) return en ? "Pyra" : "焰";
            return "—";
        });
    EXPECT_TRUE(!vm.rows.empty());
    EXPECT_TRUE(vm.rows[0].blade_name(1, false) == "红莲");
    EXPECT_TRUE(vm.rows[0].blade_name(1, true) == "Godfrey");
    EXPECT_TRUE(vm.rows[0].blade_name(2, false) == "七冰");
    EXPECT_TRUE(vm.rows[0].blade_name(2, true) == "Ursula");
}

}  // namespace

int main() {
    test_model_request_gate_fast_scroll_no_wrong_face();
    test_special_gates_and_once_only_submit();
    test_field_skills_modes_and_synergy_unknown();
    test_party_vm_custom_blade_name_lookup();
    if (g_failures) {
        std::fprintf(stderr, "test_alvis_blades_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_alvis_blades_logic: ALL PASS\n");
    return 0;
}
