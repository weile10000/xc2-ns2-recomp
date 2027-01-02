// SPDX-License-Identifier: GPL-3.0-or-later
// Fusion V1 Scheme A Character Management Renderer (P5-4):
//   - Driver Overview: top LB/RB portrait switcher, left ring gear slots (Accessories/Pouch/Arts/Appearance),
//     center transparent live 3D Driver stage + 3 bottom Blade cards (distinct [A] Detail vs [X] Swap),
//     right persistent stats & effects card.
//   - High-Density Drawer (Accessories / Core Chips / Pouch / Arts) keeping live 3D character visible + right compare card.
//   - Independent Blade Detail: top "<- Return to <Driver>" pill, Core Chip (High-Density Drawer),
//     Aux Cores 1-3 (Lightweight Scrollable Inline Sub-List), Weapon Look, Affinity, Linked Driver card.
// Strictly read-only during on_draw.
#pragma once

#include "alvis/xc2_alvis_blades_view.h"
#include "alvis/xc2_alvis_character_logic.h"
#include "alvis/xc2_alvis_theme.h"
#include "ui/xc2_pad_labels.h"
#include "ui/xc2_sdf_widgets.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace xc2::alvis::character_ui {

struct EquippedSlotView {
    uint32_t item_id = 0;
    bool unlocked = true;
    uint8_t rarity = 0;
    int icon_cell = 0;
    std::string name_zh;
    std::string name_en;
    std::string sub_zh;
    std::string sub_en;

    const std::string& name(bool en) const { return (en && !name_en.empty()) ? name_en : name_zh; }
    const std::string& sub(bool en) const { return (en && !sub_en.empty()) ? sub_en : sub_zh; }
};

struct DriverAffinitySkillView {
    uint16_t skill_id = 0;
    bool hidden_chart = false;
    std::string name_zh;
    std::string name_en;
    std::string effect_zh;
    std::string effect_en;

    const std::string& name(bool en) const { return (en && !name_en.empty()) ? name_en : name_zh; }
    const std::string& effect(bool en) const { return (en && !effect_en.empty()) ? effect_en : effect_zh; }
};

struct CharacterViewData {
    std::vector<uint16_t> party_drivers;
    uint16_t driver_id = 1;
    uint16_t driver_level = 0;
    std::string driver_class_zh;
    std::string driver_class_en;
    std::array<uint16_t, 6> driver_stats{};
    std::array<EquippedSlotView, 3> accessories{};
    std::array<EquippedSlotView, 3> pouches{};
    std::string arts_weapon_zh;
    std::string arts_weapon_en;
    uint8_t arts_weapon_type = 0;
    uint32_t arts_wp = 0;
    std::vector<uint8_t> arts_weapon_types;
    std::string arts_summary_zh;
    std::string arts_summary_en;
    std::array<uint16_t, 3> engaged_blades{};
    uint8_t unlocked_blade_slots = 3;
    uint8_t lead_blade_slot = 0;

    // Driver Affinity Chart growth entries (Standard Chart + NG+ Hidden Chart)
    int driver_std_unlocked = 0;
    int driver_std_total = 0;
    int driver_hid_unlocked = 0;
    int driver_hid_total = 0;
    std::vector<DriverAffinitySkillView> driver_affinity_skills;

    // Active Blade Detail fields (when mode == BladeDetail)
    uint16_t blade_id = 0;
    uint8_t blade_element = 1;
    uint8_t blade_role = 1;
    uint8_t blade_weapon_type = 1;
    uint16_t blade_owner_driver = 1;
    int blade_owner_slot = 0;
    EquippedSlotView core_chip{};
    std::array<EquippedSlotView, 3> aux_cores{};
    uint16_t wpn_atk = 0;
    uint8_t wpn_crit = 0;
    uint8_t wpn_block = 0;
    std::string wpn_name_zh;
    std::string wpn_name_en;
    std::string affinity_summary_zh;
    std::string affinity_summary_en;
    std::vector<std::string> blade_field_skills_zh;
    std::vector<std::string> blade_field_skills_en;

    // Active candidate list & comparison report
    std::vector<CandidateEntry> candidates;
    GearCompareReport compare{};

    // Live transparent 3D studio texture (0 if not yet ready)
    uint64_t studio_tex_handle = 0;
    bool studio_loading = false;
    bool studio_failed = false;
};

struct CharacterLayout {
    Rect2D top_bar{};
    Rect2D back_pill{};
    Rect2D prev_driver_btn{};
    Rect2D next_driver_btn{};
    std::vector<Rect2D> driver_pills;
    Rect2D left_col{};
    Rect2D center_stage{};
    Rect2D right_col{};

    // Driver overview ring slots
    std::array<Rect2D, 3> acc_slots{};
    std::array<Rect2D, 3> pouch_slots{};
    Rect2D arts_slot{};
    Rect2D appear_slot{};
    std::array<Rect2D, 3> blade_cards{};
    std::array<Rect2D, 3> blade_swap_btns{};

    // Driver Arts action pills on right compare card (Slot 1, Slot 2, Slot 3, Upgrade)
    std::array<Rect2D, 4> art_action_btns{};

    // Blade detail ring slots
    Rect2D chip_slot{};
    std::array<Rect2D, 3> aux_slots{};
    Rect2D weapon_look_slot{};
    Rect2D affinity_slot{};
    Rect2D linked_driver_card{};

    // Candidate pickers
    shell::ListMetrics drawer_list{};
    Rect2D drawer_filter_pill{};
    Rect2D drawer_sort_pill{};
    Rect2D drawer_close_pill{};
    Rect2D inline_box{};
    shell::ListMetrics inline_list{};

    // Confirm buttons (on right compare card)
    Rect2D apply_btn{};
    Rect2D cancel_btn{};
};

inline CharacterLayout compute_character_layout(const Rect2D& workspace, float sc, bool compact,
                                                const CharacterController& ctrl, int driver_count) {
    CharacterLayout L{};
    const float top_h = (compact ? 42.f : 48.f) * sc;
    const float gap = (compact ? 12.f : 18.f) * sc;
    L.top_bar = {workspace.x, workspace.y, workspace.w, top_h};

    if (ctrl.mode() == CharacterViewMode::BladeDetail) {
        L.back_pill = {L.top_bar.x, L.top_bar.y + 6.f * sc, 210.f * sc, top_h - 12.f * sc};
    } else {
        const float bw = 38.f * sc;
        L.prev_driver_btn = {L.top_bar.x, L.top_bar.y + 9.f * sc, bw, 26.f * sc};
        const float px = L.prev_driver_btn.x + bw + 10.f * sc;
        const float pw = (compact ? 114.f : 132.f) * sc;
        const float ph = top_h - 8.f * sc;
        const int n = (std::min)(driver_count, 6);
        L.driver_pills.reserve(static_cast<size_t>(n));
        float next_x = px;
        for (int i = 0; i < n; ++i) {
            const Rect2D pr{px + static_cast<float>(i) * (pw + 8.f * sc), L.top_bar.y + 4.f * sc, pw, ph};
            L.driver_pills.push_back(pr);
            next_x = pr.x + pr.w + 8.f * sc;
        }
        L.next_driver_btn = {next_x, L.top_bar.y + 9.f * sc, bw, 26.f * sc};
    }

    const float body_y = L.top_bar.y + L.top_bar.h + (compact ? 8.f : 12.f) * sc;
    const float body_h = (std::max)(180.f * sc, workspace.y + workspace.h - body_y);
    const float left_w = (std::min)(430.f * sc, workspace.w * 0.29f);
    const float right_w = (std::min)(455.f * sc, workspace.w * 0.31f);
    const float center_w = (std::max)(260.f * sc, workspace.w - left_w - right_w - gap * 2.f);

    L.left_col = {workspace.x, body_y, left_w, body_h};
    L.center_stage = {L.left_col.x + L.left_col.w + gap, body_y, center_w, body_h};
    L.right_col = {L.center_stage.x + L.center_stage.w + gap, body_y, right_w, body_h};

    const float pad = (compact ? 12.f : 16.f) * sc;
    const float lx = L.left_col.x + pad;
    const float lw = L.left_col.w - pad * 2.f;

    // Driver Overview Left Ring Slots (3 Accessories + 3 Pouches + Arts/WP + Appearance)
    {
        float y = L.left_col.y + (compact ? 34.f : 40.f) * sc;
        const float sh = (compact ? 44.f : 52.f) * sc;
        const float sg = (compact ? 4.f : 6.f) * sc;
        for (int i = 0; i < 3; ++i) {
            L.acc_slots[static_cast<size_t>(i)] = {lx, y, lw, sh};
            y += sh + sg;
        }
        y += (compact ? 18.f : 22.f) * sc;
        const float ph = (compact ? 42.f : 48.f) * sc;
        for (int i = 0; i < 3; ++i) {
            L.pouch_slots[static_cast<size_t>(i)] = {lx, y, lw, ph};
            y += ph + sg;
        }
        y += (compact ? 18.f : 22.f) * sc;
        const float ah = (compact ? 54.f : 62.f) * sc;
        L.arts_slot = {lx, y, lw, ah};
        y += ah + sg;
        L.appear_slot = {lx, y, lw, (compact ? 42.f : 48.f) * sc};
    }

    // Driver Overview Center Bottom 3 Blade Cards (distinct View Detail vs Swap Blade button)
    {
        const float bh = (compact ? 104.f : 120.f) * sc;
        const float by = L.center_stage.y + L.center_stage.h - bh;
        const float bgap = 10.f * sc;
        const float bw = (L.center_stage.w - bgap * 2.f) / 3.f;
        for (int i = 0; i < 3; ++i) {
            const Rect2D card{L.center_stage.x + static_cast<float>(i) * (bw + bgap), by, bw, bh};
            L.blade_cards[static_cast<size_t>(i)] = card;
            L.blade_swap_btns[static_cast<size_t>(i)] = {card.x + 8.f * sc, card.y + card.h - 28.f * sc,
                                                         card.w - 16.f * sc, 22.f * sc};
        }
    }

    // Blade Detail Left Ring Slots (with optional Lightweight Inline Sub-List under active Aux Core slot)
    {
        const bool aux_inline = (ctrl.mode() == CharacterViewMode::BladeDetail &&
                                 ctrl.active_expansion_mode() == CandidateExpansionMode::InlineSubList);
        const int active_aux = aux_inline ? blade_aux_slot_index(ctrl.blade_slot()) : -1;
        const float ch = (compact ? 58.f : 66.f) * sc;
        const float ah = (compact ? 48.f : 54.f) * sc;
        const float ag = (compact ? 5.f : 7.f) * sc;
        const float eh = (compact ? 46.f : 52.f) * sc;
        const float fixed_slots_h = (compact ? 36.f : 42.f) * sc + ch + (compact ? 24.f : 28.f) * sc +
                                    3.f * (ah + ag) + (compact ? 14.f : 18.f) * sc + 2.f * eh + ag + pad;
        const float avail_inline = (std::max)(76.f * sc, L.left_col.h - fixed_slots_h - ag);
        const float inline_h = aux_inline ? (std::min)((compact ? 196.f : 228.f) * sc, avail_inline) : 0.f;

        float y = L.left_col.y + (compact ? 36.f : 42.f) * sc;
        L.chip_slot = {lx, y, lw, ch};
        y += ch + (compact ? 24.f : 28.f) * sc;

        for (int i = 0; i < 3; ++i) {
            L.aux_slots[static_cast<size_t>(i)] = {lx, y, lw, ah};
            y += ah + ag;
            if (i == active_aux) {
                L.inline_box = {lx + 6.f * sc, y, lw - 6.f * sc, inline_h};
                L.inline_list = shell::compute_list_metrics(
                    {L.inline_box.x + 8.f * sc, L.inline_box.y + 30.f * sc,
                     L.inline_box.w - 18.f * sc, (std::max)(36.f * sc, L.inline_box.h - 36.f * sc)},
                    (compact ? 34.f : 38.f) * sc, 3.f * sc);
                y += inline_h + ag;
            }
        }
        y += (compact ? 14.f : 18.f) * sc;
        L.weapon_look_slot = {lx, y, lw, eh};
        y += eh + ag;
        L.affinity_slot = {lx, y, lw, eh};

        // Center Bottom Linked Driver Card (Blade Detail)
        const float ldh = (compact ? 76.f : 86.f) * sc;
        const float ldw = (std::min)(L.center_stage.w - 24.f * sc, 360.f * sc);
        L.linked_driver_card = {L.center_stage.x + (L.center_stage.w - ldw) * 0.5f,
                                L.center_stage.y + L.center_stage.h - ldh, ldw, ldh};
    }

    // High-Density Left Drawer Geometry (Accessories / Core Chips / Pouch / Arts)
    {
        const float ty = L.left_col.y + (compact ? 46.f : 52.f) * sc;
        const float ph = (compact ? 26.f : 30.f) * sc;
        L.drawer_filter_pill = {lx, ty, 114.f * sc, ph};
        L.drawer_sort_pill = {lx + 122.f * sc, ty, 114.f * sc, ph};
        L.drawer_close_pill = {lx + lw - 64.f * sc, L.left_col.y + (compact ? 12.f : 14.f) * sc, 64.f * sc, ph};
        const float ly = ty + ph + 14.f * sc;
        const float lh = (std::max)(100.f * sc, L.left_col.y + L.left_col.h - ly - pad);
        L.drawer_list = shell::compute_list_metrics({lx, ly, lw - 8.f * sc, lh},
                                                    (compact ? 52.f : 58.f) * sc, 4.f * sc);
    }

    // Right Confirm Buttons + Driver Arts 4 action buttons
    {
        const float rpad = (compact ? 14.f : 18.f) * sc;
        const float bh = (compact ? 36.f : 42.f) * sc;
        const float bw = (L.right_col.w - rpad * 2.f - 10.f * sc) * 0.5f;
        const float by = L.right_col.y + L.right_col.h - rpad - bh;
        L.apply_btn = {L.right_col.x + rpad, by, bw, bh};
        L.cancel_btn = {L.apply_btn.x + bw + 10.f * sc, by, bw, bh};

        const float abh = (compact ? 30.f : 34.f) * sc;
        const float ab_gap = 8.f * sc;
        const float slot_w = (L.right_col.w - rpad * 2.f - ab_gap * 2.f) / 3.f;
        const float upg_y = by - abh - (compact ? 30.f : 36.f) * sc;
        const float slot_y = upg_y - abh - 6.f * sc;
        for (int i = 0; i < 3; ++i) {
            L.art_action_btns[static_cast<size_t>(i)] = {
                L.right_col.x + rpad + static_cast<float>(i) * (slot_w + ab_gap), slot_y, slot_w, abh};
        }
        L.art_action_btns[3] = {L.right_col.x + rpad, upg_y, L.right_col.w - rpad * 2.f, abh};
    }

    return L;
}

namespace detail {

inline void draw_gear_icon(const nxrt::gfx::CanvasBuildCtx& c, const ui::WilayAtlas* item_atlas, int cell,
                           const Rect2D& r, float alpha, theme::Color tint = 0xFFFFFFFFu) {
    if (!theme::draw_all_item_cell(c, item_atlas, cell, r, alpha, tint,
                                   0x102A46D0u, 0x08172AD8u, theme::kCyanSoft, 5.f)) {
        theme::fill_rect(c, r, 0x163A5CC8u, 0x0C233AD8u, alpha, theme::kCyanSoft, 5.f, 1.f);
    }
}

inline void draw_studio_subject(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& stage, uint64_t tex_handle,
                                bool studio_failed, uint16_t fallback_char_id, uint8_t accent_elem, float sc,
                                float alpha, const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face, bool en,
                                bool is_blade, const std::string& fallback_name) {
    const float cx = stage.x + stage.w * 0.5f;
    // Soft Alvis holographic pedestal ellipse/bar near the feet.
    const float ped_w = (std::min)(stage.w * 0.68f, 340.f * sc);
    const float ped_h = 10.f * sc;
    const float ped_y = stage.y + stage.h - 24.f * sc;
    theme::fill_rect(c, {cx - ped_w * 0.5f, ped_y, ped_w, ped_h},
                     0x30C8F550u, 0x124A7A18u, alpha, theme::kCyanSoft, ped_h * 0.5f, 1.0f * sc);

    if (tex_handle) {
        const float dim = (std::min)(stage.w * 0.96f, stage.h * 0.96f);
        nxrt::gfx::SdfDrawParams p{};
        p.mode = nxrt::gfx::SdfMode::ChamferTex;
        p.x = cx - dim * 0.5f;
        p.y = stage.y + (stage.h - dim) * 0.50f;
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
        c.emit_sdf(p, tex_handle);
        return;
    }

    // While the 3D model is actively decoding/uploading, keep the stage clean on the pedestal
    // so switching tabs never flashes a 2D portrait for a few frames. Only show the 2D portrait
    // fallback if the 3D model actually failed or is unavailable.
    if (!studio_failed) {
        return;
    }

    const float cy = stage.y + stage.h * 0.45f;
    const float r_out = (std::min)(stage.w, stage.h) * 0.30f;
    const theme::Color ring_col = is_blade ? blades_ui::detail::elem_col(accent_elem) : theme::kCyan;
    theme::fill_rect(c, {cx - r_out, cy - r_out, r_out * 2.f, r_out * 2.f},
                     0x0D243C68u, 0x07152848u, alpha, ring_col, r_out, 1.5f * sc);
    const float hsz = r_out * 1.25f;
    theme::draw_portrait(c, face, mnu_face, fallback_char_id,
                         {cx - hsz * 0.5f, cy - hsz * 0.5f, hsz, hsz}, sc, alpha, ring_col);
    const std::string tag = fallback_name + (en ? " · 3D Unavailable" : " · 暂缺 3D 模型");
    float tw = 0.f, th = 0.f;
    c.measure_text(13.f * sc, tag.c_str(), &tw, &th);
    c.text(cx - tw * 0.5f, ped_y - th - 8.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha), tag.c_str());
}

inline void draw_ring_slot_row(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& r, float sc, float alpha,
                               const char* tag, const std::string& title, const std::string& subtitle,
                               bool unlocked, bool is_gold, bool is_cyan, const ui::WilayAtlas* acc_atlas,
                               int icon_cell, bool draw_bottom_hairline) {
    if (is_gold) {
        theme::draw_gold_focus_box(c, r, sc, alpha);
    } else if (is_cyan) {
        theme::draw_cyan_context_box(c, r, sc, alpha);
    } else if (draw_bottom_hairline) {
        theme::hline(c, r.x + 6.f * sc, r.y + r.h + 2.f * sc, r.w - 12.f * sc, 1.f * sc, theme::kHairline, alpha);
    }

    const float isz = (std::min)(r.h - 16.f * sc, 34.f * sc);
    const float ix = r.x + 10.f * sc;
    const float iy = r.y + (r.h - isz) * 0.5f;
    if (icon_cell >= 0) {
        draw_gear_icon(c, acc_atlas, icon_cell, {ix, iy, isz, isz}, unlocked ? alpha : alpha * 0.35f,
                       is_gold ? theme::kGoldBright : is_cyan ? theme::kCyan : 0xDCEEFFDDu);
    } else {
        theme::fill_rect(c, {ix, iy, isz, isz}, 0x102C4AD0u, 0x091A30D8u, alpha,
                         is_gold ? theme::kGold : theme::kCyanSoft, 6.f * sc, 1.0f * sc);
        float tw = 0.f, th = 0.f;
        c.measure_text(12.5f * sc, tag, &tw, &th);
        c.text(ix + (isz - tw) * 0.5f, iy + (isz - th) * 0.5f, 12.5f * sc,
               theme::with_alpha(is_gold ? theme::kGoldBright : theme::kCyan, alpha), tag);
    }

    const float tx = ix + isz + 12.f * sc;
    const float tw_avail = r.x + r.w - tx - 10.f * sc;
    const std::string fit_title = ui::sdf::truncate_text(title, tw_avail, [&](const std::string& s) {
        return ui::sdf::text_width(c, 15.5f * sc, s.c_str());
    });
    const theme::Color tcol = !unlocked ? theme::kDim
                              : is_gold ? theme::kGoldBright
                              : is_cyan ? theme::kCyan
                                        : theme::kWhite;
    c.text(tx, r.y + (subtitle.empty() ? (r.h - 16.f * sc) * 0.5f : 7.f * sc), 15.5f * sc,
           theme::with_alpha(tcol, alpha), fit_title.c_str());

    if (!subtitle.empty()) {
        const std::string fit_sub = ui::sdf::truncate_text(subtitle, tw_avail, [&](const std::string& s) {
            return ui::sdf::text_width(c, 12.5f * sc, s.c_str());
        });
        c.text(tx, r.y + r.h - 21.f * sc, 12.5f * sc,
               theme::with_alpha(is_gold ? theme::kGold : theme::kMuted, alpha), fit_sub.c_str());
    }
}

inline void draw_compare_right_card(const nxrt::gfx::CanvasBuildCtx& c, const CharacterLayout& L, float sc,
                                    bool compact, float alpha, const CharacterController& ctrl,
                                    const CharacterViewData& data, double now_sec, bool en) {
    theme::draw_card(c, L.right_col, sc, alpha, true);
    const float pad = (compact ? 14.f : 18.f) * sc;
    const float rx = L.right_col.x + pad;
    const float rw = L.right_col.w - pad * 2.f;
    float y = L.right_col.y + pad;

    const auto& cmp = data.compare;
    const std::string hdr = (ctrl.is_confirming() ? (en ? "/ Confirm Change · " : "/ 确认替换 · ")
                                                  : (en ? "/ Compare · " : "/ 装备对比 · ")) +
                            (en ? cmp.slot_title_en : cmp.slot_title_zh);
    c.text(rx, y, 18.5f * sc,
           theme::with_alpha(ctrl.is_confirming() ? theme::kGoldBright : theme::kCyan, alpha), hdr.c_str());
    y += 32.f * sc;

    // Driver Arts & WP dedicated compare & action controls when editing Arts
    if (ctrl.is_arts_picker() && !data.candidates.empty()) {
        const int ci = std::clamp(ctrl.candidate_cursor(), 0, static_cast<int>(data.candidates.size()) - 1);
        const auto& art = data.candidates[static_cast<size_t>(ci)];
        const std::string wname = en ? data.arts_weapon_en : data.arts_weapon_zh;
        char winfo[128];
        std::snprintf(winfo, sizeof(winfo), "%s  ·  WP %u",
                      wname.empty() ? (en ? "Weapon" : "当前武器") : wname.c_str(), data.arts_wp);
        c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), winfo);
        y += 26.f * sc;

        // Selected Art header box
        const Rect2D hdr_box{rx, y, rw, (compact ? 62.f : 70.f) * sc};
        theme::fill_rect(c, hdr_box, 0x0C223AD8u, 0x081526E0u, alpha, theme::kCyan, 8.f * sc, 1.2f * sc);
        char lv_tag[48];
        if (art.art_rank < 5) {
            std::snprintf(lv_tag, sizeof(lv_tag), "Lv.%u -> Lv.%u", art.art_rank, art.art_rank + 1);
        } else {
            std::snprintf(lv_tag, sizeof(lv_tag), "Lv.5 (%s)", en ? "MAX" : "满级");
        }
        c.text(hdr_box.x + 12.f * sc, hdr_box.y + 8.f * sc, 18.f * sc, theme::with_alpha(theme::kWhite, alpha),
               art.name(en).c_str());
        float lvw = 0.f, lvh = 0.f;
        c.measure_text(14.5f * sc, lv_tag, &lvw, &lvh);
        c.text(hdr_box.x + hdr_box.w - 12.f * sc - lvw, hdr_box.y + 10.f * sc, 14.5f * sc,
               theme::with_alpha(art.art_rank >= 5 ? theme::kGoldBright : theme::kMint, alpha), lv_tag);

        std::string sub_meta;
        if (art.art_equipped_slot >= 0) {
            sub_meta = (en ? "Equipped Slot " : "当前配置：槽位 ") + std::to_string(art.art_equipped_slot + 1);
        } else {
            sub_meta = en ? "Learned Reserve Art" : "已习得 · 候补武技";
        }
        static constexpr const char* kComboZh[4] = {"破防", "倒地", "浮空", "猛击"};
        static constexpr const char* kComboEn[4] = {"Break", "Topple", "Launch", "Smash"};
        for (int b = 0; b < 4; ++b) {
            if (art.art_combo_mask & (1u << b)) {
                sub_meta += "  ·  ";
                sub_meta += en ? kComboEn[b] : kComboZh[b];
            }
        }
        c.text(hdr_box.x + 12.f * sc, hdr_box.y + hdr_box.h - 24.f * sc, 13.f * sc,
               theme::with_alpha(theme::kCyan, alpha), sub_meta.c_str());
        y += hdr_box.h + 14.f * sc;

        // Power / Recast / WP Cost progression
        char stats_line[160];
        if (art.art_rank < 5) {
            std::snprintf(stats_line, sizeof(stats_line),
                          en ? "Power %u%% -> %u%%   ·   Recast %u -> %u   ·   Cost %u WP"
                             : "倍率 %u%% -> %u%%   ·   充能 %u -> %u   ·   需 %u WP",
                          art.art_power_before, art.art_power_after,
                          art.art_recast_before, art.art_recast_after, art.art_wp_cost);
        } else {
            std::snprintf(stats_line, sizeof(stats_line),
                          en ? "Power %u%%   ·   Recast %u   ·   Max Rank"
                             : "倍率 %u%%   ·   充能 %u   ·   已达最高等级",
                          art.art_power_before, art.art_recast_before);
        }
        c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kMint, alpha), stats_line);
        y += 26.f * sc;

        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 10.f * sc;

        const std::string cur_eff = art.effect(en);
        if (!cur_eff.empty()) {
            const std::string ln = "Lv." + std::to_string(art.art_rank) + "  " + cur_eff;
            const auto w = ui::sdf::wrap_two_lines(c, 13.5f * sc, ln, rw, en);
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), w.first.c_str());
            y += 20.f * sc;
            if (!w.second.empty()) {
                c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), w.second.c_str());
                y += 20.f * sc;
            }
            y += 4.f * sc;
        }
        const std::string& next_eff = en ? art.art_next_effect_en : art.art_next_effect_zh;
        if (art.art_rank < 5 && !next_eff.empty()) {
            const std::string ln = "Lv." + std::to_string(art.art_rank + 1) + "  " + next_eff;
            const auto w = ui::sdf::wrap_two_lines(c, 14.f * sc, ln, rw, en);
            c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kGoldBright, alpha), w.first.c_str());
            y += 20.f * sc;
            if (!w.second.empty()) {
                c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kGoldBright, alpha), w.second.c_str());
                y += 20.f * sc;
            }
        }

        // Action summary line above the 4 action buttons
        const uint8_t act = ctrl.arts_action();
        std::string act_msg;
        theme::Color act_col = theme::kCyan;
        if (!art.art_can_apply) {
            act_msg = en ? art.art_block_en : art.art_block_zh;
            act_col = theme::kAmber;
        } else if (act < 3) {
            act_msg = (art.art_equipped_slot >= 0
                           ? (en ? "Swap into Slot " : "互换至槽位 ")
                           : (en ? "Equip into Slot " : "替换至槽位 ")) +
                      std::to_string(act + 1);
            act_col = theme::kGoldBright;
        } else {
            char wp_delta[128];
            std::snprintf(wp_delta, sizeof(wp_delta), "WP %u -> %u (-%u)",
                          art.art_wp, art.art_wp >= art.art_wp_cost ? (art.art_wp - art.art_wp_cost) : 0u,
                          art.art_wp_cost);
            act_msg = wp_delta;
            act_col = theme::kMint;
        }
        c.text(rx, L.art_action_btns[0].y - 24.f * sc, 13.5f * sc, theme::with_alpha(act_col, alpha), act_msg.c_str());

        // 4 clickable action buttons: Slot 1, Slot 2, Slot 3, Upgrade Lv+1
        for (int i = 0; i < 3; ++i) {
            char blbl[32];
            const bool is_here = (art.art_equipped_slot == i);
            std::snprintf(blbl, sizeof(blbl), is_here ? (en ? "Slot %d (Cur)" : "槽位 %d (当前)")
                                                      : (en ? "Set Slot %d" : "放入槽 %d"),
                          i + 1);
            theme::draw_pill(c, L.art_action_btns[static_cast<size_t>(i)], sc, alpha, blbl,
                             act == i && !ctrl.is_confirming(), act == i && ctrl.is_confirming());
        }
        char ulbl[64];
        if (art.art_rank >= 5) {
            std::snprintf(ulbl, sizeof(ulbl), "%s", en ? "Max Level (Lv.5)" : "已满级（Lv.5）");
        } else {
            std::snprintf(ulbl, sizeof(ulbl),
                          en ? "Upgrade to Lv.%u (-%u WP)" : "升级至 Lv.%u（消耗 %u WP）",
                          art.art_rank + 1, art.art_wp_cost);
        }
        theme::draw_pill(c, L.art_action_btns[3], sc, alpha, ulbl,
                         act == 3 && !ctrl.is_confirming(), act == 3 && ctrl.is_confirming());

        if (ctrl.is_confirming()) {
            char cd[128];
            std::snprintf(cd, sizeof(cd),
                          en ? "Auto-backups disk save · %ds left" : "应用前自动备份磁盘存档 · 剩余 %d 秒",
                          ctrl.remaining_seconds(now_sec));
            c.text(rx, L.apply_btn.y - 24.f * sc, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha), cd);
            theme::draw_pill(c, L.apply_btn, sc, alpha, en ? "[A] Confirm Apply" : "[A] 确认应用", false, true);
            theme::draw_pill(c, L.cancel_btn, sc, alpha, en ? "[B] Cancel" : "[B] 取消", false, false);
        } else {
            theme::draw_pill(c, L.apply_btn, sc, alpha, en ? "[A] Preview Apply" : "[A] 准备应用",
                             art.art_can_apply, false);
            theme::draw_pill(c, L.cancel_btn, sc, alpha, en ? "[B] Back to Slots" : "[B] 返回槽位", false, false);
        }
        return;
    }

    // Before -> After side-by-side header boxes
    const float box_w = (rw - 28.f * sc) * 0.5f;
    const float box_h = (compact ? 64.f : 74.f) * sc;
    const Rect2D cur_box{rx, y, box_w, box_h};
    const Rect2D new_box{rx + box_w + 28.f * sc, y, box_w, box_h};
    theme::fill_rect(c, cur_box, 0x0B1E36D8u, 0x071426E0u, alpha, theme::kCyanSoft, 8.f * sc, 1.1f * sc);
    theme::fill_rect(c, new_box, 0x2A2312D8u, 0x16140CE0u, alpha, theme::kGold, 8.f * sc, 1.3f * sc);
    c.text(cur_box.x + cur_box.w + 7.f * sc, y + (box_h - 20.f * sc) * 0.5f, 18.f * sc,
           theme::with_alpha(theme::kGold, alpha), "->");

    c.text(cur_box.x + 10.f * sc, cur_box.y + 8.f * sc, 12.f * sc, theme::with_alpha(theme::kDim, alpha),
           en ? "Current" : "当前装备");
    const std::string c_nm = ui::sdf::truncate_text(en ? cmp.current_name_en : cmp.current_name_zh, box_w - 20.f * sc,
                                                    [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
    c.text(cur_box.x + 10.f * sc, cur_box.y + 28.f * sc, 15.f * sc, theme::with_alpha(theme::kWhite, alpha), c_nm.c_str());

    c.text(new_box.x + 10.f * sc, new_box.y + 8.f * sc, 12.f * sc, theme::with_alpha(theme::kGold, alpha),
           en ? "Candidate" : "替换预览");
    const std::string n_nm = ui::sdf::truncate_text(en ? cmp.candidate_name_en : cmp.candidate_name_zh, box_w - 20.f * sc,
                                                    [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
    c.text(new_box.x + 10.f * sc, new_box.y + 28.f * sc, 15.f * sc, theme::with_alpha(theme::kGoldBright, alpha), n_nm.c_str());
    y += box_h + 14.f * sc;

    // Reliable stat deltas
    if (!cmp.deltas.empty()) {
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kDim, alpha),
               en ? "Reliably Computed Stat Deltas" : "可可靠计算的属性变化");
        y += 22.f * sc;
        for (const auto& d : cmp.deltas) {
            const int32_t diff = d.delta();
            c.text(rx + 4.f * sc, y, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   (en ? d.label_en : d.label_zh).c_str());
            char val[96];
            const char* suf = d.is_percent ? "%" : "";
            if (diff != 0) {
                std::snprintf(val, sizeof(val), "%d%s  ->  %d%s  (%+d%s)",
                              d.before, suf, d.after, suf, diff, suf);
            } else {
                std::snprintf(val, sizeof(val), "%d%s  ->  %d%s", d.before, suf, d.after, suf);
            }
            float vw = 0.f, vh = 0.f;
            c.measure_text(15.f * sc, val, &vw, &vh);
            const theme::Color vcol = diff > 0 ? theme::kMint : diff < 0 ? 0xFF7B6BFFu : theme::kWhite;
            c.text(rx + rw - vw, y, 15.f * sc, theme::with_alpha(vcol, alpha), val);
            y += 26.f * sc;
        }
        y += 6.f * sc;
    }

    theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
    y += 12.f * sc;

    // Effect comparison (honest full text)
    c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kDim, alpha), en ? "Effect Comparison" : "词条与效果对比");
    y += 22.f * sc;
    const std::string cur_eff = en ? cmp.current_effect_en : cmp.current_effect_zh;
    const std::string new_eff = en ? cmp.candidate_effect_en : cmp.candidate_effect_zh;
    if (!cur_eff.empty()) {
        const std::string line = (en ? "Current: " : "当前：") + cur_eff;
        const auto w = ui::sdf::wrap_two_lines(c, 13.5f * sc, line, rw, en);
        c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), w.first.c_str());
        y += 20.f * sc;
        if (!w.second.empty()) {
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), w.second.c_str());
            y += 20.f * sc;
        }
        y += 4.f * sc;
    }
    if (!new_eff.empty()) {
        const std::string line = (en ? "New: " : "候选：") + new_eff;
        const auto w = ui::sdf::wrap_two_lines(c, 14.f * sc, line, rw, en);
        c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kGoldBright, alpha), w.first.c_str());
        y += 21.f * sc;
        if (!w.second.empty()) {
            c.text(rx, y, 14.f * sc, theme::with_alpha(theme::kGoldBright, alpha), w.second.c_str());
            y += 21.f * sc;
        }
    }

    // Pouch preference block (Driver & engaged Blades favorites)
    if (cmp.is_pouch) {
        y += 8.f * sc;
        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 10.f * sc;
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "Driver & Engaged Blades Preferences" : "当前御刃者与出战异刃喜爱度");
        y += 22.f * sc;
        const std::string& cand_fav = en ? cmp.candidate_pouch_fav_en : cmp.candidate_pouch_fav_zh;
        const std::string& cand_cat = en ? cmp.candidate_pouch_cat_en : cmp.candidate_pouch_cat_zh;
        const std::string fav_l = (en ? "★ Favorite Item: " : "★ 最爱物品：") + (cand_fav.empty() ? "—" : cand_fav);
        const std::string cat_l = (en ? "♥ Liked Category: " : "♥ 喜爱品类：") + (cand_cat.empty() ? "—" : cand_cat);
        const auto fw = ui::sdf::wrap_two_lines(c, 13.5f * sc, fav_l, rw, en);
        c.text(rx, y, 13.5f * sc, theme::with_alpha(cand_fav.empty() ? theme::kDim : theme::kGoldBright, alpha),
               fw.first.c_str());
        y += 20.f * sc;
        if (!fw.second.empty()) {
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kGoldBright, alpha), fw.second.c_str());
            y += 20.f * sc;
        }
        const auto cw = ui::sdf::wrap_two_lines(c, 13.5f * sc, cat_l, rw, en);
        c.text(rx, y, 13.5f * sc, theme::with_alpha(cand_cat.empty() ? theme::kDim : theme::kCyan, alpha),
               cw.first.c_str());
        y += 20.f * sc;
        if (!cw.second.empty()) {
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha), cw.second.c_str());
            y += 20.f * sc;
        }
    }

    // Warnings: appearance preview, conflict wearer, consumable notice
    y += 10.f * sc;
    if (cmp.appearance_changes) {
        c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "3D Weapon Preview synced to candidate Core Chip." : "中央 3D 模型已同步预览该晶片武器外观。");
        y += 22.f * sc;
    }
    if (cmp.has_conflict) {
        const std::string& resolved_nm = en ? cmp.conflict_owner_en : cmp.conflict_owner_zh;
        const std::string owner_txt = resolved_nm.empty() ? ("#" + std::to_string(cmp.conflict_owner)) : resolved_nm;
        const std::string conf = en ? ("Will unequip from " + owner_txt)
                                    : ("应用时将自动从 " + owner_txt + " 卸下");
        c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha), conf.c_str());
        y += 22.f * sc;
    }
    if (cmp.consumable) {
        const Rect2D warn{rx, y, rw, 34.f * sc};
        theme::fill_rect(c, warn, 0x3D2A14D8u, 0x26180CE0u, alpha, theme::kAmber, 6.f * sc, 1.1f * sc);
        c.text(warn.x + 10.f * sc, warn.y + 8.f * sc, 13.f * sc, theme::with_alpha(theme::kAmber, alpha),
               en ? "Consumable: spends 1 item on Apply." : "消耗品提醒：确认应用后将永久消耗 1 个。");
        y += 42.f * sc;
    }

    // Honest readback disclaimer
    const std::string& note = en ? cmp.honest_note_en : cmp.honest_note_zh;
    if (!note.empty()) {
        const auto nw = ui::sdf::wrap_two_lines(c, 12.5f * sc, note, rw, en);
        const float note_y = L.apply_btn.y - (ctrl.is_confirming() ? 66.f : 44.f) * sc;
        c.text(rx, note_y, 12.5f * sc, theme::with_alpha(theme::kDim, alpha), nw.first.c_str());
        if (!nw.second.empty()) {
            c.text(rx, note_y + 17.f * sc, 12.5f * sc, theme::with_alpha(theme::kDim, alpha), nw.second.c_str());
        }
    }

    if (ctrl.is_confirming()) {
        char cd[128];
        std::snprintf(cd, sizeof(cd),
                      en ? "Auto-backups disk save · %ds left" : "应用前自动备份磁盘存档 · 剩余 %d 秒",
                      ctrl.remaining_seconds(now_sec));
        c.text(rx, L.apply_btn.y - 24.f * sc, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha), cd);
        theme::draw_pill(c, L.apply_btn, sc, alpha, en ? "[A] Confirm Apply" : "[A] 确认应用", false, true);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, en ? "[B] Cancel" : "[B] 取消", false, false);
    } else {
        theme::draw_pill(c, L.apply_btn, sc, alpha, en ? "[A] Preview Apply" : "[A] 准备应用", true, false);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, en ? "[B] Back to Slots" : "[B] 返回槽位", false, false);
    }
}

inline void draw_high_density_drawer(const nxrt::gfx::CanvasBuildCtx& c, const CharacterLayout& L, float sc,
                                     bool compact, float alpha, const CharacterController& ctrl,
                                     const CharacterViewData& data, bool en, const ui::WilayAtlas* acc_atlas) {
    theme::draw_card(c, L.left_col, sc, alpha, true);
    const float pad = (compact ? 12.f : 16.f) * sc;
    const float lx = L.left_col.x + pad;
    const bool is_arts = ctrl.is_arts_picker();
    const std::string title = is_arts
                                  ? ((en ? "/ Arts · " : "/ 武技 · ") +
                                     (en ? data.arts_weapon_en : data.arts_weapon_zh))
                                  : ((en ? "/ Select · " : "/ 选择候选 · ") +
                                     (en ? data.compare.slot_title_en : data.compare.slot_title_zh));
    const std::string fit_title = ui::sdf::truncate_text(
        title, (std::max)(80.f * sc, L.drawer_close_pill.x - lx - 10.f * sc),
        [&](const std::string& s) { return ui::sdf::text_width(c, 17.5f * sc, s.c_str()); });
    c.text(lx, L.left_col.y + pad, 17.5f * sc, theme::with_alpha(theme::kCyan, alpha), fit_title.c_str());

    theme::draw_pill(c, L.drawer_close_pill, sc, alpha, en ? "Back" : "返回", false, false);
    if (is_arts) {
        theme::draw_pill(c, L.drawer_filter_pill, sc, alpha, en ? "Action [X]" : "切换操作 [X]", true, false);
        theme::draw_pill(c, L.drawer_sort_pill, sc, alpha, en ? "Weapon [Y]" : "切换武器 [Y]", false, false);
    } else {
        const bool is_pouch_drawer = (ctrl.mode() == CharacterViewMode::DriverOverview &&
                                      driver_pouch_slot_index(ctrl.driver_slot()) >= 0);
        const bool is_acc_drawer = (ctrl.mode() == CharacterViewMode::DriverOverview &&
                                    driver_accessory_slot_index(ctrl.driver_slot()) >= 0);
        theme::draw_pill(c, L.drawer_filter_pill, sc, alpha,
                         ctrl.spare_only() ? (en ? "Spare [X]" : "仅闲置 [X]") : (en ? "Owned [X]" : "全部持有 [X]"),
                         ctrl.spare_only(), false);
        const char* sort_lbls_acc[] = {en ? "Newest [Y]" : "从新到旧 [Y]", en ? "Owner [Y]" : "按占用者 [Y]",
                                       en ? "Effect [Y]" : "按效果 [Y]", en ? "Rarity [Y]" : "按稀有 [Y]",
                                       en ? "Name [Y]" : "按名称 [Y]"};
        const char* sort_lbls_chip[] = {en ? "Newest [Y]" : "从新到旧 [Y]", en ? "ATK [Y]" : "按攻击 [Y]",
                                        en ? "ATK [Y]" : "按攻击 [Y]", en ? "Name [Y]" : "按名称 [Y]"};
        const char* sort_lbls_pouch[] = {en ? "Favorite [Y]" : "喜爱优先 [Y]", en ? "Newest [Y]" : "从新到旧 [Y]",
                                         en ? "Trust [Y]" : "按信赖 [Y]", en ? "Name [Y]" : "按名称 [Y]"};
        const char* slbl = is_pouch_drawer ? sort_lbls_pouch[ctrl.sort_mode() % 4]
                           : is_acc_drawer ? sort_lbls_acc[ctrl.sort_mode() % 5]
                                           : sort_lbls_chip[ctrl.sort_mode() % 4];
        theme::draw_pill(c, L.drawer_sort_pill, sc, alpha, slbl, is_acc_drawer && (ctrl.sort_mode() % 5 == 1), false);
    }

    const int total = static_cast<int>(data.candidates.size());
    if (total == 0) {
        c.text(L.drawer_list.viewport.x + 8.f * sc, L.drawer_list.viewport.y + 18.f * sc, 14.5f * sc,
               theme::with_alpha(theme::kMuted, alpha),
               is_arts ? (en ? "No learned Arts available for this weapon." : "当前武器暂无已习得武技数据。")
                       : (en ? "No matching candidates in bag." : "背包中暂无匹配候选条目。"));
        return;
    }

    const int sel = std::clamp(ctrl.candidate_cursor(), 0, total - 1);
    const int top = ui::logic::adjust_scroll_offset(sel, ctrl.candidate_scroll(), L.drawer_list.visible_rows, total);
    for (int vis = 0; vis < L.drawer_list.visible_rows; ++vis) {
        const int idx = top + vis;
        if (idx >= total) break;
        const auto& item = data.candidates[static_cast<size_t>(idx)];
        const auto rr = L.drawer_list.row_rect(vis);
        const bool is_sel = (idx == sel);
        const bool is_gold = is_sel && !ctrl.is_confirming();

        if (is_gold) theme::draw_gold_focus_box(c, rr, sc, alpha);
        else if (is_sel) theme::draw_cyan_context_box(c, rr, sc, alpha);
        else if (vis + 1 < L.drawer_list.visible_rows && idx + 1 < total) {
            theme::hline(c, rr.x + 6.f * sc, rr.y + rr.h + 2.f * sc, rr.w - 12.f * sc, 1.f * sc, theme::kHairline, alpha);
        }

        const float isz = 30.f * sc;
        const Rect2D icon_r{rr.x + 8.f * sc, rr.y + (rr.h - isz) * 0.5f, isz, isz};
        if (item.kind == CandidateActionKind::EquipOrUpgradeArt) {
            theme::fill_rect(c, icon_r, item.art_equipped_slot >= 0 ? 0x164468D8u : 0x0E2238D0u,
                             0x091A2EE0u, alpha, is_gold ? theme::kGold : theme::kCyanSoft, 6.f * sc, 1.1f * sc);
            char stag[12];
            if (item.art_equipped_slot >= 0) std::snprintf(stag, sizeof(stag), "0%d", item.art_equipped_slot + 1);
            else std::snprintf(stag, sizeof(stag), "%s", en ? "RS" : "补");
            float sw = 0.f, sh = 0.f;
            c.measure_text(12.5f * sc, stag, &sw, &sh);
            c.text(icon_r.x + (icon_r.w - sw) * 0.5f, icon_r.y + (icon_r.h - sh) * 0.5f, 12.5f * sc,
                   theme::with_alpha(is_gold ? theme::kGoldBright : theme::kCyan, alpha), stag);
        } else if (item.item_id == 0) {
            theme::fill_rect(c, icon_r, 0x261B2CD8u, 0x181020E0u, alpha,
                             is_gold ? theme::kGold : theme::kCoral, 6.f * sc, 1.1f * sc);
            const char* ctag = en ? "CLR" : "卸";
            float sw = 0.f, sh = 0.f;
            c.measure_text(12.f * sc, ctag, &sw, &sh);
            c.text(icon_r.x + (icon_r.w - sw) * 0.5f, icon_r.y + (icon_r.h - sh) * 0.5f, 12.f * sc,
                   theme::with_alpha(is_gold ? theme::kGoldBright : theme::kCoral, alpha), ctag);
        } else {
            draw_gear_icon(c, acc_atlas, item.icon_cell >= 0 ? item.icon_cell : 64, icon_r, alpha,
                           is_gold ? theme::kGoldBright : item.is_current ? theme::kCyan : 0xEFF7FFFFu);
        }

        const float tx = rr.x + isz + 18.f * sc;
        const bool all_occ_other = (item.conflict_owner != 0u && !item.is_current);
        char qbuf[40]{};
        if (item.kind == CandidateActionKind::EquipOrUpgradeArt) {
            std::snprintf(qbuf, sizeof(qbuf), "Lv.%u", item.art_rank);
        } else if (item.is_current) std::snprintf(qbuf, sizeof(qbuf), "%s", en ? "EQP" : "已装");
        else if (item.item_id == 0) std::snprintf(qbuf, sizeof(qbuf), "%s", en ? "CLR" : "卸下");
        else if (all_occ_other) std::snprintf(qbuf, sizeof(qbuf), "x%u %s", item.count, en ? "EQ" : "占");
        else if (item.equipped > 0 && item.count > item.equipped) {
            std::snprintf(qbuf, sizeof(qbuf), "x%u (%s%u)", item.count, en ? "Sp" : "闲", item.count - item.equipped);
        } else std::snprintf(qbuf, sizeof(qbuf), "x%u", item.count);
        float qw = 0.f, qh = 0.f;
        c.measure_text(13.5f * sc, qbuf, &qw, &qh);
        const theme::Color qcol =
            (item.kind == CandidateActionKind::EquipOrUpgradeArt && item.art_rank >= 5) ? theme::kGoldBright
            : item.is_current ? theme::kCyan
            : all_occ_other   ? theme::kAmber
            : is_gold         ? theme::kGoldBright
                              : theme::kMuted;
        c.text(rr.x + rr.w - 10.f * sc - qw, rr.y + 8.f * sc, 13.5f * sc, theme::with_alpha(qcol, alpha), qbuf);

        const std::string& pfav = item.pouch_fav(en);
        const std::string& pcat = item.pouch_cat(en);
        const std::string nm_raw = (!pfav.empty() ? (en ? "★ " : "★ ") : (!pcat.empty() ? "♥ " : "")) + item.name(en);
        const std::string nm = ui::sdf::truncate_text(nm_raw, rr.w - isz - qw - 34.f * sc,
                                                      [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
        const theme::Color nm_col = is_gold ? theme::kGoldBright
                                    : item.is_current ? theme::kCyan
                                    : !pfav.empty() ? theme::kGold
                                    : theme::kWhite;
        c.text(tx, rr.y + 6.f * sc, 15.f * sc, theme::with_alpha(nm_col, alpha), nm.c_str());

        const std::string& own_lbl = item.owners_label(en);
        std::string sub_raw = item.effect(en);
        if (!own_lbl.empty()) {
            const std::string own_tag = (en ? "[Eq: " : "[占: ") + own_lbl + "]";
            sub_raw = sub_raw.empty() ? own_tag : (own_tag + " · " + sub_raw);
        } else if (!pfav.empty() || !pcat.empty()) {
            std::string pref_tag;
            if (!pfav.empty()) pref_tag += (en ? "Fav: " : "最爱：") + pfav;
            if (!pcat.empty()) {
                if (!pref_tag.empty()) pref_tag += " · ";
                pref_tag += (en ? "Like: " : "喜爱：") + pcat;
            }
            sub_raw = sub_raw.empty() ? pref_tag : (pref_tag + " · " + sub_raw);
        }
        const std::string eff = ui::sdf::truncate_text(sub_raw, rr.w - isz - 28.f * sc,
                                                       [&](const std::string& s) { return ui::sdf::text_width(c, 12.f * sc, s.c_str()); });
        if (!eff.empty()) {
            const theme::Color sub_col = is_gold ? theme::kGold
                                         : all_occ_other ? theme::kAmber
                                         : !own_lbl.empty() ? theme::kCyan
                                         : !pfav.empty() ? theme::kGold
                                         : !pcat.empty() ? theme::kCyan
                                         : theme::kMuted;
            c.text(tx, rr.y + rr.h - 19.f * sc, 12.f * sc, theme::with_alpha(sub_col, alpha), eff.c_str());
        }
    }

    const auto thumb = ui::sdf::compute_scrollbar_thumb(L.drawer_list.viewport.y, L.drawer_list.viewport.h,
                                                        L.drawer_list.visible_rows, total, top, 20.f * sc);
    if (thumb.visible) {
        const float sx = L.drawer_list.viewport.x + L.drawer_list.viewport.w + 3.f * sc;
        theme::fill_rect(c, {sx, L.drawer_list.viewport.y, 4.f * sc, L.drawer_list.viewport.h}, 0x264B6C66u, 0x264B6C66u, alpha);
        theme::fill_rect(c, {sx, thumb.y, 4.f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
    }
}

inline void draw_inline_aux_sublist(const nxrt::gfx::CanvasBuildCtx& c, const CharacterLayout& L, float sc,
                                    float alpha, const CharacterController& ctrl, const CharacterViewData& data,
                                    bool en, const ui::WilayAtlas* item_atlas = nullptr) {
    theme::fill_rect(c, L.inline_box, 0x091A30E8u, 0x051020F0u, alpha, theme::kCyanSoft, 8.f * sc, 1.2f * sc);
    const char* aux_sorts[] = {en ? "Newest" : "从新到旧", en ? "Owner" : "按占用者", en ? "Effect" : "按效果",
                               en ? "Rarity" : "按稀有", en ? "Name" : "按名称"};
    const std::string aux_hdr =
        (en ? "Aux Core · [X] " : "辅助核心 · [X]") +
        std::string(ctrl.spare_only() ? (en ? "Spare" : "仅闲置") : (en ? "All" : "全部")) +
        " · [Y]" + aux_sorts[ctrl.sort_mode() % 5];
    c.text(L.inline_box.x + 10.f * sc, L.inline_box.y + 6.f * sc, 12.5f * sc,
           theme::with_alpha(theme::kCyan, alpha), aux_hdr.c_str());

    const int total = static_cast<int>(data.candidates.size());
    if (total == 0) {
        c.text(L.inline_list.viewport.x + 6.f * sc, L.inline_list.viewport.y + 10.f * sc, 13.5f * sc,
               theme::with_alpha(theme::kMuted, alpha), en ? "No Aux Cores available." : "暂无可用辅助核心。");
        return;
    }

    const int sel = std::clamp(ctrl.candidate_cursor(), 0, total - 1);
    const int top = ui::logic::adjust_scroll_offset(sel, ctrl.candidate_scroll(), L.inline_list.visible_rows, total);
    for (int vis = 0; vis < L.inline_list.visible_rows; ++vis) {
        const int idx = top + vis;
        if (idx >= total) break;
        const auto& item = data.candidates[static_cast<size_t>(idx)];
        const auto rr = L.inline_list.row_rect(vis);
        const bool is_sel = (idx == sel);
        const bool is_gold = is_sel && !ctrl.is_confirming();

        if (is_gold) theme::draw_gold_focus_box(c, rr, sc, alpha);
        else if (is_sel) theme::draw_cyan_context_box(c, rr, sc, alpha);
        else if (vis + 1 < L.inline_list.visible_rows && idx + 1 < total) {
            theme::hline(c, rr.x + 4.f * sc, rr.y + rr.h + 1.5f * sc, rr.w - 8.f * sc, 1.f * sc, theme::kHairline, alpha);
        }

        const float isz = 22.f * sc;
        const Rect2D ir{rr.x + 6.f * sc, rr.y + (rr.h - isz) * 0.5f, isz, isz};
        if (item.item_id == 0) {
            theme::fill_rect(c, ir, 0x261B2CD8u, 0x181020E0u, alpha, is_gold ? theme::kGold : theme::kCoral, 4.f * sc, 1.f);
            const char* ct = en ? "-" : "卸";
            float cw = 0.f, ch = 0.f;
            c.measure_text(11.f * sc, ct, &cw, &ch);
            c.text(ir.x + (ir.w - cw) * 0.5f, ir.y + (ir.h - ch) * 0.5f, 11.f * sc,
                   theme::with_alpha(is_gold ? theme::kGoldBright : theme::kCoral, alpha), ct);
        } else {
            draw_gear_icon(c, item_atlas, item.icon_cell >= 0 ? item.icon_cell : theme::all_item_cell(3u, 0u), ir,
                           alpha, is_gold ? theme::kGoldBright : item.is_current ? theme::kCyan : 0x70DEEDFFu);
        }

        const bool all_occ_other = (item.conflict_owner != 0u && !item.is_current);
        char qbuf[24]{};
        if (item.is_current) std::snprintf(qbuf, sizeof(qbuf), "%s", en ? "EQP" : "已装");
        else if (item.item_id == 0) std::snprintf(qbuf, sizeof(qbuf), "%s", en ? "CLR" : "卸下");
        else std::snprintf(qbuf, sizeof(qbuf), "x%u", item.count);
        float qw = 0.f, qh = 0.f;
        c.measure_text(12.5f * sc, qbuf, &qw, &qh);
        c.text(rr.x + rr.w - 8.f * sc - qw, rr.y + (rr.h - qh) * 0.5f, 12.5f * sc,
               theme::with_alpha(all_occ_other ? theme::kAmber : is_gold ? theme::kGoldBright : theme::kMuted, alpha),
               qbuf);

        float right_edge = rr.x + rr.w - 8.f * sc - qw - 6.f * sc;
        const std::string& own_lbl = item.owners_label(en);
        if (!own_lbl.empty()) {
            const float max_own_w = (std::max)(40.f * sc, rr.w * 0.42f);
            const std::string otag = ui::sdf::truncate_text(
                "[" + own_lbl + "]", max_own_w,
                [&](const std::string& s) { return ui::sdf::text_width(c, 11.5f * sc, s.c_str()); });
            float ow = 0.f, oh = 0.f;
            c.measure_text(11.5f * sc, otag.c_str(), &ow, &oh);
            right_edge -= ow;
            c.text(right_edge, rr.y + (rr.h - oh) * 0.5f, 11.5f * sc,
                   theme::with_alpha(all_occ_other ? theme::kAmber : theme::kCyan, alpha), otag.c_str());
            right_edge -= 6.f * sc;
        }

        const float tx = ir.x + isz + 8.f * sc;
        const std::string nm = ui::sdf::truncate_text(
            item.name(en), (std::max)(40.f * sc, right_edge - tx),
            [&](const std::string& s) { return ui::sdf::text_width(c, 13.5f * sc, s.c_str()); });
        c.text(tx, rr.y + (rr.h - 14.f * sc) * 0.5f, 13.5f * sc,
               theme::with_alpha(is_gold ? theme::kGoldBright : item.is_current ? theme::kCyan : theme::kWhite, alpha),
               nm.c_str());
    }

    const auto thumb = ui::sdf::compute_scrollbar_thumb(L.inline_list.viewport.y, L.inline_list.viewport.h,
                                                        L.inline_list.visible_rows, total, top, 16.f * sc);
    if (thumb.visible) {
        const float sx = L.inline_list.viewport.x + L.inline_list.viewport.w + 3.f * sc;
        theme::fill_rect(c, {sx, L.inline_list.viewport.y, 3.5f * sc, L.inline_list.viewport.h}, 0x264B6C66u, 0x264B6C66u, alpha);
        theme::fill_rect(c, {sx, thumb.y, 3.5f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
    }
}

}  // namespace detail

inline void draw_character_workspace(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& workspace, float sc,
                                     bool compact, float alpha, const shell::ShellController& shell_ctrl,
                                     const CharacterController& ctrl, const CharacterViewData& data,
                                     const codex::LiveProgressSnapshot& snap, const guide::world::Index* db,
                                     double now_sec, bool en, const ui::WilayAtlas* face,
                                     const ui::WilayAtlas* mnu_face, const ui::WilayAtlas* acc_atlas,
                                     ui::PadLabelStyle pad_style = ui::PadLabelStyle::Switch) {
    const auto L = compute_character_layout(workspace, sc, compact, ctrl, static_cast<int>(data.party_drivers.size()));
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content);
    const float pad = (compact ? 12.f : 16.f) * sc;
    const auto& pl = ui::pad_labels(pad_style);

    // -----------------------------------------------------------------------
    // 1. Top Context Bar (Driver L/R Portrait Quick-Switcher OR Blade Back Pill)
    // -----------------------------------------------------------------------
    if (ctrl.mode() == CharacterViewMode::BladeDetail) {
        const std::string drv_nm = blades_ui::detail::resolve_driver_name(data.blade_owner_driver, en);
        const std::string back_lbl = (en ? "<- Back to " : "<- 返回 ") + drv_nm + "  [" + pl.cancel + "]";
        theme::draw_pill(c, L.back_pill, sc, alpha, back_lbl.c_str(), true, false);

        const std::string bname = blades_ui::detail::resolve_blade_name(db, snap, data.blade_id, en);
        const std::string crumb = drv_nm + "  /  " + bname + "  ·  " +
                                  party_ui::element_label(data.blade_element, en) + " · " +
                                  blades_ui::detail::role_lbl(data.blade_role, en);
        c.text(L.back_pill.x + L.back_pill.w + 18.f * sc, L.top_bar.y + 12.f * sc, 16.5f * sc,
               theme::with_alpha(blades_ui::detail::elem_col(data.blade_element), alpha), crumb.c_str());
    } else {
        // Left shoulder badge (clickable)
        const Rect2D& lb_r = L.prev_driver_btn;
        theme::fill_rect(c, lb_r, 0x0E243FD8u, 0x081628E0u, alpha, theme::kCyanSoft, 5.f * sc, 1.f * sc);
        float lw = 0.f, lh = 0.f;
        c.measure_text(13.f * sc, pl.l, &lw, &lh);
        c.text(lb_r.x + (lb_r.w - lw) * 0.5f, lb_r.y + (lb_r.h - lh) * 0.5f, 13.f * sc,
               theme::with_alpha(theme::kCyan, alpha), pl.l);

        for (size_t i = 0; i < L.driver_pills.size() && i < data.party_drivers.size(); ++i) {
            const uint16_t did = data.party_drivers[i];
            const auto& pr = L.driver_pills[i];
            const bool active = (did == data.driver_id);
            if (active) theme::draw_cyan_context_box(c, pr, sc, alpha);
            else theme::fill_rect(c, pr, 0x0B1E36B8u, 0x071324C8u, alpha, 0x3D6A8A66u, 7.f * sc, 1.f * sc);
            const float psz = pr.h - 8.f * sc;
            theme::draw_portrait(c, face, mnu_face, did, {pr.x + 5.f * sc, pr.y + 4.f * sc, psz, psz},
                                 sc, alpha, active ? theme::kGold : 0x4E83A677u);
            const std::string dnm = blades_ui::detail::resolve_driver_name(did, en);
            c.text(pr.x + psz + 12.f * sc, pr.y + (pr.h - 15.f * sc) * 0.5f, 15.f * sc,
                   theme::with_alpha(active ? theme::kGoldBright : theme::kMuted, alpha), dnm.c_str());
        }

        const Rect2D& rb_r = L.next_driver_btn;
        theme::fill_rect(c, rb_r, 0x0E243FD8u, 0x081628E0u, alpha, theme::kCyanSoft, 5.f * sc, 1.f * sc);
        float rbw = 0.f, rbh = 0.f;
        c.measure_text(13.f * sc, pl.r, &rbw, &rbh);
        c.text(rb_r.x + (rb_r.w - rbw) * 0.5f, rb_r.y + (rb_r.h - rbh) * 0.5f, 13.f * sc,
               theme::with_alpha(theme::kCyan, alpha), pl.r);

        char rinfo[128];
        const std::string& cls = en ? data.driver_class_en : data.driver_class_zh;
        std::snprintf(rinfo, sizeof(rinfo), "Lv.%u  ·  %s", data.driver_level, cls.empty() ? "—" : cls.c_str());
        float rw = 0.f, rh = 0.f;
        c.measure_text(15.5f * sc, rinfo, &rw, &rh);
        c.text(L.top_bar.x + L.top_bar.w - rw, L.top_bar.y + (L.top_bar.h - rh) * 0.5f, 15.5f * sc,
               theme::with_alpha(theme::kGold, alpha), rinfo);
    }

    // -----------------------------------------------------------------------
    // 2. Left Column: High-Density Drawer OR Ring Equipment Slots
    // -----------------------------------------------------------------------
    if (ctrl.active_expansion_mode() == CandidateExpansionMode::HighDensityDrawer) {
        detail::draw_high_density_drawer(c, L, sc, compact, alpha, ctrl, data, en, acc_atlas);
    } else if (ctrl.mode() == CharacterViewMode::DriverOverview) {
        theme::draw_card(c, L.left_col, sc, alpha, true);
        const float lx = L.left_col.x + pad;
        c.text(lx, L.left_col.y + (compact ? 14.f : 16.f) * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
               snap.is_torna ? (en ? "/ ACCESSORIES & CHARM" : "/ 饰品与武器护符")
                             : (en ? "/ ACCESSORIES" : "/ 饰品槽位"));
        for (int i = 0; i < 3; ++i) {
            const auto slot_enum = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Accessory0) + i);
            const auto& eq = data.accessories[static_cast<size_t>(i)];
            const bool sel = (ctrl.driver_slot() == slot_enum);
            const bool is_charm = snap.is_torna && i == 2;
            char tag[8];
            if (is_charm) std::snprintf(tag, sizeof(tag), "%s", en ? "CHM" : "护");
            else std::snprintf(tag, sizeof(tag), "0%d", i + 1);
            const std::string title = !eq.unlocked ? (en ? "Locked (NG+)" : "未解锁（二周目）")
                                      : eq.item_id ? eq.name(en)
                                                   : (is_charm ? (en ? "(No Charm)" : "（无武器护符）")
                                                               : (en ? "(Empty Slot)" : "（空位）"));
            detail::draw_ring_slot_row(c, L.acc_slots[static_cast<size_t>(i)], sc, alpha, tag, title,
                                       eq.unlocked ? eq.sub(en) : "", eq.unlocked, sel && content_focus, sel,
                                       acc_atlas, eq.item_id ? eq.icon_cell : -1, i < 2);
        }

        c.text(lx, L.pouch_slots[0].y - 18.f * sc, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "/ POUCH ITEMS (ACTUAL SLOTS)" : "/ 收纳包（实际槽位）");
        for (int i = 0; i < 3; ++i) {
            const auto slot_enum = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Pouch0) + i);
            const auto& eq = data.pouches[static_cast<size_t>(i)];
            const bool sel = (ctrl.driver_slot() == slot_enum);
            char tag[8];
            std::snprintf(tag, sizeof(tag), "P%d", i + 1);
            const std::string title = !eq.unlocked ? (i == 2 ? (en ? "Locked (NG+ / Story)" : "未解锁（二周目/剧情锁）")
                                                              : (en ? "Locked (Story / Kit)" : "未解锁（剧情/扩展包）"))
                                      : eq.item_id ? eq.name(en)
                                                   : (en ? "(Empty Pouch)" : "（空收纳包）");
            detail::draw_ring_slot_row(c, L.pouch_slots[static_cast<size_t>(i)], sc, alpha, tag, title,
                                       eq.unlocked ? eq.sub(en) : "", eq.unlocked, sel && content_focus, sel,
                                       acc_atlas, eq.item_id ? eq.icon_cell : -1, i < 2);
        }

        c.text(lx, L.arts_slot.y - 18.f * sc, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "/ ARTS, WP & APPEARANCE" : "/ 武技、WP 与外观");
        const bool arts_sel = (ctrl.driver_slot() == DriverRingSlot::Arts);
        std::string arts_hdr = en ? "Driver Arts & WP" : "御刃者武技与 WP";
        if (!data.arts_weapon_zh.empty() || data.arts_wp > 0) {
            const std::string& wnm = en ? data.arts_weapon_en : data.arts_weapon_zh;
            if (!wnm.empty()) arts_hdr += " · " + wnm;
            arts_hdr += " · WP " + std::to_string(data.arts_wp);
        }
        detail::draw_ring_slot_row(c, L.arts_slot, sc, alpha, en ? "ART" : "技",
                                   arts_hdr,
                                   en ? data.arts_summary_en : data.arts_summary_zh, true,
                                   arts_sel && content_focus, arts_sel, nullptr, -1, true);
        const bool app_sel = (ctrl.driver_slot() == DriverRingSlot::Appearance);
        detail::draw_ring_slot_row(c, L.appear_slot, sc, alpha, en ? "FIT" : "装",
                                   en ? "Appearance / Fitting Room" : "外观 / 试衣间",
                                   en ? "Keep current Driver & open 3D Fitting" : "保留当前角色进入 3D 试衣间", true,
                                   app_sel && content_focus, app_sel, nullptr, -1, false);
    } else {
        // Blade Detail Left Column (Core Chip + Aux Cores 1-3 with optional Lightweight Inline Sub-List)
        theme::draw_card(c, L.left_col, sc, alpha, true);
        const float lx = L.left_col.x + pad;
        c.text(lx, L.left_col.y + (compact ? 14.f : 16.f) * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "/ CORE CHIP" : "/ 核心晶片");
        const bool chip_sel = (ctrl.blade_slot() == BladeRingSlot::CoreChip);
        detail::draw_ring_slot_row(c, L.chip_slot, sc, alpha, en ? "CHP" : "晶",
                                   data.core_chip.name(en).empty() ? (en ? "Signature Weapon" : "专属 / 初始晶片")
                                                                   : data.core_chip.name(en),
                                   data.core_chip.sub(en), true,
                                   chip_sel && content_focus && !ctrl.is_modal(), chip_sel, acc_atlas,
                                   theme::all_item_cell(1u, 0u), false);

        c.text(lx, L.aux_slots[0].y - 20.f * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "/ AUX CORES" : "/ 辅助核心");
        const bool aux_inline = (ctrl.active_expansion_mode() == CandidateExpansionMode::InlineSubList);
        const int active_aux = aux_inline ? blade_aux_slot_index(ctrl.blade_slot()) : -1;
        for (int i = 0; i < 3; ++i) {
            const auto slot_enum = static_cast<BladeRingSlot>(static_cast<int>(BladeRingSlot::AuxCore0) + i);
            const auto& eq = data.aux_cores[static_cast<size_t>(i)];
            const bool sel = (ctrl.blade_slot() == slot_enum);
            char tag[8];
            std::snprintf(tag, sizeof(tag), "A%d", i + 1);
            const std::string title = !eq.unlocked ? (en ? "Locked" : "未解锁")
                                      : eq.item_id ? eq.name(en)
                                                   : (en ? "(Empty Aux Core)" : "（空核心槽）");
            detail::draw_ring_slot_row(c, L.aux_slots[static_cast<size_t>(i)], sc, alpha, tag, title,
                                       eq.unlocked ? eq.sub(en) : "", eq.unlocked,
                                       sel && content_focus && !ctrl.is_modal(), sel,
                                       acc_atlas, eq.item_id ? eq.icon_cell : -1, i < 2 && i != active_aux);
            if (i == active_aux) {
                detail::draw_inline_aux_sublist(c, L, sc, alpha, ctrl, data, en, acc_atlas);
            }
        }

        const bool wpn_sel = (ctrl.blade_slot() == BladeRingSlot::WeaponLook);
        detail::draw_ring_slot_row(c, L.weapon_look_slot, sc, alpha, en ? "WPN" : "武",
                                   en ? "Weapon & Appearance" : "武器外观 / 试衣间",
                                   en ? data.wpn_name_en : data.wpn_name_zh, true,
                                   wpn_sel && content_focus && !ctrl.is_modal(), wpn_sel, nullptr, -1, true);
        const bool aff_sel = (ctrl.blade_slot() == BladeRingSlot::Affinity);
        detail::draw_ring_slot_row(c, L.affinity_slot, sc, alpha, en ? "AFF" : "绊",
                                   en ? "Affinity Chart (Codex)" : "牵绊圆环（世界百科）",
                                   en ? data.affinity_summary_en : data.affinity_summary_zh, true,
                                   aff_sel && content_focus && !ctrl.is_modal(), aff_sel, nullptr, -1, false);
    }

    // -----------------------------------------------------------------------
    // 3. Center Transparent Live 3D Stage + Bottom Blade Cards / Linked Driver Card
    // -----------------------------------------------------------------------
    if (ctrl.mode() == CharacterViewMode::DriverOverview) {
        const Rect2D model_area{L.center_stage.x, L.center_stage.y, L.center_stage.w,
                                (std::max)(140.f * sc, L.blade_cards[0].y - L.center_stage.y - 10.f * sc)};
        detail::draw_studio_subject(c, model_area, data.studio_tex_handle, data.studio_failed, data.driver_id, 0, sc,
                                    alpha, face, mnu_face, en, false,
                                    blades_ui::detail::resolve_driver_name(data.driver_id, en));

        // Bottom 3 Engaged Blade Cards (distinct [A] Blade Detail vs [X] Swap Blade)
        for (int i = 0; i < 3; ++i) {
            const auto& bc = L.blade_cards[static_cast<size_t>(i)];
            const auto& sb = L.blade_swap_btns[static_cast<size_t>(i)];
            const uint16_t bid = data.engaged_blades[static_cast<size_t>(i)];
            const bool unlocked = (i < data.unlocked_blade_slots) || bid != 0u;
            const auto slot_enum = static_cast<DriverRingSlot>(static_cast<int>(DriverRingSlot::Blade0) + i);
            const bool sel = (ctrl.driver_slot() == slot_enum);
            const bool gold = sel && content_focus && !ctrl.is_modal();
            const bool lead = (bid != 0u && i == data.lead_blade_slot);

            if (gold) theme::draw_gold_focus_box(c, bc, sc, alpha);
            else if (lead || sel) theme::draw_cyan_context_box(c, bc, sc, alpha);
            else theme::fill_rect(c, bc, 0x0B1F38D0u, 0x071426DCu, alpha, 0x45749677u, 10.f * sc, 1.1f * sc);

            const float psz = (compact ? 42.f : 50.f) * sc;
            if (bid) {
                theme::draw_portrait(c, face, mnu_face, bid, {bc.x + 8.f * sc, bc.y + 8.f * sc, psz, psz},
                                     sc, alpha, gold ? theme::kGold : theme::kCyanSoft);
            }
            const float tx = bid ? (bc.x + psz + 14.f * sc) : (bc.x + 12.f * sc);
            const std::string bnm = bid ? blades_ui::detail::resolve_blade_name(db, snap, bid, en)
                                        : (snap.is_torna && i == 2 ? (en ? "Torna: 2 Blades" : "伊拉限 2 异刃")
                                                                   : (unlocked ? (en ? "Empty" : "空位")
                                                                               : (en ? "Locked" : "未解锁")));
            const std::string fit_nm = ui::sdf::truncate_text(bnm, bc.x + bc.w - tx - 8.f * sc,
                                                              [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
            c.text(tx, bc.y + 10.f * sc, 15.f * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : bid ? theme::kWhite : theme::kMuted, alpha),
                   fit_nm.c_str());

            char slot_sub[64];
            if (lead) {
                std::snprintf(slot_sub, sizeof(slot_sub), "0%d%s", i + 1, en ? " · Lead" : " · 首发");
            } else if (bid) {
                std::snprintf(slot_sub, sizeof(slot_sub), "0%d · [%s] %s", i + 1, pl.confirm, en ? "Detail" : "详情");
            } else {
                std::snprintf(slot_sub, sizeof(slot_sub), "0%d", i + 1);
            }
            c.text(tx, bc.y + 32.f * sc, 12.f * sc, theme::with_alpha(lead ? theme::kCyan : theme::kDim, alpha), slot_sub);

            // Explicit separate [X] Swap Blade pill inside card bottom (Torna Blades are fixed to squad)
            theme::fill_rect(c, sb, gold ? 0x164166D8u : 0x0A1C32C0u, 0x071324CCu, alpha,
                             gold ? theme::kCyan : 0x3D638066u, 5.f * sc, 1.0f * sc);
            char sw_lbl[64];
            if (snap.is_torna) {
                if (bid) std::snprintf(sw_lbl, sizeof(sw_lbl), "[%s] %s", pl.confirm, en ? "Blade Detail" : "查看异刃");
                else std::snprintf(sw_lbl, sizeof(sw_lbl), "%s", en ? "Squad Fixed (2)" : "小队固定 2 异刃");
            } else if (bid) {
                std::snprintf(sw_lbl, sizeof(sw_lbl), "[%s] %s", pl.x, en ? "Swap Blade" : "更换异刃");
            } else {
                std::snprintf(sw_lbl, sizeof(sw_lbl), "[%s/%s] %s", pl.confirm, pl.x, en ? "Engage" : "装备异刃");
            }
            float sw = 0.f, sh = 0.f;
            c.measure_text(12.f * sc, sw_lbl, &sw, &sh);
            c.text(sb.x + (sb.w - sw) * 0.5f, sb.y + (sb.h - sh) * 0.5f, 12.f * sc,
                   theme::with_alpha(gold ? theme::kCyan : theme::kMuted, alpha), sw_lbl);
        }
    } else {
        const Rect2D model_area{L.center_stage.x, L.center_stage.y, L.center_stage.w,
                                (std::max)(140.f * sc, L.linked_driver_card.y - L.center_stage.y - 10.f * sc)};
        detail::draw_studio_subject(c, model_area, data.studio_tex_handle, data.studio_failed, data.blade_id,
                                    data.blade_element, sc, alpha, face, mnu_face, en, true,
                                    blades_ui::detail::resolve_blade_name(db, snap, data.blade_id, en));

        // Linked Driver Card (returns to Driver Overview with preserved context)
        const bool ld_sel = (ctrl.blade_slot() == BladeRingSlot::LinkedDriver);
        const bool ld_gold = ld_sel && content_focus && !ctrl.is_modal();
        if (ld_gold) theme::draw_gold_focus_box(c, L.linked_driver_card, sc, alpha);
        else theme::draw_cyan_context_box(c, L.linked_driver_card, sc, alpha);

        const float psz = L.linked_driver_card.h - 18.f * sc;
        theme::draw_portrait(c, face, mnu_face, data.blade_owner_driver,
                             {L.linked_driver_card.x + 10.f * sc, L.linked_driver_card.y + 9.f * sc, psz, psz},
                             sc, alpha, ld_gold ? theme::kGold : theme::kCyan);
        const float tx = L.linked_driver_card.x + psz + 22.f * sc;
        c.text(tx, L.linked_driver_card.y + 12.f * sc, 12.5f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "LINKED DRIVER · RETURN" : "关联御刃者 · 点击返回");
        const std::string drv_nm = blades_ui::detail::resolve_driver_name(data.blade_owner_driver, en) +
                                   "  ·  0" + std::to_string(data.blade_owner_slot + 1);
        c.text(tx, L.linked_driver_card.y + 34.f * sc, 17.5f * sc,
               theme::with_alpha(ld_gold ? theme::kGoldBright : theme::kWhite, alpha), drv_nm.c_str());
    }

    // -----------------------------------------------------------------------
    // 4. Right Column: Compare Card (when picking/confirming) OR Persistent Stats & Effects
    // -----------------------------------------------------------------------
    if (ctrl.is_modal() && data.compare.valid) {
        detail::draw_compare_right_card(c, L, sc, compact, alpha, ctrl, data, now_sec, en);
        return;
    }

    theme::draw_card(c, L.right_col, sc, alpha, true);
    const float rpad = (compact ? 14.f : 18.f) * sc;
    const float rx = L.right_col.x + rpad;
    const float rw = L.right_col.w - rpad * 2.f;
    float y = L.right_col.y + rpad;

    if (ctrl.mode() == CharacterViewMode::DriverOverview) {
        const std::string dnm = blades_ui::detail::resolve_driver_name(data.driver_id, en);
        c.text(rx, y, 20.f * sc, theme::with_alpha(theme::kWhite, alpha),
               (dnm + (en ? " · Stats & Effects" : " · 角色属性与效果")).c_str());
        y += 36.f * sc;

        // 2x3 Base Stats Grid (compact height to leave generous room for Gear Effects + Driver Affinity Chart)
        const float cw = (rw - 10.f * sc) * 0.5f;
        const float ch = (compact ? 40.f : 44.f) * sc;
        for (int i = 0; i < 6; ++i) {
            const Rect2D st{rx + static_cast<float>(i % 2) * (cw + 10.f * sc),
                            y + static_cast<float>(i / 2) * (ch + 6.f * sc), cw, ch};
            theme::fill_rect(c, st, 0x0B1F37D0u, 0x071426DCu, alpha, 0x3D6A8A66u, 7.f * sc, 1.0f * sc);
            c.text(st.x + 10.f * sc, st.y + 5.f * sc, 12.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   base_stat_label(i, en));
            char vb[24];
            std::snprintf(vb, sizeof(vb), "%u", data.driver_stats[static_cast<size_t>(i)]);
            c.text(st.x + 10.f * sc, st.y + 20.f * sc, 17.f * sc, theme::with_alpha(theme::kWhite, alpha), vb);
        }
        y += (ch + 6.f * sc) * 3.f + 10.f * sc;

        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 9.f * sc;
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "ACTIVE ACCESSORY & POUCH EFFECTS" : "当前饰品与收纳包生效词条");
        y += 20.f * sc;

        int eff_lines = 0;
        for (int i = 0; i < 3; ++i) {
            const auto& eq = data.accessories[static_cast<size_t>(i)];
            if (!eq.item_id) continue;
            const std::string ln = eq.name(en) + (eq.sub(en).empty() ? "" : (" · " + eq.sub(en)));
            const std::string fit = ui::sdf::truncate_text(ln, rw, [&](const std::string& s) {
                return ui::sdf::text_width(c, 13.f * sc, s.c_str());
            });
            c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kWhite, alpha), fit.c_str());
            y += 20.f * sc;
            ++eff_lines;
        }
        for (int i = 0; i < 3; ++i) {
            const auto& eq = data.pouches[static_cast<size_t>(i)];
            if (!eq.unlocked || !eq.item_id) continue;
            const std::string ln = (en ? "Pouch " : "收纳包") + std::to_string(i + 1) + (en ? ": " : "：") +
                                   eq.name(en) + (eq.sub(en).empty() ? "" : (" · " + eq.sub(en)));
            const std::string fit = ui::sdf::truncate_text(ln, rw, [&](const std::string& s) {
                return ui::sdf::text_width(c, 13.f * sc, s.c_str());
            });
            c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kMint, alpha), fit.c_str());
            y += 20.f * sc;
            ++eff_lines;
        }
        if (eff_lines == 0) {
            c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   en ? "No active accessories or pouch items." : "暂无生效的饰品或收纳包词条。");
            y += 20.f * sc;
        }

        // Driver Affinity Chart Growth Entries (Standard + NG+ Hidden Chart)
        y += 6.f * sc;
        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 9.f * sc;
        char aff_hdr[128];
        if (data.driver_hid_total > 0) {
            std::snprintf(aff_hdr, sizeof(aff_hdr),
                          en ? "DRIVER AFFINITY GROWTH  (Std %d/%d · Hidden %d/%d)"
                             : "御刃者牵绊圆环能力增长（表 %d/%d · 里 %d/%d）",
                          data.driver_std_unlocked, data.driver_std_total,
                          data.driver_hid_unlocked, data.driver_hid_total);
        } else {
            std::snprintf(aff_hdr, sizeof(aff_hdr),
                          en ? "DRIVER AFFINITY GROWTH  (%d/%d)"
                             : "御刃者牵绊圆环能力增长（%d/%d）",
                          data.driver_std_unlocked, data.driver_std_total);
        }
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kGold, alpha), aff_hdr);
        y += 22.f * sc;

        const float bottom_limit = L.right_col.y + L.right_col.h - rpad - 24.f * sc;
        const float skill_row_h = (compact ? 32.f : 36.f) * sc;
        const int vis_skills = (std::max)(1, static_cast<int>((bottom_limit - y) / skill_row_h));
        const int total_skills = static_cast<int>(data.driver_affinity_skills.size());
        if (total_skills == 0) {
            c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   en ? "No unlocked Driver Affinity Chart skills yet."
                      : "暂未解锁御刃者牵绊圆环能力条目。");
        } else {
            const int max_top = (std::max)(0, total_skills - vis_skills);
            const int top = std::clamp(ctrl.affinity_scroll(), 0, max_top);
            for (int vi = 0; vi < vis_skills && (top + vi) < total_skills; ++vi) {
                const auto& sk = data.driver_affinity_skills[static_cast<size_t>(top + vi)];
                const float sy = y + static_cast<float>(vi) * skill_row_h;
                const char* ctag = sk.hidden_chart ? (en ? "[H] " : "[里] ") : (en ? "[S] " : "[表] ");
                const std::string line1 = std::string(ctag) + sk.name(en);
                const std::string fit1 = ui::sdf::truncate_text(line1, rw - 10.f * sc, [&](const std::string& s) {
                    return ui::sdf::text_width(c, 13.f * sc, s.c_str());
                });
                c.text(rx, sy, 13.f * sc,
                       theme::with_alpha(sk.hidden_chart ? theme::kGoldBright : theme::kCyan, alpha), fit1.c_str());
                if (!sk.effect(en).empty()) {
                    const std::string fit2 = ui::sdf::truncate_text(sk.effect(en), rw - 10.f * sc, [&](const std::string& s) {
                        return ui::sdf::text_width(c, 12.f * sc, s.c_str());
                    });
                    c.text(rx + 4.f * sc, sy + 15.f * sc, 12.f * sc,
                           theme::with_alpha(theme::kMuted, alpha), fit2.c_str());
                }
            }
            const auto thumb = ui::sdf::compute_scrollbar_thumb(
                y, static_cast<float>(vis_skills) * skill_row_h, vis_skills, total_skills, top, 18.f * sc);
            if (thumb.visible) {
                const float sx = rx + rw - 3.f * sc;
                theme::fill_rect(c, {sx, y, 3.f * sc, static_cast<float>(vis_skills) * skill_row_h},
                                 0x264B6C66u, 0x264B6C66u, alpha);
                theme::fill_rect(c, {sx, thumb.y, 3.f * sc, thumb.h}, theme::kGold, 0xF5C76BFFu, alpha);
            }
        }
    } else {
        // Blade Detail Persistent Right Stats & Affinity Summary
        const std::string bnm = blades_ui::detail::resolve_blade_name(db, snap, data.blade_id, en);
        c.text(rx, y, 20.f * sc, theme::with_alpha(theme::kWhite, alpha),
               (bnm + (en ? " · Blade Specs" : " · 异刃属性与牵绊")).c_str());
        y += 36.f * sc;

        // 3 Weapon Combat Stats (ATK / Crit / Block)
        const float cw = (rw - 16.f * sc) / 3.f;
        const float ch = (compact ? 54.f : 62.f) * sc;
        const char* wlbl[3] = {en ? "Auto-ATK" : "自动攻击", en ? "Crit" : "暴击率", en ? "Block" : "格挡率"};
        char wval[3][24];
        std::snprintf(wval[0], sizeof(wval[0]), "%u", data.wpn_atk);
        std::snprintf(wval[1], sizeof(wval[1]), "%u%%", data.wpn_crit);
        std::snprintf(wval[2], sizeof(wval[2]), "%u%%", data.wpn_block);
        for (int i = 0; i < 3; ++i) {
            const Rect2D st{rx + static_cast<float>(i) * (cw + 8.f * sc), y, cw, ch};
            theme::fill_rect(c, st, 0x0B1F37D0u, 0x071426DCu, alpha, 0x3D6A8A66u, 8.f * sc, 1.0f * sc);
            c.text(st.x + 10.f * sc, st.y + 8.f * sc, 12.f * sc, theme::with_alpha(theme::kMuted, alpha), wlbl[i]);
            c.text(st.x + 10.f * sc, st.y + 27.f * sc, 19.f * sc,
                   theme::with_alpha(i == 0 ? theme::kGoldBright : theme::kWhite, alpha), wval[i]);
        }
        y += ch + 16.f * sc;

        // Field Skills pills
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kCyan, alpha), en ? "FIELD SKILLS" : "场景技能");
        y += 22.f * sc;
        const auto& fs_list = en ? data.blade_field_skills_en : data.blade_field_skills_zh;
        float px = rx;
        for (const auto& ftxt : fs_list) {
            float fw = 0.f, fh = 0.f;
            c.measure_text(13.f * sc, ftxt.c_str(), &fw, &fh);
            const float pw = fw + 18.f * sc;
            if (px + pw > rx + rw && px > rx) {
                px = rx;
                y += 30.f * sc;
            }
            const Rect2D pr{px, y, (std::min)(pw, rw), 25.f * sc};
            theme::fill_rect(c, pr, 0x103152D8u, 0x0A2038E0u, alpha, theme::kCyanSoft, 6.f * sc, 1.f * sc);
            c.text(pr.x + 9.f * sc, pr.y + (pr.h - fh) * 0.5f, 13.f * sc, theme::with_alpha(theme::kCyan, alpha),
                   ftxt.c_str());
            px += pr.w + 8.f * sc;
        }
        if (fs_list.empty()) {
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha), en ? "None recorded" : "暂无记录");
        }
        y += 36.f * sc;

        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 12.f * sc;
        c.text(rx, y, 13.f * sc, theme::with_alpha(theme::kCyan, alpha),
               en ? "ACTIVE AUX CORE EFFECTS" : "当前辅助核心效果");
        y += 24.f * sc;
        for (int i = 0; i < 3; ++i) {
            const auto& eq = data.aux_cores[static_cast<size_t>(i)];
            if (!eq.item_id) continue;
            const std::string ln = eq.name(en) + (eq.sub(en).empty() ? "" : ("  ·  " + eq.sub(en)));
            const std::string fit = ui::sdf::truncate_text(ln, rw, [&](const std::string& s) {
                return ui::sdf::text_width(c, 13.5f * sc, s.c_str());
            });
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kWhite, alpha), fit.c_str());
            y += 24.f * sc;
        }
    }

    // Status notice footer if present
    const std::string& notice = en ? ctrl.status_notice_en() : ctrl.status_notice_zh();
    if (!notice.empty()) {
        c.text(rx, L.right_col.y + L.right_col.h - rpad - 18.f * sc, 13.5f * sc,
               theme::with_alpha(ctrl.status_is_error() ? theme::kAmber : theme::kMint, alpha), notice.c_str());
    }
}

}  // namespace xc2::alvis::character_ui
