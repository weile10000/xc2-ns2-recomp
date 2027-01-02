// SPDX-License-Identifier: GPL-3.0-or-later
// Single shared World Codex / Showcase store, 3D model request builders, and reusable badges.
#include "ui/xc2_codex_shared.h"
#include "ui/xc2_quick_hub.h"
#include "xc2_nav_overlay.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/services.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace xc2::guide {

using ui::tr;

uint32_t element_color(uint8_t atr) {
    static constexpr uint32_t kCols[] = {
        0x9AB7CEFFu, // None
        0xFF7052FFu, // Fire
        0x4EC0FFFFu, // Water
        0x6AE890FFu, // Wind
        0xDCA85AFFu, // Earth
        0xFFE052FFu, // Electric
        0x8CEBFFFFu, // Ice
        0xFFF4AAFFu, // Light
        0xBE82FFFFu, // Dark
    };
    return atr < 9 ? kCols[atr] : kCols[0];
}

const char *element_name(uint8_t atr, bool en) {
    static constexpr const char *cn[] = {"无", "火", "水", "风", "地", "雷", "冰", "光", "暗"};
    static constexpr const char *gb[] = {"None", "Fire", "Water", "Wind", "Earth", "Electric", "Ice", "Light", "Dark"};
    return atr < 9 ? (en ? gb[atr] : cn[atr]) : (en ? "None" : "无");
}

uint8_t element_weakness(uint8_t atr) {
    static constexpr uint8_t opp[] = {0, 2, 1, 6, 5, 4, 3, 8, 7};
    return atr < 9 ? opp[atr] : 0;
}

const char *item_kind_label(world::ItemKind k, bool en) {
    switch (k) {
    case world::ItemKind::Accessory:   return en ? "Accessory"   : "饰品";
    case world::ItemKind::Chip:        return en ? "Core Chip"   : "晶片";
    case world::ItemKind::AuxCore:     return en ? "Aux Core"    : "辅助核心";
    case world::ItemKind::Crystal:     return en ? "Crystal"     : "核心水晶";
    case world::ItemKind::Collectible: return en ? "Collectible" : "收藏";
    case world::ItemKind::KeyItem:     return en ? "Key Item"    : "贵重品";
    }
    return "";
}

std::string format_combo_bits(uint16_t mask, bool en) {
    static constexpr const char *cn[] = {"击退", "吹飞", "破防", "倒地", "浮空", "猛击"};
    static constexpr const char *gb[] = {"Knockback", "Blowdown", "Break", "Topple", "Launch", "Smash"};
    std::string out;
    for (int b = 0; b < 6; ++b) {
        if (!(mask & (1u << b))) continue;
        if (!out.empty()) out += " · ";
        out += en ? gb[b] : cn[b];
    }
    return out.empty() ? (en ? "None" : "无") : out;
}

std::string format_prob(uint16_t permille) {
    if (!permille) return "—";
    char buf[32]{};
    if (permille % 10 == 0)
        std::snprintf(buf, sizeof buf, "%u%%", permille / 10u);
    else
        std::snprintf(buf, sizeof buf, "%.1f%%", permille / 10.0f);
    return buf;
}

const char *role_name(uint8_t role, bool en) {
    switch (role) {
    case 1: return en ? "TNK" : "防御";
    case 2: return en ? "ATK" : "攻击";
    case 3: return en ? "HLR" : "回复";
    default: return en ? "Other" : "其他";
    }
}

uint32_t role_color(uint8_t role) {
    switch (role) {
    case 1: return 0x62C2FFFFu; // TNK Blue
    case 2: return 0xFF7A68FFu; // ATK Red/Coral
    case 3: return 0x6CE89AFFu; // HLR Green/Mint
    default: return ui::sdf::kDim;
    }
}

const char *blade_group_name(world::BladeGroup g, bool en) {
    switch (g) {
    case world::BladeGroup::Story:         return en ? "Story"         : "主线异刃";
    case world::BladeGroup::Rare:          return en ? "Rare"          : "稀有异刃";
    case world::BladeGroup::TornaNg:       return en ? "Torna NG+"     : "伊拉组织";
    case world::BladeGroup::Dlc:           return en ? "DLC"           : "DLC 联动";
    case world::BladeGroup::TornaVanguard: return en ? "Torna"         : "伊拉先锋";
    case world::BladeGroup::Common:        return en ? "Common"        : "普通异刃";
    }
    return "";
}

studio::ModelRequest build_driver_request(const world::DriverEntry &d, int outfit_idx,
                                          studio::WeaponStance stance) {
    studio::ModelRequest req{};
    if (d.outfits.empty()) return req;
    const auto &ov = d.outfits[std::clamp(outfit_idx, 0, static_cast<int>(d.outfits.size()) - 1)];
    req.model_path = ov.model;
    req.head_bone = d.head_bone.empty() ? "JU_head" : d.head_bone;
    req.center_bone = d.center_bone.empty() ? "JU_spB" : d.center_bone;
    const bool has_wpn = !d.wpn_r_model.empty() || !d.wpn_l_model.empty();
    const studio::WeaponStance eff = has_wpn ? stance : studio::WeaponStance::Unarmed;

    if (eff == studio::WeaponStance::Unarmed) {
        req.motion_path = ov.motion_override.empty() ? d.base_motion : ov.motion_override;
        req.clip_suffix = "idle";
        req.key = studio::make_key(req.model_path, "unarmed");
    } else if (eff == studio::WeaponStance::Sheathed) {
        req.motion_path = ov.motion_override.empty() ? d.base_motion : ov.motion_override;
        req.clip_suffix = "idle";
        if (!d.wpn_r_model.empty()) {
            req.attach_model_path = d.wpn_r_model;
            req.attach_motion_path = d.wpn_r_motion;
            req.attach_clip_suffix = "idle";
            req.attach_bone = (!d.mount_r_in.empty() && d.mount_r_in != d.mount_r_out) ? d.mount_r_in : "EX_back";
            req.attach_fallback_bone = req.center_bone;
            req.attach_sheath_fallback = true;
        }
        if (!d.wpn_l_model.empty()) {
            req.attach_l_model_path = d.wpn_l_model;
            req.attach_l_motion_path = d.wpn_l_motion;
            req.attach_l_clip_suffix = "idle";
            req.attach_l_bone = (!d.mount_l_in.empty() && d.mount_l_in != d.mount_l_out) ? d.mount_l_in : "EX_back";
            req.attach_l_fallback_bone = req.center_bone;
            req.attach_l_sheath_fallback = true;
        }
        req.key = studio::make_key(req.model_path, d.wpn_r_model + "#" + d.wpn_l_model + "#sheath");
    } else {
        req.motion_path = d.battle_motion.empty() ? d.base_motion : d.battle_motion;
        req.facial_motion_path = ov.motion_override.empty() ? d.base_motion : ov.motion_override;
        req.clip_suffix = "btidle";
        req.lock_weapon_drawn_pose = true;
        if (!d.wpn_r_model.empty()) {
            req.attach_model_path = d.wpn_r_model;
            req.attach_motion_path = d.wpn_r_motion;
            req.attach_clip_suffix = "btidle";
            req.attach_bone = d.mount_r_out.empty() ? "EX_wp_R" : d.mount_r_out;
        }
        if (!d.wpn_l_model.empty()) {
            req.attach_l_model_path = d.wpn_l_model;
            req.attach_l_motion_path = d.wpn_l_motion;
            req.attach_l_clip_suffix = "btidle";
            req.attach_l_bone = d.mount_l_out.empty() ? "EX_wp_L" : d.mount_l_out;
        }
        req.key = studio::make_key(req.model_path, d.wpn_r_model + "#" + d.wpn_l_model + "#drawn");
    }
    return req;
}

studio::ModelRequest build_blade_request(const world::BladeEntry &b, int outfit_idx,
                                         studio::WeaponStance stance) {
    studio::ModelRequest req{};
    if (b.outfits.empty()) return req;
    const auto &ov = b.outfits[std::clamp(outfit_idx, 0, static_cast<int>(b.outfits.size()) - 1)];
    req.model_path = ov.model;
    req.head_bone = b.head_bone.empty() ? "JU_head" : b.head_bone;
    req.center_bone = b.center_bone.empty() ? "JU_spB" : b.center_bone;
    const bool has_wpn = !b.wpn_r_model.empty() || !b.wpn_l_model.empty();
    const studio::WeaponStance eff = has_wpn ? stance : studio::WeaponStance::Unarmed;

    if (eff == studio::WeaponStance::Unarmed) {
        req.motion_path = ov.motion_override.empty() ? b.base_motion : ov.motion_override;
        req.clip_suffix = "idle";
        req.key = studio::make_key(req.model_path, "unarmed");
    } else if (eff == studio::WeaponStance::Sheathed) {
        req.motion_path = ov.motion_override.empty() ? b.base_motion : ov.motion_override;
        req.clip_suffix = "idle";
        if (!b.wpn_r_model.empty()) {
            req.attach_model_path = b.wpn_r_model;
            req.attach_motion_path = b.wpn_r_motion;
            req.attach_clip_suffix = "idle";
            req.attach_bone = (!b.mount_r_in.empty() && b.mount_r_in != b.mount_r_out) ? b.mount_r_in : "EX_back";
            req.attach_fallback_bone = req.center_bone;
            req.attach_sheath_fallback = true;
        }
        if (!b.wpn_l_model.empty()) {
            req.attach_l_model_path = b.wpn_l_model;
            req.attach_l_motion_path = b.wpn_l_motion;
            req.attach_l_clip_suffix = "idle";
            req.attach_l_bone = (!b.mount_l_in.empty() && b.mount_l_in != b.mount_l_out) ? b.mount_l_in : "EX_back";
            req.attach_l_fallback_bone = req.center_bone;
            req.attach_l_sheath_fallback = true;
        }
        req.key = studio::make_key(req.model_path, b.wpn_r_model + "#" + b.wpn_l_model + "#sheath");
    } else {
        req.motion_path = b.drawn_motion.empty() ? b.base_motion : b.drawn_motion;
        req.facial_motion_path = ov.motion_override.empty() ? b.base_motion : ov.motion_override;
        req.clip_suffix = "btidle";
        req.lock_weapon_drawn_pose = true;
        if (!b.wpn_r_model.empty()) {
            req.attach_model_path = b.wpn_r_model;
            req.attach_motion_path = b.wpn_r_motion;
            req.attach_clip_suffix = "btidle";
            req.attach_bone = b.mount_r_out.empty() ? "EX_wp_R" : b.mount_r_out;
        }
        if (!b.wpn_l_model.empty()) {
            req.attach_l_model_path = b.wpn_l_model;
            req.attach_l_motion_path = b.wpn_l_motion;
            req.attach_l_clip_suffix = "btidle";
            req.attach_l_bone = b.mount_l_out.empty() ? "EX_wp_L" : b.mount_l_out;
        }
        req.key = studio::make_key(req.model_path, b.wpn_r_model + "#" + b.wpn_l_model + "#drawn");
    }
    return req;
}

studio::ModelRequest build_weapon_request(const world::WeaponEntry &we) {
    studio::ModelRequest req{};
    req.hover_on_stage = true;
    if (we.is_dual && !we.model_r.empty() && !we.model_l.empty()) {
        req.model_path = we.model_r;
        req.motion_path = we.motion_r;
        req.clip_suffix = "btidle";
        req.attach_l_model_path = we.model_l;
        req.attach_l_motion_path = we.motion_l;
        req.attach_l_clip_suffix = "btidle";
        req.dual_standalone_pair = true;
        req.key = studio::make_key(we.model_r, we.model_l + "#pair");
    } else {
        const std::string &m = !we.model_r.empty() ? we.model_r : we.model_l;
        const std::string &mot = !we.model_r.empty() ? we.motion_r : we.motion_l;
        req.model_path = m;
        req.motion_path = mot;
        req.clip_suffix = "btidle";
        req.key = studio::make_key(m);
    }
    return req;
}

std::filesystem::path studio_screenshot_dir() {
    std::string sr = nxrt::services::save_dir();
    if (sr.empty()) sr = nxrt::config_get_str("fs", "save_dir", "");
    std::error_code ec;
    if (!sr.empty()) {
        std::filesystem::path p = codex::u8_to_path(sr);
        if (!p.has_filename()) p = p.parent_path();
        std::filesystem::path parent = p.parent_path();
        if (!parent.empty()) {
            return std::filesystem::absolute(parent / codex::u8_to_path("screenshots"), ec);
        }
    }
    return std::filesystem::absolute(std::filesystem::path("screenshots"), ec);
}

std::string studio_screenshot_display_dir() {
    const auto p = studio_screenshot_dir();
    std::string s = codex::path_to_u8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

void draw_portrait_badge(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF cell,
                         studio::PortraitTex tex, float s, float alpha, bool is_unique) {
    nxrt::gfx::SdfDrawParams p{};
    p.x = cell.x; p.y = cell.y; p.w = cell.w; p.h = cell.h;
    p.bevel_px = 6 * s;
    p.border_px = s;
    p.alpha = alpha;
    if (tex.handle) {
        p.mode = nxrt::gfx::SdfMode::ChamferTex;
        p.fill_rgba0 = 0xFFFFFFFFu;
        p.fill_rgba1 = 0xFFFFFFFFu;
        p.border_rgba = is_unique ? 0xF5D27ACCu : 0x70DEEDAAu;
        p.u0 = tex.u0; p.v0 = tex.v0; p.u1 = tex.u1; p.v1 = tex.v1;
        c.emit_sdf(p, tex.handle);
    } else {
        p.mode = nxrt::gfx::SdfMode::ChamferBox;
        p.fill_rgba0 = 0x1D3B47E0u;
        p.fill_rgba1 = 0x0C1D28E0u;
        p.border_rgba = is_unique ? 0xF5D27A88u : 0x47749377u;
        c.emit_sdf(p);
    }
}

void draw_locked_badge(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF cell, float s, float alpha) {
    nxrt::gfx::SdfDrawParams p{};
    p.mode = nxrt::gfx::SdfMode::ChamferBox;
    p.x = cell.x; p.y = cell.y; p.w = cell.w; p.h = cell.h;
    p.bevel_px = 6 * s;
    p.border_px = 1.1f * s;
    p.alpha = alpha;
    p.fill_rgba0 = 0x182534E8u;
    p.fill_rgba1 = 0x0B131DEEu;
    p.border_rgba = 0x627D98AAu;
    c.emit_sdf(p);

    nxrt::gfx::SdfDrawParams inr{};
    inr.mode = nxrt::gfx::SdfMode::RoundBox;
    inr.x = cell.x + cell.w * 0.24f;
    inr.y = cell.y + cell.h * 0.20f;
    inr.w = cell.w * 0.52f;
    inr.h = cell.h * 0.60f;
    inr.radius_px = 5 * s;
    inr.border_px = 1.0f * s;
    inr.alpha = alpha * 0.85f;
    inr.fill_rgba0 = 0x0F1C2AE0u;
    inr.fill_rgba1 = 0x0A121CE0u;
    inr.border_rgba = 0x94A3B888u;
    c.emit_sdf(inr);

    const float fsz = std::max(12.f, cell.h * 0.44f / s);
    const float tw = ui::sdf::text_width(c, fsz * s, "?");
    ui::sdf::label(c, cell.x + (cell.w - tw) * 0.5f, cell.y + (cell.h - (fsz + 2.f) * s) * 0.5f,
                   fsz, 0xA8C0D6FFu, "?", cell.w);
}

void draw_free_view_pill(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF btn,
                         bool free_view, float s, float alpha) {
    const uint32_t acc = free_view ? ui::sdf::kGold : ui::sdf::kCyan;
    ui::sdf::pill(c, btn, free_view, alpha, acc);
    const std::string lbl = free_view ? tr("自由鉴赏 · 全解锁", "Free View · All")
                                      : tr("防剧透 · 按进度", "Spoiler Lock");
    const float fsz = 12.5f;
    const float tw = ui::sdf::text_width(c, fsz * s, lbl);
    ui::sdf::label(c, btn.x + std::max(8 * s, (btn.w - tw) * 0.5f),
                   btn.y + (btn.h - (fsz + 2.5f) * s) * 0.5f,
                   fsz, free_view ? ui::sdf::kGold : ui::sdf::kCyan, lbl, btn.w - 16 * s);
}

void CodexStore::ensure_loading() {
    load_free_view_cfg();
    if (loaded || job.valid()) return;
    failed = false;
    try {
        job = std::async(std::launch::async, world::load_index);
    } catch (const std::exception &e) {
        failed = true;
        ui::set_fitting_unavailable(true);
        NXLOG_W("guide", "codex worker unavailable: %s", e.what());
    }
}

void CodexStore::load_free_view_cfg() {
    if (free_view_loaded) return;
    free_view_loaded = true;
    free_view = nxrt::config_get_bool("xc2", "codex_free_view", false);
}

void CodexStore::set_free_view(bool enabled, bool notify) {
    load_free_view_cfg();
    if (free_view == enabled) return;
    free_view = enabled;
    const std::string val = enabled ? "true" : "false";
    std::string werr;
    if (!nxrt::config_write_keys("xc2", {{"codex_free_view", val}}, &werr)) {
        nxrt::config_set("xc2", "codex_free_view", val.c_str());
    }
    ++state_rev;
    if (notify) {
        ui::push_toast(
            enabled ? tr("已开启自由鉴赏模式", "Free View enabled")
                    : tr("已开启防剧透保护", "Spoiler protection enabled"),
            enabled ? tr("全图鉴条目与外观已自由解锁", "All codex entries and outfits are now unlocked.")
                    : tr("按当前游戏进度与讨伐记录动态解锁", "Entries follow live story progress & defeat history."));
    }
}

void CodexStore::ensure_mod_looks() {
    if (mods_added || !loaded || !wardrobe::published_looks(mod_looks)) return;
    mods_added = true;
    for (const auto &m : mod_looks) {
        const auto path = "/model/" + m.model + ".wimdo";
        if (!nxrt::services::mounted_romfs_file(path, nullptr) && !nav::archive_file_exists(path)) continue;
        auto append = [&](auto &rows) {
            for (auto &row : rows) {
                if (row.id == m.id) {
                    row.outfits.push_back({m.model, {}, {m.zh, m.en}, false, false, m.value, true});
                }
            }
        };
        if (m.kind == wardrobe::Kind::Driver) {
            append(index.showcase.drivers);
        } else {
            append(index.showcase.blades);
            append(index.showcase.common_blades);
        }
    }
    ++data_rev;
}

bool CodexStore::poll_and_refresh(bool force_progress) {
    load_free_view_cfg();
    bool changed = false;

    if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            index = job.get();
            loaded = !index.entries.empty();
            size_t uniq = 0, norm = 0;
            for (const auto &e : index.entries) (e.isUnique ? uniq : norm)++;
            NXLOG_I("guide",
                    "world codex: %zu unique, %zu normal, %zu drops, %zu drivers, %zu blades, %zu weapons",
                    uniq, norm, index.drops.size(), index.showcase.drivers.size(),
                    index.showcase.blades.size(), index.showcase.weapons.size());
            size_t sites = 0, staged = 0, hosts = 0;
            for (const auto &talk : index.talks) {
                sites += talk.final.map != 0;
                staged += talk.staged;
                hosts += talk.staged && talk.first.map != 0;
            }
            NXLOG_I("guide", "heart-to-hearts: %zu/%zu destinations, %zu/%zu prerequisite hosts",
                    sites, index.talks.size(), hosts, staged);
        } catch (const std::exception &e) {
            NXLOG_W("guide", "codex read failed: %s", e.what());
        }
        failed = !loaded;
        ui::set_fitting_unavailable(failed || index.showcase.drivers.empty() ||
                                    index.showcase.blades.empty() || index.showcase.weapons.empty());
        ++data_rev;
        changed = true;
    }

    if (loaded && !mods_added) {
        ensure_mod_looks();
        if (mods_added) changed = true;
    }

    const uint64_t lrev = saves::codex_progress_rev();
    const uint64_t srev = codex_tracker::revision();
    const bool prog_updated = (force_progress || lrev != live_prog_rev);
    if (prog_updated) {
        live_prog = saves::codex_progress_snapshot();
        live_prog_rev = lrev;  // a concurrent publication must stay visible to the next tick
        ++state_rev;
        changed = true;
    }
    if (loaded && (prog_updated || live_common_blades.size() != live_prog.live_common_blades.size())) {
        live_common_blades.clear();
        for (const auto &lcb : live_prog.live_common_blades) {
            const world::BladeEntry *tmpl = nullptr;
            for (const auto &cb : index.showcase.common_blades) {
                if (!cb.outfits.empty() && cb.outfits[0].model == lcb.model && cb.wpn_type == lcb.wpn_type) {
                    tmpl = &cb;
                    break;
                }
            }
            if (!tmpl) {
                for (const auto &cb : index.showcase.common_blades) {
                    if (cb.wpn_type == lcb.wpn_type) { tmpl = &cb; break; }
                }
            }
            world::BladeEntry be{};
            if (tmpl) be = *tmpl;
            be.id = lcb.id;
            be.group = world::BladeGroup::Common;
            be.wpn_type = lcb.wpn_type;
            be.element = lcb.element;
            const std::string wt_cn = be.wpn_type_name.cn.empty() ? ("#" + std::to_string(lcb.wpn_type)) : be.wpn_type_name.cn;
            const std::string wt_en = be.wpn_type_name.en.empty() ? ("#" + std::to_string(lcb.wpn_type)) : be.wpn_type_name.en;
            std::string nm_cn, nm_en;
            if (lcb.name_id) {
                if (const auto nit = index.common_blade_names.find(lcb.name_id); nit != index.common_blade_names.end()) {
                    nm_cn = nit->second.cn;
                    nm_en = nit->second.en;
                }
            }
            if (nm_cn.empty()) nm_cn = lcb.name.empty() ? ("#" + std::to_string(lcb.id)) : lcb.name;
            if (nm_en.empty()) nm_en = nm_cn;
            be.name = {
                nm_cn + " [" + wt_cn + "] #" + std::to_string(lcb.id),
                nm_en + " [" + wt_en + "] #" + std::to_string(lcb.id),
            };
            be.outfits.clear();
            be.outfits.push_back({lcb.model, {}, {"当前造型", "Active"}, true, false});
            if (!lcb.motion.empty()) {
                be.base_motion = lcb.motion;
                be.drawn_motion = lcb.motion;
            }
            if (be.head_bone.empty()) be.head_bone = "JU_head";
            if (be.center_bone.empty()) be.center_bone = "JU_spB";
            if (be.mount_r_out.empty()) be.mount_r_out = "EX_wp_R";
            if (be.mount_l_out.empty()) be.mount_l_out = "EX_wp_L";
            live_common_blades.push_back(std::move(be));
        }
    }
    if (force_progress || srev != sidecar_rev) {
        sidecar_prog = codex_tracker::snapshot();
        sidecar_rev = srev;
        ++state_rev;
        changed = true;
    }
    return changed;
}

codex::UnlockResult CodexStore::driver_unlock(const world::DriverEntry &d) const {
    return codex::evaluate_driver_unlock(d.id, d.torna, live_prog, free_view);
}

codex::UnlockResult CodexStore::driver_outfit_unlock(const world::DriverEntry &d, int oi) const {
    if (oi < 0 || oi >= static_cast<int>(d.outfits.size())) return {true, {}, {}};
    return codex::evaluate_driver_outfit_unlock(d.id, d.outfits[oi].model, live_prog, free_view);
}

codex::UnlockResult CodexStore::blade_unlock(const world::BladeEntry &b) const {
    return codex::evaluate_blade_unlock(b.id, b.group, live_prog, free_view);
}

codex::UnlockResult CodexStore::blade_outfit_unlock(const world::BladeEntry &b, int oi) const {
    if (oi < 0 || oi >= static_cast<int>(b.outfits.size())) return {true, {}, {}};
    return codex::evaluate_blade_outfit_unlock(b.id, b.outfits[oi].model, live_prog, free_view);
}

codex::UnlockResult CodexStore::weapon_unlock(const world::WeaponEntry &we) const {
    return codex::evaluate_weapon_unlock(we, index.showcase.blades, live_prog, free_view);
}

codex::UnlockResult CodexStore::monster_unlock(const world::Entry &e) const {
    return codex::evaluate_monster_unlock(e, sidecar_prog, live_prog, free_view);
}

uint32_t CodexStore::monster_kills(const world::Entry &e) const {
    return codex::effective_monster_kills(e.config, e.book, sidecar_prog, live_prog);
}

bool CodexStore::monster_seen(const world::Entry &e) const {
    return codex::effective_monster_seen(e.config, e.book, sidecar_prog, live_prog);
}

uint32_t CodexStore::monster_best_time(const world::Entry &e) const {
    return sidecar_prog.best_clear_time_for(e.config);
}

std::string CodexStore::row_key(wardrobe::Kind kind, uint32_t id) const {
    const int i = wardrobe::find_character(kind, id);
    if (i >= 0) return wardrobe::kCharacters[i].key;
    for (const auto &m : mod_looks) {
        if (m.kind == kind && m.id == id) return m.key;
    }
    return {};
}

size_t CodexStore::mod_count_for(wardrobe::Kind kind, uint32_t id) const {
    size_t cnt = 0;
    for (const auto &m : mod_looks) {
        if (m.kind == kind && m.id == id) ++cnt;
    }
    return cnt;
}

bool CodexStore::save_wardrobe_book(const codex::LookBook &book, const std::vector<std::string> &unlocks) {
    if (!codex_tracker::save_wardrobe(book, unlocks)) return false;
    sidecar_prog.wardrobe_presets = book;
    sidecar_prog.wardrobe_unlocks = unlocks;
    sidecar_rev = codex_tracker::revision();
    ++state_rev;
    return true;
}

CodexStore &shared_codex_store() {
    static CodexStore s;
    return s;
}

}  // namespace xc2::guide
