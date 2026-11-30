// SPDX-License-Identifier: GPL-3.0-or-later
// Pure, runtime-independent party-switching and battle-HUD remapping logic for XC2 (3.0.1).
// Kept header-only with zero runtime/OS dependencies so both xc2_party_switch.cpp and host unit tests compile it directly.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xc2::party {

enum class CycleMode : int {
    None = 0,
    NextDriver = 1,
    NextBlade = 2,
    PrevDriver = 3,
    PrevBlade = 4,
};

constexpr uint8_t kFaceSouth = 0x1u;  // Xbox A / Switch B
constexpr uint8_t kFaceEast  = 0x2u;  // Xbox B / Switch A
constexpr uint8_t kFaceWest  = 0x4u;  // Xbox X / Switch Y
constexpr uint8_t kFaceNorth = 0x8u;  // Xbox Y / Switch X

constexpr uint32_t kDriverNiaId = 2u;
constexpr uint16_t kBladeDromarchId = 1004u;
constexpr uint32_t kLeaderTypeDriver = 3u;
constexpr uint32_t kLeaderTypeBlade = 4u;
constexpr size_t kPartySlotBytes = 20u;

struct ChordState {
    uint8_t face_prev = 0;
    uint64_t pad_mask = 0;
};

// Polls LB + physical face-button chords and maintains the face-button suppression mask.
// While LB is held and `ready` is true, pressed face buttons are masked from reaching the game until released.
inline CycleMode poll_leader_chord(ChordState& state,
                                   bool ready,
                                   bool lb_held,
                                   uint8_t phys_face,
                                   uint64_t pad_buttons,
                                   uint64_t face_btn_mask) {
    CycleMode triggered = CycleMode::None;
    if (ready && lb_held) {
        state.pad_mask |= (pad_buttons & face_btn_mask);
        const uint8_t fresh = static_cast<uint8_t>(phys_face & ~state.face_prev);
        if (fresh & kFaceWest)       triggered = CycleMode::PrevDriver;
        else if (fresh & kFaceEast)  triggered = CycleMode::NextDriver;
        else if (fresh & kFaceSouth) triggered = CycleMode::PrevBlade;
        else if (fresh & kFaceNorth) triggered = CycleMode::NextBlade;
    }
    state.pad_mask &= pad_buttons;
    state.face_prev = phys_face;
    return triggered;
}

// Maps a battle party_slot (0..2) to its UI window 0x3e Special widget slot:
//   0 = Bottom (East face / A, active player), 1 = Left (ZL), 2 = Right (ZR).
inline uint16_t remap_special_hud_slot(int player_slot, uint16_t party_slot) {
    if (player_slot < 0 || player_slot >= 3 || party_slot >= 3u) return party_slot;
    static constexpr uint8_t kMap[3][3] = {
        { 0, 1, 2 },  // player_slot 0 -> slot0=Bottom(0), slot1=Left(1),   slot2=Right(2)
        { 1, 0, 2 },  // player_slot 1 -> slot0=Left(1),   slot1=Bottom(0), slot2=Right(2)
        { 1, 2, 0 },  // player_slot 2 -> slot0=Left(1),   slot1=Right(2),  slot2=Bottom(0)
    };
    return kMap[player_slot][party_slot];
}

// Inverse of remap_special_hud_slot: returns which party_slot (0..2) belongs to widget_idx
// (0 = IMG_combo_req2_face@01 / Bottom, 1 = @02 / Left, 2 = @03 / Right).
inline uint8_t special_hud_portrait_slot(int player_slot, int widget_idx) {
    if (player_slot < 0 || player_slot >= 3 || widget_idx < 0 || widget_idx >= 3) {
        return static_cast<uint8_t>(widget_idx >= 0 ? widget_idx : 0);
    }
    static constexpr uint8_t kWidgetToParty[3][3] = {
        { 0, 1, 2 },  // ps=0 -> @01=slot0, @02=slot1, @03=slot2
        { 1, 0, 2 },  // ps=1 -> @01=slot1, @02=slot0, @03=slot2
        { 2, 0, 1 },  // ps=2 -> @01=slot2, @02=slot0, @03=slot1
    };
    return kWidgetToParty[player_slot][widget_idx];
}

// Selects the next or previous alive active Driver slot (0..active_count-1), or -1 if none exists.
inline int select_next_alive_driver(int cur_slot, int active_count, const bool alive[3], bool next) {
    if (active_count < 2 || active_count > 3) return -1;
    if (cur_slot < 0 || cur_slot >= active_count) cur_slot = 0;
    const int dir = next ? 1 : (active_count - 1);
    for (int step = 1; step < active_count; ++step) {
        const int cand = (cur_slot + step * dir) % active_count;
        if (alive[cand]) return cand;
    }
    return -1;
}

// Computes save_data driver/blade controlOrder pairs (+2, +4) so `next_slot` gets (1, 2),
// and the remaining active slots get (3, 4) and (5, 6) in circular order.
inline void compute_battle_order_pairs(int next_slot,
                                       int active_count,
                                       uint16_t out_driver_ord[3],
                                       uint16_t out_blade_ord[3]) {
    if (active_count < 1 || active_count > 3) return;
    if (next_slot < 0 || next_slot >= active_count) next_slot = 0;
    for (int step = 0; step < active_count; ++step) {
        const int s = (next_slot + step) % active_count;
        out_driver_ord[s] = static_cast<uint16_t>(step * 2 + 1);
        out_blade_ord[s] = static_cast<uint16_t>(step * 2 + 2);
    }
}

// Rotates `active_count` contiguous 20-byte PartyChangeRequest slots left by `shift_left`
// (negative values rotate right).
inline void rotate_party_slots(uint8_t* slots, int active_count, int shift_left) {
    if (!slots || active_count < 2 || active_count > 3) return;
    const int k = ((shift_left % active_count) + active_count) % active_count;
    if (k == 0) return;
    uint8_t tmp[3 * kPartySlotBytes];
    for (int i = 0; i < active_count; ++i) {
        const int src = (i + k) % active_count;
        std::memcpy(tmp + i * kPartySlotBytes, slots + src * kPartySlotBytes, kPartySlotBytes);
    }
    std::memcpy(slots, tmp, static_cast<size_t>(active_count) * kPartySlotBytes);
}

struct BladeCycleInput {
    uint32_t driver_id = 0;
    uint16_t raw_blades[3] = {0, 0, 0};
    uint32_t cur_active_blade_idx = 0;
    uint32_t cur_leader_type = kLeaderTypeDriver;
    uint32_t cur_leader_id = 0;
    bool next = true;
};

struct BladeCyclePlan {
    bool valid = false;
    uint32_t next_leader_type = kLeaderTypeDriver;
    uint32_t next_leader_id = 0;
    uint32_t next_active_blade_idx = 0;
    bool update_active_blade_slot = false;
    bool dismount_dromarch = false;
};

// Plans the next field Blade-leader cycle step on the ring:
//   0 = Driver (on-foot Nia when Nia has Dromarch + another Blade),
//   1..num_blades = equipped Blades in slot order (with Dromarch deduplicated against Mounted Nia).
inline BladeCyclePlan plan_blade_cycle(const BladeCycleInput& in) {
    BladeCyclePlan plan{};
    if (in.driver_id == 0u) return plan;

    uint32_t eq_blades[3] = {};
    uint32_t eq_slot_idx[3] = {};
    int num_blades = 0;
    int dromarch_ring_pos = -1;
    int non_dromarch_slot_idx = -1;

    for (int i = 0; i < 3; ++i) {
        if (in.raw_blades[i] == 0u) continue;
        eq_blades[num_blades] = in.raw_blades[i];
        eq_slot_idx[num_blades] = static_cast<uint32_t>(i);
        if (in.driver_id == kDriverNiaId) {
            if (in.raw_blades[i] == kBladeDromarchId) dromarch_ring_pos = num_blades + 1;
            else if (non_dromarch_slot_idx < 0) non_dromarch_slot_idx = i;
        }
        ++num_blades;
    }

    // If Nia only has Dromarch equipped, she can only appear mounted on Dromarch.
    if (num_blades == 0 ||
        (in.driver_id == kDriverNiaId && dromarch_ring_pos >= 0 && non_dromarch_slot_idx < 0)) {
        return plan;
    }

    int cur_pos = 0;
    if (in.cur_leader_type == kLeaderTypeBlade) {
        for (int i = 0; i < num_blades; ++i) {
            if (eq_blades[i] == in.cur_leader_id) {
                cur_pos = i + 1;
                break;
            }
        }
    } else if (in.driver_id == kDriverNiaId && dromarch_ring_pos >= 0 &&
               in.cur_active_blade_idx < 3u && in.raw_blades[in.cur_active_blade_idx] == kBladeDromarchId) {
        // Nia leading as Driver with Dromarch active is visually Mounted Nia (same as Dromarch's ring entry).
        cur_pos = dromarch_ring_pos;
    }

    const int ring_len = num_blades + 1;
    const int next_pos = in.next ? ((cur_pos + 1) % ring_len) : ((cur_pos + ring_len - 1) % ring_len);

    plan.valid = true;
    if (next_pos > 0) {
        plan.next_leader_type = kLeaderTypeBlade;
        plan.next_leader_id = eq_blades[next_pos - 1];
        plan.next_active_blade_idx = eq_slot_idx[next_pos - 1];
        plan.update_active_blade_slot = true;
    } else {
        plan.next_leader_type = kLeaderTypeDriver;
        plan.next_leader_id = 0u;
        if (in.driver_id == kDriverNiaId && dromarch_ring_pos >= 0 && non_dromarch_slot_idx >= 0) {
            plan.next_active_blade_idx = static_cast<uint32_t>(non_dromarch_slot_idx);
            plan.update_active_blade_slot = true;
            plan.dismount_dromarch = true;
        }
    }
    return plan;
}

}  // namespace xc2::party
