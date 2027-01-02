// SPDX-License-Identifier: GPL-3.0-or-later
// Pure read-only Fusion V1 renderer for Alvis P5-5 Presets Center:
//   - Dynamic Party Presets (isolated save-root library, scope toggles, review, separate consumable
//     confirmation, running progress, truthful non-rollback interrupt report)
//   - Team Equipment Loadout Presets (Accessories/Aux Cores snapshots, diff breakdown, 20s confirm & Undo)
#pragma once

#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_alvis_presets_logic.h"
#include "alvis/xc2_alvis_theme.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace xc2::alvis::presets_ui {

struct PresetsViewData {
    PresetsSubTab subtab = PresetsSubTab::PartyPresets;
    const PartyPresetsController* party_ctrl = nullptr;
    const PartyPresetLiveGate* party_gate = nullptr;
    const LoadoutPresetsController* loadout_ctrl = nullptr;
    const std::vector<::alvis::loadout::Preset>* loadouts = nullptr;
    const std::vector<::alvis::loadout::EquippedSlot>* equipped_slots = nullptr;
    const ::alvis::bag::Catalog* catalog = nullptr;
    const ::alvis::bag::Holdings* stock = nullptr;
    const std::optional<::alvis::loadout::Preset>* undo_loadout = nullptr;
    bool loadout_ready = false;
    uint64_t loadout_epoch = 0;
    int focus_subzone = 0;  // 0=list, 1=top toolbar(0..3), 2=right controls
    int sub_cursor = 0;
};

namespace detail {

inline std::string resolve_owner_name(const guide::world::Index* db, const codex::LiveProgressSnapshot& live,
                                      uint32_t owner_id, bool en) {
    if (owner_id == 0) return "-";
    if (owner_id < 1001) {
        if (const char* n = shell::driver_name_fallback(static_cast<uint16_t>(owner_id), en)) return n;
        return (en ? "Driver #" : "御刃者 #") + std::to_string(owner_id);
    }
    return blades_ui::detail::resolve_blade_name(db, live, static_cast<uint16_t>(owner_id), en);
}

inline std::string resolve_item_name(const ::alvis::bag::Catalog* catalog, uint32_t item_id, bool en) {
    if (!item_id) return en ? "Empty" : "空位";
    if (catalog) {
        if (auto it = catalog->find(item_id); it != catalog->end()) {
            return it->second.name.get(en);
        }
    }
    return "#" + std::to_string(item_id);
}

inline void draw_party_presets_view(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                    float alpha, const shell::ShellController& shell_ctrl,
                                    const PartyPresetsController& ctrl, const PartyPresetLiveGate& gate,
                                    const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                    double now_sec, bool english, const ui::WilayAtlas* face,
                                    const ui::WilayAtlas* mnu_face, int focus_subzone = 0, int sub_cursor = 0) {
    const auto L = compute_presets_layout(body, sc, compact);
    const float pad = (compact ? 14.f : 20.f) * sc;
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();

    theme::draw_card(c, L.left_card, sc, alpha, true);
    theme::draw_card(c, L.right_card, sc, alpha, true);

    // Left card header + save-root isolation badge
    const auto& book = ctrl.book();
    const std::string lhdr = (english ? "Dynamic Party Library (" : "动态队伍预设库（") +
                             std::to_string(book.size()) + (english ? ")" : "）");
    c.text(L.left_card.x + pad, L.left_card.y + (compact ? 14.f : 18.f) * sc, (compact ? 17.f : 19.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    const char* iso_badge = english ? "Save-Root Isolated" : "按存档根隔离";
    float ibw = 0.f, ibh = 0.f;
    c.measure_text(12.5f * sc, iso_badge, &ibw, &ibh);
    c.text(L.left_card.x + L.left_card.w - pad - ibw, L.left_card.y + (compact ? 17.f : 21.f) * sc, 12.5f * sc,
           theme::with_alpha(theme::kCyan, alpha), iso_badge);

    // Left toolbar buttons
    const bool has_sel = !book.empty() && ctrl.selected() >= 0 && ctrl.selected() < static_cast<int>(book.size());
    theme::draw_pill(c, L.save_new_btn, sc, alpha, english ? "+ Save" : "+ 保存当前", false,
                     content_focus && focus_subzone == 1 && sub_cursor == 0);
    theme::draw_pill(c, L.overwrite_btn, sc, alpha, english ? "Overwrite" : "覆盖",
                     ctrl.phase() == PartyPresetPhase::ConfirmOverwrite,
                     content_focus && focus_subzone == 1 && sub_cursor == 1);
    theme::draw_pill(c, L.dup_or_undo_btn, sc, alpha, english ? "Copy" : "复制", false,
                     content_focus && focus_subzone == 1 && sub_cursor == 2);
    theme::draw_pill(c, L.del_btn, sc, alpha, english ? "Delete" : "删除",
                     ctrl.phase() == PartyPresetPhase::ConfirmDelete,
                     content_focus && focus_subzone == 1 && sub_cursor == 3);

    if (!ctrl.library_ready()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 12.f * sc, 15.f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Library unavailable or modified externally." : "预设库不可用或已被外部修改，请检查后重进。");
    } else if (book.empty()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 12.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "No saved party presets. Click '+ Save' to capture live party."
                       : "暂无动态队伍预设。点击「+ 保存当前」捕获当前生效队伍配置。");
    } else {
        for (int vis = 0; vis < L.list.visible_rows; ++vis) {
            const int idx = ctrl.scroll_top() + vis;
            if (idx >= static_cast<int>(book.size())) break;
            const auto& p = book[static_cast<size_t>(idx)];
            const auto r = L.list.row_rect(vis);
            const bool sel = (idx == ctrl.selected());
            const bool gold = sel && content_focus && focus_subzone == 0;
            if (gold) {
                theme::draw_gold_focus_box(c, r, sc, alpha);
            } else if (sel) {
                theme::draw_cyan_context_box(c, r, sc, alpha);
            } else {
                theme::hline(c, r.x + 8.f * sc, r.y + r.h + 2.f * sc, r.w - 16.f * sc, 1.f * sc, theme::kHairline, alpha);
            }

            const float p_sz = r.h - 14.f * sc;
            theme::draw_portrait(c, face, mnu_face, p.members[0], {r.x + 10.f * sc, r.y + 7.f * sc, p_sz, p_sz}, sc, alpha,
                                 gold ? theme::kGold : theme::kCyanSoft);
            const float tx = r.x + 18.f * sc + p_sz;
            const std::string title = std::to_string(idx + 1) + ". " + p.name;
            c.text(tx, r.y + 10.f * sc, (compact ? 15.5f : 17.f) * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : theme::kWhite, alpha), title.c_str());

            std::string sub = resolve_owner_name(db, live, p.members[0], english) +
                              (english ? " · Drivers " : " · 成员 ") + std::to_string(p.drivers.size()) +
                              (english ? " · Gear " : " · 装备 ") + std::to_string(p.equipment.size());
            if (!p.look.empty()) sub += english ? " · Look" : " · 含外观";
            c.text(tx, r.y + 34.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha), sub.c_str());
        }
    }

    // Right card content by phase
    const float rx = L.right_card.x + pad;
    const float rw = L.right_card.w - pad * 2.f;

    if (!has_sel) {
        c.text(rx, L.right_card.y + pad, 19.f * sc, theme::with_alpha(theme::kCyan, alpha),
               english ? "Dynamic Party Preset Details" : "动态队伍预设说明");
        c.text(rx, L.right_card.y + pad + 38.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Captures active party, Blades, Arts, Accessories/Aux Cores, Pouches, Chips & active Looks."
                       : "记录本篇实时编成、异刃、武技、装备、收纳包、晶片与已生效外观。");
        c.text(rx, L.right_card.y + pad + 68.f * sc, 15.f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Consumables require separate confirmation; interrupts never roll back completed steps."
                       : "消耗品（收纳包/晶片）需独立二次确认；中途中断绝不回滚已执行项并如实报告。");
        return;
    }

    const auto& p = book[static_cast<size_t>(ctrl.selected())];
    const auto phase = ctrl.phase();

    // Right card top title
    std::string rhdr = p.name;
    if (phase == PartyPresetPhase::Review) rhdr += english ? " · Pre-check Review" : " · 恢复预检复核";
    else if (phase == PartyPresetPhase::SpendConfirm) rhdr += english ? " · Confirm Consumables" : " · 消耗品二次确认";
    else if (phase == PartyPresetPhase::Running) rhdr += english ? " · Applying..." : " · 执行恢复中...";
    else if (phase == PartyPresetPhase::Report) rhdr += english ? " · Execution Report" : " · 执行结果报告";
    c.text(rx, L.right_card.y + (compact ? 14.f : 18.f) * sc, (compact ? 18.f : 20.f) * sc,
           theme::with_alpha(phase == PartyPresetPhase::SpendConfirm ? theme::kAmber : theme::kWhite, alpha), rhdr.c_str());

    // Live gate / countdown status line
    std::string sub_line;
    uint32_t sub_col = theme::kCyan;
    if (phase == PartyPresetPhase::Review || phase == PartyPresetPhase::SpendConfirm) {
        char buf[96]{};
        const int rem = static_cast<int>(std::ceil(ctrl.remaining_confirm_sec(now_sec)));
        std::snprintf(buf, sizeof buf,
                      english ? "Valid for %ds · Rechecked against live epoch before every step"
                              : "确认倒计时 %ds · 每步写入前强制重检实时状态",
                      rem);
        sub_line = buf;
        sub_col = (phase == PartyPresetPhase::SpendConfirm) ? theme::kAmber : theme::kGold;
    } else if (!ctrl.notice(english).empty()) {
        sub_line = ctrl.notice(english);
        sub_col = ctrl.notice_warn() ? theme::kAmber : theme::kMint;
    } else {
        sub_line = gate.in_game && !gate.menu_open && gate.epoch
                       ? (english ? "Live base-game field ready · Partial restore supported"
                                  : "本篇大地图就绪 · 支持勾选部分恢复与消耗品独立确认")
                       : (english ? "Read-only preview (requires editable base-game field)"
                                  : "只读预览（恢复需在本篇大地图可编辑状态）");
        sub_col = (gate.in_game && !gate.menu_open && gate.epoch) ? theme::kMint : theme::kMuted;
    }
    c.text(rx, L.right_card.y + (compact ? 38.f : 44.f) * sc, 13.5f * sc, theme::with_alpha(sub_col, alpha), sub_line.c_str());

    // Scope toggle pills (always visible in Browse, dimmed/context in Review)
    const auto& sc_cfg = ctrl.scope();
    const bool flags[4] = {sc_cfg.party, sc_cfg.gear, sc_cfg.appearance, sc_cfg.forms};
    const char* s_zh[4] = {"编成 / 异刃 / 武技", "饰品与辅助核心", "全队外观与幻化", "焰光及联动形态"};
    const char* s_en[4] = {"Party / Blades / Arts", "Accessories & Aux", "Team Outfits & Skins", "Aegis & Linked Forms"};
    for (int i = 0; i < 4; ++i) {
        const std::string lbl = std::string(flags[i] ? "[+] " : "[-] ") + (english ? s_en[i] : s_zh[i]);
        theme::draw_pill(c, L.scope_pills[static_cast<size_t>(i)], sc, alpha, lbl.c_str(), flags[i],
                         content_focus && focus_subzone == 2 && sub_cursor == i);
    }

    // Detail list area
    theme::fill_rect(c, L.detail_list.viewport, 0x08172BD0u, 0x051020D8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
    std::vector<std::pair<std::string, uint32_t>> lines;

    if (phase == PartyPresetPhase::Browse || phase == PartyPresetPhase::ConfirmOverwrite ||
        phase == PartyPresetPhase::ConfirmDelete) {
        // Read-only composition preview
        std::string active_str = english ? "Active: " : "出战：";
        for (int i = 0; i < 3; ++i) {
            if (!p.members[static_cast<size_t>(i)]) continue;
            if (i > 0) active_str += " · ";
            active_str += resolve_owner_name(db, live, p.members[static_cast<size_t>(i)], english);
        }
        lines.push_back({active_str, theme::kWhite});
        for (const auto& d : p.drivers) {
            std::string dl = resolve_owner_name(db, live, d.id, english) + " : ";
            int cnt = 0;
            for (int b = 0; b < 3; ++b) {
                if (!d.blades[static_cast<size_t>(b)]) continue;
                if (cnt++ > 0) dl += " / ";
                dl += resolve_owner_name(db, live, d.blades[static_cast<size_t>(b)], english);
            }
            if (cnt == 0) dl += english ? "(no blades)" : "（无异刃）";
            lines.push_back({dl, theme::kMuted});
        }
        lines.push_back({(english ? "Saved gear slots: " : "记录装备槽位：") + std::to_string(p.equipment.size()) +
                             (english ? " · Looks: " : " · 外观项：") + std::to_string(p.look.size()),
                         theme::kCyan});
        if (phase == PartyPresetPhase::ConfirmOverwrite) {
            lines.push_back({english ? "CONFIRM: Overwrite this preset with current live party?"
                                     : "确认：用当前实时队伍覆盖该预设？",
                             theme::kGoldBright});
        } else if (phase == PartyPresetPhase::ConfirmDelete) {
            lines.push_back({english ? "CONFIRM: Permanently delete this preset from library?"
                                     : "确认：永久删除该预设？（不可撤销）",
                             theme::kCoral});
        }
    } else if (phase == PartyPresetPhase::Review || phase == PartyPresetPhase::SpendConfirm) {
        const auto& pl = ctrl.plan();
        if (pl.issue != party_presets::Issue::None) {
            lines.push_back({issue_label(pl.issue, english), theme::kCoral});
            if (pl.subject) {
                lines.push_back({(english ? "Subject: " : "相关对象：") + resolve_owner_name(db, live, pl.subject, english),
                                 theme::kAmber});
            }
        } else if (!pl.uses.empty()) {
            lines.push_back({(english ? "CONSUMABLES TO SPEND: " : "待消耗道具数量：") + std::to_string(pl.uses.size()),
                             theme::kAmber});
            lines.push_back({english ? "Warning: Replaces current effects. Consumption is irreversible!"
                                     : "警告：原效果将被覆盖，消耗品一旦使用无法撤销！",
                             theme::kCoral});
            for (const auto& u : pl.uses) {
                const std::string kind = u.weapon_type ? (english ? "Core Chip" : "核心晶片")
                                                       : (english ? "Pouch" : "收纳包");
                lines.push_back({kind + " · " + resolve_owner_name(db, live, u.owner, english) +
                                     "  #" + std::to_string(u.item) + (english ? " (owned " : "（持有 ") +
                                     std::to_string(u.count) + (english ? ")" : "）"),
                                 theme::kWhite});
            }
        } else {
            lines.push_back({(english ? "Planned steps: Party " : "计划步骤：编成 ") + std::to_string(pl.edits.size()) +
                                 (english ? " · Arts " : " · 武技 ") + std::to_string(pl.assignments.size()) +
                                 (english ? " · Gear " : " · 装备 ") + std::to_string(pl.gear.size()) +
                                 (ctrl.has_appearance_plan() ? (english ? " · Look" : " · 外观") : ""),
                             theme::kMint});
            if (pl.size() == 0 && !ctrl.has_appearance_plan()) {
                lines.push_back({english ? "No changes needed in selected scope." : "所选范围内当前配置已一致，无需写入。",
                                 theme::kMuted});
            }
        }
        if (!pl.skipped.empty()) {
            lines.push_back({(english ? "Skipped (partial restore): " : "已跳过项（部分恢复）：") +
                                 std::to_string(pl.skipped.size()),
                             theme::kAmber});
            for (const auto& sk : pl.skipped) {
                std::string s = std::string("- ") + issue_label(sk.why, english);
                if (sk.owner) s += " [" + resolve_owner_name(db, live, sk.owner, english) + "]";
                lines.push_back({s, theme::kMuted});
            }
        }
        if (phase == PartyPresetPhase::SpendConfirm) {
            lines.push_back({english ? ">>> PRESS [A] AGAIN TO CONFIRM CONSUMABLE SPENDING <<<"
                                     : ">>> 再次按 [A] 或点击确认按钮以执行消耗品写入 <<<",
                             theme::kGoldBright});
        }
    } else if (phase == PartyPresetPhase::Running || phase == PartyPresetPhase::Report) {
        const auto& pl = ctrl.plan();
        const size_t total = pl.size() + (ctrl.has_appearance_plan() ? 1u : 0u);
        const bool ok_all = (ctrl.run_result() == formation::Result::Applied && !ctrl.look_failed() && !ctrl.cancelled());
        const size_t done = ctrl.verified_steps() + ((ctrl.run_result() == formation::Result::Applied &&
                                                      ctrl.has_appearance_plan() && !ctrl.look_failed())
                                                         ? 1u
                                                         : 0u);
        lines.push_back({(english ? "Verified steps: " : "已核实完成步骤：") + std::to_string(done) + " / " +
                             std::to_string(total),
                         ok_all ? theme::kMint : theme::kAmber});
        if (phase == PartyPresetPhase::Running) {
            lines.push_back({english ? "Executing sequentially via native queue. Press [B] to stop remaining steps."
                                     : "正在通过原生队列逐步执行与回读；按 [B] 可停止后续步骤。",
                             theme::kCyan});
        } else {
            if (ctrl.cancelled()) {
                lines.push_back({english ? "STOPPED BY USER: Completed steps were NOT rolled back."
                                         : "已由用户中断：已完成步骤绝不回滚，以下如实展示当前实况：",
                                 theme::kAmber});
            } else if (!ok_all) {
                lines.push_back({english ? "INTERRUPTED: Remaining steps halted; completed steps NOT rolled back."
                                         : "执行中断：后续步骤已停止，已完成项不回滚，以下为最新实况回读：",
                                 theme::kCoral});
            } else {
                lines.push_back({english ? "Restore completed and verified against live memory."
                                         : "恢复已完成并通过实时内存回读校验。",
                                 theme::kMint});
            }
            if (ctrl.look_failed()) {
                lines.push_back({english ? "Note: Appearance apply skipped or failed; check Fitting Room."
                                         : "提示：外观部分未应用或校验失败，可在试衣间核对。",
                                 theme::kAmber});
            }
            const auto& actuals = english ? ctrl.report_actual_lines_en() : ctrl.report_actual_lines_zh();
            for (const auto& al : actuals) {
                lines.push_back({al, theme::kWhite});
            }
            if (!pl.skipped.empty()) {
                lines.push_back({(english ? "Skipped during partial restore: " : "部分恢复跳过项数：") +
                                     std::to_string(pl.skipped.size()),
                                 theme::kMuted});
            }
        }
    }

    for (int vis = 0; vis < L.detail_list.visible_rows; ++vis) {
        const int idx = ctrl.detail_scroll() + vis;
        if (idx >= static_cast<int>(lines.size())) break;
        const auto rr = L.detail_list.row_rect(vis);
        c.text(rr.x + 10.f * sc, rr.y + 4.f * sc, 13.5f * sc, theme::with_alpha(lines[static_cast<size_t>(idx)].second, alpha),
               lines[static_cast<size_t>(idx)].first.c_str());
    }

    // Bottom buttons on right card
    if (phase == PartyPresetPhase::Browse) {
        theme::draw_pill(c, L.primary_btn, sc, alpha, english ? "Review Restore [A]" : "预检所选配置 [A]", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 4);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Nav Rail [B]" : "返回导航 [B]", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 5);
        theme::draw_pill(c, L.pouch_btn, sc, alpha, english ? "Review Pouch Costs" : "单独检查收纳包消耗", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 6);
        theme::draw_pill(c, L.chip_btn, sc, alpha, english ? "Review Chip Costs" : "单独检查晶片消耗", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 7);
    } else if (phase == PartyPresetPhase::ConfirmOverwrite || phase == PartyPresetPhase::ConfirmDelete) {
        theme::draw_pill(c, L.primary_btn, sc, alpha,
                         phase == PartyPresetPhase::ConfirmDelete ? (english ? "Confirm Delete [A]" : "确认删除 [A]")
                                                                  : (english ? "Confirm Overwrite [A]" : "确认覆盖 [A]"),
                         false, true);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false, false);
    } else if (phase == PartyPresetPhase::Review) {
        const bool can_go = ctrl.review_is_executable(live, gate, now_sec);
        const char* act_lbl = !ctrl.plan().uses.empty()
                                  ? (english ? "Next: Consumable Consent [A]" : "下一步：消耗品二次确认 [A]")
                                  : (english ? "Confirm Apply [A]" : "确认应用 [A]");
        theme::draw_pill(c, L.primary_btn, sc, alpha, act_lbl, can_go, can_go);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false, false);
    } else if (phase == PartyPresetPhase::SpendConfirm) {
        const bool can_go = ctrl.review_is_executable(live, gate, now_sec);
        theme::draw_pill(c, L.primary_btn, sc, alpha,
                         english ? "CONFIRM SPEND & APPLY [A]" : "确认消耗并执行 [A]", can_go, can_go);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Back to Review [B]" : "返回复核 [B]", false, false);
    } else if (phase == PartyPresetPhase::Running) {
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Stop Remaining [B]" : "中断后续步骤 [B]", false, true);
    } else if (phase == PartyPresetPhase::Report) {
        theme::draw_pill(c, L.primary_btn, sc, alpha, english ? "Done [A/B]" : "关闭报告 [A/B]", false, true);
    }
}

inline void draw_team_loadouts_view(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                    float alpha, const shell::ShellController& shell_ctrl,
                                    const LoadoutPresetsController& ctrl,
                                    const std::vector<::alvis::loadout::Preset>& loadouts,
                                    const std::vector<::alvis::loadout::EquippedSlot>& equipped,
                                    const ::alvis::bag::Catalog* catalog, const ::alvis::bag::Holdings& stock,
                                    const std::optional<::alvis::loadout::Preset>& undo_loadout, bool ready,
                                    const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                    double now_sec, bool english, int focus_subzone = 0, int sub_cursor = 0) {
    const auto L = compute_presets_layout(body, sc, compact);
    const float pad = (compact ? 14.f : 20.f) * sc;
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();

    theme::draw_card(c, L.left_card, sc, alpha, true);
    theme::draw_card(c, L.right_card, sc, alpha, true);

    const std::string lhdr = (english ? "Equipment Loadouts (" : "全队装备预设（") +
                             std::to_string(loadouts.size()) + "/12" + (english ? ")" : "）");
    c.text(L.left_card.x + pad, L.left_card.y + (compact ? 14.f : 18.f) * sc, (compact ? 17.f : 19.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    theme::draw_pill(c, L.save_new_btn, sc, alpha, english ? "+ Snapshot" : "+ 新建快照", false,
                     content_focus && focus_subzone == 1 && sub_cursor == 0);
    theme::draw_pill(c, L.overwrite_btn, sc, alpha, english ? "Overwrite" : "覆盖所选", false,
                     content_focus && focus_subzone == 1 && sub_cursor == 1);
    theme::draw_pill(c, L.dup_or_undo_btn, sc, alpha, english ? "Undo [Y]" : "撤销 [Y]", undo_loadout.has_value(),
                     ctrl.phase() == LoadoutPhase::ConfirmUndo || (content_focus && focus_subzone == 1 && sub_cursor == 2));
    theme::draw_pill(c, L.del_btn, sc, alpha, english ? "Delete" : "删除", false,
                     content_focus && focus_subzone == 1 && sub_cursor == 3);

    if (loadouts.empty()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 12.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "No equipment loadouts saved. Capture Accessories & Aux Cores with '+ Snapshot'."
                       : "暂无全队装备快照。点击「+ 新建快照」记录当前全队饰品与辅助核心。");
    } else {
        for (int vis = 0; vis < L.list.visible_rows; ++vis) {
            const int idx = ctrl.scroll_top() + vis;
            if (idx >= static_cast<int>(loadouts.size())) break;
            const auto& p = loadouts[static_cast<size_t>(idx)];
            const auto r = L.list.row_rect(vis);
            const bool sel = (idx == ctrl.selected());
            const bool gold = sel && content_focus && focus_subzone == 0;
            if (gold) theme::draw_gold_focus_box(c, r, sc, alpha);
            else if (sel) theme::draw_cyan_context_box(c, r, sc, alpha);
            else theme::hline(c, r.x + 8.f * sc, r.y + r.h + 2.f * sc, r.w - 16.f * sc, 1.f * sc, theme::kHairline, alpha);

            int acc_n = 0, aux_n = 0;
            for (const auto& sl : p.slots) {
                if (!sl.item_id) continue;
                if (sl.kind == ::alvis::loadout::SlotKind::Accessory) ++acc_n;
                else ++aux_n;
            }
            c.text(r.x + 14.f * sc, r.y + 10.f * sc, (compact ? 15.5f : 17.f) * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : theme::kWhite, alpha), p.name.c_str());
            const std::string sub = (english ? "Accessories " : "饰品 ") + std::to_string(acc_n) +
                                    (english ? " · Aux Cores " : " · 辅助核心 ") + std::to_string(aux_n);
            c.text(r.x + 14.f * sc, r.y + 34.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha), sub.c_str());
        }
    }

    // Right card: live diff preview + confirm / undo
    const float rx = L.right_card.x + pad;
    const bool has_sel = !loadouts.empty() && ctrl.selected() >= 0 && ctrl.selected() < static_cast<int>(loadouts.size());
    const ::alvis::loadout::Preset* target_preset =
        (ctrl.phase() == LoadoutPhase::ConfirmUndo && undo_loadout) ? &*undo_loadout
        : has_sel ? &loadouts[static_cast<size_t>(ctrl.selected())] : nullptr;

    c.text(rx, L.right_card.y + (compact ? 14.f : 18.f) * sc, (compact ? 18.f : 20.f) * sc,
           theme::with_alpha(theme::kWhite, alpha),
           ctrl.phase() == LoadoutPhase::ConfirmUndo
               ? (english ? "Undo Last Loadout Swap" : "撤销上一次全队换装")
               : (target_preset ? target_preset->name.c_str()
                                : (english ? "Loadout Diff Preview" : "装备差异预览")));

    std::string status = ctrl.notice(english);
    uint32_t status_col = ctrl.notice_warn() ? theme::kAmber : theme::kMint;
    if (ctrl.phase() == LoadoutPhase::ConfirmApply || ctrl.phase() == LoadoutPhase::ConfirmUndo) {
        char buf[96]{};
        std::snprintf(buf, sizeof buf,
                      english ? "Confirm within %ds · Auto Alvis backup before native apply"
                              : "确认倒计时 %ds · 换装前自动滚动备份磁盘存档",
                      static_cast<int>(std::ceil(ctrl.remaining_confirm_sec(now_sec))));
        status = buf;
        status_col = theme::kGold;
    } else if (status.empty()) {
        status = ready ? (english ? "Auto-resolves worn conflicts · Single-step undo retained"
                                  : "自动解绑冲突穿戴副本 · 应用后保留单步撤销")
                       : (english ? "Read-only (enter base-game field to apply)" : "只读模式（进入本篇大地图可应用）");
        status_col = ready ? theme::kCyan : theme::kMuted;
    }
    c.text(rx, L.right_card.y + (compact ? 38.f : 44.f) * sc, 13.5f * sc, theme::with_alpha(status_col, alpha), status.c_str());

    if (target_preset) {
        const auto diff = ::alvis::loadout::diff_preset(*target_preset, equipped, stock);
        // Summary pills across scope_pills row 0
        const std::string p0 = (english ? "Equip +" : "装备 +") + std::to_string(diff.equip_count);
        const std::string p1 = (english ? "Replace " : "替换 ") + std::to_string(diff.replace_count);
        const std::string p2 = (english ? "Unequip " : "卸下 ") + std::to_string(diff.unequip_count);
        const std::string p3 = (english ? "Missing/Conflict " : "缺件/冲突 ") +
                               std::to_string(diff.missing_count) + "/" + std::to_string(diff.conflict_count);
        theme::draw_pill(c, L.scope_pills[0], sc, alpha, p0.c_str(), diff.equip_count > 0, false);
        theme::draw_pill(c, L.scope_pills[1], sc, alpha, p1.c_str(), diff.replace_count > 0, false);
        theme::draw_pill(c, L.scope_pills[2], sc, alpha, p2.c_str(), false, false);
        theme::draw_pill(c, L.scope_pills[3], sc, alpha, p3.c_str(), diff.missing_count + diff.conflict_count > 0, false);

        theme::fill_rect(c, L.detail_list.viewport, 0x08172BD0u, 0x051020D8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        if (diff.changes.empty()) {
            c.text(L.detail_list.viewport.x + 12.f * sc, L.detail_list.viewport.y + 12.f * sc, 14.5f * sc,
                   theme::with_alpha(theme::kMint, alpha),
                   english ? "All slots already match this loadout snapshot." : "当前全队饰品与辅助核心已与该快照完全一致。");
        } else {
            for (int vis = 0; vis < L.detail_list.visible_rows; ++vis) {
                const int idx = ctrl.diff_scroll() + vis;
                if (idx >= static_cast<int>(diff.changes.size())) break;
                const auto& ch = diff.changes[static_cast<size_t>(idx)];
                const auto rr = L.detail_list.row_rect(vis);
                const std::string who = resolve_owner_name(db, live, ch.owner_id, english);
                const std::string from_n = resolve_item_name(catalog, ch.current_item_id, english);
                const std::string to_n = resolve_item_name(catalog, ch.target_item_id, english);
                std::string line = who + " #" + std::to_string(ch.slot_index + 1) + " : " + from_n + " -> " + to_n;
                uint32_t col = theme::kWhite;
                if (ch.diff == ::alvis::loadout::DiffKind::Missing) {
                    line += english ? " [MISSING]" : " [缺件跳过]";
                    col = theme::kCoral;
                } else if (ch.conflict_owner_id) {
                    line += (english ? " [from " : " [调自 ") +
                            resolve_owner_name(db, live, ch.conflict_owner_id, english) + "]";
                    col = theme::kAmber;
                } else if (ch.diff == ::alvis::loadout::DiffKind::Equip) {
                    col = theme::kMint;
                }
                c.text(rr.x + 10.f * sc, rr.y + 4.f * sc, 13.5f * sc, theme::with_alpha(col, alpha), line.c_str());
            }
        }
    }

    if (ctrl.phase() == LoadoutPhase::ConfirmApply || ctrl.phase() == LoadoutPhase::ConfirmUndo) {
        theme::draw_pill(c, L.primary_btn, sc, alpha,
                         ctrl.phase() == LoadoutPhase::ConfirmUndo
                             ? (english ? "Confirm Undo [A]" : "确认撤销换装 [A]")
                             : (english ? "Confirm Apply [A]" : "确认一键换装 [A]"),
                         true, true);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false, false);
    } else {
        theme::draw_pill(c, L.primary_btn, sc, alpha, english ? "Apply Loadout [A]" : "一键应用快照 [A]",
                         has_sel && ready, content_focus && focus_subzone == 2 && sub_cursor == 0);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Undo Last Swap [Y]" : "单步撤销上次换装 [Y]",
                         undo_loadout.has_value() && ready, content_focus && focus_subzone == 2 && sub_cursor == 1);
    }
}

}  // namespace detail

inline void draw_presets_workspace(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& workspace, float sc, bool compact,
                                   float alpha, const shell::ShellController& shell_ctrl, const PresetsViewData& data,
                                   const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                   double now_sec, bool english, const ui::WilayAtlas* face,
                                   const ui::WilayAtlas* mnu_face) {
    // Sub-tab bar: Dynamic Party Presets | Team Equipment Loadouts
    for (int i = 0; i < kPresetsSubTabCount; ++i) {
        const auto r = compute_presets_subtab_pill(workspace, i, sc, compact);
        const bool active = (static_cast<int>(data.subtab) == i);
        theme::draw_pill(c, r, sc, alpha, presets_subtab_label(static_cast<PresetsSubTab>(i), english), active, false);
    }

    const Rect2D body = presets_subtab_body(workspace, sc, compact);
    static const PartyPresetsController kDefParty{};
    static const PartyPresetLiveGate kDefGate{};
    static const LoadoutPresetsController kDefLoadout{};
    static const std::vector<::alvis::loadout::Preset> kDefLoadouts{};
    static const std::vector<::alvis::loadout::EquippedSlot> kDefEquip{};
    static const ::alvis::bag::Holdings kDefStock{};
    static const std::optional<::alvis::loadout::Preset> kDefUndo{};

    if (data.subtab == PresetsSubTab::PartyPresets) {
        detail::draw_party_presets_view(c, body, sc, compact, alpha, shell_ctrl,
                                        data.party_ctrl ? *data.party_ctrl : kDefParty,
                                        data.party_gate ? *data.party_gate : kDefGate, live, db, now_sec, english, face,
                                        mnu_face, data.focus_subzone, data.sub_cursor);
    } else {
        detail::draw_team_loadouts_view(c, body, sc, compact, alpha, shell_ctrl,
                                        data.loadout_ctrl ? *data.loadout_ctrl : kDefLoadout,
                                        data.loadouts ? *data.loadouts : kDefLoadouts,
                                        data.equipped_slots ? *data.equipped_slots : kDefEquip, data.catalog,
                                        data.stock ? *data.stock : kDefStock,
                                        data.undo_loadout ? *data.undo_loadout : kDefUndo, data.loadout_ready, live, db,
                                        now_sec, english, data.focus_subzone, data.sub_cursor);
    }
}

}  // namespace xc2::alvis::presets_ui
