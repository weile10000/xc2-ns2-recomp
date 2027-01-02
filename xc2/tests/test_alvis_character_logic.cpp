// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host unit tests for Alvis P5-4 Scheme A Character Management logic.
#include "alvis/xc2_alvis_character_logic.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                         \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                  \
            ++g_failures;                                                                         \
        }                                                                                         \
    } while (0)

using namespace xc2::alvis::character_ui;

void test_expansion_modes_match_approved_design() {
    // Approved decision #3: Accessories, Core Chips, Pouch, Arts -> High-Density Drawer; Aux Cores -> Inline Sub-List.
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Accessory0) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Accessory1) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Accessory2) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Pouch0) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Pouch1) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Pouch2) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(driver_pouch_slot_index(DriverRingSlot::Pouch2) == 2);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Arts) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Appearance) == CandidateExpansionMode::None);
    EXPECT_TRUE(expansion_mode_for_driver_slot(DriverRingSlot::Blade0) == CandidateExpansionMode::None);

    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::CoreChip) == CandidateExpansionMode::HighDensityDrawer);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::AuxCore0) == CandidateExpansionMode::InlineSubList);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::AuxCore1) == CandidateExpansionMode::InlineSubList);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::AuxCore2) == CandidateExpansionMode::InlineSubList);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::WeaponLook) == CandidateExpansionMode::None);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::Affinity) == CandidateExpansionMode::None);
    EXPECT_TRUE(expansion_mode_for_blade_slot(BladeRingSlot::LinkedDriver) == CandidateExpansionMode::None);
}

void test_driver_blade_roundtrip_and_split_actions() {
    CharacterController ctrl{};
    const CharacterLiveGate gate{true, false, false, true, 55};
    const std::vector<uint16_t> drivers{1, 2, 4, 6, 3};
    const std::array<uint16_t, 3> blades{1001, 0, 1008};
    const std::vector<CandidateEntry> empty_cands{};

    // Switch Driver via top-bar RB (next_driver) and back via LB (prev_driver).
    CharacterInput rb{}; rb.next_driver = true; rb.now_sec = 1.0;
    ctrl.handle_input(rb, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(ctrl.active_driver() == 2);
    CharacterInput lb{}; lb.prev_driver = true; lb.now_sec = 1.1;
    ctrl.handle_input(lb, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(ctrl.active_driver() == 1);

    // Focus Blade0 (Pyra): [X] triggers OpenBladeSwap, distinct from [A] EnterBladeDetail!
    ctrl.set_driver_slot(DriverRingSlot::Blade0);
    CharacterInput x_in{}; x_in.secondary = true; x_in.now_sec = 2.0;
    const auto swap_cmd = ctrl.handle_input(x_in, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(swap_cmd.kind == CharacterCommandKind::OpenBladeSwap);
    EXPECT_TRUE(swap_cmd.driver_id == 1 && swap_cmd.blade_id == 1001 && swap_cmd.slot_index == 0);
    EXPECT_TRUE(ctrl.mode() == CharacterViewMode::DriverOverview);

    // [A] on occupied Blade0 enters independent Blade Detail and saves Driver context.
    CharacterInput a_in{}; a_in.confirm = true; a_in.now_sec = 2.2;
    const auto det_cmd = ctrl.handle_input(a_in, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(det_cmd.kind == CharacterCommandKind::EnterBladeDetail);
    EXPECT_TRUE(ctrl.mode() == CharacterViewMode::BladeDetail);
    EXPECT_TRUE(ctrl.active_blade() == 1001);
    EXPECT_TRUE(ctrl.return_context().valid && ctrl.return_context().driver_id == 1);
    EXPECT_TRUE(ctrl.return_context().blade_slot == 0);

    // [B] returns to Driver Overview with exact Driver & Blade0 slot restored.
    CharacterInput b_in{}; b_in.cancel = true; b_in.now_sec = 3.0;
    const auto ret_cmd = ctrl.handle_input(b_in, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(ret_cmd.kind == CharacterCommandKind::ReturnToDriver);
    EXPECT_TRUE(ctrl.mode() == CharacterViewMode::DriverOverview);
    EXPECT_TRUE(ctrl.active_driver() == 1);
    EXPECT_TRUE(ctrl.driver_slot() == DriverRingSlot::Blade0);

    // Empty Blade1 slot on [A] routes directly to OpenBladeSwap so player can engage a Blade.
    ctrl.set_driver_slot(DriverRingSlot::Blade1);
    const auto empty_cmd = ctrl.handle_input(a_in, gate, drivers, blades, empty_cands, 6);
    EXPECT_TRUE(empty_cmd.kind == CharacterCommandKind::OpenBladeSwap);
    EXPECT_TRUE(empty_cmd.slot_index == 1);
}

void test_honest_compare_and_safety_gates() {
    // 1. Core Chip comparison computes exact ATK / Crit / Block deltas and flags consumable + appearance change.
    CandidateEntry cur_chip{};
    cur_chip.has_weapon_stats = true; cur_chip.preview_wpn_id = 100;
    cur_chip.wpn_atk = 720; cur_chip.wpn_crit = 18; cur_chip.wpn_block = 12;
    cur_chip.name_zh = "月物质晶片";

    CandidateEntry cand_chip{};
    cand_chip.kind = CandidateActionKind::ApplyCoreChip;
    cand_chip.item_id = 10055; cand_chip.count = 3; cand_chip.consumable = true;
    cand_chip.has_weapon_stats = true; cand_chip.preview_wpn_id = 108;
    cand_chip.wpn_atk = 890; cand_chip.wpn_crit = 26; cand_chip.wpn_block = 10;
    cand_chip.art_weapon_type = 1;
    cand_chip.name_zh = "光速子晶片";

    const std::array<uint16_t, 6> stats{5820, 410, 320, 290, 260, 240};
    const auto chip_rep = compute_gear_compare("核心晶片", "Core Chip", cur_chip, cand_chip, stats);
    EXPECT_TRUE(chip_rep.valid && chip_rep.consumable && chip_rep.appearance_changes);
    EXPECT_TRUE(chip_rep.deltas.size() == 3);
    EXPECT_TRUE(chip_rep.deltas[0].delta() == 170);
    EXPECT_TRUE(chip_rep.deltas[1].delta() == 8);
    EXPECT_TRUE(chip_rep.deltas[2].delta() == -2);

    // 2. Effect-only accessory produces 0 fabricated numeric deltas and explicit readback note.
    CandidateEntry eff_cur{}; eff_cur.name_zh = "贝壳项链"; eff_cur.effect_zh = "必杀技伤害提升 20%";
    CandidateEntry eff_new{}; eff_new.item_id = 2010; eff_new.name_zh = "深红头带"; eff_new.effect_zh = "暴击伤害提升 60%";
    const auto eff_rep = compute_gear_compare("饰品 01", "Accessory 01", eff_cur, eff_new, stats);
    EXPECT_TRUE(eff_rep.deltas.empty());
    EXPECT_TRUE(!eff_rep.honest_note_zh.empty());

    // 3. 20s confirmation timeout & epoch drift invalidation + once-only submit guard.
    CharacterController ctrl{};
    const CharacterLiveGate gate{true, false, false, true, 99};
    const std::vector<uint16_t> drivers{1};
    const std::array<uint16_t, 3> blades{1001, 0, 0};

    CandidateEntry acc{};
    acc.kind = CandidateActionKind::EquipGearSlot;
    acc.item_id = 2010; acc.count = 2; acc.name_zh = "肌肉腰带";
    const std::vector<CandidateEntry> cands{acc};

    ctrl.set_driver_slot(DriverRingSlot::Accessory0);
    ctrl.open_candidate_picker(1);
    EXPECT_TRUE(ctrl.active_expansion_mode() == CandidateExpansionMode::HighDensityDrawer);

    // Confirm to enter ConfirmApply (20s timer starts at t=10.0)
    CharacterInput confirm{}; confirm.confirm = true; confirm.now_sec = 10.0;
    ctrl.handle_input(confirm, gate, drivers, blades, cands, 6);
    EXPECT_TRUE(ctrl.is_confirming());
    EXPECT_TRUE(ctrl.remaining_seconds(15.0) == 15);

    // After 20s expiry -> pressing A is refused and never falls through to submit!
    confirm.now_sec = 30.5;
    const auto exp_cmd = ctrl.handle_input(confirm, gate, drivers, blades, cands, 6);
    EXPECT_TRUE(exp_cmd.kind == CharacterCommandKind::Consumed);
    EXPECT_TRUE(!ctrl.is_confirming());

    // Re-arm and test epoch drift invalidation.
    confirm.now_sec = 31.0;
    ctrl.handle_input(confirm, gate, drivers, blades, cands, 6);
    EXPECT_TRUE(ctrl.is_confirming());
    CharacterLiveGate drifted = gate; drifted.epoch = 100;
    confirm.now_sec = 32.0;
    const auto drift_cmd = ctrl.handle_input(confirm, drifted, drivers, blades, cands, 6);
    EXPECT_TRUE(drift_cmd.kind == CharacterCommandKind::Consumed);
    EXPECT_TRUE(!ctrl.is_confirming());

    // Re-arm with fresh epoch and submit once.
    confirm.now_sec = 33.0;
    ctrl.handle_input(confirm, drifted, drivers, blades, cands, 6);
    EXPECT_TRUE(ctrl.is_confirming());
    confirm.now_sec = 34.0;
    const auto sub_cmd = ctrl.handle_input(confirm, drifted, drivers, blades, cands, 6);
    EXPECT_TRUE(sub_cmd.kind == CharacterCommandKind::SubmitGearSlot);
    EXPECT_TRUE(sub_cmd.driver_id == 1 && sub_cmd.slot_index == 0 && sub_cmd.item_id == 2010);
    EXPECT_TRUE(!ctrl.is_confirming());

    // 4. Driver Arts & WP: verify full xc2::arts::Plan construction (before slots + wp + upgrade cost) & action cycling.
    ctrl.set_driver_slot(DriverRingSlot::Arts);
    ctrl.set_arts_action(3);
    ctrl.open_candidate_picker(1);
    EXPECT_TRUE(ctrl.is_arts_picker());

    CandidateEntry art{};
    art.kind = CandidateActionKind::EquipOrUpgradeArt;
    art.item_id = 10;
    art.art_weapon_type = 1;
    art.art_rank = 3;
    art.art_wp = 5000;
    art.art_wp_cost = 1200;
    art.art_target_slot = 3;
    art.art_before_slots = {10, 11, 12};
    art.art_can_apply = true;
    const std::vector<CandidateEntry> art_cands{art};

    CharacterInput x_act{}; x_act.secondary = true; x_act.now_sec = 40.0;
    ctrl.handle_input(x_act, drifted, drivers, blades, art_cands, 6);
    EXPECT_TRUE(ctrl.arts_action() == 0);  // 3 -> 0 (Slot 1)
    ctrl.set_arts_action(3);

    confirm.now_sec = 41.0;
    ctrl.handle_input(confirm, drifted, drivers, blades, art_cands, 6);
    EXPECT_TRUE(ctrl.is_confirming());
    confirm.now_sec = 42.0;
    const auto art_cmd = ctrl.handle_input(confirm, drifted, drivers, blades, art_cands, 6);
    EXPECT_TRUE(art_cmd.kind == CharacterCommandKind::SubmitArts);
    EXPECT_TRUE(art_cmd.art_plan.has_value() && art_cmd.art_plan->valid());
    EXPECT_TRUE(art_cmd.art_plan->wp == 5000u && art_cmd.art_plan->cost == 1200u);
    EXPECT_TRUE(art_cmd.art_plan->before == (xc2::arts::Slots{10, 11, 12}));
}

}  // namespace

int main() {
    test_expansion_modes_match_approved_design();
    test_driver_blade_roundtrip_and_split_actions();
    test_honest_compare_and_safety_gates();
    if (g_failures) {
        std::fprintf(stderr, "test_alvis_character_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_alvis_character_logic: ALL PASS\n");
    return 0;
}
