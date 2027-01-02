// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_presets_logic.h (P5-5 Presets Center).
// Covers:
//   - Save-root isolated Dynamic Party Preset library (save / copy / overwrite / delete / switch root)
//   - Partial restore scope toggles (forms <-> party invariant)
//   - Mandatory separate 2nd confirmation for consumables (Pouch & Core Chips) + 20s timeout
//   - Non-rollback truthful report on mid-flight cancel / failure
//   - Team Equipment Loadout snapshots: diff preview, conflict detection, 20s confirmation & single-step Undo.
// Zero Vulkan or Guest dependencies.

#include "../src/alvis/xc2_alvis_presets_logic.h"

#include <cstdio>
#include <filesystem>

namespace {

using namespace xc2;
using namespace xc2::alvis::presets_ui;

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

codex::LiveProgressSnapshot make_live_snapshot() {
    codex::LiveProgressSnapshot live{};
    live.valid = true;
    live.in_game = true;
    live.chapter = 8;
    live.unlocked_slots = 3;
    live.roster.unlocked = 3;
    live.roster.scenario = 8000;
    live.roster.leader_kind = 3;
    live.roster.leader_id = 1;
    live.roster.control = {1, 2, 3};
    live.roster.members = {1, 2, 4, 6, 0, 0, 0, 0, 0, 0};
    live.roster.gear[1].blades = {1001, 1008, 0, 0, 0};
    live.roster.gear[1].bonded = {1, 1, 0, 0, 0};
    live.roster.gear[2].blades = {1004, 0, 0, 0, 0};
    live.roster.gear[2].bonded = {2, 0, 0, 0, 0};
    live.roster.gear[4].blades = {1005, 0, 0, 0, 0};
    live.roster.gear[4].bonded = {4, 0, 0, 0, 0};
    live.roster.gear[6].blades = {1009, 0, 0, 0, 0};
    live.roster.gear[6].bonded = {6, 0, 0, 0, 0};

    auto add_drv = [&](uint16_t did, uint16_t b0, uint16_t b1, uint16_t pouch0) {
        auto& ds = live.driver_status[did];
        ds.level = 80;
        ds.blades = {b0, b1, 0};
        ds.lead_blade = b0;
        ds.pouch[0] = {pouch0, true};
        ds.pouch[1] = {0, true};
    };
    add_drv(1, 1001, 1008, 40001);
    add_drv(2, 1004, 0, 40001);
    add_drv(4, 1005, 0, 0);
    add_drv(6, 1009, 0, 0);

    auto add_bl = [&](uint16_t bid, uint16_t bond, uint16_t own, uint16_t wpn, uint8_t wt) {
        auto& bs = live.blade_status[bid];
        bs.state = 1;
        bs.bonded_driver = bond;
        bs.owner_driver = own;
        bs.wpn_id = wpn;
        bs.weapon_type = wt;
        bs.element = 1;
        const uint16_t idx = static_cast<uint16_t>(bid - 1001);
        live.roster.records.push_back({bid, 1, bond, own, idx, 0, 0, wt});
    };
    add_bl(1001, 1, 1, 501, 1);
    add_bl(1008, 1, 1, 502, 1);
    add_bl(1004, 2, 2, 503, 2);
    add_bl(1005, 4, 4, 504, 3);
    add_bl(1009, 6, 6, 505, 4);

    live.owned_pouch[40001] = 5;
    live.owned_pouch[40002] = 3;
    live.owned_chips[10010] = 2;
    live.equipment = {
        {1, ::alvis::loadout::SlotKind::Accessory, 0, 2001, 11},
        {1, ::alvis::loadout::SlotKind::Accessory, 1, 2002, 12},
        {1001, ::alvis::loadout::SlotKind::AuxCore, 0, 17005, 21},
    };
    live.spare_gear[2003] = 1;
    live.spare_gear[2001] = 0;
    return live;
}

guide::world::Index make_db() {
    guide::world::Index db{};
    db.shops.pouch_items[40001].name = {"果冻", "Jelly"};
    db.shops.pouch_items[40002].name = {"蛋糕", "Cake"};
    db.shops.chips[10010].name = {"测试晶片", "Test Chip"};
    db.weapon_stats[501].damage = 500;
    db.weapon_stats[510].damage = 750;
    db.chip_weapons[10010][0] = 510;
    return db;
}

void test_save_root_isolation_and_crud() {
    const auto base = std::filesystem::temp_directory_path() / "alvis_p55_presets_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base / "rootA", ec);
    std::filesystem::create_directories(base / "rootB", ec);

    PartyPresetsController ctrl{};
    const auto pathA = base / "rootA" / "alvis_party_presets.json";
    const auto pathB = base / "rootB" / "alvis_party_presets.json";

    EXPECT_TRUE(ctrl.sync_library_path(pathA));
    EXPECT_TRUE(ctrl.library_ready());
    EXPECT_EQ(ctrl.book().size(), 0u);

    auto live = make_live_snapshot();
    EXPECT_TRUE(ctrl.save_current(live, {{"rex", "outfit1"}}, false));
    EXPECT_EQ(ctrl.book().size(), 1u);
    EXPECT_TRUE(ctrl.duplicate_selected());
    EXPECT_EQ(ctrl.book().size(), 2u);

    // Switching to another save root MUST isolate libraries cleanly!
    EXPECT_TRUE(ctrl.sync_library_path(pathB));
    EXPECT_TRUE(ctrl.library_ready());
    EXPECT_EQ(ctrl.book().size(), 0u);

    // Switching back restores rootA's 2 presets from disk.
    EXPECT_TRUE(ctrl.sync_library_path(pathA));
    EXPECT_EQ(ctrl.book().size(), 2u);
    EXPECT_TRUE(ctrl.delete_selected());
    EXPECT_EQ(ctrl.book().size(), 1u);

    std::filesystem::remove_all(base, ec);
}

void test_scope_invariants_and_consumables_double_confirm() {
    auto live = make_live_snapshot();
    auto db = make_db();
    PartyPresetsController ctrl{};

    // Capture a preset with Pouch 40002 on Rex, while live has 40001.
    auto preset_live = live;
    preset_live.driver_status[1].pouch[0].item_id = 40002;
    auto captured = party_presets::capture(preset_live, {}, "Boss Setup");
    EXPECT_TRUE(captured.has_value());
    ctrl.set_sample_book({*captured});

    // Forms toggle forces party=true; disabling party clears forms.
    EXPECT_TRUE(ctrl.scope().party);
    EXPECT_TRUE(!ctrl.scope().forms);
    ctrl.toggle_scope(3);  // forms ON -> party stays ON
    EXPECT_TRUE(ctrl.scope().forms && ctrl.scope().party);
    ctrl.toggle_scope(0);  // party OFF -> forms forced OFF
    EXPECT_TRUE(!ctrl.scope().party && !ctrl.scope().forms);

    PartyPresetLiveGate gate{true, false, false, 77, true, false, false};

    // Review consumables separately: MUST require two steps (Review -> SpendConfirm -> SubmitConsumables).
    ctrl.begin_consumables_review(live, db, gate, true, false, 10.0);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(PartyPresetPhase::Review));
    EXPECT_EQ(ctrl.plan().uses.size(), 1u);

    // First confirm transitions ONLY to SpendConfirm (does NOT submit yet!).
    auto cmd1 = ctrl.confirm_review(live, gate, 12.0);
    EXPECT_EQ(static_cast<int>(cmd1.kind), static_cast<int>(PartyPresetCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(PartyPresetPhase::SpendConfirm));

    // Timeout (>20s) blocks execution cleanly.
    auto cmd_late = ctrl.confirm_review(live, gate, 35.0);
    EXPECT_EQ(static_cast<int>(cmd_late.kind), static_cast<int>(PartyPresetCommandKind::Consumed));

    // Within 20s window, second confirm submits with explicit allow_consumption=true.
    auto cmd2 = ctrl.confirm_review(live, gate, 15.0);
    EXPECT_EQ(static_cast<int>(cmd2.kind), static_cast<int>(PartyPresetCommandKind::SubmitConsumables));
    EXPECT_TRUE(cmd2.allow_consumption);
}

void test_interrupt_non_rollback_report() {
    auto live = make_live_snapshot();
    auto db = make_db();
    PartyPresetsController ctrl{};

    // Build preset swapping Rex & Morag + changing Rex accessory 0 to spare 2003.
    auto target_live = live;
    std::swap(target_live.roster.members[0], target_live.roster.members[3]);
    target_live.roster.leader_id = 6;
    target_live.equipment[0].item_id = 2003;
    auto captured = party_presets::capture(target_live, {}, "Swap + Gear");
    EXPECT_TRUE(captured.has_value());
    ctrl.set_sample_book({*captured});

    PartyPresetLiveGate gate{true, false, false, 99, true, false, false};
    ctrl.begin_scoped_review(live, db, gate, false, 1.0);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(PartyPresetPhase::Review));
    EXPECT_TRUE(ctrl.plan().edits.size() >= 1u);
    EXPECT_EQ(ctrl.plan().gear.size(), 1u);

    auto cmd = ctrl.confirm_review(live, gate, 2.0);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(PartyPresetCommandKind::SubmitRestore));
    ctrl.note_submit_started(formation::Result::Pending, 0);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(PartyPresetPhase::Running));

    // Simulate interruption after 1 step verified: MUST transition to Report without rollback and record actual gear!
    ctrl.sync_running(formation::Result::Mismatch, 1, live);
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(PartyPresetPhase::Report));
    EXPECT_EQ(ctrl.verified_steps(), 1u);
    EXPECT_EQ(static_cast<int>(ctrl.run_result()), static_cast<int>(formation::Result::Mismatch));
    EXPECT_EQ(ctrl.report_actual_lines_zh().size(), 1u);
}

void test_team_loadout_diff_confirm_and_undo() {
    LoadoutPresetsController lctrl{};
    std::vector<::alvis::loadout::EquippedSlot> cur = {
        {1, ::alvis::loadout::SlotKind::Accessory, 0, 2001, 10},
        {2, ::alvis::loadout::SlotKind::Accessory, 0, 2002, 20},
    };
    ::alvis::bag::Holdings stock{};
    stock[2001] = {1, 1, 1, {1}, {10}};
    stock[2002] = {1, 1, 1, {2}, {20}};

    // Preset swaps 2001 & 2002 between Rex and Nia (conflict wearing detection).
    ::alvis::loadout::Preset p{"Swap Acc", ::alvis::Title::XC2, {
        {1, ::alvis::loadout::SlotKind::Accessory, 0, 2002, 20},
        {2, ::alvis::loadout::SlotKind::Accessory, 0, 2001, 10},
    }};
    std::vector<::alvis::loadout::Preset> list{p};

    EXPECT_TRUE(lctrl.stage_apply(55, true, list, cur, stock, 10.0));
    EXPECT_EQ(static_cast<int>(lctrl.phase()), static_cast<int>(LoadoutPhase::ConfirmApply));
    EXPECT_EQ(lctrl.staged_plan().unequip_steps.size(), 2u);
    EXPECT_EQ(lctrl.staged_plan().equip_steps.size(), 2u);

    // Timeout (>20s) cancels cleanly.
    lctrl.sync_live(55, true, false, 35.0);
    EXPECT_EQ(static_cast<int>(lctrl.phase()), static_cast<int>(LoadoutPhase::Browse));

    // Re-stage & confirm within 20s produces SubmitApply + undo snapshot of `cur`.
    EXPECT_TRUE(lctrl.stage_apply(55, true, list, cur, stock, 40.0));
    auto cmd = lctrl.confirm_staged(55, true, 45.0);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(LoadoutCommand::Kind::SubmitApply));
    EXPECT_TRUE(cmd.undo_snapshot.has_value());
    EXPECT_EQ(cmd.undo_snapshot->slots.size(), 2u);

    // After apply completes, staging Undo restores `cur`!
    lctrl.sync_live(55, true, false, 46.0);
    EXPECT_TRUE(lctrl.stage_undo(55, true, cmd.undo_snapshot, p.slots, stock, 47.0));
    EXPECT_EQ(static_cast<int>(lctrl.phase()), static_cast<int>(LoadoutPhase::ConfirmUndo));
    auto ucmd = lctrl.confirm_staged(55, true, 48.0);
    EXPECT_EQ(static_cast<int>(ucmd.kind), static_cast<int>(LoadoutCommand::Kind::SubmitUndo));
}

void test_fixed_17_slots_tags_lock_auto_backup_and_chained_consumables() {
    const auto base = std::filesystem::temp_directory_path() / "alvis_p56_slots_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    const auto lib_path = base / "alvis_party_presets.json";

    PartyPresetsController ctrl{};
    EXPECT_TRUE(ctrl.sync_library_path(lib_path));
    EXPECT_EQ(ctrl.occupied_manual_count(), 0);
    EXPECT_TRUE(!ctrl.slot_at(kAutoBackupSlot).occupied);

    auto live = make_live_snapshot();
    auto db = make_db();

    // Save directly into sparse manual slot 05 using Quick Tag 1 ("破球队")
    ctrl.select_slot(5, 8);
    EXPECT_TRUE(ctrl.open_save_dialog(SaveDialogMode::SaveNew, false));
    ctrl.select_draft_tag(1, false);  // "破球队"
    EXPECT_TRUE(ctrl.confirm_save_dialog(live, {}, false));
    EXPECT_TRUE(ctrl.slot_at(5).occupied);
    EXPECT_EQ(ctrl.slot_at(5).meta.tag_id, 1);
    EXPECT_EQ(ctrl.slot_at(5).meta.chapter, 8);
    EXPECT_TRUE(ctrl.slot_at(5).preset.name == "破球队");
    EXPECT_EQ(ctrl.occupied_manual_count(), 1);

    // Lock slot 05 -> overwrite and delete MUST be blocked!
    EXPECT_TRUE(ctrl.toggle_lock_selected());
    EXPECT_TRUE(ctrl.slot_at(5).meta.locked);
    EXPECT_TRUE(!ctrl.open_save_dialog(SaveDialogMode::Overwrite, false));
    EXPECT_TRUE(!ctrl.delete_selected());

    // Capture Auto-Backup into pinned Slot 00
    EXPECT_TRUE(ctrl.capture_auto_backup(live, {}));
    EXPECT_TRUE(ctrl.slot_at(0).occupied);

    // Reload fresh controller from disk -> sparse slot 05, lock flag, tag, and Slot 00 MUST persist!
    PartyPresetsController reloaded{};
    EXPECT_TRUE(reloaded.sync_library_path(lib_path));
    EXPECT_TRUE(reloaded.slot_at(0).occupied);
    EXPECT_TRUE(!reloaded.slot_at(1).occupied);
    EXPECT_TRUE(reloaded.slot_at(5).occupied);
    EXPECT_TRUE(reloaded.slot_at(5).meta.locked);
    EXPECT_EQ(reloaded.slot_at(5).meta.tag_id, 1);
    EXPECT_TRUE(reloaded.slot_at(5).preset.name == "破球队");

    // Load Confirmation Modal with BOTH ordinary gear change AND opt-in Pouch consumable:
    // Consumables MUST default OFF; checking Pouch MUST require 2nd SpendConfirm and chain Stage 2 after Stage 1!
    auto target_live = live;
    target_live.equipment[0].item_id = 2003;         // spare accessory available
    target_live.driver_status[1].pouch[0].item_id = 40002;  // owned pouch available
    reloaded.select_slot(2, 8);
    EXPECT_TRUE(reloaded.open_save_dialog(SaveDialogMode::SaveNew, false));
    reloaded.select_draft_tag(2, false);
    EXPECT_TRUE(reloaded.confirm_save_dialog(target_live, {}, false));

    PartyPresetLiveGate gate{true, false, false, 88, true, false, false};
    const auto prev = reloaded.compute_live_preview(live, &db, gate);
    EXPECT_TRUE(prev.computed && prev.has_changes);
    EXPECT_EQ(prev.gear_steps, 1u);
    EXPECT_EQ(prev.pouch_diff, 1u);

    reloaded.begin_load_modal(live, db, gate, false, false, 10.0);
    EXPECT_EQ(static_cast<int>(reloaded.phase()), static_cast<int>(PartyPresetPhase::Review));
    EXPECT_TRUE(!reloaded.want_pouch() && !reloaded.want_chip());  // Default OFF!

    // Check Pouch inside Load Modal and recompute
    reloaded.toggle_consumable(0);
    reloaded.recompute_review_plans(live, db, gate, false, false, 11.0);
    EXPECT_TRUE(reloaded.has_selected_consumables());

    // First confirm MUST go to SpendConfirm
    auto c1 = reloaded.confirm_review(live, gate, 12.0);
    EXPECT_EQ(static_cast<int>(c1.kind), static_cast<int>(PartyPresetCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(reloaded.phase()), static_cast<int>(PartyPresetPhase::SpendConfirm));

    // Second confirm submits Stage 1 (ordinary gear) FIRST with allow_consumption=false!
    auto c2 = reloaded.confirm_review(live, gate, 13.0);
    EXPECT_EQ(static_cast<int>(c2.kind), static_cast<int>(PartyPresetCommandKind::SubmitRestore));
    EXPECT_TRUE(!c2.allow_consumption);
    reloaded.note_submit_started(formation::Result::Pending, 0);

    // Stage 1 succeeds -> triggers Stage 2 consumables automatically!
    reloaded.sync_running(formation::Result::Applied, 1, target_live);
    EXPECT_TRUE(reloaded.needs_chained_consumables());
    EXPECT_TRUE(reloaded.prepare_chained_consumables(live, db, 89));
    EXPECT_EQ(reloaded.plan().uses.size(), 1u);
    EXPECT_TRUE(reloaded.running_consumables_stage());

    std::filesystem::remove_all(base, ec);
}

void test_variable_active_party_size_presets() {
    auto live = make_live_snapshot();  // 3 active [1, 2, 4], 1 reserve [6]
    auto db = make_db();

    // Solo preset: 1 active [4, 0, 0], 3 reserve [6, 2, 1]
    auto solo_live = live;
    solo_live.roster.members = {4, 0, 0, 6, 2, 1, 0, 0, 0, 0};
    solo_live.roster.leader_id = 4;
    auto solo_preset = party_presets::capture(solo_live, {}, "Solo Tora");
    EXPECT_TRUE(solo_preset.has_value());

    // 3-active -> 1-active solo MUST plan cleanly without Issue::Members!
    auto to_solo = party_presets::scoped_restore(*solo_preset, live, db, 77, true, {true, false, false, false});
    EXPECT_EQ(static_cast<int>(to_solo.issue), static_cast<int>(party_presets::Issue::None));
    EXPECT_TRUE(to_solo.skipped.empty());
    EXPECT_TRUE(to_solo.target.members == solo_preset->members);
    auto proj = live.roster;
    for (size_t i = 0; i < to_solo.edits.size(); ++i) {
        const auto& step = to_solo.edits[i];
        EXPECT_TRUE(step.before == proj && step.valid());
        proj = step.projected();
        EXPECT_TRUE(step.matches(proj));
        // Simulate XC2 clearing active-slot control bytes on emptied active slots 1..2!
        auto sim_live = live;
        sim_live.roster = proj;
        for (size_t k = 1; k < 3; ++k) sim_live.roster.control[k] = sim_live.roster.members[k] ? 2 : 0;
        EXPECT_TRUE(to_solo.matches(sim_live, i + 1));
    }
    EXPECT_TRUE(proj.members == solo_preset->members);

    // 1-active solo -> 3-active MUST also plan cleanly!
    auto full_preset = party_presets::capture(live, {}, "Full 3");
    EXPECT_TRUE(full_preset.has_value());
    auto back_to_3 = party_presets::scoped_restore(*full_preset, solo_live, db, 78, true, {true, false, false, false});
    EXPECT_EQ(static_cast<int>(back_to_3.issue), static_cast<int>(party_presets::Issue::None));
    EXPECT_TRUE(back_to_3.skipped.empty());
    EXPECT_TRUE(back_to_3.target.members == full_preset->members);
    proj = solo_live.roster;
    for (const auto& step : back_to_3.edits) {
        EXPECT_TRUE(step.before == proj && step.valid());
        proj = step.projected();
        EXPECT_TRUE(step.matches(proj));
    }
    EXPECT_TRUE(proj.members == full_preset->members);
}

void test_torna_formation_and_presets() {
    // 1. Sidecar isolation: Torna presets MUST use alvis_party_slots_ira.json, never base alvis_party_slots.json.
    const auto base = std::filesystem::temp_directory_path() / "alvis_torna_presets_test";
    EXPECT_TRUE(sidecar::meta_path_for(base / "alvis_party_presets.json").filename() == "alvis_party_slots.json");
    EXPECT_TRUE(sidecar::meta_path_for(base / "alvis_party_presets_ira.json").filename() == "alvis_party_slots_ira.json");

    // 2. Build a live Torna snapshot with 2 active squads (Addam with Mythra as vanguard!, Lora) + 1 reserve (Hugo).
    codex::LiveProgressSnapshot live{};
    live.valid = true;
    live.in_game = true;
    live.is_torna = true;
    live.ira_box_parsed = true;
    live.unlocked_slots = 2;
    live.roster.is_torna = true;
    live.roster.unlocked = 2;
    live.roster.scenario = 1000;
    live.roster.leader_kind = 3;
    live.roster.leader_id = 22; // Mythra vanguard leading Addam's squad!
    live.roster.secondary_kind = 3;
    live.roster.control = {1, 3, 0};
    live.roster.members = {18, 17, 0, 19, 0, 0, 0, 0, 0, 0};
    live.roster.torna_vanguards = {22, 17, 0, 19, 0, 0, 0, 0, 0, 0};
    live.driver_status[18].blades = {1129, 1130, 0};
    live.driver_status[17].blades = {1127, 1128, 0};
    live.driver_status[19].blades = {1131, 1132, 0};
    for (uint16_t bid : {uint16_t(1127), uint16_t(1128), uint16_t(1129), uint16_t(1130), uint16_t(1131), uint16_t(1132)}) {
        live.blade_status[bid].state = 1;
        live.blade_status[bid].element = 1;
        live.blade_status[bid].weapon_type = 1;
    }
    EXPECT_TRUE(live.roster.editable());

    // 3. Verify formation::prepare() permutes 6-byte Torna squads at req+200 and writes new vanguard leader at req+0x104.
    {
        formation::Plan join_hugo{99, live.roster, 3, 2}; // Join Active: Hugo slot 3 -> slot 2
        EXPECT_TRUE(join_hugo.valid());
        std::array<uint8_t, 0x240> req{};
        auto put_squad = [&](size_t s, uint16_t v, uint16_t r1, uint16_t r2) {
            std::memcpy(req.data() + 200 + s * 6 + 0, &v, 2);
            std::memcpy(req.data() + 200 + s * 6 + 2, &r1, 2);
            std::memcpy(req.data() + 200 + s * 6 + 4, &r2, 2);
        };
        put_squad(0, 22, 18, 23);
        put_squad(1, 17, 20, 21);
        put_squad(3, 19, 24, 25);
        EXPECT_TRUE(formation::prepare(req.data(), join_hugo));
        uint16_t s2v = 0, s2r1 = 0, s2r2 = 0, s3v = 1;
        std::memcpy(&s2v, req.data() + 200 + 2 * 6 + 0, 2);
        std::memcpy(&s2r1, req.data() + 200 + 2 * 6 + 2, 2);
        std::memcpy(&s2r2, req.data() + 200 + 2 * 6 + 4, 2);
        std::memcpy(&s3v, req.data() + 200 + 3 * 6 + 0, 2);
        EXPECT_EQ(s2v, 19u);
        EXPECT_EQ(s2r1, 24u);
        EXPECT_EQ(s2r2, 25u);
        EXPECT_EQ(s3v, 0u);
        uint32_t lk = 0, lid = 0;
        std::memcpy(&lk, req.data() + 0x104, 4);
        std::memcpy(&lid, req.data() + 0x108, 4);
        EXPECT_EQ(lk, 3u);
        EXPECT_EQ(lid, 22u); // Preserves Mythra vanguard as slot 0 leader!
    }

    // 4. Saved Torna preset (including legacy leaderKind=0) with 3 active squads [17, 18, 19] MUST restore cleanly!
    auto target_live = live;
    target_live.roster.members = {17, 18, 19, 0, 0, 0, 0, 0, 0, 0};
    target_live.roster.torna_vanguards = {17, 22, 19, 0, 0, 0, 0, 0, 0, 0};
    target_live.roster.leader_id = 17;
    auto preset = party_presets::capture(target_live, {}, "Torna 3 Squads");
    EXPECT_TRUE(preset.has_value());
    preset->leader_kind = 0; // Simulate preset saved before Torna leader_kind parsing
    preset->leader_id = 0;

    guide::world::Index db{};
    auto plan = party_presets::scoped_restore(*preset, live, db, 101, false, {true, true, false, false});
    EXPECT_EQ(static_cast<int>(plan.issue), static_cast<int>(party_presets::Issue::None));
    EXPECT_TRUE(plan.is_torna);
    EXPECT_TRUE(plan.skipped.empty());
    EXPECT_EQ(plan.edits.size(), 2u); // Step 1: Join Hugo (3->2), Step 2: Swap leader (0<->1)
    EXPECT_TRUE(plan.target.members == preset->members);
    auto proj = live.roster;
    for (size_t i = 0; i < plan.edits.size(); ++i) {
        const auto& step = plan.edits[i];
        EXPECT_TRUE(step.before.same_state(proj) && step.valid());
        proj = step.projected();
        EXPECT_TRUE(step.matches(proj));
        auto sim_live = live;
        sim_live.roster = proj;
        sim_live.roster.control[1] = 3;
        sim_live.roster.control[2] = 5;
        sim_live.roster.secondary_kind = 3;
        EXPECT_TRUE(plan.matches(sim_live, i + 1));
    }
    EXPECT_TRUE(proj.members == preset->members);
}

}  // namespace

int main() {
    test_save_root_isolation_and_crud();
    test_scope_invariants_and_consumables_double_confirm();
    test_interrupt_non_rollback_report();
    test_team_loadout_diff_confirm_and_undo();
    test_fixed_17_slots_tags_lock_auto_backup_and_chained_consumables();
    test_variable_active_party_size_presets();
    test_torna_formation_and_presets();
    if (g_failures == 0) {
        std::printf("test_alvis_presets_logic: ALL PASS\n");
    }
    return g_failures == 0 ? 0 : 1;
}
