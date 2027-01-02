// SPDX-License-Identifier: GPL-3.0-or-later
// Fusion V1 Party Management renderer for P5-3A (Browse, SelectTarget, Before->After Review & Impact, Pending/Result).
// Strictly read-only during on_draw.
#pragma once

#include "alvis/xc2_alvis_party_logic.h"
#include "alvis/xc2_alvis_theme.h"
#include "ui/xc2_sdf_widgets.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace xc2::alvis::party_ui {

namespace detail {

inline const shell::PartyMemberRow* find_row_by_driver(const shell::PartyViewModel& vm, uint16_t did) {
    for (const auto& r : vm.rows) {
        if (r.driver_id == did) return &r;
    }
    return nullptr;
}

inline std::string driver_label(const shell::PartyViewModel& vm, uint16_t did, bool english) {
    if (!did) return "—";
    if (const auto* r = find_row_by_driver(vm, did)) return r->display_name(english);
    if (const char* fb = shell::driver_name_fallback(did, english)) return fb;
    return (english ? "Driver #" : "御刃者 #") + std::to_string(did);
}

inline void draw_metric_tile(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& r, float sc, float alpha,
                             const char* label, unsigned before, unsigned after, unsigned total, bool has_data) {
    theme::fill_rect(c, r, 0x0C213AD4u, 0x071527E0u, alpha, 0x457FA666u, 8.f * sc, 1.1f * sc);
    c.text(r.x + 12.f * sc, r.y + 8.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha), label);
    char val[64];
    if (!has_data) {
        std::snprintf(val, sizeof(val), "-- / %u", total);
    } else {
        std::snprintf(val, sizeof(val), "%u -> %u", before, after);
    }
    const theme::Color col = !has_data      ? theme::kDim
                             : after > before ? theme::kMint
                             : after < before ? theme::kCoral
                                              : theme::kWhite;
    c.text(r.x + 12.f * sc, r.y + 30.f * sc, 21.f * sc, theme::with_alpha(col, alpha), val);
    if (has_data && total > 0) {
        char cap[32];
        std::snprintf(cap, sizeof(cap), "/ %u", total);
        float vw = 0.f, vh = 0.f;
        c.measure_text(21.f * sc, val, &vw, &vh);
        c.text(r.x + 18.f * sc + vw, r.y + 36.f * sc, 13.5f * sc, theme::with_alpha(theme::kDim, alpha), cap);
    }
}

inline void draw_swap_review(const nxrt::gfx::CanvasBuildCtx& c, const shell::ShellLayout& L,
                             const shell::PartyPanelGeometry& G, float sc, float alpha,
                             const shell::PartyViewModel& vm, const PartySwapController& swap,
                             const PartyImpactSummary& impact, double now_sec, bool english,
                             const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face) {
    const auto& plan = *swap.staged_plan();
    const auto& before = plan.before.members;
    const auto after = plan.target();
    const float pad = (L.compact ? 14.f : 20.f) * sc;

    // Left Card: Before -> After fixed-slot table (Fusion V1 01-Party / P5-2A style).
    theme::draw_card(c, G.left_card, sc, alpha, true);
    c.text(G.left_card.x + pad, G.left_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc, theme::with_alpha(theme::kWhite, alpha),
           english ? "/ Formation Swap Preview" : "/ 换位前后对照");

    const float col_before_x = G.left_card.x + pad + 62.f * sc;
    const float col_after_x = G.left_card.x + G.left_card.w * 0.54f;
    const float hdr_y = G.left_card.y + (L.compact ? 48.f : 56.f) * sc;
    c.text(col_before_x, hdr_y, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "Current" : "当前编成");
    c.text(col_after_x, hdr_y, 14.f * sc, theme::with_alpha(theme::kGold, alpha),
           english ? "After Swap" : "换位后");
    theme::hline(c, G.left_card.x + pad, hdr_y + 24.f * sc, G.left_card.w - pad * 2.f, 1.f * sc, theme::kHairline, alpha);

    int last = 2;
    for (int i = 3; i < static_cast<int>(before.size()); ++i) {
        if (before[static_cast<size_t>(i)] || after[static_cast<size_t>(i)]) last = i;
    }
    const int count = (std::min)(last + 1, 8);
    const float table_top = hdr_y + 34.f * sc;
    const float avail_h = (std::max)(200.f * sc, G.left_card.y + G.left_card.h - table_top - pad);
    const float row_h = (std::min)((L.compact ? 64.f : 78.f) * sc, (avail_h - 18.f * sc) / static_cast<float>((std::max)(count, 5)));
    const float row_gap = 6.f * sc;

    float y = table_top;
    for (int i = 0; i < count; ++i) {
        if (i == 3) {
            theme::hline(c, G.left_card.x + pad, y + 2.f * sc, G.left_card.w - pad * 2.f, 1.f * sc, theme::kHairline, alpha);
            y += 10.f * sc;
        }
        const uint16_t b_id = before[static_cast<size_t>(i)];
        const uint16_t a_id = after[static_cast<size_t>(i)];
        const bool changed = (b_id != a_id) ||
                             (static_cast<unsigned>(i) == plan.from || static_cast<unsigned>(i) == plan.to);

        const Rect2D rr{G.left_card.x + pad + 52.f * sc, y, G.left_card.w - pad * 2.f - 52.f * sc, row_h};
        if (i == 0 || i == 3) {
            c.text(G.left_card.x + pad, y + row_h * 0.34f, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha),
                   i == 0 ? (english ? "Active" : "出战") : (english ? "Reserve" : "待命"));
        }
        if (changed) {
            theme::fill_rect(c, rr, 0x5E4622D8u, 0x1A283AE4u, alpha, theme::kGold, 8.f * sc, 1.5f * sc, 4.f * sc, 0xF5C76B44u);
        } else {
            theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + row_gap * 0.5f, rr.w - 16.f * sc, 1.f * sc, theme::kHairline, alpha);
        }

        const float psz = row_h - 14.f * sc;
        auto draw_side = [&](float sx, uint16_t did, bool is_after) {
            const Rect2D pr{sx, rr.y + 7.f * sc, psz, psz};
            if (did != 0u) {
                theme::draw_portrait(c, face, mnu_face, did, pr, sc, alpha,
                                     changed ? (is_after ? theme::kGold : theme::kCyanSoft) : 0x4C6D8866u);
            } else {
                theme::fill_rect(c, pr, 0x09192CD0u, 0x06111FD8u, alpha,
                                 changed ? (is_after ? theme::kGold : theme::kCyanSoft) : 0x3D556B66u, 6.f * sc, 1.1f * sc);
                const char* sym = "-";
                float sw = 0.f, sh = 0.f;
                c.measure_text(16.f * sc, sym, &sw, &sh);
                c.text(pr.x + (pr.w - sw) * 0.5f, pr.y + (pr.h - sh) * 0.5f, 16.f * sc,
                       theme::with_alpha(theme::kDim, alpha), sym);
            }
            char num[8];
            std::snprintf(num, sizeof(num), "%02d", i + 1);
            const float tx = pr.x + pr.w + 10.f * sc;
            c.text(tx, rr.y + (i == 0 ? 10.f : 20.f) * sc, 14.f * sc,
                   theme::with_alpha(changed ? theme::kGoldBright : theme::kCyan, alpha), num);
            const std::string lbl = did ? driver_label(vm, did, english)
                                        : std::string(english ? "Empty" : "空位");
            c.text(tx + 26.f * sc, rr.y + (i == 0 ? 8.f : 18.f) * sc, (L.compact ? 16.5f : 19.f) * sc,
                   theme::with_alpha(!did ? theme::kDim : changed ? theme::kGoldBright : theme::kWhite, alpha),
                   lbl.c_str());
            if (i == 0 && did) {
                c.text(tx + 26.f * sc, rr.y + rr.h - 24.f * sc, 13.f * sc,
                       theme::with_alpha(is_after && changed ? theme::kMint : theme::kCyan, alpha),
                       english ? "Leader" : "队长");
            }
        };

        draw_side(rr.x + 10.f * sc, b_id, false);
        c.text(col_after_x - 36.f * sc, rr.y + row_h * 0.32f, 20.f * sc,
               theme::with_alpha(changed ? theme::kGoldBright : theme::kDim, alpha), "->");
        draw_side(col_after_x, a_id, true);

        y += row_h + row_gap;
    }

    // Right Card: Swap / Join / Reserve Pair Banner + Impact Summary + Countdown + Pinned Confirm/Cancel.
    theme::draw_card(c, G.right_card, sc, alpha, true);
    const uint16_t id_a = before[plan.from];
    const uint16_t id_b = before[plan.to];
    const bool is_join = (id_b == 0u && plan.from >= 3u && plan.to < 3u);
    const bool is_leave = (id_b == 0u && plan.from < 3u && plan.to >= 3u);
    const char* hdr_txt = is_join  ? (english ? "/ Join Active Party · Unapplied" : "/ 加入出战队列 · 未应用")
                        : is_leave ? (english ? "/ Move to Reserve · Unapplied" : "/ 转为待命 · 未应用")
                                   : (english ? "/ Swap Impact · Unapplied" : "/ 换位影响 · 未应用");
    c.text(G.right_card.x + pad, G.right_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc, theme::with_alpha(theme::kGoldBright, alpha), hdr_txt);

    const float pair_y = G.right_card.y + (L.compact ? 50.f : 60.f) * sc;
    const float pair_sz = (L.compact ? 64.f : 78.f) * sc;
    const Rect2D pa{G.right_card.x + pad, pair_y, pair_sz, pair_sz};
    const Rect2D pb{G.right_card.x + G.right_card.w - pad - pair_sz, pair_y, pair_sz, pair_sz};
    theme::draw_portrait(c, face, mnu_face, id_a, pa, sc, alpha, theme::kCyan);
    if (id_b != 0u) {
        theme::draw_portrait(c, face, mnu_face, id_b, pb, sc, alpha, theme::kGold);
    } else {
        theme::fill_rect(c, pb, is_join ? 0x10394FD8u : 0x262014D8u, 0x071524E0u, alpha,
                         is_join ? theme::kMint : theme::kAmber, 10.f * sc, 1.5f * sc);
        const char* badge = is_join ? (english ? "ACTIVE" : "出战") : (english ? "RESERVE" : "待命");
        float bw = 0.f, bh = 0.f;
        c.measure_text(16.f * sc, badge, &bw, &bh);
        c.text(pb.x + (pb.w - bw) * 0.5f, pb.y + (pb.h - bh) * 0.5f, 16.f * sc,
               theme::with_alpha(is_join ? theme::kMint : theme::kAmber, alpha), badge);
    }

    const std::string pair_title =
        is_join  ? (driver_label(vm, id_a, english) + (english ? "  ->  Active" : "  ->  加入出战"))
      : is_leave ? (driver_label(vm, id_a, english) + (english ? "  ->  Reserve" : "  ->  转为待命"))
                 : (driver_label(vm, id_a, english) + "  <->  " + driver_label(vm, id_b, english));
    float ptw = 0.f, pth = 0.f;
    c.measure_text((L.compact ? 18.f : 21.f) * sc, pair_title.c_str(), &ptw, &pth);
    const float mid_x = G.right_card.x + G.right_card.w * 0.5f;
    c.text(mid_x - ptw * 0.5f, pair_y + 10.f * sc, (L.compact ? 18.f : 21.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), pair_title.c_str());

    const std::string new_leader = (english ? "Leader After: " : "变更后队长：") + driver_label(vm, after[0], english);
    float nlw = 0.f, nlh = 0.f;
    c.measure_text(14.5f * sc, new_leader.c_str(), &nlw, &nlh);
    c.text(mid_x - nlw * 0.5f, pair_y + 42.f * sc, 14.5f * sc,
           theme::with_alpha(after[0] != before[0] ? theme::kMint : theme::kCyan, alpha), new_leader.c_str());

    // 2x2 Impact Grid
    const float grid_y = pair_y + pair_sz + (L.compact ? 14.f : 20.f) * sc;
    const float tile_gap = 10.f * sc;
    const float tile_w = (G.right_card.w - pad * 2.f - tile_gap) * 0.5f;
    const float tile_h = (L.compact ? 58.f : 66.f) * sc;
    const bool has_metrics = impact.available && impact.db_loaded;

    draw_metric_tile(c, {G.right_card.x + pad, grid_y, tile_w, tile_h}, sc, alpha,
                     english ? "Break Chain" : "连击覆盖", impact.chain_before, impact.chain_after, 4u, has_metrics);
    draw_metric_tile(c, {G.right_card.x + pad + tile_w + tile_gap, grid_y, tile_w, tile_h}, sc, alpha,
                     english ? "Elements" : "属性覆盖", impact.elements_before, impact.elements_after, 8u, has_metrics);
    draw_metric_tile(c, {G.right_card.x + pad, grid_y + tile_h + tile_gap, tile_w, tile_h}, sc, alpha,
                     english ? "Combo Routes" : "连击路线", impact.routes_before, impact.routes_after, impact.routes_total, has_metrics);
    draw_metric_tile(c, {G.right_card.x + pad + tile_w + tile_gap, grid_y + tile_h + tile_gap, tile_w, tile_h}, sc, alpha,
                     english ? "Field Checks (Cumulative)" : "场技累计判定", impact.field_before, impact.field_after, impact.field_total, has_metrics);

    // Detail delta lines (elements / combo stages) or partial-data note.
    float dy = grid_y + (tile_h + tile_gap) * 2.f + 8.f * sc;
    const auto& dlines = english ? impact.detail_lines_en : impact.detail_lines_zh;
    const int max_lines = L.compact ? 3 : 5;
    for (int i = 0; i < static_cast<int>(dlines.size()) && i < max_lines; ++i) {
        const auto& line = dlines[static_cast<size_t>(i)];
        const bool gain = !line.empty() && line[0] == '+';
        c.text(G.right_card.x + pad, dy, 14.f * sc,
               theme::with_alpha(gain ? theme::kMint : theme::kCoral, alpha), line.c_str());
        dy += 21.f * sc;
    }
    if (!impact.db_loaded) {
        c.text(G.right_card.x + pad, dy, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Codex tables not loaded yet; showing slot & leader diff only."
                       : "图鉴分析表尚未就绪，仅展示槽位与队长变更（不以零替代未知）。");
    } else if (impact.partial_data) {
        c.text(G.right_card.x + pad, dy, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Partial art/Blade data — known coverage only."
                       : "部分武技或异刃数据不全，仅对比已知覆盖项。");
    }

    // Safety notice + 20s countdown + pinned Apply / Cancel buttons.
    const auto btns = compute_review_buttons(G.right_card, sc, L.compact);
    char cd_buf[160];
    std::snprintf(cd_buf, sizeof(cd_buf),
                  english ? "Auto-backups disk save (unsaved play excluded) · %ds left"
                          : "确认前自动备份磁盘存档（不含未存进度）· 剩余 %d 秒",
                  swap.remaining_seconds(now_sec));
    c.text(G.right_card.x + pad, btns.apply_btn.y - 26.f * sc, 13.5f * sc,
           theme::with_alpha(theme::kAmber, alpha), cd_buf);

    theme::draw_pill(c, btns.apply_btn, sc, alpha, english ? "[A] Confirm Apply" : "[A] 确认应用", false, true);
    theme::draw_pill(c, btns.cancel_btn, sc, alpha, english ? "[B] Cancel" : "[B] 取消", false, false);
}

}  // namespace detail

struct PartyDetailMetrics {
    float hero_y = 0.f;
    float hero_sz = 0.f;
    float div_y = 0.f;
    float blade_hdr_y = 0.f;
    Rect2D banner{};
    std::array<Rect2D, 3> blade_slots{};
    bool tight = false;
};

inline PartyDetailMetrics compute_party_detail_metrics(const shell::ShellLayout& L,
                                                       const shell::PartyPanelGeometry& G, float sc) {
    PartyDetailMetrics M{};
    const float pad = (L.compact ? 14.f : 20.f) * sc;
    const float banner_h = (L.compact ? 42.f : 48.f) * sc;
    const float banner_bot = (L.compact ? 12.f : 14.f) * sc;
    M.banner = {G.right_card.x + pad, G.right_card.y + G.right_card.h - banner_h - banner_bot,
                G.right_card.w - pad * 2.f, banner_h};

    const float hdr_off = (L.compact ? 50.f : 60.f) * sc;
    const float hero_full = (L.compact ? 84.f : 104.f) * sc;
    const float div_gap_full = (L.compact ? 14.f : 20.f) * sc;
    const float blade_hdr_full = (L.compact ? 36.f : 44.f) * sc;
    const float slot_h_full = (L.compact ? 56.f : 64.f) * sc;
    const float slot_gap_full = (L.compact ? 8.f : 10.f) * sc;

    const float slots_limit_y = M.banner.y - 8.f * sc;
    const float avail_h = (std::max)(140.f * sc, slots_limit_y - G.right_card.y);
    const float full_need = hdr_off + hero_full + div_gap_full + blade_hdr_full + 3.f * slot_h_full + 2.f * slot_gap_full;

    float div_gap = div_gap_full;
    float blade_hdr_h = blade_hdr_full;
    float slot_gap = slot_gap_full;
    float slot_h = slot_h_full;

    if (full_need <= avail_h) {
        M.hero_y = G.right_card.y + hdr_off;
        M.hero_sz = hero_full;
    } else {
        M.tight = true;
        const float deficit = full_need - avail_h;
        const float shrink_hero = (std::min)(deficit * 0.35f, hero_full - 68.f * sc);
        M.hero_y = G.right_card.y + (L.compact ? 46.f : 52.f) * sc;
        M.hero_sz = (std::max)(64.f * sc, hero_full - shrink_hero);
        div_gap = (L.compact ? 8.f : 10.f) * sc;
        blade_hdr_h = (L.compact ? 26.f : 30.f) * sc;
        slot_gap = (L.compact ? 5.f : 6.f) * sc;
    }

    M.div_y = M.hero_y + M.hero_sz + div_gap;
    M.blade_hdr_y = M.div_y + (M.tight ? 6.f : (L.compact ? 10.f : 14.f)) * sc;
    const float slot_top = M.div_y + blade_hdr_h;
    const float rem_slots = (std::max)(90.f * sc, slots_limit_y - slot_top);
    slot_h = std::clamp((rem_slots - 2.f * slot_gap) / 3.f, 30.f * sc, slot_h_full);

    for (int b = 0; b < 3; ++b) {
        M.blade_slots[static_cast<size_t>(b)] = {G.right_card.x + pad,
                                                 slot_top + static_cast<float>(b) * (slot_h + slot_gap),
                                                 G.right_card.w - pad * 2.f, slot_h};
    }
    return M;
}

inline std::array<Rect2D, 3> compute_engaged_blade_slots(const shell::ShellLayout& L,
                                                         const shell::PartyPanelGeometry& G, float sc) {
    return compute_party_detail_metrics(L, G, sc).blade_slots;
}

inline void draw_party_page(const nxrt::gfx::CanvasBuildCtx& c, const shell::ShellLayout& L,
                            const shell::PartyPanelGeometry& G, float sc, float alpha,
                            const shell::ShellController& ctrl, const shell::PartyViewModel& vm,
                            const PartySwapController& swap, const PartyLiveGate& gate,
                            const PartyImpactSummary& impact, double now_sec, bool english,
                            const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face,
                            int focus_subzone = 0, int sub_cursor = 0) {
    if (swap.phase() == SwapPhase::Review && swap.staged_plan()) {
        detail::draw_swap_review(c, L, G, sc, alpha, vm, swap, impact, now_sec, english, face, mnu_face);
        return;
    }

    const auto& pm = ctrl.page_memory(shell::Section::Party);
    const auto roster_layout = build_party_roster_layout(G.left_card, sc, L.compact, vm, swap, gate);
    const int total = static_cast<int>(roster_layout.items.size());
    const int selected = total > 0 ? std::clamp(pm.selected, 0, total - 1) : -1;
    const bool picking_target = (swap.phase() == SwapPhase::SelectTarget);
    const bool content_focus = (ctrl.focus_zone() == shell::FocusZone::Content);

    // Left Card: Partitioned Roster (Fixed 3 Active Slots + Horizontal Divider + Reserve Zone, no filter bar).
    theme::draw_card(c, G.left_card, sc, alpha, true);
    const float pad = (L.compact ? 14.f : 20.f) * sc;
    const char* roster_hdr = picking_target
                                 ? (english ? "/ Select Target Slot" : "/ 选择交换或补位目标")
                                 : (english ? "/ Party Roster" : "/ 当前编成");
    c.text(G.left_card.x + pad, G.left_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc,
           theme::with_alpha(picking_target ? theme::kCyan : theme::kWhite, alpha), roster_hdr);

    char count_buf[96];
    std::snprintf(count_buf, sizeof(count_buf), english ? "Active %d/3  ·  Reserve %d" : "出战 %d/3  ·  待命 %d",
                  vm.active_count(), vm.reserve_count());
    float cw = 0.f, ch = 0.f;
    c.measure_text(14.f * sc, count_buf, &cw, &ch);
    c.text(G.left_card.x + G.left_card.w - pad - cw, G.left_card.y + (L.compact ? 19.f : 24.f) * sc,
           14.f * sc, theme::with_alpha(theme::kCyan, alpha), count_buf);

    if (total == 0) {
        const char* empty_msg =
            english ? "No active save snapshot yet. Enter the game field or load a save to inspect your party."
                    : "尚未读取到存档快照。进入游戏场景或读档后将实时显示当前队伍。";
        const auto wrapped = ui::sdf::wrap_two_lines_measured(
            empty_msg, G.left_card.w - pad * 2.f - 16.f * sc, english,
            [&](const std::string& s) { return ui::sdf::text_width(c, 16.f * sc, s.c_str()); });
        c.text(G.left_card.x + pad + 8.f * sc, G.left_card.y + 72.f * sc, 16.f * sc,
               theme::with_alpha(theme::kMuted, alpha), wrapped.first.c_str());
        if (!wrapped.second.empty()) {
            c.text(G.left_card.x + pad + 8.f * sc, G.left_card.y + 96.f * sc, 16.f * sc,
                   theme::with_alpha(theme::kMuted, alpha), wrapped.second.c_str());
        }
    } else {
        // Section label: Active Zone (fixed 3 slots)
        c.text(roster_layout.active_header.x, roster_layout.active_header.y, 13.5f * sc,
               theme::with_alpha(theme::kCyan, alpha),
               english ? "ACTIVE PARTY  (FIXED 3 SLOTS · MIN 1)" : "出战区（固定 3 格 · 最少 1 人）");

        // Horizontal divider separating Active Zone & Reserve Zone
        theme::hline(c, roster_layout.active_header.x, roster_layout.divider_y,
                     roster_layout.active_header.w, 1.5f * sc, 0x5CE8FF77u, alpha);

        // Section label: Reserve Zone
        c.text(roster_layout.reserve_header.x, roster_layout.reserve_header.y, 13.5f * sc,
               theme::with_alpha(theme::kMuted, alpha),
               english ? "RESERVE  (BENCH)" : "待命区");

        for (int idx = 0; idx < total; ++idx) {
            const auto& item = roster_layout.items[static_cast<size_t>(idx)];
            const auto& rr = item.rect;
            const bool is_sel = (idx == selected);
            const bool is_gold_focus = is_sel && content_focus && (picking_target || focus_subzone == 0);
            const bool is_source =
                picking_target && item.kind != RosterItemKind::ReserveDrop &&
                item.roster_slot == swap.source_slot() &&
                ((item.kind == RosterItemKind::ActiveEmpty) == swap.source_is_empty_active());
            const bool valid_target = picking_target && !is_source && swap.can_pair_item(item, gate);

            if (is_gold_focus) {
                theme::draw_gold_focus_box(c, rr, sc, alpha);
            } else if (is_source || is_sel) {
                theme::draw_cyan_context_box(c, rr, sc, alpha);
            } else if (item.kind == RosterItemKind::ReserveDrop) {
                theme::fill_rect(c, rr, 0x262014D0u, 0x16120CD8u, alpha, theme::kAmber, 8.f * sc, 1.2f * sc);
            } else if (item.kind == RosterItemKind::ActiveEmpty) {
                theme::fill_rect(c, rr, 0x0A1B30B8u, 0x071324C8u, alpha,
                                 valid_target ? theme::kCyanSoft : 0x3A5A7666u, 8.f * sc, 1.1f * sc);
            } else {
                const bool has_next_in_zone =
                    (idx + 1 < total) && (idx + 1 != roster_layout.reserve_start_index);
                if (has_next_in_zone) {
                    theme::hline(c, rr.x + 8.f * sc, rr.y + rr.h + 3.f * sc, rr.w - 16.f * sc, 1.f * sc,
                                 theme::kHairline, alpha);
                }
            }

            const float port_sz = (std::max)(26.f * sc, rr.h - 14.f * sc);
            const Rect2D pr{rr.x + 12.f * sc, rr.y + (rr.h - port_sz) * 0.5f, port_sz, port_sz};
            const float tx = pr.x + pr.w + 14.f * sc;

            if (item.kind == RosterItemKind::ActiveEmpty) {
                theme::fill_rect(c, pr, 0x09192CD0u, 0x06111FD8u, alpha,
                                 is_gold_focus ? theme::kGold : is_source ? theme::kCyan : valid_target ? theme::kMint : 0x41648066u,
                                 6.f * sc, 1.2f * sc);
                const char* sym = "+";
                float sw = 0.f, sh = 0.f;
                c.measure_text(18.f * sc, sym, &sw, &sh);
                c.text(pr.x + (pr.w - sw) * 0.5f, pr.y + (pr.h - sh) * 0.5f, 18.f * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : valid_target ? theme::kMint : theme::kDim, alpha),
                       sym);

                char slot_str[16];
                std::snprintf(slot_str, sizeof(slot_str), "%02d", item.roster_slot + 1);
                c.text(tx, rr.y + 10.f * sc, 14.5f * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kCyan, alpha), slot_str);

                const char* empty_title = is_source
                                              ? (english ? "Empty Active Slot (Selected)" : "空出战格（已选起点）")
                                              : (english ? "Empty Active Slot" : "空位 · 可加入出战");
                c.text(tx + 30.f * sc, rr.y + 8.f * sc, (L.compact ? 16.5f : 19.f) * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : valid_target ? theme::kMint : theme::kMuted, alpha),
                       empty_title);

                const char* empty_sub =
                    valid_target
                        ? (english ? "Place selected reserve Driver here" : "按 A 将所选待命成员补入出战")
                    : is_source
                        ? (english ? "Select a reserve Driver below to fill this slot" : "请选择下方待命成员补入此空位")
                    : (vm.reserve_count() > 0)
                        ? (english ? "Press [A] to pull a reserve Driver into active party" : "按 A 可从待命区拉入成员出战")
                        : (english ? "No reserve Drivers available" : "当前无待命成员可补位");
                c.text(tx, rr.y + rr.h - 24.f * sc, 13.f * sc, theme::with_alpha(theme::kDim, alpha), empty_sub);

                if (valid_target && is_gold_focus) {
                    const char* tag = english ? "Fill [A]" : "补位 [A]";
                    float tw = 0.f, th = 0.f;
                    c.measure_text(14.f * sc, tag, &tw, &th);
                    c.text(rr.x + rr.w - 16.f * sc - tw, rr.y + (rr.h - th) * 0.5f, 14.f * sc,
                           theme::with_alpha(theme::kGoldBright, alpha), tag);
                }
                continue;
            }

            if (item.kind == RosterItemKind::ReserveDrop) {
                theme::fill_rect(c, pr, 0x3A2B14D8u, 0x22190CE0u, alpha,
                                 is_gold_focus ? theme::kGold : theme::kAmber, 6.f * sc, 1.3f * sc);
                const char* sym = "+";
                float sw = 0.f, sh = 0.f;
                c.measure_text(18.f * sc, sym, &sw, &sh);
                c.text(pr.x + (pr.w - sw) * 0.5f, pr.y + (pr.h - sh) * 0.5f, 18.f * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kAmber, alpha), sym);

                c.text(tx, rr.y + 8.f * sc, (L.compact ? 16.5f : 19.f) * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kAmber, alpha),
                       english ? "+ Move to Reserve" : "+ 转为待命");
                c.text(tx, rr.y + rr.h - 24.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
                       english ? "Remove selected active Driver from battle roster"
                               : "将已选出战成员撤回待命区（自动前移补位）");
                if (is_gold_focus) {
                    const char* tag = english ? "Reserve [A]" : "下场 [A]";
                    float tw = 0.f, th = 0.f;
                    c.measure_text(14.f * sc, tag, &tw, &th);
                    c.text(rr.x + rr.w - 16.f * sc - tw, rr.y + (rr.h - th) * 0.5f, 14.f * sc,
                           theme::with_alpha(theme::kGoldBright, alpha), tag);
                }
                continue;
            }

            // Occupied ActiveMember or ReserveMember
            const auto& row = vm.rows[static_cast<size_t>(item.vm_row_index)];
            theme::draw_portrait(c, face, mnu_face, row.driver_id, pr, sc, alpha,
                                 is_gold_focus ? theme::kGold : is_source ? theme::kCyan : row.active ? theme::kCyanSoft : 0x4C6D8877u);

            char slot_str[16];
            std::snprintf(slot_str, sizeof(slot_str), "%02d", row.roster_slot + 1);
            c.text(tx, rr.y + 10.f * sc, 14.5f * sc,
                   theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kCyan, alpha), slot_str);

            const float name_x = tx + 30.f * sc;
            const std::string& dname = row.display_name(english);
            const float name_fs = (L.compact ? 17.f : 20.f) * sc;
            c.text(name_x, rr.y + 7.f * sc, name_fs,
                   theme::with_alpha(is_gold_focus ? theme::kGoldBright : is_source ? theme::kCyan : theme::kWhite, alpha),
                   dname.c_str());

            float nw = 0.f, nh = 0.f;
            c.measure_text(name_fs, dname.c_str(), &nw, &nh);
            const char* role_tag = is_source ? (english ? "SOURCE" : "换位起点")
                                   : row.leader ? (english ? "LEADER" : "队长")
                                   : row.active ? (english ? "ACTIVE" : "出战")
                                                : (english ? "RESERVE" : "待命");
            const Rect2D badge_r{name_x + nw + 10.f * sc, rr.y + 9.f * sc, (is_source ? 78.f : 64.f) * sc, 21.f * sc};
            theme::fill_rect(c, badge_r, (is_source || row.leader) ? 0x165278E0u : 0x0E233BD0u,
                             (is_source || row.leader) ? 0x0E3A58E8u : 0x09182BD8u, alpha,
                             (is_source || row.leader) ? theme::kCyan : 0x4E83A666u, 4.f * sc, 1.0f * sc);
            float bw = 0.f, bh = 0.f;
            c.measure_text(12.f * sc, role_tag, &bw, &bh);
            c.text(badge_r.x + (badge_r.w - bw) * 0.5f, badge_r.y + (badge_r.h - bh) * 0.5f, 12.f * sc,
                   theme::with_alpha((is_source || row.leader) ? theme::kCyan : theme::kMuted, alpha), role_tag);

            std::string blades_line;
            for (size_t b = 0; b < 3; ++b) {
                if (!row.blades[b]) continue;
                if (!blades_line.empty()) blades_line += "  ·  ";
                blades_line += row.blade_name(b, english);
            }
            if (blades_line.empty()) blades_line = english ? "No engaged Blades" : "暂无同调异刃";
            const float max_sub_w = (std::max)(80.f * sc, rr.x + rr.w - tx - 108.f * sc);
            blades_line = ui::sdf::truncate_text(std::move(blades_line), max_sub_w, [&](const std::string& s) {
                return ui::sdf::text_width(c, 13.f * sc, s.c_str());
            });
            c.text(tx, rr.y + rr.h - 24.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   blades_line.c_str());

            if (valid_target && is_gold_focus) {
                const char* swap_tag = swap.source_is_empty_active()
                                           ? (english ? "Join [A]" : "上场 [A]")
                                           : (english ? "Swap [A]" : "交换 [A]");
                float sw = 0.f, sh = 0.f;
                c.measure_text(14.f * sc, swap_tag, &sw, &sh);
                c.text(rr.x + rr.w - 16.f * sc - sw, rr.y + (rr.h - sh) * 0.5f, 14.f * sc,
                       theme::with_alpha(theme::kGoldBright, alpha), swap_tag);
            } else if (row.level > 0) {
                char lv_buf[24];
                std::snprintf(lv_buf, sizeof(lv_buf), "Lv.%u", static_cast<unsigned>(row.level));
                float lw = 0.f, lh = 0.f;
                c.measure_text(15.f * sc, lv_buf, &lw, &lh);
                c.text(rr.x + rr.w - 16.f * sc - lw, rr.y + (rr.h - lh) * 0.5f, 15.f * sc,
                       theme::with_alpha(is_gold_focus ? theme::kGoldBright : theme::kWhite, alpha), lv_buf);
            }
        }

        if (roster_layout.reserve_empty_rect.w > 1.f) {
            const auto& er = roster_layout.reserve_empty_rect;
            theme::fill_rect(c, er, 0x08152699u, 0x06101EA8u, alpha, 0x35506855u, 8.f * sc, 1.0f * sc);
            const char* no_res = english ? "No reserve Drivers in current party." : "当前无待命成员。";
            float nw = 0.f, nh = 0.f;
            c.measure_text(14.f * sc, no_res, &nw, &nh);
            c.text(er.x + 16.f * sc, er.y + (er.h - nh) * 0.5f, 14.f * sc,
                   theme::with_alpha(theme::kDim, alpha), no_res);
        }
    }

    // Right Card: Selected Driver overview + Blades (or Empty/ReserveDrop guidance) + Live Gate / Result Banner.
    theme::draw_card(c, G.right_card, sc, alpha, true);
    const RosterDisplayItem* sel_item =
        (selected >= 0 && selected < total) ? &roster_layout.items[static_cast<size_t>(selected)] : nullptr;
    const char* detail_hdr =
        picking_target
            ? (english ? "/ Target Preview" : "/ 目标槽位详情")
        : (sel_item && sel_item->kind == RosterItemKind::ActiveEmpty)
            ? (english ? "/ Empty Active Slot" : "/ 空出战槽位")
            : (english ? "/ Member Details" : "/ 成员详情");
    c.text(G.right_card.x + pad, G.right_card.y + (L.compact ? 16.f : 20.f) * sc,
           (L.compact ? 18.f : 21.f) * sc, theme::with_alpha(theme::kWhite, alpha), detail_hdr);

    const auto dm = compute_party_detail_metrics(L, G, sc);

    if (sel_item && sel_item->vm_row_index >= 0) {
        const auto& sel = vm.rows[static_cast<size_t>(sel_item->vm_row_index)];
        const float hero_y = dm.hero_y;
        const float hero_sz = dm.hero_sz;
        const Rect2D hero_pr{G.right_card.x + pad, hero_y, hero_sz, hero_sz};
        theme::draw_portrait(c, face, mnu_face, sel.driver_id, hero_pr, sc, alpha, theme::kCyan);

        const float info_x = hero_pr.x + hero_pr.w + 18.f * sc;
        const float name_fs = (dm.tight ? 22.f : (L.compact ? 24.f : 28.f)) * sc;
        c.text(info_x, hero_y + (dm.tight ? 1.f : 4.f) * sc, name_fs,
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
        c.text(info_x, hero_y + (dm.tight ? 28.f : (L.compact ? 38.f : 44.f)) * sc, (dm.tight ? 13.5f : 15.f) * sc,
               theme::with_alpha(theme::kCyan, alpha), meta_buf);

        std::string state_line =
            !vm.in_game       ? (english ? "Title Save Preview · Read-only" : "标题画面存档预览 · 只读")
            : gate.editable() ? (vm.is_torna
                                     ? (english ? "Torna · Live Squad Swap / Reserve Ready"
                                                : "黄金之国伊拉 · 实时同步（可出战/待命/换队长）")
                                     : (english ? "Live Field · Party Swap Ready" : "大地图实时同步 · 可编成换位"))
                              : (english ? "Live · Read-only (gated)" : "实时只读（当前状态门控）");
        c.text(info_x, hero_y + (dm.tight ? 48.f : (L.compact ? 62.f : 72.f)) * sc, (dm.tight ? 12.5f : 14.f) * sc,
               theme::with_alpha(gate.editable() ? theme::kMint : theme::kMuted, alpha),
               state_line.c_str());

        const float div_y = dm.div_y;
        theme::hline(c, G.right_card.x + pad, div_y, G.right_card.w - pad * 2.f, 1.2f * sc, theme::kHairline, alpha);
        c.text(G.right_card.x + pad, dm.blade_hdr_y, (dm.tight ? 14.5f : 16.f) * sc,
               theme::with_alpha(theme::kCyan, alpha),
               vm.is_torna ? (english ? "/ Squad Blades (Vanguard / Rear Guard)" : "/ 小队异刃（先锋 / 后卫）")
                           : (english ? "/ Engaged Blades" : "/ 同调异刃槽位"));

        const auto& blade_rects = dm.blade_slots;
        const int max_b = vm.is_torna ? 2 : 3;
        for (int b = 0; b < max_b; ++b) {
            const Rect2D& sr = blade_rects[static_cast<size_t>(b)];
            const uint16_t bid = sel.blades[static_cast<size_t>(b)];
            const bool is_lead = bid && (bid == sel.lead_blade_id || (sel.lead_blade_id == 0 && b == 0));
            const bool locked = !bid && (b >= static_cast<int>(vm.unlocked_blade_slots));
            const bool is_gold_blade = content_focus && !picking_target && focus_subzone == 2 && sub_cursor == b;
            const bool compact_row = sr.h < 50.f * sc;

            if (is_gold_blade) theme::draw_gold_focus_box(c, sr, sc, alpha);
            else if (is_lead) theme::draw_cyan_context_box(c, sr, sc, alpha);
            else theme::fill_rect(c, sr, 0x0C2038C8u, 0x081628D4u, alpha,
                                  locked ? 0x3D556B66u : 0x4B82A666u, 8.f * sc, 1.1f * sc);

            const float bp_pad = compact_row ? 4.f * sc : 7.f * sc;
            const float bp_sz = (std::max)(20.f * sc, sr.h - bp_pad * 2.f);
            const Rect2D bpr{sr.x + 10.f * sc, sr.y + (sr.h - bp_sz) * 0.5f, bp_sz, bp_sz};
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
            c.text(btx, sr.y + (compact_row ? 5.f : 10.f) * sc, (compact_row ? 13.f : 14.f) * sc,
                   theme::with_alpha(theme::kCyan, alpha), idx_lbl);

            const std::string title =
                bid ? sel.blade_name(static_cast<size_t>(b), english)
                    : (locked ? std::string(english ? "Locked Slot" : "未解锁槽位")
                              : std::string(english ? "Empty Slot" : "空位"));
            c.text(btx + 30.f * sc, sr.y + (compact_row ? 3.f : 8.f) * sc,
                   (compact_row ? 15.5f : (L.compact ? 17.f : 19.f)) * sc,
                   theme::with_alpha(bid ? theme::kWhite : theme::kDim, alpha), title.c_str());

            const char* sub =
                is_lead  ? (english ? "Lead Blade · Active" : "首发异刃 · 当前生效")
                : bid    ? (english ? "Engaged" : "已同调")
                : locked ? (english ? "Unlocks with story progression" : "随剧情进度解锁")
                         : (english ? "Empty" : "空槽位");
            c.text(btx, sr.y + sr.h - (compact_row ? 16.f : 22.f) * sc, (compact_row ? 11.5f : 13.f) * sc,
                   theme::with_alpha(is_lead ? theme::kCyan : theme::kMuted, alpha), sub);
        }
    } else if (sel_item && sel_item->kind == RosterItemKind::ActiveEmpty) {
        const float y0 = G.right_card.y + (L.compact ? 64.f : 78.f) * sc;
        char slot_hdr[64];
        std::snprintf(slot_hdr, sizeof(slot_hdr),
                      english ? "Active Slot %02d  ·  Open" : "出战位 %02d  ·  空位",
                      sel_item->roster_slot + 1);
        c.text(G.right_card.x + pad, y0, (L.compact ? 20.f : 24.f) * sc,
               theme::with_alpha(theme::kCyan, alpha), slot_hdr);
        const char* desc =
            vm.reserve_count() > 0
                ? (english ? "Press [A] on this empty slot, then choose a reserve Driver to fill the active party. You can also pick a reserve Driver first and select this slot."
                           : "可先按 [A] 选中此空位，再选择待命成员补入出战；也可先选中待命成员，再点此空位直接上场（按原生规则自动左对齐补位）。")
                : (english ? "No reserve Drivers are currently available to join this slot (story-limited or solo party)."
                           : "当前队伍没有待命成员（例如剧情阶段或仅剩当前成员），暂无法从此空位补人。");
        const auto wrapped = ui::sdf::wrap_two_lines_measured(
            desc, G.right_card.w - pad * 2.f, english,
            [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
        c.text(G.right_card.x + pad, y0 + 44.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               wrapped.first.c_str());
        if (!wrapped.second.empty()) {
            c.text(G.right_card.x + pad, y0 + 68.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   wrapped.second.c_str());
        }
    } else if (sel_item && sel_item->kind == RosterItemKind::ReserveDrop) {
        const float y0 = G.right_card.y + (L.compact ? 64.f : 78.f) * sc;
        const uint16_t src_id =
            (swap.source_slot() >= 0 && swap.source_slot() < static_cast<int>(gate.roster.members.size()))
                ? gate.roster.members[static_cast<size_t>(swap.source_slot())]
                : 0u;
        const std::string title =
            (english ? "Move " : "将 ") + detail::driver_label(vm, src_id, english) +
            (english ? " to Reserve" : " 转为待命");
        c.text(G.right_card.x + pad, y0, (L.compact ? 20.f : 24.f) * sc,
               theme::with_alpha(theme::kAmber, alpha), title.c_str());
        const char* desc =
            english ? "Remaining active Drivers shift left automatically. At least 1 active Driver is always required."
                    : "确认后将进入变更对比页。其余出战成员自动前移补位，队伍始终至少保留 1 名出战成员。";
        const auto wrapped = ui::sdf::wrap_two_lines_measured(
            desc, G.right_card.w - pad * 2.f, english,
            [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
        c.text(G.right_card.x + pad, y0 + 44.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               wrapped.first.c_str());
        if (!wrapped.second.empty()) {
            c.text(G.right_card.x + pad, y0 + 68.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   wrapped.second.c_str());
        }
    }

    // Bottom status / result banner inside right card.
    const Rect2D& banner = dm.banner;
    const char* res_msg = result_message(swap.last_result(), english);
    if (swap.is_pending()) {
        theme::fill_rect(c, banner, 0x164468D8u, 0x0C2A46E0u, alpha, theme::kCyan, 8.f * sc, 1.4f * sc);
        c.text(banner.x + 14.f * sc, banner.y + 13.f * sc, 15.f * sc, theme::with_alpha(theme::kCyan, alpha), res_msg);
    } else if (res_msg && *res_msg) {
        const bool ok = (swap.last_result() == formation::Result::Applied);
        theme::fill_rect(c, banner, ok ? 0x123C34D8u : 0x3D2B16D8u, ok ? 0x0A2622E0u : 0x261B0EE0u, alpha,
                         ok ? theme::kMint : theme::kAmber, 8.f * sc, 1.3f * sc);
        c.text(banner.x + 14.f * sc, banner.y + 13.f * sc, 14.5f * sc,
               theme::with_alpha(ok ? theme::kMint : theme::kAmber, alpha), res_msg);
    } else if (picking_target && swap.source_slot() >= 0 &&
               swap.source_slot() < static_cast<int>(gate.roster.members.size())) {
        theme::fill_rect(c, banner, 0x123B5CD8u, 0x0A263EE0u, alpha, theme::kCyan, 8.f * sc, 1.3f * sc);
        std::string tip;
        if (swap.source_is_empty_active()) {
            tip = english ? "Source: Empty Active Slot · Pick a reserve Driver [A] to join, or [B] Cancel"
                          : "已选空出战位 · 请选下方待命成员 [A] 补位上场，或 [B] 取消";
        } else {
            const uint16_t src_id = gate.roster.members[static_cast<size_t>(swap.source_slot())];
            tip = (english ? "Source: " : "已选起点：") + detail::driver_label(vm, src_id, english) +
                  (swap.source_slot() < 3
                       ? (english ? " · Swap [A], pick +Reserve, or [B] Cancel"
                                  : " · 选任意成员交换 / 选「+ 转为待命」下场 [A]，或 [B] 取消")
                       : (english ? " · Swap any Driver or fill empty active slot [A], or [B] Cancel"
                                  : " · 选已有成员交换或填出战空位 [A]，或 [B] 取消"));
        }
        c.text(banner.x + 14.f * sc, banner.y + 13.f * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), tip.c_str());
    } else {
        const char* hint = nullptr;
        if (!gate.editable()) {
            hint = english ? "Read-only preview. Party edits unlock in live field exploration."
                           : "只读预览。进入大地图自由探索后可编成出战、待命或换位。";
        } else if (focus_subzone == 2) {
            hint = english ? "[A] Manage in Party > Blades   ·   [X] Blade Detail   ·   [Left] Back to Roster"
                           : "[A] 前往队伍→异刃管理   ·   [X] 查看异刃详情   ·   [←] 返回成员列表";
        } else if (sel_item) {
            const int act = swap.active_count(gate);
            const int tot = swap.total_members(gate);
            if (sel_item->kind == RosterItemKind::ActiveEmpty) {
                hint = vm.reserve_count() > 0
                           ? (english ? "[A] Pull Reserve into Active Slot"
                                      : "[A] 选择待命成员补入出战")
                           : (english ? "No reserve Drivers available to fill this slot"
                                      : "当前无待命成员可补位");
            } else if (sel_item->kind == RosterItemKind::ReserveMember) {
                hint = english ? "[A] Swap / Fill Empty Active   ·   [Y] Leader   ·   [Right] Blades"
                               : "[A] 选目标交换/补满出战   ·   [Y] 设为队长   ·   [→] 选异刃";
            } else if (act > 1) {
                hint = english ? "[A] Swap / Move Reserve   ·   [X] Quick Reserve   ·   [Y] Leader   ·   [Right] Blades"
                               : "[A] 换位/下场   ·   [X] 一键待命   ·   [Y] 设为队长   ·   [→] 选异刃";
            } else if (tot > 1) {
                hint = english ? "[A] Swap with Reserve (min 1 active)   ·   [Right] Blades"
                               : "[A] 与待命成员交换（最少 1 人出战，不可待命） · [→] 选异刃";
            } else {
                hint = english ? "Sole party member (min 1 active)   ·   [Right] Blades"
                               : "当前仅剩 1 名在队成员（不可待命或换位） · [→] 选异刃";
            }
        } else {
            hint = english ? "[A] Select / Swap   ·   [X] Reserve   ·   [Y] Leader"
                           : "[A] 选目标/换位   ·   [X] 转为待命   ·   [Y] 设为队长";
        }
        c.text(banner.x + 4.f * sc, banner.y + 14.f * sc, 13.5f * sc, theme::with_alpha(theme::kDim, alpha), hint);
    }
}

}  // namespace xc2::alvis::party_ui
