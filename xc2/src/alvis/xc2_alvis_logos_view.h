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
    const float pad = (compact ? 14.f : 18.f) * sc;
    const bool unlocked = ctrl.edits_unlocked();

    // 1. Compact single-row Telemetry Strip (Live GP vs Disk Save Snapshot)
    theme::draw_card(c, L.live_card, sc, alpha, true);
    theme::draw_card(c, L.disk_card, sc, alpha, true);

    const std::string live_val = g.live_epoch ? (std::to_string(g.live_gold) + " G") : "--";
    c.text(L.live_card.x + 12.f * sc, L.live_card.y + 7.f * sc, 12.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "LIVE GOLD" : "本篇实时金币");
    c.text(L.live_card.x + 12.f * sc, L.live_card.y + (compact ? 23.f : 27.f) * sc, (compact ? 17.5f : 20.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), live_val.c_str());
    if (g.progress_valid) {
        const std::string live_meta =
            (english ? "Ch." : "第") + std::to_string(g.chapter) + (english ? " · Party " : "章 · 队员 ") +
            std::to_string(g.party_count) + (english ? " · Chips " : " · 晶片 ") + std::to_string(g.chips_count);
        float mw = 0.f, mh = 0.f;
        c.measure_text(12.f * sc, live_meta.c_str(), &mw, &mh);
        c.text(L.live_card.x + L.live_card.w - 12.f * sc - mw, L.live_card.y + (L.live_card.h - mh) * 0.5f, 12.f * sc,
               theme::with_alpha(theme::kMuted, alpha), live_meta.c_str());
    }

    const std::string disk_val = g.disk_valid ? (std::to_string(g.disk_gold) + " G") : "--";
    c.text(L.disk_card.x + 12.f * sc, L.disk_card.y + 7.f * sc, 12.f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "DISK SAVE SNAPSHOT" : "磁盘存档快照");
    c.text(L.disk_card.x + 12.f * sc, L.disk_card.y + (compact ? 23.f : 27.f) * sc, (compact ? 17.5f : 20.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), disk_val.c_str());
    const std::string disk_meta =
        g.disk_valid ? ((english ? "Ch." : "第") + std::to_string(g.disk_chapter) + (english ? " · Lv." : "章 · Lv.") +
                        std::to_string(g.disk_lead_level))
                     : (english ? "No save header" : "无有效存档头");
    float dmw = 0.f, dmh = 0.f;
    c.measure_text(12.f * sc, disk_meta.c_str(), &dmw, &dmh);
    c.text(L.disk_card.x + L.disk_card.w - 12.f * sc - dmw, L.disk_card.y + (L.disk_card.h - dmh) * 0.5f, 12.f * sc,
           theme::with_alpha(theme::kMuted, alpha), disk_meta.c_str());

    // 2. High-Density Trainer Entry Card: Live Gold (GP)
    theme::draw_card(c, L.editor_card, sc, alpha, true);
    const float ex = L.editor_card.x + pad;
    const uint32_t shown_val = g.has_plan ? g.plan_target : g.target;
    c.text(ex, L.editor_card.y + 12.f * sc, 16.f * sc, theme::with_alpha(theme::kGold, alpha),
           g.has_plan && g.plan_undo ? (english ? "LIVE GOLD (GP)  ·  UNDO LAST EDIT" : "实时金币 (GP)  ·  单步撤销确认")
                                     : (english ? "LIVE GOLD (GP)  ·  QUICK PRESETS & 9-DIGIT STEPPER"
                                                : "实时金币 (GP)  ·  快捷档位与 9 位精调"));

    const std::string delta_s = (g.live_epoch ? std::to_string(g.live_gold) : "--") + " -> " + std::to_string(shown_val) + " G";
    float dsw = 0.f, dsh = 0.f;
    c.measure_text(14.5f * sc, delta_s.c_str(), &dsw, &dsh);
    c.text(L.editor_card.x + L.editor_card.w - pad - dsw, L.editor_card.y + 13.f * sc, 14.5f * sc,
           theme::with_alpha(shown_val != g.live_gold ? theme::kGoldBright : theme::kMuted, alpha), delta_s.c_str());

    // Row 1: Quick Trainer Presets (+100k, +1M, +10M, Max 999M, Reset)
    const char* p_zh[5] = {"+10 万", "+100 万", "+1000 万", "满额 999M", "重置原值"};
    const char* p_en[5] = {"+100K", "+1M", "+10M", "Max 999M", "Reset"};
    const bool preset_en = unlocked && g.live_writable && !g.has_plan;
    for (int i = 0; i < 5; ++i) {
        theme::draw_pill(c, L.gold_preset_btns[static_cast<size_t>(i)], sc, preset_en ? alpha : alpha * 0.35f,
                         english ? p_en[i] : p_zh[i], i == 3 && preset_en, false);
    }

    // Row 2: Compact 9-digit boxes (click any digit or use Left/Right + Up/Down/Wheel)
    const std::string digits = std::to_string(1000000000u + shown_val).substr(1);
    for (int i = 0; i < 9; ++i) {
        const auto& db = L.digit_boxes[static_cast<size_t>(i)];
        const bool focus = unlocked && !g.has_plan && (i == g.digit);
        if (focus) {
            theme::draw_gold_focus_box(c, db, sc, alpha);
        } else {
            theme::fill_rect(c, db, unlocked ? 0x0E243FD8u : 0x091628B8u, unlocked ? 0x081629E0u : 0x06101EC0u, alpha,
                             unlocked ? theme::kCyanSoft : theme::kHairline, 6.f * sc, 1.1f * sc);
        }
        const std::string ch = digits.substr(static_cast<size_t>(i), 1);
        float dw = 0.f, dh = 0.f;
        const float dsz = (compact ? 21.f : 25.f) * sc;
        c.measure_text(dsz, ch.c_str(), &dw, &dh);
        c.text(db.x + (db.w - dw) * 0.5f, db.y + (db.h - dh) * 0.5f, dsz,
               theme::with_alpha(focus ? theme::kGoldBright : unlocked ? theme::kWhite : theme::kDim, alpha),
               ch.c_str());
    }

    // Status message line
    std::string msg;
    uint32_t msg_col = theme::kWhite;
    if (!unlocked) {
        msg = english ? "Read-only safe mode. Press [Y] or click the top-right toggle to unlock dev/test writes."
                      : "当前为只读保护模式：按 [Y] 或点击右上角按钮显式解锁后，方可进行开发测试写入。";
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
            case ::alvis::Result::Applied:  msg = english ? "Live Gold updated & verified · Single-step Undo ready" : "实时金币已修改并回读确认 · 本页保留单步撤销"; msg_col = theme::kMint; break;
            case ::alvis::Result::Restored: msg = english ? "Undid last live Gold edit" : "已单步撤销上一次金币修改"; msg_col = theme::kMint; break;
            case ::alvis::Result::Expired:  msg = english ? "Live state changed or timed out; preview again" : "状态已变化或确认超时，请重新预览"; msg_col = theme::kAmber; break;
            case ::alvis::Result::Failed:   msg = english ? "Write or readback mismatch; check balance" : "写入或回读校验失败，请核对余额"; msg_col = theme::kCoral; break;
            default:                        msg = english ? "Click presets or digits (Left/Right + Up/Down/Wheel) -> Preview -> Confirm"
                                                          : "点击快捷档位或用方向键/滚轮精调各位数字 -> 预览 -> 二次确认"; msg_col = theme::kCyan; break;
        }
    }
    const float msg_y = L.digit_boxes[0].y + L.digit_boxes[0].h + (compact ? 10.f : 12.f) * sc;
    c.text(ex, msg_y, 13.5f * sc, theme::with_alpha(msg_col, alpha), msg.c_str());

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

    // 3. Reserved Space below Gold Card for future Currency / Resource test rows
    theme::fill_rect(c, L.gold_reserved_card, 0x071322A0u, 0x050D19B0u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
    c.text(L.gold_reserved_card.x + pad, L.gold_reserved_card.y + 12.f * sc, 13.5f * sc,
           theme::with_alpha(theme::kCyan, alpha),
           english ? "Reserved Entry Area (Currency & Resources)" : "同组预留测试条目区（货币与资源）");
    c.text(L.gold_reserved_card.x + pad, L.gold_reserved_card.y + 34.f * sc, 12.5f * sc,
           theme::with_alpha(theme::kDim, alpha),
           english ? "Standardized entry slots reserved for future dev/test tools (e.g. Ether Crystals, Bonus EXP, Salvage Rank)."
                   : "已按标准条目行留出扩展空间，后续开发测试功能（如以太结晶、奖励经验、货币倍率等）将直接挂接于此。");
    c.text(L.gold_reserved_card.x + pad, L.gold_reserved_card.y + L.gold_reserved_card.h - 24.f * sc, 12.f * sc,
           theme::with_alpha(theme::kAmber, alpha),
           english ? "Safety: Rolling disk backup runs before apply · Single-step undo clears on spend, map change, or exit."
                   : "安全机制：写入前自动滚动备份磁盘存档 · 单步撤销仅本页有效，消费/切图/离开 Logos 后自动清除。");
}

inline void draw_stacks_subview(const nxrt::gfx::CanvasBuildCtx& c, const LogosLayout& L, float sc, bool compact,
                                float alpha, const shell::ShellController& shell_ctrl, const LogosController& ctrl,
                                const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                                const std::map<uint32_t, uint32_t>& limits, bool bag_ready, double now_sec,
                                bool english, int focus_subzone = 0, int sub_cursor = 0,
                                const ui::WilayAtlas* item_atlas = nullptr) {
    const float pad = (compact ? 12.f : 16.f) * sc;
    const bool unlocked = ctrl.edits_unlocked();
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content);

    // Compact Category + Pinyin/Name Search toolbar above the 2-column Stacks view
    const auto& cat_opt = kStackCategories[static_cast<size_t>(ctrl.stack_cat_index())];
    const std::string cat_lbl = (english ? "Cat: " : "分类：") + std::string(english ? cat_opt.en : cat_opt.zh);
    theme::draw_pill(c, L.stack_cat_pill, sc, alpha, cat_lbl.c_str(), ctrl.stack_cat_code() != 0, false);

    if (ctrl.stack_search_typing()) {
        theme::draw_gold_focus_box(c, L.stack_search_box, sc, alpha);
    } else {
        theme::fill_rect(c, L.stack_search_box, 0x0A1B32D8u, 0x061224E0u, alpha, theme::kCyanSoft, 6.f * sc, 1.1f * sc);
    }
    const std::string& stxt = ctrl.stack_search_text();
    const std::string srch_lbl =
        stxt.empty()
            ? (ctrl.stack_search_typing()
                   ? (english ? "Type item name / pinyin..._" : "键入物品名称或拼音首字母..._")
                   : (english ? "[H] Search whitelisted stackable items..." : "[H] 搜索白名单堆叠物品（名称 / 拼音）"))
            : (stxt + (ctrl.stack_search_typing() ? "_" : ""));
    c.text(L.stack_search_box.x + 10.f * sc, L.stack_search_box.y + (L.stack_search_box.h - 13.5f * sc) * 0.5f,
           13.5f * sc,
           theme::with_alpha(stxt.empty() && !ctrl.stack_search_typing() ? theme::kDim : theme::kWhite, alpha),
           srch_lbl.c_str());
    theme::draw_pill(c, L.stack_clear_btn, sc, alpha, english ? "Clr" : "清空", false, false);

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

    // 1. Explicit Dev/Test Risk Warning + Edit-Boundary Banner (always visible!)
    theme::fill_rect(c, L.boundary_bar, unlocked ? 0x4E1F16EAu : 0x2B1914E4u, unlocked ? 0x2E110CEEu : 0x180E16E8u,
                     alpha, unlocked ? theme::kCoral : theme::kAmber, 10.f * sc, 1.5f * sc);
    c.text(L.boundary_bar.x + 14.f * sc, L.boundary_bar.y + (compact ? 8.f : 10.f) * sc, (compact ? 14.5f : 15.5f) * sc,
           theme::with_alpha(unlocked ? theme::kCoral : theme::kGoldBright, alpha),
           english ? "⚠ DEV & TEST ONLY · Editing live data risks save corruption or broken progression — back up saves first!"
                   : "⚠ 仅限开发与测试使用 · 直接修改实时数据存在坏档、任务或剧情异常的风险，请务必提前备份存档！");
    const std::string sub_warn =
        unlocked
            ? (english ? "EDIT BOUNDARY UNLOCKED · Rolling disk backup runs before every write · [LB/RB] Switch Module"
                       : "修改权限已解锁 · 写入前自动滚动备份磁盘存档 · [LB/RB] 切换左侧测试模块 · [Y] 立即锁定")
            : (english ? "EDIT BOUNDARY LOCKED (Read-Only Default) · Press [Y] or click right toggle to unlock dev writes"
                       : "修改边界默认锁定（当前严格只读）· 按 [Y] 或点击右侧按钮显式解锁开发测试写入");
    c.text(L.boundary_bar.x + 14.f * sc, L.boundary_bar.y + (compact ? 29.f : 34.f) * sc, 12.f * sc,
           theme::with_alpha(unlocked ? theme::kAmber : theme::kMuted, alpha), sub_warn.c_str());

    const bool logos_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();
    theme::draw_pill(c, L.boundary_toggle_btn, sc, alpha,
                     unlocked ? (english ? "Lock Boundary [Y]" : "锁定只读边界 [Y]")
                              : (english ? "Unlock Dev Edits [Y]" : "解锁测试修改 [Y]"),
                     unlocked, logos_focus && data.focus_subzone == 1);

    // 2. Left Scalable Trainer Module Rail (2 implemented modules + bottom Reserved Extension Area note)
    theme::draw_card(c, L.module_rail, sc, alpha, true);
    c.text(L.module_rail.x + 12.f * sc, L.module_rail.y + 12.f * sc, 13.f * sc,
           theme::with_alpha(theme::kCyan, alpha), english ? "DEV MODULES (LB/RB)" : "测试模块（LB / RB）");
    for (int i = 0; i < kLogosSubTabCount; ++i) {
        const bool active = (static_cast<int>(ctrl.subtab()) == i);
        theme::draw_pill(c, L.subtab_pills[static_cast<size_t>(i)], sc, alpha,
                         logos_subtab_label(static_cast<LogosSubTab>(i), english), active, false);
    }

    // Bottom reserved extension area note inside module rail
    theme::fill_rect(c, L.reserved_rail_card, 0x071322A8u, 0x050C18B8u, alpha, theme::kHairline, 7.f * sc, 1.0f * sc);
    const float rx0 = L.reserved_rail_card.x + 10.f * sc;
    const float rw0 = L.reserved_rail_card.w - 20.f * sc;
    c.text(rx0, L.reserved_rail_card.y + 10.f * sc, 12.5f * sc, theme::with_alpha(theme::kCyan, alpha),
           english ? "+ Reserved Dev Slots" : "+ 预留扩展区");
    const std::string res_desc =
        english ? "Space reserved for upcoming dev/test modules (growth, affinity, world flags, battle debug)."
                : "为后续更多开发测试功能预留挂载位（角色成长、异刃信赖、世界标志位、战斗调试等）。";
    const auto rlines = ui::sdf::wrap_two_lines_measured(
        res_desc, rw0, english, [&](const std::string& s) { return ui::sdf::text_width(c, 11.5f * sc, s.c_str()); });
    c.text(rx0, L.reserved_rail_card.y + 32.f * sc, 11.5f * sc, theme::with_alpha(theme::kDim, alpha), rlines.first.c_str());
    if (!rlines.second.empty()) {
        c.text(rx0, L.reserved_rail_card.y + 49.f * sc, 11.5f * sc, theme::with_alpha(theme::kDim, alpha), rlines.second.c_str());
    }

    // 3. Active Sub-view inside Right High-Density Trainer Workspace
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
