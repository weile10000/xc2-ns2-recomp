// SPDX-License-Identifier: GPL-3.0-or-later
// Shared Fitting Room core (multi-character pending TeamDraft, cross-type weapons + clipping
// warning, lock own/all unique defaults, restore stock, Common Blades + Torna + Mods parity,
// 8-slot Team Presets, natural-only wardrobe_unlocks, unified apply via GameActions)
// shared by World Codex Quick Fitting drawer and the peer Standalone Fitting Room module ("wardrobe", order 30).
#include "ui/xc2_fitting_room.h"
#include "ui/xc2_party_comparison.h"
#include "alvis/xc2_inventory.h"
#include "ui/xc2_guide.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_sdf_widgets.h"
#include "xc2_game_actions.h"
#include "nxrt/config.h"
#include "nxrt/services.h"
#include "ui/xc2_party_restore_scope.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <optional>
#include <tuple>
#include <cstdio>
#include <memory>
#include <mutex>
#include <vector>

namespace xc2::guide {
namespace {

using Rect = nxrt::gfx::RectF;
using Canvas = nxrt::gfx::CanvasBuildCtx;
using Event = ui::HubInputEvent;
using ui::tr;

constexpr uint32_t kGold  = ui::sdf::kGold;
constexpr uint32_t kCyan  = ui::sdf::kCyan;
constexpr uint32_t kWhite = ui::sdf::kWhite;
constexpr uint32_t kDim   = ui::sdf::kDim;
constexpr uint32_t kMint  = ui::sdf::kMint;
constexpr uint32_t kWarn  = 0xFFA84CFFu;  // Amber for cross-type clipping warnings & save guard

Rect drawer_cell(Rect box, float s, int row, int col = 0, int cols = 1) {
    const float pitch = box.h / 11.f;
    const float width = (box.w - 12.f * s) / static_cast<float>(cols);
    return {box.x + 6.f * s + col * width, box.y + row * pitch + 2.f * s,
            width - 3.f * s, pitch - 4.f * s};
}

// 12 interactive controls in the compact Codex Quick Fitting drawer (linear preview -> apply model):
// 0=outfit, 1=weapon, 2=cross-type, 3=lock own default, 4=reset char, 5=apply, 6=revert,
// 7=preset slot, 8=preview preset, 9=save active, 10=rename, 11=delete
Rect quick_drawer_button(Rect box, float s, int id) {
    switch (id) {
    case 0: return drawer_cell(box, s, 1);           // outfit
    case 1: return drawer_cell(box, s, 2);           // weapon
    case 2: return drawer_cell(box, s, 3, 0, 3);     // cross-type toggle
    case 3: return drawer_cell(box, s, 3, 1, 3);     // lock default weapon
    case 4: return drawer_cell(box, s, 3, 2, 3);     // reset character
    case 5: return drawer_cell(box, s, 4, 0, 2);     // confirm apply
    case 6: return drawer_cell(box, s, 4, 1, 2);     // revert preview
    case 7: return drawer_cell(box, s, 5);           // preset slot selector
    case 8: return drawer_cell(box, s, 7, 0, 2);     // preview preset
    case 9: return drawer_cell(box, s, 7, 1, 2);     // save active look
    case 10: return drawer_cell(box, s, 8, 0, 2);    // rename
    case 11: return drawer_cell(box, s, 8, 1, 2);    // delete
    default: return drawer_cell(box, s, 1);
    }
}

bool hit_click(const Event &e, Rect a) {
    return e.mouse_click && e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, a);
}

bool in_rect(const Event &e, Rect a) {
    return e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, a);
}

}  // namespace

// ============================================================================
// Shared FittingSession implementation (Codex Quick Fit + Standalone Fitting Room)
// ============================================================================

const world::DriverEntry *FittingSession::driver_entry(const CodexStore &store) const {
    if (!target.valid || !target.is_driver()) return nullptr;
    if (target.entry_index >= store.index.showcase.drivers.size()) return nullptr;
    return &store.index.showcase.drivers[target.entry_index];
}

const world::BladeEntry *FittingSession::blade_entry(const CodexStore &store) const {
    if (!target.valid || target.is_driver()) return nullptr;
    if (target.is_live_common()) {
        if (target.entry_index >= store.live_common_blades.size()) return nullptr;
        return &store.live_common_blades[target.entry_index];
    }
    if (target.is_common()) {
        if (target.entry_index >= store.index.showcase.common_blades.size()) return nullptr;
        return &store.index.showcase.common_blades[target.entry_index];
    }
    if (target.entry_index >= store.index.showcase.blades.size()) return nullptr;
    return &store.index.showcase.blades[target.entry_index];
}

bool FittingSession::target_is_torna(const CodexStore &store) const {
    if (const auto *d = driver_entry(store)) return d->torna;
    if (const auto *b = blade_entry(store)) return b->torna;
    return false;
}

uint32_t FittingSession::target_weapon_blade_id(const CodexStore &store) const {
    if (const auto *d = driver_entry(store)) {
        if (d->torna && d->def_blade_id >= fitting::wt::kBladeIdMin) {
            return fitting::wt::canonical_blade_id(d->def_blade_id);
        }
        return 0u;
    }
    if (const auto *b = blade_entry(store)) {
        return fitting::wt::canonical_blade_id(b->id);
    }
    return 0u;
}

uint8_t FittingSession::target_weapon_type(const CodexStore &store) const {
    if (const auto *d = driver_entry(store)) return d->wpn_type;
    if (const auto *b = blade_entry(store)) return b->wpn_type;
    return 0u;
}

fitting::wt::TransmogSlot FittingSession::target_default_weapon(const CodexStore &store) const {
    if (const auto *d = driver_entry(store)) return {d->def_wpn_r, d->def_wpn_l};
    if (const auto *b = blade_entry(store)) return {b->def_wpn_r, b->def_wpn_l};
    return {};
}

bool FittingSession::outfit_capable(const CodexStore &store) const {
    return target.valid && !fit_key.empty() && !target_is_torna(store);
}

bool FittingSession::weapon_capable(const CodexStore &store) const {
    const uint32_t bid = target_weapon_blade_id(store);
    return bid >= fitting::wt::kBladeIdMin &&
           fitting::slot_for(bid) < fitting::wt::kBladeSlotCount &&
           target_weapon_type(store) != 0u;
}

bool FittingSession::current_weapon_is_cross_type(const CodexStore &store) const {
    if (!weapon_capable(store) || draft.weapon_idx < 0) return false;
    const size_t wi = static_cast<size_t>(draft.weapon_idx);
    if (wi >= store.index.showcase.weapons.size()) return false;
    return fitting::is_cross_type_weapon(target_weapon_type(store), store.index.showcase.weapons[wi].wpn_type);
}

const std::vector<world::OutfitVariant> &FittingSession::looks(const CodexStore &store) const {
    static const std::vector<world::OutfitVariant> kEmpty{};
    if (const auto *d = driver_entry(store)) return d->outfits;
    if (const auto *b = blade_entry(store)) return b->outfits;
    return kEmpty;
}

fitting::Options FittingSession::options(const CodexStore &store, bool natural) const {
    fitting::Options opts;
    for (auto &ch : wardrobe::kCharacters) opts[ch.key].insert("game");
    for (auto &m : store.mod_looks) opts[m.key].insert("game");
    auto add = [&](wardrobe::Kind kind, const auto &row, bool unlocked) {
        const auto key = store.row_key(kind, row.id);
        if (key.empty() || !unlocked) return;
        for (const auto &o : row.outfits) {
            auto v = fitting::value(o);
            if (v.empty() || (o.is_default && wardrobe::find_character(kind, row.id) < 0)) continue;
            const bool fv = !natural && store.free_view;
            const bool ok = (kind == wardrobe::Kind::Driver)
                ? codex::evaluate_driver_outfit_unlock(row.id, o.model, store.live_prog, fv).unlocked
                : codex::evaluate_blade_outfit_unlock(row.id, o.model, store.live_prog, fv).unlocked;
            if (ok) opts[key].insert(v);
        }
    };
    for (const auto &d : store.index.showcase.drivers) {
        add(wardrobe::Kind::Driver, d,
            codex::evaluate_driver_unlock(d.id, d.torna, store.live_prog, !natural && store.free_view).unlocked);
    }
    for (const auto &b : store.index.showcase.blades) {
        add(wardrobe::Kind::Blade, b,
            codex::evaluate_blade_unlock(b.id, b.group, store.live_prog, !natural && store.free_view).unlocked);
    }
    for (const auto &cb : store.index.showcase.common_blades) {
        add(wardrobe::Kind::Blade, cb, true);
    }
    return opts;
}

int FittingSession::find_weapon(const CodexStore &store, fitting::wt::TransmogSlot s) const {
    if (s.r == 0u && s.l == 0u) return -1;
    const uint8_t pref_wt = target_weapon_type(store);
    int fallback = -1;
    for (size_t i = 0; i < store.index.showcase.weapons.size(); ++i) {
        const auto &we = store.index.showcase.weapons[i];
        if (we.rsc_r == s.r && we.rsc_l == s.l && store.weapon_unlock(we).unlocked) {
            if (pref_wt != 0u && we.wpn_type == pref_wt) return static_cast<int>(i);
            if (fallback < 0) fallback = static_cast<int>(i);
        }
    }
    return fallback;
}

bool FittingSession::valid_team(const CodexStore &store, const codex::TeamLook &look) const {
    return fitting::validate(look, options(store), [&](uint32_t id, auto sl) {
        const auto &sc = store.index.showcase;
        const bool is_live_common_id = (id >= 1197u && id <= 1422u);
        if (!sc.weapon_users.contains(id) && !is_live_common_id) return false;
        auto def = sc.default_weapons.find(id);
        if (def != sc.default_weapons.end() && def->second == fitting::wt::pack_slot(sl)) return true;
        if (find_weapon(store, sl) < 0) return false;
        if (is_live_common_id) return true;
        for (const auto &b : sc.blades) {
            if (fitting::wt::canonical_blade_id(b.id) == id) return store.blade_unlock(b).unlocked;
        }
        for (const auto &d : sc.drivers) {
            if (d.torna && d.def_blade_id && fitting::wt::canonical_blade_id(d.def_blade_id) == id) {
                return store.driver_unlock(d).unlocked;
            }
        }
        for (const auto &cb : sc.common_blades) {
            if (fitting::wt::canonical_blade_id(cb.id) == id) return true;
        }
        return store.free_view || store.live_prog.owns_blade(id);
    });
}

codex::TeamLook FittingSession::capture_team(const CodexStore &store) const {
    codex::TeamLook look;
    look["name"] = "";
    for (auto key : {fitting::clothes_on, fitting::weapon_on})
        look[key] = nxrt::config_get_bool("xc2", key, false) ? "true" : "false";
    look[fitting::weapons] = fitting::encode(fitting::decode(nxrt::config_get_str("xc2", fitting::weapons, "")));
    for (const auto &[key, _] : options(store))
        look[key] = nxrt::config_get_str("xc2", key.c_str(), "game");
    return look;
}

bool FittingSession::save_book(CodexStore &store, const codex::LookBook &book) {
    auto unlocks = store.sidecar_prog.wardrobe_unlocks;
    // Record natural progress unlocks ONLY (never write free-view unlocks into wardrobe_unlocks).
    for (const auto &[key, values] : options(store, true)) {
        for (const auto &v : values) {
            const auto id = key + "=" + v;
            if (v != "game" && std::find(unlocks.begin(), unlocks.end(), id) == unlocks.end()) {
                unlocks.push_back(id);
            }
        }
    }
    if (!store.save_wardrobe_book(book, unlocks)) {
        notice = tr("进度文件写入失败", "Progress save failed");
        notice_warn = true;
        return false;
    }
    return true;
}

void FittingSession::sync_draft_for_target(const CodexStore &store) {
    if (!target.valid) return;
    const auto &lks = looks(store);
    const std::string desired_v = outfit_capable(store) ? team_draft.desired_outfit(fit_key) : std::string(wardrobe::kValueGame);
    const int idx = fitting::find_pick(lks, desired_v);
    bool outfit_ok = false;
    if (idx >= 0) {
        if (const auto *d = driver_entry(store)) {
            outfit_ok = store.driver_outfit_unlock(*d, idx).unlocked;
        } else if (const auto *b = blade_entry(store)) {
            outfit_ok = store.blade_outfit_unlock(*b, idx).unlocked;
        }
    }
    draft.fit_game = !outfit_ok || desired_v == wardrobe::kValueGame;
    draft.outfit_idx = outfit_ok ? idx : 0;
    draft.outfit_changed = outfit_capable(store) && team_draft.outfit_is_dirty(fit_key);

    const uint32_t bid = target_weapon_blade_id(store);
    draft.weapon_idx = -1;
    draft.weapon_changed = false;
    if (weapon_capable(store)) {
        const auto sl = team_draft.desired_weapon(bid);
        if (sl.r != 0u || sl.l != 0u) {
            draft.weapon_idx = find_weapon(store, sl);
        }
        draft.weapon_changed = team_draft.weapon_is_dirty(bid);
    }

    const std::string applied_v = outfit_capable(store) ? team_draft.applied_outfit(fit_key) : std::string(wardrobe::kValueGame);
    const int app_idx = fitting::find_pick(lks, applied_v);
    draft.saved_fit_game = (app_idx < 0 || applied_v == wardrobe::kValueGame);
    draft.saved_outfit_idx = (app_idx >= 0) ? app_idx : 0;
    draft.saved_weapon_idx = weapon_capable(store) ? find_weapon(store, team_draft.applied_weapon(bid)) : -1;
}

void FittingSession::begin_for(CodexStore &store, FittingTarget tgt, int initial_outfit,
                               studio::WeaponStance initial_stance) {
    store.ensure_mod_looks();
    team_draft.reset_from_applied(capture_team(store));
    saved_stance = initial_stance;
    focus = 0;
    pending = -1;
    editing_name = false;
    notice.clear();
    notice_warn = false;
    focus_target(store, tgt, initial_stance);
    draft.saved_outfit_idx = initial_outfit;
    save_book(store, store.sidecar_prog.wardrobe_presets);
}

void FittingSession::focus_target(const CodexStore &store, FittingTarget tgt, studio::WeaponStance keep_stance) {
    target = tgt;
    stance = keep_stance;
    pending = -1;
    fit_key.clear();
    if (const auto *d = driver_entry(store)) {
        fit_key = store.row_key(wardrobe::Kind::Driver, d->id);
    } else if (const auto *b = blade_entry(store)) {
        fit_key = store.row_key(wardrobe::Kind::Blade, b->id);
    }
    sync_draft_for_target(store);
}

void FittingSession::preview_team(const CodexStore &store, const codex::TeamLook &look, bool into_draft, int preset_slot) {
    if (into_draft) {
        team_draft.load_preset(look, preset_slot);
    } else {
        team_draft.reset_from_applied(look);
    }
    sync_draft_for_target(store);
    if (draft.weapon_idx >= 0) stance = studio::WeaponStance::Drawn;
}

void FittingSession::cancel_preview() {
    editing_name = false;
    pending = -1;
    team_draft.discard();
    draft.cancel();
    stance = saved_stance;
    notice.clear();
    notice_warn = false;
}

void FittingSession::set_outfit_pick(const CodexStore &store, int outfit_idx, bool is_game) {
    if (!outfit_capable(store)) return;
    const auto &lks = looks(store);
    const std::string val = is_game
        ? std::string(wardrobe::kValueGame)
        : ((outfit_idx >= 0 && static_cast<size_t>(outfit_idx) < lks.size())
               ? fitting::value(lks[static_cast<size_t>(outfit_idx)])
               : std::string(wardrobe::kValueGame));
    const auto opts = options(store);
    if (!opts.contains(fit_key) || !opts.at(fit_key).contains(val)) return;
    team_draft.set_outfit(fit_key, val);
    sync_draft_for_target(store);
    notice.clear();
    notice_warn = false;
}

void FittingSession::set_weapon_slot(const CodexStore &store, fitting::wt::TransmogSlot sl) {
    if (!weapon_capable(store)) return;
    const uint32_t bid = target_weapon_blade_id(store);
    team_draft.set_weapon(bid, sl);
    sync_draft_for_target(store);
    if (sl.r != 0u || sl.l != 0u) stance = studio::WeaponStance::Drawn;
    if (current_weapon_is_cross_type(store)) {
        notice = tr("[!] 跨武器类型幻化可能出现穿模 · 当前为试穿预览，点「确认换装」生效",
                    "[!] Cross-type weapon may clip · previewing, click Apply to equip");
        notice_warn = true;
    } else {
        notice.clear();
        notice_warn = false;
    }
}

void FittingSession::set_weapon_pick(const CodexStore &store, int weapon_idx) {
    if (!weapon_capable(store)) return;
    if (weapon_idx < 0) {
        set_weapon_slot(store, fitting::wt::TransmogSlot{0, 0});
        return;
    }
    const size_t wi = static_cast<size_t>(weapon_idx);
    if (wi >= store.index.showcase.weapons.size()) return;
    const auto &we = store.index.showcase.weapons[wi];
    if (!store.weapon_unlock(we).unlocked) return;
    set_weapon_slot(store, fitting::wt::TransmogSlot{we.rsc_r, we.rsc_l});
}

void FittingSession::step_outfit(const CodexStore &store, int dir) {
    if (!outfit_capable(store)) return;
    const auto &lks = looks(store);
    const int n = static_cast<int>(lks.size()) + 1;
    int pos = draft.fit_game ? 0 : draft.outfit_idx + 1;
    const auto opts = options(store);
    for (int k = 0; k < n; ++k) {
        pos = (pos + dir + n) % n;
        if (pos == 0) {
            set_outfit_pick(store, 0, true);
            return;
        }
        const std::string v = fitting::value(lks[static_cast<size_t>(pos - 1)]);
        if (opts.contains(fit_key) && opts.at(fit_key).contains(v)) {
            set_outfit_pick(store, pos - 1, false);
            return;
        }
    }
}

void FittingSession::step_weapon(const CodexStore &store, int dir) {
    if (!weapon_capable(store)) return;
    const uint8_t target_wt = target_weapon_type(store);
    const int n = static_cast<int>(store.index.showcase.weapons.size()) + 1;
    int widx = draft.weapon_idx;
    for (int k = 0; k < n; ++k) {
        widx = (widx + 1 + dir + n) % n - 1;
        if (widx < 0) break;
        const auto &we = store.index.showcase.weapons[static_cast<size_t>(widx)];
        if ((cross_type_weapons || we.wpn_type == target_wt) && store.weapon_unlock(we).unlocked) break;
    }
    set_weapon_pick(store, widx);
}

void FittingSession::cycle_stance(int dir) {
    stance = static_cast<studio::WeaponStance>((static_cast<int>(stance) + (dir > 0 ? 1 : 2)) % 3);
}

bool FittingSession::lock_own_weapon(const CodexStore &store) {
    if (!weapon_capable(store)) {
        notice = tr("当前角色没有武器幻化槽", "No weapon transmog slot for this character");
        notice_warn = false;
        return false;
    }
    const auto def = target_default_weapon(store);
    if (def.r == 0u && def.l == 0u) {
        notice = tr("未找到该角色的初始武器外观", "Default weapon appearance unavailable");
        notice_warn = false;
        return false;
    }
    set_weapon_slot(store, def);
    notice = tr("已设为锁定本角色初始武器（防核心芯片改外观）· 点「确认换装」生效",
                "Staged default weapon lock (ignores Core Chip look) · click Apply");
    notice_warn = false;
    return true;
}

bool FittingSession::lock_all_unique_weapons(const CodexStore &store) {
    const size_t n = team_draft.lock_all_unique_weapons(store.index.showcase.unique_default_weapons);
    if (n == 0) {
        notice = tr("武器名录尚未就绪", "Weapon catalog not ready");
        notice_warn = false;
        return false;
    }
    sync_draft_for_target(store);
    if (draft.weapon_idx >= 0) stance = studio::WeaponStance::Drawn;
    notice = std::string(tr("已为全部 ", "Staged default weapon lock for ")) + std::to_string(n) +
             tr(" 位剧情/稀有/DLC/伊拉异刃锁定初始武器 · 点「确认换装」一次生效",
                " Unique/Story/DLC/Torna Blades · click Apply once");
    notice_warn = false;
    return true;
}

bool FittingSession::restore_character_stock(const CodexStore &store) {
    if (!target.valid) return false;
    team_draft.restore_character_stock(outfit_capable(store) ? fit_key : std::string{},
                                       target_weapon_blade_id(store));
    sync_draft_for_target(store);
    notice = tr("已将当前角色还原为游戏默认外观 · 点「确认换装」生效",
                "Reset current character to game default · click Apply");
    notice_warn = false;
    return true;
}

bool FittingSession::restore_all_stock(const CodexStore &store) {
    team_draft.restore_all_stock();
    sync_draft_for_target(store);
    notice = tr("已准备恢复全队游戏原版（将关闭服装与武器幻化）· 点「确认换装」生效",
                "Staged full team reset to stock (disables transmog) · click Apply");
    notice_warn = false;
    return true;
}

bool FittingSession::discard_draft(const CodexStore &store) {
    team_draft.reset_from_applied(capture_team(store));
    sync_draft_for_target(store);
    notice = tr("已撤销所有试穿改动，恢复当前已生效外观",
                "Reverted all try-on changes to active in-game look");
    notice_warn = false;
    return true;
}

void FittingSession::apply(CodexStore &store) {
    if (!valid_team(store, fitting::active_look(team_draft.desired))) {
        notice = tr("试穿内容包含未解锁或缺失项，未能换装", "Selection has locked or missing items");
        notice_warn = true;
        return;
    }
    const auto changes = team_draft.build_apply_changes();
    if (changes.empty()) {
        notice = tr("当前外观已生效，无需重复刷新", "Already active in-game");
        notice_warn = false;
        return;
    }
    std::string err;
    if (!actions::apply_appearance(changes, &err)) {
        notice = tr("换装配置写入失败", "Could not write appearance settings");
        notice_warn = true;
        return;
    }
    team_draft.reset_from_applied(capture_team(store));
    sync_draft_for_target(store);
    saved_stance = stance;
    notice = tr("换装已确认 · 回到探索场景自动一次性刷新",
                "Outfit applied · reloads once in the field");
    notice_warn = false;
}

bool FittingSession::perform_action(CodexStore &store, int id, int dir) {
    notice.clear();
    notice_warn = false;
    if (pending != id) pending = -1;
    auto book = store.sidecar_prog.wardrobe_presets;
    auto &cur_slot = book[static_cast<size_t>(slot)];

    if ((id == 5 || id == 8 || id == 9) && cur_slot.empty()) {
        notice = tr("空方案槽位 · 请先保存当前已生效外观", "Empty slot · save your active look first");
        return false;
    }
    // Strict linear flow (#1 + #2): never silently save stale Applied config while user has unapplied try-on edits.
    if (id == 7 && team_draft.dirty()) {
        notice = tr("你有未生效的试穿改动，请先点击「确认换装」再保存方案",
                    "Unapplied try-on changes · click Apply first before saving");
        notice_warn = true;
        return false;
    }
    const bool needs_confirm = (id == 2 || id == 9 || (id == 7 && !cur_slot.empty()));
    if (needs_confirm && pending != id) {
        if (id == 2 && !team_draft.dirty()) {
            notice = tr("当前没有待生效的试穿改动", "No pending try-on changes");
            return false;
        }
        pending = id;
        if (id == 2) {
            const auto sum = team_draft.summary();
            notice = std::string(tr("再次点击确认换装 · 一次性生效 ", "Click again to apply ")) +
                     std::to_string(std::max<size_t>(1u, sum.total_items())) +
                     tr(" 处改动", " change(s) at once");
        } else if (id == 7) {
            notice = tr("再次点击确认覆盖此套装方案 · [Esc/B] 取消",
                        "Click again to overwrite this preset · [Esc/B] cancels");
        } else {
            notice = tr("再次点击确认 · [Esc/B] 取消", "Press again to confirm · [Esc/B] cancels");
        }
        return false;
    }
    pending = -1;

    switch (id) {
    case 0:
        step_outfit(store, dir);
        return true;
    case 1:
        step_weapon(store, dir);
        return true;
    case 2:
        apply(store);
        return true;
    case 3:
        return discard_draft(store);
    case 4:
        slot = (slot + dir + static_cast<int>(book.size())) % static_cast<int>(book.size());
        return false;
    case 5:
        if (valid_team(store, fitting::active_look(cur_slot))) {
            preview_team(store, cur_slot, true, slot);
            notice = std::string(tr("正在试穿套装方案 #", "Previewing Preset #")) + std::to_string(slot + 1) +
                     tr(" · 可切换角色检查，满意后点「确认换装」生效",
                        " · inspect characters, then click Apply to equip");
            return true;
        }
        notice = tr("该方案包含未解锁或缺失项，无法试穿", "Preset has locked or missing items");
        notice_warn = true;
        return false;
    case 7: {
        auto now = fitting::active_look(capture_team(store));
        if (!store.mods_added || !valid_team(store, now)) {
            notice = tr("当前已生效外观含未解锁或缺失项，无法保存", "Active look has locked or missing items");
            notice_warn = true;
            return false;
        }
        if (cur_slot.contains("name")) now["name"] = cur_slot.at("name");
        cur_slot = std::move(now);
        if (save_book(store, book)) {
            notice = std::string(tr("已将当前生效外观保存至方案 #", "Saved active look to Preset #")) +
                     std::to_string(slot + 1);
        }
        return false;
    }
    case 8:
        edit_name = cur_slot.contains("name") ? cur_slot.at("name") : std::string{};
        editing_name = true;
        letter = 0;
        return false;
    case 9:
        cur_slot.clear();
        if (save_book(store, book)) {
            if (team_draft.loaded_preset_slot == slot) team_draft.loaded_preset_slot = -1;
            notice = tr("套装方案已删除", "Preset deleted");
        }
        return false;
    case 10:
        cross_type_weapons = !cross_type_weapons;
        notice = cross_type_weapons
            ? tr("[!] 已允许跨武器类型幻化（不同类型武器可能穿模）",
                 "[!] Cross-type weapon transmog ON (different types may clip)")
            : tr("已切回仅同类型武器", "Same-type weapons only");
        notice_warn = cross_type_weapons;
        return false;
    case 11:
        return lock_own_weapon(store);
    case 12:
        return lock_all_unique_weapons(store);
    case 13:
        return restore_character_stock(store);
    case 14:
        return restore_all_stock(store);
    default:
        return false;
    }
}

studio::ModelRequest FittingSession::build_request(const CodexStore &store,
                                                   const world::WeaponEntry *chip_preview) const {
    if (!target.valid) return {};
    // Preview the stock model without editing the appearance draft or its saved skin.
    const world::WeaponEntry *override_we = chip_preview;
    if (!override_we && draft.weapon_idx >= 0 && static_cast<size_t>(draft.weapon_idx) < store.index.showcase.weapons.size()) {
        const auto &we = store.index.showcase.weapons[static_cast<size_t>(draft.weapon_idx)];
        if (store.weapon_unlock(we).unlocked) override_we = &we;
    }

    if (const auto *d = driver_entry(store)) {
        auto dressed = *d;
        if (override_we) {
            dressed.wpn_r_model = override_we->rsc_r ? override_we->model_r : std::string{};
            dressed.wpn_r_motion = override_we->rsc_r ? override_we->motion_r : std::string{};
            dressed.wpn_l_model = override_we->rsc_l ? override_we->model_l : std::string{};
            dressed.wpn_l_motion = override_we->rsc_l ? override_we->motion_l : std::string{};
        }
        return build_driver_request(dressed, draft.outfit_idx, stance);
    }
    if (const auto *b = blade_entry(store)) {
        auto dressed = *b;
        if (override_we) {
            dressed.wpn_r_model = override_we->rsc_r ? override_we->model_r : std::string{};
            dressed.wpn_r_motion = override_we->rsc_r ? override_we->motion_r : std::string{};
            dressed.wpn_l_model = override_we->rsc_l ? override_we->model_l : std::string{};
            dressed.wpn_l_motion = override_we->rsc_l ? override_we->motion_l : std::string{};
        }
        const auto pose = chip_preview && stance == studio::WeaponStance::Unarmed
                        ? studio::WeaponStance::Drawn : stance;
        return build_blade_request(dressed, draft.outfit_idx, pose);
    }
    return {};
}

// ---- Compact Quick Fitting overlay drawer (World Codex shortcut) ----

bool FittingSession::input_quick_drawer(CodexStore &store, const Event &e, Rect box, Rect fit_btn,
                                        float s, bool &out_request_model_sync) {
    out_request_model_sync = false;
    if (e.cancel || e.action_y || hit_click(e, fit_btn) || hit_click(e, drawer_cell(box, s, 0))) {
        if (editing_name) {
            editing_name = false;
            return false;
        }
        if (pending >= 0) {
            pending = -1;
            notice.clear();
            notice_warn = false;
            return false;
        }
        return true;
    }
    if (editing_name) {
        letter = (letter + 42 + e.right - e.left + 6 * (e.down - e.up)) % 42;
        for (int i = 0; i < 42; ++i) {
            if (!(e.confirm && i == letter) && !hit_click(e, drawer_cell(box, s, 2 + i / 6, i % 6, 6))) continue;
            letter = i;
            if (i < 36) { if (edit_name.size() < 16) edit_name += kLetters[i]; }
            else if (i == 36) { if (!edit_name.empty()) edit_name.pop_back(); }
            else if (i == 37) edit_name.clear();
            else if (i < 41) { if (edit_name.size() < 16) edit_name += " -_"[i - 38]; }
            else {
                auto book = store.sidecar_prog.wardrobe_presets;
                book[static_cast<size_t>(slot)]["name"] = edit_name;
                if (save_book(store, book)) notice = tr("方案已更名", "Preset renamed");
                editing_name = false;
            }
            break;
        }
        return false;
    }
    static constexpr int kBtnCount = 12;
    static constexpr int kActionMap[kBtnCount] = {0, 1, 10, 11, 13, 2, 3, 4, 5, 7, 8, 9};
    if (e.up || e.down) {
        focus = (focus + kBtnCount + e.down - e.up) % kBtnCount;
        pending = -1;
        notice.clear();
        notice_warn = false;
    }
    for (int i = 0; i < kBtnCount; ++i) {
        const Rect a = quick_drawer_button(box, s, i);
        const int act = kActionMap[i];
        const bool step = (act == 0 || act == 1 || act == 4);
        const bool click = hit_click(e, a);
        if (!click && !(focus == i && (e.confirm || (step && (e.left || e.right))))) continue;
        if (focus != i) pending = -1;
        focus = i;
        const int dir = (click ? (e.mouse_x < a.x + a.w * 0.5f) : e.left) ? -1 : 1;
        out_request_model_sync = perform_action(store, act, dir);
        return false;
    }
    return false;
}

void FittingSession::draw_quick_drawer(const CodexStore &store, const Canvas &c, Rect box,
                                       float s, float alpha) const {
    const bool en = ui::hub_english();
    nxrt::gfx::SdfDrawParams bg{};
    bg.mode = nxrt::gfx::SdfMode::ChamferBox;
    bg.x = box.x; bg.y = box.y; bg.w = box.w; bg.h = box.h;
    bg.bevel_px = 8.f * s; bg.border_px = s; bg.alpha = alpha;
    bg.fill_rgba0 = 0x102535F8u; bg.fill_rgba1 = 0x07121BF8u; bg.border_rgba = 0x63CDE899u;
    c.emit_sdf(bg);

    auto line = [&](int n, const std::string &text, uint32_t col) {
        const auto a = drawer_cell(box, s, n);
        ui::sdf::label(c, a.x + 4.f * s, a.y + (a.h - 14.f * s) / 2.f, 11.5f, col, text, a.w - 8.f * s);
    };
    line(0, std::string(tr("快捷试衣  /  已记录 ", "QUICK FIT  /  Logged ")) +
            std::to_string(store.sidecar_prog.wardrobe_unlocks.size()) + tr(" 套", " looks"), kGold);
    ui::sdf::label(c, box.x + box.w - 22.f * s, box.y + box.h / 22.f - 7.f * s, 14.f, kCyan, "×", 20.f * s);

    if (editing_name) {
        line(1, edit_name + "_", kWhite);
        const char *symbols[] = {"‹", "CLR", "␣", "-", "_", "OK"};
        for (int i = 0; i < 42; ++i) {
            ui::sdf::mini_pill(c, drawer_cell(box, s, 2 + i / 6, i % 6, 6),
                               i < 36 ? std::string(1, kLetters[i]) : symbols[i - 36], i == letter, alpha);
        }
        line(10, tr("最多 16 字符 · 返回取消", "16 characters · Back cancels"), kDim);
        return;
    }

    const auto &cur_slot = store.sidecar_prog.wardrobe_presets[static_cast<size_t>(slot)];
    const auto &lks = looks(store);
    const bool ocap = outfit_capable(store);
    const bool wcap = weapon_capable(store);
    const bool cross_warn = current_weapon_is_cross_type(store);

    std::string outfit_name;
    if (!ocap || lks.empty()) {
        outfit_name = target_is_torna(store) ? tr("伊拉仅武器幻化", "Torna: weapon only") : tr("仅供鉴赏", "Gallery only");
    } else if (draft.fit_game) {
        outfit_name = tr("跟随游戏", "Game default");
    } else {
        const auto &ov = lks[std::clamp(draft.outfit_idx, 0, static_cast<int>(lks.size()) - 1)];
        outfit_name = (ov.is_mod ? "[MOD] " : "") + ov.name.get(en);
    }

    std::string weapon_name;
    if (!wcap) {
        weapon_name = tr("无武器幻化", "No weapon transmog");
    } else if (draft.weapon_idx < 0) {
        weapon_name = tr("跟随核心芯片", "Follow Core Chip");
    } else {
        const auto &we = store.index.showcase.weapons[static_cast<size_t>(draft.weapon_idx)];
        weapon_name = (cross_warn ? "[!] " : "") + we.name.get(en);
    }

    std::string title = std::string(tr("方案 ", "Preset ")) + std::to_string(slot + 1) + "/8 ";
    if (cur_slot.empty()) title += tr("空槽位", "Empty");
    else if (cur_slot.contains("name") && !cur_slot.at("name").empty()) title += cur_slot.at("name");

    static constexpr int kActionMap[12] = {0, 1, 10, 11, 13, 2, 3, 4, 5, 7, 8, 9};
    const std::string buttons[12] = {
        "‹  " + outfit_name + "  ›",
        "‹  " + weapon_name + "  ›",
        cross_type_weapons ? tr("跨类:开", "Cross:On") : tr("跨类:关", "Cross:Off"),
        tr("锁定初始武器", "Own Wpn"),
        tr("还原默认", "Reset"),
        tr("确认换装", "Apply"),
        tr("撤销试穿", "Revert"),
        "‹  " + title + "  ›",
        tr("试穿预览", "Preview"),
        cur_slot.empty() ? tr("保存已生效", "Save Active") : tr("覆盖方案", "Overwrite"),
        tr("更名", "Rename"),
        tr("删除", "Delete"),
    };
    for (int i = 0; i < 12; ++i) {
        const int act = kActionMap[i];
        const bool enabled = !(act == 0 && !ocap) &&
                             !((act == 1 || act == 11) && !wcap) &&
                             !(act == 2 && !team_draft.dirty()) &&
                             !(act == 3 && !team_draft.dirty()) &&
                             !(cur_slot.empty() && (act == 5 || act == 8 || act == 9));
        const bool active_hl = (focus == i) || (act == 10 && cross_type_weapons) ||
                               (act == 2 && team_draft.dirty());
        ui::sdf::mini_pill(c, quick_drawer_button(box, s, i),
                           pending == act ? tr("确认？", "OK?") : buttons[i],
                           active_hl, alpha, enabled);
    }

    const auto ps = fitting::summarize_team_look(cur_slot);
    if (ps.empty) {
        line(6, tr("套装方案 · 保存当前已生效的全队外观", "Presets · save currently active team look"), kDim);
    } else {
        line(6, std::string(ps.clothes_enabled ? tr("服装开", "Outfits On") : tr("服装关", "Outfits Off")) +
                "(" + std::to_string(ps.outfit_count) + ") · " +
                (ps.weapon_enabled ? tr("武器开", "Weapons On") : tr("武器关", "Weapons Off")) +
                "(" + std::to_string(ps.weapon_count) + ")", kCyan);
    }

    if (!notice.empty()) {
        line(9, notice, notice_warn ? kWarn : kGold);
    } else if (cross_warn) {
        line(9, tr("[!] 当前跨武器类型预览，实战可能穿模", "[!] Cross-type weapon · may clip in-game"), kWarn);
    } else if (team_draft.dirty()) {
        line(9, tr("● 试穿中 · 点击「确认换装」立即生效", "● Previewing · click Apply to equip"), kMint);
    } else {
        line(9, tr("切至「试衣间」页签可多人同时试穿一次换装", "Use Fitting Room tab for multi-char fitting"), kDim);
    }
    line(10, tr("↑↓ 选择  ←→ 切换  A 确认  B 返回", "↑↓ Select  ←→ Cycle  A OK  B Back"), kDim);
}

// ============================================================================
// Peer Standalone Fitting Room Quick Hub Module ("wardrobe", order 30)
// ============================================================================
namespace {

struct RosterItem {
    FittingTargetKind kind = FittingTargetKind::Blade;
    size_t index = 0;
    uint32_t id = 0;
    uint32_t weapon_blade_id = 0;
    std::string outfit_key;
    bool unlocked = false;
    bool in_party = false;
    int party_rank = 999;
    bool owned_or_joined = false;
    bool has_mods = false;
    bool has_draft = false;
    bool has_applied = false;

    FittingTarget as_target() const { return {kind, index, true}; }
};

struct WardrobeLayout {
    std::array<Rect, 6> filter_tabs{};  // Party / All / Drivers / Blades / Common / Mods
    Rect state_banner{};
    Rect status_btn{};
    Rect gear_btn{};
    Rect char_mgmt_btn{};
    Rect free_view_btn{};
    Rect list_panel{};
    Rect detail_panel{};
    Rect view_rect{};
    Rect dock_panel{};

    // Clean 2-Row Dock (replaces the old 3-row 19-pill cockpit!):
    // Row 1: outfit, weapon, picker, stance x3
    Rect outfit_btn{};
    Rect weapon_btn{};
    Rect picker_btn{};
    std::array<Rect, 3> stance_btn{};

    // Row 2: presets_btn, tools_btn, revert_btn, apply_cta (only 4 spacious buttons!)
    Rect presets_btn{};
    Rect tools_btn{};
    Rect revert_btn{};
    Rect apply_cta{};

    // Row 3: single concise status strip
    Rect status_line{};

    // Popover rects inside view_rect
    Rect tools_pop{};
    Rect locked_free_btn{};
    Rect rename_box{};

    float row_pitch = 52.f;
    int visible_rows = 8;
    float s_cached = 1.f;

    WardrobeLayout(Rect r, float s, bool embedded = false) : s_cached(s) {
        const float top_h = 32.f * s;
        // Cap left roster width so Expanded Fullscreen mode gives all extra width to the 3D StudioViewport.
        const float lw = std::min(r.w * 0.31f, 360.f * s);
        const auto fspans = ui::studio_logic::compute_wardrobe_filter_tabs(r.x, lw, s);
        for (int i = 0; i < 6; ++i) {
            filter_tabs[static_cast<size_t>(i)] = {fspans[static_cast<size_t>(i)].x, r.y,
                                                   fspans[static_cast<size_t>(i)].w, top_h};
        }

        const float dx = r.x + lw + 14.f * s;
        const float dw = r.w - lw - 14.f * s;
        free_view_btn = {r.x + r.w - 156.f * s, r.y, 156.f * s, top_h};
        if (embedded) {
            gear_btn = {};
            status_btn = {};
            char_mgmt_btn = {free_view_btn.x - 118.f * s - 6.f * s, r.y, 118.f * s, top_h};
            state_banner = {dx, r.y, std::max(80.f * s, char_mgmt_btn.x - dx - 8.f * s), top_h};
        } else {
            char_mgmt_btn = {};
            gear_btn = {free_view_btn.x - 142.f * s - 6.f * s, r.y, 142.f * s, top_h};
            status_btn = {gear_btn.x - 86.f * s - 6.f * s, r.y, 86.f * s, top_h};
            state_banner = {dx, r.y, std::max(80.f * s, status_btn.x - dx - 8.f * s), top_h};
        }

        const float body_y = r.y + top_h + 10.f * s;
        const float body_h = r.h - top_h - 10.f * s;
        list_panel = {r.x, body_y, lw, body_h};
        row_pitch = 52.f * s;
        visible_rows = std::max(1, static_cast<int>((list_panel.h - 8.f * s) / row_pitch));

        detail_panel = {dx, body_y, dw, body_h};

        const float dock_h = 98.f * s;
        view_rect = {dx + 6.f * s, body_y + 6.f * s, dw - 12.f * s, std::max(180.f * s, body_h - dock_h - 16.f * s)};
        dock_panel = {dx + 6.f * s, view_rect.y + view_rect.h + 6.f * s, dw - 12.f * s, dock_h};

        const float pad = 8.f * s;
        const float iw = dock_panel.w - 2.f * pad;
        const float r1h = 26.f * s;
        const float r2h = 28.f * s;
        const float r1y = dock_panel.y + 8.f * s;
        const float r2y = r1y + r1h + 6.f * s;
        const float r3y = r2y + r2h + 6.f * s;

        const auto row1 = ui::studio_logic::compute_wardrobe_dock_p3_row1(dock_panel.x + pad, iw, s);
        auto r1 = [&](size_t i) { return Rect{row1[i].x, r1y, row1[i].w, r1h}; };
        outfit_btn = r1(0);
        weapon_btn = r1(1);
        picker_btn = r1(2);
        stance_btn[0] = r1(3);
        stance_btn[1] = r1(4);
        stance_btn[2] = r1(5);

        const auto row2 = ui::studio_logic::compute_wardrobe_dock_v2_row2(dock_panel.x + pad, iw, s);
        auto r2 = [&](size_t i) { return Rect{row2[i].x, r2y, row2[i].w, r2h}; };
        presets_btn = r2(0);
        tools_btn   = r2(1);
        revert_btn  = r2(2);
        apply_cta   = r2(3);

        status_line = {dock_panel.x + pad, r3y, iw, 20.f * s};

        const float tpw = std::min(368.f * s, view_rect.w - 16.f * s);
        const float tph = std::min(306.f * s, view_rect.h - 16.f * s);
        tools_pop = {view_rect.x + view_rect.w - tpw - 8.f * s,
                     view_rect.y + view_rect.h - tph - 8.f * s, tpw, tph};

        const float lbw = std::min(256.f * s, detail_panel.w - 48.f * s);
        locked_free_btn = {detail_panel.x + (detail_panel.w - lbw) * 0.5f,
                           detail_panel.y + detail_panel.h * 0.5f + 56.f * s, lbw, 38.f * s};

        const float rbw = std::min(340.f * s, view_rect.w * 0.62f);
        const float rbh = 290.f * s;
        rename_box = {view_rect.x + (view_rect.w - rbw) * 0.5f,
                      view_rect.y + (view_rect.h - rbh) * 0.5f, rbw, rbh};
    }

    Rect list_row(int j) const {
        return {list_panel.x + 4.f * s_cached, list_panel.y + 4.f * s_cached + row_pitch * j,
                list_panel.w - 14.f * s_cached, row_pitch * 0.90f};
    }
};

struct PickerEntry {
    int kind = 0;         // Outfits: 0=game, 1=variant | Weapons: 0=chip(stock), 1=own_default, 2=weapon_index
    int data_index = -1;  // outfit_idx or weapon_idx
    fitting::wt::TransmogSlot slot{};
    std::string label;
    std::string tag;
    uint32_t tag_color = kDim;
    bool selected = false;
    bool applied = false;
    bool cross_type = false;
    bool enabled = true;
};

struct StandaloneWardrobePanel {
    using Drawer = ui::studio_logic::OverlayDrawer;

    std::mutex mu;
    bool active = false;
    bool session_initialized = false;
    bool user_picked_tab = false;
    int filter_tab = 0;  // 0=Party, 1=All, 2=Drivers, 3=Blades, 4=Common, 5=Mods
    int selected = 0;
    std::vector<RosterItem> roster;
    uint64_t seen_data_rev = ~0ull;
    uint64_t seen_state_rev = ~0ull;
    FittingSession session{};

    // Appearance Picker drawer state (Drawer::QuickFit)
    int picker_tab = 1;       // 0=Outfits, 1=Weapons
    int picker_scroll = 0;
    int picker_wt_filter = 0; // 0=All types (when cross-type ON), else index+1 into weapon_types

    Drawer active_drawer() const { return ui::shared_studio_viewport().active_drawer(); }
    bool picker_open() const { return active_drawer() == Drawer::QuickFit; }
    bool presets_open() const { return active_drawer() == Drawer::FittingPresets; }
    bool tools_open() const { return active_drawer() == Drawer::FittingTools; }
    bool gear_open() const { return active_drawer() == Drawer::FittingGear; }
    bool status_open() const { return active_drawer() == Drawer::FittingStatus; }
    bool gear_drawer_was_open = false;

    // [Status] drawer state (Drawer::FittingStatus)
    int status_tab = 0;               // 0=Overview, 1=Driver Arts / Blade Affinity, 2=Replacement, 3=Party, 4=Blades, 5=Synergy, 6=Field skills, 7=Party presets
    bool status_incomplete_only = true;
    int status_scroll = 0;
    int status_affinity_sel = 0;
    uint32_t status_last_owner = 0;
    bool status_last_driver = false;

    struct StatusPartnerChip {
        uint32_t id = 0;
        bool is_driver = false;
        std::string name;
        bool current = false;
    };

    struct StatusAffinityRow {
        size_t row = 0;
        size_t monster_dest = world::AffinityLink::none;
        uint32_t material_id = 0;
        uint32_t pouch_id = 0;
        uint32_t talk_id = 0;
        uint32_t quest_id = 0;
        bool can_travel = false;
        bool unlocked = false;
        uint32_t cur = 0;
        uint32_t target = 0;
        std::string title;
        std::string detail;
    };

    static std::string status_node_label(const world::AffinityNode &a) {
        std::string label = a.role == 0 ? tr("关键牵绊", "Key Affinity") :
                            a.role <= 3 ? tr("必杀技 ", "Special ") :
                            a.role <= 6 ? tr("战斗技能 ", "Battle Skill ") : tr("场景技能 ", "Field Skill ");
        if (a.role) label += std::to_string((a.role - 1) % 3 + 1);
        return label + " Lv." + std::to_string(a.level);
    }

    static std::string status_req_label(world::Requirement k) {
        using R = world::Requirement;
        switch (k) {
        case R::NoTask: return tr("无额外任务", "No extra task");
        case R::Battle: return tr("讨伐", "Defeat");
        case R::Collect: return tr("收集", "Collect");
        case R::Use: return tr("使用道具", "Use pouch item");
        case R::Reach: return tr("到达地点", "Reach location");
        case R::Talk: return tr("牵绊对话", "Heart-to-Heart");
        case R::BladeQuest: return tr("异刃任务", "Blade Quest");
        case R::Quest: return tr("任务", "Quest");
        case R::Trust: return tr("信赖度", "Trust");
        case R::FieldSkill: return tr("场景技能", "Field Skill");
        case R::Chart: return tr("牵绊环等级", "Affinity Chart");
        case R::Party: return tr("队伍编成", "Party");
        case R::Craft: return tr("手艺制作", "Craft items");
        case R::MercRank: return tr("佣兵团等级", "Merc Rank");
        case R::MercMission: return tr("佣兵团任务", "Merc Mission");
        case R::Development: return tr("地区发展度", "Dev Level");
        case R::Unique: return tr("珍稀种讨伐", "Unique Monsters");
        case R::Delivery: return tr("食物箱", "Food box");
        case R::Dig: return tr("采掘", "Excavate");
        case R::Deeds: return tr("善行", "Good deeds");
        case R::Visit: return tr("前往地点", "Visit location");
        case R::Stat: return tr("累计记录", "Activity record");
        default: return tr("查看图鉴条件", "Check Codex");
        }
    }

    std::string lookup_person_name(const CodexStore &store, uint32_t id, bool is_driver, bool en) const {
        if (!id) return {};
        if (is_driver) {
            for (const auto &d : store.index.showcase.drivers)
                if (d.id == id) return d.name.get(en);
        } else {
            for (const auto &b : store.index.showcase.blades)
                if (b.id == id) return b.name.get(en);
            for (const auto &cb : store.live_common_blades)
                if (cb.id == id) return cb.name.get(en);
        }
        return "#" + std::to_string(id);
    }

    bool select_character_by_id(uint32_t target_id, bool want_driver) {
        auto find_in_roster = [&]() -> int {
            for (size_t i = 0; i < roster.size(); ++i) {
                const auto &ri = roster[i];
                const bool is_d = (ri.kind == FittingTargetKind::Driver);
                if (is_d == want_driver && ri.id == target_id) return static_cast<int>(i);
            }
            return -1;
        };
        int idx = find_in_roster();
        if (idx < 0) {
            filter_tab = 1; // Switch to All tab so any attached Blade/Driver is selectable
            user_picked_tab = true;
            rebuild_roster();
            idx = find_in_roster();
        }
        if (idx < 0) return false;
        selected = idx;
        focus_current_character(false);
        return true;
    }

    std::vector<StatusPartnerChip> collect_status_partners(const CodexStore &store, uint32_t owner_id,
                                                           bool is_driver, bool en) const {
        std::vector<StatusPartnerChip> out;
        if (!owner_id || !store.live_prog.valid || store.live_prog.is_torna) return out;
        uint16_t driver_id = 0;
        if (is_driver) {
            driver_id = static_cast<uint16_t>(owner_id);
        } else {
            if (auto it = store.live_prog.blade_status.find(static_cast<uint16_t>(owner_id));
                it != store.live_prog.blade_status.end() && it->second.owner_driver) {
                driver_id = it->second.owner_driver;
            }
            if (!driver_id) {
                for (const auto &[did, ds] : store.live_prog.driver_status) {
                    for (uint16_t bid : ds.blades) {
                        if (bid == owner_id) { driver_id = did; break; }
                    }
                    if (driver_id) break;
                }
            }
        }
        if (!driver_id) return out;
        if (!is_driver) {
            out.push_back({driver_id, true, lookup_person_name(store, driver_id, true, en), false});
        }
        if (auto it = store.live_prog.driver_status.find(driver_id); it != store.live_prog.driver_status.end()) {
            for (uint16_t bid : it->second.blades) {
                if (!bid) continue;
                out.push_back({bid, false, lookup_person_name(store, bid, false, en),
                               !is_driver && bid == owner_id});
            }
        }
        return out;
    }

    std::vector<StatusAffinityRow> collect_status_affinity(const CodexStore &store, uint32_t blade_id,
                                                           bool en, codex::LiveProgressSnapshot::ChartTotals &totals_out) const {
        std::vector<StatusAffinityRow> rows;
        totals_out = {};
        if (!blade_id || !store.loaded) return rows;
        const auto &a = store.index.affinity;
        const auto scenario = store.live_prog.valid && store.live_prog.in_game ? store.live_prog.scenario_flag : 0u;
        const uint32_t chart_id = a.chart_for(blade_id, [&](uint32_t bid) {
            return store.live_prog.valid && store.live_prog.charts.contains(bid);
        });
        auto links = a.resolve(true, chart_id, [&](size_t j) {
            return store.monster_unlock(store.index.entries[j]).unlocked;
        }, store.free_view, scenario, [&](const auto &node, const auto &gate) {
            const auto *need = a.prerequisite(node, gate);
            const auto *state = need ? store.live_prog.affinity(*need) : nullptr;
            return store.live_prog.in_game && state && state->unlocked;
        });
        totals_out = store.live_prog.chart_totals(a, links);

        auto monster_has_discovered_lm = [&](size_t dest) -> bool {
            if (!store.live_prog.in_game || dest >= store.index.entries.size()) return false;
            const auto &e = store.index.entries[dest];
            const auto it = store.index.landmarks.find(e.map);
            if (it == store.index.landmarks.end()) return false;
            for (const auto &lm : it->second) {
                if (lm.jump && (store.live_prog.discovered(lm.row) || store.free_view)) return true;
            }
            return false;
        };

        std::array<bool, 50> seen_node{};
        for (const auto &lk : links) {
            if (lk.partner || lk.row >= a.rows.size()) continue;
            const auto &node = a.rows[lk.row];
            if (node.role >= 10 || !node.level || node.level > 5) continue;
            const auto *st = store.live_prog.affinity(node);
            const bool unl = st && st->unlocked;
            if (status_incomplete_only && unl) continue;
            const size_t slot_key = node.role * 5 + (node.level - 1);
            if (lk.destination == world::AffinityLink::none && seen_node[slot_key]) continue;
            seen_node[slot_key] = true;

            StatusAffinityRow row{};
            row.row = lk.row;
            row.monster_dest = lk.destination;
            row.unlocked = unl;
            if (st) {
                row.cur = st->current;
                row.target = st->target;
            }
            row.title = status_node_label(node);
            if (node.material && store.index.materials.contains(node.material)) {
                row.material_id = node.material;
            } else if (node.pouch_item && store.index.shops.pouch_items.contains(node.pouch_item)) {
                row.pouch_id = node.pouch_item;
            } else if (node.kind == world::Requirement::Talk && node.task_id) {
                row.talk_id = node.task_id;
            } else if ((node.kind == world::Requirement::Quest || node.kind == world::Requirement::BladeQuest) &&
                       node.quest) {
                row.quest_id = node.quest;
            }
            if (row.monster_dest != world::AffinityLink::none && row.monster_dest < store.index.entries.size()) {
                row.can_travel = monster_has_discovered_lm(row.monster_dest);
                row.detail = tr("讨伐 ", "Defeat ") + store.index.entries[row.monster_dest].name.get(en);
            } else if (row.material_id) {
                row.detail = tr("收集 ", "Collect ") + store.index.materials.at(row.material_id).name.get(en);
            } else if (row.pouch_id) {
                row.detail = tr("收纳包 ", "Pouch ") + store.index.shops.pouch_items.at(row.pouch_id).name.get(en);
            } else {
                row.detail = status_req_label(node.kind);
            }
            if (!row.unlocked && row.target > 0u) {
                row.detail += "  (" + std::to_string(row.cur) + "/" + std::to_string(row.target) + ")";
            }
            rows.push_back(std::move(row));
        }
        return rows;
    }

    using Plan = xc2::inventory::Replacement;
    using Result = xc2::inventory::ReplaceResult;
    struct Choice {
        Plan plan;
        std::string name, current, detail, effect;
        std::string favorite, category;
        int priority = 0;
    };
    void tag_preferences(Choice &row, const CodexStore &store, uint32_t driver,
                         const world::PouchItemEntry &item, bool en) const {
        using Match = world::PouchPreferences::Match;
        auto add = [&](uint32_t id, bool drv, Match match) {
            if (match == Match::None) return;
            auto &names = match == Match::Item ? row.favorite : row.category;
            if (!names.empty()) names += en ? ", " : "、";
            names += lookup_person_name(store, id, drv, en);
            row.priority += match == Match::Item ? 10 : 1;
        };
        const auto &live = store.live_prog;
        auto ds = live.driver_status.find(driver);
        if (ds == live.driver_status.end()) return;
        if (auto it = store.index.driver_preferences.find(driver); it != store.index.driver_preferences.end())
            add(driver, true, it->second.match(item));
        for (auto bid : ds->second.blades) {
            if (auto it = live.blade_status.find(bid); bid && it != live.blade_status.end())
                add(bid, false, it->second.preferences.match(item));
        }
    }

    static std::string chip_effect(const world::WeaponStatInfo &w, bool en) {
        if (!w.has_special) return tr("无特殊效果", "No special effect");
        return w.special.get(en).empty() ? tr("效果未知", "Unknown effect") : w.special.get(en);
    }

    int replace_slot = 0, replace_index = 0;
    bool compare_current = false;
    uint32_t preview_owner = 0, preview_weapon = 0;
    std::optional<Plan> review;
    std::chrono::steady_clock::time_point review_until{};
    Result feedback = Result::Idle;

    struct ArtPage {
        unsigned weapon = 0, selected = 0, compare = 0, action = 3;
        std::optional<arts::Plan> review;
        std::chrono::steady_clock::time_point until{};
        Result result = Result::Idle;
    } art_page;

    // The same rectangles drive mouse hit testing and drawing. A preview is never a guest edit.
    void driver_arts(const CodexStore &store, uint32_t owner, Rect box, float s,
                     const Canvas *canvas, const Event *event, float alpha) {
        auto &page = art_page;
        const bool en = ui::hub_english();
        const auto &db = store.index;
        const auto &live = store.live_prog;
        const float x = box.x + 12*s, y = box.y + 40*s, w = box.w - 24*s;
        auto label = [&](float top, const std::string &text, uint32_t color, float size = 12.f) {
            if (canvas) ui::sdf::label(*canvas, x, y+top*s, size, color, text, w);
        };
        auto button = [&](float top, int i, int n, const std::string &title, bool focus, bool enabled = true) {
            const float step = (w + 4*s)/n;
            Rect rect{x+i*step, y+top*s, step-4*s, 22*s};
            if (canvas) ui::sdf::mini_pill(*canvas, rect, title, focus, alpha, enabled);
            return enabled && event && hit_click(*event, rect);
        };
        auto driver = live.driver_status.find(owner);
        if (!live.valid || !live.in_game || live.is_torna || driver == live.driver_status.end()) {
            page = {};
            label(4, tr("仅本篇已入队御刃者可用", "Requires a joined Driver in the base game"), kDim);
            return;
        }
        const auto &ds = driver->second;
        std::vector<unsigned> types;
        auto collect = [&](unsigned wt) {
            if (!ds.arts.contains(wt) || !db.arts_by_weapon.contains({owner, wt}) ||
                std::find(types.begin(), types.end(), wt) != types.end()) return;
            types.push_back(wt);
        };
        for (auto id : ds.blades)
            if (auto b = live.blade_status.find(id); b != live.blade_status.end()) collect(b->second.weapon_type);
        for (auto &[wt, slots] : ds.arts) collect(wt);
        if (types.empty()) {
            page = {};
            label(4, tr("还没有可管理的武技", "No learned weapon sets"), kDim);
            return;
        }
        auto pos = std::find(types.begin(), types.end(), page.weapon);
        if (pos == types.end()) {
            page = {};
            pos = types.begin();
            page.weapon = *pos;
        }
        const auto wt = page.weapon;
        const auto &slots = ds.arts.at(wt);
        const auto wp = ds.wp.at(wt);
        const auto &group = db.arts_by_weapon.at({owner, wt});
        auto name = [&](unsigned id) {
            auto it = db.driver_arts.find(id);
            return it == db.driver_arts.end() ? std::string("—") : it->second.get(en);
        };
        const auto wi = db.wpn_type_names.find(wt);
        const auto weapon_name = wi != db.wpn_type_names.end() ? wi->second.get(en) : "#" + std::to_string(wt);
        const int index = int(pos - types.begin());
        const auto header = std::to_string(index+1) + "/" + std::to_string(types.size()) + "   " + weapon_name;
        auto arrow = [&](float top, bool next) {
            Rect r{next ? x+w-28*s : x, y+top*s, 28*s, 22*s};
            if (canvas) ui::sdf::mini_pill(*canvas, r, next ? "›" : "‹", false, alpha);
            return event && hit_click(*event, r);
        };
        bool prev = arrow(0, false), next = arrow(0, true);
        if (canvas) ui::sdf::label(*canvas, x+34*s, y+3*s, 13.f, kGold, header, w-68*s);
        if (prev || next || (event && event->action_y)) {
            page = {};
            page.weapon = types[(index + int(types.size()) + (prev ? -1 : 1)) % types.size()];
            return;
        }
        label(26, "WP  " + std::to_string(wp) + tr("    ·    前三项为当前配置", "    ·    First three slots equipped"), kCyan);
        auto learned = [&](uint32_t id) {
            return id && id < ds.art_levels.size() && ds.art_levels[id] >= 1 && ds.art_levels[id] <= 5 &&
                   std::find(group.begin(), group.end(), id) != group.end();
        };
        std::vector<uint32_t> ids;
        for (auto id : slots) {
            if (!learned(id) || std::find(ids.begin(), ids.end(), id) != ids.end()) {
                page.review.reset();
                label(52, tr("配置未解锁或不完整，未开放操作", "Incomplete or locked set"), kDim);
                return;
            }
            ids.push_back(id);
        }
        for (auto id : group)
            if (learned(id) && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        if (ids.size() > 4) { page.review.reset(); return; }
        auto sel = std::find(ids.begin(), ids.end(), page.selected);
        if (sel == ids.end()) { page.selected = ids.front(); sel = ids.begin(); page.compare = 0; }
        auto select = [&](unsigned id) {
            page.selected = id;
            page.compare = 0;
            page.review.reset();
            page.result = Result::Idle;
        };
        if (event && (event->up || event->down || event->mouse_wheel_y)) {
            const int delta = event->up || event->mouse_wheel_y > 0 ? -1 : 1;
            select(ids[(int(sel - ids.begin()) + int(ids.size()) + delta) % ids.size()]);
            return;
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            auto id = ids[i];
            auto slot = i == 3 ? std::string(tr("候补", "Reserve")) : tr("槽 ", "Slot ") + std::to_string(i+1);
            if (button(46 + 24*float(i), 0, 1, slot + "   ·   " + name(id) + "    Lv." +
                       std::to_string(ds.art_levels[id]), page.selected == id)) { select(id); return; }
        }
        const auto id = page.selected;
        const auto &art = db.art_details.at(id);
        const auto rank = ds.art_levels[id];
        const unsigned from = page.compare ? page.compare : std::min<unsigned>(rank, 4);
        const auto &a = art.ranks[from-1], &b = art.ranks[from];
        const bool back = arrow(144, false), forward = arrow(144, true);
        if (back || forward) {
            page.compare = back ? (from == 1 ? 4 : from-1) : (from == 4 ? 1 : from+1);
            page.review.reset();
            return;
        }
        const auto pair = [](unsigned a, unsigned b) { return std::to_string(a) + "→" + std::to_string(b); };
        if (canvas) ui::sdf::label(*canvas, x+33*s, y+147*s, 11.5f, kGold,
            "Lv." + pair(from, from+1) + "   ·   " + art.caption.get(en), w-66*s);
        label(170, tr("倍率 ", "Power ") + pair(a.power, b.power) + tr("%   充能 ", "%   Recast ") +
              pair(a.recast, b.recast) + "   WP " + std::to_string(b.cost), kMint, 11.5f);
        auto effect = [&](float top, unsigned level, const world::DriverArt::Rank &r, uint32_t color) {
            if (!canvas) return;
            const auto &text = r.effect.get(en).empty() ? art.caption.get(en) : r.effect.get(en);
            auto lines = ui::sdf::wrap_two_lines(*canvas, 11.f, "Lv." + std::to_string(level) + "  " +
                                                  (text.empty() ? "—" : text), w, en);
            label(top, lines.first, color, 11.f);
            if (!lines.second.empty()) label(top+13, lines.second, color, 11.f);
        };
        effect(188, from, a, kDim);
        effect(216, from+1, b, kWhite);
        const auto epoch = xc2::inventory::status_epoch();
        const auto cost = rank < 5 ? art.ranks[rank].cost : 0u;
        auto plan = [&](unsigned action) {
            return arts::Plan{epoch, owner, wt, id, rank, wp, action == 3 ? cost : 0u, slots, action};
        };
        const auto now = std::chrono::steady_clock::now();
        if (page.review && (*page.review != plan(page.action) || now > page.until)) {
            page.review.reset();
            page.result = Result::Refused;
            if (event) return;
        }
        const auto state = xc2::inventory::replacement_result();
        const bool ready = epoch && state != Result::Pending;
        if (page.result == Result::Pending) page.result = state;
        auto activate = [&](unsigned action) {
            const auto request = plan(action);
            if (!ready || !request.valid() || (action == 3 && from != rank)) return;
            if (page.review && *page.review == request) {
                page.result = xc2::inventory::submit_arts(request);
                page.review.reset();
                return;
            }
            page.result = Result::Idle;
            page.action = action;
            page.review = request;
            page.until = now + std::chrono::seconds(20);
        };
        if (event && event->action_x) {
            page.review.reset();
            page.action = (page.action + 1) % 4;
            return;
        }
        if (event && event->confirm) { activate(page.action); return; }
        const bool can_upgrade = rank < 5 && from == rank && ready && plan(3).valid();
        if (page.review && page.action < 3) {
            const bool swapping = sel - ids.begin() < 3;
            label(245, std::string(swapping ? tr("互换  ", "Swap  ") : tr("替换  ", "Replace  ")) +
                  name(slots[page.action]) + " → " + name(id), kWarn, 11.5f);
        } else {
            const std::string info = rank >= 5 ? tr("已满级 · 可回看各级效果", "Max level · Review earlier ranks") :
                wp > arts::MaxWP ? tr("WP 超过原版上限，已保护", "WP exceeds retail cap · Upgrade blocked") :
                from != rank ? tr("仅对比 · 切回当前等级可升级", "Compare only · Return to current rank to upgrade") :
                wp < cost ? tr("WP 不足 · 还需 ", "WP short by ") + std::to_string(cost-wp) :
                "WP  " + pair(wp, wp-cost) + "  (−" + std::to_string(cost) + ")";
            label(245, info, can_upgrade ? kMint : kGold, 11.5f);
        }
        for (unsigned i = 0; i < 3; ++i) {
            const bool current = slots[i] == id;
            const auto title = page.review && page.action == i ? tr("确认", "Confirm") :
                                current ? tr("当前", "Active") : tr("放入", "Set");
            if (button(264, i, 3, std::string(title) + " " + std::to_string(i+1),
                       page.action == i, ready && !current)) { activate(i); return; }
        }
        if (button(290, 0, 1, page.review && page.action == 3 ? tr("确认升级 · 自动备份", "Confirm upgrade · Auto backup") :
                rank == 5 ? tr("已满级", "Max level") : tr("升级至 Lv.", "Upgrade to Lv.") + std::to_string(rank+1),
                page.action == 3, can_upgrade)) { activate(3); return; }
        const char *msg = !ready ? tr("等待安全探索状态", "Waiting for safe field state") :
            page.review ? tr("再次确认应用 · 自动备份 · B 取消", "Confirm again · Auto backup · B Cancel") :
            tr("Y 换武器 · ↑↓ 选武技 · X 选操作 · A 确认", "Y Weapon · ↑↓ Art · X Action · A Confirm");
        switch (page.result) {
        case Result::Applied: msg = tr("已应用并核对配置、等级及 WP", "Verified slots, level and WP"); break;
        case Result::NoBackup: msg = tr("备份失败，未执行", "Backup failed · No changes"); break;
        case Result::Refused: msg = tr("状态已变化或操作不可用", "Stale or unavailable"); break;
        case Result::Mismatch: msg = tr("结果异常，请核对配置与备份", "Unexpected result · Check backup"); break;
        case Result::Pending: msg = tr("正在应用…", "Applying…"); break;
        default: break;
        }
        label(318, msg, kCyan, 11.f);
    }

    void reset_picker() {
        art_page = {};
        review.reset();
        replace_index = replace_slot = 0;
        compare_current = false;
        feedback = Result::Idle;
    }
    // Rebuild formatted options only when the live snapshot, selection or safety gate changes.
    using ChoiceKey = std::tuple<uint64_t, uint64_t, uint64_t, uint32_t, int, bool, bool>;
    std::optional<ChoiceKey> choice_key;
    std::vector<Choice> cached_choices;
    std::vector<Choice> choices(const CodexStore &store, uint32_t oid, bool drv, uint64_t epoch) const {
        std::vector<Choice> rows;
        const auto &live = store.live_prog;
        const auto &db = store.index;
        if (!oid || !live.valid || live.is_torna || !live.in_game) return rows;
        const bool en = ui::hub_english();
        if (drv) {
            auto it = live.driver_status.find(oid);
            if (it == live.driver_status.end()) return rows;
            const auto &slots = it->second.pouch;
            const auto &slot = slots[replace_slot];
            if (!slot.unlocked) return rows;
            auto old = db.shops.pouch_items.find(slot.item_id);
            if (slot.item_id && old == db.shops.pouch_items.end()) return rows;
            const std::string current = slot.item_id ? old->second.name.get(en) : tr("空", "Empty");
            for (auto [id, n] : live.owned_pouch) {
                auto item = db.shops.pouch_items.find(id);
                if (!n || item == db.shops.pouch_items.end() ||
                    std::any_of(slots.begin(), slots.end(), [id](auto &v) { return v.item_id == id; })) continue;
                const auto &p = item->second;
                rows.push_back({{epoch, oid, unsigned(replace_slot), id, n, slot.item_id, id, 0},
                    p.name.get(en), current, p.category.get(en) + "  ·  " + std::to_string(p.duration_min) +
                    tr(" 分钟  ·  基础信赖 +", " min  ·  Base trust +") + std::to_string(p.trust), p.effects.get(en)});
                tag_preferences(rows.back(), store, oid, p, en);
            }
        } else {
            auto it = live.blade_status.find(oid);
            if (it == live.blade_status.end()) return rows;
            const auto wt = it->second.weapon_type;
            auto old = db.weapon_stats.find(it->second.wpn_id);
            if (!wt || wt > 38 || old == db.weapon_stats.end()) return rows;
            const auto &a = old->second;
            auto diff = [](int x, int y) { return std::to_string(x) + "→" + std::to_string(y); };
            for (auto [id, n] : live.owned_chips) {
                auto item = db.shops.chips.find(id);
                auto map = db.chip_weapons.find(id);
                if (!n || item == db.shops.chips.end() || map == db.chip_weapons.end()) continue;
                auto wid = map->second[wt - 1];
                auto next = db.weapon_stats.find(wid);
                if (!wid || wid == it->second.wpn_id || next == db.weapon_stats.end()) continue;
                const auto &b = next->second;
                rows.push_back({{epoch, oid, 0, id, n, it->second.wpn_id, wid, wt},
                    item->second.name.get(en), a.name.get(en), b.name.get(en),
                    tr("攻击 ", "ATK ") + diff(a.damage, b.damage) + tr("   暴击 ", "   Crit ") +
                    diff(a.crit_rate, b.crit_rate) + tr("%   格挡 ", "%   Block ") + diff(a.guard_rate, b.guard_rate) + "%"});
            }
        }
        std::sort(rows.begin(), rows.end(), [](const Choice &a, const Choice &b) {
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.plan.item < b.plan.item;
        });
        return rows;
    }

    const std::vector<Choice> &replacement_rows(const CodexStore &store, uint32_t oid, bool drv) {
        const auto epoch = xc2::inventory::status_epoch();
        const ChoiceKey key{store.data_rev, store.state_rev, epoch, oid, replace_slot, drv, ui::hub_english()};
        if (choice_key != key) {
            cached_choices = choices(store, oid, drv, epoch);
            choice_key = key;
        }
        return cached_choices;
    }

    // Shared layout for drawing and hit testing. Confirmation is tied to the complete preview, never a row index.
    void replacement_picker(const CodexStore &store, uint32_t oid, bool drv, Rect box, float y, float s,
                const Canvas *canvas, const Event *event, float alpha) {
        const float x = box.x + 12*s, w = box.w - 24*s, bottom = box.y + box.h;
        auto pill = [&](Rect r, const std::string &name, bool selected) {
            if (canvas) ui::sdf::mini_pill(*canvas, r, name, selected, alpha);
            return event && hit_click(*event, r);
        };
        auto label = [&](float top, const std::string &text, uint32_t color) {
            if (canvas) ui::sdf::label(*canvas, x, top, 12.f, color, text, w);
        };
        if (drv) {
            auto it = store.live_prog.driver_status.find(oid);
            if (it == store.live_prog.driver_status.end()) {
                label(y, tr("该御刃者未入队", "Driver not in party"), kDim);
                return;
            }
            for (int i = 0; i < 3; ++i) {
                auto &slot = it->second.pouch[i];
                auto name = std::string(tr("槽 ", "Slot ")) + std::to_string(i+1);
                if (!slot.unlocked) name += tr(" · 锁定", " · Locked");
                if (pill({x+i*w/3, y, w/3-2*s, 22*s}, name, replace_slot == i)) {
                    reset_picker();
                    replace_slot = i;
                    return;
                }
            }
            y += 28*s;
        }
        const auto &rows = replacement_rows(store, oid, drv);
        const int n = int(rows.size());
        const int vis = std::max(1, int((bottom - y - 188*s)/(25*s)));
        const int idx = std::clamp(replace_index, 0, std::max(0,n-1));
        const int first = std::clamp(idx-vis/2, 0, std::max(0,n-vis));
        const auto now = std::chrono::steady_clock::now();
        const auto state = xc2::inventory::replacement_result();
        const auto result = state == Result::Pending || feedback == Result::Pending ? state : feedback;
        if (review && (now > review_until || !n || rows[idx].plan != *review)) {
            review.reset();
            feedback = Result::Refused;
            if (event) return;
        }
        if (event && !review && (event->up || event->down || event->mouse_wheel_y)) {
            int delta = int(event->down) - int(event->up) + int(event->mouse_wheel_y < 0) - int(event->mouse_wheel_y > 0);
            compare_current = false;
            replace_index = std::clamp(idx + delta, 0, std::max(0,n-1));
            feedback = Result::Idle;
            return;
        }
        if (!n) label(y, tr("没有可替换的库存，或当前目标不可用", "No compatible stock or unavailable target"), kDim);
        for (int i = first; i < std::min(n, first + vis); ++i) {
            const auto &r = rows[i];
            const std::string tag = !r.favorite.empty() ? tr("最爱 · ", "Favorite · ") :
                                    !r.category.empty() ? tr("喜好 · ", "Liked · ") : "";
            if (pill({x,y+(i-first)*25*s,w,23*s}, tag + r.name + "   ×" + std::to_string(r.plan.count), i == idx)) {
                review.reset();
                replace_index = i;
                compare_current = false;
                feedback = Result::Idle;
                return;
            }
        }
        if (n) {
            const auto &r = rows[idx];
            const auto count = std::to_string(r.plan.count) + "→" + std::to_string(r.plan.count - 1);
            label(bottom-184*s, (review ? tr("库存 ", "Stock ") + count :
                  std::to_string(idx+1)+"/"+std::to_string(n))+"   "+r.current+" → "+r.name, kCyan);
            label(bottom-167*s, r.detail, kWhite);
            const bool en = ui::hub_english();
            auto two_lines = [&](float offset, const std::string &text, uint32_t color) {
                if (!canvas) return;
                const auto lines = ui::sdf::wrap_two_lines(*canvas, 11.f, text, w, en);
                ui::sdf::label(*canvas, x, bottom-offset*s, 11.f, color, lines.first, w);
                if (!lines.second.empty())
                    ui::sdf::label(*canvas, x, bottom-(offset-13)*s, 11.f, color, lines.second, w);
            };
            if (drv) {
                two_lines(149, r.effect, kMint);
                label(bottom-120*s, tr("最爱物品  ", "Favorite item  ") + (r.favorite.empty() ? "—" : r.favorite), kGold);
                label(bottom-102*s, tr("喜爱品类  ", "Liked category  ") + (r.category.empty() ? "—" : r.category), kCyan);
            } else {
                label(bottom-150*s, r.effect, kMint);
                const auto &old = store.index.weapon_stats.at(r.plan.before);
                const auto &next = store.index.weapon_stats.at(r.plan.after);
                two_lines(132, tr("当前  ", "Now  ") + chip_effect(old, en), kDim);
                two_lines(104, tr("替换  ", "New  ") + chip_effect(next, en), kGold);
            }
            const bool ready = r.plan.epoch && result != Result::Pending;
            if (!review && drv) {
                label(bottom-71*s, tr("同一物品不能重复放入 · ← → 切换槽位", "No duplicate items · ← → Change slot"), kDim);
            } else if (!review) {
                const auto &db = store.index;
                const auto *candidate = db.weapon_stats.at(r.plan.after).preview(db.showcase);
                const auto *current = db.weapon_stats.at(r.plan.before).preview(db.showcase);
                const bool same = candidate && candidate == current;
                if (!candidate || !current || same) {
                    label(bottom-71*s, same ? tr("两枚晶片的武器外观相同", "Same weapon model")
                          : !candidate ? tr("候选模型不可用", "Preview unavailable")
                                       : tr("预览候选武器 · 不改变幻化", "Previewing candidate · Skin unchanged"), kDim);
                } else if (pill({x, bottom-76*s, w, 22*s}, compare_current
                          ? tr("当前武器 · [N/X] 看候选", "Current · [N/X] Show candidate")
                          : tr("候选武器 · [N/X] 看当前", "Candidate · [N/X] Show current"), compare_current)
                           || (event && event->action_x)) {
                    compare_current = !compare_current;
                    return;
                }
            }
            if (review) {
                label(bottom-71*s, drv ? tr("消耗 1 件，原效果及剩余时间将被覆盖", "Uses one item. Replaces the current effect and timer.")
                                       : tr("消耗 1 枚，旧晶片不会返还", "Uses one chip. The old chip will be lost."), kWarn);
            }
            const bool press = pill({x,bottom-49*s,w,23*s},
                !ready ? tr("等待安全的探索状态", "Waiting for safe field state") :
                review ? tr("确认替换 · 自动备份", "Confirm replacement · Auto backup") :
                         tr("检查替换 · 消耗 1 件", "Review · Uses one item"), review.has_value());
            if (ready && event && (press || event->confirm)) {
                if (review) {
                    feedback = xc2::inventory::submit_replacement(*review);
                    review.reset();
                } else {
                    compare_current = false;
                    review = r.plan;
                    review_until = now + std::chrono::seconds(20);
                    feedback = Result::Idle;
                }
                return;
            }
        }
        const char *msg = tr("↑↓ 选择 · Esc/B 返回", "↑↓ Select · Esc/B Back");
        switch (result) {
        case Result::Pending: msg = tr("正在替换…", "Applying…"); break;
        case Result::Applied: msg = tr("已替换，库存已核对", "Applied and stock verified"); break;
        case Result::NoBackup: msg = tr("备份失败，未替换", "Backup failed. No changes."); break;
        case Result::Refused: msg = tr("条件变化或超时，请重新选择", "Unavailable or expired. Select again."); break;
        case Result::Mismatch: msg = tr("结果异常，请核对物品和备份", "Unexpected result. Check stock and backup."); break;
        default: break;
        }
        label(bottom-20*s, msg, result == Result::Applied ? kMint : kGold);
    }

    // Share geometry between hit testing and painting, including compact viewports.
    static Rect status_button(Rect box, float s, int tab) {
        const float w = (box.w - 80.f*s) / 8.f;
        return {box.x + 12*s + tab*(w + 4*s), box.y + 8*s, w, 24*s};
    }

    using PartyResult = formation::Result;
    struct PartyEditor {
        std::optional<formation::Plan> plan;
        PartyResult result{};
        std::chrono::steady_clock::time_point expires{};
        bool comparing{};
        int scroll{};
    } lineup;

    bool comparison_page(const CodexStore &store, PartyEditor &edit, Rect box, float s,
                         const Canvas *canvas, const Event *event, float alpha) {
        if (!edit.comparing || !edit.plan || edit.result != PartyResult::Review) return false;
        const float x = box.x+12*s, w = box.w-24*s;
        const Rect back{x, box.y+40*s, w, 23*s};
        if (event) {
            if (event->confirm || event->action_y || event->cancel || hit_click(*event, back))
                edit.comparing = false;
            else edit.scroll = std::max(0, edit.scroll + int(event->down) - int(event->up) +
                3*((event->mouse_wheel_y < 0.f) - (event->mouse_wheel_y > 0.f)));
            return true;
        }
        if (!canvas) return true;
        const bool en = ui::hub_english();
        const auto &db = store.index;
        const auto &live = store.live_prog;
        const auto &p = *edit.plan;
        ui::sdf::mini_pill(*canvas, back, tr("‹ 返回确认页  ·  仅预览", "‹ Back to review  ·  Preview only"), true, alpha);
        codex::LiveProgressSnapshot next;
        if (!comparison::project(live, p, next)) {
            ui::sdf::label(*canvas, x, box.y+72*s, 12, kWarn, tr("配置不完整，无法预览", "Incomplete loadout"), w);
            return true;
        }
        const auto a = synergy::analyze(db, live), b = synergy::analyze(db, next);
        std::vector<std::pair<std::string,uint32_t>> lines;
        auto add = [&](std::string text, uint32_t color = kWhite) { lines.emplace_back(std::move(text), color); };
        auto name = [&](unsigned id) { return id ? lookup_person_name(store,id,id<1001,en) : std::string("—"); };
        auto delta = [](auto x, auto y) { return std::to_string(x) + " → " + std::to_string(y); };
        auto elements = [](const auto &r) { return std::count(r.elements.begin(),r.elements.end(),true); };
        add(tr("出战属性  ", "Elements  ") + delta(elements(a),elements(b)) +
            tr("    异刃连击路线  ", "    Paths  ") + delta(a.routes.size(),b.routes.size()), kGold);
        add(tr("从破防连续覆盖  ", "Chain from Break  ") + delta(a.chain_depth,b.chain_depth) + "/4", kCyan);
        if (a.incomplete || b.incomplete || a.unknown_arts || b.unknown_arts)
            add(tr("部分数据不全，仅对比已知配置", "Partial data • known coverage only"), kWarn);
        if (p.change == formation::Change::Members) {
            for (unsigned i = 0; i < 3; ++i)
                if (live.roster.members[i] != next.roster.members[i])
                    add("#" + std::to_string(i+1) + "  " + name(live.roster.members[i]) + " → " + name(next.roster.members[i]));
        } else for (unsigned id : {p.driver, p.source()}) {
            if (!id) continue;
            const auto &old = live.driver_status.at(uint16_t(id)), &now = next.driver_status.at(uint16_t(id));
            auto c1 = blades::driver_class(db,live,old), c2 = blades::driver_class(db,next,now);
            add(name(id) + "   " + (c1 ? c1->get(en) : "—") + " → " + (c2 ? c2->get(en) : "—"), kGold);
            if (old.lead_blade != now.lead_blade)
                add(tr("首发  ", "Lead  ") + name(old.lead_blade) + " → " + name(now.lead_blade));
        }
        std::string roles;
        for (uint8_t i=1; i<=3; ++i)
            roles += std::string(role_name(i,en)) + " " + delta(a.roles[i],b.roles[i]) + "   ";
        add(roles);
        const char *stages[] = {tr("破防","Break"),tr("倒地","Topple"),tr("浮空","Launch"),tr("猛击","Smash")};
        auto providers = [&](const auto &sources) {
            std::string text;
            for (auto src : sources) {
                if (!text.empty()) text += ", ";
                text += name(src.driver) + "/" + name(src.blade);
            }
            return text.empty() ? std::string("—") : text;
        };
        for (int i=0; i<4; ++i) {
            const auto left = providers(a.equipped[i]), right = providers(b.equipped[i]);
            if (left == right) continue;
            add(std::string(stages[i]) + "   " + left + " → " + right, b.equipped[i].empty() ? kWarn : kMint);
        }
        for (uint8_t i=1; i<=8; ++i)
            if (a.elements[i] != b.elements[i])
                add(std::string(b.elements[i] ? "+ " : "- ") + element_name(i,en), b.elements[i] ? kMint : kWarn);
        const auto fa = field::analyze(db,live), fb = field::analyze(db,next);
        add(tr("场景技能  ·  累计达标行  ", "Field checks  ") + delta(fa.passed,fb.passed), kGold);
        for (const auto &[id, skill] : fa.skills) {
            const auto it = fb.skills.find(id);
            const auto total = it == fb.skills.end() ? 0 : it->second.total;
            if (total != skill.total)
                add((db.field_names.contains(id) ? db.field_names.at(id).get(en) : "#"+std::to_string(id)) +
                    "  " + delta(skill.total,total), total > skill.total ? kMint : kWarn);
        }
        auto routes = [&](const auto &from, const auto &other, bool gain) {
            for (const auto &path : from.routes) {
                if (std::find(other.routes.begin(),other.routes.end(),path) != other.routes.end()) continue;
                add(std::string(gain ? "+ " : "- ") + element_name(path[0],en) + " → " +
                    element_name(path[1],en) + " → " + element_name(path[2],en), gain ? kMint : kWarn);
            }
        };
        routes(b,a,true);
        routes(a,b,false);
        const int n = int(lines.size()), vis = std::max(1,int((box.h/s-96)/19));
        edit.scroll = std::clamp(edit.scroll,0,std::max(0,n-vis));
        for (int i=0; i<vis && edit.scroll+i<n; ++i) {
            const auto &[text,color] = lines[edit.scroll+i];
            ui::sdf::label(*canvas,x,box.y+(70+i*19)*s,12,color,text,w-6*s);
        }
        if (n>vis) ui::sdf::scrollbar(*canvas,{x+w-3*s,box.y+70*s,3*s,vis*19*s},vis,n,edit.scroll,alpha,{});
        ui::sdf::label(*canvas,x,box.y+box.h-21*s,11,kDim,
            tr("上下滚动 · 确认返回 · 原确认时限仍有效", "Scroll · OK returns · Original timeout applies"),w);
        return true;
    }



    static const char *party_message(PartyResult result) {
        switch (result) {
        case PartyResult::Applied: return tr("已核对阵容、队长及异刃配置", "Party, leader and Blades verified");
        case PartyResult::Pending: return tr("等待原生编成完成…", "Waiting for the game…");
        case PartyResult::Mismatch: return tr("未能核实，请先检查原生菜单", "Unverified. Check native menu first");
        case PartyResult::NoBackup: return tr("备份失败，未提交", "Backup failed. No changes");
        case PartyResult::Refused: return tr("状态变化或请求失效，请重新选择", "State changed. Select again");
        case PartyResult::Busy: return tr("场景或任务忙，请稍后再试", "Field or task busy. Try later");
        case PartyResult::Locked: return tr("剧情限制，暂不能更换队长", "Leader locked by story");
        case PartyResult::MenuOpen: return tr("请退出原生菜单，回到大地图再操作", "Close the game menu and return to the field");
        case PartyResult::PositionUnverified: return tr("配置已生效，请核对现场位置", "Applied. Check field position");
        case PartyResult::NoPosition: return tr("无法定位操控角色，未提交", "No field position. No changes");
        default: return "";
        }
    }

    void party_page(const CodexStore &store, uint32_t owner, Rect box, float s,
                    const Canvas *canvas, const Event *event, float alpha) {
        const auto &live = store.live_prog;
        const auto &party = live.roster;
        const auto &ids = party.members;
        const bool en = ui::hub_english();
        const float x = box.x + 12*s, w = box.w - 24*s, cw = (w - 8*s)/3;
        auto label = [&](float y, uint32_t color, const std::string &str) {
            if (canvas) ui::sdf::label(*canvas, x, box.y + y*s, 12.f, color, str, w);
        };
        if (!live.valid || live.is_torna || std::none_of(ids.begin(), ids.end(), [](auto id){ return id != 0; })) {
            label(48, kDim, tr("暂无本篇队伍数据", "Base game party unavailable"));
            return;
        }
        auto name = [&](uint32_t id, bool driver) {
            return id ? lookup_person_name(store, id, driver, en) : std::string("—");
        };
        auto member_box = [&](int i) -> Rect {
            return {x + (i%3)*(cw + 4*s), box.y + (i < 3 ? 60 : 106 + (i/3-1)*26)*s, cw, 23*s};
        };
        int last = 9;
        while (last >= 3 && !ids[last]) --last;
        const float y = 113.f + 26.f*std::max(1, last/3);
        const Rect primary{x, box.y+(y+154)*s, (w-6*s)*.5f, 24*s};
        Rect secondary{x+primary.w+6*s, primary.y, primary.w, primary.h};
        const bool menu_open = xc2::inventory::formation_menu_open();
        const auto epoch = live.in_game && !menu_open ? xc2::inventory::status_epoch() : 0;
        const auto now = std::chrono::steady_clock::now();
        const auto pos = owner ? unsigned(std::find(ids.begin(), ids.end(), owner)-ids.begin()) : 10u;
        const bool selectable = pos < ids.size() && epoch && party.editable();
        if (lineup.result == PartyResult::Pending) lineup.result = xc2::inventory::formation_result();
        if (!menu_open && lineup.result == PartyResult::MenuOpen) lineup.result = PartyResult::Idle;
        if (lineup.plan && (lineup.plan->before != party || lineup.plan->epoch != epoch ||
                            now > lineup.expires || (lineup.result == PartyResult::Review && pos != lineup.plan->from))) {
            lineup = {};
            lineup.result = PartyResult::Refused;
            if (event) return;
        }
        const bool staged = lineup.result == PartyResult::Review && lineup.plan;
        if (comparison_page(store, lineup, box, s, canvas, event, alpha)) return;
        const Rect compare{secondary.x, secondary.y, (secondary.w-4*s)/2, secondary.h};
        if (staged) {
            secondary.x += compare.w+4*s;
            secondary.w = compare.w;
            if (event && (event->action_y || hit_click(*event, compare))) {
                lineup.comparing = true;
                lineup.scroll = 0;
                return;
            }
        }
        const bool moving = lineup.plan && !staged;
        const bool pair = moving && selectable && lineup.plan->from != pos && (lineup.plan->from < 3 || pos < 3);
        const bool can_start = selectable && lineup.result != PartyResult::Pending && (!moving || pair);
        if (event) {
            const auto &e = *event;
            if (lineup.result == PartyResult::Pending) return;
            const bool main = e.confirm || hit_click(e, primary);
            const bool alt = e.action_x || hit_click(e, secondary);
            if (alt && lineup.plan) { lineup = {}; return; }
            if (staged) {
                if (main) {
                    lineup.result = xc2::inventory::submit_formation(*lineup.plan);
                    lineup.plan.reset();
                }
                return;
            }
            if ((main && can_start) || (alt && selectable && pos)) {
                if (!moving && !alt) {
                    lineup.plan = formation::Plan{epoch, party, pos, pos};
                    lineup.result = PartyResult::Idle;
                } else {
                    const formation::Plan p{epoch, party, pos, alt ? 0u : lineup.plan->from};
                    lineup = {};
                    if (p.valid()) {
                        lineup.plan = p;
                        lineup.result = PartyResult::Review;
                    } else lineup.result = p.locked() ? PartyResult::Locked : PartyResult::Refused;
                }
                lineup.expires = now + std::chrono::seconds(20);
                return;
            }
            auto preview = [&](uint16_t id) {
                for (const auto &d : store.index.showcase.drivers)
                    if (d.id == id && store.driver_unlock(d).unlocked)
                        return select_character_by_id(id, true);
                return false;
            };
            const int count = static_cast<int>(ids.size());
            for (int i = 0; i < count; ++i) {
                if (ids[i] && hit_click(e, member_box(i))) {
                    preview(ids[i]);
                    return;
                }
            }
            const int step = (e.down || e.mouse_wheel_y < 0) - (e.up || e.mouse_wheel_y > 0);
            if (step) {
                int i = static_cast<int>(std::find(ids.begin(), ids.end(), owner) - ids.begin());
                if (i == count) i = step > 0 ? -1 : 0;
                for (int n = 0; n < count; ++n) {
                    i = (i + step + count) % count;
                    if (ids[i] && preview(ids[i])) break;
                }
            }
            return;
        }
        const auto &c = *canvas;
        const bool driver = party.leader_kind == 3;
        const auto leader = driver || party.leader_kind == 4 ? name(party.leader_id, driver) : "—";
        label(40, kGold, std::string(tr("出战   ·   队长  ", "Active   ·   Leader  ")) + leader +
              (live.in_game ? "" : tr("   ·   存档", "   ·   Save")));
        label(87, kCyan, tr("待命", "Reserve"));
        if (last < 3) label(108, kDim, tr("无待命成员", "No reserves"));
        for (int i = 0; i <= std::max(2, last); ++i) {
            const auto id = ids[i];
            ui::sdf::mini_pill(c, member_box(i), std::to_string(i+1) + "  " + name(id, true),
                               id && id == owner, alpha, id != 0);
        }
        if (staged) {
            const auto &p = *lineup.plan;
            const auto next = p.target();
            label(y, kGold, tr("确认编成变更", "Review formation"));
            label(y+23, kWhite, name(ids[p.from], true) + "  ↔  " + name(ids[p.to], true));
            label(y+47, kCyan, std::string(tr("队长  ", "Leader  ")) + name(next[0], true));
            label(y+70, kMint, std::string(tr("出战  ", "Active  ")) + name(next[0], true) + " / " +
                  name(next[1], true) + " / " + name(next[2], true));
            label(y+100, kDim, tr("确认前自动备份磁盘存档", "Auto-backup of disk save before applying"));
            label(y+120, kWarn, tr("不含未存档进度  ·  20 秒内确认", "Unsaved progress excluded  ·  20 s"));
            ui::sdf::mini_pill(c, primary, tr("确认应用", "Apply"), true, alpha);
            ui::sdf::mini_pill(c, compare, tr("Y 对比", "Y Diff"), false, alpha);
            ui::sdf::mini_pill(c, secondary, tr("取消", "Cancel"), false, alpha);
            return;
        }
        if (menu_open) {
            label(y+131, kWarn, party_message(PartyResult::MenuOpen));
        } else if (*party_message(lineup.result)) {
            label(y+131, lineup.result == PartyResult::Applied ? kMint : kWarn, party_message(lineup.result));
        } else if (moving) {
            label(y+131, kGold, name(ids[lineup.plan->from], true) +
                  tr("  ↔  请选择另一名成员", "  ↔  Select another member"));
        } else if (!live.in_game || !epoch) {
            label(y+131, kDim, tr("仅本篇自由探索时可编辑", "Edit in the base game field"));
        } else if (!party.editable()) {
            label(y+131, kWarn, party.leader_kind == 4
                ? tr("请先切回御刃者领队", "Switch to a Driver leader first")
                : tr("特殊队形或配置不一致，仅可查看", "Special or inconsistent party. Read only"));
        } else label(y+131, kDim, tr("上下 / 点击选人  ·  确认键交换  ·  X 设队长", "Select ↑↓   Confirm: swap   X: lead"));
        ui::sdf::mini_pill(c, primary, moving ? tr("预览交换", "Review swap") : tr("交换位置", "Swap"),
                           can_start, alpha, can_start);
        ui::sdf::mini_pill(c, secondary, moving ? tr("取消", "Cancel") : tr("设为队长", "Set leader"),
                           false, alpha, moving || (selectable && pos != 0));
        auto it = live.driver_status.find(static_cast<uint16_t>(owner));
        if (!owner || it == live.driver_status.end() || std::find(ids.begin(), ids.end(), owner) == ids.end()) {
            label(y, kDim, tr("选择队伍中的御刃者查看属性", "Select a party Driver to inspect"));
            return;
        }
        const auto &ds = it->second;
        label(y, kGold, name(owner, true) + "   Lv." + (ds.level ? std::to_string(ds.level) : "—") +
              tr("   ·   基础属性", "   ·   Base stats"));
        // Fixed reference scales across Drivers, not caps on the displayed values.
        struct Stat { const char *cn, *en; float scale; uint32_t color; };
        static constexpr Stat stats[] = {
            {"HP", "HP", 10000, 0x61DAB4FFu}, {"力量", "Str", 500, 0xFF8A65FFu},
            {"以太力", "Ether", 500, 0x81C8FFFFu}, {"灵巧", "Dex", 500, 0x8CE88CFFu},
            {"敏捷", "Agi", 500, 0xFFE066FFu}, {"运气", "Luck", 500, 0xD59BFFFFu}
        };
        const float col = (w - 12*s)/2;
        for (int i = 0; i < 6; ++i) {
            const float bx = x + (i%2)*(col+12*s), by = box.y + (y+22+19*(i/2))*s;
            const auto &st = stats[i];
            const auto value = ds.base_stats[i];
            ui::sdf::label(c, bx, by, 11.5f, kDim, en ? st.en : st.cn, 39*s);
            ui::sdf::stat_bar(c, bx+40*s, by+4*s, col-81*s, 7*s, value/st.scale, st.color, alpha);
            ui::sdf::label(c, bx+col-37*s, by, 11.5f, kWhite, ds.level ? std::to_string(value) : "—", 37*s);
        }
        label(y+82, kCyan, std::string(tr("出战异刃   ·   首发  ", "Blades   ·   Lead  ")) + name(ds.lead_blade, false));
        for (int i = 0; i < 3; ++i) {
            const auto id = ds.blades[i];
            ui::sdf::label(c, x+i*(cw+4*s), box.y+(y+104)*s, 12.f,
                           !id ? kDim : id == ds.lead_blade ? kGold : kWhite,
                           std::to_string(i+1) + "  " + name(id, false), cw);
        }
    }

    struct BladePage {
        uint16_t driver{}, selected{};
        uint32_t source{};
        int focus{};
        blades::Filter filter{};
        PartyEditor edit{};
        unsigned cursor{};
    } blade_page;

    static const char *blade_block(formation::Block block) {
        using B = formation::Block;
        switch (block) {
        case B::NoProtocol: return tr("没有超频道具", "No Overdrive Protocol");
        case B::Equipped: return tr("请先卸下或归还，再超频", "Disengage or return before Overdrive");
        case B::MasterDriver: return tr("觉醒后的莱克斯可借用，请选择其他目标", "Master Driver Rex can borrow instead");
        case B::LockedSlot: return tr("尚未解锁", "Slot locked");
        case B::Story: return tr("剧情保护，未确认可卸下", "Story release not verified");
        case B::Special: return tr("特殊形态或身份受保护", "Protected form or identity");
        case B::Last: return tr("须保留一把有效异刃", "Must keep one Blade");
        case B::Bond: return tr("调谐者或借用状态不符", "Bond or loan mismatch");
        case B::SourceLead: return tr("请先为原使用者更换首发", "Change the source Driver's lead first");
        case B::SourceLast: return tr("原使用者须保留一把异刃", "Source must keep one Blade");
        case B::DualNia: return tr("双身份存档 · 保留当前配置", "Both Nia forms present · protected");
        case B::Dromarch: return tr("请先归还白虎并确认可用", "Return Dromarch first");
        case B::Leader: return tr("请先让其他御刃者领队", "Choose another party leader first");
        case B::Awakening: return tr("莱克斯尚未解锁借用", "Rex cannot borrow yet");
        case B::Unavailable: return tr("派遣、恢复标记或记录异常", "Dispatch, restore or data conflict");
        case B::Invalid: return tr("不可选", "Unavailable");
        default: return tr("可选", "Available");
        }
    }

    static const char *blade_reason(blades::State state) {
        using S = blades::State;
        switch (state) {
        case S::Equipped: return tr("当前御刃者已配置", "Engaged by this Driver");
        case S::Linked: return tr("圣杯特殊形态 · 非独立常规槽", "Aegis form · not a separate normal slot");
        case S::Candidate: return tr("初筛候选 · 换入前仍需原生校验", "Candidate · native swap checks still required");
        case S::Cross: return tr("莱克斯借用 · 保留原调谐者", "Rex loan · original bond retained");
        case S::Transfer: return tr("转移后原槽留空", "Transfer leaves the source slot empty");
        case S::Reclaim: return tr("从莱克斯收回并绑定", "Reclaim from Rex");
        case S::Busy: return tr("其他御刃者已绑定 · 暂不支持转移", "Engaged elsewhere · no transfer");
        case S::Merc: return tr("在佣兵团名单中 · 需核对派遣状态", "Merc group member · check dispatch status");
        case S::Away: return tr("特殊状态 · 暂不列入候选", "Special status · excluded from candidates");
        case S::Poppi: return tr("虎与花有专属配置限制", "Tora and Poppi have exclusive slots");
        case S::Unbound: return tr("尚无调谐者 · 需检查专属条件", "No bond · special checks required");
        case S::Bond: return tr("调谐限制 · 非该御刃者的异刃", "Bonded to a different Driver");
        case S::RexStory: return tr("当前剧情未满足借用条件", "Cross-bond story condition not met");
        case S::Nia: return tr("尼娅身份切换 · 需单独处理", "Nia form change handled separately");
        case S::Special: return tr("剧情或联动配置 · 需单独处理", "Story or linked configuration");
        default: return tr("归属或配置待核对", "Check bond and engagement");
        }
    }

    void blade_roster_page(const CodexStore &store, uint32_t owner, bool drv, Rect box, float s,
                           const Canvas *canvas, const Event *event, float alpha) {
        const auto &live = store.live_prog;
        const auto &idx = store.index;
        const bool en = ui::hub_english();
        auto &page = blade_page;
        const float w = box.w/s-24, h = box.h/s;
        auto rect = [&](float x, float y, float width, float height = 22.f) -> Rect {
            return {box.x+(12+x)*s, box.y+y*s, width*s, height*s};
        };
        auto label = [&](float x, float y, float width, uint32_t color, const std::string &text) {
            const auto r = rect(x,y,width);
            if (canvas) ui::sdf::label(*canvas, r.x, r.y, 11.5f, color, text, r.w);
        };
        auto click = [&](Rect r) { return event && hit_click(*event, r); };
        auto driver_name = [&](uint16_t id) {
            return id ? lookup_person_name(store, id, true, en) : std::string("—");
        };
        auto blade_name = [&](uint16_t id) {
            if (!id) return std::string("—");
            if (id >= 1197) {
                for (const auto &b : live.live_common_blades) {
                    if (id == b.id) {
                        if (b.name_id) {
                            const auto nit = idx.common_blade_names.find(b.name_id);
                            if (nit != idx.common_blade_names.end() && !nit->second.get(en).empty())
                                return nit->second.get(en);
                        }
                        if (!b.name.empty()) return b.name;
                    }
                }
            } else {
                for (const auto &b : idx.showcase.blades)
                    if (b.id == id && b.group != world::BladeGroup::Common) return b.name.get(en);
                const auto it = idx.blade_names.find(id);
                if (it != idx.blade_names.end() && !it->second.get(en).empty()) return it->second.get(en);
            }
            return "#" + std::to_string(id);
        };
        auto weapon = [&](uint8_t id) {
            auto it = idx.wpn_type_names.find(id);
            return it != idx.wpn_type_names.end() && !it->second.get(en).empty() ?
                it->second.get(en) : id ? "#" + std::to_string(id) : std::string("—");
        };
        const auto &ids = live.roster.members;
        auto present = [&](uint16_t id) {
            return id && id < live.roster.gear.size() && live.driver_status.contains(id) && std::find(ids.begin(), ids.end(), id) != ids.end();
        };
        uint16_t did = drv ? uint16_t(owner) : 0;
        if (!drv) {
            const auto it = live.blade_status.find(uint16_t(owner));
            if (it != live.blade_status.end())
                did = present(it->second.owner_driver) ? it->second.owner_driver : it->second.bonded_driver;
        }
        if (!present(did)) {
            const auto first = std::find_if(ids.begin(), ids.end(), present);
            did = first == ids.end() ? 0 : *first;
        }
        if (!live.valid || live.is_torna || !did) {
            label(0, 48, w, kDim, tr("暂无本篇队伍数据", "Base game party unavailable"));
            return;
        }
        const auto &ds = live.driver_status.at(did);
        if (page.driver != did || (!drv && page.source != owner)) {
            const bool pending = page.edit.result == PartyResult::Pending;
            page = {};
            if (pending) page.edit.result = PartyResult::Pending;
            page.driver = did;
            page.source = owner;
            page.selected = !drv ? uint16_t(owner) : ds.lead_blade;
        }
        auto &edit = page.edit;
        const auto &party = live.roster;
        const bool menu_open = xc2::inventory::formation_menu_open();
        const auto epoch = live.in_game && !menu_open ? xc2::inventory::status_epoch() : 0;
        const bool relaxed = xc2::inventory::blade_relaxed(epoch);
        const auto now = std::chrono::steady_clock::now();
        if (edit.result == PartyResult::Pending) edit.result = xc2::inventory::formation_result();
        if (!menu_open && edit.result == PartyResult::MenuOpen) edit.result = PartyResult::Idle;
        if (edit.plan && (edit.plan->epoch != epoch || edit.plan->before != party ||
                          edit.plan->native_relaxed != relaxed || now > edit.expires)) {
            edit = {};
            edit.result = PartyResult::Refused;
            if (event) return;
        }
        if (comparison_page(store, edit, box, s, canvas, event, alpha)) return;
        const Rect next = rect(0, 39, w*.38f);
        if (!edit.plan && (click(next) || (event && event->action_y))) {
            const auto at = std::find(ids.begin(), ids.end(), did)-ids.begin();
            for (size_t n = 1; n <= ids.size(); ++n) {
                const auto id = ids[(at+n)%ids.size()];
                if (!present(id)) continue;
                for (const auto &d : idx.showcase.drivers)
                    if (d.id == id && store.driver_unlock(d).unlocked && select_character_by_id(id, true)) return;
            }
            return;
        }
        if (canvas) ui::sdf::mini_pill(*canvas, next, driver_name(did)+"  ›", true, alpha);
        const auto *job = blades::driver_class(idx, live, ds);
        label(w*.4f, 43, w*.6f, kGold, std::string(tr("职业  ", "Class  ")) + (job ? job->get(en) : "—"));
        using Change = formation::Change;
        const bool review_blades = edit.plan && edit.result == PartyResult::Review;
        const bool picking = edit.plan && !review_blades;
        auto action_name = [](const formation::Plan &p) {
            if (p.change == Change::Recall) return tr("撤销派遣","Recall team");
            if (p.change == Change::Overdrive) return tr("超频","Overdrive");
            if (p.change == Change::Aegis) return p.before.aegis_form ? tr("切换为焰","Switch to Pyra") : tr("切换为光","Switch to Mythra");
            if (p.change == Change::Linked) return tr("切换形态","Change form");
            if (p.change == Change::NiaBlade) return tr("转为异刃","Become Blade");
            if (p.change == Change::NiaDriver) return tr("转为御刃者","Become Driver");
            const bool first = p.change == Change::EngageLead;
            if (p.borrowing()) return first ? tr("借用并首发","Borrow as lead") : tr("借用","Borrow");
            if (p.source() && !formation::free_engage(p.incoming))
                return first ? tr("收回并首发","Reclaim as lead") : tr("收回","Reclaim");
            if (p.source()) return first ? tr("转移并首发","Transfer as lead") : tr("转移绑定","Transfer");
            if (p.binding()) return first ? tr("绑定并首发","Engage as lead") : tr("绑定","Engage");
            if (p.change == Change::Remove)
                return p.returning(p.to) ? tr("归还至闲置","Return to idle") : tr("卸下","Disengage");
            if (p.change == Change::SwapBlades) return tr("交换（保留首发）","Swap (keep lead)");
            return tr("设为首发","Set lead");
        };
        auto slot_target = [&](unsigned i) {
            auto p = *edit.plan;
            p.to = i;
            return p;
        };
        if (picking && event && (event->up || event->down)) {
            for (int n = 0; n < 3; ++n) {
                page.cursor = (page.cursor + (event->down ? 1 : 2)) % 3;
                if (slot_target(page.cursor).valid()) break;
            }
        }
        const float sw = (w-8)/3;
        for (int i = 0; i < 3; ++i) {
            const auto id = ds.blades[i];
            const Rect r = rect(i*(sw+4), 66, sw);
            const bool target = picking && slot_target(i).valid();
            if (target && (click(r) || (event && event->confirm && page.cursor == unsigned(i)))) {
                edit.plan->to = i;
                edit.result = PartyResult::Review;
                return;
            }
            if (id && !edit.plan && click(r)) {
                page.filter = {};
                page.selected = id;
                if (edit.result != PartyResult::Pending) edit.result = PartyResult::Idle;
                page.focus = 0;
                return;
            }
            const auto visible_id = did == 1 && id == 1001 && party.aegis_form ? uint16_t(1002) : id;
            const auto title = id ? blade_name(visible_id) : std::string(i < live.unlocked_slots ?
                                tr("空", "Empty") : tr("未解锁", "Locked"));
            if (canvas) ui::sdf::mini_pill(*canvas, r, std::to_string(i+1)+"  "+title,
                                           picking ? target && page.cursor == unsigned(i) : id && visible_id == ds.lead_blade,
                                           alpha, picking ? target : id != 0);
        }
        std::string lead = std::string(tr("首发  ", "Lead  ")) + blade_name(ds.lead_blade);
        if (did == 1) {
            const auto &extra = live.roster.gear[1].blades;
            lead += std::string(tr("    特殊槽  ", "    Extra  ")) + blade_name(extra[3]) + " / " + blade_name(extra[4]);
        }
        label(0, 93, w, kCyan, lead);

        if (edit.plan) {
            const auto &p = *edit.plan;
            const auto &old = party.gear[did];
            if (picking) {
                label(0,122,w,kGold,blade_name(p.binding() ? p.incoming : old.blades[p.from]) +
                      tr("  ·  请选择目标槽", "  ·  Pick target slot"));
                label(0,146,w,kWhite,tr("点击上方槽位或 ↑↓ 选择并确认", "Click a slot or use Up/Down + OK"));
                for (unsigned i = 0; i < 3; ++i) {
                    const auto option = slot_target(i);
                    label(0,174+i*24,w,option.valid() ? kMint : kDim,
                          std::to_string(i+1)+"  "+blade_name(old.blades[i])+"  ·  "+blade_block(option.check()));
                }
            } else {
                label(0,119,w,kGold,(p.direct() ? blade_name(p.incoming) : driver_name(p.identity() ? 2 : did)) +
                      "  ·  " + action_name(p));
                if (p.change == Change::Recall) {
                    const auto team = party.squad(p.incoming);
                    label(0,144,w,kWarn,std::string(tr("撤销整个佣兵团任务 #","Cancel Merc Mission #"))+
                          std::to_string(party.missions[team]));
                    for (unsigned i = 0; i < 6; ++i) {
                        const auto id = party.mercs[6*team+i];
                        if (id) label((i%2)*w/2,166+(i/2)*19,w/2,kWhite,blade_name(id));
                    }
                    label(0,231,w,kWarn,tr("全队归还，本次进度和奖励将丢失","All return. Progress and rewards lost"));
                } else if (p.change == Change::Overdrive) {
                    label(0,150,w,kWhite,driver_name(party.record(p.incoming)->bond)+"  →  "+driver_name(did));
                    label(0,177,w,kGold,std::string(tr("超频道具  ","Overdrive Protocol  "))+
                          std::to_string(party.overdrives)+"  →  "+std::to_string(party.overdrives-1));
                    label(0,205,w,kWarn,tr("永久更改调谐者，消耗 1 个道具","Changes bond and consumes 1 Protocol"));
                    const bool pair = p.incoming == 1113 || p.incoming == 1114;
                    label(0,231,w,kWhite,pair ? tr("两个联动形态一同转移","Both forms transfer together") :
                          tr("异刃保持闲置，可再选择绑定","Blade stays idle until engaged"));
                } else if (p.identity()) {
                    const bool blade = p.change == Change::NiaBlade;
                    label(0,148,w,kWarn,blade ? tr("尼娅退出队伍，解除她的全部绑定", "Nia leaves the party and releases all Blades")
                                               : tr("异刃尼娅离开，御刃者尼娅归队", "Blade Nia leaves and Driver Nia returns"));
                    if (blade) {
                        for (unsigned i = 0; i < 3; ++i)
                            label(0,171+i*18,w,kWhite,std::to_string(i+1)+"   "+blade_name(old.blades[i])+"  →  —");
                    } else {
                        label(0,174,w,kWhite,tr("白虎将由尼娅重新绑定", "Dromarch will rejoin Nia"));
                        label(0,196,w,kWhite,tr("旧配置不会自动恢复", "Previous slots are not restored"));
                    }
                    label(0,232,w,kWarn,tr("原生身份切换可能调整队伍顺序", "The game may reorder the party"));
                } else {
                    const auto g = p.blade_target();
                    for (unsigned i = 0; i < 3; ++i)
                        label(0,140+i*18,w,g.blades[i] == old.blades[i] ? kWhite : kGold,
                              std::to_string(i+1)+"   "+blade_name(old.blades[i])+"  →  "+blade_name(g.blades[i]));
                    if (p.change == Change::Aegis)
                        label(0,196,w,kMint,blade_name(p.before.aegis_form ? 1002 : 1001)+"  →  "+
                              blade_name(p.before.aegis_form ? 1001 : 1002));
                    else if (p.source()) {
                        const auto src = p.source();
                        const auto changed = p.source_target();
                        codex::DriverLiveStatus from{};
                        std::copy_n(changed.blades.begin(),3,from.blades.begin());
                        const auto *job_after = blades::driver_class(idx,live,from);
                        label(0,196,w,kMint,driver_name(uint16_t(src))+" #"+std::to_string(p.source_slot()+1)+
                              tr(" 留空 · 职业变为 ", " emptied · ")+(job_after ? job_after->get(en) : "—"));
                    } else if (p.replacing() && p.returning(p.to)) {
                        label(0,196,w,kMint,blade_name(old.blades[p.to])+tr(" 归还至闲置 · ", " returned · ")+
                              driver_name(old.bonded[p.to]));
                    } else if (p.borrowing()) {
                        label(0,196,w,kMint,tr("保留调谐者 · ", "Bond retained · ")+driver_name(p.input()->bond));
                    } else if ((p.replacing() && (formation::free_engage(p.incoming) || formation::free_engage(old.blades[p.to]))) ||
                        (p.change == Change::SwapBlades &&
                         (formation::free_engage(old.blades[p.from]) || formation::free_engage(old.blades[p.to]))))
                        label(0,198,w,kMint,tr("自由异刃随绑定更新调谐者", "Free Blade bonds follow engagement"));
                    label(0,217,w,kCyan,std::string(tr("首发  ", "Lead  "))+blade_name(ds.lead_blade)+
                          "  →  "+blade_name(g.blades[g.slot]));
                    codex::DriverLiveStatus preview{};
                    std::copy_n(g.blades.begin(), 3, preview.blades.begin());
                    const auto *next_job = blades::driver_class(idx, live, preview);
                    label(0,236,w,kGold,std::string(tr("职业  ","Class  "))+(job ? job->get(en) : "—")+
                          "  →  "+(next_job ? next_job->get(en) : "—"));
                }
                label(0,255,w,kWarn,tr("备份仅含磁盘存档，未保存进度不在内", "Disk backup excludes unsaved progress"));
                const bool can_compare = comparison::supported(p);
                const auto apply = rect(0,275,can_compare ? w*.6f : w);
                if (can_compare) {
                    const auto compare = rect(w*.6f+4,275,w*.4f-4);
                    if (canvas) ui::sdf::mini_pill(*canvas,compare,tr("Y 对比", "Y Compare"),false,alpha);
                    if (click(compare) || (event && event->action_y)) {
                        edit.comparing = true;
                        edit.scroll = 0;
                        return;
                    }
                }
                if (canvas) ui::sdf::mini_pill(*canvas,apply,tr("确认应用", "Apply changes"),true,alpha);
                if (click(apply) || (event && event->confirm)) {
                    edit.result = xc2::inventory::submit_formation(p);
                    edit.plan.reset();
                    page.focus = 0;
                    return;
                }
            }
            const auto back = rect(0,310,w);
            if (canvas) ui::sdf::mini_pill(*canvas,back,tr("取消", "Cancel"),false,alpha);
            if (click(back)) edit = {};
            return;
        }

        auto rows = blades::collect(idx, live, did);
        auto &f = page.filter;
        const char *scopes[] = {tr("全部", "All"), tr("初筛候选", "Candidates"),
                                tr("已配置", "Engaged"), tr("未配置", "Idle")};
        const std::string filters[] = {scopes[f.scope], f.role ? role_name(f.role,en) : tr("定位", "Role"),
            f.element ? element_name(f.element,en) : tr("属性", "Element"),
            f.weapon ? weapon(f.weapon) : tr("武器", "Weapon")};
        const float edges[] = {0, .26f, .45f, .66f, 1};

        for (int i = 0; i < 4; ++i) {
            const Rect r = rect(w*edges[i], 112, w*(edges[i+1]-edges[i])-3);
            if (click(r) || (event && event->confirm && i == page.focus)) {
                page.focus = i;
                if (!i) f.scope = (f.scope+1)%4;
                if (i == 1) f.role = (f.role+1)%4;
                if (i == 2) f.element = (f.element+1)%9;
                if (i == 3) {
                    uint8_t next_type = 0;
                    for (const auto &row : rows)
                        if (row.weapon > f.weapon && (!next_type || row.weapon < next_type)) next_type = row.weapon;
                    f.weapon = next_type;
                }
                page.selected = 0;
                return;
            }
            if (canvas) ui::sdf::mini_pill(*canvas, r, filters[i], i == page.focus, alpha);
        }
        std::erase_if(rows, [&](const auto &row) { return !f.accepts(row); });
        const int count = int(rows.size());
        const int visible = std::max(1, int((h-261)/22));
        const auto found = std::find_if(rows.begin(), rows.end(), [&](const auto &r){return r.id == page.selected;});
        int sel = found == rows.end() ? 0 : int(found-rows.begin());
        if (event && count) {
            const int step = (event->down || event->mouse_wheel_y < 0) - (event->up || event->mouse_wheel_y > 0);
            sel = (sel+step+count)%count;
        }
        const int start = std::clamp(sel-visible/2, 0, std::max(0,count-visible));
        for (int i = start; i < std::min(count,start+visible); ++i) {
            const auto &b = rows[i];
            const float y = 140.f + 22*(i-start);
            const Rect r = rect(0,y,w,21);
            if (click(r)) {
                if (edit.result != PartyResult::Pending) edit.result = PartyResult::Idle;
                page.selected = b.id;
                return;
            }
            if (canvas && i == sel) ui::sdf::pill(*canvas,r,true,alpha);
            label(6,y+3,w*.31f-7,i == sel ? kGold : kWhite,blade_name(b.id));
            label(w*.31f,y+3,w*.18f,element_color(b.element),element_name(b.element,en));
            label(w*.49f,y+3,w*.13f,role_color(b.role),role_name(b.role,en));
            label(w*.62f,y+3,w*.37f,b.candidate() ? kMint : kDim,
                  b.equipped ? driver_name(b.equipped) : b.candidate() ? tr("候选", "Candidate") : tr("受限", "Check"));
        }
        if (count) {
            const auto &b = rows[sel];
            page.selected = b.id;
            label(0,h-118,w,kGold,"#"+std::to_string(b.id)+"  "+blade_name(b.id)+"  ·  "+weapon(b.weapon));
            label(0,h-99,w,kWhite,std::string(tr("调谐  ", "Bond  "))+driver_name(b.bonded)+
                  tr("    当前绑定  ", "    Engaged  ")+driver_name(b.equipped));
            const auto equipped = live.driver_status.find(b.equipped);
            const bool first = equipped != live.driver_status.end() && equipped->second.lead_blade == b.id;
            std::string reason = first ? tr("首发 · ", "Lead · ") : "";
            if (formation::free_engage(b.id)) reason += tr("自由绑定 · ", "Free · ");
            if (did == 1 && b.equipped == 1 && b.bonded != 1 && !formation::free_engage(b.id))
                reason += tr("借用中 · 原调谐者可收回", "On loan · reclaim on original Driver");
            else reason += blade_reason(b.state);
            label(0,h-80,w,b.candidate() ? kMint : kCyan,reason);
        } else label(0,151,w,kDim,tr("无匹配异刃，返回键清除筛选", "No matches. Back resets filters"));
        const auto &g = party.gear[did];
        unsigned slot = 3;
        for (unsigned i = 0; i < 3; ++i)
            if (count && g.blades[i] == page.selected) slot = i;
        const bool engage = count && rows[sel].candidate();
        const bool aegis = did == 1 && count && (page.selected == 1001 || page.selected == 1002) &&
                           party.pyra_slot() < 3;
        if (aegis) slot = party.pyra_slot();
        const bool linked = slot < 3 && (page.selected == 1113 || page.selected == 1114);
        const bool nia = did == 2 || (did == 1 && page.selected == 1011 && !party.nia_present());
        const int regular = engage ? 2 : slot < 3 ? 3 : 0;
        const auto *entry = count ? party.record(page.selected) : nullptr;
        const bool recall = entry && party.dispatched(entry->id);
        const bool overdrive = entry && !recall && entry->bond && entry->bond != did &&
                               party.protocol_target(entry->id,did);
        const int extra = regular + int(aegis || linked);
        const int actions = extra + int(recall || overdrive) + int(nia);
        if (event && edit.result != PartyResult::Pending &&
            (event->up || event->down || event->action_x || event->mouse_wheel_y || event->mouse_click))
            edit.result = PartyResult::Idle;
        if (event && event->action_x) page.focus = (page.focus+1)%(4+actions);
        if (page.focus >= 4+actions) page.focus = 0;
        const char *reason = nullptr;
        for (int i = 0; i < actions; ++i) {
            const auto action = nia && i == actions-1 ? (did == 2 ? Change::NiaBlade : Change::NiaDriver) :
                                i == extra ? (recall ? Change::Recall : Change::Overdrive) :
                                i >= regular ? (aegis ? Change::Aegis : Change::Linked) :
                                engage ? (i ? Change::EngageLead : Change::Engage) :
                                i == 0 ? Change::LeadBlade : i == 1 ? Change::SwapBlades : Change::Remove;
            const bool pick = (engage && i < regular) || action == Change::SwapBlades;
            const bool selected_input = (engage && i < regular) || action == Change::Recall || action == Change::Overdrive;
            formation::Plan plan{epoch,party,action == Change::LeadBlade ? party.normal_lead(did) : slot,
                                 pick ? 0u : slot,action,did,uint16_t(selected_input ? page.selected : 0),relaxed};
            if (pick) while (plan.to < 2 && !plan.valid()) ++plan.to;
            const auto name = action_name(plan);
            const auto button = rect(i*(w+4)/actions,h-55,(w+4)/actions-4);
            const bool enabled = plan.valid() && edit.result != PartyResult::Pending;
            const bool focused = page.focus == i+4;
            if (!enabled && (focused || (!reason && (engage || plan.direct() || action == Change::Remove))))
                reason = action == Change::LeadBlade && slot == party.normal_lead(did) ? tr("已是首发","Already leading") :
                         blade_block(plan.check());
            if (!enabled && click(button)) { page.focus = i+4; return; }
            if (canvas) ui::sdf::mini_pill(*canvas,button,name,focused,alpha,enabled);
            if (enabled && (click(button) || (event && event->confirm && focused))) {
                edit.plan = plan;
                edit.expires = now + std::chrono::seconds(20);
                edit.result = pick ? PartyResult::Idle : PartyResult::Review;
                page.cursor = plan.to;
                return;
            }
        }
        if (menu_open) label(0,h-28,w,kWarn,party_message(PartyResult::MenuOpen));
        else if (*party_message(edit.result))
            label(0,h-28,w,edit.result == PartyResult::Applied ? kMint : kWarn,party_message(edit.result));
        else if (!epoch || !party.editable())
            label(0,h-28,w,kDim,tr("只读 · 请在安全的本篇场景操作", "Read only · requires a safe field"));
        else if (reason) label(0,h-28,w,kDim,reason);
        else label(0,h-28,w,kDim,std::to_string(count ? sel+1 : 0)+"/"+std::to_string(count)+
                   tr("   X 切筛选/操作 · 确认执行 · Y 换人", "   X focus · OK select · Y Driver"));
    }

    void draw_synergy(const CodexStore &store, const Canvas &c, Rect box, float s, float alpha) {
        const auto &live = store.live_prog;
        const auto &db = store.index;
        const bool en = ui::hub_english();
        const float x = box.x + 12*s, top = box.y + 40*s, width = box.w - 32*s;
        const auto report = synergy::analyze(db, live);
        if (report.slots.empty()) {
            ui::sdf::label(c, x, top, 12, kDim, tr("暂无本篇出战配置", "No base-game party data"), width);
            return;
        }
        std::vector<std::pair<std::string, uint32_t>> lines;
        auto add = [&](std::string title, uint32_t color = kWhite) {
            lines.emplace_back(std::move(title), color);
        };
        auto name = [&](uint16_t id) { return lookup_person_name(store, id, id < 1001, en); };
        auto element = [&](uint8_t id) { return std::string(element_name(id, en)); };
        const auto stages = std::count_if(report.equipped.begin(), report.equipped.end(),
                                         [](const auto &v) { return !v.empty(); });
        const auto count = std::count(report.elements.begin(), report.elements.end(), true);
        add(tr("出战协同   ", "Active party   ") + std::to_string(stages) + tr("/4 连击   ", "/4 stages   ") +
            std::to_string(count) + tr("/8 属性", "/8 elements"), kGold);
        if (report.incomplete) add(tr("部分异刃数据不全，仅列已知配置", "Partial Blade data • known loadouts only"), kWarn);
        if (report.unknown_arts) add(tr("部分武技槽未读全，覆盖可能偏低", "Incomplete Arts • coverage may be higher"), kWarn);
        for (size_t i = 0; i < 3; ++i) {
            const auto id = live.roster.members[i];
            auto it = live.driver_status.find(id);
            if (!id || it == live.driver_status.end()) continue;
            const auto *job = blades::driver_class(db, live, it->second);
            add(name(id) + "   ·   " + (job ? job->get(en) : "—"));
        }
        std::string roles;
        for (uint8_t i = 1; i <= 3; ++i)
            roles += std::string(role_name(i, en)) + " " + std::to_string(report.roles[i]) + "    ";
        add(roles, kCyan);
        add(tr("御刃者连击  ·  已装备武技", "Driver Combo  ·  Equipped Arts"), kGold);
        const char *labels[] = {tr("破防","Break"), tr("倒地","Topple"), tr("浮空","Launch"), tr("猛击","Smash")};
        for (size_t i = 0; i < 4; ++i) {
            const bool found = !report.equipped[i].empty();
            std::string title = labels[i];
            if (!found) title += report.unknown_arts || report.incomplete ?
                tr("  ·  未确认", "  ·  Unknown") : tr("  ·  缺失", "  ·  Missing");
            add(title, found ? kMint : kWarn);
            const auto &sources = found ? report.equipped[i] : report.alternatives[i];
            if (!sources.empty() && !found) add(tr("  可换入的已学武技", "  Learned alternatives"), kCyan);
            auto source_line = [&](const synergy::Source &src) {
                auto art = db.driver_arts.find(src.art);
                add("  " + name(src.driver) + " / " + name(src.blade) + "  ·  " +
                    (art == db.driver_arts.end() ? "#" + std::to_string(src.art) : art->second.get(en)));
            };
            for (const auto &src : sources) source_line(src);
            if (!report.reserves[i].empty()) {
                add(tr("  闲置候选  ·  换入时需核实", "  Idle options  ·  Check swap eligibility"), kCyan);
                for (const auto &src : report.reserves[i]) source_line(src);
            }
        }
        add(tr("融合连击  ·  从破防连续覆盖 ", "Fusion  ·  From Break ") +
            std::to_string(report.chain_depth) + "/4", kGold);
        if (report.chain_depth && !report.routes.empty())
            add(tr("可尝试将下列属性路线与御刃者连击重叠", "Try overlapping a route with the Driver Combo"), kMint);
        else
            add(tr("尚未确认破防起手和完整属性路线同时具备", "Break + full elemental path unconfirmed"), kDim);
        add(tr("属性来源  ·  异刃与武器", "Elements  ·  Blades & weapons"), kGold);
        for (auto slot : report.slots) {
            const auto weapon = db.wpn_type_names.find(slot.weapon);
            add(element(slot.element) + "   " + name(slot.driver) + " / " + name(slot.blade) + "  ·  " +
                (weapon == db.wpn_type_names.end() ? "—" : weapon->second.get(en)), element_color(slot.element));
        }
        add(tr("异刃连击  ·  属性满足 ", "Blade Combo  ·  Element coverage ") +
            std::to_string(report.routes.size()) + "/" + std::to_string(db.blade_routes.size()), kGold);
        if (db.blade_routes.empty()) add(tr("路线数据不可用", "Route data unavailable"), kWarn);
        add(tr("仅看属性，不计充能、换刃时机和敌人抗性", "Ignores charge, switch timing and resistance"), kDim);
        for (auto path : report.routes)
            add(element(path[0]) + "  →  " + element(path[1]) + "  →  " + element(path[2]), element_color(path[2]));
        if (count < 8) add(tr("未覆盖属性  ·  单独补入可新增的路线", "Missing elements  ·  Extra paths per element"), kGold);
        for (uint8_t i = 1; i <= 8; ++i)
            if (!report.elements[i]) add(element(i) + "   +" + std::to_string(report.extra_routes[i]), kCyan);

        const int n = int(lines.size()), vis = std::max(1, int((box.h / s - 64) / 19));
        status_scroll = std::clamp(status_scroll, 0, std::max(0, n - vis));
        for (int i = 0; i < vis && status_scroll + i < n; ++i) {
            const auto &[text, color] = lines[status_scroll + i];
            ui::sdf::label(c, x, top + i*19*s, 12, color, text, width);
        }
        if (n > vis) {
            ui::sdf::ScrollbarStyle style{};
            style.min_thumb_h = 18*s;
            ui::sdf::scrollbar(c, {x + width + 4*s, top, 3*s, vis*19*s}, vis, n, status_scroll, alpha, style);
        }
        ui::sdf::label(c, x, box.y + box.h - 20*s, 11, kDim,
            tr("滚轮 / 上下滚动   ·   仅分析出战配置", "Wheel / Up / Down   ·   Active party only"), width);
    }

    struct FieldPage {
        int mode{}, cursor{}, scroll{}, detail_scroll{};
        int link_cursor{}, link_scroll{};
        bool links{}, unavailable{};
        unsigned selected{};
    } field_page;

    void field_skills(const CodexStore &store, Rect box, float s, const Canvas *canvas, const Event *event, float alpha) {
        auto &p = field_page;
        const auto &db = store.index;
        const auto &live = store.live_prog;
        const auto report = field::analyze(db, live);
        const bool en = ui::hub_english();
        const float x = box.x + 12*s, w = box.w - 24*s;
        auto label = [&](float y, const std::string &text, uint32_t color) {
            if (canvas) ui::sdf::label(*canvas, x, box.y + y*s, 12, color, text, w - 6*s);
        };
        if (report.skills.empty() || db.field_checks.empty()) {
            label(44, tr("需要本篇队伍与场景技能数据", "Base-game party and field data required"), kDim);
            return;
        }
        auto skill_name = [&](unsigned id) {
            const auto it = db.field_names.find(id);
            return it == db.field_names.end() || it->second.get(en).empty() ?
                "#" + std::to_string(id) : it->second.get(en);
        };
        auto button = [&](int i, int n, const std::string &title, bool active) {
            const float step = (w+4*s)/n;
            const Rect rect{x+step*i, box.y+40*s, step-4*s, 22*s};
            if (canvas) ui::sdf::mini_pill(*canvas, rect, title, active, alpha);
            return event && hit_click(*event, rect);
        };
        const int move = event ? int(event->down)-int(event->up) +
            3*((event->mouse_wheel_y < 0.f)-(event->mouse_wheel_y > 0.f)) : 0;
        const int vis = std::max(1, int((box.h/s-112)/19));
        auto bar = [&](int n, int offset) {
            if (canvas && n > vis) ui::sdf::scrollbar(*canvas,
                {x+w-3*s, box.y+86*s, 3*s, vis*19*s}, vis, n, offset, alpha, {});
        };
        auto footer = [&](const std::string &hint) { label(box.h/s-20, hint, kDim); };
        const auto selected = report.skills.find(p.selected);
        if (selected == report.skills.end()) {
            p.links = false;
            p.selected = 0;
            const char *modes[] = {tr("持有", "Owned"), tr("持有缺口", "Owned gaps"), tr("全表", "All checks")};
            for (int i = 0; i < 3; ++i) {
                if (button(i, 3, modes[i], i == p.mode)) { p = {}; p.mode = i; return; }
            }
            if (event && event->action_x) { p.mode = (p.mode+1)%3; p.cursor = p.scroll = 0; return; }
            label(66, std::to_string(report.positive) + tr(" 种有效  ·  全表累计达标 ", " active  ·  Table checks ") +
                std::to_string(report.passed) + "/" + std::to_string(db.field_checks.size()) +
                (report.uncertain ? tr("  部分待核", "  Partial") : tr("  估算", "  Est.")), kGold);
            std::vector<unsigned> ids;
            for (const auto &[id, skill] : report.skills)
                if (p.mode == 2 || (!skill.sources.empty() && (!p.mode || skill.gap()))) ids.push_back(id);
            const int n = int(ids.size());
            if (!n) { label(90, tr("没有匹配的技能", "No matching skills"), kDim); return; }
            p.cursor = std::clamp(p.cursor + move, 0, n-1);
            p.scroll = std::clamp(p.scroll, std::max(0, p.cursor-vis+1), std::min(p.cursor, std::max(0,n-vis)));
            for (int i = 0; i < vis && i+p.scroll < n; ++i) {
                const auto id = ids[i+p.scroll];
                const auto &skill = report.skills.at(id);
                const float y = 86.f+i*19;
                const bool focused = i+p.scroll == p.cursor;
                if (event && ((focused && event->confirm) || hit_click(*event, {x, box.y+y*s, w, 19*s}))) {
                    p.cursor = i+p.scroll;
                    p.selected = id;
                    p.detail_scroll = 0;
                    return;
                }
                if (!canvas) continue;
                ui::sdf::label(*canvas, x, box.y+y*s, 12, focused ? kGold : kWhite,
                    (focused ? "> " : "  ") + skill_name(id) + " #" + std::to_string(id), w*.53f);
                std::string value = tr("累计 ", "Sum ") + std::to_string(skill.total);
                if (skill.next) value += " → " + std::to_string(skill.next);
                else if (skill.next_single) value = tr("单体 ", "Solo ") + std::to_string(skill.best) +
                    " → " + std::to_string(skill.next_single);
                ui::sdf::label(*canvas, x+w*.55f, box.y+y*s, 12, skill.gap() ? kWarn : kMint, value, w*.42f);
            }
            bar(n, p.scroll);
            footer(tr("确认看来源 · X 筛选 · 表行数不代表可开启机关数", "OK sources · X filter · Rows, not map objects"));
            return;
        }
        const auto &skill = selected->second;
        if (p.links) {
            std::vector<FieldLink> links;
            for (const auto &src : skill.sources) {
                for (const auto &blade : db.showcase.blades) {
                    if (blade.id != src.blade || blade.torna || blade.group == world::BladeGroup::Common) continue;
                    if (store.blade_unlock(blade).unlocked && db.affinity.by_blade.contains(blade.id))
                        links.push_back({FieldLinkKind::Blade,blade.id});
                    break;
                }
            }
            auto uses = visible_field_links(p.selected);
            links.insert(links.end(),uses.begin(),uses.end());
            const int n = int(links.size());
            if (!n) {
                label(72,tr("暂无可见百科条目", "No visible Codex entries"),kDim);
                return;
            }
            p.link_cursor = std::clamp(p.link_cursor+move,0,n-1);
            p.link_scroll = std::clamp(p.link_scroll,std::max(0,p.link_cursor-vis+1),std::min(p.link_cursor,std::max(0,n-vis)));
            label(66, p.unavailable ? tr("百科暂不可用", "Codex unavailable") :
                tr("牵绊圆环 · 任务推荐 · 采集加成", "Affinity · Quest hints · Gathering bonuses"), kGold);
            for (int i=0; i<vis && p.link_scroll+i<n; ++i) {
                const int row = p.link_scroll+i;
                const auto &link = links[row];
                const float y = 86.f+i*19;
                const bool focused = row == p.link_cursor;
                std::string title;
                if (link.kind == FieldLinkKind::Blade)
                    title = tr("牵绊  ·  ", "Affinity  ·  ") + lookup_person_name(store,link.id,false,en);
                else if (link.kind == FieldLinkKind::Quest)
                    title = tr("推荐  ·  ", "Quest  ·  ") + db.quests.quests.at(link.id).title.get(en);
                else {
                    const auto &item = db.materials.at(link.id);
                    title = tr("采集  ·  ", "Gather  ·  ") + item.name.get(en) + " / " + item.sites.at(link.site).area.get(en);
                }
                label(y,(focused ? "> " : "  ")+title,focused ? kGold : kWhite);
                if (!event || !((focused && event->confirm) || hit_click(*event,{x,box.y+y*s,w,19*s}))) continue;
                p.link_cursor = row;
                const bool opened = link.kind == FieldLinkKind::Blade ? jump_to_blade_affinity(link.id) :
                    link.kind == FieldLinkKind::Quest ? jump_to_quest(link.id) : jump_to_material(link.id,link.site);
                p.unavailable = !opened;
                return;
            }
            bar(n,p.link_scroll);
            footer(tr("确认打开百科 · 不自动传送 · B 返回", "OK opens Codex · No auto-travel · B back"));
            return;
        }
        if (button(0, 3, tr("‹ 返回", "‹ Back"), false)) {
            if (p.links) p.links = false;
            else p.selected = 0;
            return;
        }
        if (button(2, 3, tr("X 世界百科", "X Codex"), p.links) || (event && event->action_x)) {
            p.links = !p.links;
            p.unavailable = false;
            p.link_cursor = p.link_scroll = 0;
            return;
        }
        if (canvas) ui::sdf::label(*canvas, x+w*.35f, box.y+44*s, 13, kGold,
            skill_name(p.selected), w*.30f);
        label(66, tr("累计 ", "Sum ") + std::to_string(skill.total) + tr("   单体最高 ", "   Best individual ") +
            std::to_string(skill.best), kCyan);
        std::vector<std::pair<std::string,uint32_t>> lines;
        auto add = [&](std::string text, uint32_t color = kWhite) { lines.emplace_back(std::move(text), color); };
        auto gap = [&](unsigned target, unsigned have, const char *kind) {
            if (target) add(std::string(kind) + " Lv." + std::to_string(target) +
                tr("   还差 ", "   Short by ") + std::to_string(target-have), kWarn);
        };
        gap(skill.next, skill.total, tr("下一累计门槛", "Next sum"));
        gap(skill.next_single, skill.best, tr("下一单体门槛", "Next individual"));
        if (!skill.singles.empty()) add(tr("单体取一名异刃，指定对象需另核对", "Single Blade only. Check named targets separately."), kDim);
        if (skill.sources.empty()) add(tr("未找到持有来源", "No owned source"), kDim);
        const char *groups[] = {tr("出战","Active"), tr("待命","Reserve"), tr("补入","Other"),
            tr("状态不可用","Unavailable"), tr("受限","Restricted"), tr("御刃者离队","Absent Driver"),
            tr("无有效归属","No bond"), tr("重复记录","Duplicate")};
        for (const auto &src : skill.sources) {
            const bool counted = src.origin <= field::Origin::Other;
            std::string who = lookup_person_name(store, src.blade, false, en);
            if (src.driver) who += " / " + lookup_person_name(store, src.driver, true, en);
            add(std::string(groups[size_t(src.origin)]) + (counted ? " +" : " Lv.") +
                std::to_string(src.level) + "   " + who, counted && src.level ? kMint : kDim);
            if (src.individual != src.level) add(tr("  特殊累计加成，不计入单体等级", "  Special sum bonus only"), kDim);
        }
        for (auto level : skill.singles)
            add(tr("单体条件 Lv.", "Individual Lv.") + std::to_string(level), level <= skill.best ? kMint : kWarn);
        if (!skill.thresholds.empty()) add(tr("累计条件  ·  同行须全部达标", "Sum checks  ·  All terms required"), kGold);
        for (const auto &check : db.field_checks) {
            if (check.needs[0].skill != p.selected && check.needs[1].skill != p.selected) continue;
            std::string text = "#" + std::to_string(check.id) + "   ";
            for (auto need : check.needs) {
                if (!need.skill) continue;
                text += skill_name(need.skill) + " " + std::to_string(report.skills.at(need.skill).total) +
                    "/" + std::to_string(need.level) + "   ";
            }
            add(text, report.meets(check) ? kMint : kWarn);
        }
        const int n = int(lines.size());
        p.detail_scroll = std::clamp(p.detail_scroll + move, 0, std::max(0, n-vis));
        for (int i = 0; i < vis && i+p.detail_scroll < n; ++i) {
            const auto &[text, color] = lines[i+p.detail_scroll];
            label(86.f+i*19, text, color);
        }
        bar(n, p.detail_scroll);
        footer(tr("上下滚动 · B 返回 · 仅比较等级，不含剧情及可达性", "Scroll · B back · Levels only, ignores story/access"));
    }

    struct PartyLibrary {
        party_presets::Library files;
        enum Mode { List, Actions, Preview, Overwrite, DeleteEntry, Options, Review, Spend, Running, Report } mode{};
        party_presets::Restore plan;
        inventory::RestoreProgress progress;
        bool cancelled{}, look_failed{};
        party_presets::Scope scope;
        std::optional<fitting::TeamDraft> appearance;
        std::chrono::steady_clock::time_point expires{};
        void stop() {
            if (mode==Running) inventory::cancel_restore();
        }
        int index{}, action{}, scroll{};
        bool renaming{};
        std::string message;

        bool sync() {
            auto root = nxrt::services::save_dir();
            if (root.empty()) root = nxrt::config_get_str("fs", "save_dir", "work/save");
            const auto path = root.empty() ? std::filesystem::path{} :
                codex::codex_root_for(codex::u8_to_path(root)) / "alvis_party_presets.json";
            if (path == files.path) return false;
            stop();
            *this = {};
            files.open(path);
            return true;
        }
        void commit(party_presets::Book next, int selection) {
            if (files.save(std::move(next))) {
                index = std::clamp(selection,0,int(files.book.size()));
                message = tr("预设库已更新", "Library updated");
            } else message = tr("未写入，请检查预设文件", "Save failed. Check the preset file");
            mode = List;
            scroll = action = 0;
        }
        void rename(const std::string &name) {
            if (sync() || !renaming) return;
            renaming = false;
            if (name.find_first_not_of(' ') == std::string::npos) {
                message = tr("名称不能为空", "Name required");
                return;
            }
            auto next = files.book;
            next.at(index-1).name = name;
            commit(std::move(next),index);
        }
        void back() {
            if (mode==Running) {
                stop();
                cancelled=true;
                progress=inventory::restore_progress();
                mode=Report;
                return;
            }
            if (mode==Spend) { mode=Review; action=0; return; }
            plan={};
            appearance.reset();
            mode = mode==Actions ? List : mode==Review ? Options : Actions;
            scroll = action = 0;
            message.clear();
        }
    } library;

    void finish_look(const CodexStore &store) {
        auto &page=library;
        if (!page.appearance || page.progress.result!=PartyResult::Applied) return;
        auto &draft=*page.appearance;
        page.look_failed=true;
        if (page.plan.epoch!=inventory::status_epoch() || inventory::formation_menu_open() ||
            session.team_draft.dirty() || session.capture_team(store)!=draft.applied ||
            !session.valid_team(store,fitting::active_look(draft.desired))) return;
        std::string error;
        if (!actions::apply_appearance(draft.build_apply_changes(),&error)) return;
        session.team_draft.reset_from_applied(session.capture_team(store));
        session.sync_draft_for_target(store);
        page.look_failed=fitting::active_look(session.team_draft.applied)!=fitting::active_look(draft.desired);
    }

    void poll_party_restore(const CodexStore &store) {
        if (library.mode!=PartyLibrary::Running || library.sync()) return;
        library.progress=inventory::restore_progress();
        if (library.progress.result==PartyResult::Pending) return;
        library.mode=PartyLibrary::Report;
        library.scroll=0;
        finish_look(store);
    }

    void party_library(const CodexStore &store, Rect box, float s, const Canvas *c, const Event *e, float alpha) {
        using L = PartyLibrary;
        auto &page = library;
        const bool switched = page.sync();
        if (switched && e) return;
        const auto &book = page.files.book;
        const auto &live = store.live_prog;
        const bool en = ui::hub_english();
        auto label = [&](float y, const std::string &str, uint32_t color) {
            if (c) ui::sdf::label(*c, box.x+12*s, box.y+y*s, 12, color, str, box.w-26*s);
        };
        if (!page.files.ready) {
            label(48,tr("预设库不可用或已变化，请检查后重新进入", "Library unavailable or changed. Check file and reopen"),kWarn);
            return;
        }
        const int vis = std::max(1,int((box.h/s-100)/24));
        const int move = e ? int(e->down)-int(e->up)+(e->mouse_wheel_y<0)-(e->mouse_wheel_y>0) : 0;
        auto n = [](unsigned id) { return std::to_string(id); };
        auto person = [&](unsigned id) { return id ? lookup_person_name(store,id,id<1001,en) : std::string("-"); };
        auto save_current = [&](bool replace) {
            auto name = replace ? book[page.index-1].name : "Party " + n(unsigned(book.size()+1));
            auto p = party_presets::capture(live,fitting::active_look(session.capture_team(store)),name);
            if (!p) {
                page.message = tr("需要完整的本篇游戏现场", "A live base-game party is required");
                page.mode = L::List;
                return;
            }
            auto next = book;
            if (replace) next[page.index-1] = std::move(*p);
            else next.push_back(std::move(*p));
            page.commit(std::move(next),replace ? page.index : int(book.size()+1));
        };
        auto button = [&](int row, const std::string &str, bool focus) {
            Rect rect{box.x+12*s,box.y+(65+row*24)*s,box.w-24*s,22*s};
            if (c) ui::sdf::mini_pill(*c,rect,str,focus,alpha);
            return e && ((focus && e->confirm) || hit_click(*e,rect));
        };
        const float foot = box.h/s-23;
        if (page.mode == L::List) {
            label(42,tr("队伍预设  ·  ", "Party presets  ·  ")+n(unsigned(book.size())),kGold);
            page.index = std::clamp(page.index+move,0,int(book.size()));
            const int start = std::max(0,page.index-vis+1);
            for (int i=start; i<=int(book.size()) && i<start+vis; ++i) {
                std::string title = tr("+ 保存当前队伍", "+ Save current party");
                if (i) {
                    const auto &p = book[i-1];
                    title = n(i)+"   "+p.name+"   /   "+person(p.members[0]);
                }
                if (!button(i-start,title,i==page.index)) continue;
                page.index = i;
                page.message.clear();
                if (!i) save_current(false);
                else { page.mode = L::Actions; page.action = 0; }
                return;
            }
            label(foot,page.message.empty() ? tr("上下选择 · A 管理 · 只记录已生效外观", "Up/down · A manage · Active looks only") : page.message,kDim);
            return;
        }
        const auto &p = book.at(page.index-1);
        label(42,n(page.index)+"   "+p.name,kGold);
        if (page.mode == L::Actions) {
            const char *actions[] = {tr("只读预览","Preview"),tr("更名","Rename"),tr("复制","Duplicate"),
                                     tr("用当前队伍覆盖","Overwrite with current party"),tr("删除","Delete"),tr("恢复选项","Restore options"),tr("返回","Back")};
            page.action = std::clamp(page.action+move,0,6);
            for (int i=0;i<7;++i) {
                if (!button(i,actions[i],i==page.action)) continue;
                page.message.clear();
                page.action = i;
                if (i==0) { page.mode=L::Preview; page.scroll=0; }
                if (i==1) {
                    page.renaming = true;
                    session.edit_name = p.name;
                    session.letter = 0;
                }
                if (i==2) {
                    auto next = book;
                    next.push_back(p);
                    next.back().name = "Copy " + n(unsigned(next.size()));
                    page.commit(std::move(next),int(book.size()+1));
                }
                if (i==3 || i==4) { page.mode = i==3 ? L::Overwrite : L::DeleteEntry; page.action=0; }
                if (i==5) { page.mode=L::Options; page.action=4; page.scope={}; }
                if (i==6) page.back();
                return;
            }
            label(foot,page.message.empty() ? tr("预览不会改变游戏配置", "Preview leaves the game unchanged") : page.message,kDim);
            return;
        }
        if (page.mode==L::Options) {
            auto &scope=page.scope;
            bool *flags[]={&scope.party,&scope.gear,&scope.appearance,&scope.forms};
            const char *titles[]={tr("编成、异刃与武技","Party, Blades and Arts"),tr("饰品与辅助核心","Accessories and Aux Cores"),
                tr("全队外观与武器幻化","Team outfits and weapon skins"),tr("焰光及联动形态","Aegis and linked forms"),
                tr("预检所选配置","Review selected settings"),tr("单独检查收纳包消耗","Review pouch costs separately"),
                tr("单独检查晶片消耗","Review chip costs separately")};
            page.action=std::clamp(page.action+move,0,6);
            for (int i=0;i<7;++i) {
                auto title=std::string(i<4 ? (*flags[i] ? "[+]  " : "[-]  ") : "")+titles[i];
                if (!button(i,title,i==page.action)) continue;
                page.action=i;
                if (i<4) {
                    *flags[i]=!*flags[i];
                    if (scope.forms && i==3) scope.party=true;
                    if (!scope.party) scope.forms=false;
                    return;
                }
                const auto epoch=inventory::status_epoch();
                page.plan=i==4 ? party_presets::scoped_restore(p,live,store.index,epoch,inventory::blade_relaxed(epoch),scope)
                               : party_presets::consumables(p,live,store.index,epoch,i==5,i==6);
                page.appearance.reset();
                if (i==4 && scope.appearance && page.plan.issue==party_presets::Issue::None) {
                    auto look=p.look;
                    look["name"]="";
                    fitting::TeamDraft draft;
                    draft.reset_from_applied(session.capture_team(store));
                    bool valid=store.mods_added && !session.team_draft.dirty() && session.valid_team(store,look);
                    if (valid) {
                        draft.load_preset(look,-1);
                        for (unsigned id=1197;id<=1422;++id) {
                            auto a=fitting::effective_weapon(draft.applied,id), b=fitting::effective_weapon(draft.desired,id);
                            if ((a.r!=b.r || a.l!=b.l) && !party_presets::present(p,live,id,page.plan)) valid=false;
                        }
                    }
                    if (!valid) page.plan.skipped.push_back({party_presets::Issue::Look});
                    else if (draft.dirty()) page.appearance=std::move(draft);
                }
                page.progress={};
                page.cancelled=page.look_failed=false;
                page.scroll=page.action=0;
                page.mode=L::Review;
                page.expires=std::chrono::steady_clock::now()+std::chrono::seconds(20);
                return;
            }
            label(foot,tr("A 切换或选择 · 消耗品需另行确认","A select · Consumables require separate consent"),kDim);
            return;
        }
        if (page.mode==L::Review || page.mode==L::Spend || page.mode==L::Running || page.mode==L::Report) {
            using I = party_presets::Issue;
            using R = formation::Result;
            using C = formation::Change;
            auto &plan=page.plan;
            auto problem = [&](I issue) -> std::string {
                if (inventory::formation_menu_open()) return party_message(R::MenuOpen);
                switch (issue) {
                case I::Data: return tr("预设记录异常，请重新保存","Invalid preset. Capture a fresh copy");
                case I::Gear: return tr("装备槽不可用","Gear slot unavailable");
                case I::Missing: return tr("无空闲装备","No spare copy");
                case I::Look: return tr("外观缺失、受限或试穿未保存","Look unavailable or draft pending");
                case I::Pouch: return tr("收纳包缺件、重复或无法清空","Pouch missing, duplicate or cannot clear");
                case I::Chip: return tr("晶片缺失或不匹配","Missing or incompatible chip");
                case I::Dispatch: return tr("需单独撤回派遣","Recall Merc team separately");
                case I::Bond: return tr("请单独检查调谐","Check bond separately");
                case I::Field: return tr("请在本篇大地图等待队伍可编辑","Wait for an editable base-game field party");
                case I::Members: return tr("成员或出战人数不符","Different members or active party size");
                case I::Identity: return tr("尼娅身份不同，请先单独切换","Change Nia's identity separately first");
                case I::Form: return tr("特殊形态不符，请先单独调整","Adjust special forms separately first");
                case I::Leader: return tr("队长或剧情限制","Leader or story restriction");
                case I::Blade: return tr("异刃身份或状态不符","Blade unavailable or identity changed");
                case I::Slots: return tr("无法安全完成异刃或首发调整","Cannot safely restore Blade slots or lead");
                case I::Arts: return tr("武技未习得或武器组不符","Unlearned Art or incompatible weapon set");
                default: return "";
                }
            };
            if (plan.issue!=I::None || (!plan.ready() && !page.appearance && plan.skipped.empty())) {
                label(78,plan.issue==I::None ? tr("所选范围没有变化","No changes in selection") : problem(plan.issue),kGold);
                if (plan.subject) label(105,"#"+n(plan.subject)+"  "+person(plan.subject),kWhite);
                if (plan.block!=formation::Block::None) label(130,blade_block(plan.block),kWarn);
                label(foot,tr("未提交变更 · A / B 返回","No changes submitted · A / B back"),kDim);
                if (e && e->confirm) page.back();
                return;
            }
            const auto total=plan.size();
            const auto done=page.progress.completed;
            const bool review=page.mode==L::Review, running=page.mode==L::Running;
            const bool success=page.progress.result==R::Applied;
            const bool partial=!plan.skipped.empty();
            const auto now=std::chrono::steady_clock::now();
            const bool valid=(review || page.mode==L::Spend) && (total || page.appearance) &&
                now<=page.expires && inventory::status_epoch()==plan.epoch && !inventory::formation_menu_open() &&
                plan.matches(live,0) && (!page.appearance || (!session.team_draft.dirty() &&
                session.capture_team(store)==page.appearance->applied));
            auto submit=[&](bool consent) {
                if (!valid) return;
                if (!total) {
                    page.progress={R::Applied,0};
                    finish_look(store);
                } else page.progress=inventory::submit_restore(plan,consent);
                page.mode=page.progress.result==R::Pending ? L::Running : L::Report;
                page.scroll=0;
            };
            if (page.mode==L::Spend) {
                page.action=std::clamp(page.action+move,0,1);
                if (button(0,tr("取消","Cancel"),page.action==0)) { page.back(); return; }
                const auto cost=tr("确认消耗 ","Spend ")+n(unsigned(plan.uses.size()))+
                    (plan.uses.front().weapon_type ? tr(" 枚晶片"," chips") : tr(" 件收纳包道具"," pouch items"));
                if (button(1,cost,page.action==1)) { submit(true); return; }
                label(132,tr("原效果将被替换，消耗无法撤销","Replaces current effects. Spending is irreversible"),kWarn);
                label(foot,valid ? tr("A 确认 · B 返回","A select · B back") : tr("状态变化或超时，请重新预检","Expired or changed. Recheck"),kDim);
                return;
            }
            const auto summary=plan.uses.empty() ?
                tr("编成 ","Party ")+n(unsigned(plan.edits.size()))+tr(" · 武技 "," · Arts ")+n(unsigned(plan.assignments.size()))+
                tr(" · 装备 "," · Gear ")+n(unsigned(plan.gear.size()))+(page.appearance ? tr(" · 外观"," · Look") : "") :
                tr("消耗数量 ","Items to spend ")+n(unsigned(plan.uses.size()));
            label(65,review ? summary+tr(" · 跳过 "," · Skip ")+n(unsigned(plan.skipped.size())) :
                tr("已核实步骤 ","Verified steps ")+n(unsigned(done)+unsigned(success && page.appearance && !page.look_failed))+
                " / "+n(unsigned(total)+unsigned(bool(page.appearance))),partial ? kWarn : kCyan);
            const int rows=std::max(1,int((box.h/s-194)/20));
            if (!review && !running && !success) {
                // A stopped transaction may already have changed both ends of a loan. Show
                // the latest published slots separately from the count verified by the queue.
                std::vector<std::string> actual;
                if (live.valid && live.in_game && !live.is_torna) {
                    for (auto &change:plan.gear) {
                        const auto &to=change.after;
                        auto slot=party_presets::slot_at(live.equipment,to);
                        actual.push_back(person(to.owner_id)+" "+n(to.slot_index+1)+"  "+
                            (slot ? n(slot->item_id) : "?")+" / "+n(to.item_id));
                    }
                    for (auto &use:plan.uses) {
                        const auto left=use.weapon_type ? live.chip_owned_count(use.item) : live.pouch_owned_count(use.item);
                        actual.push_back(person(use.owner)+tr(" 库存 "," Stock ")+"#"+n(use.item)+" × "+n(left));
                    }
                    for (size_t i=0;i<live.roster.members.size();++i) {
                        const auto id=live.roster.members[i];
                        if (!id || id>=live.roster.gear.size()) continue;
                        const auto &g=live.roster.gear[id];
                        std::string line=n(unsigned(i+1))+"  "+person(id)+"  ";
                        for (unsigned k=0;k<g.blades.size();++k) {
                            if (k>=3 && k!=g.slot) continue;
                            line+=(k==g.slot ? " *" : "  ")+person(g.blades[k]);
                        }
                        actual.push_back(std::move(line));
                    }
                    std::set<party_presets::WeaponKey> shown;
                    for (const auto &a : plan.assignments) {
                        if (!shown.emplace(a.owner,a.weapon_type).second) continue;
                        auto owner=live.driver_status.find(uint16_t(a.owner));
                        if (owner==live.driver_status.end()) continue;
                        auto wt=owner->second.arts.find(uint8_t(a.weapon_type));
                        if (wt==owner->second.arts.end()) continue;
                        auto &slots=wt->second;
                        actual.push_back(person(a.owner)+tr(" 武器 "," Weapon ")+n(a.weapon_type)+"   "+
                                         n(slots[0])+" / "+n(slots[1])+" / "+n(slots[2]));
                    }
                }
                page.scroll=std::clamp(page.scroll+move,0,std::max(0,int(actual.size())-rows));
                for (int j=0;j<rows && j+page.scroll<int(actual.size());++j)
                    label(90.f+20*j,actual[j+page.scroll],kWhite);
                label(foot-74,actual.empty() ? tr("暂无现场数据","Live data unavailable") :
                    tr("当前快照 · * 首发 · 未自动回滚","Live snapshot · * Lead · No rollback"),kDim);
                label(foot-50,page.cancelled ? tr("后续已取消，已提交任务仍可能完成","Stopped. A submitted task may still finish") :
                      party_message(page.progress.result),kWarn);
                label(foot,tr("上下查看 · A / B 返回","Scroll · A / B back"),kDim);
                if (e && e->confirm) page.back();
                return;
            }
            const size_t lines=plan.gear_index()+plan.gear.size()+plan.uses.size()+bool(page.appearance);
            const size_t count=lines+plan.skipped.size();
            page.scroll=std::clamp(running ? int(done) : page.scroll+move,0,std::max(0,int(count)-rows));
            for (int j=0;j<rows && page.scroll+j<int(count);++j) {
                const size_t k=page.scroll+j;
                std::string line=n(unsigned(k+1))+". ";
                bool verified=k<done;
                if (k<plan.edits.size()) {
                    const auto &op=plan.edits[k];
                    if (op.change==C::Members)
                        line+=person(op.before.members[op.from])+" ↔ "+person(op.before.members[op.to]);
                    else {
                        line+=person(op.driver)+"  ";
                        if (op.change==C::Aegis) line+=tr("焰光切换","Aegis switch");
                        else if (op.change==C::Linked) line+=tr("联动形态切换","Linked form switch");
                        else if (op.change==C::SwapBlades) line+=tr("换槽 ","Swap ")+n(op.from+1)+" ↔ "+n(op.to+1);
                        else if (op.change==C::LeadBlade) line+=tr("首发 ","Lead ")+person(op.blade_target().blades[op.blade_target().slot]);
                        else {
                            line+=n(op.to+1)+"  "+person(op.before.gear[op.driver].blades[op.to])+" → "+person(op.incoming);
                            if (op.source()) line+="  ← "+person(op.source());
                            if (op.change==C::EngageLead) line+=" *";
                        }
                    }
                } else if (k<plan.gear_index()) {
                    const auto &a=plan.assignments[k-plan.edits.size()];
                    const auto it=store.index.driver_arts.find(a.art);
                    line+=person(a.owner)+tr("  武器 ","  Weapon ")+n(a.weapon_type)+" · "+n(a.target+1)+" → "+
                          (it==store.index.driver_arts.end() ? "#"+n(a.art) : it->second.get(en));
                } else if (k>=lines) {
                    auto &skip=plan.skipped[k-lines];
                    line=tr("跳过 ","Skip ")+(skip.owner ? person(skip.owner)+" " : "")+
                        (skip.item ? "#"+n(skip.item)+" " : "")+problem(skip.why);
                } else if (!plan.uses.empty()) {
                    auto &a=plan.uses[k];
                    const auto &shops=store.index.shops;
                    auto item="#"+n(a.item);
                    if (a.weapon_type && shops.chips.contains(a.item)) item=shops.chips.at(a.item).name.get(en);
                    if (!a.weapon_type && shops.pouch_items.contains(a.item)) item=shops.pouch_items.at(a.item).name.get(en);
                    line+=person(a.owner)+(a.weapon_type ? "  " : " ["+n(a.slot+1)+"] ")+item+
                          " × 1  ("+n(a.count)+" → "+n(a.count-1)+")";
                } else if (k<plan.gear_index()+plan.gear.size()) {
                    const auto &[from,to]=plan.gear[k-plan.gear_index()];
                    line+=person(to.owner_id)+"  "+n(to.slot_index+1)+"  #"+n(from.item_id)+" → #"+n(to.item_id);
                    verified=done>plan.gear_index();
                } else {
                    auto diff=page.appearance->summary();
                    line+=tr("服装 ","Outfits ")+n(unsigned(diff.outfit_changes))+tr(" · 武器幻化 "," · Weapon skins ")+n(unsigned(diff.weapon_changes))+
                        (diff.switch_changes ? tr(" · 开关"," · Toggles") : "");
                    verified=success && !page.look_failed;
                }
                label(90.f+20*j,line,k>=lines ? kWarn : verified ? kMint : kWhite);
            }
            Rect accept{box.x+12*s,box.y+box.h-54*s,box.w-24*s,23*s};
            if (review) {
                label(foot-54,plan.changes_free_bond() ?
                    tr("自由异刃按原生规则调谐 · 失败不回滚","Free Blade bonds may change · No rollback") :
                    tr("失败即停，已执行的操作不会回滚","Stops on failure. No rollback"),kWarn);
                const auto caption=!total && !page.appearance ? tr("没有可执行项 · B 返回","Nothing applicable · B back") :
                    !valid ? tr("状态变化或已超时，请重新预检","Changed or expired. Recheck") :
                    !plan.uses.empty() ? (partial ? tr("X / N 部分消耗确认","X / N Review partial costs") : tr("X / N 核对消耗","X / N Review costs")) :
                    partial ? tr("X / N 仅恢复可执行项","X / N Restore available only") : tr("X / N 确认恢复","X / N Confirm restore");
                if (c) ui::sdf::mini_pill(*c,accept,caption,valid,alpha);
                if (valid && e && (e->action_x || hit_click(*e,accept))) {
                    if (!plan.uses.empty()) { page.mode=L::Spend; page.action=0; }
                    else submit(false);
                }
                label(foot,tr("上下查看 · 20 秒内确认 · B 取消","Scroll · Confirm within 20 s · B cancel"),kDim);
            } else {
                label(foot-50,page.look_failed ? tr("外观未核实，请检查当前设置","Look unverified. Check settings") :
                    success ? (partial ? tr("可执行项已完成，跳过项见列表","Available changes verified. See skipped rows") :
                    tr("所选变更已核实","Selected changes verified")) :
                    party_message(page.progress.result),success && !page.look_failed ? kMint : kWarn);
                label(foot,running ? tr("B 停止后续步骤，已提交任务继续","B stops remaining steps. Submitted tasks continue") :
                    tr("上下查看 · A / B 返回","Scroll · A / B back"),kDim);
                if (!running && e && e->confirm) page.back();
            }
            return;
        }
        if (page.mode != L::Preview) {
            page.action = std::clamp(page.action+move,0,1);
            if (button(0,tr("取消","Cancel"),!page.action)) { page.back(); return; }
            const bool erase = page.mode == L::DeleteEntry;
            if (button(1,erase ? tr("确认删除","Confirm delete") : tr("确认覆盖","Confirm overwrite"),page.action)) {
                if (!erase) save_current(true);
                else {
                    auto next = book;
                    next.erase(next.begin()+page.index-1);
                    page.commit(std::move(next),page.index);
                }
            }
            return;
        }
        std::vector<std::pair<std::string,uint32_t>> lines;
        auto add = [&](std::string line, uint32_t tint=kWhite) { lines.emplace_back(std::move(line),tint); };
        for (size_t i=0;i<p.members.size();++i) {
            auto id = p.members[i];
            if (!id) continue;
            auto it = std::find_if(p.drivers.begin(),p.drivers.end(),[&](auto &d){return d.id==id;});
            if (it==p.drivers.end()) continue;
            const auto &d = *it;
            const bool found = live.valid && live.in_game && !live.is_torna && live.driver_status.contains(id);
            add(n(unsigned(i+1))+(i==0 ? tr(" 队长 "," Leader ") : i<3 ? tr(" 出战 "," Active ") : tr(" 待命 "," Reserve "))+
                person(id)+(found ? "" : tr(" · 未确认"," · Unverified")),found ? kCyan : kWarn);
            std::string row;
            for (size_t j=0;j<d.blades.size();++j) {
                auto bid = d.blades[j];
                if (j>=3 && !bid) continue;
                auto b = std::find_if(p.blades.begin(),p.blades.end(),[&](auto &x){return x.id==bid;});
                const bool unknown = bid && (b==p.blades.end() || !party_presets::identifiable(live,*b));
                row += j==d.lead ? "  *" : "   ";
                row += unknown ? "#"+n(bid)+"?" : person(bid);
            }
            add(row);
        }
        add(tr("焰光 / 联动形态 / 尼娅状态   ","Aegis / Linked / Nia state   ")+n(p.aegis)+" / "+n(p.linked)+" / "+n(p.nia_state),kGold);
        const auto &db = store.index;
        auto text_for = [&](const auto &table, uint32_t id) {
            if (!id) return std::string("-");
            auto it = table.find(id);
            return it == table.end() ? "#" + n(id) : it->second.get(en);
        };
        for (auto &d : p.drivers) {
            add(person(d.id)+tr("  ·  收纳包 / 武技","  ·  Pouch / Arts"),kCyan);
            for (size_t i=0; i<d.pouch.size(); ++i) {
                auto id = d.pouch[i];
                if (!id) continue;
                auto item = db.shops.pouch_items.find(id);
                add(n(unsigned(i+1))+"   "+(item == db.shops.pouch_items.end() ? "#"+n(id) : item->second.name.get(en)));
            }
            for (auto &set : d.sets) {
                auto art = [&](int i){ return text_for(db.driver_arts,set.slots[i]); };
                add(text_for(db.wpn_type_names,set.weapon)+"   "+art(0)+" / "+art(1)+" / "+art(2));
            }
        }
        add(tr("晶片目标武器 / 调谐者","Chip target weapon / Bond"),kGold);
        for (auto &b : p.blades) {
            bool ok = party_presets::identifiable(live,b);
            auto it = db.weapon_stats.find(b.weapon);
            auto target = it == db.weapon_stats.end() ? "#"+n(b.weapon) : it->second.name.get(en);
            add((ok ? person(b.id) : "#"+n(b.id)+"?")+"   "+target+" / "+person(b.bond),ok ? kWhite : kWarn);
        }
        add(tr("饰品与辅助核心 · 槽位 / 物品","Accessories and Aux Cores · Slot / Item"),kGold);
        for (auto &slot : p.equipment) {
            auto owner = slot.owner_id < 1197 ? person(slot.owner_id) : "#"+n(slot.owner_id);
            add(owner+"   "+n(slot.slot_index+1)+" / "+(slot.item_id ? "#"+n(slot.item_id) : "-"));
        }
        auto summary = fitting::summarize_team_look(p.look);
        add(tr("外观  ·  服装 ","Look  ·  Outfits ")+n(unsigned(summary.outfit_count))+
            tr("  武器 ","  Weapons ")+n(unsigned(summary.weapon_count)),kGold);
        for (auto &[key,v] : p.look)
            if (fitting::is_outfit_key(key) && v != wardrobe::kValueGame) add(key+"   "+v);
        const int count = int(lines.size());
        page.scroll = std::clamp(page.scroll+move,0,std::max(0,count-vis));
        for (int i=0;i<vis && page.scroll+i<count;++i) {
            auto &[str,color] = lines[page.scroll+i];
            label(66.f+24*i,str,color);
        }
        label(foot,n(page.scroll+1)+"/"+n(count)+tr("  * 首发  ? 未确认  ·  B 返回","  * Lead  ? Unverified  ·  B back"),kDim);
        if (e && e->confirm) page.back();
    }


    static float status_scale(Rect box, float scale) {
        // Keep room for tabs, pouch slots, at least one item and the full comparison footer.
        return std::min({scale, box.h / 286.f, box.w / 390.f});
    }

    bool handle_status_input(const CodexStore &store, const Event &e, Rect box, float s) {
        s = status_scale(box, s);
        if (status_tab == 4) s = std::min({s, box.h / 370.f, box.w / 350.f});
        if (status_tab == 3) s = std::min(s, box.h / (store.live_prog.roster.members[9] ? 380.f : 352.f));
        const bool in_box = e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, box);
        const bool drawer_mouse = (e.mouse_click || e.mouse_wheel_y != 0) && in_box;
        const bool drawer_key = e.cancel || e.up || e.down || e.left || e.right || e.confirm ||
                                (status_tab == 3 && e.action_y) ||
                                ((status_tab == 6 || status_tab == 7) && e.action_x) ||
                                (status_tab == 4 && (e.action_x || e.action_y)) ||
                                ((status_tab == 2 || status_tab == 3) && e.action_x) ||
                                (status_tab == 1 && session.target.is_driver() && (e.action_x || e.action_y));
        if (status_tab==7 && library.mode==PartyLibrary::Running) {
            if (e.cancel) library.back();
            return true;
        }
        if (!drawer_mouse && !drawer_key) return false;

        if (e.cancel) {
            if (status_tab == 7 && library.mode != PartyLibrary::List) { library.back(); return true; }
            if (status_tab == 3 && lineup.comparing) { lineup.comparing = false; return true; }
            if (status_tab == 4 && blade_page.edit.comparing) { blade_page.edit.comparing = false; return true; }
            if (status_tab == 6 && field_page.links) { field_page.links = false; return true; }
            if (status_tab == 6 && field_page.selected) { field_page.selected = 0; return true; }
            if (status_tab == 4 && blade_page.edit.plan) { blade_page.edit = {}; return true; }
            const auto &f = blade_page.filter;
            if (status_tab == 4 && (f.scope || f.role || f.element || f.weapon)) {
                blade_page.filter = {};
                return true;
            }
            if (status_tab == 3 && lineup.plan) { lineup = {}; return true; }
            if (art_page.review) { art_page.review.reset(); return true; }
            if (review) { review.reset(); return true; }
            if (status_tab == 2) { reset_picker(); status_tab = 0; return true; }
            ui::shared_studio_viewport().close_drawers();
            return true;
        }
        uint32_t oid = 0;
        bool drv = false;
        std::string oname;
        current_gear_owner(store, oid, drv, oname);
        if (drv && status_tab == 1) s = std::min(s, box.h / 378.f);
        if (oid != status_last_owner || drv != status_last_driver) {
            reset_picker();
            status_last_owner = oid;
            status_last_driver = drv;
            status_scroll = 0;
            status_affinity_sel = 0;
        }

        const bool en = ui::hub_english();
        const float pad = 12.f * s;
        const float iw = box.w - pad * 2.f;

        const auto tab0 = status_button(box, s, 0);
        const auto tab1 = status_button(box, s, 1);
        const Rect close_b{box.x + box.w - pad - 24.f * s, box.y + 8.f * s, 24.f * s, 24.f * s};
        if (hit_click(e, close_b)) {
            ui::shared_studio_viewport().close_drawers();
            return true;
        }
        const auto tab2 = status_button(box, s, 2);
        const auto tab3 = status_button(box, s, 3);
        const auto tab4 = status_button(box, s, 4);
        if (hit_click(e, status_button(box, s, 7))) { reset_picker(); status_tab = 7; library = {}; return true; }
        if (hit_click(e, status_button(box, s, 6))) { reset_picker(); status_tab = 6; return true; }
        if (hit_click(e, status_button(box, s, 5))) { reset_picker(); status_tab = 5; status_scroll = 0; return true; }
        if (hit_click(e, tab4)) { reset_picker(); status_tab = 4; return true; }
        if (hit_click(e, tab3)) { reset_picker(); status_tab = 3; return true; }
        if (hit_click(e, tab2)) { reset_picker(); status_tab = 2; return true; }
        if (hit_click(e, tab0)) { reset_picker(); status_tab = 0; status_scroll = 0; return true; }
        if (hit_click(e, tab1)) { reset_picker(); status_tab = 1; status_scroll = 0; status_affinity_sel = 0; return true; }
        if (e.left || e.right) {
            const int next_slot = replace_slot + (e.right ? 1 : -1);
            if (status_tab == 2 && drv && next_slot >= 0 && next_slot < 3) {
                reset_picker();
                replace_slot = next_slot;
                return true;
            }
            reset_picker();
            status_tab = (status_tab + (e.right ? 1 : 7)) % 8;
            status_scroll = 0;
            return true;
        }

        if (status_tab == 7) { party_library(store,box,s,nullptr,&e,1.f); return true; }
        if (status_tab == 6) {
            field_skills(store, box, s, nullptr, &e, 1.f);
            return true;
        }
        if (status_tab == 5) {
            const int wheel = (e.mouse_wheel_y < 0.f) - (e.mouse_wheel_y > 0.f);
            status_scroll = std::max(0, status_scroll + 3 * wheel + int(e.down) - int(e.up));
            return true;
        }
        if (status_tab == 4) {
            blade_roster_page(store, oid, drv, box, s, nullptr, &e, 1.f);
            return true;
        }
        if (status_tab == 3) {
            party_page(store, drv ? oid : 0, box, s, nullptr, &e, 1.f);
            return true;
        }
        if (status_tab == 1 && drv) {
            driver_arts(store, oid, box, s, nullptr, &e, 1.f);
            return true;
        }
        const auto partners = collect_status_partners(store, oid, drv, en);
        float y = box.y + 40.f * s;
        if (!partners.empty() && (status_tab != 2 || box.h >= 360*s)) {
            const float chip_y = y + 18.f * s;
            const float gap = 4.f * s;
            const float cw = (iw - gap * float(partners.size() - 1)) / float(partners.size());
            for (size_t i = 0; i < partners.size(); ++i) {
                const Rect cr{box.x + pad + float(i) * (cw + gap), chip_y, cw, 24.f * s};
                if (hit_click(e, cr) && !partners[i].current) {
                    select_character_by_id(partners[i].id, partners[i].is_driver);
                    return true;
                }
            }
            y += 50.f * s;
        }

        const int wheel = (e.mouse_wheel_y < 0.f) - (e.mouse_wheel_y > 0.f);
        if (status_tab == 2) {
            if (!oid || !store.live_prog.valid || !store.live_prog.in_game || store.live_prog.is_torna) {
                reset_picker();
                return true;
            }
            replacement_picker(store, oid, drv, box, y, s, nullptr, &e, 1.f);
            return true;
        }
        if (status_tab == 0) {
            if (e.confirm) { reset_picker(); status_tab = 2; return true; }
            if (wheel || e.up || e.down) {
                status_scroll = std::max(0, status_scroll + wheel + int(e.down) - int(e.up));
            }
            return true;
        }

        if (drv) return true;
        const Rect filt_btn{box.x + box.w - pad - 108.f * s, y, 108.f * s, 22.f * s};
        if (hit_click(e, filt_btn)) {
            status_incomplete_only = !status_incomplete_only;
            status_scroll = 0;
            status_affinity_sel = 0;
            return true;
        }

        codex::LiveProgressSnapshot::ChartTotals totals{};
        const auto rows = collect_status_affinity(store, oid, en, totals);
        const float list_top = y + 28.f * s;
        const float foot_h = 34.f * s;
        const float list_h = std::max(60.f * s, box.y + box.h - list_top - foot_h);
        const float row_h = 46.f * s;
        const int vis = std::max(1, static_cast<int>(list_h / row_h));
        const int n = static_cast<int>(rows.size());
        if (n > 0) {
            status_affinity_sel = std::clamp(status_affinity_sel + int(e.down) - int(e.up) + wheel, 0, n - 1);
            status_scroll = std::clamp(status_scroll, 0, std::max(0, n - vis));
            if (status_affinity_sel < status_scroll) status_scroll = status_affinity_sel;
            if (status_affinity_sel >= status_scroll + vis) status_scroll = status_affinity_sel - vis + 1;

            auto trigger_codex = [&](const StatusAffinityRow &r) {
                if (r.monster_dest != world::AffinityLink::none) xc2::guide::jump_to_monster(r.monster_dest, false);
                else if (r.material_id) xc2::guide::jump_to_material(r.material_id);
                else if (r.pouch_id) xc2::guide::jump_to_pouch(r.pouch_id);
                else if (r.talk_id) xc2::guide::jump_to_talk(r.talk_id);
                else if (r.quest_id) xc2::guide::jump_to_quest(r.quest_id);
                else xc2::guide::jump_to_blade_affinity(oid);
            };

            for (int i = 0; i < vis && status_scroll + i < n; ++i) {
                const auto &r = rows[static_cast<size_t>(status_scroll + i)];
                const Rect rr{box.x + pad, list_top + float(i) * row_h, iw - 8.f * s, row_h - 4.f * s};
                const Rect codex_b{rr.x + rr.w - 64.f * s, rr.y + 4.f * s, 60.f * s, 18.f * s};
                const Rect trav_b{rr.x + rr.w - 64.f * s, rr.y + 23.f * s, 60.f * s, 18.f * s};
                if (hit_click(e, codex_b)) {
                    status_affinity_sel = status_scroll + i;
                    trigger_codex(r);
                    return true;
                }
                if (r.can_travel && hit_click(e, trav_b)) {
                    status_affinity_sel = status_scroll + i;
                    xc2::guide::jump_to_monster(r.monster_dest, true);
                    return true;
                }
                if (hit_click(e, rr)) {
                    status_affinity_sel = status_scroll + i;
                    return true;
                }
            }
            if (e.confirm && status_affinity_sel >= 0 && status_affinity_sel < n) {
                trigger_codex(rows[static_cast<size_t>(status_affinity_sel)]);
                return true;
            }
        }

        const Rect open_all_b{box.x + pad, box.y + box.h - 28.f * s, iw, 22.f * s};
        if (hit_click(e, open_all_b)) {
            xc2::guide::jump_to_blade_affinity(oid);
            return true;
        }
        return true;
    }

    void draw_status_drawer(const CodexStore &store, const Canvas &parent, Rect box, float s, float alpha) {
        Canvas c = parent;
        s = status_scale(box, s);
        if (status_tab == 4) s = std::min({s, box.h / 370.f, box.w / 350.f});
        if (status_tab == 3) s = std::min(s, box.h / (store.live_prog.roster.members[9] ? 380.f : 352.f));
        if (status_tab == 1 && session.target.is_driver()) s = std::min(s, box.h / 378.f);
        c.scale = s;
        ui::sdf::flat_panel(c, box, alpha);
        const bool en = ui::hub_english();
        const float pad = 12.f * s;
        const float iw = box.w - pad * 2.f;

        uint32_t oid = 0;
        bool drv = false;
        std::string oname;
        current_gear_owner(store, oid, drv, oname);

        const auto tab0 = status_button(box, s, 0);
        const auto tab1 = status_button(box, s, 1);
        const Rect close_b{box.x + box.w - pad - 24.f * s, box.y + 8.f * s, 24.f * s, 24.f * s};
        const auto tab2 = status_button(box, s, 2);
        const auto tab3 = status_button(box, s, 3);
        const auto tab4 = status_button(box, s, 4);
        ui::sdf::mini_pill(c, status_button(box, s, 7), tr("预设", "Sets"), status_tab == 7, alpha);
        ui::sdf::mini_pill(c, status_button(box, s, 6), tr("场技", "Field"), status_tab == 6, alpha);
        ui::sdf::mini_pill(c, status_button(box, s, 5), tr("协同", "Team"), status_tab == 5, alpha);
        ui::sdf::mini_pill(c, tab4, tr("异刃", "Blades"), status_tab == 4, alpha);
        ui::sdf::mini_pill(c, tab3, tr("队伍", "Party"), status_tab == 3, alpha);
        ui::sdf::mini_pill(c, tab2, drv ? tr("收纳包", "Pouch") : tr("晶片", "Chip"), status_tab == 2, alpha);
        ui::sdf::mini_pill(c, tab0, tr("概览", "Info"), status_tab == 0, alpha);
        ui::sdf::mini_pill(c, tab1, drv ? tr("武技", "Arts") : tr("牵绊", "Bonds"), status_tab == 1, alpha);
        ui::sdf::mini_pill(c, close_b, "×", false, alpha);

        if (status_tab == 7) { party_library(store,box,s,&c,nullptr,alpha); return; }
        if (status_tab == 6) {
            field_skills(store, box, s, &c, nullptr, alpha);
            return;
        }
        if (status_tab == 5) {
            draw_synergy(store, c, box, s, alpha);
            return;
        }
        if (status_tab == 4) {
            blade_roster_page(store, oid, drv, box, s, &c, nullptr, alpha);
            return;
        }
        if (status_tab == 3) {
            party_page(store, drv ? oid : 0, box, s, &c, nullptr, alpha);
            return;
        }
        if (status_tab == 1 && drv) {
            driver_arts(store, oid, box, s, &c, nullptr, alpha);
            return;
        }
        const auto partners = collect_status_partners(store, oid, drv, en);
        float y = box.y + 40.f * s;
        if (!partners.empty() && (status_tab != 2 || box.h >= 360*s)) {
            ui::sdf::label(c, box.x + pad, y, 11.5f, kCyan,
                           drv ? tr("同调异刃 · 点击快切 3D 视图", "Engaged Blades · Click to view 3D")
                               : tr("所属御刃者 / 同调搭档 · 点击快切", "Driver & Engaged Blades · Click to switch"),
                           iw);
            const float chip_y = y + 18.f * s;
            const float gap = 4.f * s;
            const float cw = (iw - gap * float(partners.size() - 1)) / float(partners.size());
            for (size_t i = 0; i < partners.size(); ++i) {
                const Rect cr{box.x + pad + float(i) * (cw + gap), chip_y, cw, 24.f * s};
                const std::string lbl = (partners[i].is_driver ? tr("御 ", "D ") : "") + partners[i].name;
                ui::sdf::mini_pill(c, cr, lbl, partners[i].current, alpha);
            }
            y += 50.f * s;
        }

        if (!oid || !store.live_prog.valid || store.live_prog.is_torna) {
            reset_picker();
            ui::sdf::label(c, box.x + pad, y + 8.f * s, 13.f, kDim,
                           tr("仅本篇存档可用。", "Requires a base-game save."),
                           iw);
            return;
        }

        if (status_tab == 2) {
            if (!store.live_prog.in_game) {
                ui::sdf::label(c, box.x + pad, y, 12.f, kDim,
                               tr("请进入本篇探索后再替换", "Enter the base game field to replace items."), iw);
                return;
            }
            replacement_picker(store, oid, drv, box, y, s, &c, nullptr, alpha);
            return;
        }
        if (status_tab == 0) {
            struct RowLine {
                std::string text;
                uint32_t col = kWhite;
                float size = 12.5f;
            };
            std::vector<RowLine> lines;
            auto personal_tastes = [&](const world::PouchPreferences &pref) {
                const auto &shops = store.index.shops;
                std::string items, categories;
                for (auto id : pref.items) {
                    auto it = shops.pouch_items.find(id);
                    if (!id || it == shops.pouch_items.end()) continue;
                    if (!items.empty()) items += " · ";
                    items += it->second.name.get(en);
                }
                for (auto id : pref.categories) {
                    auto it = shops.pouch_categories.find(id);
                    if (!id || it == shops.pouch_categories.end()) continue;
                    if (!categories.empty()) categories += " · ";
                    categories += it->second.get(en);
                }
                if (!items.empty()) {
                    auto names = ui::sdf::wrap_two_lines(c, 11.5f, tr("  最爱物品  ", "  Favorite items  ") + items,
                                                         iw - 8*s, en);
                    lines.push_back({names.first, kGold, 11.5f});
                    if (!names.second.empty()) lines.push_back({names.second, kGold, 11.5f});
                }
                if (!categories.empty())
                    lines.push_back({tr("  喜爱品类  ", "  Liked categories  ") + categories, kCyan, 11.5f});
            };
            if (drv) {
                lines.push_back({oname + tr(" · 收纳包", " · Pouch Items"), kGold, 13.5f});
                auto it = store.live_prog.driver_status.find(static_cast<uint16_t>(oid));
                if (it != store.live_prog.driver_status.end()) {
                    const auto &ds = it->second;
                    if (auto p = store.index.driver_preferences.find(oid); p != store.index.driver_preferences.end())
                        personal_tastes(p->second);
                    for (size_t i = 0; i < 3; ++i) {
                        const auto &ps = ds.pouch[i];
                        std::string s_line = tr("  槽 ", "  Slot ") + std::to_string(i + 1) + ": ";
                        if (!ps.unlocked) {
                            lines.push_back({s_line + tr("未解锁", "Locked"), kDim, 12.f});
                        } else if (!ps.item_id) {
                            lines.push_back({s_line + tr("（空）", "(Empty)"), kDim, 12.f});
                        } else {
                            auto pit = store.index.shops.pouch_items.find(ps.item_id);
                            std::string nm = pit != store.index.shops.pouch_items.end()
                                ? pit->second.name.get(en) : ("#" + std::to_string(ps.item_id));
                            if (ps.remaining_sec > 0.f) {
                                const int mins = static_cast<int>(ps.remaining_sec / 60.f);
                                const int secs = static_cast<int>(ps.remaining_sec) % 60;
                                char tb[24]{};
                                std::snprintf(tb, sizeof tb, "  (%d:%02d)", mins, secs);
                                nm += tb;
                            }
                            nm += tr("  ·  库存 ", "  ·  Stock ") + std::to_string(store.live_prog.pouch_owned_count(ps.item_id));
                            lines.push_back({s_line + nm, kMint, 12.5f});
                            if (pit != store.index.shops.pouch_items.end()) {
                                const auto &item = pit->second;
                                if (!item.effects.get(en).empty()) lines.push_back({"      " + item.effects.get(en), kDim, 11.f});
                                Choice tags{};
                                tag_preferences(tags, store, oid, item, en);
                                if (!tags.favorite.empty())
                                    lines.push_back({tr("      最爱物品 · ", "      Favorite item · ") + tags.favorite, kGold, 11.f});
                                if (!tags.category.empty())
                                    lines.push_back({tr("      喜爱品类 · ", "      Liked category · ") + tags.category, kCyan, 11.f});
                            }
                        }
                    }

                    lines.push_back({"", kDim, 6.f});
                    lines.push_back({tr("当前同调武器 · 御刃者武技", "Engaged Weapons · Driver Arts"), kGold, 13.5f});
                    bool any_arts = false;
                    std::unordered_set<uint8_t> shown_wt;
                    for (uint16_t bid : ds.blades) {
                        if (!bid) continue;
                        uint8_t wt = 0;
                        if (auto bit = store.live_prog.blade_status.find(bid);
                            bit != store.live_prog.blade_status.end() && bit->second.wpn_id) {
                            if (auto wit = store.index.weapon_stats.find(bit->second.wpn_id);
                                wit != store.index.weapon_stats.end()) {
                                wt = static_cast<uint8_t>(wit->second.wpn_type);
                            }
                        }
                        if (!wt) {
                            for (const auto &b : store.index.showcase.blades)
                                if (b.id == bid) { wt = b.wpn_type; break; }
                        }
                        if (!wt || !shown_wt.insert(wt).second) continue;
                        auto ait = ds.arts.find(wt);
                        if (ait == ds.arts.end()) continue;
                        std::string arts_str;
                        for (int k = 0; k < 3; ++k) {
                            const uint16_t aid = ait->second[static_cast<size_t>(k)];
                            if (!aid) continue;
                            auto mit = store.index.driver_arts.find(aid);
                            if (mit == store.index.driver_arts.end() || mit->second.cn.empty()) continue;
                            if (!arts_str.empty()) arts_str += " · ";
                            arts_str += mit->second.get(en);
                            if (aid < ds.art_levels.size() && ds.art_levels[aid])
                                arts_str += " Lv." + std::to_string(ds.art_levels[aid]);
                        }
                        if (arts_str.empty()) continue;
                        any_arts = true;
                        std::string wt_nm = lookup_person_name(store, bid, false, en);
                        if (auto wnit = store.index.wpn_type_names.find(wt); wnit != store.index.wpn_type_names.end()) {
                            wt_nm += " (" + wnit->second.get(en) + ")";
                        }
                        if (auto wp = ds.wp.find(wt); wp != ds.wp.end()) wt_nm += "  ·  WP " + std::to_string(wp->second);
                        lines.push_back({"  " + wt_nm, kCyan, 12.f});
                        lines.push_back({"    " + arts_str, kWhite, 12.f});
                    }
                    if (!any_arts) {
                        lines.push_back({tr("  （未检测到已装备武技）", "  (No equipped Driver Arts)"), kDim, 12.f});
                    }
                } else {
                    lines.push_back({tr("  当前御刃者尚未入队", "  Driver not joined yet"), kDim, 12.f});
                }
            } else {
                lines.push_back({oname + tr(" · 核心晶片与武器", " · Core Chip & Weapon"), kGold, 13.5f});
                auto bit = store.live_prog.blade_status.find(static_cast<uint16_t>(oid));
                if (bit != store.live_prog.blade_status.end() && bit->second.wpn_id) {
                    auto wit = store.index.weapon_stats.find(bit->second.wpn_id);
                    if (wit != store.index.weapon_stats.end()) {
                        const auto &ws = wit->second;
                        const std::string chip_lbl = !ws.chip_name.cn.empty()
                            ? ws.chip_name.get(en) : tr("专属 / 初始武器", "Signature / Default");
                        lines.push_back({tr("  晶片: ", "  Chip: ") + chip_lbl, kCyan, 12.5f});
                        if (!ws.name.cn.empty())
                            lines.push_back({tr("  武器: ", "  Weapon: ") + ws.name.get(en), kWhite, 12.f});
                        lines.push_back({tr("  攻击 ", "  ATK ") + std::to_string(ws.damage) +
                                         tr("  ·  暴击 ", "  ·  Crit ") + std::to_string(ws.crit_rate) + "%" +
                                         tr("  ·  格挡 ", "  ·  Block ") + std::to_string(ws.guard_rate) + "%",
                                         kMint, 12.f});
                        auto effect = ui::sdf::wrap_two_lines(c, 11.5f, "  " + chip_effect(ws, en), iw - 8*s, en);
                        lines.push_back({effect.first, kGold, 11.5f});
                        if (!effect.second.empty()) lines.push_back({effect.second, kGold, 11.5f});
                    } else {
                        lines.push_back({tr("  武器 ID #", "  Weapon #") + std::to_string(bit->second.wpn_id), kDim, 12.f});
                    }
                } else {
                    lines.push_back({tr("  （未持有或无实时晶片数据）", "  (Not owned or no live chip data)"), kDim, 12.f});
                }

                if (bit != store.live_prog.blade_status.end()) personal_tastes(bit->second.preferences);
                auto chart_lvl = [&](unsigned role) -> int {
                    auto cit = store.live_prog.charts.find(oid);
                    if (cit == store.live_prog.charts.end() || role >= 10) return -1;
                    int lv = 0;
                    for (int k = 0; k < 5; ++k)
                        if (cit->second[role * 5 + k].unlocked) lv = k + 1;
                    return lv;
                };

                if (auto cit = store.index.blade_combat.find(oid); cit != store.index.blade_combat.end()) {
                    const auto &ci = cit->second;
                    lines.push_back({"", kDim, 6.f});
                    lines.push_back({tr("必杀技 (Specials)", "Specials"), kGold, 13.f});
                    for (int k = 0; k < 3; ++k) {
                        if (ci.specials[k].cn.empty()) continue;
                        const int lv = chart_lvl(static_cast<unsigned>(k + 1));
                        std::string s_line = "  " + std::to_string(k + 1) + ". " + ci.specials[k].get(en);
                        if (lv >= 0) s_line += "   Lv." + std::to_string(lv) + "/5";
                        lines.push_back({s_line, kWhite, 12.f});
                    }
                    lines.push_back({"", kDim, 6.f});
                    lines.push_back({tr("战斗技能 (Battle Skills)", "Battle Skills"), kGold, 13.f});
                    for (int k = 0; k < 3; ++k) {
                        if (ci.battle_skills[k].cn.empty()) continue;
                        const int lv = chart_lvl(static_cast<unsigned>(k + 4));
                        std::string s_line = "  · " + ci.battle_skills[k].get(en);
                        if (lv >= 0) s_line += "   Lv." + std::to_string(lv) + "/5";
                        lines.push_back({s_line, kWhite, 12.f});
                    }
                    bool any_ba = false;
                    for (int k = 0; k < 3; ++k) if (!ci.blade_arts[k].cn.empty()) any_ba = true;
                    if (any_ba) {
                        lines.push_back({"", kDim, 6.f});
                        lines.push_back({tr("异刃武技 (Blade Arts)", "Blade Arts"), kGold, 13.f});
                        std::string ba = "  ";
                        for (int k = 0; k < 3; ++k) {
                            if (ci.blade_arts[k].cn.empty()) continue;
                            if (ba.size() > 2) ba += " · ";
                            ba += ci.blade_arts[k].get(en);
                        }
                        lines.push_back({ba, kCyan, 12.f});
                    }
                }
            }

            const float list_h = std::max(60.f * s, box.y + box.h - y - 24.f * s);
            const float row_h = 20.f * s;
            const int vis = std::max(1, static_cast<int>(list_h / row_h));
            const int n = static_cast<int>(lines.size());
            const int scr = std::clamp(status_scroll, 0, std::max(0, n - vis));
            for (int i = 0; i < vis && scr + i < n; ++i) {
                const auto &ln = lines[static_cast<size_t>(scr + i)];
                if (!ln.text.empty()) {
                    ui::sdf::label(c, box.x + pad, y + float(i) * row_h, ln.size, ln.col, ln.text, iw - 8.f * s);
                }
            }
            if (n > vis) {
                ui::sdf::ScrollbarStyle sb{};
                sb.mode = nxrt::gfx::SdfMode::ChamferBox;
                sb.min_thumb_h = 20.f * s;
                sb.track_rgba = 0x26445866u;
                sb.thumb_rgba0 = 0x70DEEDBBu;
                sb.thumb_rgba1 = 0x70DEEDBBu;
                ui::sdf::scrollbar(c, {box.x + box.w - pad - 4.f * s, y, 3.f * s, list_h}, vis, n, scr, alpha, sb);
            }
            ui::sdf::label(c, box.x + pad, box.y + box.h - 20.f * s, 11.f, kDim,
                           tr("确认键查看替换选项 · 滚轮滚动 · Esc/B 关闭", "Confirm to browse replacements · Wheel to scroll · Esc/B close"),
                           iw);
            return;
        }

        if (drv) {
            ui::sdf::label(c, box.x + pad, y + 8.f * s, 13.f, kDim,
                           tr("请点击上方同调异刃快切，查看其牵绊圆环并直达图鉴或跳跃旅行。",
                              "Click an engaged Blade above to inspect its Affinity Chart and jump to Codex / Skip Travel."),
                           iw);
            return;
        }
        codex::LiveProgressSnapshot::ChartTotals totals{};
        const auto rows = collect_status_affinity(store, oid, en, totals);
        const std::string hdr = totals.known
            ? (tr("已解锁 ", "Unlocked ") + std::to_string(totals.unlocked) + "/" + std::to_string(totals.known))
            : tr("牵绊圆环", "Affinity Chart");
        ui::sdf::label(c, box.x + pad, y + 3.f * s, 13.f, kGold, hdr, iw - 114.f * s);
        const Rect filt_btn{box.x + box.w - pad - 108.f * s, y, 108.f * s, 22.f * s};
        ui::sdf::mini_pill(c, filt_btn,
                           status_incomplete_only ? tr("仅未完成", "Incomplete") : tr("全部节点", "All Nodes"),
                           status_incomplete_only, alpha);

        const float list_top = y + 28.f * s;
        const float foot_h = 34.f * s;
        const float list_h = std::max(60.f * s, box.y + box.h - list_top - foot_h);
        const float row_h = 46.f * s;
        const int vis = std::max(1, static_cast<int>(list_h / row_h));
        const int n = static_cast<int>(rows.size());
        if (n == 0) {
            ui::sdf::label(c, box.x + pad, list_top + 10.f * s, 13.f, kMint,
                           status_incomplete_only ? tr("当前异刃牵绊圆环已全部完成或无可追踪节点。",
                                                       "All Affinity nodes completed or none trackable.")
                                                  : tr("当前异刃无牵绊圆环记录。", "No Affinity Chart records."),
                           iw);
        } else {
            const int scr = std::clamp(status_scroll, 0, std::max(0, n - vis));
            for (int i = 0; i < vis && scr + i < n; ++i) {
                const auto &r = rows[static_cast<size_t>(scr + i)];
                const bool sel = (scr + i == status_affinity_sel);
                const Rect rr{box.x + pad, list_top + float(i) * row_h, iw - 8.f * s, row_h - 4.f * s};
                ui::sdf::pill(c, rr, sel, alpha);
                const float text_w = rr.w - 72.f * s;
                ui::sdf::label(c, rr.x + 8.f * s, rr.y + 4.f * s, 12.5f, r.unlocked ? kMint : kGold, r.title, text_w);
                ui::sdf::label(c, rr.x + 8.f * s, rr.y + 22.f * s, 11.5f, r.unlocked ? kDim : kWhite, r.detail, text_w);

                const Rect codex_b{rr.x + rr.w - 64.f * s, rr.y + 4.f * s, 60.f * s, 18.f * s};
                ui::sdf::mini_pill(c, codex_b, tr("图鉴", "Codex"), false, alpha);
                if (r.can_travel) {
                    const Rect trav_b{rr.x + rr.w - 64.f * s, rr.y + 23.f * s, 60.f * s, 18.f * s};
                    ui::sdf::mini_pill(c, trav_b, tr("跳跃", "Travel"), true, alpha);
                }
            }
            if (n > vis) {
                ui::sdf::ScrollbarStyle sb{};
                sb.mode = nxrt::gfx::SdfMode::ChamferBox;
                sb.min_thumb_h = 20.f * s;
                sb.track_rgba = 0x26445866u;
                sb.thumb_rgba0 = 0x70DEEDBBu;
                sb.thumb_rgba1 = 0x70DEEDBBu;
                ui::sdf::scrollbar(c, {box.x + box.w - pad - 4.f * s, list_top, 3.f * s, list_h}, vis, n, scr, alpha, sb);
            }
        }
        const Rect open_all_b{box.x + pad, box.y + box.h - 28.f * s, iw, 22.f * s};
        ui::sdf::mini_pill(c, open_all_b, tr("在世界图鉴中打开完整牵绊环 ›", "Open Full Affinity Chart in Codex ›"), false, alpha);
    }
    void current_gear_owner(const CodexStore &store, uint32_t &owner_id, bool &is_driver,
                            std::string &owner_name) const {
        owner_id = 0;
        is_driver = false;
        owner_name.clear();
        const bool en = ui::hub_english();
        const auto *it = current_item();
        if (!store.loaded || !it) return;
        if (it->kind == FittingTargetKind::Driver) {
            const auto &d = store.index.showcase.drivers[it->index];
            owner_name = d.name.get(en);
            if (!d.torna) {
                owner_id = d.id;
                is_driver = true;
            }
        } else if (it->kind == FittingTargetKind::Blade) {
            const auto &b = store.index.showcase.blades[it->index];
            owner_name = b.name.get(en);
            if (!b.torna) owner_id = b.id;
        } else if (it->kind == FittingTargetKind::LiveCommonBlade &&
                   it->index < store.live_common_blades.size()) {
            const auto &cb = store.live_common_blades[it->index];
            owner_name = cb.name.get(en);
            owner_id = cb.id;
        }
    }

    void refresh_roster_flags() {
        for (auto &ri : roster) {
            const bool o_dirty = !ri.outfit_key.empty() && session.team_draft.outfit_is_dirty(ri.outfit_key);
            const bool w_dirty = ri.weapon_blade_id >= fitting::wt::kBladeIdMin &&
                                 session.team_draft.weapon_is_dirty(ri.weapon_blade_id);
            const bool o_app = !ri.outfit_key.empty() && session.team_draft.outfit_is_applied(ri.outfit_key);
            const bool w_app = ri.weapon_blade_id >= fitting::wt::kBladeIdMin &&
                               session.team_draft.weapon_is_applied(ri.weapon_blade_id);
            ri.has_draft = o_dirty || w_dirty;
            ri.has_applied = o_app || w_app;
        }
    }

    void rebuild_roster() {
        auto &store = shared_codex_store();
        if (!store.loaded) {
            roster.clear();
            selected = 0;
            return;
        }
        bool has_prev = false;
        FittingTargetKind keep_kind = FittingTargetKind::Blade;
        uint32_t keep_id = 0;
        if (!roster.empty() && selected >= 0 && selected < static_cast<int>(roster.size())) {
            has_prev = true;
            keep_kind = roster[static_cast<size_t>(selected)].kind;
            keep_id = roster[static_cast<size_t>(selected)].id;
        }

        if (!user_picked_tab) {
            filter_tab = store.live_prog.has_active_party() ? 0 : 1;
        }

        roster.clear();
        auto push_driver = [&](size_t i) {
            const auto &d = store.index.showcase.drivers[i];
            const bool unl = store.driver_unlock(d).unlocked;
            const int rank = store.live_prog.active_party_rank_driver(d.id);
            const bool in_p = rank >= 0;
            const bool joined = store.live_prog.driver_joined(d.id);
            const bool mods = store.character_has_mods(wardrobe::Kind::Driver, d.id);
            const uint32_t wbid = (d.torna && d.def_blade_id >= fitting::wt::kBladeIdMin)
                ? fitting::wt::canonical_blade_id(d.def_blade_id) : 0u;
            const std::string okey = d.torna ? std::string{} : store.row_key(wardrobe::Kind::Driver, d.id);
            roster.push_back({FittingTargetKind::Driver, i, d.id, wbid, okey, unl, in_p,
                              in_p ? rank * 10 : 999, joined, mods, false, false});
        };
        auto push_blade = [&](size_t i) {
            const auto &b = store.index.showcase.blades[i];
            const bool unl = store.blade_unlock(b).unlocked;
            const int rank = store.live_prog.active_party_rank_blade(b.id);
            const bool in_p = rank >= 0;
            const bool owned = store.live_prog.owns_blade(b.id);
            const bool mods = store.character_has_mods(wardrobe::Kind::Blade, b.id);
            const uint32_t wbid = fitting::wt::canonical_blade_id(b.id);
            const std::string okey = b.torna ? std::string{} : store.row_key(wardrobe::Kind::Blade, b.id);
            roster.push_back({FittingTargetKind::Blade, i, b.id, wbid, okey, unl, in_p,
                              in_p ? (100 + rank) : 999, owned, mods, false, false});
        };
        auto push_live_common = [&](size_t i) {
            const auto &cb = store.live_common_blades[i];
            const int rank = store.live_prog.active_party_rank_blade(cb.id);
            const bool in_p = rank >= 0;
            const bool owned = true;
            const bool mods = store.character_has_mods(wardrobe::Kind::Blade, cb.id);
            const uint32_t wbid = fitting::wt::canonical_blade_id(cb.id);
            const std::string okey = store.row_key(wardrobe::Kind::Blade, cb.id);
            roster.push_back({FittingTargetKind::LiveCommonBlade, i, cb.id, wbid, okey, true, in_p,
                              in_p ? (150 + rank) : 999, owned, mods, false, false});
        };
        auto push_common = [&](size_t i) {
            const auto &cb = store.index.showcase.common_blades[i];
            const int rank = store.live_prog.active_party_rank_blade(cb.id);
            const bool in_p = rank >= 0;
            const bool owned = store.live_prog.owns_blade(cb.id);
            const bool mods = store.character_has_mods(wardrobe::Kind::Blade, cb.id);
            const uint32_t wbid = fitting::wt::canonical_blade_id(cb.id);
            const std::string okey = store.row_key(wardrobe::Kind::Blade, cb.id);
            roster.push_back({FittingTargetKind::CommonBlade, i, cb.id, wbid, okey, true, in_p,
                              in_p ? (200 + rank) : 999, owned, mods, false, false});
        };

        if (filter_tab == 0) {
            for (size_t i = 0; i < store.index.showcase.drivers.size(); ++i) {
                if (store.live_prog.in_active_party_driver(store.index.showcase.drivers[i].id)) push_driver(i);
            }
            for (size_t i = 0; i < store.index.showcase.blades.size(); ++i) {
                const auto &b = store.index.showcase.blades[i];
                if (b.group != world::BladeGroup::Common && store.live_prog.in_active_party_blade(b.id)) push_blade(i);
            }
            for (size_t i = 0; i < store.live_common_blades.size(); ++i) {
                if (store.live_prog.in_active_party_blade(store.live_common_blades[i].id)) push_live_common(i);
            }
            for (size_t i = 0; i < store.index.showcase.common_blades.size(); ++i) {
                if (store.live_prog.in_active_party_blade(store.index.showcase.common_blades[i].id)) push_common(i);
            }
        } else if (filter_tab == 1) {
            for (size_t i = 0; i < store.index.showcase.drivers.size(); ++i) push_driver(i);
            for (size_t i = 0; i < store.index.showcase.blades.size(); ++i) {
                if (store.index.showcase.blades[i].group != world::BladeGroup::Common) push_blade(i);
            }
            for (size_t i = 0; i < store.live_common_blades.size(); ++i) {
                const auto &cb = store.live_common_blades[i];
                const uint32_t wbid = fitting::wt::canonical_blade_id(cb.id);
                if (store.live_prog.in_active_party_blade(cb.id) ||
                    session.team_draft.weapon_is_dirty(wbid) ||
                    session.team_draft.weapon_is_applied(wbid)) {
                    push_live_common(i);
                }
            }
            for (size_t i = 0; i < store.index.showcase.common_blades.size(); ++i) {
                const auto &cb = store.index.showcase.common_blades[i];
                const uint32_t wbid = fitting::wt::canonical_blade_id(cb.id);
                if (store.live_prog.in_active_party_blade(cb.id) ||
                    session.team_draft.weapon_is_dirty(wbid) ||
                    session.team_draft.weapon_is_applied(wbid)) {
                    push_common(i);
                }
            }
        } else if (filter_tab == 2) {
            for (size_t i = 0; i < store.index.showcase.drivers.size(); ++i) push_driver(i);
        } else if (filter_tab == 3) {
            for (size_t i = 0; i < store.index.showcase.blades.size(); ++i) {
                if (store.index.showcase.blades[i].group != world::BladeGroup::Common) push_blade(i);
            }
        } else if (filter_tab == 4) {
            for (size_t i = 0; i < store.live_common_blades.size(); ++i) push_live_common(i);
            for (size_t i = 0; i < store.index.showcase.common_blades.size(); ++i) push_common(i);
        } else if (filter_tab == 5) {
            for (size_t i = 0; i < store.index.showcase.drivers.size(); ++i) {
                if (store.character_has_mods(wardrobe::Kind::Driver, store.index.showcase.drivers[i].id)) push_driver(i);
            }
            for (size_t i = 0; i < store.index.showcase.blades.size(); ++i) {
                if (store.character_has_mods(wardrobe::Kind::Blade, store.index.showcase.blades[i].id)) push_blade(i);
            }
            for (size_t i = 0; i < store.index.showcase.common_blades.size(); ++i) {
                if (store.character_has_mods(wardrobe::Kind::Blade, store.index.showcase.common_blades[i].id)) push_common(i);
            }
        }

        refresh_roster_flags();

        std::stable_sort(roster.begin(), roster.end(), [](const RosterItem &a, const RosterItem &b) {
            const int ta = ui::studio_logic::wardrobe_roster_tier(a.in_party, a.has_draft, a.owned_or_joined, a.unlocked);
            const int tb = ui::studio_logic::wardrobe_roster_tier(b.in_party, b.has_draft, b.owned_or_joined, b.unlocked);
            if (ta != tb) return ta < tb;
            if (ta == 0 && a.party_rank != b.party_rank) return a.party_rank < b.party_rank;
            return false;
        });

        int match = 0;
        if (has_prev) {
            for (size_t i = 0; i < roster.size(); ++i) {
                if (roster[i].kind == keep_kind && roster[i].id == keep_id) {
                    match = static_cast<int>(i);
                    break;
                }
            }
        }
        selected = roster.empty() ? 0 : std::clamp(match, 0, static_cast<int>(roster.size()) - 1);
    }

    const RosterItem *current_item() const {
        if (roster.empty()) return nullptr;
        return &roster[static_cast<size_t>(std::clamp(selected, 0, static_cast<int>(roster.size()) - 1))];
    }

    ui::StudioVoiceMeta current_voice_meta() const {
        ui::StudioVoiceMeta meta{};
        auto &store = shared_codex_store();
        const auto *it = current_item();
        if (!store.loaded || !it || !it->unlocked) return meta;
        const bool en = ui::hub_english();
        if (it->kind == FittingTargetKind::Driver) {
            const auto &d = store.index.showcase.drivers[it->index];
            if (d.voice_id == 0) return meta;
            meta.valid = true;
            meta.speaker_id = d.voice_id;
            meta.speaker_name = d.name.get(en);
            meta.speaker_color = d.torna ? kCyan : kGold;
        } else if (it->kind == FittingTargetKind::Blade) {
            const auto &b = store.index.showcase.blades[it->index];
            if (b.voice_id == 0) return meta;
            meta.valid = true;
            meta.speaker_id = b.voice_id;
            meta.menu_voices = b.menu_voices;
            meta.speaker_name = b.name.get(en);
            meta.speaker_color = element_color(b.element);
        }
        return meta;
    }

    ui::StudioViewportViewConfig view_config() const {
        ui::StudioViewportViewConfig cfg{};
        cfg.is_character = true;
        cfg.allow_quick_fit = false;
        cfg.can_cycle_stance = true;
        auto &store = shared_codex_store();
        const auto *it = current_item();
        if (!store.loaded || !it) return cfg;
        const bool en = ui::hub_english();
        const char *stance_lbl = preview_weapon ? tr("晶片预览", "Chip preview")
                               : (session.stance == studio::WeaponStance::Drawn) ? tr("拔刀", "Drawn")
                               : (session.stance == studio::WeaponStance::Sheathed) ? tr("收刀", "Sheathed")
                                                                                    : tr("隐武", "Unarmed");
        const auto &lks = session.looks(store);
        const std::string ov_nm = session.draft.fit_game || lks.empty()
            ? tr("游戏默认", "Game Default")
            : lks[std::clamp(session.draft.outfit_idx, 0, static_cast<int>(lks.size()) - 1)].name.get(en);
        if (const auto *d = session.driver_entry(store)) {
            cfg.header_top = std::string(d->torna ? tr("试衣间 · 伊拉御刃者 · ", "Fitting Room · Torna Driver · ")
                                                  : tr("试衣间 · 御刃者 · ", "Fitting Room · Driver · ")) +
                             ov_nm + " · " + stance_lbl;
            cfg.header_title = d->name.get(en);
            cfg.screenshot_tag = d->name.get(true);
        } else if (const auto *b = session.blade_entry(store)) {
            cfg.header_top = std::string((it->kind == FittingTargetKind::CommonBlade || it->kind == FittingTargetKind::LiveCommonBlade)
                                             ? tr("试衣间 · 普通异刃 · ", "Fitting Room · Common Blade · ")
                                             : (b->torna ? tr("试衣间 · 伊拉异刃 · ", "Fitting Room · Torna Blade · ")
                                                         : tr("试衣间 · 异刃 · ", "Fitting Room · Blade · "))) +
                             ov_nm + " · " + stance_lbl;
            cfg.header_title = b->name.get(en);
            cfg.screenshot_tag = b->name.get(true);
        }
        return cfg;
    }

    Rect status_box(Rect view, float s) const {
        const float width = std::min(374.f*s, view.w*0.52f);
        return {view.x + view.w - width, view.y, width, view.h};
    }

    Rect model_view_rect(const WardrobeLayout &w, float s) const {
        const auto &vp = ui::shared_studio_viewport();
        if (vp.pure_view()) return w.view_rect;
        if (picker_open() || presets_open() || gear_open() || status_open()) {
            const Rect dbox = status_open() ? status_box(w.view_rect, s) : vp.quick_fit_drawer_rect(w.view_rect, s);
            const float left_w = dbox.x - w.view_rect.x - 8.f * s;
            if (left_w >= 200.f * s) {
                return {w.view_rect.x, w.view_rect.y, left_w, w.view_rect.h};
            }
        } else if (tools_open()) {
            const float left_w = w.tools_pop.x - w.view_rect.x - 8.f * s;
            if (left_w >= 200.f * s) {
                return {w.view_rect.x, w.view_rect.y, left_w, w.view_rect.h};
            }
        }
        return w.view_rect;
    }

    void focus_current_character(bool reset_team_draft) {
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        vp.sync_voice(current_voice_meta(), active);
        const auto *it = current_item();
        if (!active || !store.loaded || !it || !it->unlocked) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        const bool same_char = session_initialized && session.target.valid &&
                               session.target.kind == it->kind && session.target.entry_index == it->index;
        if (!same_char) reset_picker();
        if (reset_team_draft || !session_initialized) {
            session.begin_for(store, it->as_target(), 0, studio::WeaponStance::Drawn);
            session_initialized = true;
        } else {
            session.focus_target(store, it->as_target(), session.stance);
        }
        picker_scroll = 0;
        refresh_roster_flags();
        sync_model_only(/*preserve_camera=*/same_char);
    }

    // Reconcile on tick, including after cancel, roster changes and live inventory refresh.
    void sync_chip_preview(const CodexStore &store) {
        uint32_t owner = 0, wid = 0;
        if (status_open() && status_tab == 2 && session_initialized && store.loaded) {
            const auto *blade = session.blade_entry(store);
            if (blade && !blade->torna && blade->id) {
                const auto &rows = replacement_rows(store, blade->id, false);
                if (!rows.empty()) {
                    const auto &p = rows[std::clamp(replace_index, 0, int(rows.size()) - 1)].plan;
                    const auto target = compare_current ? p.before : p.after;
                    if (store.index.weapon_stats.at(target).preview(store.index.showcase)) {
                        owner = p.owner;
                        wid = target;
                    }
                } else if (compare_current && feedback == Result::Applied) {
                    auto it = store.live_prog.blade_status.find(blade->id);
                    if (it != store.live_prog.blade_status.end()) {
                        owner = blade->id;
                        wid = it->second.wpn_id;
                    }
                }
            }
        }
        if (preview_owner == owner && preview_weapon == wid) return;
        preview_owner = owner;
        preview_weapon = wid;
        sync_model_only();
    }

    void sync_model_only(bool preserve_camera = true) {
        auto &store = shared_codex_store();
        const auto *it = current_item();
        if (!active || !store.loaded || !it || !it->unlocked) {
            studio::set_active(false);
            return;
        }
        const world::WeaponEntry *preview = nullptr;
        if (preview_weapon && status_open() && status_tab == 2 && it->id == preview_owner) {
            auto w = store.index.weapon_stats.find(preview_weapon);
            if (w != store.index.weapon_stats.end()) preview = w->second.preview(store.index.showcase);
        }
        auto req = session.build_request(store, preview);
        if (req.model_path.empty()) {
            studio::set_active(false);
            return;
        }
        req.preserve_camera = preserve_camera;
        studio::set_active(true);
        studio::request_model(req);
    }

    // ---- Popover 1: Appearance Picker (Outfits & Weapons) ----

    std::vector<PickerEntry> build_picker_entries(const CodexStore &store) const {
        std::vector<PickerEntry> out;
        const bool en = ui::hub_english();
        if (picker_tab == 0) {
            const bool ocap = session.outfit_capable(store);
            const auto &lks = session.looks(store);
            const std::string app_v = ocap ? session.team_draft.applied_outfit(session.fit_key) : std::string(wardrobe::kValueGame);
            const std::string des_v = ocap ? session.team_draft.desired_outfit(session.fit_key) : std::string(wardrobe::kValueGame);
            const auto opts = session.options(store);
            {
                PickerEntry e{};
                e.kind = 0;
                e.data_index = 0;
                e.label = tr("跟随游戏（不更改）", "Follow Game (Unchanged)");
                e.selected = session.draft.fit_game;
                e.applied = (app_v == wardrobe::kValueGame);
                e.enabled = ocap;
                if (e.selected && des_v != app_v) { e.tag = tr("试穿中", "Preview"); e.tag_color = kMint; }
                else if (e.applied && ocap) { e.tag = tr("已生效", "Active"); e.tag_color = kCyan; }
                out.push_back(std::move(e));
            }
            for (size_t i = 0; i < lks.size(); ++i) {
                const auto &ov = lks[i];
                const std::string val = fitting::value(ov);
                const bool unlocked = session.target.is_driver()
                    ? (session.driver_entry(store) ? store.driver_outfit_unlock(*session.driver_entry(store), static_cast<int>(i)).unlocked : true)
                    : (session.blade_entry(store) ? store.blade_outfit_unlock(*session.blade_entry(store), static_cast<int>(i)).unlocked : true);
                const bool selectable = ocap && unlocked && !val.empty() &&
                                        opts.contains(session.fit_key) && opts.at(session.fit_key).contains(val);
                PickerEntry e{};
                e.kind = 1;
                e.data_index = static_cast<int>(i);
                e.label = (ov.is_mod ? "[MOD] " : "") + ov.name.get(en);
                e.selected = (!session.draft.fit_game && session.draft.outfit_idx == static_cast<int>(i));
                e.applied = ocap && !val.empty() && (app_v == val);
                e.enabled = selectable;
                if (!unlocked) {
                    e.tag = tr("锁定", "Locked"); e.tag_color = kDim;
                } else if (!selectable) {
                    e.tag = tr("仅鉴赏", "Gallery"); e.tag_color = kDim;
                } else if (e.selected && des_v != app_v) {
                    e.tag = tr("试穿中", "Preview"); e.tag_color = kMint;
                } else if (e.applied) {
                    e.tag = tr("已生效", "Active"); e.tag_color = kCyan;
                } else if (ov.is_mod) {
                    e.tag = "MOD"; e.tag_color = kGold;
                }
                out.push_back(std::move(e));
            }
            return out;
        }

        if (!session.weapon_capable(store)) return out;
        const uint32_t bid = session.target_weapon_blade_id(store);
        const uint8_t target_wt = session.target_weapon_type(store);
        const auto app_sl = session.team_draft.applied_weapon(bid);
        const auto des_sl = session.team_draft.desired_weapon(bid);
        const auto def_sl = session.target_default_weapon(store);

        {
            PickerEntry e{};
            e.kind = 0;
            e.slot = {0, 0};
            e.label = tr("跟随核心芯片（原版）", "Follow Core Chip (Stock)");
            e.selected = (des_sl.r == 0u && des_sl.l == 0u);
            e.applied = (app_sl.r == 0u && app_sl.l == 0u);
            if (e.selected && (des_sl.r != app_sl.r || des_sl.l != app_sl.l)) {
                e.tag = tr("试穿中", "Preview"); e.tag_color = kMint;
            } else if (e.applied) {
                e.tag = tr("已生效", "Active"); e.tag_color = kCyan;
            }
            out.push_back(std::move(e));
        }
        if (def_sl.r != 0u || def_sl.l != 0u) {
            const int def_wi = session.find_weapon(store, def_sl);
            const std::string def_nm = (def_wi >= 0)
                ? store.index.showcase.weapons[static_cast<size_t>(def_wi)].name.get(en)
                : (std::string("Rsc ") + std::to_string(def_sl.r));
            PickerEntry e{};
            e.kind = 1;
            e.slot = def_sl;
            e.label = std::string(tr("锁定初始武器 · ", "Lock Default · ")) + def_nm;
            e.selected = (des_sl.r == def_sl.r && des_sl.l == def_sl.l);
            e.applied = (app_sl.r == def_sl.r && app_sl.l == def_sl.l);
            if (e.selected && (des_sl.r != app_sl.r || des_sl.l != app_sl.l)) {
                e.tag = tr("试穿中", "Preview"); e.tag_color = kMint;
            } else if (e.applied) {
                e.tag = tr("已生效", "Active"); e.tag_color = kCyan;
            } else {
                e.tag = tr("本刃初始", "Default"); e.tag_color = kGold;
            }
            out.push_back(std::move(e));
        }

        uint8_t want_wt = 0u;
        if (session.cross_type_weapons && picker_wt_filter > 0 &&
            static_cast<size_t>(picker_wt_filter - 1) < store.index.showcase.weapon_types.size()) {
            want_wt = store.index.showcase.weapon_types[static_cast<size_t>(picker_wt_filter - 1)].id;
        }

        for (size_t i = 0; i < store.index.showcase.weapons.size(); ++i) {
            const auto &we = store.index.showcase.weapons[i];
            if (!store.weapon_unlock(we).unlocked) continue;
            if (!session.cross_type_weapons) {
                if (we.wpn_type != target_wt) continue;
            } else if (want_wt != 0u && we.wpn_type != want_wt) {
                continue;
            }
            const bool is_cross = fitting::is_cross_type_weapon(target_wt, we.wpn_type);
            PickerEntry e{};
            e.kind = 2;
            e.data_index = static_cast<int>(i);
            e.slot = {we.rsc_r, we.rsc_l};
            e.cross_type = is_cross;
            e.label = session.cross_type_weapons
                ? ("[" + we.wpn_type_name.get(en) + "] " + we.name.get(en))
                : we.name.get(en);
            e.selected = (des_sl.r == we.rsc_r && des_sl.l == we.rsc_l);
            e.applied = (app_sl.r == we.rsc_r && app_sl.l == we.rsc_l);
            if (e.selected && (des_sl.r != app_sl.r || des_sl.l != app_sl.l)) {
                e.tag = is_cross ? tr("跨类试穿", "Cross Preview") : tr("试穿中", "Preview");
                e.tag_color = is_cross ? kWarn : kMint;
            } else if (e.applied) {
                e.tag = is_cross ? tr("跨类生效", "Cross Active") : tr("已生效", "Active");
                e.tag_color = is_cross ? kWarn : kCyan;
            } else if (we.is_exclusive) {
                e.tag = tr("专属", "Excl"); e.tag_color = kGold;
            }
            out.push_back(std::move(e));
        }
        return out;
    }

    bool handle_picker_input(CodexStore &store, const Event &e, Rect box, float s) {
        auto &vp = ui::shared_studio_viewport();
        if (e.cancel) {
            vp.close_drawers();
            return true;
        }
        const float pad = 8.f * s;
        const float hdr_h = 26.f * s;
        const Rect close_btn{box.x + box.w - 28.f * s, box.y + 4.f * s, 24.f * s, 22.f * s};
        if (hit_click(e, close_btn)) {
            vp.close_drawers();
            return true;
        }
        const float tab_y = box.y + hdr_h + 4.f * s;
        const float tab_w = (box.w - 2.f * pad - 6.f * s) * 0.5f;
        const Rect tab_out{box.x + pad, tab_y, tab_w, 24.f * s};
        const Rect tab_wpn{tab_out.x + tab_w + 6.f * s, tab_y, tab_w, 24.f * s};
        if (hit_click(e, tab_out)) { picker_tab = 0; picker_scroll = 0; return true; }
        if (hit_click(e, tab_wpn)) { picker_tab = 1; picker_scroll = 0; return true; }

        float list_y = tab_y + 30.f * s;
        if (picker_tab == 1) {
            const float frow_h = 24.f * s;
            const Rect cross_pill{box.x + pad, list_y, (box.w - 2.f * pad - 6.f * s) * 0.46f, frow_h};
            const Rect wt_pill{cross_pill.x + cross_pill.w + 6.f * s, list_y,
                               box.w - 2.f * pad - cross_pill.w - 6.f * s, frow_h};
            if (hit_click(e, cross_pill)) {
                session.perform_action(store, 10, 1);
                picker_scroll = 0;
                return true;
            }
            if (session.cross_type_weapons && hit_click(e, wt_pill)) {
                const int wtn = static_cast<int>(store.index.showcase.weapon_types.size()) + 1;
                const int dir = (e.mouse_x < wt_pill.x + wt_pill.w * 0.5f) ? -1 : 1;
                picker_wt_filter = (picker_wt_filter + dir + wtn) % wtn;
                picker_scroll = 0;
                return true;
            }
            list_y += frow_h + 6.f * s;
            if (session.cross_type_weapons) list_y += 20.f * s;
        }

        const Rect list_area{box.x + pad, list_y, box.w - 2.f * pad, box.y + box.h - list_y - 8.f * s};
        const auto items = build_picker_entries(store);
        const float pitch = 28.f * s;
        const int vis = std::max(1, static_cast<int>(list_area.h / pitch));
        const int max_scr = std::max(0, static_cast<int>(items.size()) - vis);
        if (in_rect(e, list_area) && std::fabs(e.mouse_wheel_y) > 0.001f) {
            picker_scroll = std::clamp(picker_scroll + (e.mouse_wheel_y < 0.f ? 2 : -2), 0, max_scr);
            return true;
        }
        picker_scroll = std::clamp(picker_scroll, 0, max_scr);
        for (int j = 0; j < vis && picker_scroll + j < static_cast<int>(items.size()); ++j) {
            const Rect rrow{list_area.x, list_area.y + j * pitch, list_area.w - 6.f * s, pitch - 3.f * s};
            if (!hit_click(e, rrow)) continue;
            const auto &pe = items[static_cast<size_t>(picker_scroll + j)];
            if (!pe.enabled) return true;
            if (picker_tab == 0) {
                session.set_outfit_pick(store, pe.data_index, pe.kind == 0);
            } else {
                if (pe.kind == 0) session.set_weapon_pick(store, -1);
                else if (pe.kind == 1) session.lock_own_weapon(store);
                else session.set_weapon_pick(store, pe.data_index);
            }
            refresh_roster_flags();
            sync_model_only();
            return true;
        }
        return in_rect(e, box) && (e.mouse_click || e.mouse_down || std::fabs(e.mouse_wheel_y) > 0.001f);
    }

    void draw_picker_drawer(const CodexStore &store, const Canvas &c, Rect box, float s, float alpha) const {
        const bool en = ui::hub_english();
        nxrt::gfx::SdfDrawParams bg{};
        bg.mode = nxrt::gfx::SdfMode::ChamferBox;
        bg.x = box.x; bg.y = box.y; bg.w = box.w; bg.h = box.h;
        bg.bevel_px = 8.f * s; bg.border_px = 1.1f * s; bg.alpha = alpha;
        bg.fill_rgba0 = 0x0E2232F8u; bg.fill_rgba1 = 0x06111AF8u; bg.border_rgba = 0x63CDE8B0u;
        c.emit_sdf(bg);

        const float pad = 8.f * s;
        const float hdr_h = 26.f * s;
        ui::sdf::label(c, box.x + pad + 2.f * s, box.y + 6.f * s, 13.f, kGold,
                       tr("外观与武器选单", "Outfit & Weapon Picker"), box.w - 40.f * s);
        ui::sdf::label(c, box.x + box.w - 22.f * s, box.y + 5.f * s, 14.f, kCyan, "×", 18.f * s);

        const float tab_y = box.y + hdr_h + 4.f * s;
        const float tab_w = (box.w - 2.f * pad - 6.f * s) * 0.5f;
        const Rect tab_out{box.x + pad, tab_y, tab_w, 24.f * s};
        const Rect tab_wpn{tab_out.x + tab_w + 6.f * s, tab_y, tab_w, 24.f * s};
        ui::sdf::mini_pill(c, tab_out,
                           std::string(tr("服装 (", "Outfits (")) + std::to_string(session.looks(store).size()) + ")",
                           picker_tab == 0, alpha);
        ui::sdf::mini_pill(c, tab_wpn,
                           session.weapon_capable(store) ? tr("武器幻化", "Weapons") : tr("无武器幻化", "No Weapon"),
                           picker_tab == 1, alpha, session.weapon_capable(store));

        float list_y = tab_y + 30.f * s;
        if (picker_tab == 1) {
            const float frow_h = 24.f * s;
            const Rect cross_pill{box.x + pad, list_y, (box.w - 2.f * pad - 6.f * s) * 0.46f, frow_h};
            const Rect wt_pill{cross_pill.x + cross_pill.w + 6.f * s, list_y,
                               box.w - 2.f * pad - cross_pill.w - 6.f * s, frow_h};
            ui::sdf::mini_pill(c, cross_pill,
                               session.cross_type_weapons ? tr("跨类型：开", "Cross-Type: On") : tr("仅同类型", "Same Type"),
                               session.cross_type_weapons, alpha);
            std::string wt_lbl = tr("当前武器大类", "Current Weapon Type");
            if (session.cross_type_weapons) {
                if (picker_wt_filter == 0 ||
                    static_cast<size_t>(picker_wt_filter - 1) >= store.index.showcase.weapon_types.size()) {
                    wt_lbl = tr("‹ 全部武器大类 ›", "‹ All Types ›");
                } else {
                    wt_lbl = "‹ " + store.index.showcase.weapon_types[static_cast<size_t>(picker_wt_filter - 1)].name.get(en) + " ›";
                }
            }
            ui::sdf::mini_pill(c, wt_pill, wt_lbl, session.cross_type_weapons && picker_wt_filter > 0,
                               alpha, session.cross_type_weapons);
            list_y += frow_h + 6.f * s;
            if (session.cross_type_weapons) {
                ui::sdf::label(c, box.x + pad + 2.f * s, list_y + 1.f * s, 11.f, kWarn,
                               tr("[!] 跨武器类型可能穿模，建议先预览再确认换装",
                                  "[!] Cross-type weapons may clip · preview before applying"),
                               box.w - 2.f * pad);
                list_y += 20.f * s;
            }
        }

        const Rect list_area{box.x + pad, list_y, box.w - 2.f * pad, box.y + box.h - list_y - 8.f * s};
        const auto items = build_picker_entries(store);
        if (items.empty()) {
            ui::sdf::label(c, list_area.x + 6.f * s, list_area.y + 12.f * s, 12.5f, kDim,
                           tr("此角色暂无可选项", "No options for this character"), list_area.w);
            return;
        }
        const float pitch = 28.f * s;
        const int vis = std::max(1, static_cast<int>(list_area.h / pitch));
        const int max_scr = std::max(0, static_cast<int>(items.size()) - vis);
        const int scr = std::clamp(picker_scroll, 0, max_scr);
        for (int j = 0; j < vis && scr + j < static_cast<int>(items.size()); ++j) {
            const auto &pe = items[static_cast<size_t>(scr + j)];
            const Rect rrow{list_area.x, list_area.y + j * pitch, list_area.w - 8.f * s, pitch - 3.f * s};
            ui::sdf::box(c, rrow, pe.selected, alpha);
            const float tag_w = pe.tag.empty() ? 0.f : (ui::sdf::text_width(c, 10.5f * s, pe.tag) + 10.f * s);
            const uint32_t col = !pe.enabled ? kDim : (pe.selected ? (pe.cross_type ? kWarn : kGold) : kWhite);
            ui::sdf::label(c, rrow.x + 7.f * s, rrow.y + (rrow.h - 13.f * s) * 0.5f, 11.5f, col,
                           pe.label, rrow.w - tag_w - 14.f * s);
            if (!pe.tag.empty()) {
                ui::sdf::label(c, rrow.x + rrow.w - tag_w - 2.f * s, rrow.y + (rrow.h - 12.f * s) * 0.5f,
                               10.5f, pe.tag_color, pe.tag, tag_w);
            }
        }
        ui::sdf::ScrollbarStyle sb{};
        sb.mode = nxrt::gfx::SdfMode::ChamferBox;
        sb.corner_px = 1.5f * s;
        sb.min_thumb_h = 20.f * s;
        sb.max_thumb_ratio = 1.f;
        sb.track_rgba = 0x26445866u;
        sb.thumb_rgba0 = 0x70DEEDBBu;
        sb.thumb_rgba1 = 0x70DEEDBBu;
        ui::sdf::scrollbar(c, {list_area.x + list_area.w - 4.f * s, list_area.y, 3.f * s, list_area.h},
                           vis, static_cast<int>(items.size()), scr, alpha, sb);
    }

    // ---- Popover 2: 8-Slot Team Presets Drawer (Linear: Preview -> Apply) ----

    struct PresetDrawerRects {
        Rect close_btn{};
        std::array<Rect, 8> slot_rows{};
        Rect preview_btn{};
        Rect save_btn{};
        Rect rename_btn{};
        Rect delete_btn{};
        Rect hint_bar{};
    };

    PresetDrawerRects compute_preset_rects(Rect box, float s) const {
        PresetDrawerRects pr{};
        const float pad = 10.f * s;
        const float iw = box.w - 2.f * pad;
        pr.close_btn = {box.x + box.w - 28.f * s, box.y + 4.f * s, 24.f * s, 22.f * s};

        const float list_top = box.y + 48.f * s;
        const float foot_h = 84.f * s;
        const float list_h = std::max(120.f * s, box.h - (list_top - box.y) - foot_h);
        const float row_h = list_h / 8.f;
        for (int i = 0; i < 8; ++i) {
            pr.slot_rows[static_cast<size_t>(i)] = {box.x + pad, list_top + i * row_h, iw, std::max(18.f * s, row_h - 3.f * s)};
        }

        const float b1y = list_top + list_h + 6.f * s;
        const float bh = 26.f * s;
        const float half = (iw - 6.f * s) * 0.5f;
        pr.preview_btn = {box.x + pad, b1y, half, bh};
        pr.save_btn    = {box.x + pad + half + 6.f * s, b1y, half, bh};

        const float b2y = b1y + bh + 5.f * s;
        pr.rename_btn  = {box.x + pad, b2y, half, bh};
        pr.delete_btn  = {box.x + pad + half + 6.f * s, b2y, half, bh};

        pr.hint_bar = {box.x + pad, b2y + bh + 3.f * s, iw, 16.f * s};
        return pr;
    }

    bool handle_presets_input(CodexStore &store, const Event &e, Rect box, float s) {
        auto &vp = ui::shared_studio_viewport();
        if (e.cancel) {
            if (session.pending >= 0) {
                session.pending = -1;
                session.notice.clear();
                session.notice_warn = false;
                return true;
            }
            vp.close_drawers();
            return true;
        }
        const auto pr = compute_preset_rects(box, s);
        if (hit_click(e, pr.close_btn)) {
            vp.close_drawers();
            return true;
        }
        for (int i = 0; i < 8; ++i) {
            if (hit_click(e, pr.slot_rows[static_cast<size_t>(i)])) {
                session.slot = i;
                session.pending = -1;
                return true;
            }
        }
        if (hit_click(e, pr.preview_btn)) {
            if (session.perform_action(store, 5, 1)) {
                rebuild_roster();
                sync_model_only();
                vp.close_drawers();
            }
            return true;
        }
        if (hit_click(e, pr.save_btn)) {
            session.perform_action(store, 7, 1);
            return true;
        }
        if (hit_click(e, pr.rename_btn)) {
            session.perform_action(store, 8, 1);
            return true;
        }
        if (hit_click(e, pr.delete_btn)) {
            session.perform_action(store, 9, 1);
            return true;
        }
        return in_rect(e, box) && (e.mouse_click || e.mouse_down || std::fabs(e.mouse_wheel_y) > 0.001f);
    }

    void draw_presets_drawer(const CodexStore &store, const Canvas &c, Rect box, float s, float alpha) const {
        nxrt::gfx::SdfDrawParams bg{};
        bg.mode = nxrt::gfx::SdfMode::ChamferBox;
        bg.x = box.x; bg.y = box.y; bg.w = box.w; bg.h = box.h;
        bg.bevel_px = 8.f * s; bg.border_px = 1.1f * s; bg.alpha = alpha;
        bg.fill_rgba0 = 0x0E2232F8u; bg.fill_rgba1 = 0x06111AF8u; bg.border_rgba = 0xF5D27AB0u;
        c.emit_sdf(bg);

        const float pad = 10.f * s;
        ui::sdf::label(c, box.x + pad, box.y + 7.f * s, 13.5f, kGold,
                       tr("套装方案（全队 8 槽）", "Team Presets (8 Slots)"), box.w - 40.f * s);
        ui::sdf::label(c, box.x + box.w - 22.f * s, box.y + 6.f * s, 14.f, kCyan, "×", 18.f * s);
        ui::sdf::label(c, box.x + pad, box.y + 27.f * s, 11.f, kDim,
                       tr("试穿后点底部「确认换装」生效 · 保存仅记录已生效外观",
                          "Preview then click Apply · Save stores active in-game look"),
                       box.w - 2.f * pad);

        const auto pr = compute_preset_rects(box, s);
        const auto &book = store.sidecar_prog.wardrobe_presets;
        for (int i = 0; i < 8; ++i) {
            const Rect rrow = pr.slot_rows[static_cast<size_t>(i)];
            const auto &sl = book[static_cast<size_t>(i)];
            const auto sum = fitting::summarize_team_look(sl);
            const bool is_sel = (session.slot == i);
            ui::sdf::box(c, rrow, is_sel, alpha);

            std::string title = std::to_string(i + 1) + ". ";
            if (sum.empty) {
                title += tr("空槽位", "Empty Slot");
            } else if (sl.contains("name") && !sl.at("name").empty()) {
                title += sl.at("name");
            } else {
                title += std::string(tr("套装方案 ", "Preset ")) + std::to_string(i + 1);
            }

            std::string meta;
            uint32_t mcol = kDim;
            if (!sum.empty) {
                meta = std::to_string(sum.outfit_count) + tr("衣 · ", "o / ") +
                       std::to_string(sum.weapon_count) + tr("武", "w");
                mcol = (session.team_draft.loaded_preset_slot == i) ? kMint : kCyan;
            }
            const float mw = meta.empty() ? 0.f : (ui::sdf::text_width(c, 11.f * s, meta) + 10.f * s);
            const uint32_t tcol = sum.empty ? kDim : (is_sel ? kGold : kWhite);
            ui::sdf::label(c, rrow.x + 8.f * s, rrow.y + (rrow.h - 13.f * s) * 0.5f, 11.5f, tcol,
                           title, rrow.w - mw - 14.f * s);
            if (!meta.empty()) {
                ui::sdf::label(c, rrow.x + rrow.w - mw - 2.f * s, rrow.y + (rrow.h - 12.f * s) * 0.5f,
                               11.f, mcol, meta, mw);
            }
        }

        const bool occ = !book[static_cast<size_t>(session.slot)].empty();
        const bool dirty = session.team_draft.dirty();
        ui::sdf::mini_pill(c, pr.preview_btn, tr("试穿预览", "Preview"), occ, alpha, occ);
        ui::sdf::mini_pill(c, pr.save_btn,
                           session.pending == 7 ? tr("确认覆盖？", "Overwrite?")
                                                : (occ ? tr("覆盖为已生效", "Save Active") : tr("保存已生效", "Save Active")),
                           session.pending == 7, alpha, !dirty);
        ui::sdf::mini_pill(c, pr.rename_btn, tr("更名", "Rename"), false, alpha, occ);
        ui::sdf::mini_pill(c, pr.delete_btn,
                           session.pending == 9 ? tr("确认删除？", "Delete?") : tr("删除", "Delete"),
                           session.pending == 9, alpha, occ);

        if (dirty) {
            ui::sdf::label(c, pr.hint_bar.x, pr.hint_bar.y, 10.5f, kWarn,
                           tr("[!] 有未生效的试穿改动，请先「确认换装」再保存",
                              "[!] Click Apply first before saving a preset"),
                           pr.hint_bar.w);
        }
    }

    // ---- Popover 3: Quick Tools Popover (Full-Sentence F1 Parity Actions) ----

    struct ToolsDrawerRects {
        Rect close_btn{};
        std::array<Rect, 5> btns{};
        Rect clothes{}, weapons{}, refresh{};
        Rect foot{};
    };

    ToolsDrawerRects compute_tools_rects(Rect box, float s) const {
        ToolsDrawerRects trc{};
        const float pad = 10.f * s;
        const float iw = box.w - 2.f * pad;
        trc.close_btn = {box.x + box.w - 28.f * s, box.y + 4.f * s, 24.f * s, 22.f * s};
        const float y0 = box.y + 34.f * s;
        const float step = (box.h - 58.f * s) / 7.f;
        const float gap = 4.f * s;
        const float bh = step - gap;
        const float half = (iw - gap) * .5f;
        trc.clothes = {box.x + pad, y0, half, bh};
        trc.weapons = {box.x + pad + half + gap, y0, half, bh};
        for (int i = 0; i < 5; ++i)
            trc.btns[i] = {box.x + pad, y0 + (i + 1) * step, iw, bh};
        trc.refresh = {box.x + pad, y0 + 6 * step, iw, bh};
        trc.foot = {box.x + pad, y0 + 7 * step, iw, 18.f * s};
        return trc;
    }

    bool handle_tools_input(CodexStore &store, const Event &e, Rect box, float s) {
        auto &vp = ui::shared_studio_viewport();
        if (e.cancel) {
            vp.close_drawers();
            return true;
        }
        const auto trc = compute_tools_rects(box, s);
        if (hit_click(e, trc.close_btn)) {
            vp.close_drawers();
            return true;
        }
        if (hit_click(e, trc.refresh)) {
            actions::request_appearance_refresh();
            session.pending = -1;
            session.notice = tr("已请求刷新当前生效外观 · 探索时执行", "Active look will refresh in the field");
            session.notice_warn = false;
            vp.close_drawers();
            return true;
        }
        if (hit_click(e, trc.clothes) || hit_click(e, trc.weapons)) {
            const auto key = hit_click(e, trc.clothes) ? fitting::clothes_on : fitting::weapon_on;
            auto &look = session.team_draft.desired;
            look[key] = fitting::bool_flag(look, key) ? "false" : "true";
            session.pending = -1;
            session.notice.clear();
            session.sync_draft_for_target(store);
            refresh_roster_flags();
            sync_model_only();
            return true;
        }
        static constexpr int kActs[5] = {10, 11, 12, 13, 14};
        for (int i = 0; i < 5; ++i) {
            if (!hit_click(e, trc.btns[static_cast<size_t>(i)])) continue;
            const int act = kActs[i];
            const bool synced = session.perform_action(store, act, 1);
            if (act == 12 || act == 14) rebuild_roster();
            else refresh_roster_flags();
            if (synced) sync_model_only();
            if (act != 10) vp.close_drawers();  // keep open on toggle; close after staging a batch action
            return true;
        }
        return in_rect(e, box) && (e.mouse_click || e.mouse_down || std::fabs(e.mouse_wheel_y) > 0.001f);
    }

    void draw_tools_drawer(const CodexStore &store, const Canvas &c, Rect box, float s, float alpha) const {
        nxrt::gfx::SdfDrawParams bg{};
        bg.mode = nxrt::gfx::SdfMode::ChamferBox;
        bg.x = box.x; bg.y = box.y; bg.w = box.w; bg.h = box.h;
        bg.bevel_px = 8.f * s; bg.border_px = 1.1f * s; bg.alpha = alpha;
        bg.fill_rgba0 = 0x0E2232F8u; bg.fill_rgba1 = 0x06111AF8u; bg.border_rgba = 0x63CDE8B0u;
        c.emit_sdf(bg);

        const float pad = 10.f * s;
        ui::sdf::label(c, box.x + pad, box.y + 8.f * s, 13.5f, kGold,
                       tr("快捷工具", "Quick Tools"), box.w - 40.f * s);
        ui::sdf::label(c, box.x + box.w - 22.f * s, box.y + 6.f * s, 14.f, kCyan, "×", 18.f * s);

        const auto trc = compute_tools_rects(box, s);
        const bool ocap = session.outfit_capable(store);
        const bool wcap = session.weapon_capable(store);
        const size_t uniq_cnt = store.index.showcase.unique_default_weapons.size();

        const bool clothes = fitting::bool_flag(session.team_draft.desired, fitting::clothes_on);
        const bool weapons = fitting::bool_flag(session.team_draft.desired, fitting::weapon_on);
        ui::sdf::mini_pill(c, trc.clothes, clothes ? tr("服装幻化：开", "Outfits: On") : tr("服装幻化：关", "Outfits: Off"), clothes, alpha);
        ui::sdf::mini_pill(c, trc.weapons, weapons ? tr("武器幻化：开", "Weapons: On") : tr("武器幻化：关", "Weapons: Off"), weapons, alpha);
        ui::sdf::mini_pill(c, trc.refresh, tr("刷新已生效外观（不提交试穿）", "Refresh active look without applying"), false, alpha);
        const std::string labels[5] = {
            session.cross_type_weapons
                ? tr("允许跨武器类型幻化（可能穿模）：开", "Cross-type weapons (may clip): ON")
                : tr("允许跨武器类型幻化（可能穿模）：关", "Cross-type weapons (may clip): OFF"),
            tr("锁定当前角色初始武器（防核心芯片改外观）", "Lock current character's default weapon"),
            std::string(tr("全员锁定初始武器（全部 ", "Lock all ")) + std::to_string(uniq_cnt) +
                tr(" 位剧情/稀有/伊拉异刃）", " Unique/Story/Torna default weapons"),
            tr("还原当前角色为游戏默认外观", "Reset current character to game default"),
            tr("全队恢复游戏原版（关闭所有幻化）", "Reset whole team to stock (disable transmog)"),
        };
        const bool enabled[5] = {true, wcap, uniq_cnt > 0, ocap || wcap, true};
        const bool active_hl[5] = {session.cross_type_weapons, false, false, false, false};

        for (int i = 0; i < 5; ++i) {
            ui::sdf::mini_pill(c, trc.btns[static_cast<size_t>(i)], labels[i], active_hl[i], alpha, enabled[i]);
        }
        ui::sdf::label(c, trc.foot.x, trc.foot.y, 10.5f, kDim,
                       tr("开关和试穿改动需点击「确认换装」生效",
                          "Click Apply to commit switches and try-ons"),
                       trc.foot.w);
    }

    // ---- Module Lifecycle ----

    void opened(bool value) {
        std::lock_guard guard(mu);
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        embedded_in_alvis = false;
        active = value;
        if (!value) {
            library = {};
            blade_page = {};
            if (lineup.result != PartyResult::Pending) lineup = {};
            xc2::inventory::status_active(false);
            reset_picker();
            if (gear_drawer_was_open) {
                xc2::inventory::close_gear_drawer();
                gear_drawer_was_open = false;
            }
            preview_owner = preview_weapon = 0;
            session.cancel_preview();
            session_initialized = false;
            vp.release(ui::studio_logic::ViewportOwner::FittingRoom);
            return;
        }
        vp.acquire(ui::studio_logic::ViewportOwner::FittingRoom, /*default_anim_bar_expanded=*/false);
        store.ensure_loading();
        store.poll_and_refresh(true);
        seen_data_rev = store.data_rev;
        seen_state_rev = store.state_rev;
        user_picked_tab = false;
        session_initialized = false;
        rebuild_roster();
        focus_current_character(true);
        apply_pending_handoff_target();
    }

    void opened_embedded(bool value, uint16_t focus_char_id, bool is_driver, bool discard_draft) {
        std::lock_guard guard(mu);
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        if (!value) {
            active = false;
            embedded_in_alvis = false;
            library = {};
            blade_page = {};
            reset_picker();
            if (gear_drawer_was_open) {
                xc2::inventory::close_gear_drawer();
                gear_drawer_was_open = false;
            }
            preview_owner = preview_weapon = 0;
            if (discard_draft) {
                session.cancel_preview();
                session_initialized = false;
            }
            vp.release(ui::studio_logic::ViewportOwner::FittingRoom);
            return;
        }
        embedded_in_alvis = true;
        active = true;
        vp.acquire(ui::studio_logic::ViewportOwner::FittingRoom, /*default_anim_bar_expanded=*/false);
        store.ensure_loading();
        store.poll_and_refresh(true);
        seen_data_rev = store.data_rev;
        seen_state_rev = store.state_rev;
        const bool preserve_draft = session_initialized && session.team_draft.dirty();
        if (!preserve_draft) {
            user_picked_tab = false;
            session_initialized = false;
        }
        rebuild_roster();
        focus_current_character(!preserve_draft);
        if (focus_char_id) {
            select_character_by_id(focus_char_id, is_driver);
        }
    }

    void apply_pending_handoff_target();

    void tick(float dt_sec) {
        std::lock_guard guard(mu);
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        if (!active) return;

        if ((!status_open() || status_tab != 7) && !library.files.path.empty()) library = {};
        if (!status_open() || status_tab != 4) blade_page = {};
        const bool editing_status = status_open() &&
            (status_tab == 2 || status_tab == 3 || status_tab == 4 || (status_tab == 1 && session.target.is_driver()));
        if ((!status_open() || status_tab != 3) && lineup.result != PartyResult::Pending) lineup = {};
        const bool presets_open_now = !embedded_in_alvis && status_open() && status_tab == 7;
        if (!embedded_in_alvis) {
            xc2::inventory::status_active(editing_status || presets_open_now, presets_open_now);
        }
        if (!editing_status) {
            reset_picker();
            choice_key.reset();
        }
        const bool gopen = gear_open();
        if (gopen && !gear_drawer_was_open) {
            xc2::inventory::open_gear_drawer();
            gear_drawer_was_open = true;
        } else if (!gopen && gear_drawer_was_open) {
            xc2::inventory::close_gear_drawer();
            gear_drawer_was_open = false;
        }
        if (gopen) xc2::inventory::tick_gear_drawer();

        store.poll_and_refresh(false);
        if (presets_open_now) poll_party_restore(store);
        const bool data_changed = (seen_data_rev != store.data_rev);
        const bool state_changed = (seen_state_rev != store.state_rev);
        if (data_changed || state_changed) {
            seen_data_rev = store.data_rev;
            seen_state_rev = store.state_rev;
            if (data_changed && store.loaded && session_initialized) {
                const auto live = session.capture_team(store);
                for (const auto &[k, v] : live) {
                    if (!session.team_draft.applied.contains(k)) session.team_draft.applied[k] = v;
                    if (!session.team_draft.desired.contains(k)) session.team_draft.desired[k] = v;
                }
            }
            rebuild_roster();
            focus_current_character(!session_initialized);
        }

        // When the consumed chip disappears from the list, keep showing the newly equipped
        // model until the user moves the selection, rather than previewing the next row.
        if (feedback == Result::Pending && xc2::inventory::replacement_result() == Result::Applied) {
            feedback = Result::Applied;
            compare_current = true;
        }
        sync_chip_preview(store);
        vp.tick(ui::studio_logic::ViewportOwner::FittingRoom, dt_sec, current_voice_meta());

        if (store.loaded && !roster.empty()) {
            const int n = static_cast<int>(roster.size());
            const int base = std::clamp(selected - 4, 0, std::max(0, n - 10));
            for (int j = 0; j < 10 && base + j < n; ++j) {
                const auto &ri = roster[static_cast<size_t>(base + j)];
                if (!ri.unlocked) continue;
                if (ri.kind == FittingTargetKind::Driver) {
                    const auto &d = store.index.showcase.drivers[ri.index];
                    if (d.outfits.empty()) continue;
                    const std::string key = studio::make_key(d.outfits[0].model);
                    studio::preload_portrait(key);
                    if (!studio::portrait_texture(key)) {
                        auto req = build_driver_request(d, 0, studio::WeaponStance::Unarmed);
                        req.key = key;
                        studio::queue_portrait_bake(req);
                    }
                } else {
                    const auto &b = (ri.kind == FittingTargetKind::LiveCommonBlade)
                        ? store.live_common_blades[ri.index]
                        : (ri.kind == FittingTargetKind::CommonBlade
                            ? store.index.showcase.common_blades[ri.index]
                            : store.index.showcase.blades[ri.index]);
                    if (b.outfits.empty()) continue;
                    const std::string key = studio::make_key(b.outfits[0].model);
                    studio::preload_portrait(key);
                    if (!studio::portrait_texture(key)) {
                        auto req = build_blade_request(b, 0, studio::WeaponStance::Unarmed);
                        req.key = key;
                        studio::queue_portrait_bake(req);
                    }
                }
            }
        }
    }

    bool input(const Event &e, Rect r, float s) {
        std::lock_guard guard(mu);
        if (!active) return false;
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        WardrobeLayout w(r, s, embedded_in_alvis);

        if (library.renaming || session.editing_name) {
            if (e.cancel) {
                library.renaming = session.editing_name = false;
                return true;
            }
            session.letter = (session.letter + 42 + e.right - e.left + 6 * (e.down - e.up)) % 42;
            for (int i = 0; i < 42; ++i) {
                if (!(e.confirm && i == session.letter) &&
                    !hit_click(e, drawer_cell(w.rename_box, s, 2 + i / 6, i % 6, 6))) continue;
                session.letter = i;
                if (i < 36) { if (session.edit_name.size() < 16) session.edit_name += FittingSession::kLetters[i]; }
                else if (i == 36) { if (!session.edit_name.empty()) session.edit_name.pop_back(); }
                else if (i == 37) session.edit_name.clear();
                else if (i < 41) { if (session.edit_name.size() < 16) session.edit_name += " -_"[i - 38]; }
                else if (library.renaming) library.rename(session.edit_name);
                else {
                    auto book = store.sidecar_prog.wardrobe_presets;
                    book[static_cast<size_t>(session.slot)]["name"] = session.edit_name;
                    if (session.save_book(store, book)) session.notice = tr("方案已更名", "Preset renamed");
                    session.editing_name = false;
                }
                break;
            }
            return false;
        }

        const auto *cur = current_item();
        const bool studio_visible = store.loaded && cur && cur->unlocked;
        const Rect active_vr = vp.pure_view()
            ? Rect{r.x + 2.f * s, r.y + 2.f * s, r.w - 4.f * s, r.h - 4.f * s}
            : model_view_rect(w, s);

        // Mutually exclusive Fitting Room popovers get priority inside view_rect when open
        if (studio_visible && !vp.pure_view()) {
            if (picker_open()) {
                if (handle_picker_input(store, e, vp.quick_fit_drawer_rect(w.view_rect, s), s)) return true;
            } else if (presets_open()) {
                if (handle_presets_input(store, e, vp.quick_fit_drawer_rect(w.view_rect, s), s)) return true;
            } else if (gear_open()) {
                const Rect gbox = vp.quick_fit_drawer_rect(w.view_rect, s);
                const bool in_gbox = e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, gbox);
                const bool drawer_mouse = (e.mouse_click || e.mouse_wheel_y != 0) && in_gbox;
                const bool drawer_key = e.cancel || e.confirm || e.up || e.down || e.left || e.right || e.reset_view;
                if (drawer_mouse || drawer_key) {
                    uint32_t oid = 0;
                    bool drv = false;
                    std::string oname;
                    current_gear_owner(store, oid, drv, oname);
                    if (!xc2::inventory::input_gear_drawer(e, gbox, s, oid, drv)) {
                        vp.close_drawers();
                        xc2::inventory::close_gear_drawer();
                        gear_drawer_was_open = false;
                    }
                    return true;
                }
            } else if (status_open()) {
                if (handle_status_input(store, e, status_box(w.view_rect, s), s)) return true;
            } else if (tools_open()) {
                if (handle_tools_input(store, e, w.tools_pop, s)) return true;
            }
        }

        const auto vres = vp.handle_input(ui::studio_logic::ViewportOwner::FittingRoom, e, active_vr, s,
                                          studio_visible, view_config());
        if (vres.cycle_stance_dir != 0) {
            session.cycle_stance(vres.cycle_stance_dir);
            sync_model_only();
        }
        if (vres.handled_cancel) return true;
        if (vres.consumed) return false;

        if (e.cancel && session.pending >= 0) {
            session.pending = -1;
            session.notice.clear();
            session.notice_warn = false;
            return true;
        }

        // Top filter tabs, Status / Gear drawers & Free View toggle
        if (!embedded_in_alvis && hit_click(e, w.status_btn)) {
            session.pending = -1;
            if (gear_drawer_was_open) {
                xc2::inventory::close_gear_drawer();
                gear_drawer_was_open = false;
            }
            reset_picker();
            status_tab = status_scroll = 0;
            vp.toggle_drawer(Drawer::FittingStatus);
            return false;
        }
        if (!embedded_in_alvis && hit_click(e, w.gear_btn)) {
            session.pending = -1;
            vp.toggle_drawer(Drawer::FittingGear);
            if (gear_open()) {
                xc2::inventory::open_gear_drawer();
                gear_drawer_was_open = true;
            } else if (gear_drawer_was_open) {
                xc2::inventory::close_gear_drawer();
                gear_drawer_was_open = false;
            }
            return false;
        }
        if (embedded_in_alvis && hit_click(e, w.char_mgmt_btn)) {
            uint16_t tid = 0;
            bool is_drv = true;
            if (session.target.valid) {
                is_drv = session.target.is_driver();
                if (const auto *dr = session.driver_entry(store)) tid = static_cast<uint16_t>(dr->id);
                else if (const auto *bl = session.blade_entry(store)) tid = static_cast<uint16_t>(bl->id);
            }
            {
                std::lock_guard lk(handoff_mu);
                pending_char_jump_id = tid;
                pending_char_jump_driver = is_drv;
                has_pending_char_jump = true;
            }
            return false;
        }
        if (hit_click(e, w.free_view_btn)) {
            store.set_free_view(!store.free_view);
            seen_state_rev = store.state_rev;
            rebuild_roster();
            focus_current_character(false);
            return false;
        }
        if (e.tab_prev || e.tab_next) {
            filter_tab = (filter_tab + (e.tab_next ? 1 : 5)) % 6;
            user_picked_tab = true;
            rebuild_roster();
            focus_current_character(false);
            return false;
        }
        for (int ti = 0; ti < 6; ++ti) {
            if (hit_click(e, w.filter_tabs[static_cast<size_t>(ti)]) ||
                (e.action_l && ti == ((filter_tab + 1) % 6))) {
                if (filter_tab != ti) {
                    filter_tab = ti;
                    user_picked_tab = true;
                    rebuild_roster();
                    focus_current_character(false);
                }
                return false;
            }
        }

        if (!store.loaded || roster.empty()) return false;

        // Left character roster navigation — preserves multi-character pending try-on edits!
        const int n = static_cast<int>(roster.size());
        const bool in_list = in_rect(e, w.list_panel);
        const int wheel_step = (in_list && std::fabs(e.mouse_wheel_y) > 0.001f)
            ? (e.mouse_wheel_y < 0.f ? 2 : -2) : 0;
        int next_sel = std::clamp(selected + int(e.down) - int(e.up) + wheel_step, 0, n - 1);
        const int base = std::clamp(selected - w.visible_rows / 2, 0, std::max(0, n - w.visible_rows));
        for (int j = 0; j < w.visible_rows && base + j < n; ++j) {
            if (hit_click(e, w.list_row(j))) next_sel = base + j;
        }
        if (next_sel != selected) {
            selected = next_sel;
            focus_current_character(false);
            return false;
        }

        if (!cur->unlocked) {
            if (hit_click(e, w.locked_free_btn) || e.confirm) {
                store.set_free_view(true);
                seen_state_rev = store.state_rev;
                rebuild_roster();
                focus_current_character(false);
            }
            return false;
        }

        // Keyboard/Gamepad quick controls
        if (e.left || e.right) {
            if (session.perform_action(store, 0, e.right ? 1 : -1)) {
                refresh_roster_flags();
                sync_model_only();
            }
            return false;
        }
        if (e.action_x) {
            if (session.perform_action(store, 1, 1)) {
                refresh_roster_flags();
                sync_model_only();
            }
            return false;
        }
        if (e.action_y) {
            if (session.perform_action(store, 2, 1)) {
                rebuild_roster();
                sync_model_only();
            }
            return false;
        }

        // Clean 2-Row Dock clicks
        auto click_step = [&](Rect btn, int act_id) -> bool {
            if (!hit_click(e, btn)) return false;
            const int dir = (e.mouse_x < btn.x + btn.w * 0.5f) ? -1 : 1;
            if (session.perform_action(store, act_id, dir)) {
                refresh_roster_flags();
                sync_model_only();
            }
            return true;
        };
        if (click_step(w.outfit_btn, 0)) return false;
        if (click_step(w.weapon_btn, 1)) return false;

        if (hit_click(e, w.picker_btn)) {
            if (picker_open()) {
                vp.close_drawers();
            } else {
                picker_tab = session.weapon_capable(store) ? 1 : 0;
                picker_scroll = 0;
                vp.open_drawer(Drawer::QuickFit);
            }
            return false;
        }

        for (int si = 0; si < 3; ++si) {
            if (hit_click(e, w.stance_btn[static_cast<size_t>(si)])) {
                session.stance = static_cast<studio::WeaponStance>(si);
                sync_model_only();
                return false;
            }
        }

        if (hit_click(e, w.presets_btn)) {
            session.pending = -1;
            vp.toggle_drawer(Drawer::FittingPresets);
            return false;
        }
        if (hit_click(e, w.tools_btn)) {
            session.pending = -1;
            vp.toggle_drawer(Drawer::FittingTools);
            return false;
        }
        if (hit_click(e, w.revert_btn)) {
            if (session.perform_action(store, 3, 1)) {
                rebuild_roster();
                sync_model_only();
            }
            return false;
        }
        if (hit_click(e, w.apply_cta)) {
            if (session.perform_action(store, 2, 1)) {
                rebuild_roster();
                sync_model_only();
            }
            return false;
        }

        return false;
    }

    void draw(const Canvas &c, Rect r, float alpha) {
        if (!active) return;
        const auto s = c.scale;
        auto &store = shared_codex_store();
        auto &vp = ui::shared_studio_viewport();
        WardrobeLayout w(r, s, embedded_in_alvis);
        const bool en = ui::hub_english();

        const auto *cur = current_item();
        if (vp.pure_view() && store.loaded && cur && cur->unlocked) {
            const Rect full_vr{r.x + 2.f * s, r.y + 2.f * s, r.w - 4.f * s, r.h - 4.f * s};
            vp.draw(c, full_vr, s, alpha, view_config());
            return;
        }

        // Top 6-tab filter bar
        const char *tab_lbls[6] = {
            tr("队伍", "Party"),
            tr("全部", "All"),
            tr("御刃", "Drv"),
            tr("异刃", "Bld"),
            tr("普通", "Com"),
            tr("模组", "Mod"),
        };
        for (int ti = 0; ti < 6; ++ti) {
            ui::sdf::button(c, w.filter_tabs[static_cast<size_t>(ti)], tab_lbls[ti], filter_tab == ti, alpha, 12.f);
        }

        // Right top bar: crisp human-friendly state banner + Free View toggle
        {
            const auto psum = session.team_draft.summary();
            const auto asum = fitting::summarize_team_look(session.team_draft.applied);
            const bool cross_warn = session.current_weapon_is_cross_type(store);
            std::string btxt;
            uint32_t bcol = kCyan;
            if (psum.any()) {
                if (psum.total_items() == 0 && psum.switch_changes) {
                    btxt = tr("● 试穿中（待确认）：将切换幻化总开关", "● Previewing: toggle transmog switches");
                } else {
                    btxt = std::string(tr("● 试穿中（待确认）：", "● Previewing (Pending): ")) +
                           std::to_string(psum.outfit_changes) + tr(" 套服装 · ", " outfit(s) · ") +
                           std::to_string(psum.weapon_changes) + tr(" 把武器", " weapon(s)");
                }
                if (session.team_draft.loaded_preset_slot >= 0) {
                    btxt += std::string(tr("（方案 #", " (Preset #")) +
                            std::to_string(session.team_draft.loaded_preset_slot + 1) + tr("）", ")");
                }
                bcol = kMint;
            } else {
                btxt = std::string(tr("当前已生效：", "Active: ")) +
                       (asum.clothes_enabled ? tr("服装开", "Outfits On") : tr("服装关", "Outfits Off")) +
                       "(" + std::to_string(asum.outfit_count) + ") · " +
                       (asum.weapon_enabled ? tr("武器开", "Weapons On") : tr("武器关", "Weapons Off")) +
                       "(" + std::to_string(asum.weapon_count) + ")";
                bcol = kCyan;
            }
            if (cross_warn) {
                btxt += tr("  |  [!] 跨类型武器可能穿模", "  |  [!] Cross-type may clip");
                bcol = kWarn;
            }
            ui::sdf::flat_panel(c, w.state_banner, alpha);
            ui::sdf::label(c, w.state_banner.x + 10.f * s, w.state_banner.y + (w.state_banner.h - 14.f * s) * 0.5f,
                           12.f, bcol, btxt, w.state_banner.w - 20.f * s);
        }
        if (!embedded_in_alvis) {
            ui::sdf::mini_pill(c, w.status_btn, tr("状态", "Status"), status_open(), alpha);
            ui::sdf::mini_pill(c, w.gear_btn, tr("装备与快照", "Gear & Sets"), gear_open(), alpha);
        } else {
            ui::sdf::mini_pill(c, w.char_mgmt_btn, tr("角色管理", "Character"), false, alpha);
        }
        draw_free_view_pill(c, w.free_view_btn, store.free_view, s, alpha);

        if (!store.loaded) {
            ui::sdf::box(c, {r.x, w.list_panel.y, r.w, w.list_panel.h}, false, alpha);
            ui::sdf::label(c, r.x + 32.f * s, w.list_panel.y + 56.f * s, 22.f, kGold,
                           store.failed ? tr("未能读取角色与外观名录", "Character wardrobe data unavailable")
                                        : tr("正在载入御刃者 / 异刃 / 普通异刃与武器名录…",
                                             "Loading Drivers, Blades, Common Blades & Weapon skins…"),
                           r.w - 64.f * s);
            return;
        }

        // Left character roster
        ui::sdf::flat_panel(c, w.list_panel, alpha);
        const int n = static_cast<int>(roster.size());
        if (n == 0) {
            const char *empty_msg = (filter_tab == 0)
                ? tr("未检测到出战队伍，请先读档或切至「全部」", "No active party detected · load a save or switch to All")
                : (filter_tab == 5)
                    ? tr("尚未发现服装模组（放入 wardrobe/<模组名> 即可自动加载）",
                         "No wardrobe mods found (drop into wardrobe/<folder>)")
                    : tr("当前分类无条目", "No entries in this filter");
            ui::sdf::label(c, w.list_panel.x + 14.f * s, w.list_panel.y + 20.f * s, 13.f, kDim,
                           empty_msg, w.list_panel.w - 28.f * s);
        }

        const int base = std::clamp(selected - w.visible_rows / 2, 0, std::max(0, n - w.visible_rows));
        for (int j = 0; j < w.visible_rows && base + j < n; ++j) {
            const int idx = base + j;
            const auto &ri = roster[static_cast<size_t>(idx)];
            const Rect row = w.list_row(j);
            const bool is_sel = (idx == selected);
            ui::sdf::box(c, row, is_sel, alpha);

            const float psz = row.h - 8.f * s;
            const Rect pcell{row.x + 5.f * s, row.y + 4.f * s, psz, psz};
            const float tx = pcell.x + pcell.w + 9.f * s;
            const float tw = row.w - (tx - row.x) - 10.f * s;

            if (!ri.unlocked) {
                draw_locked_badge(c, pcell, s, alpha);
                ui::sdf::label(c, tx, row.y + 6.f * s, 14.f, kDim, "???", tw);
                ui::sdf::label(c, tx, row.y + 25.f * s, 11.f, kDim,
                               ri.kind == FittingTargetKind::Driver ? tr("未加入御刃者", "Locked Driver")
                                                                    : tr("未结缘异刃", "Locked Blade"), tw);
                continue;
            }

            std::string badge;
            uint32_t badge_col = kDim;
            if (ri.has_draft) { badge = tr("试穿中", "Preview"); badge_col = kMint; }
            else if (ri.has_applied) { badge = tr("已生效", "Active"); badge_col = kCyan; }
            else if (ri.has_mods) { badge = "MOD"; badge_col = kGold; }
            const float bw = badge.empty() ? 0.f : (ui::sdf::text_width(c, 10.5f * s, badge) + 8.f * s);

            if (ri.kind == FittingTargetKind::Driver) {
                const auto &d = store.index.showcase.drivers[ri.index];
                const std::string pkey = d.outfits.empty() ? std::string{} : studio::make_key(d.outfits[0].model);
                draw_portrait_badge(c, pcell, studio::portrait_texture(pkey), s, alpha, ri.in_party);
                ui::sdf::label(c, tx, row.y + 5.f * s, 13.5f, is_sel ? kGold : kWhite, d.name.get(en), tw - bw);
                const std::string sub = std::string(ri.in_party ? tr("出战 · ", "Party · ")
                                                                : (ri.owned_or_joined ? tr("在队 · ", "Joined · ") : "")) +
                                        (d.torna ? tr("伊拉 · 可换武", "Torna · Wpn")
                                                 : (std::to_string(d.outfits.size()) + tr(" 套服装", " looks"))) +
                                        (ri.has_mods ? " · MOD" : "");
                ui::sdf::label(c, tx, row.y + 25.f * s, 11.f, ri.in_party ? kGold : (ri.owned_or_joined ? kCyan : kDim),
                               sub, tw);
            } else {
                const auto &b = (ri.kind == FittingTargetKind::LiveCommonBlade)
                    ? store.live_common_blades[ri.index]
                    : (ri.kind == FittingTargetKind::CommonBlade
                        ? store.index.showcase.common_blades[ri.index]
                        : store.index.showcase.blades[ri.index]);
                const std::string pkey = b.outfits.empty() ? std::string{} : studio::make_key(b.outfits[0].model);
                draw_portrait_badge(c, pcell, studio::portrait_texture(pkey), s, alpha,
                                    ri.in_party || b.group == world::BladeGroup::Story);
                ui::sdf::label(c, tx, row.y + 5.f * s, 13.5f, is_sel ? kGold : kWhite, b.name.get(en), tw - bw);
                const std::string sub = std::string(ri.in_party ? tr("出战 · ", "Party · ")
                                                                : (ri.owned_or_joined ? tr("持有 · ", "Owned · ") : "")) +
                                        ((ri.kind == FittingTargetKind::CommonBlade || ri.kind == FittingTargetKind::LiveCommonBlade)
                                             ? (b.wpn_type_name.get(en) + tr(" · 普通异刃", " · Common"))
                                             : (element_name(b.element, en) + std::string(" · ") +
                                                b.wpn_type_name.get(en))) +
                                        (ri.has_mods ? " · MOD" : "");
                ui::sdf::label(c, tx, row.y + 25.f * s, 11.f,
                               ri.in_party ? kGold : (ri.owned_or_joined ? element_color(b.element) : kDim), sub, tw);
            }
            if (!badge.empty()) {
                ui::sdf::label(c, row.x + row.w - bw - 4.f * s, row.y + 6.f * s, 10.5f, badge_col, badge, bw);
            }
        }
        ui::sdf::ScrollbarStyle sb{};
        sb.mode = nxrt::gfx::SdfMode::ChamferBox;
        sb.corner_px = 1.5f * s;
        sb.min_thumb_h = 24.f * s;
        sb.max_thumb_ratio = 1.f;
        sb.track_rgba = 0x26445866u;
        sb.thumb_rgba0 = 0x70DEEDBBu;
        sb.thumb_rgba1 = 0x70DEEDBBu;
        ui::sdf::scrollbar(c, {w.list_panel.x + w.list_panel.w - 6.f * s, w.list_panel.y + 6.f * s,
                               3.f * s, w.list_panel.h - 12.f * s},
                           w.visible_rows, n, base, alpha, sb);

        // Right detail panel
        ui::sdf::flat_panel(c, w.detail_panel, alpha);
        if (!cur) return;

        if (!cur->unlocked) {
            const float cx = w.detail_panel.x + w.detail_panel.w * 0.5f;
            const float cy = w.detail_panel.y + w.detail_panel.h * 0.5f;
            const float em = 72.f * s;
            draw_locked_badge(c, {cx - em * 0.5f, cy - 118.f * s, em, em}, s, alpha);
            const std::string hd = cur->kind == FittingTargetKind::Driver
                ? tr("防剧透锁定 · 御刃者", "Spoiler Lock · Driver")
                : tr("防剧透锁定 · 异刃", "Spoiler Lock · Blade");
            const float hw = ui::sdf::text_width(c, 22.f * s, hd);
            ui::sdf::label(c, cx - std::min(hw, w.detail_panel.w - 48.f * s) * 0.5f, cy - 32.f * s,
                           22.f, kGold, hd, w.detail_panel.w - 48.f * s);
            const codex::UnlockResult ur = (cur->kind == FittingTargetKind::Driver)
                ? store.driver_unlock(store.index.showcase.drivers[cur->index])
                : store.blade_unlock(store.index.showcase.blades[cur->index]);
            const std::string rs = ur.reason(en).empty()
                ? std::string(tr("推进游戏进度后自动解锁试衣", "Progress in game to unlock fitting"))
                : ur.reason(en);
            const float rw = ui::sdf::text_width(c, 15.f * s, rs);
            ui::sdf::label(c, cx - std::min(rw, w.detail_panel.w - 56.f * s) * 0.5f, cy + 6.f * s,
                           15.f, kWhite, rs, w.detail_panel.w - 56.f * s);
            ui::sdf::pill(c, w.locked_free_btn, true, alpha, kGold);
            const std::string bl = tr("开启自由鉴赏（全解锁） ›", "Enable Free View (Unlock All) ›");
            const float bw = ui::sdf::text_width(c, 14.f * s, bl);
            ui::sdf::label(c, w.locked_free_btn.x + std::max(10.f * s, (w.locked_free_btn.w - bw) * 0.5f),
                           w.locked_free_btn.y + (w.locked_free_btn.h - 17.f * s) * 0.5f,
                           14.f, kGold, bl, w.locked_free_btn.w - 20.f * s);
            return;
        }

        // Top 3D Shared Studio Viewport (shifts left automatically when a right-side popover is open)
        vp.draw(c, model_view_rect(w, s), s, alpha, view_config());

        // Mutually exclusive Fitting Room popovers inside view_rect
        if (picker_open()) {
            draw_picker_drawer(store, c, vp.quick_fit_drawer_rect(w.view_rect, s), s, alpha);
        } else if (presets_open()) {
            draw_presets_drawer(store, c, vp.quick_fit_drawer_rect(w.view_rect, s), s, alpha);
        } else if (gear_open()) {
            uint32_t oid = 0;
            bool drv = false;
            std::string oname;
            current_gear_owner(store, oid, drv, oname);
            xc2::inventory::draw_gear_drawer(c, vp.quick_fit_drawer_rect(w.view_rect, s), s, alpha, oid, drv, oname);
        } else if (status_open()) {
            draw_status_drawer(store, c, status_box(w.view_rect, s), s, alpha);
        } else if (tools_open()) {
            draw_tools_drawer(store, c, w.tools_pop, s, alpha);
        }

        // Clean 2-Row Fitting Dock + Single Concise Status Strip
        nxrt::gfx::SdfDrawParams dk{};
        dk.mode = nxrt::gfx::SdfMode::ChamferBox;
        dk.x = w.dock_panel.x; dk.y = w.dock_panel.y; dk.w = w.dock_panel.w; dk.h = w.dock_panel.h;
        dk.bevel_px = 7.f * s; dk.border_px = 1.f * s; dk.alpha = alpha;
        dk.fill_rgba0 = 0x0D2030ECu; dk.fill_rgba1 = 0x07121DF0u; dk.border_rgba = 0x4E89A677u;
        c.emit_sdf(dk);

        const auto &lks = session.looks(store);
        const bool ocap = session.outfit_capable(store);
        const bool wcap = session.weapon_capable(store);
        const bool cross_warn = session.current_weapon_is_cross_type(store);

        // Row 1: Outfit, Weapon, Picker toggle, Stance x3
        std::string outfit_lbl;
        if (!ocap || lks.empty()) {
            outfit_lbl = session.target_is_torna(store)
                ? tr("服装：伊拉仅武器幻化", "Outfit: Torna weapon-only")
                : tr("服装：仅供鉴赏", "Outfit: Gallery only");
        } else if (session.draft.fit_game) {
            outfit_lbl = tr("服装：‹ 跟随游戏 ›", "Outfit: ‹ Game ›");
        } else {
            const auto &ov = lks[std::clamp(session.draft.outfit_idx, 0, static_cast<int>(lks.size()) - 1)];
            outfit_lbl = std::string(tr("服装：‹ ", "Outfit: ‹ ")) + (ov.is_mod ? "[MOD] " : "") + ov.name.get(en) + " ›";
        }
        std::string weapon_lbl;
        if (!wcap) {
            weapon_lbl = tr("武器：无武器幻化", "Weapon: N/A");
        } else if (session.draft.weapon_idx < 0) {
            weapon_lbl = tr("武器：‹ 跟随芯片 ›", "Weapon: ‹ Core Chip ›");
        } else {
            const auto &we = store.index.showcase.weapons[static_cast<size_t>(session.draft.weapon_idx)];
            weapon_lbl = std::string(cross_warn ? tr("武器[跨类]：‹ ", "Wpn[Cross]: ‹ ") : tr("武器：‹ ", "Weapon: ‹ ")) +
                         we.name.get(en) + " ›";
        }

        ui::sdf::mini_pill(c, w.outfit_btn, outfit_lbl, session.draft.outfit_changed, alpha, ocap);
        ui::sdf::mini_pill(c, w.weapon_btn, weapon_lbl, session.draft.weapon_changed || cross_warn, alpha, wcap);
        ui::sdf::mini_pill(c, w.picker_btn, picker_open() ? tr("收起", "Hide") : tr("选单", "Pick"),
                           picker_open(), alpha);

        const char *st_lbl[3] = {tr("拔刀", "Drawn"), tr("收刀", "Sheathed"), tr("隐武", "Unarmed")};
        for (int si = 0; si < 3; ++si) {
            ui::sdf::mini_pill(c, w.stance_btn[static_cast<size_t>(si)], st_lbl[si],
                               static_cast<int>(session.stance) == si, alpha);
        }

        // Row 2: ONLY 4 spacious buttons — Presets, Quick Tools, Revert, Confirm Apply
        size_t saved_presets = 0;
        for (const auto &sl : store.sidecar_prog.wardrobe_presets) {
            if (!sl.empty()) ++saved_presets;
        }
        const std::string presets_lbl = std::string(tr("套装方案 (", "Presets (")) +
                                        std::to_string(saved_presets) + "/8)";
        const auto psum = session.team_draft.summary();
        const bool dirty = psum.any();
        const std::string apply_lbl = (session.pending == 2)
            ? tr("再次点击确认换装？", "Confirm Apply?")
            : (dirty
                   ? (std::string(tr("确认换装 (", "Apply (")) +
                      std::to_string(std::max<size_t>(1u, psum.total_items())) + tr(") Y", ") Y"))
                   : tr("当前已生效", "Active"));

        ui::sdf::mini_pill(c, w.presets_btn, presets_lbl, presets_open(), alpha);
        ui::sdf::mini_pill(c, w.tools_btn,
                           session.cross_type_weapons ? tr("快捷工具 [!]", "Tools [!]") : tr("快捷工具", "Tools"),
                           tools_open() || session.cross_type_weapons, alpha);
        ui::sdf::mini_pill(c, w.revert_btn, tr("撤销试穿", "Revert"), false, alpha, dirty);
        ui::sdf::mini_pill(c, w.apply_cta, apply_lbl, dirty || session.pending == 2, alpha, dirty);

        // Row 3: Concise single-line human status strip (no engineering jargon)
        std::string status_txt;
        uint32_t status_col = kDim;
        if (!session.notice.empty()) {
            status_txt = session.notice;
            status_col = session.notice_warn ? kWarn : kGold;
        } else if (cross_warn) {
            status_txt = tr("[!] 当前跨武器类型预览，实战可能穿模 · 可继续切换角色搭配后统一「确认换装」",
                            "[!] Cross-type weapon preview (may clip in-game) · click Apply when ready");
            status_col = kWarn;
        } else if (dirty) {
            status_txt = tr("● 试穿中 · 可切换多名角色一起搭配，点「确认换装」一次生效（切页或关闭自动撤销）",
                            "● Previewing · switch characters freely, then click Apply once (leaving reverts)");
            status_col = kMint;
        } else {
            status_txt = tr("可连续试穿多名角色后一次「确认换装」 · [选单] 检索武器与模组 · [套装方案] 管理 8 组全队搭配",
                            "Try on multiple characters then Apply once · [Pick] browses skins · [Presets] manages 8 slots");
            status_col = kDim;
        }
        ui::sdf::label(c, w.status_line.x, w.status_line.y + 1.f * s, 11.f, status_col, status_txt, w.status_line.w);

        // Inline rename modal overlay
        if (library.renaming || session.editing_name) {
            const Rect &rb = w.rename_box;
            nxrt::gfx::SdfDrawParams bg{};
            bg.mode = nxrt::gfx::SdfMode::ChamferBox;
            bg.x = rb.x; bg.y = rb.y; bg.w = rb.w; bg.h = rb.h;
            bg.bevel_px = 8.f * s; bg.border_px = 1.2f * s; bg.alpha = alpha;
            bg.fill_rgba0 = 0x102535F8u; bg.fill_rgba1 = 0x07121BF8u; bg.border_rgba = 0xF5D27ACC;
            c.emit_sdf(bg);
            auto rline = [&](int row_i, const std::string &txt, uint32_t col) {
                const auto a = drawer_cell(rb, s, row_i);
                ui::sdf::label(c, a.x + 6.f * s, a.y + (a.h - 14.f * s) * 0.5f, 12.5f, col, txt, a.w - 12.f * s);
            };
            if (library.renaming) rline(0,tr("重命名队伍预设","Rename party preset"),kGold);
            else rline(0, std::string(tr("重命名套装方案 ", "Rename Preset ")) + std::to_string(session.slot + 1) + "/8", kGold);
            rline(1, session.edit_name + "_", kWhite);
            const char *symbols[] = {"‹", "CLR", "␣", "-", "_", "OK"};
            for (int i = 0; i < 42; ++i) {
                ui::sdf::mini_pill(c, drawer_cell(rb, s, 2 + i / 6, i % 6, 6),
                                   i < 36 ? std::string(1, FittingSession::kLetters[i]) : symbols[i - 36],
                                   i == session.letter, alpha);
            }
            rline(10, tr("最多 16 字符 · [B/Esc] 取消", "Max 16 chars · [B/Esc] Cancel"), kDim);
        }
    }
    bool embedded_in_alvis = false;
    std::mutex handoff_mu;
    uint16_t pending_target_id = 0;
    bool pending_target_driver = true;
    bool has_pending_target = false;
    uint16_t pending_char_jump_id = 0;
    bool pending_char_jump_driver = true;
    bool has_pending_char_jump = false;
};

std::mutex g_wardrobe_handoff_mu;
std::weak_ptr<StandaloneWardrobePanel> g_wardrobe_panel;
uint16_t g_pending_handoff_id = 0;
bool g_pending_handoff_driver = true;
bool g_has_pending_handoff = false;

void StandaloneWardrobePanel::apply_pending_handoff_target() {
    uint16_t tid = 0;
    bool is_drv = true;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        if (!g_has_pending_handoff) return;
        tid = g_pending_handoff_id;
        is_drv = g_pending_handoff_driver;
        g_has_pending_handoff = false;
    }
    if (tid) {
        select_character_by_id(tid, is_drv);
    }
}

}  // namespace

void focus_fitting_room_target(uint16_t char_id, bool is_driver) {
    std::lock_guard lk(g_wardrobe_handoff_mu);
    g_pending_handoff_id = char_id;
    g_pending_handoff_driver = is_driver;
    g_has_pending_handoff = (char_id != 0);
}

FittingRoomSummary fitting_room_summary() {
    FittingRoomSummary out{};
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    const auto &store = shared_codex_store();
    out.loaded = store.loaded;
    if (!panel) return out;
    std::lock_guard guard(panel->mu);
    out.draft_dirty = panel->session.team_draft.dirty();
    out.pending_draft_count = static_cast<int>(panel->session.team_draft.build_apply_changes().size());
    const auto live_look = fitting::active_look(panel->session.capture_team(store));
    out.active_transmog_count = static_cast<int>(live_look.size());
    if (panel->session.target.valid) {
        out.focused_is_driver = panel->session.target.is_driver();
        if (const auto *dr = panel->session.driver_entry(store)) out.focused_char_id = static_cast<uint16_t>(dr->id);
        else if (const auto *bl = panel->session.blade_entry(store)) out.focused_char_id = static_cast<uint16_t>(bl->id);
    }
    return out;
}

void open_embedded_fitting_room(bool open, uint16_t focus_char_id, bool is_driver, bool discard_draft_on_close) {
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    if (!panel) return;
    panel->opened_embedded(open, focus_char_id, is_driver, discard_draft_on_close);
}

void tick_embedded_fitting_room(float dt_sec) {
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    if (!panel) return;
    panel->tick(dt_sec);
}

bool input_embedded_fitting_room(const ui::HubInputEvent &e, nxrt::gfx::RectF rect, float scale,
                                 bool *out_consumed_cancel) {
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    if (!panel) return false;
    const bool consumed_cancel = panel->input(e, rect, scale);
    if (out_consumed_cancel) *out_consumed_cancel = consumed_cancel;
    return true;
}

void draw_embedded_fitting_room(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF rect, float alpha) {
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    if (!panel) return;
    std::lock_guard guard(panel->mu);
    panel->draw(c, rect, alpha);
}

bool embedded_fitting_room_pure_view() {
    auto &vp = ui::shared_studio_viewport();
    return vp.is_owned_by(ui::studio_logic::ViewportOwner::FittingRoom) && vp.pure_view();
}

bool take_embedded_character_jump(uint16_t &out_char_id, bool &out_is_driver) {
    std::shared_ptr<StandaloneWardrobePanel> panel;
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        panel = g_wardrobe_panel.lock();
    }
    if (!panel) return false;
    std::lock_guard lk(panel->handoff_mu);
    if (!panel->has_pending_char_jump) return false;
    out_char_id = panel->pending_char_jump_id;
    out_is_driver = panel->pending_char_jump_driver;
    panel->has_pending_char_jump = false;
    return true;
}

void register_fitting_room_module() {
    auto p = std::make_shared<StandaloneWardrobePanel>();
    {
        std::lock_guard lk(g_wardrobe_handoff_mu);
        g_wardrobe_panel = p;
    }
    ui::HubModuleDesc d{};
    d.id = "wardrobe";
    d.title = "试衣间";
    d.subtitle = "当前队伍优先 · 多人试穿一次确认换装 · 套装方案与武器幻化";
    d.footer_hint = "[L] 切分类  [↑↓] 角色  [←→] 服装  [X] 武器  [Y] 确认换装  [V] 语音  [H] 纯享  [P] 截图";
    d.title_en = "Fitting Room";
    d.subtitle_en = "Active Party · Multi-char try-on & one-click Apply · Team Presets & Weapons";
    d.footer_en = "[L] Filter  [↑↓] Character  [←→] Outfit  [X] Weapon  [Y] Apply  [V] Voice  [H] Pure  [P] PNG";
    d.order = 30;
    d.hidden = true;  // P5-7: integrated into full-bleed Alvis workspace; keep embedded Fitting Room instance alive.
    d.on_open = [p] { p->opened(true); };
    d.on_close = [p] { p->opened(false); };
    d.on_tick = [p](float dt, bool) { p->tick(dt); };
    d.on_input = [p](const Event &e, Rect r, float s) { return p->input(e, r, s); };
    d.on_draw = [p](const Canvas &c, Rect r, float a) {
        std::lock_guard guard(p->mu);
        p->draw(c, r, a);
    };
    ui::register_hub_module(std::move(d));
}

}  // namespace xc2::guide
