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

constexpr uint32_t kDriverRexId = 1u;
constexpr uint32_t kDriverNiaId = 2u;
constexpr uint16_t kBladePyraId = 1001u;
constexpr uint16_t kBladeMythraId = 1002u;
constexpr uint16_t kBladeDromarchId = 1004u;
constexpr uint32_t kMythraBladeSlot = 3u;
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
    bool mythra_active = false;
};

struct BladeCyclePlan {
    bool valid = false;
    uint32_t next_leader_type = kLeaderTypeDriver;
    uint32_t next_leader_id = 0;
    uint32_t next_active_blade_idx = 0;
    bool update_active_blade_slot = false;
    bool dismount_dromarch = false;
};

// Input for the orphan-leader safety gate (field PartyChange path).
struct LeaderSafetyInput {
    uint32_t drivers[3] = {};
    int active_count = 0;
    uint16_t raw_blades[3] = {0, 0, 0};   // the slot-0 Driver's Blades
    uint16_t slot_blades[3][3] = {};      // every slot's Blades (slot_blades[0] == raw_blades)
    uint32_t cur_leader_type = kLeaderTypeDriver;
    uint32_t cur_leader_id = 0;
    bool mythra_active = false;
};

struct LeaderSafetyPlan {
    bool needs_repair = false;
    int rex_slot = -1;             // index of Rex in drivers[], or -1 if absent
    int lead_slot = 0;             // party slot whose Driver goes to the front
    bool keep_blade = false;       // the same Blade keeps the lead (its Driver goes to the front)
    uint32_t blade_index = 0;      // that Blade's index in its Driver's list
    const char* reason = nullptr;  // stable literal for logs
};

inline bool blade_equipped(const uint16_t blades[3], uint32_t blade_id) {
    if (blade_id == 0u) return false;
    for (int i = 0; i < 3; ++i) {
        if (static_cast<uint32_t>(blades[i]) == blade_id) return true;
    }
    return false;
}

inline int find_driver_slot(const uint32_t drivers[3], int active_count, uint32_t driver_id) {
    if (driver_id == 0u || active_count <= 0) return -1;
    for (int i = 0; i < active_count && i < 3; ++i) {
        if (drivers[i] == driver_id) return i;
    }
    return -1;
}

inline uint32_t blade_slot_index_for_driver(uint32_t driver_id, uint16_t blade_id, int b, bool mythra_active) {
    if (driver_id == kDriverRexId && blade_id == kBladeMythraId && mythra_active) {
        return kMythraBladeSlot;
    }
    return static_cast<uint32_t>(b);
}

// If the current leader Blade/Driver is not actually in the active party, repair by falling back to Rex.
// Pyra and Mythra stay separately leadable when their CHR id is present in the equipped Blade list.
inline LeaderSafetyPlan plan_leader_safety_repair(const LeaderSafetyInput& in) {
    LeaderSafetyPlan out{};
    out.rex_slot = find_driver_slot(in.drivers, in.active_count, kDriverRexId);

    if (in.cur_leader_type == kLeaderTypeBlade) {
        if (in.cur_leader_id != 0u && !blade_equipped(in.raw_blades, in.cur_leader_id)) {
            out.needs_repair = true;
            // After a battle switch the leading Blade's Driver is no longer in front: bring that Driver back, same Blade leads.
            for (int s = 1; s < in.active_count && s < 3; ++s) {
                for (int b = 0; b < 3; ++b) {
                    if (static_cast<uint32_t>(in.slot_blades[s][b]) == in.cur_leader_id) {
                        out.reason = "leading blade's driver not in front";
                        out.lead_slot = s;
                        out.keep_blade = true;
                        out.blade_index = blade_slot_index_for_driver(in.drivers[s], in.slot_blades[s][b], b, in.mythra_active);
                        return out;
                    }
                }
            }
            // No Driver holds it (the story swapped it out): Rex leads as a Driver.
            out.reason = "leading blade not in the party";
            out.lead_slot = out.rex_slot >= 0 ? out.rex_slot : 0;
        }
    } else if (in.cur_leader_type == kLeaderTypeDriver) {
        // Driver leader_id 0 means "whoever is in party slot 0" after fill/normalize, which is always in the party.
        if (in.cur_leader_id != 0u &&
            find_driver_slot(in.drivers, in.active_count, in.cur_leader_id) < 0) {
            out.needs_repair = true;
            out.reason = "leading driver not in active party";
            out.lead_slot = out.rex_slot >= 0 ? out.rex_slot : 0;
        }
    }
    return out;
}

// Who led in the field before a battle, so the same character leads again after it.
struct PreBattleLeader {
    bool valid = false;
    uint32_t type = kLeaderTypeDriver;
    uint32_t id = 0;  // the leading Driver's or Blade's character id
    uint32_t drivers[3] = {};
    int active_count = 0;
};

inline PreBattleLeader snapshot_leader(const LeaderSafetyInput& in) {
    PreBattleLeader p;
    p.type = in.cur_leader_type;
    p.id = (in.cur_leader_type == kLeaderTypeDriver && in.cur_leader_id == 0u) ? in.drivers[0] : in.cur_leader_id;
    p.active_count = in.active_count;
    for (int i = 0; i < 3; ++i) p.drivers[i] = in.drivers[i];
    p.valid = in.active_count > 0 && p.id != 0u && (p.type == kLeaderTypeDriver || p.type == kLeaderTypeBlade);
    return p;
}

// The same Drivers as before the battle, in any order: a battle switch reorders them, a story battle may change them.
inline bool same_drivers(const PreBattleLeader& pre, const LeaderSafetyInput& now) {
    if (pre.active_count != now.active_count) return false;
    for (int i = 0; i < pre.active_count && i < 3; ++i)
        if (find_driver_slot(now.drivers, now.active_count, pre.drivers[i]) < 0) return false;
    return true;
}

struct AfterBattlePlan {
    bool act = false;
    int front_slot = 0;                       // party slot to bring to the front
    uint32_t leader_type = kLeaderTypeDriver;
    uint32_t leader_id = 0;                   // 0 for a Driver: whoever is in front
    bool set_blade_index = false;
    uint32_t blade_index = 0;                 // the leading Blade's index in its Driver's list
};

// After a battle, the character who led into it leads again, whoever the player switched to during it. Nothing when the party
// changed, or when the leading Blade is no longer held by anyone (the orphan guard handles that).
inline AfterBattlePlan plan_after_battle(const PreBattleLeader& pre, const LeaderSafetyInput& now) {
    AfterBattlePlan out{};
    if (!pre.valid || !same_drivers(pre, now)) return out;
    if (pre.type == kLeaderTypeDriver) {
        const int s = find_driver_slot(now.drivers, now.active_count, pre.id);
        if (s < 0) return out;
        const bool leads = s == 0 && now.cur_leader_type == kLeaderTypeDriver &&
                           (now.cur_leader_id == 0u || now.cur_leader_id == pre.id);
        if (leads) return out;
        out.act = true;
        out.front_slot = s;
        return out;
    }
    for (int s = 0; s < now.active_count && s < 3; ++s) {
        for (int b = 0; b < 3; ++b) {
            if (static_cast<uint32_t>(now.slot_blades[s][b]) != pre.id) continue;
            if (s == 0 && now.cur_leader_type == kLeaderTypeBlade && now.cur_leader_id == pre.id) return out;
            out.act = true;
            out.front_slot = s;
            out.leader_type = kLeaderTypeBlade;
            out.leader_id = pre.id;
            out.set_blade_index = true;
            out.blade_index = blade_slot_index_for_driver(now.drivers[s], now.slot_blades[s][b], b, now.mythra_active);
            return out;
        }
    }
    return out;
}

// The party slot whose Driver a repair or a restore hands the lead to: Rex's, or slot 0 when the story has taken Rex out.
inline int stock_lead_slot(const LeaderSafetyInput& in) {
    const int rex = find_driver_slot(in.drivers, in.active_count, kDriverRexId);
    return rex >= 0 ? rex : 0;
}

// Turning party_switch off puts Rex (or the slot-0 Driver) back in the lead as a Driver. True when that takes a PartyChange.
inline bool stock_restore_needed(const LeaderSafetyInput& in) {
    return in.cur_leader_type != kLeaderTypeDriver || stock_lead_slot(in) != 0;
}

// In base XC2 (non-Torna), a Blade field leader (type 4) cannot draw a weapon into combat cleanly: the engine's
// battle-start check (f_71003080f0 / f_710031bdd0) leaves PartyManager's leader_type at 4, sets BtlObj flag bit 28,
// aborts the attack, drops aggro, and leaves the Driver uncontrollable until a PartyChange restores type 3 (#301).
// Hand the lead back to the slot-0 Driver immediately when battle stance (weapon drawn) starts outside battle.
inline bool should_handoff_blade_on_weapon_draw(bool is_ira,
                                                bool in_battle,
                                                bool weapon_drawn,
                                                uint32_t cur_leader_type) {
    return !is_ira && !in_battle && weapon_drawn && cur_leader_type == kLeaderTypeBlade;
}

// One GameApplet tick of the party_switch toggle: switching it off leaves a restore pending until stock state is back,
// and switching it on again drops the pending restore.
inline bool next_restore_pending(bool was_enabled, bool enabled, bool pending) {
    if (enabled) return false;
    return pending || was_enabled;
}

// The save filter runs with the feature, and after switching it off until the restore has put Rex back in the lead,
// so a save made in between cannot store a Blade. Otherwise save I/O is stock.
inline bool save_guard_active(bool enabled, bool restore_pending) {
    return enabled || restore_pending;
}

inline bool is_main_save_path(const char* path) {
    return path && std::strcmp(path, "/bf2savefile.sav") == 0;
}

// bf2savefile.sav (3.0.1) keeps the field leader as two {type, id} u32 pairs at this offset: {type, character id} then
// {type, party slot}. The story swaps Pyra and Mythra around the ch.2 boss; a save whose leading Blade has left the party
// reloads into a scene that never finishes. The file alone does not say which Blades a Driver holds, so any Blade leader is
// stored as Rex leading as a Driver ({3, 1}, {3, 0}), the same state a fresh Driver-led save has.
constexpr uint64_t kSaveLeaderOffset = 0xe98d0u;
constexpr uint64_t kSaveLeaderBytes = 16u;

// `data` holds `size` bytes of the save file starting at `file_offset`. Returns true when it rewrote the leader.
// Leaves the chunk alone unless the whole 16-byte record is inside it and both types look like leader types.
inline bool sanitize_save_leader(uint64_t file_offset, uint8_t* data, uint64_t size) {
    if (!data || file_offset > kSaveLeaderOffset) return false;
    const uint64_t rel = kSaveLeaderOffset - file_offset;
    if (size < rel + kSaveLeaderBytes) return false;
    uint8_t* rec = data + rel;
    uint32_t v[4];
    std::memcpy(v, rec, sizeof(v));
    const auto is_leader_type = [](uint32_t t) { return t == kLeaderTypeDriver || t == kLeaderTypeBlade; };
    if (!is_leader_type(v[0]) || !is_leader_type(v[2])) return false;
    if (v[0] != kLeaderTypeBlade && v[2] != kLeaderTypeBlade) return false;
    const uint32_t fixed[4] = {kLeaderTypeDriver, kDriverRexId, kLeaderTypeDriver, 0u};
    std::memcpy(rec, fixed, sizeof(fixed));
    return true;
}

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
        if (in.driver_id == kDriverRexId && in.raw_blades[i] == kBladePyraId && in.mythra_active) {
            eq_blades[num_blades] = kBladeMythraId;
            eq_slot_idx[num_blades] = kMythraBladeSlot;
        } else {
            eq_blades[num_blades] = in.raw_blades[i];
            eq_slot_idx[num_blades] = static_cast<uint32_t>(i);
        }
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

struct SwitchHudPreview {
    bool active = false;
    uint16_t west_id = 0;   // LB+West  (prev Driver CHR_Dr ID, 0 if none)
    uint16_t east_id = 0;   // LB+East  (next Driver CHR_Dr ID, 0 if none)
    uint16_t north_id = 0;  // LB+North (next Blade CHR_Bl ID or Driver CHR_Dr ID, field only)
    uint16_t south_id = 0;  // LB+South (prev Blade CHR_Bl ID or Driver CHR_Dr ID, field only)
};

// Computes the battle LB-hold Driver-switch diamond preview (E/W = next/prev alive Driver, N/S = empty).
inline SwitchHudPreview compute_battle_switch_hud(bool lb_held,
                                                  bool rb_held,
                                                  bool ready,
                                                  bool in_battle,
                                                  bool chain_or_special,
                                                  int cur_slot,
                                                  int active_count,
                                                  const uint16_t drv_id[3],
                                                  const bool alive[3]) {
    SwitchHudPreview out{};
    if (!lb_held || rb_held || !ready || !in_battle || chain_or_special || active_count < 2) {
        return out;
    }
    out.active = true;
    const int prev_slot = select_next_alive_driver(cur_slot, active_count, alive, false);
    const int next_slot = select_next_alive_driver(cur_slot, active_count, alive, true);
    if (prev_slot >= 0) out.west_id = drv_id[prev_slot];
    if (next_slot >= 0) out.east_id = drv_id[next_slot];
    return out;
}

// Computes the field LB-hold 4-diamond preview:
//   W/E = prev/next active Driver (after normalizing current controlled Driver to slot 0)
//   N/S = next/prev Blade (or Driver on return) in slot 0's Blade cycle ring.
inline SwitchHudPreview compute_field_switch_hud(bool lb_held,
                                                 bool rb_held,
                                                 bool ready,
                                                 int active_count,
                                                 const uint16_t drv_id[3],
                                                 const BladeCycleInput& blade_in) {
    SwitchHudPreview out{};
    if (!lb_held || rb_held || !ready) return out;
    if (active_count >= 2 && active_count <= 3) {
        out.west_id = drv_id[active_count - 1];
        out.east_id = drv_id[1];
    }
    BladeCycleInput next_in = blade_in;
    next_in.next = true;
    const BladeCyclePlan next_p = plan_blade_cycle(next_in);
    if (next_p.valid) {
        out.north_id = static_cast<uint16_t>(
            next_p.next_leader_type == kLeaderTypeBlade ? next_p.next_leader_id : blade_in.driver_id);
    }
    BladeCycleInput prev_in = blade_in;
    prev_in.next = false;
    const BladeCyclePlan prev_p = plan_blade_cycle(prev_in);
    if (prev_p.valid) {
        out.south_id = static_cast<uint16_t>(
            prev_p.next_leader_type == kLeaderTypeBlade ? prev_p.next_leader_id : blade_in.driver_id);
    }
    out.active = (out.west_id != 0u || out.east_id != 0u || out.north_id != 0u || out.south_id != 0u);
    return out;
}

enum class PortraitAtlasKind : uint8_t {
    None = 0,
    FaceWilay = 1,       // /menu/image/face.wilay (8x26, 256x256 BC3)
    MenuFaceWilay = 2,   // /menu/image/mnu_face.wilay (8x12, 192x192 BC7, native diamond)
    TornaFaceWilay = 3,  // /menu/image/dlc3_btl_face.wilay (8x2, 256x256 BC3, Torna CHR_Dr 17..25)
};

struct PortraitCellRef {
    PortraitAtlasKind atlas = PortraitAtlasKind::None;
    uint8_t cell = 0;
};

// Maps a base-game XC2 CHR_Dr row ID to its 256x256 cell index in /menu/image/face.wilay (8x26 atlas).
// Verified against common.bdat CHR_Dr (note: CHR_Dr IDs differ from VoiceIDs for Zeke/Tora/Vandham/Morag).
inline int driver_face_cell(uint16_t driver_id) {
    switch (driver_id) {
        case 1:
        case 11: return 8;   // Rex
        case 2:  return 9;   // Nia
        case 3:
        case 10: return 10;  // Zeke
        case 4:  return 11;  // Tora
        case 5:  return 13;  // Vandham
        case 6:  return 12;  // Morag
        case 7:
        case 9:
        case 12: return 14;  // Jin
        case 8:  return 15;  // Malos
        default: return -1;
    }
}

// Maps any XC2 CHR_Dr (1..12, 17..25) or CHR_Bl (1001..1132) character ID to its portrait atlas + cell.
inline PortraitCellRef portrait_for_character(uint16_t char_id) {
    if (char_id >= 17u && char_id <= 25u) {
        return {PortraitAtlasKind::TornaFaceWilay, static_cast<uint8_t>(char_id - 17u)};
    }
    if (char_id >= 1124u && char_id <= 1132u) {
        return {PortraitAtlasKind::TornaFaceWilay, static_cast<uint8_t>(char_id - 1124u)};
    }
    if (const int dc = driver_face_cell(char_id); dc >= 0) {
        return {PortraitAtlasKind::FaceWilay, static_cast<uint8_t>(dc)};
    }
    // Base-game Story, Rare, and Torna organization Blades in /menu/image/face.wilay.
    switch (char_id) {
        case 1001: case 1075: return {PortraitAtlasKind::FaceWilay, 0};   // Pyra
        case 1002:            return {PortraitAtlasKind::FaceWilay, 1};   // Mythra
        case 1003: case 1074: return {PortraitAtlasKind::FaceWilay, 2};   // Pneuma
        case 1004:            return {PortraitAtlasKind::FaceWilay, 4};   // Dromarch
        case 1005:            return {PortraitAtlasKind::FaceWilay, 5};   // Poppi alpha
        case 1006:            return {PortraitAtlasKind::FaceWilay, 6};   // Poppi QT
        case 1007:            return {PortraitAtlasKind::FaceWilay, 7};   // Poppi QTpi
        case 1008:            return {PortraitAtlasKind::FaceWilay, 26};  // Roc
        case 1009: case 1103: return {PortraitAtlasKind::FaceWilay, 25};  // Brighid
        case 1010: case 1076: return {PortraitAtlasKind::FaceWilay, 24};  // Pandoria
        case 1011:            return {PortraitAtlasKind::FaceWilay, 3};   // Nia (Blade)
        case 1014:            return {PortraitAtlasKind::FaceWilay, 27};  // Aegaeon
        case 1015:            return {PortraitAtlasKind::FaceWilay, 16};  // Godfrey
        case 1017:            return {PortraitAtlasKind::FaceWilay, 18};  // Perceval
        case 1020:            return {PortraitAtlasKind::FaceWilay, 21};  // Gorg
        case 1021:            return {PortraitAtlasKind::FaceWilay, 22};  // Boreas
        case 1022: case 1050: return {PortraitAtlasKind::FaceWilay, 39};  // Dagas
        case 1023:            return {PortraitAtlasKind::FaceWilay, 23};  // Kasandra
        case 1024:            return {PortraitAtlasKind::FaceWilay, 40};  // Praxis
        case 1025:            return {PortraitAtlasKind::FaceWilay, 41};  // Theory
        case 1026:            return {PortraitAtlasKind::FaceWilay, 42};  // Perun
        case 1027:            return {PortraitAtlasKind::FaceWilay, 43};  // Kora
        case 1028:            return {PortraitAtlasKind::FaceWilay, 44};  // Azami
        case 1029:            return {PortraitAtlasKind::FaceWilay, 45};  // Ursula
        case 1030:            return {PortraitAtlasKind::FaceWilay, 46};  // Newt
        case 1031:            return {PortraitAtlasKind::FaceWilay, 47};  // Nim
        case 1032:            return {PortraitAtlasKind::FaceWilay, 32};  // Sheba
        case 1033:            return {PortraitAtlasKind::FaceWilay, 33};  // Vess
        case 1034:            return {PortraitAtlasKind::FaceWilay, 34};  // Adenine
        case 1035:            return {PortraitAtlasKind::FaceWilay, 35};  // Electra
        case 1036:            return {PortraitAtlasKind::FaceWilay, 36};  // Zenobia
        case 1037:            return {PortraitAtlasKind::FaceWilay, 37};  // Finch
        case 1038:            return {PortraitAtlasKind::FaceWilay, 20};  // Floren
        case 1039:            return {PortraitAtlasKind::FaceWilay, 56};  // KOS-MOS
        case 1042: case 1049: case 1077: return {PortraitAtlasKind::FaceWilay, 28};  // Sever
        case 1043:            return {PortraitAtlasKind::FaceWilay, 17};  // Akhos
        case 1044:            return {PortraitAtlasKind::FaceWilay, 19};  // Patroka
        case 1045:            return {PortraitAtlasKind::FaceWilay, 38};  // Mikhail
        case 1046: case 1078: case 1079: return {PortraitAtlasKind::FaceWilay, 31};  // Obrona
        case 1047: case 1080: return {PortraitAtlasKind::FaceWilay, 30};  // Perdido
        case 1048: case 1081: return {PortraitAtlasKind::FaceWilay, 29};  // Cressidus
        // Rare / Expansion Pass / Switch 2 Edition Blades in /menu/image/mnu_face.wilay (BC7).
        case 1016:            return {PortraitAtlasKind::MenuFaceWilay, 83};  // Wulfric
        case 1018:            return {PortraitAtlasKind::MenuFaceWilay, 87};  // Vale
        case 1019:            return {PortraitAtlasKind::MenuFaceWilay, 86};  // Agate
        case 1040: case 1102: return {PortraitAtlasKind::MenuFaceWilay, 85};  // Herald
        case 1041:            return {PortraitAtlasKind::MenuFaceWilay, 93};  // Dahlia
        case 1104:            return {PortraitAtlasKind::MenuFaceWilay, 50};  // T-elos
        case 1105:            return {PortraitAtlasKind::MenuFaceWilay, 49};  // Poppibuster
        case 1106:            return {PortraitAtlasKind::MenuFaceWilay, 51};  // Shulk
        case 1107:            return {PortraitAtlasKind::MenuFaceWilay, 52};  // Fiora
        case 1108: case 1112: return {PortraitAtlasKind::MenuFaceWilay, 53};  // Corvin
        case 1109:            return {PortraitAtlasKind::MenuFaceWilay, 54};  // Crossette
        case 1111:            return {PortraitAtlasKind::MenuFaceWilay, 55};  // Elma
        case 1113:            return {PortraitAtlasKind::MenuFaceWilay, 60};  // MOMO
        case 1114:            return {PortraitAtlasKind::MenuFaceWilay, 63};  // MOMO (i)
        default:              return {};
    }
}

}  // namespace xc2::party
