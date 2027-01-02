// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-4 Scheme A Character Management logic:
//   - Driver Overview (ring-arranged Accessories 1-3, Pouch 1-2/3, Arts, Appearance, Blade Slots 1-3 with
//     distinct View Detail [A] vs Swap Blade [X], top-bar LB/RB Driver quick-switcher)
//   - Independent Blade Detail (Core Chip, Aux Cores 1-3, Weapon Look, Affinity, Linked Driver card + back pill)
//   - Differentiated candidate expansion (High-Density Drawer for Accessories/Core Chips/Pouch/Arts;
//     Lightweight Scrollable Inline Sub-List for Aux Cores)
//   - Honest stat/effect comparison (exact deltas where reliable; explicit readback note otherwise)
//   - Full Driver <-> Blade context stack preservation + 20s confirmation timeout & epoch-drift safety gate.
// Zero Vulkan or Guest dependencies.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/inventory.h"
#include "alvis/loadout.h"
#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_replacement.h"
#include "xc2_driver_arts.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace xc2::alvis::character_ui {

using Rect2D = shell::Rect2D;

enum class CharacterViewMode : uint8_t {
    DriverOverview = 0,
    BladeDetail = 1,
};

enum class DriverRingSlot : int {
    Accessory0 = 0,
    Accessory1 = 1,
    Accessory2 = 2,
    Pouch0 = 3,
    Pouch1 = 4,
    Pouch2 = 5,
    Arts = 6,
    Appearance = 7,
    Blade0 = 8,
    Blade1 = 9,
    Blade2 = 10,
    Count = 11,
};

enum class BladeRingSlot : int {
    CoreChip = 0,
    AuxCore0 = 1,
    AuxCore1 = 2,
    AuxCore2 = 3,
    WeaponLook = 4,
    Affinity = 5,
    LinkedDriver = 6,
    Count = 7,
};

enum class CandidateExpansionMode : uint8_t {
    None = 0,
    HighDensityDrawer = 1,  // Accessories, Core Chips, Pouch, Arts (full left column drawer)
    InlineSubList = 2,      // Aux Cores (compact scrollable list anchored under the active Aux Core slot)
};

enum class CharacterEditPhase : uint8_t {
    Browse = 0,
    PickCandidate = 1,
    ConfirmApply = 2,
};

enum class CandidateActionKind : uint8_t {
    None = 0,
    EquipGearSlot = 1,       // Accessory / AuxCore via native apply_loadout
    ApplyCoreChip = 2,       // Core Chip consumable via submit_replacement (weapon_type != 0)
    ApplyPouchItem = 3,      // Pouch consumable via submit_replacement (weapon_type == 0)
    EquipOrUpgradeArt = 4,   // Driver Art slot assign / WP upgrade via submit_arts
};

struct CandidateEntry {
    CandidateActionKind kind = CandidateActionKind::None;
    uint32_t item_id = 0;         // 0 = Unequip (for Accessory / AuxCore)
    int icon_cell = -1;           // cell index in /menu/image/all_item.wilay (144x144 BC7), -1 = badge
    uint32_t count = 0;
    uint32_t equipped = 0;
    uint32_t conflict_owner = 0;
    std::vector<uint32_t> owners;
    std::string owners_zh;
    std::string owners_en;
    std::string conflict_owner_zh;
    std::string conflict_owner_en;
    uint8_t rarity = 0;
    bool consumable = false;
    bool is_current = false;
    std::string name_zh;
    std::string name_en;
    std::string effect_zh;
    std::string effect_en;
    // Reliable stat fields when applicable (e.g. Core Chip weapon ATK / Crit / Block, or Art level / WP cost)
    bool has_weapon_stats = false;
    uint16_t preview_wpn_id = 0;
    uint16_t wpn_atk = 0;
    uint8_t wpn_crit = 0;
    uint8_t wpn_block = 0;
    // Reliable accessory single-stat delta when directly known from catalog
    int8_t stat_index = -1;       // 0=HP, 1=STR, 2=ETH, 3=DEX, 4=AGI, 5=LCK
    bool stat_is_percent = false;
    int32_t stat_value = 0;
    // Driver Arts metadata
    uint8_t art_weapon_type = 0;
    uint8_t art_rank = 0;
    uint32_t art_wp_cost = 0;
    uint32_t art_wp = 0;
    uint8_t art_target_slot = 0;  // 0..2 assign, 3 upgrade
    int8_t art_equipped_slot = -1; // 0..2 if currently equipped in slot 1..3, -1 if reserve
    uint8_t art_combo_mask = 0;
    uint32_t art_power_before = 0;
    uint32_t art_power_after = 0;
    uint32_t art_recast_before = 0;
    uint32_t art_recast_after = 0;
    xc2::arts::Slots art_before_slots{};
    bool art_can_apply = true;
    std::string art_block_zh;
    std::string art_block_en;
    std::string art_next_effect_zh;
    std::string art_next_effect_en;
    // Pouch item preference matches (Driver + engaged Blades)
    std::string pouch_fav_zh;
    std::string pouch_fav_en;
    std::string pouch_cat_zh;
    std::string pouch_cat_en;
    uint8_t pouch_fav_score = 0;
    uint32_t acquire_meta = 0;
    uint32_t acquire_serial = 0;
    uint32_t pouch_trust = 0;

    const std::string& name(bool en) const { return (en && !name_en.empty()) ? name_en : name_zh; }
    const std::string& effect(bool en) const { return (en && !effect_en.empty()) ? effect_en : effect_zh; }
    const std::string& owners_label(bool en) const { return (en && !owners_en.empty()) ? owners_en : owners_zh; }
    const std::string& pouch_fav(bool en) const { return (en && !pouch_fav_en.empty()) ? pouch_fav_en : pouch_fav_zh; }
    const std::string& pouch_cat(bool en) const { return (en && !pouch_cat_en.empty()) ? pouch_cat_en : pouch_cat_zh; }
};

struct StatDeltaRow {
    std::string label_zh;
    std::string label_en;
    int32_t before = 0;
    int32_t after = 0;
    bool is_percent = false;
    int32_t delta() const { return after - before; }
};

struct GearCompareReport {
    bool valid = false;
    bool consumable = false;
    bool has_conflict = false;
    bool appearance_changes = false;
    uint32_t conflict_owner = 0;
    std::string conflict_owner_zh;
    std::string conflict_owner_en;
    std::string slot_title_zh;
    std::string slot_title_en;
    std::string current_name_zh;
    std::string current_name_en;
    std::string current_effect_zh;
    std::string current_effect_en;
    std::string candidate_name_zh;
    std::string candidate_name_en;
    std::string candidate_effect_zh;
    std::string candidate_effect_en;
    std::vector<StatDeltaRow> deltas;
    std::string honest_note_zh;
    std::string honest_note_en;
    bool is_pouch = false;
    std::string current_pouch_fav_zh, current_pouch_fav_en;
    std::string current_pouch_cat_zh, current_pouch_cat_en;
    std::string candidate_pouch_fav_zh, candidate_pouch_fav_en;
    std::string candidate_pouch_cat_zh, candidate_pouch_cat_en;
};

struct DriverReturnContext {
    bool valid = false;
    uint16_t driver_id = 0;
    int blade_slot = 0;
    DriverRingSlot ring_slot = DriverRingSlot::Blade0;
    int filter_mode = 0;
    bool spare_only = false;
};

struct CharacterLiveGate {
    bool in_game = false;
    bool is_torna = false;
    bool menu_open = false;
    bool gear_ready = false;
    uint64_t epoch = 0;
};

enum class CharacterCommandKind : uint8_t {
    None = 0,
    Consumed = 1,
    EnterBladeDetail = 2,
    ReturnToDriver = 3,
    OpenBladeSwap = 4,      // [X] on Driver Blade slot -> jump to Party/Blades locked to driver & slot
    OpenFittingRoom = 5,    // Appearance / WeaponLook -> switch to Fitting Room keeping target character
    OpenCodexAffinity = 6,  // Affinity on Blade Detail -> open World Codex Blade Affinity
    SubmitGearSlot = 7,     // Single Accessory or AuxCore equip/unequip
    SubmitReplacement = 8,  // Core Chip or Pouch consumable replacement
    SubmitArts = 9,         // Driver Art equip/swap or WP upgrade
};

struct CharacterCommand {
    CharacterCommandKind kind = CharacterCommandKind::None;
    uint16_t driver_id = 0;
    uint16_t blade_id = 0;
    uint8_t slot_index = 0;
    uint32_t item_id = 0;
    bool is_driver = true;
    std::optional<xc2::inventory::Replacement> replacement;
    std::optional<xc2::arts::Plan> art_plan;
};

struct CharacterInput {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;   // A / Enter
    bool cancel = false;    // B / Esc
    bool secondary = false; // X (Swap Blade on Blade slot / Toggle Spare filter in candidate drawer)
    bool tertiary = false;  // Y (Toggle sort / Quick compare)
    bool prev_driver = false;  // LB
    bool next_driver = false;  // RB
    double now_sec = 0.0;
};

inline CandidateExpansionMode expansion_mode_for_driver_slot(DriverRingSlot slot) {
    switch (slot) {
        case DriverRingSlot::Accessory0:
        case DriverRingSlot::Accessory1:
        case DriverRingSlot::Accessory2:
        case DriverRingSlot::Pouch0:
        case DriverRingSlot::Pouch1:
        case DriverRingSlot::Pouch2:
        case DriverRingSlot::Arts:
            return CandidateExpansionMode::HighDensityDrawer;
        default:
            return CandidateExpansionMode::None;
    }
}

inline CandidateExpansionMode expansion_mode_for_blade_slot(BladeRingSlot slot) {
    switch (slot) {
        case BladeRingSlot::CoreChip:
            return CandidateExpansionMode::HighDensityDrawer;
        case BladeRingSlot::AuxCore0:
        case BladeRingSlot::AuxCore1:
        case BladeRingSlot::AuxCore2:
            return CandidateExpansionMode::InlineSubList;
        default:
            return CandidateExpansionMode::None;
    }
}

inline bool driver_slot_is_blade(DriverRingSlot s) {
    return s == DriverRingSlot::Blade0 || s == DriverRingSlot::Blade1 || s == DriverRingSlot::Blade2;
}

inline int driver_blade_slot_index(DriverRingSlot s) {
    if (s == DriverRingSlot::Blade0) return 0;
    if (s == DriverRingSlot::Blade1) return 1;
    if (s == DriverRingSlot::Blade2) return 2;
    return -1;
}

inline int driver_accessory_slot_index(DriverRingSlot s) {
    if (s == DriverRingSlot::Accessory0) return 0;
    if (s == DriverRingSlot::Accessory1) return 1;
    if (s == DriverRingSlot::Accessory2) return 2;
    return -1;
}

inline int driver_pouch_slot_index(DriverRingSlot s) {
    if (s == DriverRingSlot::Pouch0) return 0;
    if (s == DriverRingSlot::Pouch1) return 1;
    if (s == DriverRingSlot::Pouch2) return 2;
    return -1;
}

inline int blade_aux_slot_index(BladeRingSlot s) {
    if (s == BladeRingSlot::AuxCore0) return 0;
    if (s == BladeRingSlot::AuxCore1) return 1;
    if (s == BladeRingSlot::AuxCore2) return 2;
    return -1;
}

// Parse simple, strictly reliable single-stat keywords from catalog effect_key_en when available.
inline int8_t parse_reliable_stat_index(const std::string& effect_key_en, bool& out_percent) {
    out_percent = false;
    if (effect_key_en.empty()) return -1;
    auto has = [&](const char* needle) { return effect_key_en.find(needle) != std::string::npos; };
    if (has("%") || has("rate") || has("pct")) out_percent = true;
    if (has("max hp") || effect_key_en == "hp") return 0;
    if (has("strength")) return 1;
    if (has("ether")) return 2;
    if (has("dexterity")) return 3;
    if (has("agility")) return 4;
    if (has("luck")) return 5;
    return -1;
}

inline const char* base_stat_label(int idx, bool en) {
    static constexpr const char* kZh[6] = {"最大HP", "力量", "以太力", "灵巧", "敏捷", "运气"};
    static constexpr const char* kEn[6] = {"Max HP", "Strength", "Ether", "Dexterity", "Agility", "Luck"};
    return (idx >= 0 && idx < 6) ? (en ? kEn[idx] : kZh[idx]) : "—";
}

// Computes an honest, side-by-side comparison report without fabricating unverified combat math.
inline GearCompareReport compute_gear_compare(const std::string& slot_zh, const std::string& slot_en,
                                              const CandidateEntry& current, const CandidateEntry& candidate,
                                              const std::array<uint16_t, 6>& driver_base_stats) {
    GearCompareReport r{};
    r.valid = true;
    r.consumable = candidate.consumable;
    r.has_conflict = candidate.conflict_owner != 0u;
    r.conflict_owner = candidate.conflict_owner;
    r.conflict_owner_zh = candidate.conflict_owner_zh;
    r.conflict_owner_en = candidate.conflict_owner_en;
    r.slot_title_zh = slot_zh;
    r.slot_title_en = slot_en;
    r.current_name_zh = current.name_zh.empty() ? "（空位）" : current.name_zh;
    r.current_name_en = current.name_en.empty() ? "(Empty)" : current.name_en;
    r.current_effect_zh = current.effect_zh;
    r.current_effect_en = current.effect_en;
    r.candidate_name_zh = candidate.item_id ? candidate.name_zh : "卸下当前装备";
    r.candidate_name_en = candidate.item_id ? candidate.name_en : "Unequip Slot";
    r.candidate_effect_zh = candidate.effect_zh;
    r.candidate_effect_en = candidate.effect_en;

    if (candidate.has_weapon_stats || current.has_weapon_stats) {
        r.appearance_changes = (candidate.preview_wpn_id != 0u && candidate.preview_wpn_id != current.preview_wpn_id);
        r.deltas.push_back({"自动攻击力", "Auto-Attack", current.wpn_atk, candidate.wpn_atk, false});
        r.deltas.push_back({"暴击率", "Crit Rate", current.wpn_crit, candidate.wpn_crit, true});
        r.deltas.push_back({"格挡率", "Block Rate", current.wpn_block, candidate.wpn_block, true});
        r.honest_note_zh = "消耗品：确认后扣除 1 枚核心晶片并同步切换武器外观；附带词条以实装回读为准。";
        r.honest_note_en = "Consumable: spends 1 Core Chip and updates weapon look; passive traits follow game readback.";
        return r;
    }

    auto apply_stat = [&](const CandidateEntry& e, std::array<int32_t, 6>& vals, std::array<bool, 6>& touched) {
        if (e.stat_index < 0 || e.stat_index >= 6 || e.stat_value == 0) return;
        const size_t i = static_cast<size_t>(e.stat_index);
        touched[i] = true;
        if (e.stat_is_percent) {
            vals[i] += static_cast<int32_t>(std::lround(static_cast<double>(driver_base_stats[i]) * e.stat_value / 100.0));
        } else {
            vals[i] += e.stat_value;
        }
    };

    std::array<int32_t, 6> before_vals{};
    std::array<int32_t, 6> after_vals{};
    std::array<bool, 6> touched{};
    for (size_t i = 0; i < 6; ++i) {
        before_vals[i] = driver_base_stats[i];
        after_vals[i] = driver_base_stats[i];
    }
    apply_stat(current, before_vals, touched);
    apply_stat(candidate, after_vals, touched);
    for (int i = 0; i < 6; ++i) {
        if (touched[static_cast<size_t>(i)]) {
            r.deltas.push_back({base_stat_label(i, false), base_stat_label(i, true),
                                before_vals[static_cast<size_t>(i)], after_vals[static_cast<size_t>(i)], false});
        }
    }

    if (candidate.kind == CandidateActionKind::ApplyPouchItem) {
        r.is_pouch = true;
        r.current_pouch_fav_zh = current.pouch_fav_zh;
        r.current_pouch_fav_en = current.pouch_fav_en;
        r.current_pouch_cat_zh = current.pouch_cat_zh;
        r.current_pouch_cat_en = current.pouch_cat_en;
        r.candidate_pouch_fav_zh = candidate.pouch_fav_zh;
        r.candidate_pouch_fav_en = candidate.pouch_fav_en;
        r.candidate_pouch_cat_zh = candidate.pouch_cat_zh;
        r.candidate_pouch_cat_en = candidate.pouch_cat_en;
        r.honest_note_zh = "消耗品：确认后消耗 1 个收纳包物品并重置本槽计时，其余增益以实装回读为准。";
        r.honest_note_en = "Consumable: spends 1 Pouch item and resets slot timer; full buffs follow game readback.";
    } else if (r.deltas.empty()) {
        r.honest_note_zh = "特效型装备：直接展示真实词条对比，不伪造未模拟的战斗倍率；最终数值以游戏回读为准。";
        r.honest_note_en = "Effect-based gear: shows exact trait diff without fabricating formulas; final stats follow game readback.";
    } else {
        r.honest_note_zh = "仅展示可可靠推导的基础属性增减，其余乘算与条件特效以游戏实装回读为准。";
        r.honest_note_en = "Shows reliably computed base stat deltas only; conditional effects follow live game readback.";
    }
    return r;
}

class CharacterController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    CharacterViewMode mode() const { return mode_; }
    CharacterEditPhase phase() const { return phase_; }
    uint16_t active_driver() const { return driver_id_; }
    uint16_t active_blade() const { return blade_id_; }
    DriverRingSlot driver_slot() const { return driver_slot_; }
    BladeRingSlot blade_slot() const { return blade_slot_; }
    const DriverReturnContext& return_context() const { return return_ctx_; }

    int candidate_cursor() const { return cand_cursor_; }
    int candidate_scroll() const { return cand_scroll_; }
    bool spare_only() const { return spare_only_; }
    int sort_mode() const { return sort_mode_; }
    uint8_t arts_weapon_type() const { return arts_weapon_type_; }
    uint8_t arts_action() const { return arts_action_; }
    int affinity_scroll() const { return affinity_scroll_; }
    const std::string& status_notice_zh() const { return notice_zh_; }
    const std::string& status_notice_en() const { return notice_en_; }
    bool status_is_error() const { return notice_err_; }

    bool is_modal() const { return phase_ != CharacterEditPhase::Browse; }
    bool is_confirming() const { return phase_ == CharacterEditPhase::ConfirmApply; }
    bool is_arts_picker() const {
        return mode_ == CharacterViewMode::DriverOverview && driver_slot_ == DriverRingSlot::Arts &&
               phase_ != CharacterEditPhase::Browse;
    }

    void set_arts_weapon_type(uint8_t wt) {
        if (arts_weapon_type_ != wt) {
            arts_weapon_type_ = wt;
            cand_cursor_ = 0;
            cand_scroll_ = 0;
            if (phase_ == CharacterEditPhase::ConfirmApply) {
                phase_ = CharacterEditPhase::PickCandidate;
                staged_epoch_ = 0;
                deadline_sec_ = 0.0;
                submitted_once_ = false;
            }
        }
    }

    void cycle_arts_weapon(const std::vector<uint8_t>& types, int dir) {
        if (types.empty()) return;
        int cur = 0;
        for (int i = 0; i < static_cast<int>(types.size()); ++i) {
            if (types[static_cast<size_t>(i)] == arts_weapon_type_) { cur = i; break; }
        }
        const int n = static_cast<int>(types.size());
        const int next = (cur + dir % n + n) % n;
        set_arts_weapon_type(types[static_cast<size_t>(next)]);
    }

    void set_arts_action(uint8_t act) {
        arts_action_ = static_cast<uint8_t>(std::clamp<int>(act, 0, 3));
        if (phase_ == CharacterEditPhase::ConfirmApply) {
            phase_ = CharacterEditPhase::PickCandidate;
            staged_epoch_ = 0;
            deadline_sec_ = 0.0;
            submitted_once_ = false;
        }
    }

    void cycle_arts_action() {
        set_arts_action(static_cast<uint8_t>((arts_action_ + 1u) % 4u));
    }

    void scroll_affinity(int delta, int max_scroll) {
        affinity_scroll_ = std::clamp(affinity_scroll_ + delta, 0, (std::max)(0, max_scroll));
    }

    CandidateExpansionMode active_expansion_mode() const {
        if (phase_ == CharacterEditPhase::Browse) return CandidateExpansionMode::None;
        return mode_ == CharacterViewMode::DriverOverview
                   ? expansion_mode_for_driver_slot(driver_slot_)
                   : expansion_mode_for_blade_slot(blade_slot_);
    }

    int remaining_seconds(double now_sec) const {
        if (phase_ != CharacterEditPhase::ConfirmApply || now_sec >= deadline_sec_) return 0;
        return static_cast<int>(std::ceil(deadline_sec_ - now_sec));
    }

    uint16_t preview_weapon_id(const std::vector<CandidateEntry>& candidates) const {
        if (mode_ != CharacterViewMode::BladeDetail || blade_slot_ != BladeRingSlot::CoreChip) return 0u;
        if (phase_ == CharacterEditPhase::Browse || candidates.empty()) return 0u;
        const int idx = std::clamp(cand_cursor_, 0, static_cast<int>(candidates.size()) - 1);
        return candidates[static_cast<size_t>(idx)].preview_wpn_id;
    }

    blades_ui::ModelRequestGate& model_gate() { return model_gate_; }
    const blades_ui::ModelRequestGate& model_gate() const { return model_gate_; }

    void set_driver(uint16_t did) {
        if (driver_id_ != did) {
            driver_id_ = did;
            arts_weapon_type_ = 0;
            affinity_scroll_ = 0;
            cancel_edit();
        }
    }

    void set_driver_slot(DriverRingSlot s) {
        driver_slot_ = s;
        cancel_edit();
    }

    void set_blade_slot(BladeRingSlot s) {
        blade_slot_ = s;
        cancel_edit();
    }

    void enter_blade_detail(uint16_t bid, int from_blade_slot, uint16_t owner_driver) {
        if (!bid) return;
        cancel_edit();
        return_ctx_.valid = (owner_driver != 0u);
        return_ctx_.driver_id = owner_driver;
        return_ctx_.blade_slot = std::clamp(from_blade_slot, 0, 2);
        return_ctx_.ring_slot = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Blade0) + return_ctx_.blade_slot);
        return_ctx_.filter_mode = sort_mode_;
        return_ctx_.spare_only = spare_only_;

        mode_ = CharacterViewMode::BladeDetail;
        blade_id_ = bid;
        blade_slot_ = BladeRingSlot::CoreChip;
        clear_notice();
    }

    bool return_to_driver() {
        if (mode_ != CharacterViewMode::BladeDetail) return false;
        cancel_edit();
        mode_ = CharacterViewMode::DriverOverview;
        if (return_ctx_.valid && return_ctx_.driver_id) {
            driver_id_ = return_ctx_.driver_id;
            driver_slot_ = return_ctx_.ring_slot;
            sort_mode_ = return_ctx_.filter_mode;
            spare_only_ = return_ctx_.spare_only;
        }
        clear_notice();
        return true;
    }

    void cycle_driver(const std::vector<uint16_t>& drivers, int dir) {
        if (drivers.empty()) return;
        int cur = 0;
        for (int i = 0; i < static_cast<int>(drivers.size()); ++i) {
            if (drivers[static_cast<size_t>(i)] == driver_id_) { cur = i; break; }
        }
        const int n = static_cast<int>(drivers.size());
        const int next = (cur + dir % n + n) % n;
        set_driver(drivers[static_cast<size_t>(next)]);
    }

    void open_candidate_picker(int total_candidates) {
        if (active_slot_expansion() == CandidateExpansionMode::None) return;
        phase_ = CharacterEditPhase::PickCandidate;
        cand_cursor_ = total_candidates > 0 ? std::clamp(cand_cursor_, 0, total_candidates - 1) : 0;
        cand_scroll_ = 0;
        submitted_once_ = false;
        clear_notice();
    }

    void select_candidate_index(int idx, int total, int visible_rows) {
        if (total <= 0) {
            cand_cursor_ = 0;
            cand_scroll_ = 0;
            return;
        }
        cand_cursor_ = std::clamp(idx, 0, total - 1);
        cand_scroll_ = ui::logic::adjust_scroll_offset(cand_cursor_, cand_scroll_, (std::max)(1, visible_rows), total);
    }

    void cancel_edit() {
        phase_ = CharacterEditPhase::Browse;
        staged_epoch_ = 0;
        deadline_sec_ = 0.0;
        submitted_once_ = false;
    }

    void on_leave_section() {
        // Leaving Character section discards unapplied/stale confirmation while preserving Driver/Blade context.
        if (phase_ == CharacterEditPhase::ConfirmApply) {
            phase_ = CharacterEditPhase::PickCandidate;
            staged_epoch_ = 0;
            deadline_sec_ = 0.0;
            submitted_once_ = false;
        }
    }

    void set_notice(std::string zh, std::string en, bool is_err) {
        notice_zh_ = std::move(zh);
        notice_en_ = std::move(en);
        notice_err_ = is_err;
    }

    void clear_notice() {
        notice_zh_.clear();
        notice_en_.clear();
        notice_err_ = false;
    }

    // Returns true if an active ConfirmApply was invalidated by timeout or live-epoch drift.
    bool sync_live(const CharacterLiveGate& gate, double now_sec) {
        if (phase_ != CharacterEditPhase::ConfirmApply) return false;
        const bool expired = (deadline_sec_ > 0.0 && now_sec >= deadline_sec_);
        const bool drifted = !gate.in_game || gate.menu_open || !gate.gear_ready ||
                             gate.epoch != staged_epoch_;
        if (expired || drifted) {
            phase_ = CharacterEditPhase::PickCandidate;
            staged_epoch_ = 0;
            deadline_sec_ = 0.0;
            submitted_once_ = false;
            set_notice(expired ? "确认已超时，请重新核对再应用" : "实时存档状态已变化，已取消本次确认",
                       expired ? "Confirmation expired; review again before applying."
                               : "Live state changed; confirmation cancelled.",
                       true);
            return true;
        }
        return false;
    }

    CharacterCommand handle_input(const CharacterInput& in, const CharacterLiveGate& gate,
                                  const std::vector<uint16_t>& drivers,
                                  const std::array<uint16_t, 3>& engaged_blades,
                                  const std::vector<CandidateEntry>& candidates,
                                  int visible_cand_rows) {
        if (sync_live(gate, in.now_sec)) {
            return {CharacterCommandKind::Consumed};
        }

        // Phase 2: ConfirmApply modal gate (20s deadline, once-only submit).
        if (phase_ == CharacterEditPhase::ConfirmApply) {
            if (in.cancel) {
                phase_ = CharacterEditPhase::PickCandidate;
                staged_epoch_ = 0;
                deadline_sec_ = 0.0;
                submitted_once_ = false;
                return {CharacterCommandKind::Consumed};
            }
            if (in.confirm) {
                if (submitted_once_ || candidates.empty()) return {CharacterCommandKind::Consumed};
                const int idx = std::clamp(cand_cursor_, 0, static_cast<int>(candidates.size()) - 1);
                const auto& cand = candidates[static_cast<size_t>(idx)];
                submitted_once_ = true;
                phase_ = CharacterEditPhase::Browse;
                staged_epoch_ = 0;
                deadline_sec_ = 0.0;
                return build_submit_command(cand, gate.epoch);
            }
            return {CharacterCommandKind::Consumed};
        }

        // Top-bar LB/RB quick Driver switcher (Driver Overview only, closes picker safely).
        if (mode_ == CharacterViewMode::DriverOverview && (in.prev_driver || in.next_driver)) {
            cycle_driver(drivers, in.prev_driver ? -1 : 1);
            return {CharacterCommandKind::Consumed};
        }

        // Phase 1: Candidate Picker (High-Density Drawer or Aux Core Inline Sub-List).
        if (phase_ == CharacterEditPhase::PickCandidate) {
            if (in.cancel) {
                cancel_edit();
                return {CharacterCommandKind::Consumed};
            }
            if (in.secondary) {
                if (is_arts_picker()) {
                    cycle_arts_action();
                    clear_notice();
                } else {
                    spare_only_ = !spare_only_;
                    cand_cursor_ = 0;
                    cand_scroll_ = 0;
                }
                return {CharacterCommandKind::Consumed};
            }
            if (in.tertiary) {
                if (!is_arts_picker()) {
                    const bool has_owner_sort =
                        (mode_ == CharacterViewMode::DriverOverview && driver_accessory_slot_index(driver_slot_) >= 0) ||
                        (mode_ == CharacterViewMode::BladeDetail && blade_aux_slot_index(blade_slot_) >= 0);
                    sort_mode_ = (sort_mode_ + 1) % (has_owner_sort ? 5 : 4);
                    cand_cursor_ = 0;
                    cand_scroll_ = 0;
                }
                return {CharacterCommandKind::Consumed};
            }
            const int n = static_cast<int>(candidates.size());
            if (in.up && n > 0) {
                select_candidate_index((std::max)(0, cand_cursor_ - 1), n, visible_cand_rows);
                return {CharacterCommandKind::Consumed};
            }
            if (in.down && n > 0) {
                select_candidate_index((std::min)(n - 1, cand_cursor_ + 1), n, visible_cand_rows);
                return {CharacterCommandKind::Consumed};
            }
            if (in.confirm && n > 0) {
                const int idx = std::clamp(cand_cursor_, 0, n - 1);
                const auto& cand = candidates[static_cast<size_t>(idx)];
                if (cand.kind == CandidateActionKind::EquipOrUpgradeArt) {
                    if (!cand.art_can_apply) {
                        set_notice(cand.art_block_zh.empty() ? "当前操作不可用" : cand.art_block_zh,
                                   cand.art_block_en.empty() ? "Action unavailable." : cand.art_block_en, true);
                        return {CharacterCommandKind::Consumed};
                    }
                } else if (cand.is_current) {
                    set_notice("当前已装备该条目", "Already equipped in this slot.", false);
                    return {CharacterCommandKind::Consumed};
                }
                if (!gate.in_game || gate.menu_open || !gate.gear_ready || !gate.epoch) {
                    set_notice("需在实机自由探索且关闭原生菜单后应用更改", "Requires live play with native menu closed.", true);
                    return {CharacterCommandKind::Consumed};
                }
                phase_ = CharacterEditPhase::ConfirmApply;
                staged_epoch_ = gate.epoch;
                deadline_sec_ = in.now_sec + kConfirmTimeoutSec;
                submitted_once_ = false;
                clear_notice();
                return {CharacterCommandKind::Consumed};
            }
            return {CharacterCommandKind::Consumed};
        }

        // Phase 0: Browse Ring Layout.
        if (mode_ == CharacterViewMode::BladeDetail) {
            if (in.cancel) {
                return_to_driver();
                return {CharacterCommandKind::ReturnToDriver, driver_id_, blade_id_};
            }
            const int cur = static_cast<int>(blade_slot_);
            const int cnt = static_cast<int>(BladeRingSlot::Count);
            if (in.up || in.left) {
                blade_slot_ = static_cast<BladeRingSlot>((cur - 1 + cnt) % cnt);
                return {CharacterCommandKind::Consumed};
            }
            if (in.down || in.right) {
                blade_slot_ = static_cast<BladeRingSlot>((cur + 1) % cnt);
                return {CharacterCommandKind::Consumed};
            }
            if (in.confirm) {
                if (blade_slot_ == BladeRingSlot::LinkedDriver) {
                    return_to_driver();
                    return {CharacterCommandKind::ReturnToDriver, driver_id_, blade_id_};
                }
                if (blade_slot_ == BladeRingSlot::WeaponLook) {
                    return {CharacterCommandKind::OpenFittingRoom, driver_id_, blade_id_, 0, 0, false};
                }
                if (blade_slot_ == BladeRingSlot::Affinity) {
                    return {CharacterCommandKind::OpenCodexAffinity, driver_id_, blade_id_, 0, 0, false};
                }
                open_candidate_picker(static_cast<int>(candidates.size()));
                return {CharacterCommandKind::Consumed};
            }
            return {CharacterCommandKind::None};
        }

        // Driver Overview Browse.
        const int cur = static_cast<int>(driver_slot_);
        const int cnt = static_cast<int>(DriverRingSlot::Count);
        if (in.up) {
            driver_slot_ = static_cast<DriverRingSlot>((cur - 1 + cnt) % cnt);
            return {CharacterCommandKind::Consumed};
        }
        if (in.down) {
            driver_slot_ = static_cast<DriverRingSlot>((cur + 1) % cnt);
            return {CharacterCommandKind::Consumed};
        }
        if (in.left) {
            if (driver_slot_is_blade(driver_slot_)) {
                const int b = driver_blade_slot_index(driver_slot_);
                if (b > 0) {
                    driver_slot_ = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Blade0) + b - 1);
                } else {
                    driver_slot_ = DriverRingSlot::Accessory0;
                }
                return {CharacterCommandKind::Consumed};
            }
            return {CharacterCommandKind::Consumed};
        }
        if (in.right) {
            if (driver_slot_is_blade(driver_slot_)) {
                const int b = driver_blade_slot_index(driver_slot_);
                driver_slot_ = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Blade0) + (b + 1) % 3);
            } else {
                driver_slot_ = DriverRingSlot::Blade0;
            }
            return {CharacterCommandKind::Consumed};
        }

        // Distinct Blade Slot actions: [X] Swap Blade vs [A] View Independent Blade Detail.
        if (driver_slot_is_blade(driver_slot_)) {
            const int bslot = driver_blade_slot_index(driver_slot_);
            const uint16_t bid = (bslot >= 0 && bslot < 3) ? engaged_blades[static_cast<size_t>(bslot)] : 0u;
            if (gate.is_torna) {
                if (in.confirm) {
                    if (bid) {
                        enter_blade_detail(bid, bslot, driver_id_);
                        return {CharacterCommandKind::EnterBladeDetail, driver_id_, bid, static_cast<uint8_t>(bslot), 0, false};
                    }
                    set_notice("黄金之国伊拉每支小队固定为 2 名异刃", "Torna squads have 2 fixed Blades.", false);
                    return {CharacterCommandKind::Consumed};
                }
                if (in.secondary) {
                    set_notice("黄金之国伊拉异刃按小队固定，不支持跨队更换", "Torna Blades are fixed to their squad.", false);
                    return {CharacterCommandKind::Consumed};
                }
                return {CharacterCommandKind::None};
            }
            if (in.secondary) {
                return {CharacterCommandKind::OpenBladeSwap, driver_id_, bid, static_cast<uint8_t>(bslot), 0, true};
            }
            if (in.confirm) {
                if (bid) {
                    enter_blade_detail(bid, bslot, driver_id_);
                    return {CharacterCommandKind::EnterBladeDetail, driver_id_, bid, static_cast<uint8_t>(bslot), 0, false};
                }
                // Empty Blade slot -> open Swap Blade picker directly so the player can engage a Blade.
                return {CharacterCommandKind::OpenBladeSwap, driver_id_, 0, static_cast<uint8_t>(bslot), 0, true};
            }
            return {CharacterCommandKind::None};
        }

        if (in.confirm) {
            if (driver_slot_ == DriverRingSlot::Appearance) {
                return {CharacterCommandKind::OpenFittingRoom, driver_id_, 0, 0, 0, true};
            }
            open_candidate_picker(static_cast<int>(candidates.size()));
            return {CharacterCommandKind::Consumed};
        }
        return {CharacterCommandKind::None};
    }

private:
    CandidateExpansionMode active_slot_expansion() const {
        return mode_ == CharacterViewMode::DriverOverview
                   ? expansion_mode_for_driver_slot(driver_slot_)
                   : expansion_mode_for_blade_slot(blade_slot_);
    }

    CharacterCommand build_submit_command(const CandidateEntry& cand, uint64_t epoch) const {
        CharacterCommand cmd{};
        cmd.driver_id = driver_id_;
        cmd.blade_id = blade_id_;
        cmd.item_id = cand.item_id;
        cmd.is_driver = (mode_ == CharacterViewMode::DriverOverview);

        if (cand.kind == CandidateActionKind::EquipGearSlot) {
            cmd.kind = CharacterCommandKind::SubmitGearSlot;
            if (cmd.is_driver && driver_id_ >= 17u && driver_id_ <= 19u &&
                driver_slot_ == DriverRingSlot::Accessory2) {
                cmd.slot_index = 3u;  // Maps to SlotKind::Charm (f_71003615a0)
            } else {
                cmd.slot_index = cmd.is_driver
                                     ? static_cast<uint8_t>((std::max)(0, driver_accessory_slot_index(driver_slot_)))
                                     : static_cast<uint8_t>((std::max)(0, blade_aux_slot_index(blade_slot_)));
            }
            return cmd;
        }
        if (cand.kind == CandidateActionKind::ApplyCoreChip) {
            cmd.kind = CharacterCommandKind::SubmitReplacement;
            xc2::inventory::Replacement rep{};
            rep.epoch = epoch;
            rep.owner = blade_id_;
            rep.slot = 0;
            rep.item = cand.item_id;
            rep.count = cand.count;
            rep.after = cand.preview_wpn_id;
            rep.weapon_type = cand.art_weapon_type;
            cmd.replacement = rep;
            return cmd;
        }
        if (cand.kind == CandidateActionKind::ApplyPouchItem) {
            cmd.kind = CharacterCommandKind::SubmitReplacement;
            xc2::inventory::Replacement rep{};
            rep.epoch = epoch;
            rep.owner = driver_id_;
            rep.slot = static_cast<uint32_t>((std::max)(0, driver_pouch_slot_index(driver_slot_)));
            rep.item = cand.item_id;
            rep.count = cand.count;
            rep.after = cand.item_id;
            rep.weapon_type = 0;
            cmd.replacement = rep;
            return cmd;
        }
        if (cand.kind == CandidateActionKind::EquipOrUpgradeArt) {
            cmd.kind = CharacterCommandKind::SubmitArts;
            xc2::arts::Plan p{};
            p.epoch = epoch;
            p.owner = driver_id_;
            p.weapon_type = cand.art_weapon_type;
            p.art = cand.item_id;
            p.rank = cand.art_rank;
            p.wp = cand.art_wp;
            p.cost = (cand.art_target_slot == 3u) ? cand.art_wp_cost : 0u;
            p.before = cand.art_before_slots;
            p.target = cand.art_target_slot;
            cmd.art_plan = p;
            return cmd;
        }
        cmd.kind = CharacterCommandKind::Consumed;
        return cmd;
    }

    CharacterViewMode mode_ = CharacterViewMode::DriverOverview;
    CharacterEditPhase phase_ = CharacterEditPhase::Browse;
    uint16_t driver_id_ = 1;
    uint16_t blade_id_ = 0;
    DriverRingSlot driver_slot_ = DriverRingSlot::Accessory0;
    BladeRingSlot blade_slot_ = BladeRingSlot::CoreChip;
    DriverReturnContext return_ctx_{};

    int cand_cursor_ = 0;
    int cand_scroll_ = 0;
    bool spare_only_ = false;
    int sort_mode_ = 0;
    uint8_t arts_weapon_type_ = 0;
    uint8_t arts_action_ = 3;  // 0..2 assign to slot 1..3, 3 upgrade rank
    int affinity_scroll_ = 0;

    uint64_t staged_epoch_ = 0;
    double deadline_sec_ = 0.0;
    bool submitted_once_ = false;

    std::string notice_zh_;
    std::string notice_en_;
    bool notice_err_ = false;

    blades_ui::ModelRequestGate model_gate_{};
};

}  // namespace xc2::alvis::character_ui
