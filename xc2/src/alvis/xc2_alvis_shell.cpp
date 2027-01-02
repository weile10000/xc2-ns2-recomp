// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 common framework module (P5-2B).
// Provides the Fusion V1 left-rail shell, Return-to-F2 navigation, bilingual ZH/EN UI,
// single-gold-focus gamepad & mouse routing, preserved per-page rows/filters, stale
// confirmation expiry, and a live read-only Party page. Existing P1-P4 modules remain intact.
#include "alvis/xc2_alvis_shell.h"
#include "alvis/xc2_alvis_theme.h"
#include "saves/xc2_save_slots.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>

namespace xc2::alvis {
namespace {

using Rect = nxrt::gfx::RectF;
using Canvas = nxrt::gfx::CanvasBuildCtx;

struct ShellModuleState {
    std::mutex mu;
    bool registered = false;
    shell::ShellController ctrl{};
    shell::PartyViewModel party_vm{};
    uint64_t last_progress_rev = UINT64_MAX;
    double last_now_sec = 0.0;
    theme::BackdropCache backdrop{};
};

ShellModuleState& mod() {
    static ShellModuleState s;
    return s;
}

shell::Rect2D to_r2(const Rect& r) { return {r.x, r.y, r.w, r.h}; }

void refresh_party_locked(ShellModuleState& s, bool force = false) {
    const uint64_t rev = saves::codex_progress_rev();
    if (!force && rev == s.last_progress_rev) return;
    s.last_progress_rev = rev;
    s.party_vm = shell::build_party_view_model(saves::codex_progress_snapshot());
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

void draw_party_readonly(const Canvas& c, const shell::ShellLayout& L, const shell::PartyPanelGeometry& G,
                         float sc, float alpha, const shell::ShellController& ctrl,
                         const shell::PartyViewModel& vm, bool english,
                         const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face) {
    const auto& pm = ctrl.page_memory(shell::Section::Party);
    const auto filter = static_cast<shell::PartyFilter>(std::clamp(pm.filter, 0, shell::kPartyFilterCount - 1));
    const auto visible_ids = vm.filtered_indices(filter);
    const int total = static_cast<int>(visible_ids.size());
    const int selected = total > 0 ? std::clamp(pm.selected, 0, total - 1) : -1;
    const int scroll_top = total > 0
                               ? ui::logic::adjust_scroll_offset(selected, pm.scroll_top, G.list.visible_rows, total)
                               : 0;

    // Left Card: Roster list (filter pills + borderless high-density rows).
    theme::draw_card(c, G.left_card, sc, alpha, true);
    const float pad = (L.compact ? 14.f : 20.f) * sc;
    const char* roster_hdr = english ? "/ Party Roster" : "/ 当前编成";
    c.text(G.left_card.x + pad, G.left_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc, theme::with_alpha(theme::kWhite, alpha), roster_hdr);

    char count_buf[96];
    std::snprintf(count_buf, sizeof(count_buf), english ? "Active %d  ·  Reserve %d" : "出战 %d  ·  待命 %d",
                  vm.active_count(), vm.reserve_count());
    float cw = 0.f, ch = 0.f;
    c.measure_text(14.f * sc, count_buf, &cw, &ch);
    c.text(G.left_card.x + G.left_card.w - pad - cw, G.left_card.y + (L.compact ? 19.f : 24.f) * sc,
           14.f * sc, theme::with_alpha(theme::kCyan, alpha), count_buf);

    for (int f = 0; f < shell::kPartyFilterCount; ++f) {
        const auto pr = shell::compute_filter_pill(G.filter_bar, f, shell::kPartyFilterCount, sc);
        const bool active_f = (f == static_cast<int>(filter));
        theme::draw_pill(c, pr, sc, alpha, shell::party_filter_label(static_cast<shell::PartyFilter>(f), english),
                         active_f, false);
    }

    if (total == 0) {
        const char* empty_msg =
            !vm.valid
                ? (english ? "No active save snapshot yet. Enter the game field or load a save to inspect your party."
                           : "尚未读取到存档快照。进入游戏场景或读档后将实时显示当前队伍。")
                : (english ? "No party members match the current filter." : "当前筛选条件下没有队伍成员。");
        const auto wrapped = ui::sdf::wrap_two_lines_measured(
            empty_msg, G.list.viewport.w - 16.f * sc, english,
            [&](const std::string& s) { return ui::sdf::text_width(c, 16.f * sc, s.c_str()); });
        c.text(G.list.viewport.x + 8.f * sc, G.list.viewport.y + 24.f * sc, 16.f * sc,
               theme::with_alpha(theme::kMuted, alpha), wrapped.first.c_str());
        if (!wrapped.second.empty()) {
            c.text(G.list.viewport.x + 8.f * sc, G.list.viewport.y + 48.f * sc, 16.f * sc,
                   theme::with_alpha(theme::kMuted, alpha), wrapped.second.c_str());
        }
    } else {
        for (int vis = 0; vis < G.list.visible_rows; ++vis) {
            const int list_idx = scroll_top + vis;
            if (list_idx >= total) break;
            const auto& row = vm.rows[static_cast<size_t>(visible_ids[static_cast<size_t>(list_idx)])];
            const auto rr = G.list.row_rect(vis);
            const bool is_sel = (list_idx == selected);
            const bool is_gold_focus = is_sel && ctrl.focus_zone() == shell::FocusZone::Content;

            if (is_gold_focus) {
                theme::draw_gold_focus_box(c, rr, sc, alpha);
            } else if (is_sel) {
                theme::draw_cyan_context_box(c, rr, sc, alpha);
            } else if (vis + 1 < G.list.visible_rows && list_idx + 1 < total) {
                theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + G.list.row_gap * 0.5f, rr.w - 16.f * sc, 1.f * sc,
                             theme::kHairline, alpha);
            }

            const float port_sz = rr.h - 14.f * sc;
            const shell::Rect2D pr{rr.x + 12.f * sc, rr.y + 7.f * sc, port_sz, port_sz};
            theme::draw_portrait(c, face, mnu_face, row.driver_id, pr, sc, alpha,
                                 is_gold_focus ? theme::kGold : row.active ? theme::kCyanSoft : 0x4C6D8877u);

            const float tx = pr.x + pr.w + 14.f * sc;
            char slot_str[16];
            std::snprintf(slot_str, sizeof(slot_str), "%02d", row.roster_slot + 1);
            c.text(tx, rr.y + 11.f * sc, 15.f * sc,
                   theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kCyan, alpha), slot_str);

            const float name_x = tx + 32.f * sc;
            const std::string& dname = row.display_name(english);
            c.text(name_x, rr.y + 8.f * sc, (L.compact ? 18.f : 21.f) * sc,
                   theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kWhite, alpha), dname.c_str());

            // Role / Leader badge right of name.
            float nw = 0.f, nh = 0.f;
            c.measure_text((L.compact ? 18.f : 21.f) * sc, dname.c_str(), &nw, &nh);
            const char* role_tag = row.leader   ? (english ? "LEADER" : "队长")
                                   : row.active ? (english ? "ACTIVE" : "出战")
                                                : (english ? "RESERVE" : "待命");
            const shell::Rect2D badge_r{name_x + nw + 10.f * sc, rr.y + 10.f * sc, 64.f * sc, 22.f * sc};
            theme::fill_rect(c, badge_r, row.leader ? 0x165278E0u : 0x0E233BD0u,
                             row.leader ? 0x0E3A58E8u : 0x09182BD8u, alpha,
                             row.leader ? theme::kCyan : 0x4E83A666u, 4.f * sc, 1.0f * sc);
            float bw = 0.f, bh = 0.f;
            c.measure_text(12.f * sc, role_tag, &bw, &bh);
            c.text(badge_r.x + (badge_r.w - bw) * 0.5f, badge_r.y + (badge_r.h - bh) * 0.5f, 12.f * sc,
                   theme::with_alpha(row.leader ? theme::kCyan : theme::kMuted, alpha), role_tag);

            // Second line: compact Blade summary.
            std::string blades_line;
            for (size_t b = 0; b < 3; ++b) {
                if (!row.blades[b]) continue;
                if (!blades_line.empty()) blades_line += "  ·  ";
                blades_line += row.blade_name(b, english);
            }
            if (blades_line.empty()) blades_line = english ? "No engaged Blades" : "暂无同调异刃";
            const float max_sub_w = (std::max)(80.f * sc, rr.x + rr.w - tx - 92.f * sc);
            blades_line = ui::sdf::truncate_text(std::move(blades_line), max_sub_w, [&](const std::string& s) {
                return ui::sdf::text_width(c, 13.5f * sc, s.c_str());
            });
            c.text(tx, rr.y + rr.h - 27.f * sc, 13.5f * sc, theme::with_alpha(theme::kMuted, alpha),
                   blades_line.c_str());

            // Right-aligned Level.
            if (row.level > 0) {
                char lv_buf[24];
                std::snprintf(lv_buf, sizeof(lv_buf), "Lv.%u", static_cast<unsigned>(row.level));
                float lw = 0.f, lh = 0.f;
                c.measure_text(15.f * sc, lv_buf, &lw, &lh);
                c.text(rr.x + rr.w - 16.f * sc - lw, rr.y + (rr.h - lh) * 0.5f, 15.f * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kWhite, alpha), lv_buf);
            }
        }

        // Scrollbar thumb when list exceeds visible rows.
        const auto thumb = ui::sdf::compute_scrollbar_thumb(
            G.list.viewport.y, G.list.viewport.h, G.list.visible_rows, total, scroll_top, 24.f * sc);
        if (thumb.visible) {
            const float sx = G.list.viewport.x + G.list.viewport.w + 4.f * sc;
            theme::fill_rect(c, {sx, G.list.viewport.y, 4.f * sc, G.list.viewport.h}, 0x264B6C66u, 0x264B6C66u, alpha);
            theme::fill_rect(c, {sx, thumb.y, 4.f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
        }
    }

    // Right Card: Selected Driver read-only overview + engaged Blade slots.
    theme::draw_card(c, G.right_card, sc, alpha, true);
    const char* detail_hdr = english ? "/ Member Details · Read-Only" : "/ 成员详情 · 只读预览";
    c.text(G.right_card.x + pad, G.right_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc, theme::with_alpha(theme::kWhite, alpha), detail_hdr);

    if (selected < 0 || selected >= total) {
        c.text(G.right_card.x + pad, G.right_card.y + 68.f * sc, 15.5f * sc,
               theme::with_alpha(theme::kMuted, alpha),
               english ? "Select a party member on the left to inspect engaged Blades and status."
                       : "在左侧选择一名队员以查看同调异刃与编成状态。");
        return;
    }

    const auto& sel = vm.rows[static_cast<size_t>(visible_ids[static_cast<size_t>(selected)])];
    const float hero_y = G.right_card.y + (L.compact ? 54.f : 64.f) * sc;
    const float hero_sz = (L.compact ? 84.f : 104.f) * sc;
    const shell::Rect2D hero_pr{G.right_card.x + pad, hero_y, hero_sz, hero_sz};
    theme::draw_portrait(c, face, mnu_face, sel.driver_id, hero_pr, sc, alpha, theme::kCyan);

    const float info_x = hero_pr.x + hero_pr.w + 18.f * sc;
    c.text(info_x, hero_y + 4.f * sc, (L.compact ? 24.f : 28.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), sel.display_name(english).c_str());

    char meta_buf[128];
    if (sel.level > 0) {
        std::snprintf(meta_buf, sizeof(meta_buf),
                      english ? "Slot %02d  ·  %s  ·  Lv.%u" : "槽位 %02d  ·  %s  ·  Lv.%u",
                      sel.roster_slot + 1,
                      sel.leader ? (english ? "Leader" : "队长")
                                 : (sel.active ? (english ? "Active" : "出战") : (english ? "Reserve" : "待命")),
                      static_cast<unsigned>(sel.level));
    } else {
        std::snprintf(meta_buf, sizeof(meta_buf), english ? "Slot %02d  ·  %s" : "槽位 %02d  ·  %s",
                      sel.roster_slot + 1,
                      sel.leader ? (english ? "Leader" : "队长")
                                 : (sel.active ? (english ? "Active" : "出战") : (english ? "Reserve" : "待命")));
    }
    c.text(info_x, hero_y + (L.compact ? 38.f : 44.f) * sc, 15.f * sc,
           theme::with_alpha(theme::kCyan, alpha), meta_buf);

    std::string state_line;
    if (vm.is_torna) {
        state_line = english ? "Torna · Read-only view" : "黄金之国伊拉 · 只读视图";
    } else if (!vm.in_game) {
        state_line = english ? "Title Save Preview · Read-only" : "标题画面存档预览 · 只读";
    } else {
        char ch_buf[64];
        std::snprintf(ch_buf, sizeof(ch_buf),
                      english ? "Chapter %u%s · Live Read-Only" : "第 %u 章%s · 实时只读",
                      vm.chapter, vm.ng_plus ? (english ? " (NG+)" : "（二周目）") : "");
        state_line = ch_buf;
    }
    c.text(info_x, hero_y + (L.compact ? 62.f : 72.f) * sc, 14.f * sc,
           theme::with_alpha(theme::kMuted, alpha), state_line.c_str());

    const float div_y = hero_y + hero_sz + (L.compact ? 14.f : 20.f) * sc;
    theme::hline(c, G.right_card.x + pad, div_y, G.right_card.w - pad * 2.f, 1.2f * sc, theme::kHairline, alpha);

    c.text(G.right_card.x + pad, div_y + (L.compact ? 10.f : 14.f) * sc, 16.f * sc,
           theme::with_alpha(theme::kCyan, alpha), english ? "/ Engaged Blades" : "/ 同调异刃槽位");

    const float slot_top = div_y + (L.compact ? 38.f : 46.f) * sc;
    const float slot_h = (L.compact ? 58.f : 68.f) * sc;
    const float slot_gap = (L.compact ? 8.f : 10.f) * sc;
    for (int b = 0; b < 3; ++b) {
        const shell::Rect2D sr{G.right_card.x + pad, slot_top + static_cast<float>(b) * (slot_h + slot_gap),
                               G.right_card.w - pad * 2.f, slot_h};
        const uint16_t bid = sel.blades[static_cast<size_t>(b)];
        const bool is_lead = bid && (bid == sel.lead_blade_id || (sel.lead_blade_id == 0 && b == 0));
        const bool locked = !bid && (b >= static_cast<int>(vm.unlocked_blade_slots));

        if (is_lead) {
            theme::draw_cyan_context_box(c, sr, sc, alpha);
        } else {
            theme::fill_rect(c, sr, 0x0C2038C8u, 0x081628D4u, alpha,
                             locked ? 0x3D556B66u : 0x4B82A666u, 8.f * sc, 1.1f * sc);
        }

        const float bp_sz = sr.h - 14.f * sc;
        const shell::Rect2D bpr{sr.x + 10.f * sc, sr.y + 7.f * sc, bp_sz, bp_sz};
        if (bid) {
            theme::draw_portrait(c, face, mnu_face, bid, bpr, sc, alpha, is_lead ? theme::kCyan : 0x4B82A688u);
        } else {
            theme::fill_rect(c, bpr, 0x09192CD0u, 0x06111FD8u, alpha, 0x41648066u, 6.f * sc, 1.0f * sc);
            const char* sym = locked ? "X" : "-";
            float sw = 0.f, sh = 0.f;
            c.measure_text(16.f * sc, sym, &sw, &sh);
            c.text(bpr.x + (bpr.w - sw) * 0.5f, bpr.y + (bpr.h - sh) * 0.5f, 16.f * sc,
                   theme::with_alpha(theme::kDim, alpha), sym);
        }

        const float btx = bpr.x + bpr.w + 14.f * sc;
        char idx_lbl[16];
        std::snprintf(idx_lbl, sizeof(idx_lbl), "0%d", b + 1);
        c.text(btx, sr.y + 12.f * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), idx_lbl);

        const std::string title =
            bid      ? sel.blade_name(static_cast<size_t>(b), english)
            : locked ? std::string(english ? "Locked Slot" : "未解锁槽位")
                     : std::string(english ? "Empty Slot" : "空位");
        c.text(btx + 30.f * sc, sr.y + 10.f * sc, (L.compact ? 17.f : 19.f) * sc,
               theme::with_alpha(bid ? theme::kWhite : theme::kDim, alpha), title.c_str());

        const char* sub =
            is_lead  ? (english ? "Lead Blade · Active" : "首发异刃 · 当前生效")
            : bid    ? (english ? "Engaged · Read-Only" : "已同调 · 只读预览")
            : locked ? (english ? "Unlocks with story progression" : "随剧情进度解锁")
                     : (english ? "Available for Blade engagement in P5-3B" : "将在 P5-3B 接入异刃配置");
        c.text(btx, sr.y + sr.h - 24.f * sc, 13.f * sc,
               theme::with_alpha(is_lead ? theme::kCyan : theme::kMuted, alpha), sub);
    }

    // Bottom status note inside right card (honest P5-2B scope).
    const char* note =
        sel.restricted
            ? (english ? "Story/restricted slot state detected · Write actions remain gated."
                       : "检测到剧情限制槽位 · 后续编辑将保留全部原生权限门控。")
            : (english ? "P5-2B common shell (read-only). Swap preview & native commits migrate in P5-3A."
                       : "P5-2B 公共框架（只读队伍视图）。换位对比与原生提交将在 P5-3A 迁移。");
    c.text(G.right_card.x + pad, G.right_card.y + G.right_card.h - (L.compact ? 30.f : 36.f) * sc, 13.f * sc,
           theme::with_alpha(theme::kDim, alpha), note);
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
                      const shell::ShellController& ctrl, const shell::PartyViewModel& party_vm, bool english) {
    const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : c.scale;
    const shell::Rect2D safe = to_r2(safe_rect);
    const shell::ShellLayout L = shell::compute_shell_layout(safe, sc);
    const shell::PartyPanelGeometry G = shell::compute_party_geometry(L, sc);

    // 1. Full-bleed twilight sky + native cloud sea backdrop.
    mod().backdrop.draw(c, safe, alpha);

    // 2. Left fixed navigation rail (Fusion V1 dark navy glass + thin right divider).
    theme::fill_rect(c, L.left_rail, theme::kRailTop, theme::kRailBot, alpha);
    theme::hline(c, L.left_rail.x + L.left_rail.w - 1.5f * sc, L.left_rail.y, 1.5f * sc, L.left_rail.h,
                 0x5CE8FF66u, alpha);

    // Brand block: geometric ALVIS emblem + wordmark.
    const float emb_cx = L.brand_box.x + 42.f * sc;
    const float emb_cy = L.brand_box.y + L.brand_box.h * 0.50f;
    theme::draw_alvis_emblem(c, emb_cx, emb_cy, (L.compact ? 17.f : 20.f) * sc, alpha);
    c.text(emb_cx + 28.f * sc, emb_cy - (L.compact ? 12.f : 14.f) * sc, (L.compact ? 22.f : 26.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), "ALVIS");

    // 6 Left-Rail section items.
    for (int i = 0; i < shell::kSectionCount; ++i) {
        const auto sec = static_cast<shell::Section>(i);
        const auto& meta = shell::section_meta(sec);
        const auto& r = L.nav_items[static_cast<size_t>(i)];
        const bool is_active = (ctrl.active_section() == sec);
        const bool is_gold = ctrl.is_rail_focused(i);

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

    // Language toggle + Return to F2 button at bottom of left rail.
    theme::draw_pill(c, L.lang_btn, sc, alpha, english ? "中文 / EN [G]" : "中文 / EN [G]", false, false);
    const bool ret_gold = ctrl.is_rail_focused(shell::kRailReturnF2Index);
    theme::draw_pill(c, L.return_f2_btn, sc, alpha, english ? "< F2 Hub" : "< 返回 F2", false, ret_gold);

    // 3. Top Header Bar (no outer F2 chrome — single clean Alvis header).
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
    const char* sub = ctrl.active_section() == shell::Section::Party
                          ? (english ? "/ Read-Only Roster" : "/ 当前编成只读预览")
                          : (english ? "/ Framework Preview" : "/ 框架就绪");
    c.text(hdr_x + tw + 16.f * sc, L.header.y + (L.compact ? 26.f : 32.f) * sc, (L.compact ? 16.f : 18.f) * sc,
           theme::with_alpha(theme::kMuted, alpha), sub);

    const char* badge = english ? "P5-2B · FULL-BLEED" : "P5-2B · 全幅框架";
    float bw = 0.f, bh = 0.f;
    c.measure_text(13.5f * sc, badge, &bw, &bh);
    const shell::Rect2D hdr_pill{L.workspace.x + L.workspace.w - bw - 26.f * sc,
                                 L.header.y + (L.compact ? 24.f : 28.f) * sc, bw + 26.f * sc, 28.f * sc};
    theme::fill_rect(c, hdr_pill, 0x0C233ED0u, 0x07152AD8u, alpha, theme::kCyanSoft, 6.f * sc, 1.1f * sc);
    c.text(hdr_pill.x + 13.f * sc, hdr_pill.y + (hdr_pill.h - bh) * 0.5f, 13.5f * sc,
           theme::with_alpha(theme::kCyan, alpha), badge);

    // 4. Main Workspace Content.
    const ui::WilayAtlas* face = ui::acquire_wilay("/menu/image/face.wilay");
    const ui::WilayAtlas* mnu_face = ui::acquire_wilay("/menu/image/mnu_face.wilay");
    if (ctrl.active_section() == shell::Section::Party) {
        draw_party_readonly(c, L, G, sc, alpha, ctrl, party_vm, english, face, mnu_face);
    } else {
        draw_migration_bridge(c, L, G, sc, alpha, ctrl, english);
    }

    // 5. Fixed Bottom Action Bar (never scrolled away; adapts to current focus zone).
    theme::fill_rect(c, L.footer, theme::kFooterTop, theme::kFooterBot, alpha);
    theme::hline(c, L.footer.x, L.footer.y, L.footer.w, 1.5f * sc, 0x5CE8FF66u, alpha);

    const float fy = L.footer.y + L.footer.h * 0.5f;
    const char* left_status =
        ctrl.focus_zone() == shell::FocusZone::LeftRail
            ? (english ? "Focus: Navigation Rail" : "焦点：左侧导航栏")
            : (english ? "Read-Only Preview · State Preserved" : "只读预览 · 切页保留行与筛选");
    float lsh = 0.f, lsw = 0.f;
    c.measure_text(14.f * sc, left_status, &lsw, &lsh);
    c.text(L.workspace.x, fy - lsh * 0.5f, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), left_status);

    float rx = L.workspace.x + L.workspace.w - (L.compact ? 470.f : 560.f) * sc;
    if (ctrl.focus_zone() == shell::FocusZone::LeftRail) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Enter / F2" : "进入 / 返回F2", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "→", english ? "Content" : "进入内容", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back to F2" : "返回 F2", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Filter" : "切换筛选", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "←", english ? "Nav Rail" : "切回导航", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back" : "返回", theme::kMuted);
    } else {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Open Module" : "打开现有模块", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "←", english ? "Nav Rail" : "切回导航", theme::kCyan);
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
    d.subtitle = "全幅融合界面 · 公共框架（P5-2B）";
    d.subtitle_en = "Full-bleed Alvis workspace (P5-2B)";
    d.order = 25;
    d.full_bleed = true;
    d.on_open = [] {
        auto& st = mod();
        std::lock_guard<std::mutex> lock(st.mu);
        st.ctrl.clear_confirmation();
        refresh_party_locked(st, true);
    };
    d.on_close = [] {
        auto& st = mod();
        std::lock_guard<std::mutex> lock(st.mu);
        st.ctrl.on_close();
    };
    d.on_tick = [](float dt, bool hub_open) {
        auto& st = mod();
        std::lock_guard<std::mutex> lock(st.mu);
        st.last_now_sec += static_cast<double>(std::clamp(dt, 0.f, 0.1f));
        st.ctrl.tick_expiry(st.last_now_sec);
        if (hub_open) {
            refresh_party_locked(st, false);
        }
    };
    d.on_input = [](const ui::HubInputEvent& e, const Rect& safe_rect, float scale) -> bool {
        shell::ShellCommand cmd{};
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, false);
            const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : scale;
            const shell::ShellLayout L = shell::compute_shell_layout(to_r2(safe_rect), sc);
            const shell::PartyPanelGeometry G = shell::compute_party_geometry(L, sc);
            const auto filter = static_cast<shell::PartyFilter>(
                std::clamp(st.ctrl.page_memory(shell::Section::Party).filter, 0, shell::kPartyFilterCount - 1));
            const int total_rows =
                st.ctrl.active_section() == shell::Section::Party
                    ? static_cast<int>(st.party_vm.filtered_indices(filter).size())
                    : 0;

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

            cmd = st.ctrl.handle_input(in, L, G, sc, total_rows, shell::kPartyFilterCount);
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
        draw_shell_frame(c, safe_rect, alpha, st.ctrl, st.party_vm, ui::hub_english());
    };
    ui::register_hub_module(std::move(d));
}

void shutdown_shell() {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    s.ctrl.on_close();
    s.backdrop.release();
}

}  // namespace xc2::alvis
