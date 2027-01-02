// SPDX-License-Identifier: GPL-3.0-or-later
// Pure read-only Fusion V1 renderer for Alvis P5-5 standalone Logos Editor section:
//   - Explicit edit-boundary banner (OFF / Read-Only by default)
//   - Sub-tab 0: Live Gold (GP) 9-digit editor + rolling backup notice + single-step undo
//   - Sub-tab 1: Whitelisted Stackable Item Quantity editor + native cap / over-cap guard + single-step undo
#pragma once

#include "alvis/xc2_alvis_logos_logic.h"
#include "alvis/xc2_alvis_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace xc2::alvis::logos_ui {

struct LogosViewData {
    const LogosController* ctrl = nullptr;
    GoldSnapshotView gold{};
    const ::alvis::bag::Catalog* catalog = nullptr;
    const ::alvis::bag::Holdings* stock = nullptr;
    const std::map<uint32_t, uint32_t>* limits = nullptr;
    bool bag_ready = false;
    uint64_t bag_epoch = 0;
    int focus_subzone = 0;  // 0=digits/list, 1=boundary toggle, 2=right stack controls(0..6)
    int sub_cursor = 0;
};

namespace detail {

inline void draw_gold_subview(const nxrt::gfx::CanvasBuildCtx& c, const LogosLayout& L, float sc, bool compact,
                              float alpha, const LogosController& ctrl, const GoldSnapshotView& g, bool english) {
    const float pad = (compact ? 14.f : 20.f) * sc;
    const bool unlocked = ctrl.edits_unlocked();

    // 1. Live vs Disk summary cards
    theme::draw_card(c, L.live_card, sc, alpha, true);
    theme::draw_card(c, L.disk_card, sc, alpha, true);

    c.text(L.live_card.x + pad, L.live_card.y + pad, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "BASE GAME · LIVE GOLD" : "本篇 · 实时金币");
    const std::string live_val = g.live_epoch ? (std::to_string(g.live_gold) + " G") : "--";
    c.text(L.live_card.x + pad, L.live_card.y + pad + (compact ? 26.f : 34.f) * sc, (compact ? 28.f : 34.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), live_val.c_str());
    std::string live_meta = "--";
    if (g.progress_valid) {
        live_meta = (english ? "Chapter " : "章节 ") + std::to_string(g.chapter) +
                    (english ? "  ·  Party " : "  ·  队员 ") + std::to_string(g.party_count) +
                    (english ? "  ·  Chips " : "  ·  晶片 ") + std::to_string(g.chips_count) +
                    (english ? "  ·  Pouch " : "  ·  收纳包 ") + std::to_string(g.pouch_count);
    }
    c.text(L.live_card.x + pad, L.live_card.y + L.live_card.h - pad - 18.f * sc, 13.5f * sc,
           theme::with_alpha(theme::kMuted, alpha), live_meta.c_str());

    c.text(L.disk_card.x + pad, L.disk_card.y + pad, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "DISK SAVE · SNAPSHOT AT OPEN" : "磁盘存档 · 进入本页时快照");
    const std::string disk_val = g.disk_valid ? (std::to_string(g.disk_gold) + " G") : "--";
    c.text(L.disk_card.x + pad, L.disk_card.y + pad + (compact ? 26.f : 34.f) * sc, (compact ? 28.f : 34.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), disk_val.c_str());
    const std::string disk_meta =
        g.disk_valid ? ((english ? "Chapter " : "章节 ") + std::to_string(g.disk_chapter) + "  ·  Lv." +
                        std::to_string(g.disk_lead_level))
                     : (english ? "No valid disk save header" : "未检测到有效本篇存档头");
    c.text(L.disk_card.x + pad, L.disk_card.y + L.disk_card.h - pad - 18.f * sc, 13.5f * sc,
           theme::with_alpha(theme::kMuted, alpha), disk_meta.c_str());

    // 2. Editor Card (9-digit keypad + explicit guard rails)
    theme::draw_card(c, L.editor_card, sc, alpha, true);
    const float ex = L.editor_card.x + pad;
    c.text(ex, L.editor_card.y + pad, 17.f * sc, theme::with_alpha(theme::kGold, alpha),
           g.has_plan && g.plan_undo ? (english ? "LOGOS  /  UNDO LAST GOLD EDIT" : "LOGOS  /  撤销上一次金币修改")
                                     : (english ? "LOGOS  /  TARGET GOLD (0 - 999,999,999)"
                                                : "LOGOS  /  目标金币（0 – 999,999,999）"));

    const uint32_t shown_val = g.has_plan ? g.plan_target : g.target;
    const std::string digits = std::to_string(1000000000u + shown_val).substr(1);
    for (int i = 0; i < 9; ++i) {
        const auto& db = L.digit_boxes[static_cast<size_t>(i)];
        const bool focus = unlocked && !g.has_plan && (i == g.digit);
        if (focus) {
            theme::draw_gold_focus_box(c, db, sc, alpha);
        } else {
            theme::fill_rect(c, db, unlocked ? 0x0E243FD8u : 0x091628B8u, unlocked ? 0x081629E0u : 0x06101EC0u, alpha,
                             unlocked ? theme::kCyanSoft : theme::kHairline, 8.f * sc, 1.2f * sc);
        }
        const std::string ch = digits.substr(static_cast<size_t>(i), 1);
        float dw = 0.f, dh = 0.f;
        const float dsz = (compact ? 26.f : 32.f) * sc;
        c.measure_text(dsz, ch.c_str(), &dw, &dh);
        c.text(db.x + (db.w - dw) * 0.5f, db.y + (db.h - dh) * 0.5f, dsz,
               theme::with_alpha(focus ? theme::kGoldBright : unlocked ? theme::kWhite : theme::kDim, alpha),
               ch.c_str());
    }

    // Status message line
    std::string msg;
    uint32_t msg_col = theme::kWhite;
    if (!unlocked) {
        msg = english ? "Edit boundary is OFF by default. Click the top-right toggle to unlock GP / Stack writes."
                      : "修改边界默认关闭（只读保护）。点击右上角开关显式开启后，方可修改金币或物品堆叠。";
        msg_col = theme::kAmber;
    } else if (g.backup_failed) {
        msg = english ? "Rolling disk backup failed; write cancelled." : "滚动备份失败，本次修改已安全取消。";
        msg_col = theme::kCoral;
    } else if (g.gate != LogosGateState::Ready) {
        msg = logos_gate_message(g.gate, english);
        msg_col = theme::kAmber;
    } else {
        switch (g.status) {
            case ::alvis::Result::Confirm: {
                char buf[96]{};
                std::snprintf(buf, sizeof buf,
                              english ? "Confirm again within %ds · Disk backup runs before atomic CAS write"
                                      : "请再次确认（剩余 %ds）· 写入前自动滚动备份磁盘存档",
                              static_cast<int>(std::ceil(g.remaining_sec)));
                msg = buf;
                msg_col = theme::kGoldBright;
                break;
            }
            case ::alvis::Result::Pending:  msg = english ? "Waiting for game thread commit..." : "等待游戏线程提交并回读..."; msg_col = theme::kCyan; break;
            case ::alvis::Result::Applied:  msg = english ? "Live Gold updated & verified · Single-step Undo ready" : "实时金币已修改并回读确认 · 支持单步撤销"; msg_col = theme::kMint; break;
            case ::alvis::Result::Restored: msg = english ? "Undid last live Gold edit" : "已单步撤销上一次金币修改"; msg_col = theme::kMint; break;
            case ::alvis::Result::Expired:  msg = english ? "Live state changed or timed out; preview again" : "状态已变化或确认超时，请重新预览"; msg_col = theme::kAmber; break;
            case ::alvis::Result::Failed:   msg = english ? "Write or readback mismatch; check balance" : "写入或回读校验失败，请核对余额"; msg_col = theme::kCoral; break;
            default:                        msg = english ? "Adjust digits then Preview -> Confirm" : "调整各位数字后点击「预览」，再二次确认写入"; msg_col = theme::kCyan; break;
        }
    }
    const float msg_y = L.digit_boxes[0].y + L.digit_boxes[0].h + (compact ? 14.f : 18.f) * sc;
    c.text(ex, msg_y, 15.f * sc, theme::with_alpha(msg_col, alpha), msg.c_str());

    // 6 control buttons
    const char* btn_zh[6] = {"← 左移", "右移 →", "- 减", "+ 加", g.has_plan ? "确认写入 [A]" : "预览修改 [A]",
                             g.has_plan ? "取消 [B]" : "单步撤销 [X]"};
    const char* btn_en[6] = {"<- Left", "Right ->", "-", "+", g.has_plan ? "Confirm [A]" : "Preview [A]",
                             g.has_plan ? "Cancel [B]" : "Undo [X]"};
    for (int i = 0; i < 6; ++i) {
        const bool enabled = unlocked && g.live_writable && (g.has_plan ? i >= 4 : (i != 5 || g.has_inverse));
        const bool gold_hl = enabled && i == 4 && g.has_plan;
        theme::draw_pill(c, L.gold_btns[static_cast<size_t>(i)], sc, enabled ? alpha : alpha * 0.35f,
                         english ? btn_en[i] : btn_zh[i], enabled && i == 4, gold_hl);
    }

    // Bottom safety footer inside editor card
    const float warn_y = L.gold_btns[0].y + L.gold_btns[0].h + (compact ? 14.f : 20.f) * sc;
    c.text(ex, warn_y, 13.f * sc, theme::with_alpha(theme::kAmber, alpha),
           english ? "Rolling disk backup runs before apply. Autosave may persist edits; unsaved progress is not backed up."
                   : "修改前自动执行磁盘存档滚动备份。自动保存可能持久化修改，备份不包含未保存的游戏进度。");
    c.text(ex, warn_y + 22.f * sc, 12.5f * sc, theme::with_alpha(theme::kDim, alpha),
           english ? "Single-step undo only covers the last edit on this page and clears on spending, area change or exit."
                   : "单步撤销仅覆盖本页最近一次修改；发生消费、切图、离开 Logos 或关闭边界后立即失效。");
}

inline void draw_stacks_subview(const nxrt::gfx::CanvasBuildCtx& c, const LogosLayout& L, float sc, bool compact,
                                float alpha, const shell::ShellController& shell_ctrl, const LogosController& ctrl,
                                const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                                const std::map<uint32_t, uint32_t>& limits, bool bag_ready, double now_sec,
                                bool english, int focus_subzone = 0, int sub_cursor = 0,
                                const ui::WilayAtlas* item_atlas = nullptr) {
    const float pad = (compact ? 14.f : 18.f) * sc;
    const bool unlocked = ctrl.edits_unlocked();
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content);

    theme::draw_card(c, L.stacks_left, sc, alpha, true);
    theme::draw_card(c, L.stacks_right, sc, alpha, true);

    const auto& rows = ctrl.stack_rows();
    const std::string lhdr = (english ? "Whitelisted Stackable Items (" : "可堆叠安全白名单物品（") +
                             std::to_string(rows.size()) + (english ? ")" : "）");
    c.text(L.stacks_left.x + pad, L.stacks_left.y + pad, 16.5f * sc, theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    if (rows.empty()) {
        c.text(L.stacks_list.viewport.x, L.stacks_list.viewport.y + 12.f * sc, 14.5f * sc,
               theme::with_alpha(theme::kMuted, alpha),
               english ? "Waiting for catalog / stackable items..." : "等待加载可堆叠白名单物品...");
    } else {
        for (int vis = 0; vis < L.stacks_list.visible_rows; ++vis) {
            const int idx = ctrl.scroll_top() + vis;
            if (idx >= static_cast<int>(rows.size())) break;
            const uint32_t id = rows[static_cast<size_t>(idx)];
            auto it = catalog.find(id);
            if (it == catalog.end()) continue;
            const auto& item = it->second;
            const auto& st = ::alvis::bag::lookup(stock, id);
            const auto r = L.stacks_list.row_rect(vis);
            const bool sel = (idx == ctrl.selected_stack_row());
            const bool gold = sel && content_focus && !ctrl.is_modal() && focus_subzone == 0;
            if (gold) theme::draw_gold_focus_box(c, r, sc, alpha);
            else if (sel) theme::draw_cyan_context_box(c, r, sc, alpha);
            else theme::hline(c, r.x + 6.f * sc, r.y + r.h + 1.5f * sc, r.w - 12.f * sc, 1.f * sc, theme::kHairline, alpha);

            const float isz = (compact ? 22.f : 26.f) * sc;
            float name_x = r.x + 12.f * sc;
            const int icell = theme::all_item_cell(item.category, item.icon_id);
            if (theme::draw_all_item_cell(c, item_atlas, icell, {r.x + 8.f * sc, r.y + (r.h - isz) * 0.5f, isz, isz},
                                          alpha, gold ? theme::kGoldBright : theme::kCyan,
                                          0x102844C0u, 0x081628D0u, theme::kCyanSoft, 4.f * sc)) {
                name_x = r.x + 14.f * sc + isz;
            }
            c.text(name_x, r.y + (r.h - 15.f * sc) * 0.5f, 15.f * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : theme::kWhite, alpha), item.name.get(english).c_str());
            const std::string qstr = "x" + std::to_string(st.count);
            float qw = 0.f, qh = 0.f;
            c.measure_text(14.5f * sc, qstr.c_str(), &qw, &qh);
            c.text(r.x + r.w - 12.f * sc - qw, r.y + (r.h - qh) * 0.5f, 14.5f * sc,
                   theme::with_alpha(st.count > 0 ? theme::kCyan : theme::kDim, alpha), qstr.c_str());
        }
    }

    // Right panel: Stack editor + Over-cap guard + 20s confirmation + Undo
    const float rx = L.stacks_right.x + pad;
    const uint32_t id = ctrl.selected_item_id();
    const uint32_t before = id ? ::alvis::bag::lookup(stock, id).count : 0u;
    const uint32_t cap = (id && limits.contains(id)) ? limits.at(id) : 0u;
    const uint32_t eff_lim = ctrl.effective_limit(before, cap);

    if (id && catalog.contains(id)) {
        const auto& item = catalog.at(id);
        float hdr_x = rx;
        const float hisz = 30.f * sc;
        if (theme::draw_all_item_cell(c, item_atlas, theme::all_item_cell(item.category, item.icon_id),
                                      {rx, L.stacks_right.y + pad - 2.f * sc, hisz, hisz}, alpha, theme::kCyan,
                                      0x102844C8u, 0x081628D8u, theme::kCyanSoft, 6.f * sc)) {
            hdr_x = rx + hisz + 10.f * sc;
        }
        c.text(hdr_x, L.stacks_right.y + pad, 19.f * sc, theme::with_alpha(theme::kWhite, alpha),
               item.name.get(english).c_str());
        const std::string meta =
            (english ? "Current: " : "当前持有：") + std::to_string(before) +
            (english ? "   ·   Native Cap: " : "   ·   原生上限：") + (cap ? std::to_string(cap) : "--") +
            (english ? "   ·   Guard Limit: " : "   ·   护栏上限：") + (eff_lim ? std::to_string(eff_lim) : "--");
        c.text(rx, L.stacks_right.y + pad + 34.f * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), meta.c_str());

        const uint32_t shown_target =
            (ctrl.stack_phase() == StackEditPhase::Review && !ctrl.staged_stack_plan().lines.empty())
                ? ctrl.staged_stack_plan().lines.front().after
                : ctrl.target_qty();
        const std::string big = std::to_string(before) + "  ->  " + std::to_string(shown_target);
        c.text(rx, L.stacks_right.y + pad + 76.f * sc, (compact ? 26.f : 32.f) * sc,
               theme::with_alpha(shown_target != before ? theme::kGoldBright : theme::kWhite, alpha), big.c_str());

        if (ctrl.stack_phase() == StackEditPhase::Review) {
            char buf[112]{};
            std::snprintf(buf, sizeof buf,
                          english ? "Confirm %s within %ds · Rolling disk backup runs before native write"
                                  : "请确认%s（剩余 %ds）· 写入前自动滚动备份磁盘存档",
                          ctrl.reverting_stack() ? (english ? "UNDO" : "单步撤销") : (english ? "STACK EDIT" : "堆叠修改"),
                          static_cast<int>(std::ceil(ctrl.remaining_stack_confirm_sec(now_sec))));
            c.text(rx, L.stacks_right.y + pad + 126.f * sc, 14.f * sc, theme::with_alpha(theme::kGold, alpha), buf);
        } else {
            c.text(rx, L.stacks_right.y + pad + 126.f * sc, 13.5f * sc,
                   theme::with_alpha(ctrl.override_cap() ? theme::kCoral : theme::kMint, alpha),
                   ctrl.override_cap()
                       ? (english ? "OVER-CAP GUARD OVERRIDDEN (up to 999 for owned stacks only)"
                                  : "超限放行已开启（仅允许已有库存最高至 999，风险自担）")
                       : (english ? "Over-cap guard active: clamped to native item cap; gear & equipped blocked."
                                  : "超限护栏生效中：默认锁定原生上限，自动拦截装备与已穿戴项。"));
        }
    } else {
        c.text(rx, L.stacks_right.y + pad, 16.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Select a whitelisted stackable item on the left." : "在左侧选择白名单可堆叠物品。");
    }

    if (!ctrl.notice(english).empty()) {
        c.text(rx, L.minus_btn.y - 28.f * sc, 13.5f * sc,
               theme::with_alpha(ctrl.notice_warn() ? theme::kAmber : theme::kMint, alpha), ctrl.notice(english).c_str());
    }

    const bool can_edit = unlocked && bag_ready && id != 0;
    const bool r_focus = content_focus && !ctrl.is_modal() && focus_subzone == 2;
    const std::string step_lbl = (english ? "Step ±" : "步进 ±") + std::to_string(LogosController::step_amount(ctrl.step_index()));
    theme::draw_pill(c, L.minus_btn, sc, can_edit ? alpha : alpha * 0.35f, "-", false, r_focus && sub_cursor == 0);
    theme::draw_pill(c, L.step_btn, sc, can_edit ? alpha : alpha * 0.35f, step_lbl.c_str(), false, r_focus && sub_cursor == 1);
    theme::draw_pill(c, L.plus_btn, sc, can_edit ? alpha : alpha * 0.35f, "+", false, r_focus && sub_cursor == 2);
    theme::draw_pill(c, L.fill_cap_btn, sc, can_edit ? alpha : alpha * 0.35f,
                     english ? "Fill Native Cap" : "填满原生上限", false, r_focus && sub_cursor == 3);
    theme::draw_pill(c, L.override_cap_btn, sc, can_edit ? alpha : alpha * 0.35f,
                     ctrl.override_cap() ? (english ? "Over-Cap: ON (999)" : "超限放行：开 (999)")
                                         : (english ? "Over-Cap: Guarded" : "超限护栏：原生上限"),
                     ctrl.override_cap(), r_focus && sub_cursor == 4);

    const bool in_rev = (ctrl.stack_phase() == StackEditPhase::Review);
    theme::draw_pill(c, L.stack_confirm_btn, sc, can_edit ? alpha : alpha * 0.35f,
                     in_rev ? (english ? "Confirm Apply [A]" : "确认写入 [A]")
                            : (english ? "Preview Edit [A]" : "预览修改 [A]"),
                     can_edit, in_rev || (r_focus && sub_cursor == 5));
    const bool can_undo = unlocked && bag_ready && (in_rev || ctrl.has_stack_undo());
    theme::draw_pill(c, L.stack_undo_btn, sc, can_undo ? alpha : alpha * 0.35f,
                     in_rev ? (english ? "Cancel [B]" : "取消 [B]") : (english ? "Undo Last [X]" : "单步撤销 [X]"),
                     ctrl.has_stack_undo() && !in_rev, r_focus && sub_cursor == 6);
}

}  // namespace detail

inline void draw_logos_workspace(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& workspace, float sc, bool compact,
                                 float alpha, const shell::ShellController& shell_ctrl, const LogosViewData& data,
                                 double now_sec, bool english, const ui::WilayAtlas* item_atlas = nullptr) {
    static const LogosController kDefCtrl{};
    static const ::alvis::bag::Catalog kDefCatalog{};
    static const ::alvis::bag::Holdings kDefStock{};
    static const std::map<uint32_t, uint32_t> kDefLimits{};

    const auto& ctrl = data.ctrl ? *data.ctrl : kDefCtrl;
    const auto L = compute_logos_layout(workspace, sc, compact);
    const bool unlocked = ctrl.edits_unlocked();

    // 1. Explicit standalone edit-boundary banner (clearly separates Logos from normal management!)
    theme::fill_rect(c, L.boundary_bar, unlocked ? 0x4A2616E4u : 0x0C223CE0u, unlocked ? 0x2B140CECu : 0x071528E8u,
                     alpha, unlocked ? theme::kCoral : theme::kCyan, 10.f * sc, 1.5f * sc);
    c.text(L.boundary_bar.x + 16.f * sc, L.boundary_bar.y + (compact ? 7.f : 9.f) * sc, (compact ? 15.f : 16.5f) * sc,
           theme::with_alpha(unlocked ? theme::kGoldBright : theme::kCyan, alpha),
           unlocked ? (english ? "LOGOS EDIT BOUNDARY: UNLOCKED (GP & Stack writes enabled)"
                               : "LOGOS 独立修改边界：已开启（允许实时 GP 与白名单堆叠修改）")
                    : (english ? "LOGOS EDIT BOUNDARY: LOCKED BY DEFAULT (Read-Only Safe Mode)"
                               : "LOGOS 独立修改边界：默认关闭（当前严格只读，绝不自动写入）"));
    c.text(L.boundary_bar.x + 16.f * sc, L.boundary_bar.y + (compact ? 26.f : 31.f) * sc, 12.5f * sc,
           theme::with_alpha(theme::kMuted, alpha),
           english ? "Isolated from Party / Gear / Inventory browsing · Toggle [Y] to lock/unlock writes"
                   : "与日常队伍/配装/清仓浏览完全隔离 · 按 [Y] 或点击右侧按钮显式开关写入权限");

    const bool logos_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();
    theme::draw_pill(c, L.boundary_toggle_btn, sc, alpha,
                     unlocked ? (english ? "Lock Boundary [Y]" : "关闭修改边界 [Y]")
                              : (english ? "Unlock Edits [Y]" : "开启修改边界 [Y]"),
                     unlocked, logos_focus && data.focus_subzone == 1);

    // 2. Sub-tab bar: Live Gold (GP) | Stack Quantities
    for (int i = 0; i < kLogosSubTabCount; ++i) {
        const bool active = (static_cast<int>(ctrl.subtab()) == i);
        theme::draw_pill(c, L.subtab_pills[static_cast<size_t>(i)], sc, alpha,
                         logos_subtab_label(static_cast<LogosSubTab>(i), english), active, false);
    }

    // 3. Active Sub-view
    if (ctrl.subtab() == LogosSubTab::Gold) {
        detail::draw_gold_subview(c, L, sc, compact, alpha, ctrl, data.gold, english);
    } else {
        detail::draw_stacks_subview(c, L, sc, compact, alpha, shell_ctrl, ctrl,
                                    data.catalog ? *data.catalog : kDefCatalog,
                                    data.stock ? *data.stock : kDefStock,
                                    data.limits ? *data.limits : kDefLimits, data.bag_ready, now_sec, english,
                                    data.focus_subzone, data.sub_cursor, item_atlas);
    }
}

}  // namespace xc2::alvis::logos_ui
