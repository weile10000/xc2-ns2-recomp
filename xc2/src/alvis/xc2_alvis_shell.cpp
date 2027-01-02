// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module (P5-2B framework + P5-3A Party + P5-3B Blades/Synergy/Field + P5-4 Scheme A Character & 3D Viewport).
#include "alvis/xc2_alvis_shell.h"
#include "alvis/xc2_alvis_blades_view.h"
#include "alvis/xc2_alvis_character_view.h"
#include "alvis/xc2_alvis_party_view.h"
#include "alvis/xc2_alvis_theme.h"
#include "alvis/xc2_inventory.h"
#include "saves/xc2_save_slots.h"
#include "studio/xc2_model_studio.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_codex_shared.h"
#include "ui/xc2_fitting_room.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"
#include "ui/xc2_studio_viewport.h"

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
    std::string active_studio_key;
    uint64_t blade_studio_tex = 0;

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

void sync_status_bridge(bool active) {
    xc2::inventory::status_active(active, false);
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
    if (store.loaded && drv && s.live_snap.valid && !s.live_snap.is_torna) {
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
    if (store.loaded && s.live_snap.valid && !s.live_snap.is_torna) {
        s.field_report = guide::field::analyze(store.index, s.live_snap);
        s.field_skill_ids = blades_ui::collect_field_skill_ids(s.field_report, s.field_state.mode);
        if (!s.field_skill_ids.empty()) {
            const int sel = std::clamp(s.field_state.selected_row, 0, static_cast<int>(s.field_skill_ids.size()) - 1);
            const uint32_t sid = s.field_skill_ids[static_cast<size_t>(sel)];
            const auto& sk = s.field_report.skills.at(sid);
            for (const auto& src : sk.sources) {
                for (const auto& bl : store.index.showcase.blades) {
                    if (bl.id != src.blade || bl.torna || bl.group == guide::world::BladeGroup::Common) continue;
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

    if (const auto dit = s.live_snap.driver_status.find(d.driver_id); dit != s.live_snap.driver_status.end()) {
        d.driver_level = dit->second.level;
        d.driver_stats = dit->second.base_stats;
        d.engaged_blades = dit->second.blades;
        if (store.loaded) {
            if (const auto* job = guide::blades::driver_class(store.index, s.live_snap, dit->second)) {
                d.driver_class_zh = job->cn;
                d.driver_class_en = job->en;
            }
        }
        // Pouch slots 0..1
        for (size_t i = 0; i < 2; ++i) {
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
                }
            }
            if (out.item_id && out.name_zh.empty()) {
                out.name_zh = "收纳包 #" + std::to_string(out.item_id);
                out.name_en = "Pouch #" + std::to_string(out.item_id);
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

    // Accessories 0..2 from shared gear snapshot
    for (size_t i = 0; i < 3; ++i) {
        d.accessories[i] = {};
        d.accessories[i].unlocked = (i < 2) || s.live_snap.ng_plus;
    }
    if (s.gear_snap.equipped_slots) {
        for (const auto& es : *s.gear_snap.equipped_slots) {
            if (es.owner_id == d.driver_id && es.kind == ::alvis::loadout::SlotKind::Accessory && es.slot_index < 3) {
                auto& dst = d.accessories[es.slot_index];
                dst.unlocked = true;
                dst.item_id = es.item_id;
                dst.icon_cell = static_cast<int>(es.item_id % 12u);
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

    // Driver Arts summary for lead Blade weapon type
    d.arts_summary_zh.clear();
    d.arts_summary_en.clear();
    if (const auto dit = s.live_snap.driver_status.find(d.driver_id); dit != s.live_snap.driver_status.end() && store.loaded) {
        uint8_t wt = 0;
        const uint16_t lead_bid = d.engaged_blades[std::clamp<size_t>(d.lead_blade_slot, 0, 2)];
        if (const auto bit = s.live_snap.blade_status.find(lead_bid); bit != s.live_snap.blade_status.end()) {
            wt = bit->second.weapon_type;
        }
        if (wt && dit->second.arts.contains(wt)) {
            for (auto aid : dit->second.arts.at(wt)) {
                if (!aid || !store.index.driver_arts.contains(aid)) continue;
                if (!d.arts_summary_zh.empty()) { d.arts_summary_zh += " · "; d.arts_summary_en += " · "; }
                d.arts_summary_zh += store.index.driver_arts.at(aid).cn;
                d.arts_summary_en += store.index.driver_arts.at(aid).en;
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
                    dst.icon_cell = static_cast<int>(es.item_id % 12u);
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
            slot_zh = "饰品 0" + std::to_string(si + 1);
            slot_en = "Accessory 0" + std::to_string(si + 1);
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
            if (eq.item_id) {
                character_ui::CandidateEntry un{};
                un.kind = character_ui::CandidateActionKind::EquipGearSlot;
                un.item_id = 0;
                un.name_zh = "卸下当前饰品"; un.name_en = "Unequip Accessory";
                d.candidates.push_back(std::move(un));
            }
            if (s.gear_snap.catalog && s.gear_snap.stock) {
                ::alvis::bag::Query q{};
                q.category = 2u;
                q.filter = s.char_ctrl.spare_only() ? ::alvis::bag::Filter::Spare : ::alvis::bag::Filter::Owned;
                q.sort = s.char_ctrl.sort_mode() == 1 ? ::alvis::bag::Sort::Rarity
                         : s.char_ctrl.sort_mode() == 2 ? ::alvis::bag::Sort::Name
                                                        : ::alvis::bag::Sort::EffectDesc;
                q.english = ui::hub_english();
                const auto ids = ::alvis::bag::search(*s.gear_snap.catalog, *s.gear_snap.stock, q, {}, {});
                for (uint32_t iid : ids) {
                    const auto& it = s.gear_snap.catalog->at(iid);
                    const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, iid);
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::EquipGearSlot;
                    ce.item_id = iid;
                    ce.count = st.copies ? st.copies : st.count;
                    ce.equipped = st.equipped;
                    ce.rarity = static_cast<uint8_t>(it.rarity);
                    ce.is_current = (iid == eq.item_id);
                    if (st.equipped >= ce.count && !st.owners.empty()) {
                        for (uint32_t ow : st.owners) if (ow != d.driver_id) { ce.conflict_owner = ow; break; }
                    }
                    ce.name_zh = it.name.cn; ce.name_en = it.name.en;
                    ce.effect_zh = it.effect.cn; ce.effect_en = it.effect.en;
                    bool pct = false;
                    ce.stat_index = character_ui::parse_reliable_stat_index(it.effect_key_en, pct);
                    ce.stat_is_percent = pct;
                    ce.stat_value = it.has_effect_value ? static_cast<int32_t>(std::lround(it.effect_value)) : 0;
                    d.candidates.push_back(std::move(ce));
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
                ::alvis::bag::Query q{};
                q.category = 3u;
                q.filter = s.char_ctrl.spare_only() ? ::alvis::bag::Filter::Spare : ::alvis::bag::Filter::Owned;
                q.sort = ::alvis::bag::Sort::Rarity;
                q.english = ui::hub_english();
                const auto ids = ::alvis::bag::search(*s.gear_snap.catalog, *s.gear_snap.stock, q, {}, {});
                for (uint32_t iid : ids) {
                    const auto& it = s.gear_snap.catalog->at(iid);
                    const auto& st = ::alvis::bag::lookup(*s.gear_snap.stock, iid);
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::EquipGearSlot;
                    ce.item_id = iid;
                    ce.count = st.copies ? st.copies : st.count;
                    ce.equipped = st.equipped;
                    ce.rarity = static_cast<uint8_t>(it.rarity);
                    ce.is_current = (iid == eq.item_id);
                    if (st.equipped >= ce.count && !st.owners.empty()) {
                        for (uint32_t ow : st.owners) if (ow != d.blade_id) { ce.conflict_owner = ow; break; }
                    }
                    ce.name_zh = it.name.cn; ce.name_en = it.name.en;
                    ce.effect_zh = it.effect.cn; ce.effect_en = it.effect.en;
                    d.candidates.push_back(std::move(ce));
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
                    ce.count = st.count;
                    ce.consumable = true;
                    ce.has_weapon_stats = true;
                    ce.preview_wpn_id = static_cast<uint16_t>(wid);
                    ce.wpn_atk = ws.damage;
                    ce.wpn_crit = static_cast<uint8_t>(ws.crit_rate);
                    ce.wpn_block = static_cast<uint8_t>(ws.guard_rate);
                    ce.art_weapon_type = d.blade_weapon_type;
                    ce.is_current = (ws.chip_id == d.core_chip.item_id);
                    ce.name_zh = ws.chip_name.cn.empty() ? ws.name.cn : ws.chip_name.cn;
                    ce.name_en = ws.chip_name.en.empty() ? ws.name.en : ws.chip_name.en;
                    ce.effect_zh = "攻击 " + std::to_string(ws.damage) + " · 暴击 " + std::to_string(ws.crit_rate) +
                                   "% · 格挡 " + std::to_string(ws.guard_rate) + "%";
                    ce.effect_en = "ATK " + std::to_string(ws.damage) + " · Crit " + std::to_string(ws.crit_rate) +
                                   "% · Block " + std::to_string(ws.guard_rate) + "%";
                    d.candidates.push_back(std::move(ce));
                }
            }
        } else if (is_drv && character_ui::driver_pouch_slot_index(s.char_ctrl.driver_slot()) >= 0) {
            const int si = character_ui::driver_pouch_slot_index(s.char_ctrl.driver_slot());
            slot_zh = "收纳包 0" + std::to_string(si + 1);
            slot_en = "Pouch 0" + std::to_string(si + 1);
            const auto& eq = d.pouches[static_cast<size_t>(si)];
            current.item_id = eq.item_id;
            current.name_zh = eq.name_zh; current.name_en = eq.name_en;
            current.effect_zh = eq.sub_zh; current.effect_en = eq.sub_en;
            if (store.loaded) {
                for (const auto& [pid, pit] : store.index.shops.pouch_items) {
                    const uint32_t cnt = s.live_snap.pouch_owned_count(static_cast<uint16_t>(pid));
                    if (!cnt) continue;
                    character_ui::CandidateEntry ce{};
                    ce.kind = character_ui::CandidateActionKind::ApplyPouchItem;
                    ce.item_id = pid;
                    ce.count = cnt;
                    ce.consumable = true;
                    ce.is_current = (pid == eq.item_id);
                    ce.name_zh = pit.name.cn; ce.name_en = pit.name.en;
                    ce.effect_zh = pit.effects.cn; ce.effect_en = pit.effects.en;
                    d.candidates.push_back(std::move(ce));
                }
            }
        }

        if (!d.candidates.empty()) {
            const int ci = std::clamp(s.char_ctrl.candidate_cursor(), 0, static_cast<int>(d.candidates.size()) - 1);
            d.compare = character_ui::compute_gear_compare(slot_zh, slot_en, current, d.candidates[static_cast<size_t>(ci)],
                                                           d.driver_stats);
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
    s.blade_studio_tex = 0;
    s.char_data.studio_tex_handle = 0;
    s.char_data.studio_loading = false;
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

    if (!s.studio_owned) {
        ui::shared_studio_viewport().acquire(ui::studio_logic::ViewportOwner::AlvisShell, false);
        studio::set_active(true);
        studio::set_subject_only(true);
        studio::set_viewport_aspect(1.f);
        s.studio_owned = true;
        s.active_studio_key.clear();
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
        gate_ptr->on_selection_changed(target_id, false, s.last_now_sec);
    } else {
        target_is_driver = (s.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview);
        target_id = target_is_driver ? s.char_data.driver_id : s.char_data.blade_id;
        chip_wpn_id = s.char_ctrl.preview_weapon_id(s.char_data.candidates);
        gate_ptr = &s.char_ctrl.model_gate();
        gate_ptr->on_selection_changed(static_cast<uint16_t>(target_id ^ (chip_wpn_id << 3)), false, s.last_now_sec);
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
                    req.key += "|alvis|" + std::to_string(ticket->generation);
                    s.active_studio_key = req.key;
                    studio::set_camera_preset(want_blade_stage ? studio::CameraPreset::Head
                                                               : studio::CameraPreset::Full);
                    studio::request_model(req);
                }
            }
        }
    }

    const auto st_vp = studio::status();
    const bool ready_match = st_vp.has_model && st_vp.tex_handle != 0u &&
                             !s.active_studio_key.empty() && st_vp.active_key == s.active_studio_key;
    if (want_blade_stage) {
        s.blade_studio_tex = ready_match ? st_vp.tex_handle : 0u;
    } else {
        s.char_data.studio_tex_handle = ready_match ? st_vp.tex_handle : 0u;
        s.char_data.studio_loading = st_vp.loading;
    }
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

    if (s.ctrl.active_section() == shell::Section::Character || prog_changed) {
        if (s.ctrl.active_section() == shell::Section::Character) {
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

void draw_migration_bridge(const Canvas& c, const shell::ShellLayout& L, const shell::PartyPanelGeometry& G,
                           float sc, float alpha, const shell::ShellController& ctrl, bool english) {
    const auto sec = ctrl.active_section();
    const auto& meta = shell::section_meta(sec);
    const float pad = (L.compact ? 16.f : 24.f) * sc;

    theme::draw_card(c, G.left_card, sc, alpha, true);
    theme::draw_card(c, G.right_card, sc, alpha, true);

    const char* stage_zh = "后续迁移阶段";
    const char* stage_en = "Scheduled Migration";
    const char* body_zh = "保留现有 P1–P4 全部能力与安全门控，按依赖分阶段迁入全幅 Alvis 框架。";
    const char* body_en = "All P1-P4 features and safety gates remain active and will migrate incrementally.";

    switch (sec) {
        case shell::Section::Character:
            stage_zh = "P5-4 · 方案 A 环绕式角色管理（已定案）";
            stage_en = "P5-4 · Scheme A Ring Layout (Approved)";
            body_zh = "实时 3D 人物居中，饰品/晶片高密度抽屉、辅助核心轻量下挂、异刃槽拆分查看与更换，顶栏保留 LB/RB 头像快切条。";
            body_en = "Centered 3D model, high-density drawers for Accessories/Chips, lightweight inline list for Aux Cores, dual Blade actions, and LB/RB Driver switcher.";
            break;
        case shell::Section::FittingRoom:
            stage_zh = "P5-4 · 试衣间与共享 3D 视口";
            stage_en = "P5-4 · Fitting Room & Shared 3D Viewport";
            body_zh = "保留多人外观草稿、幻化、姿态、语音、纯享与截图，与角色管理共享实时模型能力。";
            body_en = "Preserves multi-character drafts, transmog, poses, voice studio, pure view and PNG capture.";
            break;
        case shell::Section::Inventory:
            stage_zh = "P5-5 · 物品管理与占用查询";
            stage_en = "P5-5 · Inventory & Occupancy";
            body_zh = "沿用现有搜索、收藏、排序、配装快照与清仓保护，与角色页共用库存与差异模型。";
            body_en = "Keeps search, favorites, sorting, loadout snapshots and bulk-sell guards.";
            break;
        case shell::Section::Presets:
            stage_zh = "P5-5 · 独立队伍预设中心";
            stage_en = "P5-5 · Party Presets Center";
            body_zh = "保持三库隔离、可选外观与形态、消耗品独立确认、部分恢复与中断报告。";
            body_en = "Preserves isolated preset stores, optional looks/forms, consumable confirmation and partial restore.";
            break;
        case shell::Section::Logos:
            stage_zh = "P5-5 · Logos 独立编辑边界";
            stage_en = "P5-5 · Logos Editor Boundary";
            body_zh = "保留会话授权开关、修改前自动备份与撤销边界，普通浏览不自动开启写入。";
            body_en = "Preserves session edit gate, pre-edit disk backup and undo scope.";
            break;
        default:
            break;
    }

    c.text(G.left_card.x + pad, G.left_card.y + pad, 20.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? stage_en : stage_zh);
    const auto lines = ui::sdf::wrap_two_lines_measured(
        english ? body_en : body_zh, G.left_card.w - pad * 2.f, english,
        [&](const std::string& s) { return ui::sdf::text_width(c, 16.f * sc, s.c_str()); });
    c.text(G.left_card.x + pad, G.left_card.y + pad + 42.f * sc, 16.f * sc,
           theme::with_alpha(theme::kWhite, alpha), lines.first.c_str());
    if (!lines.second.empty()) {
        c.text(G.left_card.x + pad, G.left_card.y + pad + 68.f * sc, 16.f * sc,
               theme::with_alpha(theme::kWhite, alpha), lines.second.c_str());
    }

    c.text(G.right_card.x + pad, G.right_card.y + pad, 19.f * sc, theme::with_alpha(theme::kWhite, alpha),
           english ? "/ Live Module Shortcut" : "/ 现有可用入口");
    c.text(G.right_card.x + pad, G.right_card.y + pad + 40.f * sc, 15.f * sc,
           theme::with_alpha(theme::kMuted, alpha),
           english ? "Open the current P1-P4 implementation directly without losing any feature:"
                   : "当前阶段可直接跳转至已完成的 P1–P4 实装页面，功能零中断：");

    const bool btn_gold = ctrl.focus_zone() == shell::FocusZone::Content;
    const std::string btn_label =
        (english ? "Open " : "前往现有 · ") + std::string(english ? meta.title_en : meta.title_zh);
    theme::draw_pill(c, G.shortcut_btn, sc, alpha, btn_label.c_str(), false, btn_gold);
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
    const uint64_t blade_studio_tex = bundle ? bundle->blade_studio_tex : 0u;
    const double now_sec = bundle ? bundle->now_sec : 0.0;

    const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : c.scale;
    const shell::Rect2D safe = to_r2(safe_rect);
    const shell::ShellLayout L = shell::compute_shell_layout(safe, sc);
    const shell::Rect2D party_body = blades_ui::party_subtab_body(L.workspace, sc, L.compact);
    shell::ShellLayout L_body = L;
    L_body.workspace = party_body;
    const shell::PartyPanelGeometry G_party = shell::compute_party_geometry(L_body, sc);
    const shell::PartyPanelGeometry G_full = shell::compute_party_geometry(L, sc);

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
        (ctrl.active_section() == shell::Section::Character && char_ctrl.is_confirming());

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
            : std::string(english ? "/ Framework Ready" : "/ 框架就绪");
    c.text(hdr_x + tw + 16.f * sc, L.header.y + (L.compact ? 26.f : 32.f) * sc, (L.compact ? 16.f : 18.f) * sc,
           theme::with_alpha(theme::kMuted, alpha), sub.c_str());

    const bool unapplied =
        (ctrl.active_section() == shell::Section::Party &&
         ((subtab == blades_ui::PartySubTab::Formation &&
           (swap.phase() == party_ui::SwapPhase::Review || swap.phase() == party_ui::SwapPhase::SelectTarget)) ||
          (subtab == blades_ui::PartySubTab::Blades && blade_edit.is_modal()))) ||
        (ctrl.active_section() == shell::Section::Character && char_ctrl.is_modal());
    const char* badge = unapplied ? (english ? "UNAPPLIED" : "未应用") : "P5-4 · ALVIS";
    float bw = 0.f, bh = 0.f;
    c.measure_text(13.5f * sc, badge, &bw, &bh);
    const shell::Rect2D hdr_pill{L.workspace.x + L.workspace.w - bw - 26.f * sc,
                                 L.header.y + (L.compact ? 24.f : 28.f) * sc, bw + 26.f * sc, 28.f * sc};
    theme::fill_rect(c, hdr_pill, unapplied ? 0x3D2E14D8u : 0x0C233ED0u, unapplied ? 0x241B0CE0u : 0x07152AD8u,
                     alpha, unapplied ? theme::kGold : theme::kCyanSoft, 6.f * sc, 1.1f * sc);
    c.text(hdr_pill.x + 13.f * sc, hdr_pill.y + (hdr_pill.h - bh) * 0.5f, 13.5f * sc,
           theme::with_alpha(unapplied ? theme::kGoldBright : theme::kCyan, alpha), badge);

    // 4. Main Workspace Content.
    const ui::WilayAtlas* face = ui::acquire_wilay("/menu/image/face.wilay");
    const ui::WilayAtlas* mnu_face = ui::acquire_wilay("/menu/image/mnu_face.wilay");
    const ui::WilayAtlas* acc_atlas = ui::acquire_wilay("/menu/image/accessory.wilay");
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
                                      english, face, mnu_face);
        } else if (subtab == blades_ui::PartySubTab::Blades) {
            blades_ui::draw_blades_subview(c, party_body, sc, L.compact, alpha, ctrl, blade_edit, blade_gate,
                                           live_snap, db, blade_rows, blade_acts, now_sec, english, face, mnu_face,
                                           blade_studio_tex);
        } else if (subtab == blades_ui::PartySubTab::Synergy) {
            blades_ui::draw_synergy_subview(c, party_body, sc, L.compact, alpha, live_snap, db, english);
        } else {
            blades_ui::draw_field_skills_subview(c, party_body, sc, L.compact, alpha, ctrl, field_state, field_rep,
                                                 field_ids, field_links, live_snap, db, english);
        }
    } else if (ctrl.active_section() == shell::Section::Character) {
        character_ui::draw_character_workspace(c, L.workspace, sc, L.compact, alpha, ctrl, char_ctrl, char_data,
                                               live_snap, db, now_sec, english, face, mnu_face, acc_atlas);
    } else {
        draw_migration_bridge(c, L, G_full, sc, alpha, ctrl, english);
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

    float rx = L.workspace.x + L.workspace.w - (L.compact ? 500.f : 610.f) * sc;
    if (modal_review) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Confirm Apply" : "确认应用", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Cancel" : "取消", theme::kMuted);
    } else if (ctrl.focus_zone() == shell::FocusZone::LeftRail) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Enter / F2" : "进入 / 返回F2", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "->", english ? "Content" : "进入内容", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back to F2" : "返回 F2", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::Blades) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Action" : "执行操作", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "Y", english ? "Driver" : "切换御刃者", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Filter/Act" : "切筛选/动作", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back" : "返回", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::FieldSkills) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Open Codex" : "打开图鉴", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Codex/Mode" : "切百科/筛选", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back" : "返回", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Character) {
        if (char_ctrl.phase() == character_ui::CharacterEditPhase::PickCandidate) {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Preview Apply" : "准备应用", theme::kGold);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Spare" : "仅闲置", theme::kCyan);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "Y", english ? "Sort" : "切换排序", theme::kCyan);
            theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back" : "返回槽位", theme::kMuted);
        } else if (char_ctrl.mode() == character_ui::CharacterViewMode::BladeDetail) {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Edit / Open" : "展开/进入", theme::kGold);
            theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back to Driver" : "返回御刃者", theme::kMuted);
        } else {
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Slot / Detail" : "配置/异刃详情", theme::kGold);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Swap Blade" : "更换异刃", theme::kCyan);
            rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "LB/RB", english ? "Driver" : "切御刃者", theme::kCyan);
            theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Nav Rail" : "导航栏", theme::kMuted);
        }
    } else if (ctrl.active_section() == shell::Section::Party && subtab == blades_ui::PartySubTab::Formation) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Swap" : "换位", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "Y", english ? "Leader" : "设为队长", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Filter" : "筛选", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Nav Rail" : "导航栏", theme::kMuted);
    } else {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "<-", english ? "Nav Rail" : "切回导航", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back" : "返回", theme::kMuted);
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
    d.subtitle = "全幅融合界面 · 队伍 / 角色环绕配装 / 实时 3D 视口（P5-4）";
    d.subtitle_en = "Full-bleed Alvis workspace · Party / Scheme A Character / Live 3D (P5-4)";
    d.order = 25;
    d.full_bleed = true;
    d.on_open = [] {
        bool need_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = true;
            st.ctrl.clear_confirmation();
            st.swap.on_leave_page();
            st.blade_edit.on_leave_page();
            st.char_ctrl.on_leave_section();
            need_bridge = (st.ctrl.active_section() == shell::Section::Party ||
                           st.ctrl.active_section() == shell::Section::Character) ||
                          st.swap.is_pending() || st.blade_edit.is_pending();
        }
        sync_status_bridge(need_bridge);
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, true);
            sync_alvis_studio_locked(st, guide::shared_codex_store(), 0.f);
        }
    };
    d.on_close = [] {
        bool keep_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = false;
            st.ctrl.on_close();
            st.swap.on_leave_page();
            st.blade_edit.on_leave_page();
            st.char_ctrl.on_leave_section();
            release_alvis_studio_locked(st);
            keep_bridge = st.swap.is_pending() || st.blade_edit.is_pending();
        }
        if (!keep_bridge) sync_status_bridge(false);
    };
    d.on_tick = [](float dt, bool hub_open) {
        bool stop_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            const float clamped_dt = std::clamp(dt, 0.f, 0.1f);
            st.last_now_sec += static_cast<double>(clamped_dt);
            st.ctrl.tick_expiry(st.last_now_sec);
            if (hub_open || st.swap.is_pending() || st.blade_edit.is_pending()) {
                const bool was_pending = st.swap.is_pending() || st.blade_edit.is_pending();
                refresh_party_locked(st, false);
                sync_alvis_studio_locked(st, guide::shared_codex_store(), clamped_dt);
                const bool still_pending = st.swap.is_pending() || st.blade_edit.is_pending();
                if (was_pending && !still_pending && !st.open) stop_bridge = true;
            }
        }
        if (stop_bridge) sync_status_bridge(false);
    };
    d.on_input = [](const ui::HubInputEvent& e, const Rect& safe_rect, float scale) -> bool {
        shell::ShellCommand cmd{};
        std::optional<formation::Plan> submit_plan;
        bool submit_is_blade = false;
        std::optional<guide::FieldLink> codex_jump;
        std::optional<character_ui::CharacterCommand> char_action;
        bool bridge_active = false;
        bool update_bridge = false;

        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, false);

            const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : scale;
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
            in.mouse_in_safe = e.mouse_in_safe;
            in.mouse_x = e.mouse_x;
            in.mouse_y = e.mouse_y;
            in.mouse_click = e.mouse_click;
            in.mouse_wheel_y = e.mouse_wheel_y;
            in.now_sec = e.now_sec > 0.f ? static_cast<double>(e.now_sec) : st.last_now_sec;
            st.last_now_sec = in.now_sec;

            const bool in_party = (st.ctrl.active_section() == shell::Section::Party);
            const bool modal_form = in_party && st.party_subtab == blades_ui::PartySubTab::Formation &&
                                    (st.swap.phase() == party_ui::SwapPhase::Review ||
                                     st.swap.phase() == party_ui::SwapPhase::Pending);
            const bool modal_blade = in_party && st.party_subtab == blades_ui::PartySubTab::Blades &&
                                     st.blade_edit.is_modal();

            // Sub-tab pill clicks inside Party (disabled during modal Review/Pending).
            if (in_party && !modal_form && !modal_blade && in.mouse_click && in.mouse_in_safe) {
                for (int i = 0; i < blades_ui::kPartySubTabCount; ++i) {
                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                 blades_ui::compute_subtab_pill(L.workspace, i, sc, L.compact))) {
                        const auto next_st = static_cast<blades_ui::PartySubTab>(i);
                        if (next_st != st.party_subtab) {
                            st.swap.on_leave_page();
                            st.blade_edit.on_leave_page();
                            st.party_subtab = next_st;
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        }
                        st.ctrl.set_focus_zone(shell::FocusZone::Content);
                        cmd.kind = shell::CommandKind::Consumed;
                        break;
                    }
                }
            }

            const bool party_content = in_party && st.ctrl.focus_zone() == shell::FocusZone::Content;

            // Route Party sub-views.
            if (cmd.kind == shell::CommandKind::None && in_party &&
                st.party_subtab == blades_ui::PartySubTab::Formation && (modal_form || party_content)) {
                const auto filter = static_cast<shell::PartyFilter>(
                    std::clamp(st.ctrl.page_memory(shell::Section::Party).filter, 0, shell::kPartyFilterCount - 1));
                const auto vis = st.party_vm.filtered_indices(filter);
                int focused_slot = -1;
                if (!vis.empty()) {
                    const int sel = std::clamp(st.ctrl.page_memory(shell::Section::Party).selected, 0,
                                               static_cast<int>(vis.size()) - 1);
                    focused_slot = st.party_vm.rows[static_cast<size_t>(vis[static_cast<size_t>(sel)])].roster_slot;
                }
                const auto btns = party_ui::compute_review_buttons(G_party.right_card, sc, L.compact);
                const auto sw_cmd = st.swap.handle_party_action(in, st.live_gate, focused_slot, btns);
                if (sw_cmd.kind == party_ui::SwapCommandKind::SubmitPlan) {
                    submit_plan = sw_cmd.plan;
                    submit_is_blade = false;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (sw_cmd.kind == party_ui::SwapCommandKind::Consumed || modal_form) {
                    cmd.kind = shell::CommandKind::Consumed;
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
                    auto cycle_driver = [&]() {
                        std::vector<uint16_t> drvs;
                        for (auto id : st.live_snap.roster.members) if (id) drvs.push_back(id);
                        if (drvs.size() > 1) {
                            auto it = std::find(drvs.begin(), drvs.end(), st.blade_edit.active_driver());
                            const size_t idx = (it == drvs.end()) ? 0 : (static_cast<size_t>(it - drvs.begin()) + 1) % drvs.size();
                            st.blade_edit.set_driver(drvs[idx]);
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                        }
                    };
                    if (in.action_y || (in.mouse_click && in.mouse_in_safe &&
                                        ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.driver_pill))) {
                        cycle_driver();
                        cmd.kind = shell::CommandKind::Consumed;
                    } else if (in.mouse_click && in.mouse_in_safe) {
                        if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[0])) {
                            st.blade_edit.cycle_scope();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[1])) {
                            st.blade_edit.cycle_role();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.filter_pills[2])) {
                            st.blade_edit.cycle_element();
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        } else {
                            const int total = static_cast<int>(st.blade_rows.size());
                            const int hit = B.list.hit_row(in.mouse_x, in.mouse_y, st.blade_edit.scroll_top(), total);
                            if (hit >= 0) {
                                st.blade_edit.set_selection(hit, total, B.list.visible_rows,
                                                            st.blade_rows[static_cast<size_t>(hit)].id, false, in.now_sec);
                                rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                                cmd.kind = shell::CommandKind::Consumed;
                            } else {
                                const int n_act = (std::min)(static_cast<int>(st.blade_actions.size()), 5);
                                for (int i = 0; i < n_act; ++i) {
                                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, B.action_pills[static_cast<size_t>(i)])) {
                                        st.blade_edit.set_action_cursor(i, n_act);
                                        st.blade_edit.begin_action(st.blade_actions[static_cast<size_t>(i)], in.now_sec);
                                        cmd.kind = shell::CommandKind::Consumed;
                                        break;
                                    }
                                }
                            }
                        }
                    } else if (in.up || in.down || std::fabs(in.mouse_wheel_y) > 0.001f) {
                        const int total = static_cast<int>(st.blade_rows.size());
                        if (total > 0) {
                            const int step = (in.down || in.mouse_wheel_y < 0.f) ? 1 : -1;
                            const int next = std::clamp(st.blade_edit.selected_row() + step, 0, total - 1);
                            st.blade_edit.set_selection(next, total, B.list.visible_rows,
                                                        st.blade_rows[static_cast<size_t>(next)].id, false, in.now_sec);
                            rebuild_blades_and_field_locked(st, guide::shared_codex_store());
                            cmd.kind = shell::CommandKind::Consumed;
                        }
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
            } else if (cmd.kind == shell::CommandKind::None && in_party &&
                       st.party_subtab == blades_ui::PartySubTab::FieldSkills && party_content) {
                const auto F = blades_ui::compute_field_layout(party_body, sc, L.compact);
                if (in.action_x || (in.mouse_click && in.mouse_in_safe &&
                                    ui::logic::point_in_rect(in.mouse_x, in.mouse_y, F.codex_toggle_btn))) {
                    st.field_state.showing_links = !st.field_state.showing_links;
                    st.field_state.link_cursor = 0;
                    st.field_state.link_scroll = 0;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (in.mouse_click && in.mouse_in_safe) {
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
            const bool in_char = (st.ctrl.active_section() == shell::Section::Character);
            if (cmd.kind == shell::CommandKind::None && in_char &&
                (st.ctrl.focus_zone() == shell::FocusZone::Content || st.char_ctrl.is_modal())) {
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
                        for (size_t i = 0; i < CL.driver_pills.size() && i < st.char_data.party_drivers.size(); ++i) {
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
                            character_ui::CharacterInput ci{}; ci.tertiary = true; ci.now_sec = in.now_sec;
                            st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                      st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.apply_btn)) {
                            character_ui::CharacterInput ci{}; ci.confirm = true; ci.now_sec = in.now_sec;
                            char_action = st.char_ctrl.handle_input(ci, st.char_gate, st.char_data.party_drivers,
                                                                    st.char_data.engaged_blades, st.char_data.candidates, vis_cands);
                            handled = true;
                        } else if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.cancel_btn)) {
                            st.char_ctrl.cancel_edit();
                            handled = true;
                        } else {
                            const int hit = CL.drawer_list.hit_row(in.mouse_x, in.mouse_y, st.char_ctrl.candidate_scroll(),
                                                                   static_cast<int>(st.char_data.candidates.size()));
                            if (hit >= 0) {
                                st.char_ctrl.select_candidate_index(hit, static_cast<int>(st.char_data.candidates.size()), vis_cands);
                                handled = true;
                            }
                        }
                    } else if (!handled && exp == character_ui::CandidateExpansionMode::InlineSubList) {
                        const int hit = CL.inline_list.hit_row(in.mouse_x, in.mouse_y, st.char_ctrl.candidate_scroll(),
                                                               static_cast<int>(st.char_data.candidates.size()));
                        if (hit >= 0) {
                            st.char_ctrl.select_candidate_index(hit, static_cast<int>(st.char_data.candidates.size()), vis_cands);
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
                                st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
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
                        for (int i = 0; i < 2 && !handled; ++i) {
                            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, CL.pouch_slots[static_cast<size_t>(i)])) {
                                st.char_ctrl.set_driver_slot(static_cast<character_ui::DriverRingSlot>(
                                    static_cast<int>(character_ui::DriverRingSlot::Pouch0) + i));
                                st.char_ctrl.open_candidate_picker(static_cast<int>(st.char_data.candidates.size()));
                                handled = true;
                            }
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
                } else if (in.up || in.down || in.left || in.right || in.confirm || in.cancel ||
                           in.action_x || in.action_y || e.zoom_out || e.zoom_in || in.action_l) {
                    // Allow Left / B in Driver Overview Browse to return focus to Left Navigation Rail cleanly.
                    const bool pass_to_rail =
                        !st.char_ctrl.is_modal() &&
                        st.char_ctrl.mode() == character_ui::CharacterViewMode::DriverOverview &&
                        (in.cancel || (in.left && !character_ui::driver_slot_is_blade(st.char_ctrl.driver_slot())));
                    if (!pass_to_rail) {
                        character_ui::CharacterInput ci{};
                        ci.up = in.up; ci.down = in.down; ci.left = in.left; ci.right = in.right;
                        ci.confirm = in.confirm; ci.cancel = in.cancel;
                        ci.secondary = in.action_x; ci.tertiary = in.action_y;
                        ci.prev_driver = e.zoom_out;
                        ci.next_driver = e.zoom_in || in.action_l;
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

            // Fall back to shared ShellController (left rail, F2 return, language, Formation list scroll/filter).
            if (cmd.kind == shell::CommandKind::None) {
                const auto filter = static_cast<shell::PartyFilter>(
                    std::clamp(st.ctrl.page_memory(shell::Section::Party).filter, 0, shell::kPartyFilterCount - 1));
                const int total_rows =
                    (in_party && st.party_subtab == blades_ui::PartySubTab::Formation)
                        ? static_cast<int>(st.party_vm.filtered_indices(filter).size())
                        : 0;
                const auto prev_sec = st.ctrl.active_section();
                cmd = st.ctrl.handle_input(in, L, in_party ? G_party : G_full, sc, total_rows, shell::kPartyFilterCount);
                if (st.ctrl.active_section() != prev_sec) {
                    st.swap.on_leave_page();
                    st.blade_edit.on_leave_page();
                    st.char_ctrl.on_leave_section();
                    update_bridge = true;
                    bridge_active = (st.ctrl.active_section() == shell::Section::Party ||
                                     st.ctrl.active_section() == shell::Section::Character) ||
                                    st.swap.is_pending() || st.blade_edit.is_pending();
                    if (st.ctrl.active_section() == shell::Section::Character) {
                        st.gear_snap = xc2::inventory::gear_snapshot();
                        rebuild_character_data_locked(st, guide::shared_codex_store());
                    }
                }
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

        if (char_action) {
            if (char_action->kind == character_ui::CharacterCommandKind::OpenFittingRoom) {
                {
                    auto& st = mod();
                    std::lock_guard<std::mutex> lock(st.mu);
                    release_alvis_studio_locked(st);
                }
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
        if (update_bridge) sync_status_bridge(bridge_active);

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
        bundle.blade_studio_tex = st.blade_studio_tex;
        bundle.now_sec = st.last_now_sec;
        draw_shell_frame(c, safe_rect, alpha, st.ctrl, st.party_vm, ui::hub_english(), &bundle);
    };
    ui::register_hub_module(std::move(d));
}

void shutdown_shell() {
    {
        auto& s = mod();
        std::lock_guard<std::mutex> lk(s.mu);
        s.open = false;
        s.ctrl.on_close();
        s.swap.on_leave_page();
        s.blade_edit.on_leave_page();
        s.char_ctrl.on_leave_section();
        release_alvis_studio_locked(s);
        s.backdrop.release();
    }
    sync_status_bridge(false);
}

}  // namespace xc2::alvis
