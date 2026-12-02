// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/xc2_party_logic.h (no game data or runtime required).

#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../src/xc2_party_logic.h"

namespace {

using namespace xc2::party;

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

void test_special_hud_bijection() {
    for (int ps = 0; ps < 3; ++ps) {
        // Active player always owns widget 0 (Bottom / East face button A).
        EXPECT_EQ(remap_special_hud_slot(ps, static_cast<uint16_t>(ps)), 0u);
        EXPECT_EQ(special_hud_portrait_slot(ps, 0), static_cast<uint8_t>(ps));

        // Exact bijection between widget index and party slot.
        bool seen_widget[3] = {};
        for (uint16_t slot = 0; slot < 3; ++slot) {
            const uint16_t w = remap_special_hud_slot(ps, slot);
            EXPECT_TRUE(w < 3u);
            seen_widget[w] = true;
            EXPECT_EQ(special_hud_portrait_slot(ps, static_cast<int>(w)), static_cast<uint8_t>(slot));
        }
        EXPECT_TRUE(seen_widget[0] && seen_widget[1] && seen_widget[2]);
    }

    // Specific expected AI ally positions (Left=1, Right=2).
    EXPECT_EQ(remap_special_hud_slot(0, 1), 1u);
    EXPECT_EQ(remap_special_hud_slot(0, 2), 2u);
    EXPECT_EQ(remap_special_hud_slot(1, 0), 1u);
    EXPECT_EQ(remap_special_hud_slot(1, 2), 2u);
    EXPECT_EQ(remap_special_hud_slot(2, 0), 1u);
    EXPECT_EQ(remap_special_hud_slot(2, 1), 2u);

    // Out-of-range inputs pass through safely.
    EXPECT_EQ(remap_special_hud_slot(0, 5), 5u);
    EXPECT_EQ(remap_special_hud_slot(-1, 2), 2u);
    EXPECT_EQ(remap_special_hud_slot(3, 1), 1u);
}

void test_select_next_alive_driver() {
    const bool all_alive[3] = {true, true, true};
    EXPECT_EQ(select_next_alive_driver(0, 3, all_alive, true), 1);
    EXPECT_EQ(select_next_alive_driver(2, 3, all_alive, true), 0);
    EXPECT_EQ(select_next_alive_driver(0, 3, all_alive, false), 2);
    EXPECT_EQ(select_next_alive_driver(1, 3, all_alive, false), 0);

    // Skip KO'd slot 1.
    const bool mid_ko[3] = {true, false, true};
    EXPECT_EQ(select_next_alive_driver(0, 3, mid_ko, true), 2);
    EXPECT_EQ(select_next_alive_driver(2, 3, mid_ko, false), 0);

    // Only current driver alive -> -1.
    const bool only_0[3] = {true, false, false};
    EXPECT_EQ(select_next_alive_driver(0, 3, only_0, true), -1);
    EXPECT_EQ(select_next_alive_driver(0, 3, only_0, false), -1);

    // 2-driver party.
    const bool two_alive[3] = {true, true, false};
    EXPECT_EQ(select_next_alive_driver(0, 2, two_alive, true), 1);
    EXPECT_EQ(select_next_alive_driver(1, 2, two_alive, false), 0);

    // Solo party -> -1.
    EXPECT_EQ(select_next_alive_driver(0, 1, all_alive, true), -1);
}

void test_compute_battle_order_pairs() {
    uint16_t d[3] = {}, b[3] = {};
    compute_battle_order_pairs(1, 3, d, b);
    EXPECT_EQ(d[1], 1u); EXPECT_EQ(b[1], 2u);
    EXPECT_EQ(d[2], 3u); EXPECT_EQ(b[2], 4u);
    EXPECT_EQ(d[0], 5u); EXPECT_EQ(b[0], 6u);

    compute_battle_order_pairs(2, 3, d, b);
    EXPECT_EQ(d[2], 1u); EXPECT_EQ(b[2], 2u);
    EXPECT_EQ(d[0], 3u); EXPECT_EQ(b[0], 4u);
    EXPECT_EQ(d[1], 5u); EXPECT_EQ(b[1], 6u);

    uint16_t d2[3] = {9, 9, 9}, b2[3] = {9, 9, 9};
    compute_battle_order_pairs(1, 2, d2, b2);
    EXPECT_EQ(d2[1], 1u); EXPECT_EQ(b2[1], 2u);
    EXPECT_EQ(d2[0], 3u); EXPECT_EQ(b2[0], 4u);
    EXPECT_EQ(d2[2], 9u); EXPECT_EQ(b2[2], 9u);
}

void test_rotate_party_slots() {
    uint8_t slots[3 * kPartySlotBytes];
    for (int i = 0; i < 3; ++i) {
        std::memset(slots + i * kPartySlotBytes, static_cast<int>(0x10 + i), kPartySlotBytes);
    }

    // Rotate left by 1: [0, 1, 2] -> [1, 2, 0].
    rotate_party_slots(slots, 3, 1);
    EXPECT_EQ(slots[0 * kPartySlotBytes], 0x11u);
    EXPECT_EQ(slots[1 * kPartySlotBytes], 0x12u);
    EXPECT_EQ(slots[2 * kPartySlotBytes], 0x10u);
    EXPECT_EQ(slots[2 * kPartySlotBytes + 19], 0x10u);

    // Rotate right by 1 (shift_left = -1): back to [0, 1, 2].
    rotate_party_slots(slots, 3, -1);
    EXPECT_EQ(slots[0 * kPartySlotBytes], 0x10u);
    EXPECT_EQ(slots[1 * kPartySlotBytes], 0x11u);
    EXPECT_EQ(slots[2 * kPartySlotBytes], 0x12u);

    // Normalize field_ctrl_slot = 2 to index 0: [2, 0, 1].
    rotate_party_slots(slots, 3, 2);
    EXPECT_EQ(slots[0 * kPartySlotBytes], 0x12u);
    EXPECT_EQ(slots[1 * kPartySlotBytes], 0x10u);
    EXPECT_EQ(slots[2 * kPartySlotBytes], 0x11u);

    // 2-driver swap leaves slot 2 untouched.
    rotate_party_slots(slots, 2, 1);
    EXPECT_EQ(slots[0 * kPartySlotBytes], 0x10u);
    EXPECT_EQ(slots[1 * kPartySlotBytes], 0x12u);
    EXPECT_EQ(slots[2 * kPartySlotBytes], 0x11u);
}

void test_blade_cycle_standard_driver() {
    // Rex (driver 1) with sparse blades in slots 0 and 2.
    BladeCycleInput in{};
    in.driver_id = 1u;
    in.raw_blades[0] = 1001u;
    in.raw_blades[1] = 0u;
    in.raw_blades[2] = 1005u;
    in.cur_leader_type = kLeaderTypeDriver;
    in.cur_leader_id = 0u;
    in.next = true;

    BladeCyclePlan p = plan_blade_cycle(in);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeBlade);
    EXPECT_EQ(p.next_leader_id, 1001u);
    EXPECT_EQ(p.next_active_blade_idx, 0u);
    EXPECT_TRUE(p.update_active_blade_slot);
    EXPECT_TRUE(!p.dismount_dromarch);

    // Advance from 1001 -> 1005 (slot index 2).
    in.cur_leader_type = kLeaderTypeBlade;
    in.cur_leader_id = 1001u;
    p = plan_blade_cycle(in);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeBlade);
    EXPECT_EQ(p.next_leader_id, 1005u);
    EXPECT_EQ(p.next_active_blade_idx, 2u);

    // Advance from 1005 -> back to Driver.
    in.cur_leader_id = 1005u;
    p = plan_blade_cycle(in);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeDriver);
    EXPECT_EQ(p.next_leader_id, 0u);
    EXPECT_TRUE(!p.update_active_blade_slot);
    EXPECT_TRUE(!p.dismount_dromarch);

    // Backward from Driver -> last equipped blade (1005 at slot 2).
    in.cur_leader_type = kLeaderTypeDriver;
    in.cur_leader_id = 0u;
    in.next = false;
    p = plan_blade_cycle(in);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeBlade);
    EXPECT_EQ(p.next_leader_id, 1005u);
    EXPECT_EQ(p.next_active_blade_idx, 2u);

    // Empty blades or missing driver -> invalid.
    BladeCycleInput empty{};
    empty.driver_id = 1u;
    EXPECT_TRUE(!plan_blade_cycle(empty).valid);
    empty.driver_id = 0u;
    empty.raw_blades[0] = 1001u;
    EXPECT_TRUE(!plan_blade_cycle(empty).valid);
}

void test_leader_safety_repair_to_rex() {
    // Hang path: Pyra (1001) is leader but only Mythra (1002) is equipped: repair, do not cycle.
    LeaderSafetyInput in{};
    in.drivers[0] = kDriverRexId;
    in.drivers[1] = kDriverNiaId;
    in.drivers[2] = 4u;
    in.active_count = 3;
    in.raw_blades[0] = 1002u;  // Mythra
    in.raw_blades[1] = 1031u;
    in.cur_leader_type = kLeaderTypeBlade;
    in.cur_leader_id = 1001u;  // Pyra, not in the equipped list

    LeaderSafetyPlan p = plan_leader_safety_repair(in);
    EXPECT_TRUE(p.needs_repair);
    EXPECT_EQ(p.rex_slot, 0);
    EXPECT_EQ(p.lead_slot, 0);  // story swap: Rex leads as a Driver
    EXPECT_TRUE(!p.keep_blade);
    EXPECT_TRUE(p.reason != nullptr);

    // Pyra led into battle and the player switched to Nia: Nia is in front and the game restores Pyra as leader.
    // Rex (who holds Pyra) comes back to the front and Pyra keeps the lead.
    {
        LeaderSafetyInput b{};
        b.drivers[0] = kDriverNiaId;
        b.drivers[1] = 4u;
        b.drivers[2] = kDriverRexId;
        b.active_count = 3;
        const uint16_t nia[3] = {static_cast<uint16_t>(kBladeDromarchId), 1038u, 1015u};
        const uint16_t tora[3] = {1005u, 0u, 0u};
        const uint16_t rex[3] = {1001u, 1027u, 1028u};
        std::memcpy(b.raw_blades, nia, sizeof(nia));
        std::memcpy(b.slot_blades[0], nia, sizeof(nia));
        std::memcpy(b.slot_blades[1], tora, sizeof(tora));
        std::memcpy(b.slot_blades[2], rex, sizeof(rex));
        b.cur_leader_type = kLeaderTypeBlade;
        b.cur_leader_id = 1001u;
        LeaderSafetyPlan bp = plan_leader_safety_repair(b);
        EXPECT_TRUE(bp.needs_repair);
        EXPECT_TRUE(bp.keep_blade);
        EXPECT_EQ(bp.lead_slot, 2);
        EXPECT_EQ(bp.blade_index, 0u);

        // Rex's third Blade leading: the same, with its index.
        b.cur_leader_id = 1028u;
        bp = plan_leader_safety_repair(b);
        EXPECT_TRUE(bp.keep_blade);
        EXPECT_EQ(bp.lead_slot, 2);
        EXPECT_EQ(bp.blade_index, 2u);

        // A Blade nobody holds (story swap while Nia is in front): Rex leads as a Driver.
        b.cur_leader_id = 1002u;
        bp = plan_leader_safety_repair(b);
        EXPECT_TRUE(bp.needs_repair);
        EXPECT_TRUE(!bp.keep_blade);
        EXPECT_EQ(bp.lead_slot, 2);
    }

    // Mythra leading while Mythra is equipped: separately leadable, no repair.
    in.cur_leader_id = 1002u;
    p = plan_leader_safety_repair(in);
    EXPECT_TRUE(!p.needs_repair);

    // Pyra leading while Pyra is equipped: also fine.
    in.raw_blades[0] = 1001u;
    in.cur_leader_id = 1001u;
    p = plan_leader_safety_repair(in);
    EXPECT_TRUE(!p.needs_repair);

    // Driver leader id not in active party: repair (Rex in slot 2).
    in.cur_leader_type = kLeaderTypeDriver;
    in.cur_leader_id = 99u;
    in.drivers[0] = kDriverNiaId;
    in.drivers[1] = 4u;
    in.drivers[2] = kDriverRexId;
    p = plan_leader_safety_repair(in);
    EXPECT_TRUE(p.needs_repair);
    EXPECT_EQ(p.rex_slot, 2);
    EXPECT_EQ(p.lead_slot, 2);

    // Driver leader_id 0 (slot 0) is always considered in-party.
    in.cur_leader_id = 0u;
    p = plan_leader_safety_repair(in);
    EXPECT_TRUE(!p.needs_repair);
}

void test_sanitize_save_leader() {
    const auto put = [](uint8_t* rec, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        const uint32_t v[4] = {a, b, c, d};
        std::memcpy(rec, v, sizeof(v));
    };
    const auto get = [](const uint8_t* rec, int i) {
        uint32_t v = 0;
        std::memcpy(&v, rec + i * 4, sizeof(v));
        return v;
    };

    // The hung ch.2 save: Mythra (1002) as a Blade leader in both pairs, whole file in one read.
    static uint8_t file[0xe9900];
    std::memset(file, 0, sizeof(file));
    uint8_t* rec = file + kSaveLeaderOffset;
    put(rec, kLeaderTypeBlade, 1002u, kLeaderTypeBlade, 1002u);
    EXPECT_TRUE(sanitize_save_leader(0, file, sizeof(file)));
    EXPECT_EQ(get(rec, 0), kLeaderTypeDriver);
    EXPECT_EQ(get(rec, 1), kDriverRexId);
    EXPECT_EQ(get(rec, 2), kLeaderTypeDriver);
    EXPECT_EQ(get(rec, 3), 0u);

    // A Driver-led save (Nia) is left exactly as it was.
    put(rec, kLeaderTypeDriver, kDriverNiaId, kLeaderTypeDriver, 0u);
    EXPECT_TRUE(!sanitize_save_leader(0, file, sizeof(file)));
    EXPECT_EQ(get(rec, 1), kDriverNiaId);

    // A chunk that starts inside the file and covers the record.
    put(rec, kLeaderTypeBlade, 1001u, kLeaderTypeBlade, 1001u);
    EXPECT_TRUE(sanitize_save_leader(0xe9000u, file + 0xe9000u, sizeof(file) - 0xe9000u));
    EXPECT_EQ(get(rec, 0), kLeaderTypeDriver);

    // Chunks that miss the record or only cover half of it are untouched.
    put(rec, kLeaderTypeBlade, 1001u, kLeaderTypeBlade, 1001u);
    EXPECT_TRUE(!sanitize_save_leader(0, file, kSaveLeaderOffset + 8u));
    EXPECT_TRUE(!sanitize_save_leader(kSaveLeaderOffset + 4u, rec + 4, 64u));
    EXPECT_TRUE(!sanitize_save_leader(0, file, 0x1000u));
    EXPECT_EQ(get(rec, 0), kLeaderTypeBlade);

    // Bytes that are not a leader record (another layout) are never rewritten.
    put(rec, 7u, 1002u, kLeaderTypeBlade, 1002u);
    EXPECT_TRUE(!sanitize_save_leader(0, file, sizeof(file)));
    EXPECT_EQ(get(rec, 0), 7u);
}

void test_stock_restore() {
    LeaderSafetyInput in{};
    in.drivers[0] = kDriverRexId;
    in.drivers[1] = kDriverNiaId;
    in.drivers[2] = 4u;
    in.active_count = 3;

    // Rex already leads as a Driver: nothing to do.
    in.cur_leader_type = kLeaderTypeDriver;
    EXPECT_EQ(stock_lead_slot(in), 0);
    EXPECT_TRUE(!stock_restore_needed(in));

    // A Blade leads: back to Rex.
    in.cur_leader_type = kLeaderTypeBlade;
    in.cur_leader_id = 1001u;
    EXPECT_TRUE(stock_restore_needed(in));

    // Nia leads as a Driver (Rex in slot 2): Rex is put back in the lead.
    in.cur_leader_type = kLeaderTypeDriver;
    in.drivers[0] = kDriverNiaId;
    in.drivers[1] = 4u;
    in.drivers[2] = kDriverRexId;
    EXPECT_EQ(stock_lead_slot(in), 2);
    EXPECT_TRUE(stock_restore_needed(in));

    // Rex taken out by the story: the slot-0 Driver keeps the lead, and only a Blade leader needs a change.
    in.drivers[2] = 5u;
    EXPECT_EQ(stock_lead_slot(in), 0);
    EXPECT_TRUE(!stock_restore_needed(in));
    in.cur_leader_type = kLeaderTypeBlade;
    EXPECT_TRUE(stock_restore_needed(in));
}

void test_switch_toggle_and_save_guard() {
    // on -> off arms the restore; it stays armed while off until cleared; on again drops it.
    EXPECT_TRUE(next_restore_pending(true, false, false));
    EXPECT_TRUE(next_restore_pending(false, false, true));
    EXPECT_TRUE(!next_restore_pending(false, false, false));
    EXPECT_TRUE(!next_restore_pending(false, true, true));
    EXPECT_TRUE(!next_restore_pending(true, true, false));

    // Save filter: with the feature, or while the restore is pending; stock otherwise.
    EXPECT_TRUE(save_guard_active(true, false));
    EXPECT_TRUE(save_guard_active(false, true));
    EXPECT_TRUE(!save_guard_active(false, false));

    // Only the main-game save; Torna's irasavefile.sav and look-alike names are left alone.
    EXPECT_TRUE(is_main_save_path("/bf2savefile.sav"));
    EXPECT_TRUE(!is_main_save_path("/irasavefile.sav"));
    EXPECT_TRUE(!is_main_save_path("/bf2option.sav"));
    EXPECT_TRUE(!is_main_save_path("/old/bf2savefile.sav"));
    EXPECT_TRUE(!is_main_save_path(nullptr));
}

void test_blade_cycle_nia_dromarch() {
    // Nia with ONLY Dromarch -> cannot cycle.
    BladeCycleInput only_dromarch{};
    only_dromarch.driver_id = kDriverNiaId;
    only_dromarch.raw_blades[0] = kBladeDromarchId;
    EXPECT_TRUE(!plan_blade_cycle(only_dromarch).valid);

    // Nia with Dromarch (slot 0) + second blade 1020 (slot 1).
    BladeCycleInput nia{};
    nia.driver_id = kDriverNiaId;
    nia.raw_blades[0] = kBladeDromarchId;
    nia.raw_blades[1] = 1020u;
    nia.cur_active_blade_idx = 0u;  // Dromarch active -> visually Mounted Nia (ring pos 1)
    nia.cur_leader_type = kLeaderTypeDriver;
    nia.cur_leader_id = 0u;
    nia.next = true;

    // Next from Mounted Nia -> Blade 1020 (no duplicate Dromarch step).
    BladeCyclePlan p = plan_blade_cycle(nia);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeBlade);
    EXPECT_EQ(p.next_leader_id, 1020u);
    EXPECT_EQ(p.next_active_blade_idx, 1u);
    EXPECT_TRUE(!p.dismount_dromarch);

    // Next from Blade 1020 -> on-foot Nia (dismounts Dromarch by activating slot 1).
    nia.cur_leader_type = kLeaderTypeBlade;
    nia.cur_leader_id = 1020u;
    p = plan_blade_cycle(nia);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeDriver);
    EXPECT_EQ(p.next_leader_id, 0u);
    EXPECT_EQ(p.next_active_blade_idx, 1u);
    EXPECT_TRUE(p.update_active_blade_slot);
    EXPECT_TRUE(p.dismount_dromarch);

    // Backward from Mounted Nia -> directly to on-foot Nia with dismount.
    nia.cur_leader_type = kLeaderTypeDriver;
    nia.cur_leader_id = 0u;
    nia.cur_active_blade_idx = 0u;
    nia.next = false;
    p = plan_blade_cycle(nia);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.next_leader_type, kLeaderTypeDriver);
    EXPECT_TRUE(p.dismount_dromarch);
    EXPECT_EQ(p.next_active_blade_idx, 1u);
}

void test_poll_leader_chord() {
    constexpr uint64_t kBitA = 1ull << 0;
    constexpr uint64_t kBitB = 1ull << 1;
    constexpr uint64_t kBitX = 1ull << 2;
    constexpr uint64_t kBitY = 1ull << 3;
    constexpr uint64_t kAllFace = kBitA | kBitB | kBitX | kBitY;

    ChordState st{};

    // Not ready: no trigger, no mask.
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, false, true, kFaceEast, kBitA, kAllFace)),
              static_cast<int>(CycleMode::None));
    EXPECT_EQ(st.pad_mask, 0ull);

    // Release face button, then press LB + East while ready -> NextDriver + face masked.
    poll_leader_chord(st, true, true, 0u, 0ull, kAllFace);
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, true, kFaceEast, kBitA, kAllFace)),
              static_cast<int>(CycleMode::NextDriver));
    EXPECT_EQ(st.pad_mask, kBitA);

    // Holding East does not re-trigger, keeps mask active.
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, true, kFaceEast, kBitA, kAllFace)),
              static_cast<int>(CycleMode::None));
    EXPECT_EQ(st.pad_mask, kBitA);

    // Releasing LB while East is still held keeps East masked until East is released.
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, false, kFaceEast, kBitA, kAllFace)),
              static_cast<int>(CycleMode::None));
    EXPECT_EQ(st.pad_mask, kBitA);

    // Releasing East clears mask.
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, false, 0u, 0ull, kAllFace)),
              static_cast<int>(CycleMode::None));
    EXPECT_EQ(st.pad_mask, 0ull);

    // Check remaining 3 chord directions.
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, true, kFaceWest, kBitY, kAllFace)),
              static_cast<int>(CycleMode::PrevDriver));
    poll_leader_chord(st, true, true, 0u, 0ull, kAllFace);
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, true, kFaceSouth, kBitB, kAllFace)),
              static_cast<int>(CycleMode::PrevBlade));
    poll_leader_chord(st, true, true, 0u, 0ull, kAllFace);
    EXPECT_EQ(static_cast<int>(poll_leader_chord(st, true, true, kFaceNorth, kBitX, kAllFace)),
              static_cast<int>(CycleMode::NextBlade));
}

void test_battle_switch_hud_preview() {
    const uint16_t drvs[3] = {1u, 2u, 4u};  // Rex, Nia, Tora (CHR_Dr IDs)
    const bool all_alive[3] = {true, true, true};

    // Active while LB held in battle (not RB, not chain attack, >= 2 Drivers).
    SwitchHudPreview p = compute_battle_switch_hud(true, false, true, true, false, 0, 3, drvs, all_alive);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.west_id, 4u);  // Prev = Tora
    EXPECT_EQ(p.east_id, 2u);  // Next = Nia
    EXPECT_EQ(p.north_id, 0u);
    EXPECT_EQ(p.south_id, 0u);

    // RB held yields to native R-menu.
    EXPECT_TRUE(!compute_battle_switch_hud(true, true, true, true, false, 0, 3, drvs, all_alive).active);
    // Out of battle, not ready, chain attack, or solo party -> inactive.
    EXPECT_TRUE(!compute_battle_switch_hud(true, false, true, false, false, 0, 3, drvs, all_alive).active);
    EXPECT_TRUE(!compute_battle_switch_hud(true, false, false, true, false, 0, 3, drvs, all_alive).active);
    EXPECT_TRUE(!compute_battle_switch_hud(true, false, true, true, true, 0, 3, drvs, all_alive).active);
    EXPECT_TRUE(!compute_battle_switch_hud(true, false, true, true, false, 0, 1, drvs, all_alive).active);

    // KO'd ally is skipped in both East and West previews.
    const bool nia_ko[3] = {true, false, true};
    p = compute_battle_switch_hud(true, false, true, true, false, 0, 3, drvs, nia_ko);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.west_id, 4u);
    EXPECT_EQ(p.east_id, 4u);
}

void test_field_switch_hud_and_portraits() {
    const uint16_t drvs[3] = {1u, 2u, 4u};  // Rex, Nia, Tora
    BladeCycleInput rex_blades{};
    rex_blades.driver_id = 1u;
    rex_blades.raw_blades[0] = 1001u;  // Pyra
    rex_blades.raw_blades[1] = 1027u;  // Kora
    rex_blades.cur_leader_type = kLeaderTypeDriver;

    // Field with Rex leading: W=Tora, E=Nia, N=Pyra, S=Kora.
    SwitchHudPreview p = compute_field_switch_hud(true, false, true, 3, drvs, rex_blades);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.west_id, 4u);
    EXPECT_EQ(p.east_id, 2u);
    EXPECT_EQ(p.north_id, 1001u);
    EXPECT_EQ(p.south_id, 1027u);

    // Field with Pyra currently leading: N=Kora, S=Rex (returns to Driver).
    rex_blades.cur_leader_type = kLeaderTypeBlade;
    rex_blades.cur_leader_id = 1001u;
    p = compute_field_switch_hud(true, false, true, 3, drvs, rex_blades);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.north_id, 1027u);
    EXPECT_EQ(p.south_id, 1u);

    // Solo Driver with Blades still shows N/S Blade diamonds (E/W empty).
    const uint16_t solo[3] = {1u, 0u, 0u};
    p = compute_field_switch_hud(true, false, true, 1, solo, rex_blades);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.west_id, 0u);
    EXPECT_EQ(p.east_id, 0u);
    EXPECT_EQ(p.north_id, 1027u);
    EXPECT_EQ(p.south_id, 1u);

    // Known base-game CHR_Dr Driver face cells (Rex=1, Nia=2, Zeke=3, Tora=4, Vandham=5, Morag=6).
    EXPECT_EQ(driver_face_cell(1u), 8);
    EXPECT_EQ(driver_face_cell(2u), 9);
    EXPECT_EQ(driver_face_cell(3u), 10);
    EXPECT_EQ(driver_face_cell(4u), 11);
    EXPECT_EQ(driver_face_cell(5u), 13);
    EXPECT_EQ(driver_face_cell(6u), 12);
    EXPECT_EQ(driver_face_cell(99u), -1);

    // Blade portraits across face.wilay and mnu_face.wilay.
    const PortraitCellRef pyra = portrait_for_character(1001u);
    EXPECT_EQ(static_cast<int>(pyra.atlas), static_cast<int>(PortraitAtlasKind::FaceWilay));
    EXPECT_EQ(pyra.cell, 0u);
    const PortraitCellRef kora = portrait_for_character(1027u);
    EXPECT_EQ(static_cast<int>(kora.atlas), static_cast<int>(PortraitAtlasKind::FaceWilay));
    EXPECT_EQ(kora.cell, 43u);
    const PortraitCellRef shulk = portrait_for_character(1106u);
    EXPECT_EQ(static_cast<int>(shulk.atlas), static_cast<int>(PortraitAtlasKind::MenuFaceWilay));
    EXPECT_EQ(shulk.cell, 51u);
    EXPECT_EQ(static_cast<int>(portrait_for_character(0u).atlas), static_cast<int>(PortraitAtlasKind::None));
}

}  // namespace

namespace {
LeaderSafetyInput party_rex_nia_tora(uint32_t front) {
    // Rex holds Pyra/Poppi/Roc, Nia holds Dromarch/.., Tora holds Poppi-like 1005. `front` is the Driver in slot 0.
    const uint32_t order[3][3] = {{kDriverRexId, kDriverNiaId, 4u}, {kDriverNiaId, 4u, kDriverRexId}, {4u, kDriverRexId, kDriverNiaId}};
    const int row = front == kDriverRexId ? 0 : (front == kDriverNiaId ? 1 : 2);
    LeaderSafetyInput in{};
    in.active_count = 3;
    for (int i = 0; i < 3; ++i) {
        in.drivers[i] = order[row][i];
        const uint16_t rex[3] = {1001u, 1027u, 1028u}, nia[3] = {static_cast<uint16_t>(kBladeDromarchId), 1038u, 1015u},
                       tora[3] = {1005u, 0u, 0u};
        const uint16_t* b = in.drivers[i] == kDriverRexId ? rex : (in.drivers[i] == kDriverNiaId ? nia : tora);
        std::memcpy(in.slot_blades[i], b, sizeof(in.slot_blades[i]));
    }
    std::memcpy(in.raw_blades, in.slot_blades[0], sizeof(in.raw_blades));
    return in;
}
}  // namespace

void test_after_battle_restores_who_started_it() {
    // Rex leads (as a Driver) into battle, the player switches to Tora: Rex leads again.
    LeaderSafetyInput field = party_rex_nia_tora(kDriverRexId);
    field.cur_leader_type = kLeaderTypeDriver;
    field.cur_leader_id = 0u;
    PreBattleLeader pre = snapshot_leader(field);
    EXPECT_TRUE(pre.valid);
    EXPECT_EQ(pre.id, kDriverRexId);
    LeaderSafetyInput after = party_rex_nia_tora(4u);
    after.cur_leader_type = kLeaderTypeDriver;
    after.cur_leader_id = 0u;
    AfterBattlePlan a = plan_after_battle(pre, after);
    EXPECT_TRUE(a.act);
    EXPECT_EQ(a.front_slot, 1);   // Rex is slot 1 in [Tora, Rex, Nia]
    EXPECT_EQ(a.leader_type, kLeaderTypeDriver);
    EXPECT_EQ(a.leader_id, 0u);
    EXPECT_TRUE(!a.set_blade_index);

    // No switch during the battle: nothing to do.
    a = plan_after_battle(pre, field);
    EXPECT_TRUE(!a.act);

    // Pyra leads into battle, the player switches to Nia: Rex back in front, Pyra leads, engaged as Rex's Blade 0.
    field.cur_leader_type = kLeaderTypeBlade;
    field.cur_leader_id = 1001u;
    pre = snapshot_leader(field);
    after = party_rex_nia_tora(kDriverNiaId);
    after.cur_leader_type = kLeaderTypeBlade;
    after.cur_leader_id = 1001u;
    a = plan_after_battle(pre, after);
    EXPECT_TRUE(a.act);
    EXPECT_EQ(a.front_slot, 2);   // Rex is slot 2 in [Nia, Tora, Rex]
    EXPECT_EQ(a.leader_type, kLeaderTypeBlade);
    EXPECT_EQ(a.leader_id, 1001u);
    EXPECT_TRUE(a.set_blade_index);
    EXPECT_EQ(a.blade_index, 0u);

    // Rex's third Blade led in: the same, with its index, even when the game put a Driver in the lead.
    field.cur_leader_id = 1028u;
    pre = snapshot_leader(field);
    after.cur_leader_type = kLeaderTypeDriver;
    after.cur_leader_id = 0u;
    a = plan_after_battle(pre, after);
    EXPECT_TRUE(a.act);
    EXPECT_EQ(a.front_slot, 2);
    EXPECT_EQ(a.leader_id, 1028u);
    EXPECT_EQ(a.blade_index, 2u);

    // Pyra already leading with Rex in front: nothing to do.
    field.cur_leader_id = 1001u;
    pre = snapshot_leader(field);
    a = plan_after_battle(pre, field);
    EXPECT_TRUE(!a.act);

    // The story changed the party during the battle: leave it alone.
    LeaderSafetyInput changed = party_rex_nia_tora(kDriverNiaId);
    changed.drivers[1] = 5u;
    changed.cur_leader_type = kLeaderTypeDriver;
    a = plan_after_battle(pre, changed);
    EXPECT_TRUE(!a.act);

    // The leading Blade is no longer held by anyone (story swap): left to the orphan guard.
    after = party_rex_nia_tora(kDriverNiaId);
    after.slot_blades[2][0] = 1002u;
    a = plan_after_battle(pre, after);
    EXPECT_TRUE(!a.act);

    // No snapshot (just changed the lead, or the menu was open): nothing.
    a = plan_after_battle(PreBattleLeader{}, after);
    EXPECT_TRUE(!a.act);
}

int main() {
    test_special_hud_bijection();
    test_select_next_alive_driver();
    test_compute_battle_order_pairs();
    test_rotate_party_slots();
    test_blade_cycle_standard_driver();
    test_leader_safety_repair_to_rex();
    test_sanitize_save_leader();
    test_stock_restore();
    test_switch_toggle_and_save_guard();
    test_blade_cycle_nia_dromarch();
    test_poll_leader_chord();
    test_battle_switch_hud_preview();
    test_field_switch_hud_and_portraits();
    test_after_battle_restores_who_started_it();

    if (g_failures != 0) {
        std::fprintf(stderr, "party_logic tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("party_logic tests: all passed\n");
    return 0;
}
