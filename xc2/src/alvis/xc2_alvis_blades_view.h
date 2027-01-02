// SPDX-License-Identifier: GPL-3.0-or-later
// Fusion V1 renderers for P5-3B Party sub-views: Blades, Combat Synergy, and Field Skills + Codex links.
// Strictly read-only during on_draw.
#pragma once

#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_alvis_theme.h"
#include "ui/xc2_guide.h"
#include "ui/xc2_sdf_widgets.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace xc2::alvis::blades_ui {

namespace detail {

inline theme::Color elem_col(uint8_t e) {
    switch (e) {
        case 1: return 0xFF7B6BFFu;  // Fire
        case 2: return 0x5CE8FFFFu;  // Water
        case 3: return 0x7CE8B5FFu;  // Wind
        case 4: return 0xE8B464FFu;  // Earth
        case 5: return 0xFFE578FFu;  // Electric
        case 6: return 0x9BE8FFFFu;  // Ice
        case 7: return 0xFFF3BAFFu;  // Light
        case 8: return 0xC69CFFFFu;  // Dark
        default: return theme::kMuted;
    }
}

inline const char* role_lbl(uint8_t r, bool en) {
    switch (r) {
        case 1: return en ? "ATK" : "攻击";
        case 2: return en ? "TNK" : "防御";
        case 3: return en ? "HLR" : "回复";
        default: return "—";
    }
}

inline std::string resolve_blade_name(const guide::world::Index* db, const codex::LiveProgressSnapshot& snap,
                                      uint16_t bid, bool en) {
    return blades_ui::resolve_blade_name(db, snap, bid, en);
}

inline std::string resolve_driver_name(uint16_t did, bool en) {
    if (!did) return "—";
    if (const char* fb = shell::driver_name_fallback(did, en)) return fb;
    return (en ? "Driver #" : "御刃者 #") + std::to_string(did);
}

inline std::string resolve_weapon_name(const guide::world::Index* db, uint8_t wt, bool en) {
    if (db) {
        if (const auto it = db->wpn_type_names.find(wt); it != db->wpn_type_names.end()) {
            const auto& s = it->second.get(en);
            if (!s.empty()) return s;
        }
    }
    return wt ? ("Wpn #" + std::to_string(wt)) : "—";
}

inline std::string resolve_field_skill_name(const guide::world::Index* db, uint32_t id, bool en) {
    if (db) {
        if (const auto it = db->field_names.find(id); it != db->field_names.end()) {
            const auto& s = it->second.get(en);
            if (!s.empty()) return s;
        }
    }
    return (en ? "Field Skill #" : "场景技能 #") + std::to_string(id);
}

}  // namespace detail

// ---------------------------------------------------------------------------
// 1. Blades Sub-View (Fusion V1 02-Blades / P5-2A blade.png layout)
// ---------------------------------------------------------------------------

struct BladesLayout {
    Rect2D left_card{};
    Rect2D right_card{};    // Full right-hand region (used when PickSlot / Review modal card expands)
    Rect2D stage_rect{};    // Top transparent 3D Blade model stage (Scheme A / Fusion V1 02-Blades)
    Rect2D detail_card{};   // Bottom compact floating decision-summary & actions card
    Rect2D driver_pill{};
    std::array<Rect2D, 3> slot_pills{};
    std::array<Rect2D, 3> filter_pills{};  // Scope, Role, Element
    shell::ListMetrics list{};
    std::array<Rect2D, 5> action_pills{};
};

inline BladesLayout compute_blades_layout(const Rect2D& body, float sc, bool compact) {
    BladesLayout B{};
    const float gap = (compact ? 14.f : 22.f) * sc;
    const auto split = shell::split_two_col(body, 0.56f, gap);
    B.left_card = split.left;
    B.right_card = split.right;

    const float pad = (compact ? 14.f : 20.f) * sc;
    const float inner_w = B.left_card.w - pad * 2.f;

    B.driver_pill = {B.left_card.x + pad, B.left_card.y + (compact ? 14.f : 18.f) * sc, 168.f * sc, 30.f * sc};

    const float slot_y = B.driver_pill.y + B.driver_pill.h + 10.f * sc;
    const float slot_h = (compact ? 42.f : 48.f) * sc;
    const float slot_w = (inner_w - 16.f * sc) / 3.f;
    for (int i = 0; i < 3; ++i) {
        B.slot_pills[static_cast<size_t>(i)] = {B.left_card.x + pad + static_cast<float>(i) * (slot_w + 8.f * sc),
                                                slot_y, slot_w, slot_h};
    }

    const float fil_y = slot_y + slot_h + 10.f * sc;
    const float fil_h = (compact ? 28.f : 32.f) * sc;
    const float fil_w = (std::min)(136.f * sc, (inner_w - 16.f * sc) / 3.f);
    for (int i = 0; i < 3; ++i) {
        B.filter_pills[static_cast<size_t>(i)] = {B.left_card.x + pad + static_cast<float>(i) * (fil_w + 8.f * sc),
                                                  fil_y, fil_w, fil_h};
    }

    const float list_y = fil_y + fil_h + 30.f * sc;
    const float list_h = (std::max)(80.f * sc, B.left_card.y + B.left_card.h - list_y - pad);
    B.list = shell::compute_list_metrics({B.left_card.x + pad, list_y, inner_w, list_h},
                                         (compact ? 58.f : 66.f) * sc, (compact ? 4.f : 6.f) * sc);

    // Scheme A / Fusion V1 split on the right: generous upper transparent 3D Blade stage + compact lower card.
    const float detail_h = (std::min)(B.right_card.h * 0.48f, (compact ? 316.f : 372.f) * sc);
    const float stage_gap = 10.f * sc;
    const float stage_h = (std::max)(120.f * sc, B.right_card.h - detail_h - stage_gap);
    B.stage_rect = {B.right_card.x, B.right_card.y, B.right_card.w, stage_h};
    B.detail_card = {B.right_card.x, B.right_card.y + stage_h + stage_gap, B.right_card.w, detail_h};

    const float act_h = (compact ? 34.f : 38.f) * sc;
    const float act_y = B.detail_card.y + B.detail_card.h - pad - act_h * 2.f - 8.f * sc;
    const float act_w = (B.detail_card.w - pad * 2.f - 10.f * sc) * 0.5f;
    for (int i = 0; i < 5; ++i) {
        const int row = i / 2;
        const int col = i % 2;
        B.action_pills[static_cast<size_t>(i)] = {
            B.detail_card.x + pad + static_cast<float>(col) * (act_w + 10.f * sc),
            act_y + static_cast<float>(row) * (act_h + 8.f * sc),
            act_w,
            act_h,
        };
    }
    return B;
}

inline void draw_blades_subview(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                float alpha, const shell::ShellController& ctrl, const BladeEditController& edit,
                                const BladeLiveGate& gate, const codex::LiveProgressSnapshot& snap,
                                const guide::world::Index* db, const std::vector<guide::blades::Row>& rows,
                                const std::vector<BladeActionOption>& actions, double now_sec, bool en,
                                const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face,
                                uint64_t studio_tex_handle = 0, int focus_subzone = 0, int sub_cursor = 0) {
    const auto B = compute_blades_layout(body, sc, compact);
    const float pad = (compact ? 14.f : 20.f) * sc;
    const uint16_t did = edit.active_driver();
    const bool content_focus = (ctrl.focus_zone() == shell::FocusZone::Content) && !edit.is_modal();

    theme::draw_card(c, B.left_card, sc, alpha, true);
    const bool picking = (edit.phase() == BladeEditPhase::PickSlot && edit.staged_plan().has_value());
    const bool reviewing = (edit.phase() == BladeEditPhase::Review && edit.staged_plan().has_value());
    if (picking || reviewing) {
        theme::draw_card(c, B.right_card, sc, alpha, true);
    }

    // Driver selector pill + Driver class.
    const std::string drv_lbl = detail::resolve_driver_name(did, en) + "  [Y]";
    theme::draw_pill(c, B.driver_pill, sc, alpha, drv_lbl.c_str(), true, content_focus && focus_subzone == 3);

    if (db) {
        if (const auto dit = snap.driver_status.find(did); dit != snap.driver_status.end()) {
            const auto* job = guide::blades::driver_class(*db, snap, dit->second);
            const std::string cls = (en ? "Class: " : "职业：") + (job ? job->get(en) : std::string("—"));
            c.text(B.driver_pill.x + B.driver_pill.w + 14.f * sc, B.driver_pill.y + 6.f * sc, 15.f * sc,
                   theme::with_alpha(theme::kGold, alpha), cls.c_str());
        }
    }

    // 3 Blade Slots strip (Cyan marks active/pickable slot; Torna squads have 2 fixed Blades).
    std::array<uint16_t, 3> drv_blades{};
    unsigned lead_slot = 0u;
    if (snap.is_torna) {
        if (const auto dit = snap.driver_status.find(did); dit != snap.driver_status.end()) {
            drv_blades = dit->second.blades;
            if (dit->second.lead_blade == drv_blades[1]) lead_slot = 1u;
        }
    } else if (did < gate.roster.gear.size()) {
        for (size_t k = 0; k < 3u; ++k) drv_blades[k] = gate.roster.gear[did].blades[k];
        lead_slot = gate.roster.normal_lead(did);
    }
    for (int i = 0; i < 3; ++i) {
        const auto& sr = B.slot_pills[static_cast<size_t>(i)];
        const uint16_t bid = drv_blades[static_cast<size_t>(i)];
        const uint16_t vis_id = (!snap.is_torna && did == 1 && bid == 1001 && gate.roster.aegis_form) ? uint16_t(1002) : bid;
        const bool is_lead = bid && (static_cast<unsigned>(i) == lead_slot);
        const bool locked = snap.is_torna ? (i >= 2) : (!bid && (i >= static_cast<int>(snap.unlocked_slots ? snap.unlocked_slots : 1)));
        bool pick_valid = false;
        if (picking) {
            auto cand = *edit.staged_plan();
            cand.to = static_cast<unsigned>(i);
            pick_valid = cand.valid();
        }
        const bool gold_slot = (picking && pick_valid && edit.slot_cursor() == static_cast<unsigned>(i)) ||
                               (content_focus && focus_subzone == 2 && sub_cursor == i);
        const bool cyan_slot = picking ? pick_valid : (!bid && !locked) || is_lead;

        if (gold_slot) theme::draw_gold_focus_box(c, sr, sc, alpha);
        else if (cyan_slot) theme::draw_cyan_context_box(c, sr, sc, alpha);
        else theme::fill_rect(c, sr, 0x0C2038C8u, 0x081628D4u, alpha, 0x45739666u, 7.f * sc, 1.0f * sc);

        const float psz = sr.h - 10.f * sc;
        if (vis_id) {
            theme::draw_portrait(c, face, mnu_face, vis_id, {sr.x + 6.f * sc, sr.y + 5.f * sc, psz, psz},
                                 sc, alpha, gold_slot ? theme::kGold : theme::kCyanSoft);
        }
        char sbuf[96];
        const std::string bname = vis_id ? detail::resolve_blade_name(db, snap, vis_id, en)
                                         : (locked ? (snap.is_torna ? (en ? "Torna: 2 Blades" : "伊拉限 2 异刃")
                                                                    : (en ? "Locked" : "未解锁"))
                                                   : (en ? "Empty" : "空位"));
        std::snprintf(sbuf, sizeof(sbuf), "0%d %s%s", i + 1, bname.c_str(),
                      is_lead ? (en ? " · Lead" : " · 首发") : "");
        const float tx = vis_id ? (sr.x + psz + 14.f * sc) : (sr.x + 12.f * sc);
        const std::string fitted = ui::sdf::truncate_text(sbuf, sr.x + sr.w - tx - 8.f * sc, [&](const std::string& s) {
            return ui::sdf::text_width(c, 14.5f * sc, s.c_str());
        });
        c.text(tx, sr.y + (sr.h - 16.f * sc) * 0.5f, 14.5f * sc,
               theme::with_alpha(gold_slot ? theme::kGoldBright : cyan_slot ? theme::kCyan : theme::kMuted, alpha),
               fitted.c_str());
    }

    // Filter pills (Scope / Role / Element).
    const auto& flt = edit.filter();
    const char* scope_names[] = {en ? "All" : "全部", en ? "Candidates" : "候选",
                                 en ? "Engaged" : "已配置", en ? "Idle" : "未配置"};
    theme::draw_pill(c, B.filter_pills[0], sc, alpha, scope_names[flt.scope % 4], flt.scope == 0,
                     content_focus && focus_subzone == 1 && sub_cursor == 0);
    theme::draw_pill(c, B.filter_pills[1], sc, alpha,
                     flt.role ? detail::role_lbl(flt.role, en) : (en ? "Role" : "定位"), flt.role != 0,
                     content_focus && focus_subzone == 1 && sub_cursor == 1);
    theme::draw_pill(c, B.filter_pills[2], sc, alpha,
                     flt.element ? party_ui::element_label(flt.element, en) : (en ? "Element" : "属性"),
                     flt.element != 0, content_focus && focus_subzone == 1 && sub_cursor == 2);

    // Table headers.
    const float th_y = B.filter_pills[0].y + B.filter_pills[0].h + 8.f * sc;
    const float lx = B.list.viewport.x;
    const float lw = B.list.viewport.w;
    c.text(lx + 12.f * sc, th_y, 13.f * sc, theme::with_alpha(theme::kDim, alpha), en ? "Blade" : "异刃");
    c.text(lx + lw * 0.48f, th_y, 13.f * sc, theme::with_alpha(theme::kDim, alpha), en ? "Elem" : "属性");
    c.text(lx + lw * 0.62f, th_y, 13.f * sc, theme::with_alpha(theme::kDim, alpha), en ? "Role" : "定位");
    c.text(lx + lw * 0.76f, th_y, 13.f * sc, theme::with_alpha(theme::kDim, alpha), en ? "Status" : "状态");

    // Candidate rows (borderless hairline dividers, single GOLD focus).
    const int total = static_cast<int>(rows.size());
    const int sel = total > 0 ? std::clamp(edit.selected_row(), 0, total - 1) : -1;
    const int top = total > 0 ? ui::logic::adjust_scroll_offset(sel, edit.scroll_top(), B.list.visible_rows, total) : 0;

    if (total == 0) {
        c.text(lx + 10.f * sc, B.list.viewport.y + 20.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               en ? "No Blades match the current filter." : "当前筛选条件下没有匹配异刃。");
    } else {
        for (int vis = 0; vis < B.list.visible_rows; ++vis) {
            const int idx = top + vis;
            if (idx >= total) break;
            const auto& r = rows[static_cast<size_t>(idx)];
            const auto rr = B.list.row_rect(vis);
            const bool is_sel = (idx == sel);
            const bool is_gold = is_sel && content_focus && focus_subzone == 0;

            if (is_gold) theme::draw_gold_focus_box(c, rr, sc, alpha);
            else if (is_sel) theme::draw_cyan_context_box(c, rr, sc, alpha);
            else if (vis + 1 < B.list.visible_rows && idx + 1 < total) {
                theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + B.list.row_gap * 0.5f, rr.w - 16.f * sc, 1.f * sc,
                             theme::kHairline, alpha);
            }

            const float psz = rr.h - 10.f * sc;
            theme::draw_portrait(c, face, mnu_face, r.id, {rr.x + 8.f * sc, rr.y + 5.f * sc, psz, psz},
                                 sc, alpha, is_gold ? theme::kGold : 0x4E83A677u);
            const std::string bname = detail::resolve_blade_name(db, snap, r.id, en);
            const float ty = rr.y + (rr.h - 18.f * sc) * 0.5f;
            c.text(rr.x + psz + 18.f * sc, ty, 17.5f * sc,
                   theme::with_alpha(is_gold ? theme::kGoldBright : theme::kWhite, alpha), bname.c_str());
            c.text(rr.x + rr.w * 0.48f, ty, 15.f * sc,
                   theme::with_alpha(detail::elem_col(r.element), alpha), party_ui::element_label(r.element, en));
            c.text(rr.x + rr.w * 0.62f, ty, 15.f * sc, theme::with_alpha(theme::kWhite, alpha),
                   detail::role_lbl(r.role, en));
            const char* st_txt = blade_state_label(r.state, en);
            const theme::Color st_col = r.candidate() ? theme::kMint
                                        : r.state == guide::blades::State::Equipped ? theme::kCyan
                                                                                    : theme::kMuted;
            c.text(rr.x + rr.w * 0.76f, ty, 14.5f * sc, theme::with_alpha(st_col, alpha), st_txt);
        }
        const auto thumb = ui::sdf::compute_scrollbar_thumb(B.list.viewport.y, B.list.viewport.h,
                                                            B.list.visible_rows, total, top, 22.f * sc);
        if (thumb.visible) {
            const float sx = B.list.viewport.x + B.list.viewport.w + 4.f * sc;
            theme::fill_rect(c, {sx, B.list.viewport.y, 4.f * sc, B.list.viewport.h}, 0x264B6C66u, 0x264B6C66u, alpha);
            theme::fill_rect(c, {sx, thumb.y, 4.f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
        }
    }

    // Right Region — Modal Review Confirmation (expands over right_card).
    if (reviewing) {
        const auto& p = *edit.staged_plan();
        c.text(B.right_card.x + pad, B.right_card.y + pad, 20.f * sc, theme::with_alpha(theme::kGoldBright, alpha),
               (std::string("/ ") + blade_action_label(p, en) + (en ? " · Unapplied" : " · 未应用")).c_str());

        float y = B.right_card.y + pad + 42.f * sc;
        if (p.change == formation::Change::Recall) {
            c.text(B.right_card.x + pad, y, 16.f * sc, theme::with_alpha(theme::kAmber, alpha),
                   en ? "Cancels entire Merc Mission; squad returns with no rewards."
                      : "撤销整个佣兵团派遣任务，全队归还且本次奖励丢失。");
        } else if (p.change == formation::Change::Overdrive) {
            char ov[96];
            std::snprintf(ov, sizeof(ov), en ? "Overdrive Protocol: %u -> %u (permanent bond change)"
                                             : "消耗超频道具：%u -> %u（永久更改调谐者）",
                          p.before.overdrives, p.before.overdrives ? p.before.overdrives - 1u : 0u);
            c.text(B.right_card.x + pad, y, 16.f * sc, theme::with_alpha(theme::kAmber, alpha), ov);
        } else if (p.identity()) {
            c.text(B.right_card.x + pad, y, 15.5f * sc, theme::with_alpha(theme::kAmber, alpha),
                   p.change == formation::Change::NiaBlade
                       ? (en ? "Nia leaves party and releases all engaged Blades." : "尼娅离队并解除全部绑定，转为莱克斯异刃。")
                       : (en ? "Blade Nia leaves; Driver Nia returns with Dromarch." : "异刃尼娅离场，御刃者尼娅携白虎归队。"));
        } else {
            const auto after_g = p.blade_target();
            const auto& before_g = p.before.gear[p.driver];
            c.text(B.right_card.x + pad, y, 15.f * sc, theme::with_alpha(theme::kCyan, alpha),
                   (detail::resolve_driver_name(static_cast<uint16_t>(p.driver), en) +
                    (en ? " · Slot Changes:" : " · 槽位前后变化：")).c_str());
            y += 28.f * sc;
            for (unsigned i = 0; i < 3; ++i) {
                const bool chg = before_g.blades[i] != after_g.blades[i];
                const std::string line =
                    "0" + std::to_string(i + 1) + "  " +
                    detail::resolve_blade_name(db, snap, before_g.blades[i], en) + "  ->  " +
                    detail::resolve_blade_name(db, snap, after_g.blades[i], en);
                c.text(B.right_card.x + pad + 8.f * sc, y, 16.f * sc,
                       theme::with_alpha(chg ? theme::kGoldBright : theme::kWhite, alpha), line.c_str());
                y += 26.f * sc;
            }
            if (p.source()) {
                y += 8.f * sc;
                const std::string src_line =
                    (en ? "Source Driver affected: " : "对方御刃者联动变更：") +
                    detail::resolve_driver_name(static_cast<uint16_t>(p.source()), en) +
                    " #" + std::to_string(p.source_slot() + 1) + (en ? " emptied" : " 槽位留空");
                c.text(B.right_card.x + pad, y, 15.f * sc, theme::with_alpha(theme::kMint, alpha), src_line.c_str());
            }
        }

        const auto btns = party_ui::compute_review_buttons(B.right_card, sc, compact);
        char cd[140];
        std::snprintf(cd, sizeof(cd),
                      en ? "Auto-backups disk save (unsaved play excluded) · %ds left"
                         : "确认前自动备份磁盘存档（不含未存进度）· 剩余 %d 秒",
                      edit.remaining_seconds(now_sec));
        c.text(B.right_card.x + pad, btns.apply_btn.y - 26.f * sc, 13.5f * sc,
               theme::with_alpha(theme::kAmber, alpha), cd);
        theme::draw_pill(c, btns.apply_btn, sc, alpha, en ? "[A] Confirm Apply" : "[A] 确认应用", false, true);
        theme::draw_pill(c, btns.cancel_btn, sc, alpha, en ? "[B] Cancel" : "[B] 取消", false, false);
        return;
    }

    if (sel < 0 || sel >= total) return;
    const auto& r = rows[static_cast<size_t>(sel)];

    // Right Region — Modal Slot Picker (expands over right_card).
    if (picking) {
        c.text(B.right_card.x + pad, B.right_card.y + pad, 20.f * sc, theme::with_alpha(theme::kGoldBright, alpha),
               en ? "/ Pick Target Slot (01-03)" : "/ 选择目标槽位（01–03）");
        const float hy = B.right_card.y + pad + 40.f * sc;
        const float hsz = (compact ? 72.f : 86.f) * sc;
        theme::draw_portrait(c, face, mnu_face, r.id, {B.right_card.x + pad, hy, hsz, hsz}, sc, alpha, theme::kGold);
        c.text(B.right_card.x + pad + hsz + 16.f * sc, hy + 10.f * sc, 22.f * sc,
               theme::with_alpha(theme::kWhite, alpha), detail::resolve_blade_name(db, snap, r.id, en).c_str());
        const float iy = hy + hsz + 18.f * sc;
        theme::hline(c, B.right_card.x + pad, iy, B.right_card.w - pad * 2.f, 1.f * sc, theme::kHairline, alpha);
        for (unsigned i = 0; i < 3; ++i) {
            auto cand = *edit.staged_plan();
            cand.to = i;
            const bool ok = cand.valid();
            const std::string line =
                "0" + std::to_string(i + 1) + "  " + detail::resolve_blade_name(db, snap, drv_blades[i], en) +
                "  ·  " + block_reason_label(cand.check(), en);
            c.text(B.right_card.x + pad, iy + (20.f + i * 32.f) * sc, 15.f * sc,
                   theme::with_alpha(ok ? theme::kMint : theme::kDim, alpha), line.c_str());
        }
        return;
    }

    // Right Region — Scheme A Browse Mode:
    // Upper transparent 3D model stage (strictly contained inside stage_rect so head & feet never clip).
    if (studio_tex_handle) {
        const float cx = B.stage_rect.x + B.stage_rect.w * 0.5f;
        const float dim = (std::min)(B.stage_rect.w * 0.96f, B.stage_rect.h * 0.98f);
        nxrt::gfx::SdfDrawParams p{};
        p.mode = nxrt::gfx::SdfMode::ChamferTex;
        p.x = cx - dim * 0.5f;
        p.y = B.stage_rect.y + (B.stage_rect.h - dim) * 0.50f;
        p.w = dim;
        p.h = dim;
        p.bevel_px = 0.f;
        p.border_px = 0.f;
        p.border_rgba = 0u;
        p.glow_softness_px = 0.f;
        p.alpha = alpha;
        p.u0 = 0.f; p.v0 = 0.f; p.u1 = 1.f; p.v1 = 1.f;
        p.fill_rgba0 = 0xFFFFFFFFu;
        p.fill_rgba1 = 0xFFFFFFFFu;
        c.emit_sdf(p, studio_tex_handle);
    } else {
        const float cx = B.stage_rect.x + B.stage_rect.w * 0.5f;
        const float cy = B.stage_rect.y + B.stage_rect.h * 0.46f;
        const float r_outer = (std::min)(B.stage_rect.w, B.stage_rect.h) * 0.37f;
        // Subtle Alvis cyan/element circular halo framing the reserved live 3D stage.
        theme::fill_rect(c, {cx - r_outer, cy - r_outer, r_outer * 2.f, r_outer * 2.f},
                         0x0B233C58u, 0x06162848u, alpha, detail::elem_col(r.element), r_outer, 1.5f * sc);
        const float r_inner = r_outer * 0.85f;
        theme::fill_rect(c, {cx - r_inner, cy - r_inner, r_inner * 2.f, r_inner * 2.f},
                         0x00000000u, 0x00000000u, alpha * 0.55f, theme::kCyanSoft, r_inner, 1.0f * sc);

        const float hsz = (std::min)(r_outer * 1.16f, (compact ? 148.f : 180.f) * sc);
        theme::draw_portrait(c, face, mnu_face, r.id, {cx - hsz * 0.5f, cy - hsz * 0.5f, hsz, hsz},
                             sc, alpha, detail::elem_col(r.element));

        const char* st_tag = en ? "Live 3D Blade Stage · Loading" : "实时 3D 异刃舞台 · 模型加载中";
        float stw = 0.f, sth = 0.f;
        c.measure_text(12.5f * sc, st_tag, &stw, &sth);
        c.text(cx - stw * 0.5f, B.stage_rect.y + B.stage_rect.h - sth - 6.f * sc, 12.5f * sc,
               theme::with_alpha(theme::kDim, alpha), st_tag);
    }

    // Lower compact floating decision-summary & actions card.
    theme::draw_card(c, B.detail_card, sc, alpha, true);
    const float dx = B.detail_card.x + pad;
    const float dw = B.detail_card.w - pad * 2.f;
    float dy = B.detail_card.y + (compact ? 14.f : 18.f) * sc;

    // Header: Blade name + Element / Role / Weapon.
    const std::string bname = detail::resolve_blade_name(db, snap, r.id, en);
    c.text(dx, dy, 25.f * sc, theme::with_alpha(theme::kWhite, alpha), bname.c_str());

    const std::string meta_txt = std::string(party_ui::element_label(r.element, en)) + "  ·  " +
                                 detail::role_lbl(r.role, en) + "  ·  " + detail::resolve_weapon_name(db, r.weapon, en);
    float mw = 0.f, mh = 0.f;
    c.measure_text(14.5f * sc, meta_txt.c_str(), &mw, &mh);
    c.text(dx + dw - mw, dy + 6.f * sc, 14.5f * sc, theme::with_alpha(detail::elem_col(r.element), alpha),
           meta_txt.c_str());

    dy += 36.f * sc;
    // Ownership & Eligibility line.
    const std::string own = (en ? "Bond: " : "调谐：") + detail::resolve_driver_name(r.bonded, en) +
                            (en ? "   ·   Equipped: " : "   ·   当前持有：") +
                            detail::resolve_driver_name(r.equipped, en) + "   ·   " +
                            blade_state_label(r.state, en) +
                            (formation::free_engage(r.id) ? (en ? " · Free" : " · 自由同调") : "");
    const std::string own_fit = ui::sdf::truncate_text(own, dw, [&](const std::string& s) {
        return ui::sdf::text_width(c, 13.5f * sc, s.c_str());
    });
    c.text(dx, dy, 13.5f * sc, theme::with_alpha(r.candidate() ? theme::kMint : theme::kMuted, alpha), own_fit.c_str());

    dy += 26.f * sc;
    theme::hline(c, dx, dy, dw, 1.f * sc, theme::kHairline, alpha);
    dy += 12.f * sc;

    // Decision Summary — Field Skills (up to 3 compact pills) & Combo/Role cues.
    c.text(dx, dy, 13.f * sc, theme::with_alpha(theme::kDim, alpha),
           en ? "Field Skills & Selection Summary" : "场景技能与出战摘要");
    dy += 22.f * sc;

    int drawn_fs = 0;
    float pill_x = dx;
    if (const auto bs_it = snap.blade_status.find(r.id); bs_it != snap.blade_status.end()) {
        for (const auto& fs : bs_it->second.field_skills) {
            if (!fs.id || !fs.level) continue;
            const std::string lbl = detail::resolve_field_skill_name(db, fs.id, en) + " Lv." + std::to_string(fs.level);
            float lw2 = 0.f, lh2 = 0.f;
            c.measure_text(13.f * sc, lbl.c_str(), &lw2, &lh2);
            const float pw = lw2 + 20.f * sc;
            if (pill_x + pw > dx + dw && drawn_fs > 0) break;
            const Rect2D pr{pill_x, dy, (std::min)(pw, dw), 26.f * sc};
            theme::fill_rect(c, pr, 0x103152D8u, 0x0A2038E0u, alpha, theme::kCyanSoft, 6.f * sc, 1.0f * sc);
            c.text(pr.x + 10.f * sc, pr.y + (pr.h - lh2) * 0.5f, 13.f * sc,
                   theme::with_alpha(theme::kCyan, alpha), lbl.c_str());
            pill_x += pr.w + 8.f * sc;
            ++drawn_fs;
        }
    }
    if (drawn_fs == 0) {
        c.text(dx, dy + 3.f * sc, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha),
               en ? "No unlocked Field Skills recorded on this Blade." : "当前异刃未记录已解锁的场景技能。");
    }

    dy += 36.f * sc;
    // Active Driver Combo contribution cue for this weapon type on the current Driver.
    std::string combo_hint;
    if (db) {
        if (const auto dit = snap.driver_status.find(did); dit != snap.driver_status.end()) {
            const uint8_t wt = r.weapon ? r.weapon : 1u;
            if (const auto ait = dit->second.arts.find(wt); ait != dit->second.arts.end()) {
                uint8_t mask = 0;
                for (uint16_t aid : ait->second) {
                    if (!aid) continue;
                    if (const auto det = db->art_details.find(aid); det != db->art_details.end()) {
                        mask |= det->second.combo_mask;
                    }
                }
                for (int st = 0; st < 4; ++st) {
                    if (mask & (1u << st)) {
                        if (!combo_hint.empty()) combo_hint += " · ";
                        combo_hint += party_ui::combo_stage_label(st, en);
                    }
                }
            }
        }
    }
    const std::string combo_line =
        (en ? "Equipped Driver Combo Arts: " : "当前御刃者对应连击武技：") +
        (combo_hint.empty() ? std::string(en ? "None / Check Character Gear" : "无 / 可在角色页调整武技") : combo_hint);
    c.text(dx, dy, 13.5f * sc, theme::with_alpha(combo_hint.empty() ? theme::kMuted : theme::kGold, alpha),
           combo_line.c_str());

    // Action buttons + restriction / status note.
    const char* block_msg = nullptr;
    const int n_act = (std::min)(static_cast<int>(actions.size()), 5);
    for (int i = 0; i < n_act; ++i) {
        const auto& opt = actions[static_cast<size_t>(i)];
        const bool gold_act = content_focus && focus_subzone == 4 && (i == edit.action_cursor());
        const bool ctx_act = !gold_act && (i == edit.action_cursor());
        theme::draw_pill(c, B.action_pills[static_cast<size_t>(i)], sc,
                         opt.enabled ? alpha : alpha * 0.42f, blade_action_label(opt.plan, en),
                         ctx_act, gold_act);
        if (!opt.enabled && !block_msg) block_msg = block_reason_label(opt.block, en);
    }
    const char* res_msg = party_ui::result_message(edit.last_result(), en);
    const char* foot_note = (res_msg && *res_msg) ? res_msg : block_msg;
    if (foot_note && *foot_note) {
        c.text(dx, B.action_pills[0].y - 24.f * sc, 13.5f * sc,
               theme::with_alpha(edit.last_result() == formation::Result::Applied ? theme::kMint : theme::kAmber, alpha),
               foot_note);
    }
}

// ---------------------------------------------------------------------------
// 2. Combat Synergy Sub-View (Unknown != Zero)
// ---------------------------------------------------------------------------

inline void draw_synergy_subview(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                 float alpha, const codex::LiveProgressSnapshot& snap, const guide::world::Index* db,
                                 bool en) {
    const auto split = shell::split_two_col(body, 0.50f, (compact ? 14.f : 22.f) * sc);
    const float pad = (compact ? 14.f : 20.f) * sc;
    theme::draw_card(c, split.left, sc, alpha, true);
    theme::draw_card(c, split.right, sc, alpha, true);

    c.text(split.left.x + pad, split.left.y + pad, 20.f * sc, theme::with_alpha(theme::kWhite, alpha),
           en ? "/ Driver Combo & Active Synergy" : "/ 御刃者连击与出战协同");
    c.text(split.right.x + pad, split.right.y + pad, 20.f * sc, theme::with_alpha(theme::kWhite, alpha),
           en ? "/ Elemental Coverage & Blade Routes" : "/ 属性覆盖与异刃连击路线");

    if (!db || !snap.valid || !snap.in_game) {
        c.text(split.left.x + pad, split.left.y + pad + 44.f * sc, 15.f * sc, theme::with_alpha(theme::kAmber, alpha),
               en ? "Live party and Codex index required. Unknown data is never counted as zero."
                  : "需要实时队伍与图鉴数据。未读全或缺失项将标明未确认，绝不计作零。");
        return;
    }

    const auto rep = guide::synergy::analyze(*db, snap);
    unsigned elem_cnt = 0;
    for (size_t i = 1; i <= 8; ++i) if (rep.elements[i]) ++elem_cnt;

    char sum[128];
    std::snprintf(sum, sizeof(sum),
                  en ? "Break Chain %u/4   ·   Elements %u/8   ·   Routes %zu/%zu"
                     : "破防连续覆盖 %u/4   ·   属性覆盖 %u/8   ·   异刃路线 %zu/%zu",
                  rep.chain_depth, elem_cnt, rep.routes.size(), db->blade_routes.size());
    c.text(split.left.x + pad, split.left.y + pad + 38.f * sc, 16.f * sc, theme::with_alpha(theme::kGold, alpha), sum);

    float ly = split.left.y + pad + 72.f * sc;
    if (rep.incomplete || rep.unknown_arts) {
        const Rect2D warn{split.left.x + pad, ly, split.left.w - pad * 2.f, 34.f * sc};
        theme::fill_rect(c, warn, 0x3D2B16D8u, 0x261B0EE0u, alpha, theme::kAmber, 6.f * sc, 1.2f * sc);
        c.text(warn.x + 12.f * sc, warn.y + 8.f * sc, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha),
               en ? "Partial Arts/Blade data — missing stages marked Unknown (not zero)."
                  : "部分武技或异刃数据未读全，未覆盖阶段标为「未确认」而非零。");
        ly += 44.f * sc;
    }

    for (int st = 0; st < 4; ++st) {
        const auto& srcs = rep.equipped[static_cast<size_t>(st)];
        const bool ok = !srcs.empty();
        const Rect2D sr{split.left.x + pad, ly, split.left.w - pad * 2.f, (compact ? 64.f : 74.f) * sc};
        theme::fill_rect(c, sr, 0x0C213AD4u, 0x071527E0u, alpha, ok ? theme::kMint : theme::kAmber, 8.f * sc, 1.2f * sc);
        const std::string hdr =
            std::string(party_ui::combo_stage_label(st, en)) + "  ·  " +
            (ok ? (en ? "Covered" : "已覆盖")
                : (rep.unknown_arts || rep.incomplete ? (en ? "Unknown" : "未确认") : (en ? "Missing" : "缺失")));
        c.text(sr.x + 14.f * sc, sr.y + 10.f * sc, 16.5f * sc,
               theme::with_alpha(ok ? theme::kMint : theme::kAmber, alpha), hdr.c_str());

        std::string prov;
        for (const auto& src : srcs) {
            if (!prov.empty()) prov += "   |   ";
            prov += src.blade
                        ? (detail::resolve_driver_name(src.driver, en) + "/" + detail::resolve_blade_name(db, snap, src.blade, en))
                        : detail::resolve_driver_name(src.driver, en);
        }
        if (prov.empty()) {
            prov = rep.alternatives[static_cast<size_t>(st)].empty()
                       ? (en ? "No equipped Art source detected" : "当前已装配武技中未发现来源")
                       : (en ? "Available in learned unequipped Arts" : "已学武技中有可替换来源");
        }
        prov = ui::sdf::truncate_text(std::move(prov), sr.w - 28.f * sc, [&](const std::string& s) {
            return ui::sdf::text_width(c, 13.5f * sc, s.c_str());
        });
        c.text(sr.x + 14.f * sc, sr.y + sr.h - 28.f * sc, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), prov.c_str());
        ly += sr.h + 10.f * sc;
    }

    // Right card: 8 Element chips + Routes list.
    float ry = split.right.y + pad + 40.f * sc;
    const float chip_w = (split.right.w - pad * 2.f - 21.f * sc) / 4.f;
    for (int i = 0; i < 8; ++i) {
        const uint8_t e = static_cast<uint8_t>(i + 1);
        const bool have = rep.elements[e];
        const Rect2D er{split.right.x + pad + static_cast<float>(i % 4) * (chip_w + 7.f * sc),
                        ry + static_cast<float>(i / 4) * 38.f * sc, chip_w, 30.f * sc};
        theme::fill_rect(c, er, have ? 0x13385CD8u : 0x091628C0u, have ? 0x0A243EE0u : 0x06101EC8u, alpha,
                         have ? detail::elem_col(e) : 0x3A546C66u, 6.f * sc, 1.2f * sc);
        std::string el = party_ui::element_label(e, en);
        if (!have && rep.extra_routes[e]) el += " +" + std::to_string(rep.extra_routes[e]);
        float ew = 0.f, eh = 0.f;
        c.measure_text(14.f * sc, el.c_str(), &ew, &eh);
        c.text(er.x + (er.w - ew) * 0.5f, er.y + (er.h - eh) * 0.5f, 14.f * sc,
               theme::with_alpha(have ? detail::elem_col(e) : theme::kDim, alpha), el.c_str());
    }

    ry += 92.f * sc;
    theme::hline(c, split.right.x + pad, ry, split.right.w - pad * 2.f, 1.f * sc, theme::kHairline, alpha);
    ry += 12.f * sc;
    c.text(split.right.x + pad, ry, 14.f * sc, theme::with_alpha(theme::kDim, alpha),
           en ? "Element-only route coverage (does not guarantee battle switch timing):"
              : "仅按属性判定覆盖路线（不保证实战充能与换刃时机）：");
    ry += 26.f * sc;

    const int max_r = (std::min)(static_cast<int>(rep.routes.size()), compact ? 10 : 14);
    for (int i = 0; i < max_r; ++i) {
        const auto& path = rep.routes[static_cast<size_t>(i)];
        const std::string line =
            std::string(party_ui::element_label(path[0], en)) + "  ->  " +
            party_ui::element_label(path[1], en) + "  ->  " + party_ui::element_label(path[2], en);
        const float col_x = split.right.x + pad + (i % 2 ? (split.right.w - pad * 2.f) * 0.5f : 0.f);
        const float row_y = ry + static_cast<float>(i / 2) * 26.f * sc;
        c.text(col_x, row_y, 15.f * sc, theme::with_alpha(detail::elem_col(path[2]), alpha), line.c_str());
    }
}

// ---------------------------------------------------------------------------
// 3. Field Skills Sub-View (Cumulative vs Individual + World Codex Links)
// ---------------------------------------------------------------------------

struct FieldLayout {
    Rect2D left_card{};
    Rect2D right_card{};
    std::array<Rect2D, 3> mode_pills{};
    shell::ListMetrics list{};
    Rect2D codex_toggle_btn{};
    shell::ListMetrics link_list{};
};

inline FieldLayout compute_field_layout(const Rect2D& body, float sc, bool compact) {
    FieldLayout F{};
    const auto split = shell::split_two_col(body, 0.50f, (compact ? 14.f : 22.f) * sc);
    F.left_card = split.left;
    F.right_card = split.right;

    const float pad = (compact ? 14.f : 20.f) * sc;
    const float inner_w = F.left_card.w - pad * 2.f;
    const float my = F.left_card.y + (compact ? 48.f : 56.f) * sc;
    const float mw = (std::min)(132.f * sc, (inner_w - 16.f * sc) / 3.f);
    const float mh = (compact ? 28.f : 32.f) * sc;
    for (int i = 0; i < 3; ++i) {
        F.mode_pills[static_cast<size_t>(i)] = {F.left_card.x + pad + static_cast<float>(i) * (mw + 8.f * sc),
                                                my, mw, mh};
    }

    const float ly = my + mh + 34.f * sc;
    const float lh = (std::max)(80.f * sc, F.left_card.y + F.left_card.h - ly - pad);
    F.list = shell::compute_list_metrics({F.left_card.x + pad, ly, inner_w, lh},
                                         (compact ? 42.f : 48.f) * sc, 4.f * sc);

    F.codex_toggle_btn = {F.right_card.x + F.right_card.w - pad - 156.f * sc,
                          F.right_card.y + (compact ? 14.f : 18.f) * sc, 156.f * sc, 30.f * sc};

    const float rly = F.right_card.y + (compact ? 114.f : 126.f) * sc;
    const float rlh = (std::max)(80.f * sc, F.right_card.y + F.right_card.h - rly - pad - 24.f * sc);
    F.link_list = shell::compute_list_metrics({F.right_card.x + pad, rly, F.right_card.w - pad * 2.f, rlh},
                                              (compact ? 38.f : 44.f) * sc, 4.f * sc);
    return F;
}

inline void draw_field_skills_subview(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                      float alpha, const shell::ShellController& ctrl, const FieldSkillsState& fs,
                                      const guide::field::Report& report, const std::vector<uint32_t>& skill_ids,
                                      const std::vector<guide::FieldLink>& links,
                                      const codex::LiveProgressSnapshot& snap, const guide::world::Index* db, bool en,
                                      int focus_subzone = 0, int sub_cursor = 0) {
    const auto F = compute_field_layout(body, sc, compact);
    const float pad = (compact ? 14.f : 20.f) * sc;
    const bool content_focus = (ctrl.focus_zone() == shell::FocusZone::Content);
    theme::draw_card(c, F.left_card, sc, alpha, true);
    theme::draw_card(c, F.right_card, sc, alpha, true);

    c.text(F.left_card.x + pad, F.left_card.y + (compact ? 16.f : 20.f) * sc, 20.f * sc,
           theme::with_alpha(theme::kWhite, alpha), en ? "/ Field Skills" : "/ 场景技能覆盖");

    const char* modes[] = {en ? "Owned" : "持有", en ? "Owned Gaps" : "持有缺口", en ? "All Checks" : "全表"};
    for (int i = 0; i < 3; ++i) {
        theme::draw_pill(c, F.mode_pills[static_cast<size_t>(i)], sc, alpha, modes[i],
                         i == static_cast<int>(fs.mode),
                         content_focus && !fs.showing_links && focus_subzone == 1 && sub_cursor == i);
    }

    char stat_line[128];
    const size_t check_total = db ? db->field_checks.size() : 0u;
    std::snprintf(stat_line, sizeof(stat_line),
                  en ? "%u active · Cumulative table checks %u/%zu (rows, not map objects)"
                     : "%u 种有效 · 全表累计达标 %u/%zu（表行数非地图机关数）",
                  report.positive, report.passed, check_total);
    c.text(F.left_card.x + pad, F.mode_pills[0].y + F.mode_pills[0].h + 10.f * sc, 13.5f * sc,
           theme::with_alpha(theme::kGold, alpha), stat_line);

    const int total = static_cast<int>(skill_ids.size());
    const int sel = total > 0 ? std::clamp(fs.selected_row, 0, total - 1) : -1;
    const int top = total > 0 ? ui::logic::adjust_scroll_offset(sel, fs.scroll_top, F.list.visible_rows, total) : 0;

    if (total == 0) {
        c.text(F.list.viewport.x + 8.f * sc, F.list.viewport.y + 18.f * sc, 15.f * sc,
               theme::with_alpha(theme::kMuted, alpha),
               en ? "No Field Skills available for current filter." : "当前筛选下暂无场景技能数据。");
    } else {
        for (int vis = 0; vis < F.list.visible_rows; ++vis) {
            const int idx = top + vis;
            if (idx >= total) break;
            const uint32_t sid = skill_ids[static_cast<size_t>(idx)];
            const auto& sk = report.skills.at(sid);
            const auto rr = F.list.row_rect(vis);
            const bool is_sel = (idx == sel);
            const bool is_gold = is_sel && content_focus && !fs.showing_links && focus_subzone == 0;

            if (is_gold) theme::draw_gold_focus_box(c, rr, sc, alpha);
            else if (is_sel) theme::draw_cyan_context_box(c, rr, sc, alpha);
            else if (vis + 1 < F.list.visible_rows && idx + 1 < total) {
                theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + F.list.row_gap * 0.5f, rr.w - 16.f * sc, 1.f * sc,
                             theme::kHairline, alpha);
            }

            const std::string sname = detail::resolve_field_skill_name(db, sid, en);
            const float ty = rr.y + (rr.h - 16.f * sc) * 0.5f;
            c.text(rr.x + 12.f * sc, ty, 16.f * sc,
                   theme::with_alpha(is_gold ? theme::kGoldBright : theme::kWhite, alpha), sname.c_str());

            char val[80];
            if (sk.next) {
                std::snprintf(val, sizeof(val), en ? "Sum %u -> %u  |  Solo %u" : "累计 %u -> %u  |  单体 %u",
                              sk.total, sk.next, sk.best);
            } else {
                std::snprintf(val, sizeof(val), en ? "Sum %u  |  Solo %u" : "累计 %u  |  单体 %u",
                              sk.total, sk.best);
            }
            float vw = 0.f, vh = 0.f;
            c.measure_text(14.f * sc, val, &vw, &vh);
            c.text(rr.x + rr.w - 12.f * sc - vw, ty + 1.f * sc, 14.f * sc,
                   theme::with_alpha(sk.gap() ? theme::kAmber : theme::kMint, alpha), val);
        }
    }

    // Right Card: Sources vs Codex Links (X toggles Codex Links, A jumps without auto-travel).
    theme::draw_pill(c, F.codex_toggle_btn, sc, alpha,
                     fs.showing_links ? (en ? "[X] Sources" : "[X] 看来源") : (en ? "[X] World Codex" : "[X] 世界百科"),
                     fs.showing_links, false);

    if (sel < 0 || sel >= total) return;
    const uint32_t sid = skill_ids[static_cast<size_t>(sel)];
    const auto& sk = report.skills.at(sid);

    c.text(F.right_card.x + pad, F.right_card.y + (compact ? 16.f : 20.f) * sc, 20.f * sc,
           theme::with_alpha(theme::kGoldBright, alpha), detail::resolve_field_skill_name(db, sid, en).c_str());

    char sum_solo[96];
    std::snprintf(sum_solo, sizeof(sum_solo),
                  en ? "Cumulative Sum: Lv.%u   ·   Best Individual Blade: Lv.%u"
                     : "普通机关累计：Lv.%u   ·   单体最高异刃：Lv.%u",
                  sk.total, sk.best);
    c.text(F.right_card.x + pad, F.right_card.y + (compact ? 54.f : 62.f) * sc, 15.f * sc,
           theme::with_alpha(theme::kCyan, alpha), sum_solo);

    c.text(F.right_card.x + pad, F.right_card.y + (compact ? 82.f : 92.f) * sc, 13.5f * sc,
           theme::with_alpha(theme::kMuted, alpha),
           fs.showing_links
               ? (en ? "Affinity · Quest Recommendations · Gathering Bonuses (Opens Codex, no auto-travel)"
                     : "牵绊圆环 · 任务推荐 · 采集加成（打开图鉴条目，不自动传送）")
               : (en ? "Contributing Blades (Cumulative vs Individual kept strictly separate):"
                     : "技能贡献来源（累计与单体分开判定，指定对象需另核对）："));

    if (fs.showing_links) {
        const int nlinks = static_cast<int>(links.size());
        if (nlinks == 0) {
            c.text(F.link_list.viewport.x + 8.f * sc, F.link_list.viewport.y + 18.f * sc, 15.f * sc,
                   theme::with_alpha(theme::kMuted, alpha),
                   en ? "No visible Codex entries for this Field Skill." : "暂无可见的世界百科关联条目。");
        } else {
            const int lsel = std::clamp(fs.link_cursor, 0, nlinks - 1);
            const int ltop = ui::logic::adjust_scroll_offset(lsel, fs.link_scroll, F.link_list.visible_rows, nlinks);
            for (int vis = 0; vis < F.link_list.visible_rows; ++vis) {
                const int idx = ltop + vis;
                if (idx >= nlinks) break;
                const auto& lk = links[static_cast<size_t>(idx)];
                const auto rr = F.link_list.row_rect(vis);
                const bool gold = (idx == lsel) && ctrl.focus_zone() == shell::FocusZone::Content;
                if (gold) theme::draw_gold_focus_box(c, rr, sc, alpha);
                else theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + F.link_list.row_gap * 0.5f, rr.w - 16.f * sc,
                                  1.f * sc, theme::kHairline, alpha);

                std::string title;
                if (lk.kind == guide::FieldLinkKind::Blade) {
                    title = (en ? "Affinity · " : "牵绊 · ") + detail::resolve_blade_name(db, snap, static_cast<uint16_t>(lk.id), en);
                } else if (lk.kind == guide::FieldLinkKind::Quest && db && db->quests.quests.contains(lk.id)) {
                    title = (en ? "Quest Hint · " : "任务推荐 · ") + db->quests.quests.at(lk.id).title.get(en);
                } else if (db && db->materials.contains(lk.id)) {
                    const auto& item = db->materials.at(lk.id);
                    title = (en ? "Gathering · " : "采集加成 · ") + item.name.get(en);
                } else {
                    title = (en ? "Codex #" : "图鉴条目 #") + std::to_string(lk.id);
                }
                c.text(rr.x + 12.f * sc, rr.y + (rr.h - 15.f * sc) * 0.5f, 15.f * sc,
                       theme::with_alpha(gold ? theme::kGoldBright : theme::kWhite, alpha), title.c_str());
            }
        }
    } else {
        const char* origin_names[] = {en ? "Active" : "出战", en ? "Reserve" : "待命", en ? "Other" : "补入",
                                      en ? "Away" : "派遣/离队", en ? "Restricted" : "受限",
                                      en ? "Absent" : "御刃者离队", en ? "Unbound" : "未调谐",
                                      en ? "Duplicate" : "重复"};
        const int nsrc = (std::min)(static_cast<int>(sk.sources.size()), F.link_list.visible_rows);
        for (int i = 0; i < nsrc; ++i) {
            const auto& src = sk.sources[static_cast<size_t>(i)];
            const auto rr = F.link_list.row_rect(i);
            const bool counted = src.origin <= guide::field::Origin::Other;
            const std::string who =
                detail::resolve_blade_name(db, snap, src.blade, en) +
                (src.driver ? ("  /  " + detail::resolve_driver_name(src.driver, en)) : "");
            c.text(rr.x + 10.f * sc, rr.y + (rr.h - 15.f * sc) * 0.5f, 15.f * sc,
                   theme::with_alpha(counted ? theme::kWhite : theme::kDim, alpha), who.c_str());

            char tag[64];
            std::snprintf(tag, sizeof(tag), "%s  +%u", origin_names[static_cast<size_t>(src.origin)], src.level);
            float tw = 0.f, th = 0.f;
            c.measure_text(14.f * sc, tag, &tw, &th);
            c.text(rr.x + rr.w - 10.f * sc - tw, rr.y + (rr.h - th) * 0.5f, 14.f * sc,
                   theme::with_alpha(counted ? theme::kMint : theme::kDim, alpha), tag);
        }
    }
}

}  // namespace xc2::alvis::blades_ui
