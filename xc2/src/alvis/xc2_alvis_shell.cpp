// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module (P5-2B framework + P5-3A/3B Party/Blades/Synergy/Field +
// P5-4 Scheme A Character & Live 3D + P5-5 Presets/Inventory/Logos/FittingRoom coordination).
#include "alvis/xc2_alvis_shell.h"
#include "alvis/xc2_alvis_blades_view.h"
#include "alvis/xc2_alvis_character_view.h"
#include "alvis/xc2_alvis_inventory_view.h"
#include "alvis/xc2_alvis_logos_view.h"
#include "alvis/xc2_alvis_party_view.h"
#include "alvis/xc2_alvis_presets_view.h"
#include "alvis/xc2_alvis_theme.h"
#include "alvis/xc2_inventory.h"
#include "alvis/xc2_panel.h"
#include "nxrt/config.h"
#include "nxrt/services.h"
#include "saves/xc2_save_slots.h"
#include "saves/xc2_save_slots_logic.h"
#include "studio/xc2_model_studio.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_codex_shared.h"
#include "ui/xc2_fitting_room.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_pad_labels.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"
#include "ui/xc2_studio_viewport.h"
#include "ui/xc2_ui_sfx.h"
#include "xc2_game_actions.h"
#include "xc2_prompts.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace xc2::alvis {
namespace {

using Rect = nxrt::gfx::RectF;
using Canvas = nxrt::gfx::CanvasBuildCtx;

struct ShellModuleState {
    std::mutex mu;
    bool registered = false;
    bool open = false;
    shell::ShellController ctrl{};
    codex::LiveProgressSnapshot live_snap{};
    shell::PartyViewModel party_vm{};
    blades_ui::PartySubTab party_subtab = blades_ui::PartySubTab::Formation;

    // P5-3A Formation swap
    party_ui::PartySwapController swap{};
    party_ui::PartyLiveGate live_gate{};
    party_ui::PartyImpactSummary impact{};

    // P5-3B Blades, Synergy & Field Skills
    blades_ui::BladeEditController blade_edit{};
    blades_ui::BladeLiveGate blade_gate{};
    std::vector<guide::blades::Row> blade_rows{};
    std::vector<blades_ui::BladeActionOption> blade_actions{};
    blades_ui::FieldSkillsState field_state{};
    guide::field::Report field_report{};
    std::vector<uint32_t> field_skill_ids{};
    std::vector<guide::FieldLink> field_links{};

    // P5-4 Scheme A Character Management & Shared Live 3D Studio Viewport
    character_ui::CharacterController char_ctrl{};
    character_ui::CharacterViewData char_data{};
    character_ui::CharacterLiveGate char_gate{};
    xc2::inventory::GearCatalogSnapshot gear_snap{};
    guide::FittingSession studio_fit{};
    bool studio_owned = false;
    int studio_stage_mode = 0;  // 0=none, 1=Party/Blades, 2=Character
    std::string active_studio_key;
    uint64_t blade_studio_tex = 0;

    // P5-5 Presets (Dynamic Party + Team Loadouts), Inventory (+ Bulk Sell), Logos & Fitting Coordination
    presets_ui::PresetsSubTab presets_subtab = presets_ui::PresetsSubTab::PartyPresets;
    presets_ui::PartyPresetsController party_presets_ctrl{};
    presets_ui::PartyPresetLiveGate party_presets_gate{};
    presets_ui::LoadoutPresetsController loadout_ctrl{};
    std::optional<guide::fitting::TeamDraft> preset_look_draft{};

    inventory_ui::InventoryController inv_ctrl{};

    logos_ui::LogosController logos_ctrl{};
    logos_ui::GoldSnapshotView logos_gold_view{};
    std::optional<::alvis::bag::Plan> pending_stack_plan{};
    bool pending_stack_is_undo = false;
    bool logos_panel_opened = false;

    xc2::inventory::ShellBagSnapshot bag_snap{};
    bool embedded_fitting_open = false;
    bool fitting_draft_dirty = false;
    uint16_t fitting_target_char_id = 1;
    bool fitting_target_is_driver = true;

    // Scheme 2: lightweight 3D camera orbit / pan / zoom right inside Character Overview & Blade Detail
    bool char_vp_dragging = false;
    bool char_vp_panning = false;
    float char_vp_x = 0.f;
    float char_vp_y = 0.f;

    // P5-6 2D intra-content gamepad focus subzones (0 = primary list/digits)
    int form_subzone = 0;    // 0=roster, 1=filter pills(0..2), 2=right engaged blades(0..2)
    int form_sub_cursor = 0;
    int blades_subzone = 0;  // 0=list, 1=filters(0..2), 2=equipped slots(0..2), 3=driver pill, 4=right actions
    int blades_sub_cursor = 0;
    int field_subzone = 0;   // 0=skill list, 1=mode pills(0..2)
    int field_sub_cursor = 0;
    int presets_subzone = 0; // 0=slot list, 1=right action bar(0..4)
    int presets_sub_cursor = 0;
    int presets_last_click_slot = -1;
    double presets_last_click_sec = 0.0;
    int inv_subzone = 0;     // 0=list, 1=toolbar(0..5), 2=right actions(0..3)
    int inv_sub_cursor = 0;
    int logos_subzone = 0;   // 0=digits/list, 1=boundary toggle, 2=right stack controls(0..6)
    int logos_sub_cursor = 0;

    void reset_subzones() {
        form_subzone = form_sub_cursor = 0;
        blades_subzone = blades_sub_cursor = 0;
        field_subzone = field_sub_cursor = 0;
        presets_subzone = presets_sub_cursor = 0;
        inv_subzone = inv_sub_cursor = 0;
        logos_subzone = logos_sub_cursor = 0;
    }

    uint64_t last_progress_rev = UINT64_MAX;
    uint64_t last_impact_sig = 0;
    double last_now_sec = 0.0;
    theme::BackdropCache backdrop{};
};

ShellModuleState& mod() {
    static ShellModuleState s;
    return s;
}

shell::Rect2D to_r2(const Rect& r) { return {r.x, r.y, r.w, r.h}; }
Rect to_gfx(const shell::Rect2D& r) { return {r.x, r.y, r.w, r.h}; }

void sync_status_bridge(bool active, bool presets = false) {
    xc2::inventory::status_active(active, presets);
}

std::filesystem::path current_save_root_path() {
    std::string root = nxrt::services::save_dir();
    if (root.empty()) root = nxrt::config_get_str("fs", "save_dir", "work/save");
    return root.empty() ? std::filesystem::path{} : saves::logic::u8_to_path(root);
}

std::filesystem::path current_party_presets_path(bool is_torna) {
    const char* fname = is_torna ? "alvis_party_presets_ira.json" : "alvis_party_presets.json";
    const auto codex_dir = xc2::inventory::shell_save_codex_dir();
    if (!codex_dir.empty()) return codex_dir / fname;
    const auto root = current_save_root_path();
    return root.empty() ? std::filesystem::path{} : (codex::codex_root_for(root) / fname);
}

logos_ui::LogosGateState map_logos_gate(logos::Gate g) {
    switch (g) {
        case logos::Gate::Unsupported: return logos_ui::LogosGateState::Unsupported;
        case logos::Gate::NoField:     return logos_ui::LogosGateState::NoField;
        case logos::Gate::Busy:        return logos_ui::LogosGateState::Busy;
        case logos::Gate::Cheats:      return logos_ui::LogosGateState::Cheats;
        case logos::Gate::Ready:       return logos_ui::LogosGateState::Ready;
    }
    return logos_ui::LogosGateState::Unsupported;
}

logos_ui::GoldSnapshotView build_gold_snapshot_view() {
    const auto snap = logos::panel.snapshot();
    logos_ui::GoldSnapshotView out{};
    out.gate = map_logos_gate(snap.gate);
    out.live_epoch = snap.live.epoch;
    out.live_gold = snap.live.value;
    out.live_writable = snap.live.writable;
    out.disk_valid = snap.disk.base_header_valid;
    out.disk_gold = snap.disk.gold;
    out.disk_chapter = snap.disk.chapter;
    out.disk_lead_level = snap.disk.lead_level;
    out.progress_valid = snap.progress;
    out.chapter = snap.chapter;
    out.party_count = snap.party;
    out.chips_count = snap.chips;
    out.pouch_count = snap.pouch;
    out.target = snap.target;
    out.digit = snap.digit;
    out.status = snap.status;
    out.has_plan = snap.has_plan;
    out.plan_target = snap.plan_target;
    out.plan_undo = snap.plan_undo;
    out.has_inverse = snap.has_inverse;
    out.backup_failed = snap.backup_failed;
    out.remaining_sec = snap.remaining_sec;
    return out;
}

uint64_t plan_signature(const std::optional<formation::Plan>& p, bool db_loaded) {
    if (!p) return 0u;
    uint64_t h = p->epoch * 1315423911ull;
    h ^= (static_cast<uint64_t>(p->from) << 8) | static_cast<uint64_t>(p->to);
    h ^= db_loaded ? 0x55AA55AAull : 0x11223344ull;
    return h ? h : 1u;
}

void rebuild_blades_and_field_locked(ShellModuleState& s, const guide::CodexStore& store) {
    // Keep active_driver pinned to a present base-game Driver.
    uint16_t drv = s.blade_edit.active_driver();
    bool drv_present = false;
    uint16_t first_drv = 0;
    for (auto id : s.live_snap.roster.members) {
        if (!id) continue;
        if (!first_drv) first_drv = id;
        if (id == drv) drv_present = true;
    }
    if (!drv_present && first_drv) {
        s.blade_edit.set_driver(first_drv);
        drv = first_drv;
    }

    s.blade_rows.clear();
    s.blade_actions.clear();
    if (store.loaded && drv && s.live_snap.valid) {
        auto all = guide::blades::collect(store.index, s.live_snap, drv);
        const auto& flt = s.blade_edit.filter();
        for (auto& r : all) {
            if (flt.accepts(r)) s.blade_rows.push_back(std::move(r));
        }
        if (!s.blade_rows.empty()) {
            const int sel = std::clamp(s.blade_edit.selected_row(), 0, static_cast<int>(s.blade_rows.size()) - 1);
            const auto& row = s.blade_rows[static_cast<size_t>(sel)];
            s.blade_actions = blades_ui::collect_blade_actions(s.blade_gate, drv, row);
            s.blade_edit.set_action_cursor(s.blade_edit.action_cursor(), static_cast<int>(s.blade_actions.size()));
            s.blade_edit.model_gate().on_selection_changed(row.id, false, s.last_now_sec);
        }
    }

    s.field_skill_ids.clear();
    s.field_links.clear();
    if (store.loaded && s.live_snap.valid) {
        s.field_report = guide::field::analyze(store.index, s.live_snap);
        s.field_skill_ids = blades_ui::collect_field_skill_ids(s.field_report, s.field_state.mode);
        if (!s.field_skill_ids.empty()) {
            const int sel = std::clamp(s.field_state.selected_row, 0, static_cast<int>(s.field_skill_ids.size()) - 1);
            const uint32_t sid = s.field_skill_ids[static_cast<size_t>(sel)];
            const auto& sk = s.field_report.skills.at(sid);
            for (const auto& src : sk.sources) {
                for (const auto& bl : store.index.showcase.blades) {
                    if (bl.id != src.blade || (!s.live_snap.is_torna && bl.torna) ||
                        bl.group == guide::world::BladeGroup::Common) continue;
                    if (store.blade_unlock(bl).unlocked && store.index.affinity.by_blade.contains(bl.id)) {
                        s.field_links.push_back({guide::FieldLinkKind::Blade, bl.id});
                    }
                    break;
                }
            }
            auto uses = guide::visible_field_links(sid);
            s.field_links.insert(s.field_links.end(), uses.begin(), uses.end());
        }
    } else {
        s.field_report = {};
    }
}

void rebuild_character_data_locked(ShellModuleState& s, const guide::CodexStore& store) {
    auto& d = s.char_data;
    d.party_drivers.clear();
    for (auto id : s.live_snap.roster.members) {
        if (id) d.party_drivers.push_back(id);
    }
    if (d.party_drivers.empty()) {
        for (auto id : s.live_snap.active_party_drivers) {
            if (id) d.party_drivers.push_back(id);
        }
    }
    uint16_t drv = s.char_ctrl.active_driver();
    if (!d.party_drivers.empty() &&
        std::find(d.party_drivers.begin(), d.party_drivers.end(), drv) == d.party_drivers.end()) {
        drv = d.party_drivers.front();
        s.char_ctrl.set_driver(drv);
    }
    d.driver_id = drv ? drv : 1u;
    d.unlocked_blade_slots = s.live_snap.unlocked_slots ? s.live_snap.unlocked_slots : 1u;
    d.driver_level = 0;
    d.driver_class_zh.clear();
    d.driver_class_en.clear();
    d.driver_stats = {};
    d.engaged_blades = {};
    d.lead_blade_slot = 0;
    d.driver_std_unlocked = 0;
    d.driver_std_total = 0;
    d.driver_hid_unlocked = 0;
    d.driver_hid_total = 0;
    d.driver_affinity_skills.clear();
    d.arts_weapon_zh.clear();
    d.arts_weapon_en.clear();
    d.arts_weapon_type = 0;
    d.arts_wp = 0;
    d.arts_weapon_types.clear();
    for (auto& p : d.pouches) p = {};

    uint8_t real_acc_unlocked = s.live_snap.ng_plus ? 3u : 2u;
    if (const auto dit = s.live_snap.driver_status.find(d.driver_id); dit != s.live_snap.driver_status.end()) {
        d.driver_level = dit->second.level;
        d.driver_stats = dit->second.base_stats;
        d.engaged_blades = dit->second.blades;
        if (dit->second.acc_unlocked > 0u) {
            real_acc_unlocked = dit->second.acc_unlocked;
        }
        if (store.loaded) {
            if (const auto* job = guide::blades::driver_class(store.index, s.live_snap, dit->second)) {
                d.driver_class_zh = job->cn;
                d.driver_class_en = job->en;
            }
        }
        // Pouch slots 0..2 (respecting per-slot native unlock flag: story lock / Pouch Expansion Kit / NG+)
        for (size_t i = 0; i < 3; ++i) {
            const auto& ps = dit->second.pouch[i];
            auto& out = d.pouches[i];
            out = {};
            out.unlocked = ps.unlocked;
            out.item_id = ps.item_id;
            if (ps.item_id && store.loaded) {
                if (const auto pit = store.index.shops.pouch_items.find(ps.item_id);
                    pit != store.index.shops.pouch_items.end()) {
                    out.name_zh = pit->second.name.cn;
                    out.name_en = pit->second.name.en;
                    out.sub_zh = pit->second.effects.cn;
                    out.sub_en = pit->second.effects.en;
                    const uint32_t pcat = pit->second.cat_idx ? static_cast<uint32_t>(pit->second.cat_idx) + 11u : 0u;
                    out.icon_cell = theme::all_item_cell(10u, pcat);
                }
            }
            if (ps.item_id && out.icon_cell < 0) {
                const uint32_t pcat = (s.gear_snap.catalog && s.gear_snap.catalog->contains(ps.item_id))
                                          ? s.gear_snap.catalog->at(ps.item_id).icon_id
                                          : 0u;
                out.icon_cell = theme::all_item_cell(10u, pcat);
            }
            if (out.item_id && out.name_zh.empty()) {
                out.name_zh = "收纳包 #" + std::to_string(out.item_id);
                out.name_en = "Pouch #" + std::to_string(out.item_id);
            }
        }
        // Driver Affinity Chart growth entries (Standard Chart [0..4] + NG+ Hidden Chart [5..9])
        for (size_t br = 0; br < dit->second.skill_branches.size(); ++br) {
            const auto& branch = dit->second.skill_branches[br];
            const bool is_hidden = (br >= 5u);
            for (size_t k = 0; k < 3u; ++k) {
                const uint16_t sid = branch.skills[k];
                if (!sid) continue;
                if (is_hidden) ++d.driver_hid_total;
                else ++d.driver_std_total;
                if (k >= branch.unlocked) continue;
                if (is_hidden) ++d.driver_hid_unlocked;
                else ++d.driver_std_unlocked;

                character_ui::DriverAffinitySkillView sv{};
                sv.skill_id = sid;
                sv.hidden_chart = is_hidden;
                if (store.loaded && store.index.driver_skills.contains(sid)) {
                    const auto& info = store.index.driver_skills.at(sid);
                    sv.name_zh = info.name.cn;
                    sv.name_en = info.name.en;
                    sv.effect_zh = info.effect.cn;
                    sv.effect_en = info.effect.en;
                }
                if (sv.name_zh.empty()) {
                    sv.name_zh = "能力 #" + std::to_string(sid);
                    sv.name_en = "Skill #" + std::to_string(sid);
                }
                d.driver_affinity_skills.push_back(std::move(sv));
            }
        }
    }
    if (d.driver_id < s.live_snap.roster.gear.size()) {
        const auto& g = s.live_snap.roster.gear[d.driver_id];
        if (!d.engaged_blades[0] && !d.engaged_blades[1] && !d.engaged_blades[2]) {
            d.engaged_blades = {g.blades[0], g.blades[1], g.blades[2]};
        }
        d.lead_blade_slot = static_cast<uint8_t>(s.live_snap.roster.normal_lead(d.driver_id));
    }

    // Accessories 0..2 from shared gear snapshot & live unlocked count (+0x55f / Torna +0x573 + Charm +0x5a0)
    for (size_t i = 0; i < 3; ++i) {
        d.accessories[i] = {};
        d.accessories[i].unlocked = s.live_snap.is_torna ? (i < real_acc_unlocked || i == 2u) : (i < real_acc_unlocked);
    }
    if (s.gear_snap.equipped_slots) {
        for (const auto& es : *s.gear_snap.equipped_slots) {
            if (es.owner_id != d.driver_id) continue;
            size_t slot_dst = 99u;
            if (es.kind == ::alvis::loadout::SlotKind::Accessory && es.slot_index < (s.live_snap.is_torna ? 2u : 3u)) {
                slot_dst = es.slot_index;
            } else if (s.live_snap.is_torna && es.kind == ::alvis::loadout::SlotKind::Charm && es.slot_index == 0u) {
                slot_dst = 2u;
            }
            if (slot_dst < 3u) {
                auto& dst = d.accessories[slot_dst];
                dst.unlocked = true;
                dst.item_id = es.item_id;
                dst.icon_cell = es.item_id ? theme::all_item_cell(2u, 0u) : -1;
                if (es.item_id && s.gear_snap.catalog && s.gear_snap.catalog->contains(es.item_id)) {
                    const auto& it = s.gear_snap.catalog->at(es.item_id);
                    dst.icon_cell = theme::all_item_cell(2u, it.icon_id);
                    dst.rarity = static_cast<uint8_t>(it.rarity);
                    dst.name_zh = it.name.cn;
                    dst.name_en = it.name.en;
                    dst.sub_zh = it.effect.cn;
                    dst.sub_en = it.effect.en;
                }
            }
        }
    }

    // Driver Arts & WP summary (collect all learned weapon types; default to lead Blade weapon type)
    d.arts_summary_zh.clear();
    d.arts_summary_en.clear();
    if (const auto dit = s.live_snap.driver_status.find(d.driver_id); dit != s.live_snap.driver_status.end() && store.loaded) {
        for (const auto& [wt, slots] : dit->second.arts) {
            if (store.index.arts_by_weapon.contains({d.driver_id, wt}) && dit->second.wp.contains(wt)) {
                d.arts_weapon_types.push_back(wt);
            }
        }
        uint8_t lead_wt = 0;
        const uint16_t lead_bid = d.engaged_blades[std::clamp<size_t>(d.lead_blade_slot, 0, 2)];
        if (const auto bit = s.live_snap.blade_status.find(lead_bid); bit != s.live_snap.blade_status.end()) {
            lead_wt = bit->second.weapon_type;
        }
        uint8_t active_wt = s.char_ctrl.arts_weapon_type();
        if (!active_wt || std::find(d.arts_weapon_types.begin(), d.arts_weapon_types.end(), active_wt) == d.arts_weapon_types.end()) {
            if (lead_wt && std::find(d.arts_weapon_types.begin(), d.arts_weapon_types.end(), lead_wt) != d.arts_weapon_types.end()) {
                active_wt = lead_wt;
            } else if (!d.arts_weapon_types.empty()) {
                active_wt = d.arts_weapon_types.front();
            } else {
                active_wt = lead_wt;
            }
            if (active_wt) s.char_ctrl.set_arts_weapon_type(active_wt);
        }
        d.arts_weapon_type = active_wt;
        if (active_wt && store.index.wpn_type_names.contains(active_wt)) {
            d.arts_weapon_zh = store.index.wpn_type_names.at(active_wt).cn;
            d.arts_weapon_en = store.index.wpn_type_names.at(active_wt).en;
        }
        if (active_wt && dit->second.wp.contains(active_wt)) {
            d.arts_wp = dit->second.wp.at(active_wt);
        }
        if (active_wt && dit->second.arts.contains(active_wt)) {
            for (auto aid : dit->second.arts.at(active_wt)) {
                if (!aid || !store.index.driver_arts.contains(aid)) continue;
                const uint8_t lv = (aid < dit->second.art_levels.size()) ? dit->second.art_levels[aid] : 0u;
                const std::string suf = lv ? (" Lv." + std::to_string(lv)) : "";
                if (!d.arts_summary_zh.empty()) { d.arts_summary_zh += " · "; d.arts_summary_en += " · "; }
                d.arts_summary_zh += store.index.driver_arts.at(aid).cn + suf;
                d.arts_summary_en += store.index.driver_arts.at(aid).en + suf;
            }
        }
    }
    if (d.arts_summary_zh.empty()) {
        d.arts_summary_zh = "查看并调整当前武器武技与 WP";
        d.arts_summary_en = "Configure weapon Arts & WP upgrades";
    }

    // Independent Blade Detail data
    const uint16_t bid = s.char_ctrl.active_blade();
    d.blade_id = bid;
    d.blade_owner_driver = s.char_ctrl.return_context().valid ? s.char_ctrl.return_context().driver_id : d.driver_id;
    d.blade_owner_slot = s.char_ctrl.return_context().valid ? s.char_ctrl.return_context().blade_slot : 0;
    d.core_chip = {};
    for (auto& ax : d.aux_cores) ax = {};
    d.wpn_atk = 0; d.wpn_crit = 0; d.wpn_block = 0;
    d.wpn_name_zh.clear(); d.wpn_name_en.clear();
    d.blade_field_skills_zh.clear(); d.blade_field_skills_en.clear();
    d.affinity_summary_zh = "打开世界百科查看完整牵绊圆环";
    d.affinity_summary_en = "Open World Codex for full Affinity Chart";

    if (bid) {
        if (const auto bit = s.live_snap.blade_status.find(bid); bit != s.live_snap.blade_status.end()) {
            d.blade_element = bit->second.element ? bit->second.element : 1u;
            d.blade_weapon_type = bit->second.weapon_type ? bit->second.weapon_type : 1u;
            if (store.loaded) {
                d.blade_role = guide::blades::role(store.index, bid, bit->second);
                if (bit->second.wpn_id && store.index.weapon_stats.contains(bit->second.wpn_id)) {
                    const auto& ws = store.index.weapon_stats.at(bit->second.wpn_id);
                    d.wpn_atk = ws.damage;
                    d.wpn_crit = static_cast<uint8_t>(ws.crit_rate);
                    d.wpn_block = static_cast<uint8_t>(ws.guard_rate);
                    d.wpn_name_zh = ws.name.cn;
                    d.wpn_name_en = ws.name.en;
                    d.core_chip.item_id = ws.chip_id;
                    d.core_chip.name_zh = ws.chip_name.cn.empty() ? ws.name.cn : ws.chip_name.cn;
                    d.core_chip.name_en = ws.chip_name.en.empty() ? ws.name.en : ws.chip_name.en;
                    d.core_chip.sub_zh = "攻击 " + std::to_string(ws.damage) + " · 暴击 " + std::to_string(ws.crit_rate) + "%";
                    d.core_chip.sub_en = "ATK " + std::to_string(ws.damage) + " · Crit " + std::to_string(ws.crit_rate) + "%";
                }
                for (const auto& fs : bit->second.field_skills) {
                    if (!fs.id || !fs.level) continue;
                    d.blade_field_skills_zh.push_back(
                        blades_ui::detail::resolve_field_skill_name(&store.index, fs.id, false) + " Lv." + std::to_string(fs.level));
                    d.blade_field_skills_en.push_back(
                        blades_ui::detail::resolve_field_skill_name(&store.index, fs.id, true) + " Lv." + std::to_string(fs.level));
                }
            }
        }
        if (s.gear_snap.equipped_slots) {
            for (const auto& es : *s.gear_snap.equipped_slots) {
                if (es.owner_id == bid && es.kind == ::alvis::loadout::SlotKind::AuxCore && es.slot_index < 3) {
                    auto& dst = d.aux_cores[es.slot_index];
                    dst.unlocked = true;
                    dst.item_id = es.item_id;
                    dst.icon_cell = es.item_id ? theme::all_item_cell(3u, 0u) : -1;
                    if (es.item_id && s.gear_snap.catalog && s.gear_snap.catalog->contains(es.item_id)) {
                        const auto& it = s.gear_snap.catalog->at(es.item_id);
                        dst.rarity = static_cast<uint8_t>(it.rarity);
                        dst.name_zh = it.name.cn;
                        dst.name_en = it.name.en;
                        dst.sub_zh = it.effect.cn;
                        dst.sub_en = it.effect.en;
                    }
                }
            }
        }
    }

    // Populate candidate list & honest comparison report for active slot when modal/picking.
    d.candidates.clear();
    d.compare = {};
    const auto exp = s.char_ctrl.active_expansion_mode();
    if (exp != character_ui::CandidateExpansionMode::None) {
        const bool is_drv = (s.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview);
        character_ui::CandidateEntry current{};
        std::string slot_zh, slot_en;

        if (is_drv && character_ui::driver_accessory_slot_index(s.char_ctrl.driver_slot()) >= 0) {
            const int si = character_ui::driver_accessory_slot_index(s.char_ctrl.driver_slot());
            const bool is_charm = s.live_snap.is_torna && si == 2;
            slot_zh = is_charm ? "武器护符" : ("饰品 0" + std::to_string(si + 1));
            slot_en = is_charm ? "Vanguard Charm" : ("Accessory 0" + std::to_string(si + 1));
            const auto& eq = d.accessories[static_cast<size_t>(si)];
            current.item_id = eq.item_id;
            current.name_zh = eq.name_zh; current.name_en = eq.name_en;
            current.effect_zh = eq.sub_zh; current.effect_en = eq.sub_en;
            if (eq.item_id && s.gear_snap.catalog && s.gear_snap.catalog->contains(eq.item_id)) {
                const auto& it = s.gear_snap.catalog->at(eq.item_id);
                bool pct = false;
                current.stat_index = character_ui::parse_reliable_stat_index(it.effect_key_en, pct);
                current.stat_is_percent = pct;
                current.stat_value = it.has_effect_value ? static_cast<int32_t>(std::lround(it.effect_value)) : 0;
            }
            if (eq.item_id && !is_charm) {
                character_ui::CandidateEntry un{};
                un.kind = character_ui::CandidateActionKind::EquipGearSlot;
                un.item_id = 0;
                un.name_zh = "卸下当前饰品"; un.name_en = "Unequip Accessory";
                d.candidates.push_back(std::move(un));
            }
            if (s.gear_snap.catalog && s.gear_snap.stock) {
                const int sm = s.char_ctrl.sort_mode() % 5;
                ::alvis::bag::Query q{};
                q.category = 2u;
                q.filter = s.char_ctrl.spare_only() ? ::alvis::bag::Filter::Spare : ::alvis::bag::Filter::Owned;
                q.sort = sm == 0 ? ::alvis::bag::Sort::Newest
                         : sm == 1 ? ::alvis::bag::Sort::Owner
                         : sm == 2 ? ::alvis::bag::Sort::EffectDesc
                         : sm == 3 ? ::alvis::bag::Sort::Rarity
                                   : ::alvis::bag::Sort::Name;
                q.english = ui::hub_english();
                const auto resolve_owner = [&](uint32_t oid, bool en_lang) -> std::string {
                    return inventory_ui::detail::resolve_wearer_name(
                        store.loaded ? &store.index : nullptr, s.live_snap, oid, en_lang);
                };
                const size_t first_item_idx = d.candidates.size();
                const auto ids = ::alvis::bag::search(*s.gear_snap.catalog, *s.gear_snap.stock, q, {}, {});
                for (uint32_t iid : ids) {
                    const auto& it = s.gear_snap.catalog->at(iid);
                    if (is_charm) {
                        if (it.armor_type != 2u) continue;
                        if (it.equip_driver && it.equip_driver != d.driver_id) continue;
                    } else if (it.armor_type == 2u) {
                        continue;
                    }
                    const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, iid);
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::EquipGearSlot;
                    ce.item_id = iid;
                    ce.icon_cell = theme::all_item_cell(2u, it.icon_id);
                    ce.count = st.copies ? st.copies : st.count;
                    ce.equipped = st.equipped;
                    ce.rarity = static_cast<uint8_t>(it.rarity);
                    ce.is_current = (iid == eq.item_id);
                    ce.owners = ::alvis::bag::sorted_owners(st);
                    if (!ce.owners.empty()) {
                        ce.owners_zh = ::alvis::bag::format_owners(
                            ce.owners, [&](uint32_t ow) { return resolve_owner(ow, false); }, "·", 4);
                        ce.owners_en = ::alvis::bag::format_owners(
                            ce.owners, [&](uint32_t ow) { return resolve_owner(ow, true); }, "·", 4);
                    }
                    if (st.equipped >= ce.count && !ce.owners.empty()) {
                        for (uint32_t ow : ce.owners) {
                            if (ow != d.driver_id) {
                                ce.conflict_owner = ow;
                                ce.conflict_owner_zh = resolve_owner(ow, false);
                                ce.conflict_owner_en = resolve_owner(ow, true);
                                break;
                            }
                        }
                    }
                    ce.name_zh = it.name.cn; ce.name_en = it.name.en;
                    ce.effect_zh = it.effect.cn; ce.effect_en = it.effect.en;
                    bool pct = false;
                    ce.stat_index = character_ui::parse_reliable_stat_index(it.effect_key_en, pct);
                    ce.stat_is_percent = pct;
                    ce.stat_value = it.has_effect_value ? static_cast<int32_t>(std::lround(it.effect_value)) : 0;
                    d.candidates.push_back(std::move(ce));
                }
                // Option C combined ordering: outside explicit By-Owner sort, keep directly usable/spare gear first,
                // and order wholly occupied-by-others items cleanly by ascending Driver ID -> Blade ID.
                if (sm != 1 && d.candidates.size() > first_item_idx + 1u) {
                    std::stable_sort(d.candidates.begin() + static_cast<std::ptrdiff_t>(first_item_idx),
                                     d.candidates.end(),
                                     [](const character_ui::CandidateEntry& a, const character_ui::CandidateEntry& b) {
                                         const bool a_occ = (a.conflict_owner != 0u && !a.is_current);
                                         const bool b_occ = (b.conflict_owner != 0u && !b.is_current);
                                         if (a_occ != b_occ) return !a_occ;
                                         if (a_occ && b_occ && a.owners != b.owners) return a.owners < b.owners;
                                         return false;
                                     });
                }
            }
        } else if (!is_drv && character_ui::blade_aux_slot_index(s.char_ctrl.blade_slot()) >= 0) {
            const int si = character_ui::blade_aux_slot_index(s.char_ctrl.blade_slot());
            slot_zh = "辅助核心 0" + std::to_string(si + 1);
            slot_en = "Aux Core 0" + std::to_string(si + 1);
            const auto& eq = d.aux_cores[static_cast<size_t>(si)];
            current.item_id = eq.item_id;
            current.name_zh = eq.name_zh; current.name_en = eq.name_en;
            current.effect_zh = eq.sub_zh; current.effect_en = eq.sub_en;
            if (eq.item_id) {
                character_ui::CandidateEntry un{};
                un.kind = character_ui::CandidateActionKind::EquipGearSlot;
                un.item_id = 0;
                un.name_zh = "卸下当前辅助核心"; un.name_en = "Unequip Aux Core";
                d.candidates.push_back(std::move(un));
            }
            if (s.gear_snap.catalog && s.gear_snap.stock) {
                const int sm = s.char_ctrl.sort_mode() % 5;
                ::alvis::bag::Query q{};
                q.category = 3u;
                q.filter = s.char_ctrl.spare_only() ? ::alvis::bag::Filter::Spare : ::alvis::bag::Filter::Owned;
                q.sort = sm == 0 ? ::alvis::bag::Sort::Newest
                         : sm == 1 ? ::alvis::bag::Sort::Owner
                         : sm == 2 ? ::alvis::bag::Sort::EffectDesc
                         : sm == 3 ? ::alvis::bag::Sort::Rarity
                                   : ::alvis::bag::Sort::Name;
                q.english = ui::hub_english();
                const auto resolve_owner = [&](uint32_t oid, bool en_lang) -> std::string {
                    return inventory_ui::detail::resolve_wearer_name(
                        store.loaded ? &store.index : nullptr, s.live_snap, oid, en_lang);
                };
                const size_t first_item_idx = d.candidates.size();
                const auto ids = ::alvis::bag::search(*s.gear_snap.catalog, *s.gear_snap.stock, q, {}, {});
                for (uint32_t iid : ids) {
                    const auto& it = s.gear_snap.catalog->at(iid);
                    const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, iid);
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::EquipGearSlot;
                    ce.item_id = iid;
                    ce.icon_cell = theme::all_item_cell(3u, 0u);
                    ce.count = st.copies ? st.copies : st.count;
                    ce.equipped = st.equipped;
                    ce.rarity = static_cast<uint8_t>(it.rarity);
                    ce.is_current = (iid == eq.item_id);
                    ce.owners = ::alvis::bag::sorted_owners(st);
                    if (!ce.owners.empty()) {
                        ce.owners_zh = ::alvis::bag::format_owners(
                            ce.owners, [&](uint32_t ow) { return resolve_owner(ow, false); }, "·", 4);
                        ce.owners_en = ::alvis::bag::format_owners(
                            ce.owners, [&](uint32_t ow) { return resolve_owner(ow, true); }, "·", 4);
                    }
                    if (st.equipped >= ce.count && !ce.owners.empty()) {
                        for (uint32_t ow : ce.owners) {
                            if (ow != d.blade_id) {
                                ce.conflict_owner = ow;
                                ce.conflict_owner_zh = resolve_owner(ow, false);
                                ce.conflict_owner_en = resolve_owner(ow, true);
                                break;
                            }
                        }
                    }
                    ce.name_zh = it.name.cn; ce.name_en = it.name.en;
                    ce.effect_zh = it.effect.cn; ce.effect_en = it.effect.en;
                    d.candidates.push_back(std::move(ce));
                }
                if (sm != 1 && d.candidates.size() > first_item_idx + 1u) {
                    std::stable_sort(d.candidates.begin() + static_cast<std::ptrdiff_t>(first_item_idx),
                                     d.candidates.end(),
                                     [](const character_ui::CandidateEntry& a, const character_ui::CandidateEntry& b) {
                                         const bool a_occ = (a.conflict_owner != 0u && !a.is_current);
                                         const bool b_occ = (b.conflict_owner != 0u && !b.is_current);
                                         if (a_occ != b_occ) return !a_occ;
                                         if (a_occ && b_occ && a.owners != b.owners) return a.owners < b.owners;
                                         return false;
                                     });
                }
            }
        } else if (!is_drv && s.char_ctrl.blade_slot() == character_ui::BladeRingSlot::CoreChip) {
            slot_zh = "核心晶片";
            slot_en = "Core Chip";
            current.has_weapon_stats = true;
            current.wpn_atk = d.wpn_atk;
            current.wpn_crit = d.wpn_crit;
            current.wpn_block = d.wpn_block;
            current.name_zh = d.core_chip.name_zh;
            current.name_en = d.core_chip.name_en;
            current.effect_zh = d.core_chip.sub_zh;
            current.effect_en = d.core_chip.sub_en;
            if (store.loaded && s.gear_snap.stock) {
                for (const auto& [wid, ws] : store.index.weapon_stats) {
                    if (ws.wpn_type != d.blade_weapon_type || !ws.chip_id) continue;
                    const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, ws.chip_id);
                    if (!st.count) continue;
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::ApplyCoreChip;
                    ce.item_id = ws.chip_id;
                    ce.icon_cell = theme::all_item_cell(1u, 0u);
                    ce.count = st.count;
                    ce.consumable = true;
                    ce.has_weapon_stats = true;
                    ce.preview_wpn_id = static_cast<uint16_t>(wid);
                    ce.wpn_atk = ws.damage;
                    ce.wpn_crit = static_cast<uint8_t>(ws.crit_rate);
                    ce.wpn_block = static_cast<uint8_t>(ws.guard_rate);
                    ce.art_weapon_type = d.blade_weapon_type;
                    ce.acquire_meta = st.latest_meta;
                    ce.acquire_serial = st.latest_serial;
                    ce.is_current = (ws.chip_id == d.core_chip.item_id);
                    ce.name_zh = ws.chip_name.cn.empty() ? ws.name.cn : ws.chip_name.cn;
                    ce.name_en = ws.chip_name.en.empty() ? ws.name.en : ws.chip_name.en;
                    ce.effect_zh = "攻击 " + std::to_string(ws.damage) + " · 暴击 " + std::to_string(ws.crit_rate) +
                                   "% · 格挡 " + std::to_string(ws.guard_rate) + "%";
                    ce.effect_en = "ATK " + std::to_string(ws.damage) + " · Crit " + std::to_string(ws.crit_rate) +
                                   "% · Block " + std::to_string(ws.guard_rate) + "%";
                    d.candidates.push_back(std::move(ce));
                }
                const int sm = s.char_ctrl.sort_mode() % 4;
                std::stable_sort(d.candidates.begin(), d.candidates.end(), [&](const auto& a, const auto& b) {
                    if (sm == 0) {
                        if (a.acquire_meta != b.acquire_meta) return a.acquire_meta > b.acquire_meta;
                        if (a.acquire_serial != b.acquire_serial) return a.acquire_serial > b.acquire_serial;
                    } else if (sm == 1 || sm == 2) {
                        if (a.wpn_atk != b.wpn_atk) return a.wpn_atk > b.wpn_atk;
                    }
                    return a.name(ui::hub_english()) < b.name(ui::hub_english());
                });
            }
        } else if (is_drv && character_ui::driver_pouch_slot_index(s.char_ctrl.driver_slot()) >= 0) {
            const int si = character_ui::driver_pouch_slot_index(s.char_ctrl.driver_slot());
            slot_zh = "收纳包 0" + std::to_string(si + 1);
            slot_en = "Pouch 0" + std::to_string(si + 1);
            const auto& eq = d.pouches[static_cast<size_t>(si)];
            current.item_id = eq.item_id;
            current.name_zh = eq.name_zh; current.name_en = eq.name_en;
            current.effect_zh = eq.sub_zh; current.effect_en = eq.sub_en;
            auto fill_pouch_prefs = [&](const guide::world::PouchItemEntry& pit, character_ui::CandidateEntry& dst) {
                using Match = guide::world::PouchPreferences::Match;
                auto add_match = [&](uint16_t oid, bool is_driver_id, Match m) {
                    if (m == Match::None) return;
                    const std::string nzh = is_driver_id
                        ? (shell::driver_name_fallback(oid, false) ? shell::driver_name_fallback(oid, false) : ("御刃者 #" + std::to_string(oid)))
                        : blades_ui::detail::resolve_blade_name(&store.index, s.live_snap, oid, false);
                    const std::string nen = is_driver_id
                        ? (shell::driver_name_fallback(oid, true) ? shell::driver_name_fallback(oid, true) : ("Driver #" + std::to_string(oid)))
                        : blades_ui::detail::resolve_blade_name(&store.index, s.live_snap, oid, true);
                    auto& dz = (m == Match::Item) ? dst.pouch_fav_zh : dst.pouch_cat_zh;
                    auto& de = (m == Match::Item) ? dst.pouch_fav_en : dst.pouch_cat_en;
                    if (!dz.empty()) dz += "、";
                    if (!de.empty()) de += ", ";
                    dz += nzh;
                    de += nen;
                    dst.pouch_fav_score = static_cast<uint8_t>((std::min<int>)(255, dst.pouch_fav_score + (m == Match::Item ? 10 : 1)));
                };
                if (auto dit = store.index.driver_preferences.find(d.driver_id); dit != store.index.driver_preferences.end()) {
                    add_match(d.driver_id, true, dit->second.match(pit));
                }
                for (uint16_t bid : d.engaged_blades) {
                    if (!bid) continue;
                    Match m = Match::None;
                    if (auto bs = s.live_snap.blade_status.find(bid); bs != s.live_snap.blade_status.end()) {
                        m = bs->second.preferences.match(pit);
                    }
                    if (m == Match::None && s.live_snap.is_torna) {
                        const uint16_t hid = codex::torna_blade_to_hero_id(bid);
                        if (hid && store.index.driver_preferences.contains(hid)) {
                            m = store.index.driver_preferences.at(hid).match(pit);
                        }
                    }
                    add_match(bid, false, m);
                }
            };
            if (store.loaded) {
                if (eq.item_id) {
                    if (auto cur_pit = store.index.shops.pouch_items.find(eq.item_id);
                        cur_pit != store.index.shops.pouch_items.end()) {
                        fill_pouch_prefs(cur_pit->second, current);
                    }
                }
                for (const auto& [pid, pit] : store.index.shops.pouch_items) {
                    const uint32_t cnt = s.live_snap.pouch_owned_count(static_cast<uint16_t>(pid));
                    if (!cnt) continue;
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::ApplyPouchItem;
                    ce.item_id = pid;
                    const uint32_t pcat = pit.cat_idx ? static_cast<uint32_t>(pit.cat_idx) + 11u
                                                      : ((s.gear_snap.catalog && s.gear_snap.catalog->contains(pid))
                                                             ? s.gear_snap.catalog->at(pid).icon_id
                                                             : 0u);
                    ce.icon_cell = theme::all_item_cell(10u, pcat);
                    ce.count = cnt;
                    ce.consumable = true;
                    ce.is_current = (pid == eq.item_id);
                    ce.name_zh = pit.name.cn; ce.name_en = pit.name.en;
                    ce.effect_zh = pit.effects.cn; ce.effect_en = pit.effects.en;
                    ce.pouch_trust = pit.trust;
                    if (s.gear_snap.stock) {
                        const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, pid);
                        ce.acquire_meta = st.latest_meta;
                        ce.acquire_serial = st.latest_serial;
                    }
                    fill_pouch_prefs(pit, ce);
                    d.candidates.push_back(std::move(ce));
                }
                const int sm = s.char_ctrl.sort_mode() % 4;
                const bool en = ui::hub_english();
                std::stable_sort(d.candidates.begin(), d.candidates.end(), [&](const auto& a, const auto& b) {
                    if (sm == 0) {
                        if (a.pouch_fav_score != b.pouch_fav_score) return a.pouch_fav_score > b.pouch_fav_score;
                        if (a.acquire_meta != b.acquire_meta) return a.acquire_meta > b.acquire_meta;
                        if (a.acquire_serial != b.acquire_serial) return a.acquire_serial > b.acquire_serial;
                    } else if (sm == 1) {
                        if (a.acquire_meta != b.acquire_meta) return a.acquire_meta > b.acquire_meta;
                        if (a.acquire_serial != b.acquire_serial) return a.acquire_serial > b.acquire_serial;
                    } else if (sm == 2) {
                        if (a.pouch_trust != b.pouch_trust) return a.pouch_trust > b.pouch_trust;
                    }
                    return a.name(en) < b.name(en);
                });
            }
        } else if (is_drv && s.char_ctrl.driver_slot() == character_ui::DriverRingSlot::Arts) {
            slot_zh = "武技与 WP";
            slot_en = "Driver Arts & WP";
            if (const auto dit = s.live_snap.driver_status.find(d.driver_id);
                dit != s.live_snap.driver_status.end() && store.loaded && d.arts_weapon_type != 0u) {
                const uint8_t wt = d.arts_weapon_type;
                const auto grp_it = store.index.arts_by_weapon.find({d.driver_id, wt});
                const auto sl_it = dit->second.arts.find(wt);
                const auto wp_it = dit->second.wp.find(wt);
                if (grp_it != store.index.arts_by_weapon.end() && sl_it != dit->second.arts.end() &&
                    wp_it != dit->second.wp.end()) {
                    const auto& group = grp_it->second;
                    const auto& slots = sl_it->second;
                    const uint32_t wp = wp_it->second;
                    auto learned = [&](uint32_t aid) {
                        return aid && aid < dit->second.art_levels.size() &&
                               dit->second.art_levels[aid] >= 1u && dit->second.art_levels[aid] <= 5u &&
                               std::find(group.begin(), group.end(), aid) != group.end() &&
                               store.index.art_details.contains(aid);
                    };
                    std::vector<uint32_t> ordered;
                    bool slots_ok = true;
                    for (uint32_t aid : slots) {
                        if (!learned(aid) || std::find(ordered.begin(), ordered.end(), aid) != ordered.end()) {
                            slots_ok = false;
                            break;
                        }
                        ordered.push_back(aid);
                    }
                    if (slots_ok) {
                        for (uint32_t aid : group) {
                            if (learned(aid) && std::find(ordered.begin(), ordered.end(), aid) == ordered.end()) {
                                ordered.push_back(aid);
                            }
                        }
                        const uint8_t act = s.char_ctrl.arts_action();
                        for (size_t idx = 0; idx < ordered.size(); ++idx) {
                            const uint32_t aid = ordered[idx];
                            const uint8_t rank = dit->second.art_levels[aid];
                            const auto& det = store.index.art_details.at(aid);
                            const auto& cur_r = det.ranks[static_cast<size_t>(rank - 1u)];
                            const auto& nxt_r = det.ranks[static_cast<size_t>((std::min<unsigned>)(rank, 4u))];
                            const uint32_t cost = (rank < 5u) ? det.ranks[rank].cost : 0u;

                            character_ui::CandidateEntry ce{};
                            ce.kind = character_ui::CandidateActionKind::EquipOrUpgradeArt;
                            ce.item_id = aid;
                            ce.art_weapon_type = wt;
                            ce.art_rank = rank;
                            ce.art_wp = wp;
                            ce.art_wp_cost = cost;
                            ce.art_target_slot = act;
                            ce.art_equipped_slot = (idx < 3u) ? static_cast<int8_t>(idx) : int8_t(-1);
                            ce.art_combo_mask = det.combo_mask;
                            ce.art_power_before = cur_r.power;
                            ce.art_power_after = nxt_r.power;
                            ce.art_recast_before = cur_r.recast;
                            ce.art_recast_after = nxt_r.recast;
                            ce.art_before_slots = slots;
                            if (store.index.driver_arts.contains(aid)) {
                                ce.name_zh = store.index.driver_arts.at(aid).cn;
                                ce.name_en = store.index.driver_arts.at(aid).en;
                            } else {
                                ce.name_zh = "武技 #" + std::to_string(aid);
                                ce.name_en = "Art #" + std::to_string(aid);
                            }
                            ce.effect_zh = cur_r.effect.cn.empty() ? det.caption.cn : cur_r.effect.cn;
                            ce.effect_en = cur_r.effect.en.empty() ? det.caption.en : cur_r.effect.en;
                            ce.art_next_effect_zh = nxt_r.effect.cn.empty() ? det.caption.cn : nxt_r.effect.cn;
                            ce.art_next_effect_en = nxt_r.effect.en.empty() ? det.caption.en : nxt_r.effect.en;

                            const xc2::arts::Plan probe{1u, d.driver_id, wt, aid, rank, wp,
                                                        act == 3u ? cost : 0u, slots, act};
                            ce.art_can_apply = probe.valid();
                            if (!ce.art_can_apply) {
                                if (act < 3u && ce.art_equipped_slot == static_cast<int8_t>(act)) {
                                    ce.art_block_zh = "该武技已在当前槽位，按 [X] 切换其他槽位或升级";
                                    ce.art_block_en = "Already in this slot; press [X] for another slot or Upgrade.";
                                } else if (act == 3u && rank >= 5u) {
                                    ce.art_block_zh = "该武技已达满级 Lv.5，按 [X] 可切换槽位配置";
                                    ce.art_block_en = "Already at max Lv.5; press [X] to switch to slot assignment.";
                                } else if (act == 3u && wp > xc2::arts::MaxWP) {
                                    ce.art_block_zh = "WP 超过原版上限（已保护，不执行升级）";
                                    ce.art_block_en = "WP exceeds retail cap (upgrade blocked for safety).";
                                } else if (act == 3u && wp < cost) {
                                    ce.art_block_zh = "WP 不足（还差 " + std::to_string(cost - wp) + " WP）";
                                    ce.art_block_en = "Not enough WP (short by " + std::to_string(cost - wp) + ").";
                                } else {
                                    ce.art_block_zh = "当前操作不可用";
                                    ce.art_block_en = "Action unavailable.";
                                }
                            }
                            d.candidates.push_back(std::move(ce));
                        }
                    }
                }
            }
        }

        if (!d.candidates.empty()) {
            const int ci = std::clamp(s.char_ctrl.candidate_cursor(), 0, static_cast<int>(d.candidates.size()) - 1);
            d.compare = character_ui::compute_gear_compare(slot_zh, slot_en, current, d.candidates[static_cast<size_t>(ci)],
                                                           d.driver_stats);
        } else if (is_drv && s.char_ctrl.driver_slot() == character_ui::DriverRingSlot::Arts) {
            d.compare.valid = true;
            d.compare.slot_title_zh = slot_zh;
            d.compare.slot_title_en = slot_en;
        }
    }
}

void release_alvis_studio_locked(ShellModuleState& s) {
    if (s.studio_owned) {
        studio::set_subject_only(false);
        ui::shared_studio_viewport().release(ui::studio_logic::ViewportOwner::AlvisShell);
        s.studio_owned = false;
        s.active_studio_key.clear();
    }
    s.studio_stage_mode = 0;
    s.blade_edit.model_gate().reset();
    s.char_ctrl.model_gate().reset();
    s.blade_studio_tex = 0;
    s.char_data.studio_tex_handle = 0;
    s.char_data.studio_loading = false;
    s.char_data.studio_failed = false;
    s.char_vp_dragging = false;
    s.char_vp_panning = false;
}

void sync_alvis_studio_locked(ShellModuleState& s, const guide::CodexStore& store, float dt) {
    const bool want_blade_stage =
        s.open && s.ctrl.active_section() == shell::Section::Party &&
        s.party_subtab == blades_ui::PartySubTab::Blades && !s.blade_edit.is_modal() && !s.blade_rows.empty();
    const bool want_char_stage = s.open && s.ctrl.active_section() == shell::Section::Character;
    if (!want_blade_stage && !want_char_stage) {
        release_alvis_studio_locked(s);
        return;
    }

    const int desired_mode = want_blade_stage ? 1 : 2;
    if (!s.studio_owned) {
        ui::shared_studio_viewport().acquire(ui::studio_logic::ViewportOwner::AlvisShell, false);
        studio::set_active(true);
        studio::set_subject_only(true);
        studio::set_viewport_aspect(1.f);
        s.studio_owned = true;
        s.studio_stage_mode = 0;
        s.active_studio_key.clear();
    }
    if (s.studio_stage_mode != desired_mode) {
        // Switching between Party > Blades and Character clears the old key and resets the new stage's gate
        // so the previous section's model never bleeds over and returning to the same Driver always re-requests.
        s.studio_stage_mode = desired_mode;
        s.active_studio_key.clear();
        s.blade_studio_tex = 0;
        s.char_data.studio_tex_handle = 0;
        s.char_data.studio_failed = false;
        if (want_blade_stage) s.blade_edit.model_gate().reset();
        else s.char_ctrl.model_gate().reset();
    }
    studio::tick(dt);

    uint16_t target_id = 0;
    bool target_is_driver = false;
    uint16_t chip_wpn_id = 0;
    blades_ui::ModelRequestGate* gate_ptr = nullptr;

    if (want_blade_stage) {
        const int sel = std::clamp(s.blade_edit.selected_row(), 0, static_cast<int>(s.blade_rows.size()) - 1);
        target_id = s.blade_rows[static_cast<size_t>(sel)].id;
        target_is_driver = false;
        gate_ptr = &s.blade_edit.model_gate();
        const bool first_entry = (gate_ptr->desired_blade() == 0u);
        gate_ptr->on_selection_changed(target_id, false, s.last_now_sec, first_entry);
    } else {
        target_is_driver = (s.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview);
        target_id = target_is_driver ? s.char_data.driver_id : s.char_data.blade_id;
        chip_wpn_id = s.char_ctrl.preview_weapon_id(s.char_data.candidates);
        gate_ptr = &s.char_ctrl.model_gate();
        const uint16_t gate_key = static_cast<uint16_t>(
            (target_is_driver ? 0u : 0x8000u) | ((target_id ^ (chip_wpn_id << 3)) & 0x7FFFu));
        // Character tab requests immediately (no 180 ms list-scroll debounce) so cached GPU models show on frame 0.
        gate_ptr->on_selection_changed(gate_key, false, s.last_now_sec, /*immediate=*/true);
    }

    if (store.loaded && target_id && gate_ptr) {
        if (const auto ticket = gate_ptr->poll_request(s.last_now_sec)) {
            guide::FittingTarget ft{};
            if (target_is_driver) {
                for (size_t i = 0; i < store.index.showcase.drivers.size(); ++i) {
                    if (store.index.showcase.drivers[i].id == target_id) { ft = guide::FittingTarget::driver(i); break; }
                }
            } else {
                for (size_t i = 0; i < store.index.showcase.blades.size(); ++i) {
                    if (store.index.showcase.blades[i].id == target_id) { ft = guide::FittingTarget::blade(i); break; }
                }
            }
            if (ft.valid) {
                s.studio_fit.focus_target(store, ft,
                                          chip_wpn_id ? studio::WeaponStance::Drawn : studio::WeaponStance::Unarmed);
                const guide::world::WeaponEntry* chip_we = nullptr;
                if (chip_wpn_id) {
                    for (const auto& we : store.index.showcase.weapons) {
                        if (we.rsc_r == chip_wpn_id) { chip_we = &we; break; }
                    }
                }
                auto req = s.studio_fit.build_request(store, chip_we);
                if (!req.model_path.empty()) {
                    // Use the deterministic studio request key (without generation suffix) so revisiting
                    // Character / Blades hits ModelStudio's GPU LRU cache on frame 0 without re-uploading.
                    s.active_studio_key = req.key;
                    s.char_data.studio_failed = false;
                    // Use full-body framing on BOTH Party > Blades and Character so head & feet are never cropped.
                    studio::set_camera_preset(studio::CameraPreset::Full);
                    studio::request_model(req);
                } else {
                    s.active_studio_key.clear();
                    if (!want_blade_stage) s.char_data.studio_failed = true;
                }
            } else {
                s.active_studio_key.clear();
                if (!want_blade_stage) s.char_data.studio_failed = true;
            }
        }
    }

    const auto st_vp = studio::status();
    const bool ready_match = !st_vp.loading && st_vp.has_model && st_vp.tex_handle != 0u &&
                             !s.active_studio_key.empty() && st_vp.active_key == s.active_studio_key;
    if (want_blade_stage) {
        s.blade_studio_tex = ready_match ? st_vp.tex_handle : 0u;
    } else {
        s.char_data.studio_tex_handle = ready_match ? st_vp.tex_handle : 0u;
        s.char_data.studio_loading = st_vp.loading || (s.active_studio_key.empty() && !s.char_data.studio_failed);
        if (st_vp.failed && !s.active_studio_key.empty() && st_vp.active_key == s.active_studio_key) {
            s.char_data.studio_failed = true;
        }
    }
}

void finish_preset_look_locked(ShellModuleState& s, const guide::CodexStore& store) {
    if (!s.preset_look_draft || s.party_presets_ctrl.run_result() != formation::Result::Applied) return;
    auto draft = std::move(*s.preset_look_draft);
    s.preset_look_draft.reset();
    bool failed = true;
    const auto fit_sum = guide::fitting_room_summary();
    if (s.party_presets_ctrl.plan().epoch == xc2::inventory::status_epoch() &&
        !xc2::inventory::formation_menu_open() && !fit_sum.draft_dirty &&
        s.studio_fit.capture_team(store) == draft.applied &&
        s.studio_fit.valid_team(store, guide::fitting::active_look(draft.desired))) {
        std::string error;
        if (actions::apply_appearance(draft.build_apply_changes(), &error)) {
            s.studio_fit.team_draft.reset_from_applied(s.studio_fit.capture_team(store));
            failed = (guide::fitting::active_look(s.studio_fit.team_draft.applied) != guide::fitting::active_look(draft.desired));
        }
    }
    s.party_presets_ctrl.mark_look_result(failed);
}

void refresh_party_locked(ShellModuleState& s, bool force = false) {
    auto& store = guide::shared_codex_store();
    store.ensure_loading();
    const bool store_changed = store.poll_and_refresh(force);

    const uint64_t rev = saves::codex_progress_rev();
    const bool prog_changed = force || store_changed || rev != s.last_progress_rev;
    if (prog_changed) {
        s.last_progress_rev = rev;
        s.live_snap = saves::codex_progress_snapshot();
        s.party_vm = shell::build_party_view_model_with_names(
            s.live_snap, [&](uint16_t bid, bool en) {
                return blades_ui::detail::resolve_blade_name(store.loaded ? &store.index : nullptr, s.live_snap, bid, en);
            });
    }

    const bool menu_open = xc2::inventory::formation_menu_open();
    const uint64_t epoch = (s.live_snap.valid && s.live_snap.in_game && !menu_open)
                               ? xc2::inventory::status_epoch()
                               : 0u;
    const bool relaxed = epoch ? xc2::inventory::blade_relaxed(epoch) : false;

    s.live_gate.in_game = s.live_snap.valid && s.live_snap.in_game;
    s.live_gate.is_torna = s.live_snap.is_torna;
    s.live_gate.menu_open = menu_open;
    s.live_gate.epoch = epoch;
    s.live_gate.roster = s.live_snap.roster;

    s.blade_gate.in_game = s.live_gate.in_game;
    s.blade_gate.is_torna = s.live_gate.is_torna;
    s.blade_gate.menu_open = menu_open;
    s.blade_gate.epoch = epoch;
    s.blade_gate.native_relaxed = relaxed;
    s.blade_gate.roster = s.live_snap.roster;

    const auto native_res = (s.swap.is_pending() || s.blade_edit.is_pending())
                                ? xc2::inventory::formation_result()
                                : formation::Result::Idle;
    s.swap.sync_live(s.live_gate, s.swap.is_pending() ? native_res : s.swap.last_result(), s.last_now_sec);
    s.blade_edit.sync_live(s.blade_gate, s.blade_edit.is_pending() ? native_res : s.blade_edit.last_result(),
                           s.last_now_sec);

    if (prog_changed || s.party_subtab == blades_ui::PartySubTab::Blades ||
        s.party_subtab == blades_ui::PartySubTab::FieldSkills) {
        rebuild_blades_and_field_locked(s, store);
    }

    const auto sec = s.ctrl.active_section();

    if (sec == shell::Section::Character || prog_changed) {
        if (sec == shell::Section::Character) {
            s.gear_snap = xc2::inventory::gear_snapshot();
        }
        s.char_gate.in_game = s.live_gate.in_game;
        s.char_gate.is_torna = s.live_gate.is_torna;
        s.char_gate.menu_open = menu_open;
        s.char_gate.gear_ready = s.gear_snap.ready || (epoch != 0u);
        s.char_gate.epoch = s.gear_snap.epoch ? s.gear_snap.epoch : epoch;
        s.char_ctrl.sync_live(s.char_gate, s.last_now_sec);
        rebuild_character_data_locked(s, store);
    }

    // Track Fitting Room draft status & latest Character target for seamless zero-hop handoff
    if (sec == shell::Section::FittingRoom || sec == shell::Section::Presets) {
        s.fitting_draft_dirty = guide::fitting_room_summary().draft_dirty;
    }
    if (s.char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail && s.char_data.blade_id) {
        s.fitting_target_char_id = s.char_data.blade_id;
        s.fitting_target_is_driver = false;
    } else if (s.char_data.driver_id) {
        s.fitting_target_char_id = s.char_data.driver_id;
        s.fitting_target_is_driver = true;
    }

    // Shared Inventory/Loadouts/Stacks bag snapshot (consume search keys BEFORE tick!)
    const bool need_bag = (sec == shell::Section::Inventory || sec == shell::Section::Presets ||
                           sec == shell::Section::Logos);
    if (need_bag) {
        if (sec == shell::Section::Inventory && s.inv_ctrl.search_typing()) {
            const std::string typed = xc2::inventory::shell_bag_take_keys();
            if (!typed.empty()) {
                s.inv_ctrl.apply_search_keys(typed);
            }
        } else if (sec == shell::Section::Presets && s.party_presets_ctrl.is_typing()) {
            const std::string typed = xc2::inventory::shell_bag_take_keys();
            if (!typed.empty()) {
                s.party_presets_ctrl.apply_name_keys(typed);
            }
        } else if (sec == shell::Section::Logos && s.logos_ctrl.stack_search_typing()) {
            const std::string typed = xc2::inventory::shell_bag_take_keys();
            if (!typed.empty()) {
                s.logos_ctrl.apply_stack_search_keys(typed);
            }
        }
        s.bag_snap = xc2::inventory::shell_bag_snapshot();
    }

    // Presets Center (Unified 17-Slot F2-Style Party Snapshots)
    if (sec == shell::Section::Presets || s.party_presets_ctrl.is_running()) {
        s.party_presets_ctrl.sync_library_path(current_party_presets_path(s.live_snap.is_torna));
        s.party_presets_gate.in_game = s.live_gate.in_game;
        s.party_presets_gate.is_torna = s.live_gate.is_torna;
        s.party_presets_gate.menu_open = menu_open;
        s.party_presets_gate.epoch = epoch;
        s.party_presets_gate.relaxed = relaxed;
        s.party_presets_gate.fitting_draft_dirty = s.fitting_draft_dirty;
        s.party_presets_gate.mods_added = store.mods_added;
        if (s.party_presets_ctrl.is_running()) {
            const auto prog = xc2::inventory::restore_progress();
            s.party_presets_ctrl.sync_running(prog.result, prog.completed, s.live_snap);
            if (!s.party_presets_ctrl.is_running() || s.party_presets_ctrl.needs_chained_consumables()) {
                finish_preset_look_locked(s, store);
            }
        }
    }

    // P5-5 Inventory (+ default-enabled P4.3 Bulk Sell)
    if (sec == shell::Section::Inventory && s.bag_snap.catalog && s.bag_snap.stock) {
        s.inv_ctrl.sync_live(s.bag_snap.epoch, s.bag_snap.ready, s.bag_snap.pending, *s.bag_snap.catalog,
                             *s.bag_snap.stock, s.bag_snap.favorites, s.last_now_sec);
        s.inv_ctrl.rebuild(*s.bag_snap.catalog, *s.bag_snap.stock, s.bag_snap.favorites, s.bag_snap.owner_names,
                           ui::hub_english(), 14, true);
        if (s.bag_snap.last_result == 1) {
            s.inv_ctrl.set_notice("批量清仓卖出已完成并回读最新金币", "Bulk clearance sell completed & Gold verified.",
                                  false);
        } else if (s.bag_snap.last_result == 3) {
            s.inv_ctrl.set_notice("清仓卖出未完成、状态漂移或备份失败，请核对背包",
                                  "Bulk sell failed, drifted, or backup declined; check bag.", true);
        }
    }

    // P5-5 Logos (Explicit standalone edit boundary, OFF by default)
    if (sec == shell::Section::Logos) {
        s.logos_gold_view = build_gold_snapshot_view();
        if (s.bag_snap.catalog && s.bag_snap.stock) {
            s.logos_ctrl.rebuild_stack_rows(*s.bag_snap.catalog, *s.bag_snap.stock, ui::hub_english(), 12);
            s.logos_ctrl.sync_live(s.bag_snap.epoch, s.bag_snap.ready, s.bag_snap.pending, *s.bag_snap.stock,
                                   s.last_now_sec);
            ::alvis::bag::Selection interest{};
            if (const uint32_t sid = s.logos_ctrl.selected_item_id()) interest.insert(sid);
            for (const auto& l : s.logos_ctrl.staged_stack_plan().lines) interest.insert(l.id);
            xc2::inventory::shell_bag_set_interest(interest);
            if (s.pending_stack_plan && !s.bag_snap.pending && s.bag_snap.last_result != 0) {
                const bool ok = (s.bag_snap.last_result == 1 || s.bag_snap.last_result == 2);
                s.logos_ctrl.note_stack_result(ok, s.pending_stack_is_undo, *s.pending_stack_plan);
                s.pending_stack_plan.reset();
                s.logos_ctrl.sync_target_to_selected(*s.bag_snap.stock);
            }
        }
    }

    const uint64_t sig = plan_signature(s.swap.staged_plan(), store.loaded);
    if (sig != s.last_impact_sig) {
        s.last_impact_sig = sig;
        if (s.swap.staged_plan()) {
            s.impact = party_ui::compute_party_impact(store.loaded ? &store.index : nullptr,
                                                      s.live_snap, *s.swap.staged_plan());
        } else {
            s.impact = {};
        }
    }
}

void draw_section_icon(const Canvas& c, shell::Section sec, float cx, float cy, float sz, uint32_t col, float alpha) {
    const float h = sz * 0.5f;
    switch (sec) {
        case shell::Section::Party:
            theme::fill_rect(c, {cx - h * 0.85f, cy - h * 0.55f, h * 0.7f, h * 0.7f}, col, col, alpha, 0u, 2.f);
            theme::fill_rect(c, {cx + h * 0.15f, cy - h * 0.55f, h * 0.7f, h * 0.7f}, col, col, alpha, 0u, 2.f);
            theme::fill_rect(c, {cx - h * 0.45f, cy + h * 0.25f, h * 0.9f, h * 0.42f}, col, col, alpha, 0u, 1.5f);
            break;
        case shell::Section::Character:
            theme::fill_rect(c, {cx - h * 0.36f, cy - h * 0.78f, h * 0.72f, h * 0.72f}, col, col, alpha, 0u, h * 0.26f);
            theme::fill_rect(c, {cx - h * 0.72f, cy + h * 0.10f, h * 1.44f, h * 0.62f}, col, col, alpha, 0u, h * 0.24f);
            break;
        case shell::Section::FittingRoom:
            theme::fill_rect(c, {cx - h * 0.20f, cy - h * 0.80f, h * 0.40f, h * 0.32f}, col, col, alpha);
            theme::fill_rect(c, {cx - h * 0.76f, cy - h * 0.24f, h * 1.52f, h * 0.94f}, 0u, 0u, alpha, col, h * 0.32f, 1.6f);
            break;
        case shell::Section::Inventory:
            theme::fill_rect(c, {cx - h * 0.78f, cy - h * 0.58f, h * 1.56f, h * 1.16f}, 0u, 0u, alpha, col, 3.f, 1.6f);
            theme::hline(c, cx - h * 0.78f, cy - h * 0.08f, h * 1.56f, 1.6f, col, alpha);
            break;
        case shell::Section::Presets:
            for (int i = -1; i <= 1; ++i) {
                const float y = cy + static_cast<float>(i) * (h * 0.56f);
                theme::hline(c, cx - h * 0.76f, y, h * 1.52f, 1.8f, col, alpha);
                theme::fill_rect(c, {cx + static_cast<float>(i) * h * 0.32f - 2.5f, y - 3.f, 5.f, 7.5f}, col, col, alpha);
            }
            break;
        case shell::Section::Logos:
            theme::fill_rect(c, {cx - h * 0.66f, cy - h * 0.66f, h * 1.32f, h * 1.32f}, 0u, 0u, alpha, col, h * 0.58f, 1.7f);
            theme::fill_rect(c, {cx - h * 0.22f, cy - h * 0.22f, h * 0.44f, h * 0.44f}, col, col, alpha, 0u, h * 0.16f);
            break;
    }
}

void sync_logos_boundary(bool want_open, bool edits_unlocked) {
    auto& st = mod();
    if (want_open && !st.logos_panel_opened) {
        const auto root = current_save_root_path();
        logos::panel.open(root.empty() ? saves::logic::SavePreview{} : saves::logic::inspect_save_tree(root));
        st.logos_panel_opened = true;
    } else if (!want_open && st.logos_panel_opened) {
        logos::panel.inventory_edits.store(false);
        logos::panel.close();
        st.logos_panel_opened = false;
    }
    logos::panel.inventory_edits.store(want_open && edits_unlocked);
}

}  // namespace

void draw_shell_frame(const Canvas& c, const Rect& safe_rect, float alpha,
                      const shell::ShellController& ctrl, const shell::PartyViewModel& party_vm, bool english,
                      const ShellRenderBundle* bundle) {
    static const party_ui::PartySwapController kDefSwap{};
    static const party_ui::PartyLiveGate kDefGate{};
    static const party_ui::PartyImpactSummary kDefImpact{};
    static const blades_ui::BladeEditController kDefBladeEdit{};
    static const blades_ui::BladeLiveGate kDefBladeGate{};
    static const codex::LiveProgressSnapshot kDefSnap{};
    static const std::vector<guide::blades::Row> kDefRows{};
    static const std::vector<blades_ui::BladeActionOption> kDefActs{};
    static const blades_ui::FieldSkillsState kDefFieldState{};
    static const guide::field::Report kDefFieldRep{};
    static const std::vector<uint32_t> kDefFieldIds{};
    static const std::vector<guide::FieldLink> kDefFieldLinks{};
    static const character_ui::CharacterController kDefCharCtrl{};
    static const character_ui::CharacterViewData kDefCharData{};

    const auto& swap = (bundle && bundle->swap) ? *bundle->swap : kDefSwap;
    const auto& gate = (bundle && bundle->party_gate) ? *bundle->party_gate : kDefGate;
    const auto& impact = (bundle && bundle->impact) ? *bundle->impact : kDefImpact;
    const auto subtab = bundle ? bundle->party_subtab : blades_ui::PartySubTab::Formation;
    const auto& blade_edit = (bundle && bundle->blade_edit) ? *bundle->blade_edit : kDefBladeEdit;
    const auto& blade_gate = (bundle && bundle->blade_gate) ? *bundle->blade_gate : kDefBladeGate;
    const auto& live_snap = (bundle && bundle->live_snap) ? *bundle->live_snap : kDefSnap;
    const auto* db = bundle ? bundle->codex_db : nullptr;
    const auto& blade_rows = (bundle && bundle->blade_rows) ? *bundle->blade_rows : kDefRows;
    const auto& blade_acts = (bundle && bundle->blade_actions) ? *bundle->blade_actions : kDefActs;
    const auto& field_state = (bundle && bundle->field_state) ? *bundle->field_state : kDefFieldState;
    const auto& field_rep = (bundle && bundle->field_report) ? *bundle->field_report : kDefFieldRep;
    const auto& field_ids = (bundle && bundle->field_skill_ids) ? *bundle->field_skill_ids : kDefFieldIds;
    const auto& field_links = (bundle && bundle->field_links) ? *bundle->field_links : kDefFieldLinks;
    const auto& char_ctrl = (bundle && bundle->char_ctrl) ? *bundle->char_ctrl : kDefCharCtrl;
    const auto& char_data = (bundle && bundle->char_data) ? *bundle->char_data : kDefCharData;
    static const presets_ui::PresetsViewData kDefPresets{};
    static const inventory_ui::InventoryViewData kDefInv{};
    static const logos_ui::LogosViewData kDefLogos{};
    const auto& presets_data = (bundle && bundle->presets_data) ? *bundle->presets_data : kDefPresets;
    const auto& inv_data = (bundle && bundle->inventory_data) ? *bundle->inventory_data : kDefInv;
    const auto& logos_data = (bundle && bundle->logos_data) ? *bundle->logos_data : kDefLogos;
    const bool fitting_embedded = bundle && bundle->fitting_embedded;
    const bool fitting_pure_view = bundle && bundle->fitting_pure_view;
    const uint64_t blade_studio_tex = bundle ? bundle->blade_studio_tex : 0u;
    const double now_sec = bundle ? bundle->now_sec : 0.0;
    const ui::PadLabelStyle pad_style = bundle ? bundle->pad_style : ui::PadLabelStyle::Switch;
    const auto& pl = ui::pad_labels(pad_style);

    // Pure-View full-16:9 3D appreciation inside embedded Fitting Room: temporarily yields the left rail & chrome!
    if (ctrl.active_section() == shell::Section::FittingRoom && fitting_pure_view) {
        if (bundle && bundle->draw_fitting_override) {
            bundle->draw_fitting_override(c, safe_rect, alpha);
        } else if (fitting_embedded) {
            guide::draw_embedded_fitting_room(c, safe_rect, alpha);
        }
        return;
    }

    const float sc = c.scale > 0.01f ? c.scale : (safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : 1.f);
    const shell::Rect2D safe = to_r2(safe_rect);
    const shell::ShellLayout L = shell::compute_shell_layout(safe, sc);
    const shell::Rect2D party_body = blades_ui::party_subtab_body(L.workspace, sc, L.compact);
    shell::ShellLayout L_body = L;
    L_body.workspace = party_body;
    const shell::PartyPanelGeometry G_party = shell::compute_party_geometry(L_body, sc);

    // 1. Backdrop.
    mod().backdrop.draw(c, safe, alpha);

    // 2. Left fixed navigation rail.
    theme::fill_rect(c, L.left_rail, theme::kRailTop, theme::kRailBot, alpha);
    theme::hline(c, L.left_rail.x + L.left_rail.w - 1.5f * sc, L.left_rail.y, 1.5f * sc, L.left_rail.h,
                 0x5CE8FF66u, alpha);

    const float emb_cx = L.brand_box.x + 42.f * sc;
    const float emb_cy = L.brand_box.y + L.brand_box.h * 0.50f;
    theme::draw_alvis_emblem(c, emb_cx, emb_cy, (L.compact ? 17.f : 20.f) * sc, alpha);
    c.text(emb_cx + 28.f * sc, emb_cy - (L.compact ? 12.f : 14.f) * sc, (L.compact ? 22.f : 26.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), "ALVIS");

    const bool modal_review =
        (ctrl.active_section() == shell::Section::Party &&
         ((subtab == blades_ui::PartySubTab::Formation && swap.phase() == party_ui::SwapPhase::Review) ||
          (subtab == blades_ui::PartySubTab::Blades && blade_edit.phase() == blades_ui::BladeEditPhase::Review))) ||
        (ctrl.active_section() == shell::Section::Character && char_ctrl.is_confirming()) ||
        (ctrl.active_section() == shell::Section::Presets &&
         ((presets_data.subtab == presets_ui::PresetsSubTab::PartyPresets && presets_data.party_ctrl &&
           presets_data.party_ctrl->is_modal()) ||
          (presets_data.subtab == presets_ui::PresetsSubTab::TeamLoadouts && presets_data.loadout_ctrl &&
           presets_data.loadout_ctrl->is_modal()))) ||
        (ctrl.active_section() == shell::Section::Inventory && inv_data.ctrl && inv_data.ctrl->is_modal()) ||
        (ctrl.active_section() == shell::Section::Logos &&
         ((logos_data.ctrl && logos_data.ctrl->is_modal()) || logos_data.gold.has_plan));

    for (int i = 0; i < shell::kSectionCount; ++i) {
        const auto sec = static_cast<shell::Section>(i);
        const auto& meta = shell::section_meta(sec);
        const auto& r = L.nav_items[static_cast<size_t>(i)];
        const bool is_active = (ctrl.active_section() == sec);
        const bool is_gold = ctrl.is_rail_focused(i) && !modal_review;

        if (is_gold) {
            theme::fill_rect(c, r, 0x8F6628D8u, 0x4A3316B8u, alpha);
            theme::hline(c, r.x, r.y, 4.5f * sc, r.h, theme::kGoldBright, alpha);
        } else if (is_active) {
            theme::fill_rect(c, r, 0x164166B0u, 0x0C264298u, alpha);
            theme::hline(c, r.x, r.y, 4.0f * sc, r.h, theme::kCyan, alpha);
        }

        const uint32_t item_col = is_gold ? theme::kGoldBright : is_active ? theme::kWhite : theme::kMuted;
        draw_section_icon(c, sec, r.x + 34.f * sc, r.y + r.h * 0.5f, (L.compact ? 16.f : 18.f) * sc, item_col, alpha);
        c.text(r.x + 58.f * sc, r.y + (r.h - (L.compact ? 18.f : 21.f) * sc) * 0.5f,
               (L.compact ? 18.f : 20.f) * sc, theme::with_alpha(item_col, alpha),
               english ? meta.label_en : meta.label_zh);
    }

    theme::draw_pill(c, L.lang_btn, sc, alpha, "中文 / EN [G]", false, false);
    theme::draw_pill(c, L.return_f2_btn, sc, alpha, english ? "< F2 Hub" : "< 返回 F2", false,
                     ctrl.is_rail_focused(shell::kRailReturnF2Index) && !modal_review);

    // 3. Top Header Bar.
    theme::fill_rect(c, L.header, 0x051126C8u, 0x06163010u, alpha);
    const auto& cur_meta = shell::section_meta(ctrl.active_section());
    const float hdr_x = L.workspace.x;
    const float title_sz = (L.compact ? 28.f : 34.f) * sc;
    const char* title_str = english ? cur_meta.title_en : cur_meta.title_zh;
    c.text_outlined(hdr_x, L.header.y + (L.compact ? 18.f : 22.f) * sc, title_sz,
                    theme::with_alpha(theme::kWhite, alpha), theme::with_alpha(0x030A16E0u, alpha), title_str);
    theme::hline(c, hdr_x, L.header.y + L.header.h - 4.f * sc, 72.f * sc, 3.5f * sc, theme::kCyan, alpha);
    theme::hline(c, L.header.x, L.header.y + L.header.h - 1.f * sc, L.header.w, 1.f * sc, theme::kHairline, alpha);

    float tw = 0.f, th = 0.f;
    c.measure_text(title_sz, title_str, &tw, &th);
    const std::string sub =
        ctrl.active_section() == shell::Section::Party
            ? (std::string("/ ") + blades_ui::party_subtab_label(subtab, english))
        : ctrl.active_section() == shell::Section::Character
            ? (char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail
                   ? std::string(english ? "/ Blade Detail" : "/ 异刃独立管理")
                   : std::string(english ? "/ Driver Overview" : "/ 御刃者总览"))
        : ctrl.active_section() == shell::Section::Presets
            ? (std::string("/ ") + presets_ui::presets_subtab_label(presets_data.subtab, english))
        : ctrl.active_section() == shell::Section::Inventory
            ? ((inv_data.ctrl && inv_data.ctrl->in_sell_flow())
                   ? std::string(english ? "/ Bulk Clearance Sell (50%)" : "/ 批量清仓卖出（原生 50%）")
                   : std::string(english ? "/ High-Density Bag & Search" : "/ 高密度库存与拼音检索"))
        : ctrl.active_section() == shell::Section::Logos
            ? ((logos_data.ctrl && logos_data.ctrl->edits_unlocked())
                   ? std::string(english ? "/ Edit Boundary UNLOCKED" : "/ 修改边界已开启")
                   : std::string(english ? "/ Read-Only Boundary" : "/ 默认只读保护"))
            : std::string(english ? "/ Live 3D Transmog · Pose · Voice · Pure View"
                                  : "/ 实时 3D 幻化 · 姿态 · 语音 · 自由欣赏");
    c.text(hdr_x + tw + 16.f * sc, L.header.y + (L.compact ? 26.f : 32.f) * sc, (L.compact ? 16.f : 18.f) * sc,
           theme::with_alpha(theme::kMuted, alpha), sub.c_str());

    const bool logos_live_unlocked =
        (ctrl.active_section() == shell::Section::Logos && logos_data.ctrl && logos_data.ctrl->edits_unlocked());
    const bool unapplied =
        modal_review ||
        (ctrl.active_section() == shell::Section::Party &&
         ((subtab == blades_ui::PartySubTab::Formation && swap.phase() == party_ui::SwapPhase::SelectTarget) ||
          (subtab == blades_ui::PartySubTab::Blades && blade_edit.is_modal()))) ||
        (ctrl.active_section() == shell::Section::Character && char_ctrl.is_modal());
    const char* badge = logos_live_unlocked ? (english ? "LOGOS UNLOCKED" : "LOGOS 已解锁")
                        : unapplied         ? (english ? "UNAPPLIED" : "未应用")
                                            : "ALVIS";
    float bw = 0.f, bh = 0.f;
    c.measure_text(13.5f * sc, badge, &bw, &bh);
    const shell::Rect2D hdr_pill{L.workspace.x + L.workspace.w - bw - 26.f * sc,
                                 L.header.y + (L.compact ? 24.f : 28.f) * sc, bw + 26.f * sc, 28.f * sc};
    const uint32_t pill_top = logos_live_unlocked ? 0x5A2418E4u : unapplied ? 0x3D2E14D8u : 0x0C233ED0u;
    const uint32_t pill_bot = logos_live_unlocked ? 0x34120CECu : unapplied ? 0x241B0CE0u : 0x07152AD8u;
    const uint32_t pill_brd = logos_live_unlocked ? theme::kCoral : unapplied ? theme::kGold : theme::kCyanSoft;
    const uint32_t pill_txt = logos_live_unlocked ? theme::kCoral : unapplied ? theme::kGoldBright : theme::kCyan;
    theme::fill_rect(c, hdr_pill, pill_top, pill_bot, alpha, pill_brd, 6.f * sc, 1.1f * sc);
    c.text(hdr_pill.x + 13.f * sc, hdr_pill.y + (hdr_pill.h - bh) * 0.5f, 13.5f * sc,
           theme::with_alpha(pill_txt, alpha), badge);

    // 4. Main Workspace Content (All 6 sections live in full-bleed Alvis!)
    const ui::WilayAtlas* face = ui::acquire_wilay("/menu/image/face.wilay");
    const ui::WilayAtlas* mnu_face = ui::acquire_wilay("/menu/image/mnu_face.wilay");
    const ui::WilayAtlas* item_atlas = ui::acquire_wilay("/menu/image/all_item.wilay");
    if (ctrl.active_section() == shell::Section::Party) {
        // Sub-tab bar across top of Party workspace: 编成 | 异刃 | 协同 | 场技
        for (int i = 0; i < blades_ui::kPartySubTabCount; ++i) {
            const auto r = blades_ui::compute_subtab_pill(L.workspace, i, sc, L.compact);
            const bool active = (static_cast<int>(subtab) == i);
            theme::draw_pill(c, r, sc, alpha,
                             blades_ui::party_subtab_label(static_cast<blades_ui::PartySubTab>(i), english),
                             active, false);
        }

        if (subtab == blades_ui::PartySubTab::Formation) {
            party_ui::draw_party_page(c, L_body, G_party, sc, alpha, ctrl, party_vm, swap, gate, impact, now_sec,
                                      english, face, mnu_face, bundle ? bundle->form_subzone : 0,
                                      bundle ? bundle->form_sub_cursor : 0);
        } else if (subtab == blades_ui::PartySubTab::Blades) {
            blades_ui::draw_blades_subview(c, party_body, sc, L.compact, alpha, ctrl, blade_edit, blade_gate,
                                           live_snap, db, blade_rows, blade_acts, now_sec, english, face, mnu_face,
                                           blade_studio_tex, bundle ? bundle->blades_subzone : 0,
                                           bundle ? bundle->blades_sub_cursor : 0);
        } else if (subtab == blades_ui::PartySubTab::Synergy) {
            blades_ui::draw_synergy_subview(c, party_body, sc, L.compact, alpha, live_snap, db, english);
        } else {
            blades_ui::draw_field_skills_subview(c, party_body, sc, L.compact, alpha, ctrl, field_state, field_rep,
                                                 field_ids, field_links, live_snap, db, english,
                                                 bundle ? bundle->field_subzone : 0,
                                                 bundle ? bundle->field_sub_cursor : 0);
        }
    } else if (ctrl.active_section() == shell::Section::Character) {
        character_ui::draw_character_workspace(c, L.workspace, sc, L.compact, alpha, ctrl, char_ctrl, char_data,
                                               live_snap, db, now_sec, english, face, mnu_face, item_atlas, pad_style);
    } else if (ctrl.active_section() == shell::Section::FittingRoom) {
        const Rect ws_gfx = to_gfx(L.workspace);
        if (bundle && bundle->draw_fitting_override) {
            bundle->draw_fitting_override(c, ws_gfx, alpha);
        } else if (fitting_embedded) {
            guide::draw_embedded_fitting_room(c, ws_gfx, alpha);
        }
    } else if (ctrl.active_section() == shell::Section::Inventory) {
        inventory_ui::draw_inventory_workspace(c, L.workspace, sc, L.compact, alpha, ctrl, inv_data, live_snap, db,
                                               now_sec, english, item_atlas);
    } else if (ctrl.active_section() == shell::Section::Presets) {
        presets_ui::draw_presets_workspace(c, L.workspace, sc, L.compact, alpha, ctrl, presets_data, live_snap, db,
                                           now_sec, english, face, mnu_face);
    } else {
        logos_ui::draw_logos_workspace(c, L.workspace, sc, L.compact, alpha, ctrl, logos_data, now_sec, english,
                                       item_atlas);
    }

    // 5. Fixed Bottom Action Bar.
    theme::fill_rect(c, L.footer, theme::kFooterTop, theme::kFooterBot, alpha);
    theme::hline(c, L.footer.x, L.footer.y, L.footer.w, 1.5f * sc, 0x5CE8FF66u, alpha);

    const float fy = L.footer.y + L.footer.h * 0.5f;
    const char* left_status =
        modal_review ? (english ? "Review & Confirm · Cancel or timeout never writes" : "操作复核 · 取消或超时绝不写入")
        : ctrl.focus_zone() == shell::FocusZone::LeftRail
            ? (english ? "Focus: Navigation Rail" : "焦点：左侧导航栏")
            : (english ? "Preserves filters, row & Codex return context" : "保留筛选、行位置与世界图鉴返回上下文");
    float lsh = 0.f, lsw = 0.f;
    c.measure_text(14.f * sc, left_status, &lsw, &lsh);
    c.text(L.workspace.x, fy - lsh * 0.5f, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), left_status);

    float rx = L.workspace.x + L.workspace.w - (L.compact ? 520.f : 650.f) * sc;
    if (modal_review) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Confirm Apply" : "确认应用", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Cancel" : "取消", theme::kMuted);
    } else if (ctrl.focus_zone() == shell::FocusZone::LeftRail) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Lock In" : "锁定进入", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "F2 Top Bar" : "返回 F2 顶栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::Blades) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Action" : "执行操作", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Driver" : "切御刃者", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Filter/Act" : "筛选/动作", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "返回左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::FieldSkills) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Open Codex" : "打开图鉴", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Codex/Mode" : "切百科/筛选", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "返回左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Character) {
        if (char_ctrl.phase() == character_ui::CharacterEditPhase::PickCandidate) {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Preview Apply" : "准备应用", theme::kGold);
            if (char_ctrl.is_arts_picker()) {
                rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Action" : "切换操作", theme::kCyan);
                rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Weapon" : "切换武器", theme::kCyan);
            } else {
                rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Spare" : "仅闲置", theme::kCyan);
                rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Sort" : "切换排序", theme::kCyan);
            }
            theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Back" : "返回槽位", theme::kMuted);
        } else if (char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail) {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Edit / Open" : "展开/进入", theme::kGold);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.zlzr, english ? "Zoom 3D" : "3D缩放", theme::kCyan);
            theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Back to Driver" : "返回御刃者", theme::kMuted);
        } else {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Driver" : "切角色", theme::kCyan);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Slot / Detail" : "配置/详情", theme::kGold);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Swap Blade" : "换异刃", theme::kCyan);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.zlzr, english ? "Zoom" : "缩放", theme::kCyan);
            theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "左栏", theme::kMuted);
        }
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::Formation) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Swap / Fill" : "选目标/换位", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Reserve" : "转为待命", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Leader" : "设为队长", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::Synergy) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "返回左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Presets) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Review / Apply" : "预检/应用", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Undo / Save" : "撤销/保存", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "返回左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Inventory) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Category" : "切分类", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Mark Sell" : "标记清仓", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.x, english ? "Favorite" : "收藏", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Logos) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Sub-Tab" : "切子页", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.y, english ? "Lock/Unlock" : "开关边界", theme::kCoral);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.confirm, english ? "Preview/Confirm" : "预览/确认", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "左栏", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::FittingRoom) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.lr, english ? "Filter" : "切筛选", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.zlzr, english ? "Zoom 3D" : "缩放3D", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.l3, english ? "Full Pure" : "全屏纯享", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "左栏", theme::kMuted);
    } else {
        theme::draw_footer_hint(c, rx, fy, sc, alpha, pl.cancel, english ? "Nav Rail" : "返回左栏", theme::kMuted);
    }
}

void register_shell_module() {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.registered) return;
    s.registered = true;

    ui::HubModuleDesc d{};
    d.id = "alvis_shell";
    d.title = "Alvis 界面";
    d.title_en = "Alvis UI";
    d.subtitle = "全幅融合界面 · 队伍 / 角色 / 试衣间 / 物品 / 预设 / Logos";
    d.subtitle_en = "Full-bleed Alvis workspace · Party / Character / Fitting / Items / Presets / Logos";
    d.order = 25;
    d.full_bleed = true;
    d.on_open = [] {
        bool need_bridge = false;
        bool need_presets = false;
        bool need_bag = false;
        bool need_logos = false;
        bool need_fitting = false;
        uint16_t fit_id = 1;
        bool fit_drv = true;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = true;
            st.ctrl.clear_confirmation();
            st.swap.on_leave_page();
            st.blade_edit.on_leave_page();
            st.char_ctrl.on_leave_section();
            st.party_presets_ctrl.on_leave_section();
            st.loadout_ctrl.cancel();
            st.inv_ctrl.on_leave_section();
            st.logos_ctrl.set_edits_unlocked(false);  // ALWAYS default OFF on open!
            st.logos_ctrl.on_leave_section();
            st.char_vp_dragging = false;
            st.char_vp_panning = false;
            const auto sec = st.ctrl.active_section();
            need_presets = (sec == shell::Section::Presets) || st.party_presets_ctrl.is_running();
            need_bridge = (sec == shell::Section::Party || sec == shell::Section::Character ||
                           sec == shell::Section::Presets) ||
                          st.swap.is_pending() || st.blade_edit.is_pending() || st.party_presets_ctrl.is_running();
            need_bag = (sec == shell::Section::Character || sec == shell::Section::Presets ||
                        sec == shell::Section::Inventory || sec == shell::Section::Logos);
            need_logos = (sec == shell::Section::Logos);
            need_fitting = (sec == shell::Section::FittingRoom);
            fit_id = st.fitting_target_char_id;
            fit_drv = st.fitting_target_is_driver;
            if (need_fitting) {
                release_alvis_studio_locked(st);
                st.embedded_fitting_open = true;
            }
        }
        sync_status_bridge(need_bridge, need_presets);
        xc2::inventory::shell_bag_open(need_bag);
        xc2::inventory::shell_bag_set_typing(false);
        sync_logos_boundary(need_logos, false);
        if (need_fitting) {
            guide::open_embedded_fitting_room(true, fit_id, fit_drv, false);
        }
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, true);
            sync_alvis_studio_locked(st, guide::shared_codex_store(), 0.f);
        }
    };
    d.on_close = [] {
        bool keep_bridge = false;
        bool keep_presets = false;
        bool close_fitting = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = false;
            st.ctrl.on_close();
            st.swap.on_leave_page();
            st.blade_edit.on_leave_page();
            st.char_ctrl.on_leave_section();
            st.party_presets_ctrl.on_leave_section();
            st.loadout_ctrl.cancel();
            st.inv_ctrl.on_leave_section();
            st.logos_ctrl.set_edits_unlocked(false);
            st.logos_ctrl.on_leave_section();
            release_alvis_studio_locked(st);
            close_fitting = st.embedded_fitting_open;
            st.embedded_fitting_open = false;
            keep_presets = st.party_presets_ctrl.is_running();
            keep_bridge = st.swap.is_pending() || st.blade_edit.is_pending() || keep_presets;
        }
        if (close_fitting) {
            guide::open_embedded_fitting_room(false, 0, true, /*discard_draft_on_close=*/true);
        }
        xc2::inventory::shell_bag_set_typing(false);
        xc2::inventory::shell_bag_open(false);
        sync_logos_boundary(false, false);
        if (!keep_bridge) sync_status_bridge(false, false);
    };
    d.on_lock = [](bool by_mouse) {
        auto& st = mod();
        std::lock_guard<std::mutex> lock(st.mu);
        if (!by_mouse) {
            // Scheme 2: entering Alvis from the F2 top bar via gamepad/keyboard lands on the Left Navigation Rail.
            st.ctrl.set_focus_zone(shell::FocusZone::LeftRail);
        }
    };
    d.on_unlock = [] {
        bool close_typing = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.ctrl.on_close();
            st.swap.on_leave_page();
            st.blade_edit.on_leave_page();
            st.char_ctrl.on_leave_section();
            st.party_presets_ctrl.on_leave_section();
            st.loadout_ctrl.cancel();
            st.inv_ctrl.on_leave_section();
            st.logos_ctrl.set_edits_unlocked(false);
            st.logos_ctrl.on_leave_section();
            close_typing = true;
        }
        if (close_typing) xc2::inventory::shell_bag_set_typing(false);
        sync_logos_boundary(true, false);
    };
    d.on_tick = [](float dt, bool hub_open) {
        bool stop_bridge = false;
        bool tick_fitting = false;
        std::optional<party_presets::Restore> chained_consumables_plan;
        const float clamped_dt = std::clamp(dt, 0.f, 0.1f);
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.last_now_sec += static_cast<double>(clamped_dt);
            st.ctrl.tick_expiry(st.last_now_sec);
            tick_fitting = hub_open && st.open && st.embedded_fitting_open;
            const bool any_pending = st.swap.is_pending() || st.blade_edit.is_pending() || st.party_presets_ctrl.is_running();
            if (hub_open || any_pending) {
                refresh_party_locked(st, false);
                // If Stage 1 (Party/Gear/Look) just succeeded and user explicitly confirmed Stage 2 consumables,
                // re-plan consumables against the freshly updated live snapshot and launch Stage 2 seamlessly!
                if (st.party_presets_ctrl.needs_chained_consumables()) {
                    const auto& store = guide::shared_codex_store();
                    if (store.loaded && st.party_presets_ctrl.prepare_chained_consumables(
                                            st.live_snap, store.index, st.party_presets_gate.epoch)) {
                        chained_consumables_plan = st.party_presets_ctrl.plan();
                    }
                }
                sync_alvis_studio_locked(st, guide::shared_codex_store(), clamped_dt);
                const bool still_pending = st.swap.is_pending() || st.blade_edit.is_pending() ||
                                           st.party_presets_ctrl.is_running() || chained_consumables_plan.has_value();
                if (any_pending && !still_pending && !st.open) stop_bridge = true;
            }
        }
        if (chained_consumables_plan) {
            const auto prog = xc2::inventory::submit_restore(*chained_consumables_plan, true);
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.party_presets_ctrl.note_submit_started(prog.result, prog.completed);
        }
        if (tick_fitting) guide::tick_embedded_fitting_room(clamped_dt);
        if (stop_bridge) sync_status_bridge(false, false);
    };
    d.on_input = [](const ui::HubInputEvent& e, const Rect& safe_rect, float scale) -> bool {
        // 0. Pure-View full-16:9 3D appreciation inside embedded Fitting Room owns all input until exited!
        {
            bool pure_fitting = false;
            {
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                pure_fitting = st.embedded_fitting_open && st.ctrl.active_section() == shell::Section::FittingRoom;
            }
            if (pure_fitting && guide::embedded_fitting_room_pure_view()) {
                const float sc = scale > 0.01f ? scale : (safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : 1.f);
                guide::input_embedded_fitting_room(e, safe_rect, sc);
                return true;
            }
        }

        // 0b. Zero-hop embedded Fitting Room input (when not clicking the left navigation rail)
        {
            bool route_embedded_fitting = false;
            Rect ws_rect{};
            float sc = scale > 0.01f ? scale : (safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : 1.f);
            {
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                if (st.embedded_fitting_open && st.ctrl.active_section() == shell::Section::FittingRoom) {
                    const shell::ShellLayout L = shell::compute_shell_layout(to_r2(safe_rect), sc);
                    ws_rect = to_gfx(L.workspace);
                    const bool click_in_rail =
                        e.mouse_click && e.mouse_in_safe &&
                        ui::logic::point_in_rect(e.mouse_x, e.mouse_y, L.left_rail);
                    const bool click_in_ws =
                        (e.mouse_click || e.mouse_down || e.mouse_pan_click || e.mouse_pan_down ||
                         std::fabs(e.mouse_wheel_y) > 0.001f) &&
                        e.mouse_in_safe && ui::logic::point_in_rect(e.mouse_x, e.mouse_y, L.workspace);
                    if (!click_in_rail && (st.ctrl.focus_zone() == shell::FocusZone::Content || click_in_ws)) {
                        if (click_in_ws) st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        route_embedded_fitting = true;
                    }
                }
            }
            if (route_embedded_fitting) {
                bool consumed_cancel = false;
                guide::input_embedded_fitting_room(e, ws_rect, sc, &consumed_cancel);
                uint16_t jump_id = 0;
                bool jump_drv = true;
                if (guide::take_embedded_character_jump(jump_id, jump_drv)) {
                    // Symmetrical zero-hop return from Fitting Room -> Character Management (preserving draft & target!).
                    guide::open_embedded_fitting_room(false, 0, true, /*discard_draft_on_close=*/false);
                    sync_status_bridge(true, false);
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    st.embedded_fitting_open = false;
                    st.ctrl.select_section(shell::Section::Character);
                    st.ctrl.set_focus_zone(shell::FocusZone::Content);
                    if (jump_id) {
                        if (jump_drv) {
                            if (st.char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail) {
                                st.char_ctrl.return_to_driver();
                            }
                            st.char_ctrl.set_driver(jump_id);
                        } else {
                            uint16_t owner = st.char_data.driver_id ? st.char_data.driver_id : 1u;
                            int slot = 0;
                            if (const auto bit = st.live_snap.blade_status.find(jump_id);
                                bit != st.live_snap.blade_status.end() && bit->second.owner_driver) {
                                owner = bit->second.owner_driver;
                            }
                            if (owner < st.live_snap.roster.gear.size()) {
                                const auto& bls = st.live_snap.roster.gear[owner].blades;
                                for (int bi = 0; bi < 3; ++bi) {
                                    if (bls[static_cast<size_t>(bi)] == jump_id) { slot = bi; break; }
                                }
                            }
                            st.char_ctrl.set_driver(owner);
                            st.char_ctrl.enter_blade_detail(jump_id, slot, owner);
                        }
                    }
                    st.gear_snap = xc2::inventory::gear_snapshot();
                    rebuild_character_data_locked(st, guide::shared_codex_store());
                    sync_alvis_studio_locked(st, guide::shared_codex_store(), 0.f);
                    return true;
                }
                if (e.cancel && !consumed_cancel) {
                    // Hand focus cleanly back to the left navigation rail on B when no Fitting drawer/pure-view was open.
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    st.ctrl.set_focus_zone(shell::FocusZone::LeftRail);
                }
                return true;
            }
        }

        shell::ShellCommand cmd{};
        std::optional<formation::Plan> submit_plan;
        bool submit_is_blade = false;
        std::optional<guide::FieldLink> codex_jump;
        std::optional<character_ui::CharacterCommand> char_action;
        std::optional<presets_ui::PartyPresetCommand> preset_cmd;
        std::optional<presets_ui::LoadoutCommand> loadout_cmd;
        std::optional<inventory_ui::InventoryCommand> inv_cmd;
        std::optional<logos_ui::StackEditCommand> stack_cmd;
        bool toggle_embedded_fitting = false;
        bool embedded_fitting_want_open = false;
        uint16_t fitting_target_id = 0;
        bool fitting_target_driver = true;
        bool logos_gold_confirm = false;
        bool update_bridge = false;
        bool bridge_active = false;
        bool bridge_presets = false;
        bool update_bag = false;
        bool bag_active = false;
        bool update_typing = false;
        bool typing_active = false;
        bool update_logos = false;
        bool logos_open_want = false;
        bool logos_edits_want = false;

        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, false);

            const float sc = scale > 0.01f ? scale : (safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : 1.f);
            const shell::ShellLayout L = shell::compute_shell_layout(to_r2(safe_rect), sc);
            const shell::Rect2D party_body = blades_ui::party_subtab_body(L.workspace, sc, L.compact);
            shell::ShellLayout L_body = L;
            L_body.workspace = party_body;
            const shell::PartyPanelGeometry G_party = shell::compute_party_geometry(L_body, sc);
            const shell::PartyPanelGeometry G_full = shell::compute_party_geometry(L, sc);

            shell::ShellInput in{};
            in.up = e.up;
            in.down = e.down;
            in.left = e.left;
            in.right = e.right;
            in.confirm = e.confirm;
            in.cancel = e.cancel;
            in.action_x = e.action_x;
            in.action_y = e.action_y;
            in.action_l = e.action_l;
            in.tab_prev = e.tab_prev;
            in.tab_next = e.tab_next;
            in.mouse_in_safe = e.mouse_in_safe;
            in.mouse_x = e.mouse_x;
            in.mouse_y = e.mouse_y;
            in.mouse_click = e.mouse_click;
            in.mouse_wheel_y = e.mouse_wheel_y;
            in.now_sec = e.now_sec > 0.f ? static_cast<double>(e.now_sec) : st.last_now_sec;
            st.last_now_sec = in.now_sec;

            // Mouse freedom: clicking or scrolling anywhere inside L.workspace immediately targets the active section
            // regardless of whether gamepad focus was previously on LeftRail!
            const bool mouse_in_ws =
                (in.mouse_click || std::fabs(in.mouse_wheel_y) > 0.001f) && in.mouse_in_safe &&
                ui::logic::point_in_rect(in.mouse_x, in.mouse_y, L.workspace);

            const bool in_party = (st.ctrl.active_section() == shell::Section::Party);
            const bool modal_form = in_party && st.party_subtab == blades_ui::PartySubTab::Formation &&
                                    (st.swap.phase() == party_ui::SwapPhase::Review ||
                                     st.swap.phase() == party_ui::SwapPhase::Pending);
            const bool modal_blade = in_party && st.party_subtab == blades_ui::PartySubTab::Blades &&
                                     st.blade_edit.is_modal();

            // Sub-tab switching inside Party: mouse click OR L/R (when locked in Content & not in modal).
            if (in_party && !modal_form && !modal_blade) {
                if (in.mouse_click && in.mouse_in_safe) {
                    for (int i = 0; i < blades_ui::kPartySubTabCount; ++i) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                     blades_ui::compute_subtab_pill(L.workspace, i, sc, L.compact))) {
                            const auto next_st = static_cast<blades_ui::PartySubTab>(i);
                            if (next_st != st.party_subtab) {
                                st.swap.on_leave_page();
                                st.blade_edit.on_leave_page();
                                st.party_subtab = next_st;
                                st.reset_subzones();
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            }
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            cmd.kind = shell::CommandKind::Consumed;
                            break;
                        }
                    }
                } else if (st.ctrl.focus_zone() == shell::FocusZone::Content && (e.tab_prev || e.tab_next)) {
                    const int cur_i = static_cast<int>(st.party_subtab);
                    const int next_i = (cur_i + (e.tab_next ? 1 : (blades_ui::kPartySubTabCount - 1))) %
                                       blades_ui::kPartySubTabCount;
                    st.swap.on_leave_page();
                    st.blade_edit.on_leave_page();
                    st.party_subtab = static_cast<blades_ui::PartySubTab>(next_i);
                    st.reset_subzones();
                    rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                    cmd.kind = shell::CommandKind::Consumed;
                }
            }

            const bool party_content = in_party && (st.ctrl.focus_zone() == shell::FocusZone::Content || mouse_in_ws);

            auto focus_blade_in_blades_tab = [&](uint16_t drv_id, uint16_t bid, int target_subzone) {
                st.swap.on_leave_page();
                st.party_subtab = blades_ui::PartySubTab::Blades;
                if (drv_id) st.blade_edit.set_driver(drv_id);
                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                if (bid) {
                    const auto B_tmp = blades_ui::compute_blades_layout(party_body, sc, L.compact);
                    auto find_row = [&]() -> int {
                        for (size_t i = 0; i < st.blade_rows.size(); ++i) {
                            if (st.blade_rows[i].id == bid) return static_cast<int>(i);
                        }
                        return -1;
                    };
                    int idx = find_row();
                    if (idx < 0 && (st.blade_edit.filter().scope != 0 || st.blade_edit.filter().role != 0 ||
                                    st.blade_edit.filter().element != 0)) {
                        while (st.blade_edit.filter().scope != 0) st.blade_edit.cycle_scope();
                        while (st.blade_edit.filter().role != 0) st.blade_edit.cycle_role();
                        while (st.blade_edit.filter().element != 0) st.blade_edit.cycle_element();
                        rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        idx = find_row();
                    }
                    if (idx >= 0) {
                        st.blade_edit.set_selection(idx, static_cast<int>(st.blade_rows.size()),
                                                    B_tmp.list.visible_rows, bid, false, in.now_sec);
                        rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                    }
                }
                st.blades_subzone = (target_subzone == 4 && st.blade_actions.empty()) ? 0 : target_subzone;
                st.blades_sub_cursor = 0;
                st.ctrl.set_focus_zone(shell::FocusZone::Content);
            };

            // Route Party sub-views.
            if (cmd.kind == shell::CommandKind::None && in_party &&
                st.party_subtab == blades_ui::PartySubTab::Formation && (modal_form || party_content)) {
                auto& pm = st.ctrl.page_memory(shell::Section::Party);
                const auto roster_layout = party_ui::build_party_roster_layout(
                    G_party.left_card, sc, L.compact, st.party_vm, st.swap, st.live_gate);
                const int total_items = static_cast<int>(roster_layout.items.size());
                if (total_items > 0) {
                    pm.selected = std::clamp(pm.selected, 0, total_items - 1);
                } else {
                    pm.selected = 0;
                }
                const party_ui::RosterDisplayItem* focused_item =
                    (total_items > 0) ? &roster_layout.items[static_cast<size_t>(pm.selected)] : nullptr;
                const shell::PartyMemberRow* focused_row =
                    (focused_item && focused_item->vm_row_index >= 0)
                        ? &st.party_vm.rows[static_cast<size_t>(focused_item->vm_row_index)]
                        : nullptr;
                const auto btns = party_ui::compute_review_buttons(G_party.right_card, sc, L.compact);
                const bool picking = (st.swap.phase() == party_ui::SwapPhase::SelectTarget);
                if (modal_form || picking || !focused_row) st.form_subzone = 0;

                shell::ShellInput form_in = in;
                // Direct mouse clicks on partitioned Formation rows (active 3 slots, reserve, +Reserve) & right engaged blade slots.
                if (!modal_form && in.mouse_click && in.mouse_in_safe) {
                    bool fhandled = false;
                    if (!picking && focused_row) {
                        const auto brooms = party_ui::compute_engaged_blade_slots(L_body, G_party, sc);
                        for (int b = 0; b < 3; ++b) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, brooms[static_cast<size_t>(b)])) {
                                const uint16_t bid = focused_row->blades[static_cast<size_t>(b)];
                                focus_blade_in_blades_tab(focused_row->driver_id, bid, 0);
                                fhandled = true;
                                break;
                            }
                        }
                    }
                    if (!fhandled) {
                        const int hit = roster_layout.hit_item(in.mouse_x, in.mouse_y);
                        if (hit >= 0 && hit < total_items) {
                            const bool already_sel = (hit == pm.selected);
                            pm.selected = hit;
                            focused_item = &roster_layout.items[static_cast<size_t>(hit)];
                            focused_row = (focused_item->vm_row_index >= 0)
                                              ? &st.party_vm.rows[static_cast<size_t>(focused_item->vm_row_index)]
                                              : nullptr;
                            st.form_subzone = 0;
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            if (picking || already_sel) {
                                form_in.confirm = true;
                            } else {
                                fhandled = true;
                            }
                        }
                    }
                    if (fhandled) cmd.kind = shell::CommandKind::Consumed;
                }

                // 2D gamepad navigation inside Formation (Browse & SelectTarget):
                //   subzone 0 = partitioned roster list (fixed 3 active + reserve + optional +Reserve)
                //   subzone 2 = right engaged blade slots (0..2, Browse + occupied Driver only)
                if (cmd.kind == shell::CommandKind::None && !modal_form && !in.mouse_click) {
                    if (!picking && st.form_subzone == 2) {
                        if (in.up) {
                            st.form_sub_cursor = (st.form_sub_cursor + 2) % 3;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down) {
                            st.form_sub_cursor = (st.form_sub_cursor + 1) % 3;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.left || in.cancel) {
                            st.form_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm && focused_row) {
                            // Scheme A management flow: jump to Party > Blades locked to this Driver & Blade!
                            const uint16_t bid = focused_row->blades[static_cast<size_t>(std::clamp(st.form_sub_cursor, 0, 2))];
                            focus_blade_in_blades_tab(focused_row->driver_id, bid, 0);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.action_x && focused_row) {
                            const int bslot = std::clamp(st.form_sub_cursor, 0, 2);
                            const uint16_t bid = focused_row->blades[static_cast<size_t>(bslot)];
                            if (bid) {
                                st.swap.on_leave_page();
                                st.ctrl.select_section(shell::Section::Character);
                                st.ctrl.set_focus_zone(shell::FocusZone::Content);
                                st.char_ctrl.set_driver(focused_row->driver_id);
                                st.char_ctrl.enter_blade_detail(bid, bslot, focused_row->driver_id);
                                st.gear_snap = xc2::inventory::gear_snapshot();
                                rebuild_character_data_locked(st, guide::shared_codex_store());
                                update_bag = true;
                                bag_active = true;
                            } else {
                                focus_blade_in_blades_tab(focused_row->driver_id, 0, 0);
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else {
                        // subzone 0 (partitioned roster list)
                        if (in.up && total_items > 0) {
                            pm.selected = (std::max)(0, pm.selected - 1);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down && total_items > 0) {
                            pm.selected = (std::min)(total_items - 1, pm.selected + 1);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (!picking && in.right && focused_row) {
                            st.form_subzone = 2;
                            st.form_sub_cursor = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (std::fabs(in.mouse_wheel_y) > 0.001f && in.mouse_in_safe && total_items > 0 &&
                                   ui::logic::point_in_rect(in.mouse_x, in.mouse_y, G_party.left_card)) {
                            const int step = in.mouse_wheel_y > 0.f ? -1 : 1;
                            pm.selected = std::clamp(pm.selected + step, 0, total_items - 1);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                }

                if (cmd.kind == shell::CommandKind::None) {
                    const auto sw_cmd = st.swap.handle_party_item_action(form_in, st.live_gate, focused_item, btns);
                    if (sw_cmd.kind == party_ui::SwapCommandKind::SubmitPlan) {
                        submit_plan = sw_cmd.plan;
                        submit_is_blade = false;
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (sw_cmd.kind == party_ui::SwapCommandKind::Consumed || modal_form) {
                        if (in.mouse_click) st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                }
            } else if (cmd.kind == shell::CommandKind::None && in_party &&
                       st.party_subtab == blades_ui::PartySubTab::Blades && (modal_blade || party_content)) {
                const auto B = blades_ui::compute_blades_layout(party_body, sc, L.compact);
                if (modal_blade) {
                    const auto btns = party_ui::compute_review_buttons(B.right_card, sc, L.compact);
                    const auto bcmd = st.blade_edit.handle_modal_input(in, st.blade_gate, btns);
                    if (bcmd.kind == blades_ui::BladeCommandKind::SubmitPlan) {
                        submit_plan = bcmd.plan;
                        submit_is_blade = true;
                    }
                    cmd.kind = shell::CommandKind::Consumed;
                } else {
                    auto cycle_driver = [&](int dir) {
                        std::vector<uint16_t> drvs;
                        for (auto id : st.live_snap.roster.members) if (id) drvs.push_back(id);
                        if (drvs.size() > 1) {
                            auto it = std::find(drvs.begin(), drvs.end(), st.blade_edit.active_driver());
                            const size_t n = drvs.size();
                            const size_t cur = (it == drvs.end()) ? 0 : static_cast<size_t>(it - drvs.begin());
                            const size_t idx = (cur + n + static_cast<size_t>(dir > 0 ? 1 : -1)) % n;
                            st.blade_edit.set_driver(drvs[idx]);
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        }
                    };
                    auto sync_slot_blade = [&](int slot_idx) {
                        const uint16_t did = st.blade_edit.active_driver();
                        if (did >= st.blade_gate.roster.gear.size() || slot_idx < 0 || slot_idx >= 3) return;
                        const uint16_t bid = st.blade_gate.roster.gear[did].blades[static_cast<size_t>(slot_idx)];
                        if (!bid) return;
                        auto find_row = [&]() -> int {
                            for (size_t i = 0; i < st.blade_rows.size(); ++i) {
                                if (st.blade_rows[i].id == bid) return static_cast<int>(i);
                            }
                            return -1;
                        };
                        int idx = find_row();
                        if (idx < 0 && (st.blade_edit.filter().scope != 0 || st.blade_edit.filter().role != 0 ||
                                        st.blade_edit.filter().element != 0)) {
                            while (st.blade_edit.filter().scope != 0) st.blade_edit.cycle_scope();
                            while (st.blade_edit.filter().role != 0) st.blade_edit.cycle_role();
                            while (st.blade_edit.filter().element != 0) st.blade_edit.cycle_element();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            idx = find_row();
                        }
                        if (idx >= 0) {
                            st.blade_edit.set_selection(idx, static_cast<int>(st.blade_rows.size()),
                                                        B.list.visible_rows, bid, false, in.now_sec);
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        }
                    };

                    if (in.action_y || (in.mouse_click && in.mouse_in_safe &&
                                        ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.driver_pill))) {
                        cycle_driver(1);
                        if (in.mouse_click) {
                            st.blades_subzone = 0;
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        }
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.mouse_click && in.mouse_in_safe) {
                        st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        bool bhit = false;
                        for (int s = 0; s < 3; ++s) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.slot_pills[static_cast<size_t>(s)])) {
                                st.blades_sub_cursor = s;
                                sync_slot_blade(s);
                                st.blades_subzone = st.blade_actions.empty() ? 0 : 4;
                                bhit = true;
                                break;
                            }
                        }
                        if (!bhit && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[0])) {
                            st.blade_edit.cycle_scope();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            st.blades_subzone = 0;
                            bhit = true;
                        } else if (!bhit && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[1])) {
                            st.blade_edit.cycle_role();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            st.blades_subzone = 0;
                            bhit = true;
                        } else if (!bhit && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[2])) {
                            st.blade_edit.cycle_element();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            st.blades_subzone = 0;
                            bhit = true;
                        } else if (!bhit) {
                            const int total = static_cast<int>(st.blade_rows.size());
                            const int hit = B.list.hit_row(in.mouse_x, in.mouse_y, st.blade_edit.scroll_top(), total);
                            if (hit >= 0) {
                                st.blades_subzone = 0;
                                st.blade_edit.set_selection(hit, total, B.list.visible_rows,
                                                            st.blade_rows[static_cast<size_t>(hit)].id, false, in.now_sec);
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                                bhit = true;
                            } else {
                                const int n_act = (std::min)(static_cast<int>(st.blade_actions.size()), 5);
                                for (int i = 0; i < n_act; ++i) {
                                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.action_pills[static_cast<size_t>(i)])) {
                                        st.blades_subzone = 4;
                                        st.blade_edit.set_action_cursor(i, n_act);
                                        st.blade_edit.begin_action(st.blade_actions[static_cast<size_t>(i)], in.now_sec);
                                        bhit = true;
                                        break;
                                    }
                                }
                            }
                        }
                        if (bhit) cmd.kind = shell::CommandKind::Consumed;
                    } else if (std::fabs(in.mouse_wheel_y) > 0.001f) {
                        const int total = static_cast<int>(st.blade_rows.size());
                        if (total > 0) {
                            const int step = in.mouse_wheel_y < 0.f ? 1 : -1;
                            const int next = std::clamp(st.blade_edit.selected_row() + step, 0, total - 1);
                            st.blades_subzone = 0;
                            st.blade_edit.set_selection(next, total, B.list.visible_rows,
                                                        st.blade_rows[static_cast<size_t>(next)].id, false, in.now_sec);
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (st.blades_subzone == 1) {
                        // Filter strip: 0=Scope, 1=Role, 2=Element
                        if (in.left) {
                            st.blades_sub_cursor = (st.blades_sub_cursor + 2) % 3;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            st.blades_sub_cursor = (st.blades_sub_cursor + 1) % 3;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            if (st.blades_sub_cursor == 0) st.blade_edit.cycle_scope();
                            else if (st.blades_sub_cursor == 1) st.blade_edit.cycle_role();
                            else st.blade_edit.cycle_element();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up) {
                            st.blades_subzone = 2;
                            st.blades_sub_cursor = std::clamp(st.blades_sub_cursor, 0, 2);
                            sync_slot_blade(st.blades_sub_cursor);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down || in.cancel) {
                            st.blades_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (st.blades_subzone == 2) {
                        // Equipped 3 Blade Slots strip (01/02/03): sync list on move, [A] sends focus to right actions!
                        if (in.left) {
                            st.blades_sub_cursor = (st.blades_sub_cursor + 2) % 3;
                            sync_slot_blade(st.blades_sub_cursor);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            st.blades_sub_cursor = (st.blades_sub_cursor + 1) % 3;
                            sync_slot_blade(st.blades_sub_cursor);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            sync_slot_blade(st.blades_sub_cursor);
                            if (!st.blade_actions.empty()) {
                                st.blades_subzone = 4;
                                st.blade_edit.set_action_cursor(0, static_cast<int>(st.blade_actions.size()));
                            } else {
                                st.blades_subzone = 0;
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up) {
                            st.blades_subzone = 3;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down) {
                            st.blades_subzone = 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.cancel) {
                            st.blades_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (st.blades_subzone == 3) {
                        // Top Driver selector pill
                        if (in.left) {
                            cycle_driver(-1);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right || in.confirm) {
                            cycle_driver(1);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down) {
                            st.blades_subzone = 2;
                            st.blades_sub_cursor = 0;
                            sync_slot_blade(0);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.cancel) {
                            st.blades_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up) {
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (st.blades_subzone == 4) {
                        // Bottom-right 2-column action button grid
                        const int n_act = (std::min)(static_cast<int>(st.blade_actions.size()), 5);
                        if (n_act <= 0) {
                            st.blades_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else {
                            const int cur = std::clamp(st.blade_edit.action_cursor(), 0, n_act - 1);
                            if (in.cancel) {
                                st.blades_subzone = 0;
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.left) {
                                if (cur % 2 == 0) st.blades_subzone = 0;
                                else st.blade_edit.set_action_cursor(cur - 1, n_act);
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.right) {
                                if (cur % 2 == 0 && cur + 1 < n_act) st.blade_edit.set_action_cursor(cur + 1, n_act);
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.up) {
                                if (cur >= 2) st.blade_edit.set_action_cursor(cur - 2, n_act);
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.down) {
                                if (cur + 2 < n_act) st.blade_edit.set_action_cursor(cur + 2, n_act);
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.confirm) {
                                st.blade_edit.begin_action(st.blade_actions[static_cast<size_t>(cur)], in.now_sec);
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.action_x) {
                                st.blade_edit.cycle_action_cursor(n_act);
                                cmd.kind = shell::CommandKind::Consumed;
                            }
                        }
                    } else {
                        // subzone 0 (blade list)
                        if (in.up) {
                            const int total = static_cast<int>(st.blade_rows.size());
                            if (total == 0 || st.blade_edit.selected_row() <= 0) {
                                st.blades_subzone = 1;
                                st.blades_sub_cursor = 0;
                            } else {
                                const int next = st.blade_edit.selected_row() - 1;
                                st.blade_edit.set_selection(next, total, B.list.visible_rows,
                                                            st.blade_rows[static_cast<size_t>(next)].id, false, in.now_sec);
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down) {
                            const int total = static_cast<int>(st.blade_rows.size());
                            if (total > 0) {
                                const int next = std::clamp(st.blade_edit.selected_row() + 1, 0, total - 1);
                                st.blade_edit.set_selection(next, total, B.list.visible_rows,
                                                            st.blade_rows[static_cast<size_t>(next)].id, false, in.now_sec);
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            if (!st.blade_actions.empty()) {
                                st.blades_subzone = 4;
                                st.blade_edit.set_action_cursor(
                                    std::clamp(st.blade_edit.action_cursor(), 0, static_cast<int>(st.blade_actions.size()) - 1),
                                    static_cast<int>(st.blade_actions.size()));
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.action_x) {
                            if (!st.blade_actions.empty()) {
                                st.blade_edit.cycle_action_cursor(static_cast<int>(st.blade_actions.size()));
                            } else {
                                st.blade_edit.cycle_scope();
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm && !st.blade_actions.empty()) {
                            const int ai = std::clamp(st.blade_edit.action_cursor(), 0,
                                                      static_cast<int>(st.blade_actions.size()) - 1);
                            st.blade_edit.begin_action(st.blade_actions[static_cast<size_t>(ai)], in.now_sec);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                }
            } else if (cmd.kind == shell::CommandKind::None && in_party &&
                       st.party_subtab == blades_ui::PartySubTab::FieldSkills && party_content) {
                const auto F = blades_ui::compute_field_layout(party_body, sc, L.compact);
                if (in.action_x || (in.mouse_click && in.mouse_in_safe &&
                                    ui::logic::point_in_rect(in.mouse_x, in.mouse_y, F.codex_toggle_btn))) {
                    st.field_state.showing_links = !st.field_state.showing_links;
                    st.field_state.link_cursor = 0;
                    st.field_state.link_scroll = 0;
                    st.field_subzone = 0;
                    if (in.mouse_click) st.ctrl.set_focus_zone(shell::FocusZone::Content);
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.mouse_click && in.mouse_in_safe) {
                    st.ctrl.set_focus_zone(shell::FocusZone::Content);
                    st.field_subzone = 0;
                    for (int i = 0; i < 3; ++i) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, F.mode_pills[static_cast<size_t>(i)])) {
                            st.field_state.mode = static_cast<blades_ui::FieldFilterMode>(i);
                            st.field_state.selected_row = 0;
                            st.field_state.scroll_top = 0;
                            st.field_state.showing_links = false;
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                            break;
                        }
                    }
                    if (cmd.kind == shell::CommandKind::None) {
                        const int hit = F.list.hit_row(in.mouse_x, in.mouse_y, st.field_state.scroll_top,
                                                       static_cast<int>(st.field_skill_ids.size()));
                        if (hit >= 0) {
                            st.field_state.selected_row = hit;
                            st.field_state.showing_links = false;
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (st.field_state.showing_links) {
                            const int lhit = F.link_list.hit_row(in.mouse_x, in.mouse_y, st.field_state.link_scroll,
                                                                 static_cast<int>(st.field_links.size()));
                            if (lhit >= 0) {
                                st.field_state.link_cursor = lhit;
                                codex_jump = st.field_links[static_cast<size_t>(lhit)];
                                cmd.kind = shell::CommandKind::Consumed;
                            }
                        }
                    }
                } else if (st.field_subzone == 1 && !st.field_state.showing_links) {
                    if (in.left) {
                        st.field_sub_cursor = (st.field_sub_cursor + 2) % 3;
                        st.field_state.mode = static_cast<blades_ui::FieldFilterMode>(st.field_sub_cursor);
                        st.field_state.selected_row = 0;
                        st.field_state.scroll_top = 0;
                        rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.right) {
                        st.field_sub_cursor = (st.field_sub_cursor + 1) % 3;
                        st.field_state.mode = static_cast<blades_ui::FieldFilterMode>(st.field_sub_cursor);
                        st.field_state.selected_row = 0;
                        st.field_state.scroll_top = 0;
                        rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.down || in.confirm || in.cancel) {
                        st.field_subzone = 0;
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.up) {
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                } else if (in.right && !st.field_state.showing_links) {
                    st.field_state.showing_links = true;
                    st.field_state.link_cursor = 0;
                    st.field_state.link_scroll = 0;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.left && st.field_state.showing_links) {
                    st.field_state.showing_links = false;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.up && !st.field_state.showing_links &&
                           (st.field_skill_ids.empty() || st.field_state.selected_row <= 0)) {
                    st.field_subzone = 1;
                    st.field_sub_cursor = static_cast<int>(st.field_state.mode);
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                    const int step = (in.down || in.mouse_wheel_y < 0.f) ? 1 : -1;
                    if (st.field_state.showing_links && !st.field_links.empty()) {
                        const int n = static_cast<int>(st.field_links.size());
                        st.field_state.link_cursor = std::clamp(st.field_state.link_cursor + step, 0, n - 1);
                        st.field_state.link_scroll = ui::logic::adjust_scroll_offset(
                            st.field_state.link_cursor, st.field_state.link_scroll, F.link_list.visible_rows, n);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (!st.field_skill_ids.empty()) {
                        const int n = static_cast<int>(st.field_skill_ids.size());
                        st.field_state.selected_row = std::clamp(st.field_state.selected_row + step, 0, n - 1);
                        st.field_state.scroll_top = ui::logic::adjust_scroll_offset(
                            st.field_state.selected_row, st.field_state.scroll_top, F.list.visible_rows, n);
                        rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                } else if (in.confirm && st.field_state.showing_links && !st.field_links.empty()) {
                    const int li = std::clamp(st.field_state.link_cursor, 0, static_cast<int>(st.field_links.size()) - 1);
                    codex_jump = st.field_links[static_cast<size_t>(li)];
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.cancel && st.field_state.showing_links) {
                    st.field_state.showing_links = false;
                    cmd.kind = shell::CommandKind::Consumed;
                }
            }

            // Route P5-4 Scheme A Character Management (Driver Overview <-> Blade Detail + Ring Slots & Candidate Pickers).
            // Scheme 2: Also enables direct lightweight 3D orbit/pan/zoom/reset right on the central Character stage!
            const bool in_char = (st.ctrl.active_section() == shell::Section::Character);
            if (cmd.kind == shell::CommandKind::None && in_char) {
                const auto CL = character_ui::compute_character_layout(
                    L.workspace, sc, L.compact, st.char_ctrl, static_cast<int>(st.char_data.party_drivers.size()));

                // Compute central 3D model interaction area (above the bottom Blade/Driver cards so clicks never collide).
                shell::Rect2D stage_vp = CL.center_stage;
                if (st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview && CL.blade_cards[0].h > 0.f) {
                    stage_vp.h = (std::max)(80.f * sc, CL.blade_cards[0].y - stage_vp.y - 6.f * sc);
                } else if (st.char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail && CL.linked_driver_card.h > 0.f) {
                    stage_vp.h = (std::max)(80.f * sc, CL.linked_driver_card.y - stage_vp.y - 6.f * sc);
                }

                if (st.studio_owned) {
                    const bool in_stage = in.mouse_in_safe && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, stage_vp);
                    if (e.reset_view) {
                        studio::set_camera_preset(studio::CameraPreset::Full);
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                    // Left-drag orbit on 3D character
                    if (e.mouse_click && in_stage) {
                        st.char_vp_dragging = true;
                        st.char_vp_x = in.mouse_x;
                        st.char_vp_y = in.mouse_y;
                    }
                    if (!e.mouse_down) st.char_vp_dragging = false;
                    if (st.char_vp_dragging && e.mouse_down && in.mouse_in_safe) {
                        const float dx = in.mouse_x - st.char_vp_x;
                        const float dy = in.mouse_y - st.char_vp_y;
                        if (std::fabs(dx) > 0.5f || std::fabs(dy) > 0.5f) {
                            studio::orbit(dx * 0.008f, dy * 0.006f);
                            st.char_vp_x = in.mouse_x;
                            st.char_vp_y = in.mouse_y;
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                    // Right/middle-drag pan on 3D character
                    if (e.mouse_pan_click && in_stage) {
                        st.char_vp_panning = true;
                        st.char_vp_x = in.mouse_x;
                        st.char_vp_y = in.mouse_y;
                    }
                    if (!e.mouse_pan_down) st.char_vp_panning = false;
                    if (st.char_vp_panning && e.mouse_pan_down && in.mouse_in_safe) {
                        const float dx = in.mouse_x - st.char_vp_x;
                        const float dy = in.mouse_y - st.char_vp_y;
                        if (std::fabs(dx) > 0.5f || std::fabs(dy) > 0.5f) {
                            studio::pan(-dx * 0.002f, dy * 0.002f);
                            st.char_vp_x = in.mouse_x;
                            st.char_vp_y = in.mouse_y;
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                    // Mouse wheel zoom when pointer is over the central 3D model
                    if (cmd.kind == shell::CommandKind::None && !st.char_ctrl.is_modal() && in_stage &&
                        std::fabs(in.mouse_wheel_y) > 0.001f) {
                        studio::zoom(in.mouse_wheel_y * 0.35f);
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                    // Gamepad right stick smooth orbit & ZL/ZR smooth 3D zoom (Scheme 2 keeps ZL/ZR for 3D zoom)
                    if (!st.char_ctrl.is_modal()) {
                        const float step_dt = std::clamp(e.dt_sec, 0.001f, 0.05f);
                        if (std::fabs(e.stick_rx) > 0.12f || std::fabs(e.stick_ry) > 0.12f) {
                            studio::orbit(e.stick_rx * step_dt * 2.2f, e.stick_ry * step_dt * 1.5f);
                        }
                        if (e.zoom_in != e.zoom_out) {
                            studio::zoom((e.zoom_in ? 1.f : -1.f) * step_dt * 3.5f);
                        }
                    }
                }
            }
            if (cmd.kind == shell::CommandKind::None && in_char &&
                (st.ctrl.focus_zone() == shell::FocusZone::Content || st.char_ctrl.is_modal() || mouse_in_ws)) {
                const auto CL = character_ui::compute_character_layout(
                    L.workspace, sc, L.compact, st.char_ctrl, static_cast<int>(st.char_data.party_drivers.size()));
                const auto exp = st.char_ctrl.active_expansion_mode();
                const int vis_cands = exp == character_ui::CandidateExpansionMode::InlineSubList
                                          ? CL.inline_list.visible_rows
                                          : CL.drawer_list.visible_rows;

                // Direct mouse interactions inside Character workspace
                if (in.mouse_click && in.mouse_in_safe) {
                    bool handled = false;
                    if (st.char_ctrl.is_confirming()) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.apply_btn)) {
                            character_ui::CharacterInput ci{};
                            ci.confirm = true; ci.now_sec = in.now_sec;
                            char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                    st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.cancel_btn)) {
                            st.char_ctrl.cancel_edit();
                            handled = true;
                        }
                    } else if (st.char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail &&
                               ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.back_pill)) {
                        st.char_ctrl.return_to_driver();
                        handled = true;
                    } else if (st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview && !st.char_ctrl.is_modal()) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.prev_driver_btn)) {
                            character_ui::CharacterInput ci{}; ci.prev_driver = true; ci.now_sec = in.now_sec;
                            st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                      st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.next_driver_btn)) {
                            character_ui::CharacterInput ci{}; ci.next_driver = true; ci.now_sec = in.now_sec;
                            st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                      st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        }
                        for (size_t i = 0; !handled && i < CL.driver_pills.size() && i < st.char_data.party_drivers.size(); ++i) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.driver_pills[i])) {
                                st.char_ctrl.set_driver(st.char_data.party_drivers[i]);
                                handled = true;
                                break;
                            }
                        }
                    }

                    if (!handled && exp == character_ui::CandidateExpansionMode::HighDensityDrawer) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.drawer_close_pill)) {
                            st.char_ctrl.cancel_edit();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.drawer_filter_pill)) {
                            character_ui::CharacterInput ci{}; ci.secondary = true; ci.now_sec = in.now_sec;
                            st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                      st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.drawer_sort_pill)) {
                            if (st.char_ctrl.is_arts_picker()) {
                                st.char_ctrl.cycle_arts_weapon(st.char_data.arts_weapon_types, 1);
                            } else {
                                character_ui::CharacterInput ci{}; ci.tertiary = true; ci.now_sec = in.now_sec;
                                st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                          st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            }
                            handled = true;
                        } else if (st.char_ctrl.is_arts_picker()) {
                            for (int ai = 0; ai < 4; ++ai) {
                                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.art_action_btns[static_cast<size_t>(ai)])) {
                                    const bool same_act = (st.char_ctrl.arts_action() == static_cast<uint8_t>(ai));
                                    st.char_ctrl.set_arts_action(static_cast<uint8_t>(ai));
                                    rebuild_character_data_locked(st, guide::shared_codex_store());
                                    if (same_act) {
                                        character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                                        char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                                st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                                    }
                                    handled = true;
                                    break;
                                }
                            }
                        }
                        if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.apply_btn)) {
                            character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                            char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                    st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.cancel_btn)) {
                            st.char_ctrl.cancel_edit();
                            handled = true;
                        } else if (!handled) {
                            const int hit = CL.drawer_list.hit_row(in.mouse_x, in.mouse_y, st.char_ctrl.candidate_scroll(),
                                                                   static_cast<int>(st.char_data.candidates.size()));
                            if (hit >= 0) {
                                const bool same = (hit == st.char_ctrl.candidate_cursor());
                                st.char_ctrl.select_candidate_index(hit, static_cast<int>(st.char_data.candidates.size()), vis_cands);
                                if (same) {
                                    character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                                    char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                            st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                                }
                                handled = true;
                            }
                        }
                    } else if (!handled && exp == character_ui::CandidateExpansionMode::InlineSubList) {
                        const int hit = CL.inline_list.hit_row(in.mouse_x, in.mouse_y, st.char_ctrl.candidate_scroll(),
                                                               static_cast<int>(st.char_data.candidates.size()));
                        if (hit >= 0) {
                            const bool same = (hit == st.char_ctrl.candidate_cursor());
                            st.char_ctrl.select_candidate_index(hit, static_cast<int>(st.char_data.candidates.size()), vis_cands);
                            if (same) {
                                character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                                char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                        st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            }
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.apply_btn)) {
                            character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                            char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                    st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.cancel_btn)) {
                            st.char_ctrl.cancel_edit();
                            handled = true;
                        }
                    } else if (!handled && st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview) {
                        for (int i = 0; i < 3 && !handled; ++i) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.acc_slots[static_cast<size_t>(i)])) {
                                st.char_ctrl.set_driver_slot(static_cast<character_ui::DriverRingSlot>(i));
                                if (st.char_data.accessories[static_cast<size_t>(i)].unlocked) {
                                    st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                                } else {
                                    st.char_ctrl.set_notice("该饰品槽位尚未解锁", "This accessory slot is still locked.", true);
                                }
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.blade_swap_btns[static_cast<size_t>(i)])) {
                                char_action = character_ui::CharacterCommand{
                                    character_ui::CharacterCommandKind::OpenBladeSwap, st.char_data.driver_id,
                                    st.char_data.engaged_blades[static_cast<size_t>(i)], static_cast<uint8_t>(i), 0, true};
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.blade_cards[static_cast<size_t>(i)])) {
                                const uint16_t bid = st.char_data.engaged_blades[static_cast<size_t>(i)];
                                if (bid) st.char_ctrl.enter_blade_detail(bid, i, st.char_data.driver_id);
                                else char_action = character_ui::CharacterCommand{
                                    character_ui::CharacterCommandKind::OpenBladeSwap, st.char_data.driver_id, 0, static_cast<uint8_t>(i), 0, true};
                                handled = true;
                            }
                        }
                        for (int i = 0; i < 3 && !handled; ++i) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.pouch_slots[static_cast<size_t>(i)])) {
                                st.char_ctrl.set_driver_slot(static_cast<character_ui::DriverRingSlot>(
                                    static_cast<int>(character_ui::DriverRingSlot::Pouch0) + i));
                                if (st.char_data.pouches[static_cast<size_t>(i)].unlocked) {
                                    st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                                } else {
                                    st.char_ctrl.set_notice("该收纳包槽位尚未解锁（剧情/扩展包/二周目）",
                                                            "This pouch slot is locked (story / expansion kit / NG+).", true);
                                }
                                handled = true;
                            }
                        }
                        if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.arts_slot)) {
                            st.char_ctrl.set_driver_slot(character_ui::DriverRingSlot::Arts);
                            st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                            handled = true;
                        }
                        if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.appear_slot)) {
                            char_action = character_ui::CharacterCommand{
                                character_ui::CharacterCommandKind::OpenFittingRoom, st.char_data.driver_id, 0, 0, 0, true};
                            handled = true;
                        }
                    } else if (!handled && st.char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.chip_slot)) {
                            st.char_ctrl.set_blade_slot(character_ui::BladeRingSlot::CoreChip);
                            st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.linked_driver_card)) {
                            st.char_ctrl.return_to_driver();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.weapon_look_slot)) {
                            char_action = character_ui::CharacterCommand{
                                character_ui::CharacterCommandKind::OpenFittingRoom, st.char_data.blade_owner_driver,
                                st.char_data.blade_id, 0, 0, false};
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.affinity_slot)) {
                            char_action = character_ui::CharacterCommand{
                                character_ui::CharacterCommandKind::OpenCodexAffinity, st.char_data.blade_owner_driver,
                                st.char_data.blade_id, 0, 0, false};
                            handled = true;
                        } else {
                            for (int i = 0; i < 3; ++i) {
                                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.aux_slots[static_cast<size_t>(i)])) {
                                    st.char_ctrl.set_blade_slot(static_cast<character_ui::BladeRingSlot>(
                                        static_cast<int>(character_ui::BladeRingSlot::AuxCore0) + i));
                                    st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                                    handled = true;
                                    break;
                                }
                            }
                        }
                    }

                    if (handled) {
                        st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        rebuild_character_data_locked(st, guide::shared_codex_store());
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                } else if (st.char_ctrl.is_modal() && std::fabs(in.mouse_wheel_y) > 0.001f) {
                    const int step = in.mouse_wheel_y < 0.f ? 1 : -1;
                    st.char_ctrl.select_candidate_index(st.char_ctrl.candidate_cursor() + step,
                                                        static_cast<int>(st.char_data.candidates.size()), vis_cands);
                    rebuild_character_data_locked(st, guide::shared_codex_store());
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (!st.char_ctrl.is_modal() &&
                           st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview &&
                           std::fabs(in.mouse_wheel_y) > 0.001f && in.mouse_in_safe &&
                           ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.right_col)) {
                    const int step = in.mouse_wheel_y < 0.f ? 1 : -1;
                    const int total_sk = static_cast<int>(st.char_data.driver_affinity_skills.size());
                    st.char_ctrl.scroll_affinity(step, (std::max)(0, total_sk - 1));
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.up || in.down || in.left || in.right || in.confirm || in.cancel ||
                           in.action_x || in.action_y || e.tab_prev || e.tab_next) {
                    // Scheme 2: D-pad/stick never escapes Content on Left; only B in DriverOverview Browse returns to LeftRail.
                    const bool pass_to_rail =
                        !st.char_ctrl.is_modal() &&
                        st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview &&
                        in.cancel;
                    if (!pass_to_rail) {
                        bool pre_handled = false;
                        // Story/NG+ slot lock guard on gamepad [A] for Accessory / Pouch slots
                        if (!st.char_ctrl.is_modal() && in.confirm &&
                            st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview) {
                            const int ai = character_ui::driver_accessory_slot_index(st.char_ctrl.driver_slot());
                            const int pi = character_ui::driver_pouch_slot_index(st.char_ctrl.driver_slot());
                            if (ai >= 0 && !st.char_data.accessories[static_cast<size_t>(ai)].unlocked) {
                                st.char_ctrl.set_notice("该饰品槽位尚未解锁", "This accessory slot is still locked.", true);
                                pre_handled = true;
                            } else if (pi >= 0 && !st.char_data.pouches[static_cast<size_t>(pi)].unlocked) {
                                st.char_ctrl.set_notice("该收纳包槽位尚未解锁（剧情/扩展包/二周目）",
                                                        "This pouch slot is locked (story / expansion kit / NG+).", true);
                                pre_handled = true;
                            }
                        }
                        // [Y] inside Driver Arts picker cycles learned weapon types for the current Driver!
                        if (!pre_handled && st.char_ctrl.is_arts_picker() && !st.char_ctrl.is_confirming() && in.action_y) {
                            st.char_ctrl.cycle_arts_weapon(st.char_data.arts_weapon_types, 1);
                            rebuild_character_data_locked(st, guide::shared_codex_store());
                            pre_handled = true;
                        }
                        if (pre_handled) {
                            cmd.kind = shell::CommandKind::Consumed;
                        } else {
                            character_ui::CharacterInput ci{};
                            ci.up = in.up; ci.down = in.down; ci.left = in.left; ci.right = in.right;
                            ci.confirm = in.confirm; ci.cancel = in.cancel;
                            ci.secondary = in.action_x; ci.tertiary = in.action_y;
                            ci.prev_driver = e.tab_prev;
                            ci.next_driver = e.tab_next;
                            ci.now_sec = in.now_sec;
                            const auto ccmd = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                        st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            if (ccmd.kind != character_ui::CharacterCommandKind::None) {
                                rebuild_character_data_locked(st, guide::shared_codex_store());
                                if (ccmd.kind != character_ui::CharacterCommandKind::Consumed &&
                                    ccmd.kind != character_ui::CharacterCommandKind::EnterBladeDetail &&
                                    ccmd.kind != character_ui::CharacterCommandKind::ReturnToDriver) {
                                    char_action = ccmd;
                                }
                                cmd.kind = shell::CommandKind::Consumed;
                            }
                        }
                    }
                }
            }

            // Route Unified F2-Save-Style 17-Slot Presets Center (00 Auto-Backup + 01..16 Manual)
            if (cmd.kind == shell::CommandKind::None && st.ctrl.active_section() == shell::Section::Presets &&
                (st.ctrl.focus_zone() == shell::FocusZone::Content || st.party_presets_ctrl.is_modal() || mouse_in_ws)) {
                const auto P = presets_ui::compute_presets_layout(L.workspace, sc, L.compact);
                auto& pc = st.party_presets_ctrl;
                const auto& store = guide::shared_codex_store();
                const bool english = ui::hub_english();

                auto eval_look_plan = [&](bool& look_valid_dirty, bool& look_blocked) {
                    st.preset_look_draft.reset();
                    look_valid_dirty = false;
                    look_blocked = false;
                    if (!pc.selected_occupied() || !pc.scope().appearance || !store.loaded) return;
                    auto look = pc.selected_entry().preset.look;
                    look["name"] = "";
                    guide::fitting::TeamDraft draft;
                    draft.reset_from_applied(st.studio_fit.capture_team(store));
                    const bool valid = store.mods_added && !st.fitting_draft_dirty &&
                                       st.studio_fit.valid_team(store, look);
                    if (valid) {
                        draft.load_preset(look, -1);
                        if (draft.dirty()) {
                            look_valid_dirty = true;
                            st.preset_look_draft = std::move(draft);
                        }
                    } else {
                        look_blocked = true;
                    }
                };

                auto open_load_modal = [&]() {
                    if (!pc.selected_occupied() || !store.loaded) return;
                    bool lvd = false, lblk = false;
                    eval_look_plan(lvd, lblk);
                    pc.begin_load_modal(st.live_snap, store.index, st.party_presets_gate, lvd, lblk, in.now_sec);
                };

                auto replan_load_modal = [&]() {
                    if (!pc.selected_occupied() || !store.loaded) return;
                    bool lvd = false, lblk = false;
                    eval_look_plan(lvd, lblk);
                    pc.recompute_review_plans(st.live_snap, store.index, st.party_presets_gate, lvd, lblk, in.now_sec);
                };

                auto activate_selected_slot = [&]() {
                    if (pc.selected_occupied()) {
                        open_load_modal();
                    } else if (pc.selected_slot() == presets_ui::kAutoBackupSlot) {
                        pc.set_notice("00 号位为换队前自动快照，加载任意手动预设时自动生成",
                                      "Slot 00 is auto-captured before loading any manual preset.", true);
                    } else {
                        pc.open_save_dialog(presets_ui::SaveDialogMode::SaveNew, english);
                    }
                };

                if (in.mouse_click && in.mouse_in_safe) {
                    bool handled = false;
                    if (!pc.is_modal()) {
                        const float pad = (L.compact ? 14.f : 18.f) * sc;
                        const float rx = P.right_card.x + pad;
                        const float rw = P.right_card.w - pad * 2.f;
                        const shell::Rect2D full_bar{rx, P.action_btns[0].y, rw, P.action_btns[0].h};
                        const bool is_auto = (pc.selected_slot() == presets_ui::kAutoBackupSlot);

                        if (pc.selected_occupied() && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.detail_toggle_btn)) {
                            pc.toggle_gear_detail();
                            handled = true;
                        } else if (!pc.selected_occupied() && !is_auto &&
                                   ui::logic::point_in_rect(in.mouse_x, in.mouse_y, full_bar)) {
                            pc.open_save_dialog(presets_ui::SaveDialogMode::SaveNew, english);
                            handled = true;
                        } else if (pc.selected_occupied() && is_auto &&
                                   ui::logic::point_in_rect(in.mouse_x, in.mouse_y, full_bar)) {
                            open_load_modal();
                            handled = true;
                        } else if (pc.selected_occupied() && !is_auto) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.action_btns[0])) {
                                open_load_modal();
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.action_btns[1])) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Overwrite, english);
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.action_btns[2])) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Rename, english);
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.action_btns[3])) {
                                pc.toggle_lock_selected();
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.action_btns[4])) {
                                pc.begin_confirm_delete();
                                handled = true;
                            }
                        }

                        if (!handled) {
                            const int hit = P.list.hit_row(in.mouse_x, in.mouse_y, pc.scroll_top(),
                                                           presets_ui::kTotalSlotCount);
                            if (hit >= 0) {
                                const bool is_dbl = (hit == st.presets_last_click_slot) &&
                                                    (in.now_sec - st.presets_last_click_sec <= 0.38);
                                st.presets_last_click_slot = hit;
                                st.presets_last_click_sec = in.now_sec;
                                pc.select_slot(hit, P.list.visible_rows);
                                st.presets_subzone = 0;
                                if (is_dbl) {
                                    st.presets_last_click_slot = -1;
                                    activate_selected_slot();
                                }
                                handled = true;
                            }
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::SaveDialog) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_name_box)) {
                            pc.set_name_typing(true);
                            update_typing = true;
                            typing_active = true;
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_confirm_btn)) {
                            pc.set_name_typing(false);
                            update_typing = true;
                            typing_active = false;
                            pc.confirm_save_dialog(st.live_snap,
                                                   guide::fitting::active_look(st.studio_fit.capture_team(store)),
                                                   english);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_cancel_btn)) {
                            pc.cancel_or_back(st.live_snap);
                            update_typing = true;
                            typing_active = false;
                            handled = true;
                        } else {
                            for (int i = 0; i < presets_ui::kPresetTagCount; ++i) {
                                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                             P.modal_tag_pills[static_cast<size_t>(i)])) {
                                    pc.select_draft_tag(static_cast<uint8_t>(i), english);
                                    pc.set_modal_cursor(8);
                                    update_typing = true;
                                    typing_active = pc.is_typing();
                                    handled = true;
                                    break;
                                }
                            }
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::ConfirmDelete) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_confirm_btn)) {
                            pc.delete_selected();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_cancel_btn)) {
                            pc.cancel_or_back(st.live_snap);
                            handled = true;
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::Review) {
                        for (int i = 0; i < 4; ++i) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                         P.modal_scope_checks[static_cast<size_t>(i)])) {
                                pc.toggle_scope(i);
                                pc.set_modal_cursor(i);
                                replan_load_modal();
                                handled = true;
                                break;
                            }
                        }
                        if (!handled) {
                            for (int i = 0; i < 2; ++i) {
                                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                             P.modal_consumable_checks[static_cast<size_t>(i)])) {
                                    pc.toggle_consumable(i);
                                    pc.set_modal_cursor(4 + i);
                                    replan_load_modal();
                                    handled = true;
                                    break;
                                }
                            }
                        }
                        if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_confirm_btn)) {
                            preset_cmd = pc.confirm_review(st.live_snap, st.party_presets_gate, in.now_sec);
                            handled = true;
                        } else if (!handled && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_cancel_btn)) {
                            preset_cmd = pc.cancel_or_back(st.live_snap);
                            handled = true;
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::SpendConfirm) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_confirm_btn)) {
                            preset_cmd = pc.confirm_review(st.live_snap, st.party_presets_gate, in.now_sec);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_cancel_btn)) {
                            preset_cmd = pc.cancel_or_back(st.live_snap);
                            handled = true;
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::Running) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_cancel_btn)) {
                            preset_cmd = pc.cancel_or_back(st.live_snap);
                            handled = true;
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::Report) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.modal_confirm_btn)) {
                            pc.cancel_or_back(st.live_snap);
                            handled = true;
                        }
                    }
                    if (handled) {
                        st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                } else if (pc.is_modal()) {
                    if (pc.phase() == presets_ui::PartyPresetPhase::SaveDialog) {
                        if (e.toggle_pure_view) {  // [H] toggles custom name typing
                            pc.set_name_typing(!pc.is_typing());
                            update_typing = true;
                            typing_active = pc.is_typing();
                        } else if (pc.is_typing()) {
                            if (in.cancel || in.confirm) {
                                pc.set_name_typing(false);
                                update_typing = true;
                                typing_active = false;
                                if (in.confirm) pc.set_modal_cursor(8);
                            }
                        } else {
                            int cur = std::clamp(pc.modal_cursor(), 0, 9);
                            if (in.cancel) {
                                pc.cancel_or_back(st.live_snap);
                                update_typing = true;
                                typing_active = false;
                            } else if (in.left) {
                                if (cur < 8) cur = (cur / 4) * 4 + ((cur % 4) + 3) % 4;
                                else cur = (cur == 9) ? 8 : 9;
                                pc.set_modal_cursor(cur);
                            } else if (in.right) {
                                if (cur < 8) cur = (cur / 4) * 4 + ((cur % 4) + 1) % 4;
                                else cur = (cur == 8) ? 9 : 8;
                                pc.set_modal_cursor(cur);
                            } else if (in.up) {
                                if (cur >= 8) cur = (cur == 8) ? 4 : 6;
                                else if (cur >= 4) cur -= 4;
                                pc.set_modal_cursor(cur);
                            } else if (in.down) {
                                if (cur < 4) cur += 4;
                                else if (cur < 8) cur = (cur < 6) ? 8 : 9;
                                pc.set_modal_cursor(cur);
                            } else if (in.confirm) {
                                if (cur < 8) {
                                    pc.select_draft_tag(static_cast<uint8_t>(cur), english);
                                    update_typing = true;
                                    typing_active = pc.is_typing();
                                    if (!pc.is_typing()) pc.set_modal_cursor(8);
                                } else if (cur == 8) {
                                    pc.confirm_save_dialog(st.live_snap,
                                                           guide::fitting::active_look(st.studio_fit.capture_team(store)),
                                                           english);
                                    update_typing = true;
                                    typing_active = false;
                                } else {
                                    pc.cancel_or_back(st.live_snap);
                                    update_typing = true;
                                    typing_active = false;
                                }
                            }
                        }
                    } else if (pc.phase() == presets_ui::PartyPresetPhase::Review) {
                        int cur = std::clamp(pc.modal_cursor(), 0, 7);
                        if (in.cancel) {
                            preset_cmd = pc.cancel_or_back(st.live_snap);
                        } else if (std::fabs(in.mouse_wheel_y) > 0.001f) {
                            pc.scroll_detail(in.mouse_wheel_y < 0.f ? 1 : -1, 64, P.modal_list.visible_rows);
                        } else if (in.left) {
                            if (cur % 2 == 1) pc.set_modal_cursor(cur - 1);
                        } else if (in.right) {
                            if (cur % 2 == 0) pc.set_modal_cursor(cur + 1);
                        } else if (in.up) {
                            if (cur >= 2) pc.set_modal_cursor(cur - 2);
                        } else if (in.down) {
                            if (cur + 2 <= 7) pc.set_modal_cursor(cur + 2);
                        } else if (in.confirm) {
                            if (cur < 4) {
                                pc.toggle_scope(cur);
                                replan_load_modal();
                            } else if (cur < 6) {
                                pc.toggle_consumable(cur - 4);
                                replan_load_modal();
                            } else if (cur == 6) {
                                preset_cmd = pc.confirm_review(st.live_snap, st.party_presets_gate, in.now_sec);
                            } else {
                                preset_cmd = pc.cancel_or_back(st.live_snap);
                            }
                        }
                    } else {
                        if (in.cancel) {
                            preset_cmd = pc.cancel_or_back(st.live_snap);
                        } else if (in.confirm) {
                            if (pc.phase() == presets_ui::PartyPresetPhase::ConfirmDelete) {
                                pc.delete_selected();
                            } else if (pc.phase() == presets_ui::PartyPresetPhase::SpendConfirm) {
                                preset_cmd = pc.confirm_review(st.live_snap, st.party_presets_gate, in.now_sec);
                            } else if (pc.phase() == presets_ui::PartyPresetPhase::Report) {
                                pc.cancel_or_back(st.live_snap);
                            }
                        } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                            const int step = (in.down || in.mouse_wheel_y < 0.f) ? 1 : -1;
                            pc.scroll_detail(step, 64, P.modal_list.visible_rows);
                        }
                    }
                    cmd.kind = shell::CommandKind::Consumed;
                } else {
                    const bool is_auto = (pc.selected_slot() == presets_ui::kAutoBackupSlot);
                    if (st.presets_subzone == 1) {
                        const int max_act = (pc.selected_occupied() && !is_auto) ? 4 : 0;
                        int cur = std::clamp(st.presets_sub_cursor, 0, max_act);
                        if (in.cancel) {
                            st.presets_subzone = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.left) {
                            if (cur == 0) st.presets_subzone = 0;
                            else st.presets_sub_cursor = cur - 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            if (cur < max_act) st.presets_sub_cursor = cur + 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            if (!pc.selected_occupied()) {
                                activate_selected_slot();
                            } else if (is_auto || cur == 0) {
                                open_load_modal();
                            } else if (cur == 1) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Overwrite, english);
                            } else if (cur == 2) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Rename, english);
                            } else if (cur == 3) {
                                pc.toggle_lock_selected();
                            } else if (cur == 4) {
                                pc.begin_confirm_delete();
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else {
                        if (in.right) {
                            st.presets_subzone = 1;
                            st.presets_sub_cursor = 0;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                            const int step = (in.down || in.mouse_wheel_y < 0.f) ? 1 : -1;
                            if (pc.show_gear_detail() && in.mouse_in_safe &&
                                ui::logic::point_in_rect(in.mouse_x, in.mouse_y, P.detail_list.viewport)) {
                                pc.scroll_detail(step, 96, P.detail_list.visible_rows);
                            } else {
                                pc.select_slot(pc.selected_slot() + step, P.list.visible_rows);
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            activate_selected_slot();
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.action_x) {
                            if (pc.selected_occupied() && !is_auto) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Overwrite, english);
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.action_y) {
                            if (pc.selected_occupied() && !is_auto) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::Rename, english);
                            } else if (!pc.selected_occupied() && !is_auto) {
                                pc.open_save_dialog(presets_ui::SaveDialogMode::SaveNew, english);
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                }
            }

            // Route P5-5 Inventory Management (+ default-enabled P4.3 Bulk Clearance Sell)
            if (cmd.kind == shell::CommandKind::None && st.ctrl.active_section() == shell::Section::Inventory &&
                (st.ctrl.focus_zone() == shell::FocusZone::Content || st.inv_ctrl.is_modal() ||
                 st.inv_ctrl.search_typing() || mouse_in_ws)) {
                const auto IL = inventory_ui::compute_inventory_layout(L.workspace, sc, L.compact);
                static const ::alvis::bag::Catalog kEmptyCat{};
                static const ::alvis::bag::Holdings kEmptyStk{};
                const auto& cat = st.bag_snap.catalog ? *st.bag_snap.catalog : kEmptyCat;
                const auto& stk = st.bag_snap.stock ? *st.bag_snap.stock : kEmptyStk;
                auto& ic = st.inv_ctrl;

                if (e.toggle_pure_view) {  // [H] toggles Pinyin/text search typing
                    ic.set_search_typing(!ic.search_typing());
                    update_typing = true;
                    typing_active = ic.search_typing();
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (ic.search_typing() && (in.cancel || in.confirm)) {
                    ic.set_search_typing(false);
                    update_typing = true;
                    typing_active = false;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.mouse_click && in.mouse_in_safe) {
                    bool handled = false;
                    if (ic.phase() == inventory_ui::InventoryPhase::SellReview) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.review_sell_btn)) {
                            inv_cmd = ic.confirm_sell(st.bag_snap.epoch, st.bag_snap.ready, cat, stk,
                                                      st.bag_snap.favorites, in.now_sec);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.cancel_sell_btn)) {
                            ic.exit_sell_mode();
                            handled = true;
                        }
                    } else if (ic.phase() != inventory_ui::InventoryPhase::Pending) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.cat_pill)) {
                            ic.cycle_category(1);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.filter_pill)) {
                            ic.cycle_filter();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.sort_pill)) {
                            ic.cycle_sort();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.search_box)) {
                            ic.set_search_typing(!ic.search_typing());
                            update_typing = true;
                            typing_active = ic.search_typing();
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.clear_search_btn)) {
                            ic.set_search_text({});
                            ic.set_search_typing(false);
                            update_typing = true;
                            typing_active = false;
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.sell_mode_btn)) {
                            if (ic.in_sell_flow()) ic.exit_sell_mode();
                            else ic.enter_sell_mode(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names,
                                                    ui::hub_english(), IL.list.visible_rows);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.fav_btn)) {
                            if (const uint32_t sid = ic.selected_item_id()) {
                                inv_cmd = inventory_ui::InventoryCommand{inventory_ui::InventoryCommandKind::ToggleFavorite, sid, {}};
                            }
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.mark_sell_btn)) {
                            ic.toggle_sell_mark(ic.selected_item_id(), cat, stk, st.bag_snap.favorites);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.select_all_btn)) {
                            ic.select_all_visible_sellable(cat, stk, st.bag_snap.favorites);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, IL.review_sell_btn)) {
                            ic.begin_sell_review(st.bag_snap.epoch, st.bag_snap.ready, st.bag_snap.gold, cat, stk,
                                                 st.bag_snap.favorites, in.now_sec);
                            handled = true;
                        } else {
                            const int hit = IL.list.hit_row(in.mouse_x, in.mouse_y, ic.scroll_top(),
                                                            static_cast<int>(ic.rows().size()));
                            if (hit >= 0) {
                                ic.select_row(hit, IL.list.visible_rows);
                                handled = true;
                            }
                        }
                    }
                    if (handled) {
                        st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                   IL.list.visible_rows, true);
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                } else if (ic.is_modal()) {
                    if (ic.phase() == inventory_ui::InventoryPhase::SellReview) {
                        if (in.cancel) ic.exit_sell_mode();
                        else if (in.confirm) inv_cmd = ic.confirm_sell(st.bag_snap.epoch, st.bag_snap.ready, cat, stk,
                                                                       st.bag_snap.favorites, in.now_sec);
                        else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                            ic.scroll_review((in.down || in.mouse_wheel_y < 0.f) ? 1 : -1, IL.review_list.visible_rows);
                        }
                    }
                    cmd.kind = shell::CommandKind::Consumed;
                } else {
                    if (e.tab_next) {
                        ic.cycle_category(1);
                        ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                   IL.list.visible_rows, false);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (e.tab_prev) {
                        ic.cycle_category(-1);
                        ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                   IL.list.visible_rows, false);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (st.inv_subzone == 1) {
                        // Top toolbar: 0=cat, 1=filter, 2=sort, 3=search, 4=clear, 5=bulk sell
                        if (in.left) { st.inv_sub_cursor = (st.inv_sub_cursor + 5) % 6; cmd.kind = shell::CommandKind::Consumed; }
                        else if (in.right) { st.inv_sub_cursor = (st.inv_sub_cursor + 1) % 6; cmd.kind = shell::CommandKind::Consumed; }
                        else if (in.down || in.cancel) { st.inv_subzone = 0; cmd.kind = shell::CommandKind::Consumed; }
                        else if (in.confirm) {
                            if (st.inv_sub_cursor == 0) ic.cycle_category(1);
                            else if (st.inv_sub_cursor == 1) ic.cycle_filter();
                            else if (st.inv_sub_cursor == 2) ic.cycle_sort();
                            else if (st.inv_sub_cursor == 3) {
                                ic.set_search_typing(!ic.search_typing());
                                update_typing = true;
                                typing_active = ic.search_typing();
                            } else if (st.inv_sub_cursor == 4) {
                                ic.set_search_text({});
                                ic.set_search_typing(false);
                                update_typing = true;
                                typing_active = false;
                            } else {
                                if (ic.in_sell_flow()) ic.exit_sell_mode();
                                else ic.enter_sell_mode(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names,
                                                        ui::hub_english(), IL.list.visible_rows);
                            }
                            ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                       IL.list.visible_rows, true);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up) { cmd.kind = shell::CommandKind::Consumed; }
                    } else if (st.inv_subzone == 2) {
                        // Right 2x2 action grid: 0=fav, 1=mark sell, 2=select all, 3=review sell
                        int cur = std::clamp(st.inv_sub_cursor, 0, 3);
                        if (in.cancel) { st.inv_subzone = 0; cmd.kind = shell::CommandKind::Consumed; }
                        else if (in.left) {
                            if (cur % 2 == 0) st.inv_subzone = 0;
                            else st.inv_sub_cursor = cur - 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            if (cur % 2 == 0) st.inv_sub_cursor = cur + 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up) {
                            if (cur >= 2) st.inv_sub_cursor = cur - 2;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.down) {
                            if (cur + 2 <= 3) st.inv_sub_cursor = cur + 2;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            if (cur == 0) {
                                if (const uint32_t sid = ic.selected_item_id()) {
                                    inv_cmd = inventory_ui::InventoryCommand{inventory_ui::InventoryCommandKind::ToggleFavorite, sid, {}};
                                }
                            } else if (cur == 1) {
                                ic.toggle_sell_mark(ic.selected_item_id(), cat, stk, st.bag_snap.favorites);
                            } else if (cur == 2) {
                                ic.select_all_visible_sellable(cat, stk, st.bag_snap.favorites);
                            } else {
                                ic.begin_sell_review(st.bag_snap.epoch, st.bag_snap.ready, st.bag_snap.gold, cat, stk,
                                                     st.bag_snap.favorites, in.now_sec);
                            }
                            ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                       IL.list.visible_rows, true);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (in.up && (ic.rows().empty() || ic.selected() <= 0)) {
                        st.inv_subzone = 1;
                        st.inv_sub_cursor = 0;
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.right) {
                        st.inv_subzone = 2;
                        st.inv_sub_cursor = 0;
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                        ic.select_row(ic.selected() + ((in.down || in.mouse_wheel_y < 0.f) ? 1 : -1), IL.list.visible_rows);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.action_y) {
                        ic.cycle_filter();
                        ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                   IL.list.visible_rows, false);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (e.toggle_hud_hide) {  // [U] cycles sort (same hotkey as legacy inventory)
                        ic.cycle_sort();
                        ic.rebuild(cat, stk, st.bag_snap.favorites, st.bag_snap.owner_names, ui::hub_english(),
                                   IL.list.visible_rows, true);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.action_x) {
                        if (const uint32_t sid = ic.selected_item_id()) {
                            inv_cmd = inventory_ui::InventoryCommand{inventory_ui::InventoryCommandKind::ToggleFavorite, sid, {}};
                        }
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.confirm) {
                        ic.toggle_sell_mark(ic.selected_item_id(), cat, stk, st.bag_snap.favorites);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.cancel && ic.in_sell_flow()) {
                        ic.exit_sell_mode();
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                }
            }

            // Route P5-5 Standalone Logos Section (Explicit edit boundary, OFF by default)
            if (cmd.kind == shell::CommandKind::None && st.ctrl.active_section() == shell::Section::Logos &&
                (st.ctrl.focus_zone() == shell::FocusZone::Content || st.logos_ctrl.is_modal() ||
                 st.logos_ctrl.stack_search_typing() || st.logos_gold_view.has_plan || mouse_in_ws)) {
                const auto LL = logos_ui::compute_logos_layout(L.workspace, sc, L.compact);
                static const ::alvis::bag::Catalog kEmptyCat{};
                static const ::alvis::bag::Holdings kEmptyStk{};
                const auto& cat = st.bag_snap.catalog ? *st.bag_snap.catalog : kEmptyCat;
                const auto& stk = st.bag_snap.stock ? *st.bag_snap.stock : kEmptyStk;
                auto& lc = st.logos_ctrl;

                auto toggle_boundary = [&]() {
                    const bool next = !lc.edits_unlocked();
                    lc.set_edits_unlocked(next);
                    if (!next) logos::panel.cancel_edit();
                    update_logos = true;
                    logos_open_want = true;
                    logos_edits_want = next;
                };

                if (lc.subtab() == logos_ui::LogosSubTab::Stacks && !lc.is_modal() && e.toggle_pure_view) {
                    lc.set_stack_search_typing(!lc.stack_search_typing());
                    update_typing = true;
                    typing_active = lc.stack_search_typing();
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (lc.stack_search_typing() && (in.cancel || in.confirm)) {
                    lc.set_stack_search_typing(false);
                    update_typing = true;
                    typing_active = false;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.action_y || (in.mouse_click && in.mouse_in_safe &&
                                           ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.boundary_toggle_btn))) {
                    toggle_boundary();
                    st.ctrl.set_focus_zone(shell::FocusZone::Content);
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (!lc.is_modal() && !st.logos_gold_view.has_plan && in.mouse_click && in.mouse_in_safe) {
                    for (int i = 0; i < logos_ui::kLogosSubTabCount; ++i) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.subtab_pills[static_cast<size_t>(i)])) {
                            lc.set_subtab(static_cast<logos_ui::LogosSubTab>(i));
                            if (lc.stack_search_typing()) {
                                lc.set_stack_search_typing(false);
                                update_typing = true;
                                typing_active = false;
                            }
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            cmd.kind = shell::CommandKind::Consumed;
                            break;
                        }
                    }
                }
                if (cmd.kind == shell::CommandKind::None && !lc.is_modal() && !st.logos_gold_view.has_plan &&
                    st.ctrl.focus_zone() == shell::FocusZone::Content && (e.tab_prev || e.tab_next)) {
                    lc.set_subtab(lc.subtab() == logos_ui::LogosSubTab::Gold ? logos_ui::LogosSubTab::Stacks
                                                                             : logos_ui::LogosSubTab::Gold);
                    if (lc.stack_search_typing()) {
                        lc.set_stack_search_typing(false);
                        update_typing = true;
                        typing_active = false;
                    }
                    st.logos_subzone = 0;
                    st.logos_sub_cursor = 0;
                    cmd.kind = shell::CommandKind::Consumed;
                }

                if (cmd.kind == shell::CommandKind::None && !lc.is_modal() && !st.logos_gold_view.has_plan &&
                    st.logos_subzone == 1 && !in.mouse_click) {
                    if (in.confirm) {
                        toggle_boundary();
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.down || in.cancel) {
                        st.logos_subzone = 0;
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.up || in.left || in.right) {
                        cmd.kind = shell::CommandKind::Consumed;
                    }
                }

                if (cmd.kind == shell::CommandKind::None && lc.subtab() == logos_ui::LogosSubTab::Gold) {
                    if (!lc.edits_unlocked()) {
                        if (in.up) {
                            st.logos_subzone = 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            lc.set_notice("Logos 修改边界已关闭，按 [Y] 或向上选中开关开启后方可修改金币",
                                          "Logos edit boundary is locked. Press [Y] or Up to unlock.", true);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else {
                        int hit = -1;
                        int preset_hit = -1;
                        int digit_hit = -1;
                        if (in.mouse_click && in.mouse_in_safe) {
                            for (int i = 0; i < 6; ++i) {
                                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.gold_btns[static_cast<size_t>(i)])) {
                                    hit = i;
                                    break;
                                }
                            }
                            if (hit < 0 && !st.logos_gold_view.has_plan) {
                                for (int i = 0; i < 5; ++i) {
                                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.gold_preset_btns[static_cast<size_t>(i)])) {
                                        preset_hit = i;
                                        break;
                                    }
                                }
                            }
                            if (hit < 0 && preset_hit < 0 && !st.logos_gold_view.has_plan) {
                                for (int i = 0; i < 9; ++i) {
                                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.digit_boxes[static_cast<size_t>(i)])) {
                                        digit_hit = i;
                                        break;
                                    }
                                }
                            }
                        }
                        if (st.logos_gold_view.has_plan) {
                            if (in.cancel || hit == 5) {
                                logos::panel.cancel_edit();
                            } else if (in.confirm || hit == 4) {
                                logos_gold_confirm = true;
                            }
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (preset_hit >= 0) {
                            if (preset_hit == 0) logos::panel.add_target(100000);
                            else if (preset_hit == 1) logos::panel.add_target(1000000);
                            else if (preset_hit == 2) logos::panel.add_target(10000000);
                            else if (preset_hit == 3) logos::panel.set_target(999999999u);
                            else logos::panel.reset_target();
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (digit_hit >= 0) {
                            logos::panel.set_digit(digit_hit);
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else {
                            if (hit == 0 || in.left) { logos::panel.step_digit(-1); cmd.kind = shell::CommandKind::Consumed; }
                            else if (hit == 1 || in.right) { logos::panel.step_digit(1); cmd.kind = shell::CommandKind::Consumed; }
                            else if (hit == 2 || in.down || in.mouse_wheel_y < -0.001f) { logos::panel.adjust_digit(-1); cmd.kind = shell::CommandKind::Consumed; }
                            else if (hit == 3 || in.up || in.mouse_wheel_y > 0.001f) { logos::panel.adjust_digit(1); cmd.kind = shell::CommandKind::Consumed; }
                            else if (hit == 4 || in.confirm) { logos::panel.preview_edit(false); cmd.kind = shell::CommandKind::Consumed; }
                            else if (hit == 5 || in.action_x) { logos::panel.preview_edit(true); cmd.kind = shell::CommandKind::Consumed; }
                        }
                    }
                } else if (cmd.kind == shell::CommandKind::None && lc.subtab() == logos_ui::LogosSubTab::Stacks) {
                    const uint32_t sid = lc.selected_item_id();
                    const uint32_t before = sid ? ::alvis::bag::lookup(stk, sid).count : 0u;
                    const uint32_t cap = (sid && st.bag_snap.limits.contains(sid)) ? st.bag_snap.limits.at(sid) : 0u;

                    if (in.mouse_click && in.mouse_in_safe) {
                        bool handled = false;
                        if (lc.stack_phase() == logos_ui::StackEditPhase::Review) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_confirm_btn)) {
                                stack_cmd = lc.confirm_stack_plan(st.bag_snap.epoch, st.bag_snap.ready, stk, in.now_sec);
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_undo_btn)) {
                                lc.cancel_stack_review();
                                handled = true;
                            }
                        } else if (lc.stack_phase() == logos_ui::StackEditPhase::Browse) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_cat_pill)) {
                                lc.cycle_stack_category(1);
                                lc.rebuild_stack_rows(cat, stk, ui::hub_english(), LL.stacks_list.visible_rows);
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_search_box)) {
                                lc.set_stack_search_typing(!lc.stack_search_typing());
                                update_typing = true;
                                typing_active = lc.stack_search_typing();
                                handled = true;
                            } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_clear_btn)) {
                                lc.set_stack_search_text({});
                                lc.set_stack_search_typing(false);
                                update_typing = true;
                                typing_active = false;
                                lc.rebuild_stack_rows(cat, stk, ui::hub_english(), LL.stacks_list.visible_rows);
                                handled = true;
                            } else {
                                const int hit = LL.stacks_list.hit_row(in.mouse_x, in.mouse_y, lc.scroll_top(),
                                                                       static_cast<int>(lc.stack_rows().size()));
                                if (hit >= 0) {
                                    st.logos_subzone = 0;
                                    lc.select_stack_row(hit, LL.stacks_list.visible_rows, stk);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.minus_btn)) {
                                    lc.adjust_target(-1, before, cap);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.plus_btn)) {
                                    lc.adjust_target(1, before, cap);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.step_btn)) {
                                    lc.cycle_step();
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.fill_cap_btn)) {
                                    lc.fill_to_native_cap(cap);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.override_cap_btn)) {
                                    lc.toggle_override_cap(before, cap);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_confirm_btn)) {
                                    lc.stage_stack_preview(st.bag_snap.epoch, st.bag_snap.ready, cat, stk, cap, in.now_sec);
                                    handled = true;
                                } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, LL.stack_undo_btn)) {
                                    lc.stage_stack_undo(st.bag_snap.epoch, st.bag_snap.ready, stk, in.now_sec);
                                    handled = true;
                                }
                            }
                        }
                        if (handled) {
                            st.ctrl.set_focus_zone(shell::FocusZone::Content);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    } else if (lc.stack_phase() == logos_ui::StackEditPhase::Review) {
                        if (in.cancel) lc.cancel_stack_review();
                        else if (in.confirm) stack_cmd = lc.confirm_stack_plan(st.bag_snap.epoch, st.bag_snap.ready, stk, in.now_sec);
                        cmd.kind = shell::CommandKind::Consumed;
                    } else {
                        if (st.logos_subzone == 2) {
                            // Right controls: row0=[0:-, 1:step, 2:+], row1=[3:fill, 4:override], row2=[5:preview, 6:undo]
                            int cur = std::clamp(st.logos_sub_cursor, 0, 6);
                            if (in.cancel) { st.logos_subzone = 0; cmd.kind = shell::CommandKind::Consumed; }
                            else if (in.left) {
                                if (cur == 0 || cur == 3 || cur == 5) st.logos_subzone = 0;
                                else st.logos_sub_cursor = cur - 1;
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.right) {
                                if (cur != 2 && cur != 4 && cur != 6) st.logos_sub_cursor = cur + 1;
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.up) {
                                if (cur <= 2) st.logos_subzone = 1;
                                else if (cur == 3) st.logos_sub_cursor = 0;
                                else if (cur == 4) st.logos_sub_cursor = 2;
                                else if (cur == 5) st.logos_sub_cursor = 3;
                                else st.logos_sub_cursor = 4;
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.down) {
                                if (cur <= 1) st.logos_sub_cursor = 3;
                                else if (cur == 2) st.logos_sub_cursor = 4;
                                else if (cur == 3) st.logos_sub_cursor = 5;
                                else if (cur == 4) st.logos_sub_cursor = 6;
                                cmd.kind = shell::CommandKind::Consumed;
                            } else if (in.confirm) {
                                if (cur == 0) lc.adjust_target(-1, before, cap);
                                else if (cur == 1) lc.cycle_step();
                                else if (cur == 2) lc.adjust_target(1, before, cap);
                                else if (cur == 3) lc.fill_to_native_cap(cap);
                                else if (cur == 4) lc.toggle_override_cap(before, cap);
                                else if (cur == 5) lc.stage_stack_preview(st.bag_snap.epoch, st.bag_snap.ready, cat, stk, cap, in.now_sec);
                                else lc.stage_stack_undo(st.bag_snap.epoch, st.bag_snap.ready, stk, in.now_sec);
                                cmd.kind = shell::CommandKind::Consumed;
                            }
                        } else if (in.up && (lc.stack_rows().empty() || lc.selected_stack_row() <= 0)) {
                            st.logos_subzone = 1;
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.right) {
                            st.logos_subzone = 2;
                            st.logos_sub_cursor = 2; // focus '+' first for immediate adjustment
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                            lc.select_stack_row(lc.selected_stack_row() + ((in.down || in.mouse_wheel_y < 0.f) ? 1 : -1),
                                                LL.stacks_list.visible_rows, stk);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.confirm) {
                            lc.stage_stack_preview(st.bag_snap.epoch, st.bag_snap.ready, cat, stk, cap, in.now_sec);
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (in.action_x) {
                            lc.stage_stack_undo(st.bag_snap.epoch, st.bag_snap.ready, stk, in.now_sec);
                            cmd.kind = shell::CommandKind::Consumed;
                        }
                    }
                }
            }

            // Fall back to shared ShellController (left rail, F2 return, language, cancel to LeftRail).
            if (cmd.kind == shell::CommandKind::None) {
                const int total_rows = 0;
                const auto prev_sec = st.ctrl.active_section();
                cmd = st.ctrl.handle_input(in, L, in_party ? G_party : G_full, sc, total_rows, 0);
                // Migrated sections no longer jump to legacy F2 tabs on accidental Confirm.
                if (cmd.kind == shell::CommandKind::JumpLegacyModule) {
                    cmd.kind = shell::CommandKind::Consumed;
                    cmd.module_id = nullptr;
                }
                if (st.ctrl.active_section() != prev_sec) {
                    st.reset_subzones();
                    st.swap.on_leave_page();
                    st.blade_edit.on_leave_page();
                    st.char_ctrl.on_leave_section();
                    st.party_presets_ctrl.on_leave_section();
                    st.loadout_ctrl.cancel();
                    st.inv_ctrl.on_leave_section();
                    if (prev_sec == shell::Section::Logos) {
                        st.logos_ctrl.set_edits_unlocked(false);
                        st.logos_ctrl.on_leave_section();
                    }
                    const auto next_sec = st.ctrl.active_section();
                    if (prev_sec == shell::Section::FittingRoom && st.embedded_fitting_open) {
                        st.embedded_fitting_open = false;
                        toggle_embedded_fitting = true;
                        embedded_fitting_want_open = false;
                    } else if (next_sec == shell::Section::FittingRoom) {
                        release_alvis_studio_locked(st);
                        st.embedded_fitting_open = true;
                        toggle_embedded_fitting = true;
                        embedded_fitting_want_open = true;
                        fitting_target_id = st.fitting_target_char_id;
                        fitting_target_driver = st.fitting_target_is_driver;
                        // Jump straight into Fitting Room workspace on click/enter!
                        if (in.mouse_click) st.ctrl.set_focus_zone(shell::FocusZone::Content);
                    }
                    update_bridge = true;
                    bridge_presets = (next_sec == shell::Section::Presets) ||
                                     st.party_presets_ctrl.is_running();
                    bridge_active = (next_sec == shell::Section::Party || next_sec == shell::Section::Character ||
                                     next_sec == shell::Section::Presets) ||
                                    st.swap.is_pending() || st.blade_edit.is_pending() ||
                                    st.party_presets_ctrl.is_running();
                    update_bag = true;
                    bag_active = (next_sec == shell::Section::Character || next_sec == shell::Section::Presets ||
                                  next_sec == shell::Section::Inventory || next_sec == shell::Section::Logos);
                    update_typing = true;
                    typing_active = false;
                    update_logos = true;
                    logos_open_want = (next_sec == shell::Section::Logos);
                    logos_edits_want = (next_sec == shell::Section::Logos && st.logos_ctrl.edits_unlocked());
                    if (next_sec == shell::Section::Character) {
                        st.gear_snap = xc2::inventory::gear_snapshot();
                        rebuild_character_data_locked(st, guide::shared_codex_store());
                        if (!toggle_embedded_fitting) {
                            sync_alvis_studio_locked(st, guide::shared_codex_store(), 0.f);
                        }
                    }
                }
            }

            if (char_action && char_action->kind == character_ui::CharacterCommandKind::OpenFittingRoom) {
                // Zero-hop in-place switch to embedded Fitting Room locked to this Driver/Blade!
                fitting_target_id = char_action->is_driver ? char_action->driver_id : char_action->blade_id;
                fitting_target_driver = char_action->is_driver;
                st.fitting_target_char_id = fitting_target_id;
                st.fitting_target_is_driver = fitting_target_driver;
                release_alvis_studio_locked(st);
                st.ctrl.select_section(shell::Section::FittingRoom);
                st.ctrl.set_focus_zone(shell::FocusZone::Content);
                st.embedded_fitting_open = true;
                toggle_embedded_fitting = true;
                embedded_fitting_want_open = true;
                char_action.reset();
            }

            if (char_action && char_action->kind == character_ui::CharacterCommandKind::OpenBladeSwap) {
                // Separate Swap Blade action: jump straight into Party -> Blades locked to that Driver!
                st.ctrl.select_section(shell::Section::Party);
                st.ctrl.set_focus_zone(shell::FocusZone::Content);
                st.party_subtab = blades_ui::PartySubTab::Blades;
                if (char_action->driver_id) st.blade_edit.set_driver(char_action->driver_id);
                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                char_action.reset();
                update_bridge = true;
                bridge_active = true;
                bridge_presets = st.party_presets_ctrl.is_running();
            }

            const auto& store = guide::shared_codex_store();
            const uint64_t sig = plan_signature(st.swap.staged_plan(), store.loaded);
            if (sig != st.last_impact_sig) {
                st.last_impact_sig = sig;
                st.impact = st.swap.staged_plan()
                                ? party_ui::compute_party_impact(store.loaded ? &store.index : nullptr,
                                                                 st.live_snap, *st.swap.staged_plan())
                                : party_ui::PartyImpactSummary{};
            }
        }

        if (update_typing) xc2::inventory::shell_bag_set_typing(typing_active);
        if (update_bag) xc2::inventory::shell_bag_open(bag_active);
        if (update_logos) sync_logos_boundary(logos_open_want, logos_edits_want);
        if (update_bridge) sync_status_bridge(bridge_active, bridge_presets);

        // Play official XC2 Menu SE cues based on input outcome.
        {
            const bool did_commit =
                submit_plan.has_value() ||
                (char_action && (char_action->kind == character_ui::CharacterCommandKind::SubmitGearSlot ||
                                 char_action->kind == character_ui::CharacterCommandKind::SubmitReplacement ||
                                 char_action->kind == character_ui::CharacterCommandKind::SubmitArts)) ||
                (preset_cmd && (preset_cmd->kind == presets_ui::PartyPresetCommandKind::SubmitRestore ||
                                preset_cmd->kind == presets_ui::PartyPresetCommandKind::SubmitConsumables ||
                                preset_cmd->kind == presets_ui::PartyPresetCommandKind::ApplyLookOnly)) ||
                (loadout_cmd && (loadout_cmd->kind == presets_ui::LoadoutCommand::Kind::SubmitApply ||
                                 loadout_cmd->kind == presets_ui::LoadoutCommand::Kind::SubmitUndo)) ||
                (inv_cmd && inv_cmd->kind == inventory_ui::InventoryCommandKind::SubmitBulkSell) ||
                (stack_cmd && (stack_cmd->kind == logos_ui::StackEditCommand::Kind::SubmitPlan ||
                               stack_cmd->kind == logos_ui::StackEditCommand::Kind::SubmitUndo)) ||
                logos_gold_confirm;
            if (did_commit) {
                ui::sfx::play(ui::sfx::Cue::Equip);
            } else if (toggle_embedded_fitting || e.tab_prev || e.tab_next) {
                if (cmd.kind != shell::CommandKind::None || toggle_embedded_fitting)
                    ui::sfx::play(ui::sfx::Cue::Tab);
            } else if (cmd.kind == shell::CommandKind::ReturnToF2) {
                ui::sfx::play(ui::sfx::Cue::Cancel);
            } else if (cmd.kind == shell::CommandKind::ToggleLanguage) {
                ui::sfx::play(ui::sfx::Cue::Tab);
            } else if (cmd.kind != shell::CommandKind::None) {
                if (e.cancel) ui::sfx::play(ui::sfx::Cue::Cancel);
                else if (e.confirm || e.action_x || e.action_y) ui::sfx::play(ui::sfx::Cue::Confirm);
                else if (e.up || e.down || e.left || e.right || std::fabs(e.mouse_wheel_y) > 0.001f ||
                         e.mouse_click)
                    ui::sfx::play(ui::sfx::Cue::Cursor);
            }
        }

        if (toggle_embedded_fitting) {
            guide::open_embedded_fitting_room(embedded_fitting_want_open, fitting_target_id, fitting_target_driver,
                                              /*discard_draft_on_close=*/false);
            if (!embedded_fitting_want_open) {
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                sync_alvis_studio_locked(st, guide::shared_codex_store(), 0.f);
            }
            return true;
        }

        if (logos_gold_confirm) {
            logos::panel.confirm_edit([] { return xc2::inventory::shell_run_backup(); });
            return true;
        }

        if (stack_cmd && (stack_cmd->kind == logos_ui::StackEditCommand::Kind::SubmitPlan ||
                          stack_cmd->kind == logos_ui::StackEditCommand::Kind::SubmitUndo)) {
            const bool is_undo = (stack_cmd->kind == logos_ui::StackEditCommand::Kind::SubmitUndo);
            const bool ok = xc2::inventory::shell_bag_submit_stack_edit(stack_cmd->plan, is_undo);
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            if (ok) {
                st.pending_stack_plan = stack_cmd->plan;
                st.pending_stack_is_undo = is_undo;
            } else {
                st.logos_ctrl.note_stack_result(false, is_undo, stack_cmd->plan);
            }
            return true;
        }

        if (inv_cmd) {
            if (inv_cmd->kind == inventory_ui::InventoryCommandKind::ToggleFavorite) {
                xc2::inventory::shell_bag_toggle_favorite(inv_cmd->item_id);
                return true;
            }
            if (inv_cmd->kind == inventory_ui::InventoryCommandKind::SubmitBulkSell) {
                const bool ok = xc2::inventory::shell_bag_submit_sell(inv_cmd->sell_plan);
                if (!ok) {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    st.inv_ctrl.exit_sell_mode();
                    st.inv_ctrl.set_notice("批量清仓未提交：备份失败或实时状态已变化",
                                           "Bulk sell not submitted: backup failed or live state changed.", true);
                }
                return true;
            }
        }

        if (loadout_cmd) {
            using K = presets_ui::LoadoutCommand::Kind;
            if (loadout_cmd->kind == K::SaveNew || loadout_cmd->kind == K::OverwriteSelected) {
                const bool ok = xc2::inventory::shell_bag_save_loadout(loadout_cmd->kind == K::OverwriteSelected,
                                                                       loadout_cmd->preset_index);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                st.loadout_ctrl.set_notice(ok ? "已保存全队装备快照" : "保存失败（最多 12 组或装备未就绪）",
                                           ok ? "Saved team equipment loadout snapshot."
                                              : "Save failed (12-slot cap or gear unavailable).",
                                           !ok);
                return true;
            }
            if (loadout_cmd->kind == K::DeleteSelected) {
                const bool ok = xc2::inventory::shell_bag_delete_loadout(loadout_cmd->preset_index);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                st.loadout_ctrl.set_notice(ok ? "已删除所选全队装备快照" : "删除失败",
                                           ok ? "Deleted team equipment loadout." : "Delete failed.", !ok);
                return true;
            }
            if (loadout_cmd->kind == K::SubmitApply || loadout_cmd->kind == K::SubmitUndo) {
                const bool is_undo = (loadout_cmd->kind == K::SubmitUndo);
                const bool ok = xc2::inventory::shell_bag_submit_loadout(loadout_cmd->plan, is_undo,
                                                                         loadout_cmd->undo_snapshot);
                if (!ok) {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    st.loadout_ctrl.cancel();
                    st.loadout_ctrl.set_notice("装备快照未提交：备份失败或实时状态已变化",
                                               "Loadout not submitted: backup failed or live state changed.", true);
                }
                return true;
            }
        }

        if (preset_cmd) {
            using K = presets_ui::PartyPresetCommandKind;
            if (preset_cmd->kind == K::CancelRunning) {
                xc2::inventory::cancel_restore();
                return true;
            }
            if (preset_cmd->kind == K::ApplyLookOnly) {
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                const auto& store = guide::shared_codex_store();
                if (st.party_presets_ctrl.selected_slot() >= 1 && store.loaded) {
                    st.party_presets_ctrl.capture_auto_backup(
                        st.live_snap, guide::fitting::active_look(st.studio_fit.capture_team(store)));
                }
                st.party_presets_ctrl.note_submit_started(formation::Result::Applied, 0);
                finish_preset_look_locked(st, store);
                return true;
            }
            if (preset_cmd->kind == K::SubmitRestore || preset_cmd->kind == K::SubmitConsumables) {
                party_presets::Restore plan_copy;
                {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    const auto& store = guide::shared_codex_store();
                    if (st.party_presets_ctrl.selected_slot() >= 1 && store.loaded) {
                        st.party_presets_ctrl.capture_auto_backup(
                            st.live_snap, guide::fitting::active_look(st.studio_fit.capture_team(store)));
                    }
                    plan_copy = st.party_presets_ctrl.plan();
                }
                const auto prog = xc2::inventory::submit_restore(plan_copy, preset_cmd->allow_consumption);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                st.party_presets_ctrl.note_submit_started(prog.result, prog.completed);
                if (prog.result != formation::Result::Pending) {
                    finish_preset_look_locked(st, guide::shared_codex_store());
                }
                return true;
            }
        }

        if (char_action) {
            if (char_action->kind == character_ui::CharacterCommandKind::OpenFittingRoom) {
                const uint16_t tid = char_action->is_driver ? char_action->driver_id : char_action->blade_id;
                const bool is_drv = char_action->is_driver;
                {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    release_alvis_studio_locked(st);
                }
                if (tid) guide::focus_fitting_room_target(tid, is_drv);
                ui::switch_hub_module("wardrobe");
                return true;
            }
            if (char_action->kind == character_ui::CharacterCommandKind::OpenCodexAffinity && char_action->blade_id) {
                {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    release_alvis_studio_locked(st);
                }
                guide::jump_to_blade_affinity(char_action->blade_id);
                return true;
            }
            if (char_action->kind == character_ui::CharacterCommandKind::SubmitGearSlot) {
                const uint32_t owner = char_action->is_driver ? char_action->driver_id : char_action->blade_id;
                const bool ok = xc2::inventory::submit_single_gear_slot(owner, char_action->is_driver,
                                                                        char_action->slot_index, char_action->item_id);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                st.char_ctrl.set_notice(ok ? "已提交装备变更，等待游戏回读确认" : "未提交：存档状态变化或无可用槽位",
                                        ok ? "Equipment change submitted; awaiting live readback."
                                           : "Not submitted: live state changed or slot unavailable.",
                                        !ok);
                return true;
            }
            if (char_action->kind == character_ui::CharacterCommandKind::SubmitReplacement && char_action->replacement) {
                const auto res = xc2::inventory::submit_replacement(*char_action->replacement);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                const bool ok = (res == xc2::inventory::ReplaceResult::Pending || res == xc2::inventory::ReplaceResult::Applied);
                st.char_ctrl.set_notice(ok ? "已提交消耗品替换，等待实装回读" : "未提交：库存或实时状态校验未通过",
                                        ok ? "Consumable replacement submitted." : "Refused: stock or live state check failed.",
                                        !ok);
                return true;
            }
            if (char_action->kind == character_ui::CharacterCommandKind::SubmitArts && char_action->art_plan) {
                const auto res = xc2::inventory::submit_arts(*char_action->art_plan);
                auto& st = mod();
                std::lock_guard<std::mutex> lock(st.mu);
                const bool ok = (res == xc2::inventory::ReplaceResult::Pending || res == xc2::inventory::ReplaceResult::Applied);
                st.char_ctrl.set_notice(ok ? "已提交武技配置/升级" : "未提交：武技或 WP 校验未通过",
                                        ok ? "Driver Art change submitted." : "Refused: Art or WP check failed.",
                                        !ok);
                return true;
            }
        }

        if (submit_plan) {
            const auto res = xc2::inventory::submit_formation(*submit_plan);
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            if (submit_is_blade) st.blade_edit.note_submit_result(res);
            else st.swap.note_submit_result(res);
            return true;
        }
        if (codex_jump) {
            const bool opened =
                codex_jump->kind == guide::FieldLinkKind::Blade   ? guide::jump_to_blade_affinity(codex_jump->id)
                : codex_jump->kind == guide::FieldLinkKind::Quest ? guide::jump_to_quest(codex_jump->id)
                                                                  : guide::jump_to_material(codex_jump->id, codex_jump->site);
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.field_state.jump_failed = !opened;
            return true;
        }

        if (cmd.kind == shell::CommandKind::ReturnToF2) {
            ui::return_to_hub_shell();
            return true;
        }
        if (cmd.kind == shell::CommandKind::ToggleLanguage) {
            ui::hub_language.store(ui::hub_english() ? ui::HubLanguage::Chinese : ui::HubLanguage::English);
            return true;
        }
        if (cmd.kind == shell::CommandKind::JumpLegacyModule && cmd.module_id) {
            ui::switch_hub_module(cmd.module_id);
            return true;
        }
        return cmd.kind != shell::CommandKind::None;
    };
    d.on_draw = [](const Canvas& c, const Rect& safe_rect, float alpha) {
        auto& st = mod();
        std::lock_guard<std::mutex> lock(st.mu);
        const auto& store = guide::shared_codex_store();

        presets_ui::PresetsViewData pdata{};
        pdata.subtab = st.presets_subtab;
        pdata.party_ctrl = &st.party_presets_ctrl;
        pdata.party_gate = &st.party_presets_gate;
        pdata.loadout_ctrl = &st.loadout_ctrl;
        pdata.loadouts = &st.bag_snap.presets;
        pdata.equipped_slots = st.bag_snap.equipped_slots.get();
        pdata.catalog = st.bag_snap.catalog.get();
        pdata.stock = st.bag_snap.stock.get();
        pdata.undo_loadout = &st.bag_snap.undo_loadout;
        pdata.loadout_ready = st.bag_snap.ready;
        pdata.loadout_epoch = st.bag_snap.epoch;
        pdata.focus_subzone = st.presets_subzone;
        pdata.sub_cursor = st.presets_sub_cursor;

        inventory_ui::InventoryViewData idata{};
        idata.ctrl = &st.inv_ctrl;
        idata.catalog = st.bag_snap.catalog.get();
        idata.stock = st.bag_snap.stock.get();
        idata.favorites = &st.bag_snap.favorites;
        idata.gold = st.bag_snap.gold;
        idata.ready = st.bag_snap.ready;
        idata.catalog_ready = st.bag_snap.catalog_ready;
        idata.epoch = st.bag_snap.epoch;
        idata.focus_subzone = st.inv_subzone;
        idata.sub_cursor = st.inv_sub_cursor;

        logos_ui::LogosViewData ldata{};
        ldata.ctrl = &st.logos_ctrl;
        ldata.gold = st.logos_gold_view;
        ldata.catalog = st.bag_snap.catalog.get();
        ldata.stock = st.bag_snap.stock.get();
        ldata.limits = &st.bag_snap.limits;
        ldata.bag_ready = st.bag_snap.ready;
        ldata.bag_epoch = st.bag_snap.epoch;
        ldata.focus_subzone = st.logos_subzone;
        ldata.sub_cursor = st.logos_sub_cursor;

        ShellRenderBundle bundle{};
        bundle.swap = &st.swap;
        bundle.party_gate = &st.live_gate;
        bundle.impact = &st.impact;
        bundle.party_subtab = st.party_subtab;
        bundle.blade_edit = &st.blade_edit;
        bundle.blade_gate = &st.blade_gate;
        bundle.live_snap = &st.live_snap;
        bundle.codex_db = store.loaded ? &store.index : nullptr;
        bundle.blade_rows = &st.blade_rows;
        bundle.blade_actions = &st.blade_actions;
        bundle.field_state = &st.field_state;
        bundle.field_report = &st.field_report;
        bundle.field_skill_ids = &st.field_skill_ids;
        bundle.field_links = &st.field_links;
        bundle.char_ctrl = &st.char_ctrl;
        bundle.char_data = &st.char_data;
        bundle.presets_data = &pdata;
        bundle.inventory_data = &idata;
        bundle.logos_data = &ldata;
        bundle.fitting_embedded = st.embedded_fitting_open;
        bundle.fitting_pure_view = st.embedded_fitting_open && guide::embedded_fitting_room_pure_view();
        bundle.blade_studio_tex = st.blade_studio_tex;
        bundle.now_sec = st.last_now_sec;
        bundle.pad_style = ui::pad_label_style_from_int(xc2::prompts::active_prompt_style());
        bundle.form_subzone = st.form_subzone;
        bundle.form_sub_cursor = st.form_sub_cursor;
        bundle.blades_subzone = st.blades_subzone;
        bundle.blades_sub_cursor = st.blades_sub_cursor;
        bundle.field_subzone = st.field_subzone;
        bundle.field_sub_cursor = st.field_sub_cursor;
        draw_shell_frame(c, safe_rect, alpha, st.ctrl, st.party_vm, ui::hub_english(), &bundle);
    };
    ui::register_hub_module(std::move(d));
}

void shutdown_shell() {
    bool close_fitting = false;
    {
        auto& s = mod();
        std::lock_guard<std::mutex> lk(s.mu);
        s.open = false;
        s.ctrl.on_close();
        s.swap.on_leave_page();
        s.blade_edit.on_leave_page();
        s.char_ctrl.on_leave_section();
        s.party_presets_ctrl.on_leave_section();
        s.loadout_ctrl.cancel();
        s.inv_ctrl.on_leave_section();
        s.logos_ctrl.set_edits_unlocked(false);
        s.logos_ctrl.on_leave_section();
        release_alvis_studio_locked(s);
        close_fitting = s.embedded_fitting_open;
        s.embedded_fitting_open = false;
        s.backdrop.release();
    }
    if (close_fitting) guide::open_embedded_fitting_room(false, 0, true, /*discard_draft_on_close=*/true);
    xc2::inventory::shell_bag_set_typing(false);
    xc2::inventory::shell_bag_open(false);
    sync_logos_boundary(false, false);
    sync_status_bridge(false, false);
}

}  // namespace xc2::alvis
