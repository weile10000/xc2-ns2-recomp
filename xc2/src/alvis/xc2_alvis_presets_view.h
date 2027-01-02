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

inline const party_presets::Driver* find_preset_driver(const party_presets::Preset& p, uint16_t driver_id) {
    for (const auto& d : p.drivers) {
        if (d.id == driver_id) return &d;
    }
    return nullptr;
}

// Draws F2 Save Manager style horizontal 3-group active party snapshot (Gold Driver + up to 3 Cyan Blades per group).
inline void draw_f2_party_snapshot_strip(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& area, float sc, float alpha,
                                         const party_presets::Preset& p, bool selected, const ui::WilayAtlas* face,
                                         const ui::WilayAtlas* mnu_face) {
    struct Group {
        uint16_t driver_id = 0;
        std::array<uint16_t, 3> blades{};
        int blade_cnt = 0;
    };
    Group groups[3]{};
    int grp_cnt = 0;
    for (size_t gi = 0; gi < 3u; ++gi) {
        const uint16_t did = p.members[gi];
        if (!did) continue;
        Group g{};
        g.driver_id = did;
        if (const auto* pd = find_preset_driver(p, did)) {
            for (size_t bi = 0; bi < 3u; ++bi) {
                if (pd->blades[bi]) g.blades[static_cast<size_t>(g.blade_cnt++)] = pd->blades[bi];
            }
        }
        groups[grp_cnt++] = g;
    }
    if (grp_cnt == 0) return;

    constexpr float kBaseDrv = 44.f;
    constexpr float kBaseBld = 32.f;
    constexpr float kBaseInGap = 3.5f;
    constexpr float kBaseBldGap = 2.5f;
    constexpr float kBaseGrpGap = 10.f;

    float raw_w = 0.f;
    for (int g = 0; g < grp_cnt; ++g) {
        if (g > 0) raw_w += kBaseGrpGap;
        raw_w += kBaseDrv;
        if (groups[g].blade_cnt > 0) {
            raw_w += kBaseInGap + static_cast<float>(groups[g].blade_cnt) * kBaseBld +
                     static_cast<float>(groups[g].blade_cnt - 1) * kBaseBldGap;
        }
    }
    const float max_w = (std::max)(120.f * sc, area.w);
    const float max_h = (std::max)(28.f * sc, area.h);
    float fit_k = 1.0f;
    if (raw_w * sc > max_w && raw_w > 0.f) fit_k = (std::min)(fit_k, max_w / (raw_w * sc));
    if (kBaseDrv * sc > max_h) fit_k = (std::min)(fit_k, max_h / (kBaseDrv * sc));
    fit_k = std::clamp(fit_k, 0.55f, 1.0f);

    const float ps = sc * fit_k;
    const float drv_sz = kBaseDrv * ps;
    const float bld_sz = kBaseBld * ps;
    const float in_gap = kBaseInGap * ps;
    const float bld_gap = kBaseBldGap * ps;
    const float grp_gap = kBaseGrpGap * ps;

    float px = area.x;
    const float py = area.y + (area.h - drv_sz) * 0.5f;
    const float bld_y = py + (drv_sz - bld_sz);
    const uint32_t drv_border = selected ? 0xFFE082FFu : 0xF5C862DDu;
    const uint32_t bld_border = selected ? 0x6BE7F8FFu : 0x4EAAC8CCu;

    for (int g = 0; g < grp_cnt; ++g) {
        if (g > 0) {
            theme::fill_rect(c, {px + grp_gap * 0.5f - 0.6f * sc, py + 5.f * ps, 1.2f * sc, drv_sz - 10.f * ps},
                             0x5CE1E677u, 0x5CE1E622u, alpha * 0.7f, 0u, 0.5f * sc, 0.f);
            px += grp_gap;
        }
        theme::draw_portrait(c, face, mnu_face, groups[g].driver_id, {px, py, drv_sz, drv_sz}, sc, alpha, drv_border);
        px += drv_sz;
        if (groups[g].blade_cnt > 0) px += in_gap;
        for (int b = 0; b < groups[g].blade_cnt; ++b) {
            theme::draw_portrait(c, face, mnu_face, groups[g].blades[static_cast<size_t>(b)],
                                 {px, bld_y, bld_sz, bld_sz}, sc, alpha, bld_border);
            px += bld_sz;
            if (b + 1 < groups[g].blade_cnt) px += bld_gap;
        }
    }
}

inline void draw_party_presets_view(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, float sc, bool compact,
                                    float alpha, const shell::ShellController& shell_ctrl,
                                    const PartyPresetsController& ctrl, const PartyPresetLiveGate& gate,
                                    const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                    const ::alvis::bag::Catalog* catalog, double now_sec, bool english,
                                    const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face,
                                    int focus_subzone = 0, int sub_cursor = 0) {
    const auto L = compute_presets_layout(body, sc, compact);
    const float pad = (compact ? 14.f : 18.f) * sc;
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();

    theme::draw_card(c, L.left_card, sc, alpha, true);
    theme::draw_card(c, L.right_card, sc, alpha, true);

    // Left card header + save-root isolation badge
    const auto& book = ctrl.book();
    const std::string lhdr = (english ? "Party Snapshots (" : "队伍快照库（") +
                             std::to_string(book.size()) + (english ? ")" : "）");
    c.text(L.left_card.x + pad, L.left_card.y + (compact ? 12.f : 16.f) * sc, (compact ? 17.f : 18.5f) * sc,
           theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    const char* iso_badge = english ? "Save-Root Isolated · F2 Style" : "按存档根隔离 · 可视化阵容快照";
    float ibw = 0.f, ibh = 0.f;
    c.measure_text(12.f * sc, iso_badge, &ibw, &ibh);
    c.text(L.left_card.x + L.left_card.w - pad - ibw, L.left_card.y + (compact ? 15.f : 19.f) * sc, 12.f * sc,
           theme::with_alpha(theme::kCyan, alpha), iso_badge);

    // Left toolbar buttons
    const bool has_sel = !book.empty() && ctrl.selected() >= 0 && ctrl.selected() < static_cast<int>(book.size());
    theme::draw_pill(c, L.save_new_btn, sc, alpha, english ? "+ Save Current" : "+ 保存当前队伍", false,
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
        c.text(L.list.viewport.x, L.list.viewport.y + 16.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "No saved party snapshots. Click '+ Save Current' to capture live party."
                       : "暂无队伍快照。点击上方「+ 保存当前队伍」即可保存当前出战/待命/异刃/装备配置。");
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
                theme::fill_rect(c, r, 0x12304AE4u, 0x0A1C30E4u, alpha, theme::kCyan, 8.f * sc, 1.6f * sc);
            } else {
                theme::fill_rect(c, r, 0x091627CCu, 0x06101ED4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
            }

            // Card Top Bar: "01 · Name" + compact meta badges
            char num_buf[16]{};
            std::snprintf(num_buf, sizeof num_buf, "%02d", idx + 1);
            const std::string title = std::string(num_buf) + " · " + p.name;
            c.text(r.x + 12.f * sc, r.y + 7.f * sc, (compact ? 14.5f : 16.f) * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : sel ? theme::kWhite : 0xD8ECFAFFu, alpha),
                   title.c_str());

            int reserve_cnt = 0;
            for (size_t mi = 3; mi < p.members.size(); ++mi) if (p.members[mi]) ++reserve_cnt;
            int pouch_cnt = 0;
            for (const auto& d : p.drivers) for (uint16_t pid : d.pouch) if (pid) ++pouch_cnt;

            std::string badges;
            if (reserve_cnt > 0) badges += (english ? "+" : "+") + std::to_string(reserve_cnt) + (english ? " Res" : " 待命");
            if (!p.equipment.empty()) {
                if (!badges.empty()) badges += " · ";
                badges += (english ? "Gear " : "装备 ") + std::to_string(p.equipment.size());
            }
            if (!p.look.empty()) {
                if (!badges.empty()) badges += " · ";
                badges += english ? "Look" : "外观";
            }
            if (pouch_cnt > 0) {
                if (!badges.empty()) badges += " · ";
                badges += (english ? "Pouch " : "收纳 ") + std::to_string(pouch_cnt);
            }
            if (!badges.empty()) {
                float bw = 0.f, bh = 0.f;
                c.measure_text(12.f * sc, badges.c_str(), &bw, &bh);
                c.text(r.x + r.w - 12.f * sc - bw, r.y + 9.f * sc, 12.f * sc,
                       theme::with_alpha(sel ? theme::kCyan : theme::kMuted, alpha), badges.c_str());
            }

            // Card Core: F2 Save Manager style 3-group Active Party Visual Snapshot (Driver + 3 Blades each)
            const float strip_y = r.y + (compact ? 30.f : 34.f) * sc;
            const float strip_h = (std::max)(34.f * sc, r.y + r.h - strip_y - 8.f * sc);
            draw_f2_party_snapshot_strip(c, {r.x + 12.f * sc, strip_y, r.w - 24.f * sc, strip_h},
                                         sc, alpha, p, sel, face, mnu_face);
        }

        // Scrollbar rail on left snapshot list
        const auto thumb = ui::sdf::compute_scrollbar_thumb(L.list.viewport.y, L.list.viewport.h, L.list.visible_rows,
                                                            static_cast<int>(book.size()), ctrl.scroll_top(), 24.f * sc);
        if (thumb.visible) {
            const float sx = L.list.viewport.x + L.list.viewport.w + 3.f * sc;
            theme::fill_rect(c, {sx, L.list.viewport.y, 4.f * sc, L.list.viewport.h}, 0x223E5A66u, 0x223E5A66u, alpha);
            theme::fill_rect(c, {sx, thumb.y, 4.f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
        }
    }

    // Right card content by phase
    const float rx = L.right_card.x + pad;
    const float rw = L.right_card.w - pad * 2.f;

    if (!has_sel) {
        c.text(rx, L.right_card.y + pad, 19.f * sc, theme::with_alpha(theme::kCyan, alpha),
               english ? "Selected Party Details" : "队伍快照详情");
        c.text(rx, L.right_card.y + pad + 38.f * sc, 14.5f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Left side displays visual Driver + Blade snapshots like F2 Saves."
                       : "左侧像 F2 存档一样直观展示每套预设的 3 组出战御刃者与异刃头像快照。");
        c.text(rx, L.right_card.y + pad + 66.f * sc, 14.5f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Select any snapshot to inspect members, gear, looks, and choose what to restore."
                       : "选中任意快照即可在右侧查看详细阵容、装备与外观，并按需勾选恢复范围。");
        c.text(rx, L.right_card.y + pad + 100.f * sc, 14.f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Consumables (Pouch / Chips) always require separate confirmation; interrupts never roll back."
                       : "消耗品（收纳包/晶片）需独立二次确认；中途中断绝不回滚已执行项并如实报告。");
        return;
    }

    const auto& p = book[static_cast<size_t>(ctrl.selected())];
    const auto phase = ctrl.phase();

    // Right card top title + View Toggle (Browse only)
    std::string rhdr = p.name;
    if (phase == PartyPresetPhase::Review) rhdr += english ? " · Pre-check" : " · 恢复预检";
    else if (phase == PartyPresetPhase::SpendConfirm) rhdr += english ? " · Confirm Spend" : " · 消耗品确认";
    else if (phase == PartyPresetPhase::Running) rhdr += english ? " · Applying..." : " · 正在应用...";
    else if (phase == PartyPresetPhase::Report) rhdr += english ? " · Report" : " · 执行报告";
    c.text(rx, L.right_card.y + (compact ? 12.f : 16.f) * sc, (compact ? 17.5f : 19.5f) * sc,
           theme::with_alpha(phase == PartyPresetPhase::SpendConfirm ? theme::kAmber : theme::kWhite, alpha), rhdr.c_str());

    if (phase == PartyPresetPhase::Browse) {
        theme::draw_pill(c, L.detail_toggle_btn, sc, alpha,
                         ctrl.show_gear_detail() ? (english ? "View: Squad" : "切回阵容图")
                                                 : (english ? "View: Gear/Arts" : "查看装备明细"),
                         ctrl.show_gear_detail(), false);
    }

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
                       ? (english ? "● Live field ready · Select scopes below and press [A] to preview restore"
                                  : "● 本篇大地图就绪 · 下方勾选恢复范围后按 [A] 预检恢复")
                       : (english ? "○ Read-only preview (requires editable base-game field)"
                                  : "○ 只读预览（恢复需在本篇大地图自由探索状态）");
        sub_col = (gate.in_game && !gate.menu_open && gate.epoch) ? theme::kMint : theme::kMuted;
    }
    c.text(rx, L.right_card.y + (compact ? 38.f : 44.f) * sc, 13.f * sc, theme::with_alpha(sub_col, alpha), sub_line.c_str());

    // Middle Details Viewport: Visual Squad Cards in Browse (default) OR Gear/Review/Report list
    const bool show_visual_squad =
        (phase == PartyPresetPhase::Browse && !ctrl.show_gear_detail());

    if (show_visual_squad) {
        const Rect2D va = L.visual_detail_area;
        const float gap_m = (compact ? 6.f : 8.f) * sc;
        const float res_h = (compact ? 42.f : 48.f) * sc;
        const float row_h = (std::max)(48.f * sc, (va.h - res_h - gap_m * 3.f) / 3.f);

        for (int mi = 0; mi < 3; ++mi) {
            const Rect2D mr{va.x, va.y + static_cast<float>(mi) * (row_h + gap_m), va.w, row_h};
            const uint16_t did = p.members[static_cast<size_t>(mi)];
            theme::fill_rect(c, mr, did ? 0x0B1F36D8u : 0x071222B0u, did ? 0x071426E0u : 0x050D1AB8u, alpha,
                             (mi == 0 && did) ? theme::kGold : theme::kHairline, 8.f * sc, (mi == 0 && did) ? 1.3f * sc : 1.0f * sc);
            if (!did) {
                c.text(mr.x + 12.f * sc, mr.y + (mr.h - 14.f * sc) * 0.5f, 14.f * sc,
                       theme::with_alpha(theme::kDim, alpha),
                       english ? "(Empty Active Slot)" : "（空出战槽位）");
                continue;
            }
            const auto* pd = find_preset_driver(p, did);
            const float dsz = (std::min)(mr.h - 14.f * sc, 42.f * sc);
            theme::draw_portrait(c, face, mnu_face, did, {mr.x + 10.f * sc, mr.y + (mr.h - dsz) * 0.5f, dsz, dsz},
                                 sc, alpha, mi == 0 ? theme::kGold : theme::kCyanSoft);

            const float info_x = mr.x + 18.f * sc + dsz;
            const std::string dname = resolve_owner_name(db, live, did, english) +
                                      (mi == 0 ? (english ? " ★ Lead" : " ★ 队长") : "");
            c.text(info_x, mr.y + 7.f * sc, 14.5f * sc,
                   theme::with_alpha(mi == 0 ? theme::kGoldBright : theme::kWhite, alpha), dname.c_str());

            // Count accessories / aux / pouch for this Driver + engaged Blades
            int acc_c = 0, aux_c = 0, pch_c = 0;
            for (const auto& sl : p.equipment) {
                if (!sl.item_id) continue;
                if (sl.owner_id == did && sl.kind == ::alvis::loadout::SlotKind::Accessory) ++acc_c;
                if (pd && sl.kind == ::alvis::loadout::SlotKind::AuxCore) {
                    for (int bi = 0; bi < 3; ++bi) if (pd->blades[static_cast<size_t>(bi)] == sl.owner_id) ++aux_c;
                }
            }
            if (pd) for (uint16_t pid : pd->pouch) if (pid) ++pch_c;
            const std::string meta = (english ? "Acc " : "饰品 ") + std::to_string(acc_c) +
                                     (english ? " · Aux " : " · 辅核 ") + std::to_string(aux_c) +
                                     (english ? " · Pouch " : " · 收纳 ") + std::to_string(pch_c);
            c.text(info_x, mr.y + mr.h - 21.f * sc, 11.5f * sc, theme::with_alpha(theme::kMuted, alpha), meta.c_str());

            // Right half of member card: 3 Blade chips (mini portrait + real localized name)
            if (pd) {
                const float bx0 = mr.x + mr.w * 0.44f;
                const float bw_all = mr.x + mr.w - bx0 - 8.f * sc;
                const float bgap = 5.f * sc;
                const float chip_w = (bw_all - bgap * 2.f) / 3.f;
                const float chip_h = mr.h - 14.f * sc;
                const float bsz = (std::min)(chip_h - 8.f * sc, 28.f * sc);
                for (int bi = 0; bi < 3; ++bi) {
                    const uint16_t bid = pd->blades[static_cast<size_t>(bi)];
                    const Rect2D br{bx0 + static_cast<float>(bi) * (chip_w + bgap), mr.y + 7.f * sc, chip_w, chip_h};
                    const bool is_lead_b = (bid != 0 && bi == static_cast<int>(pd->lead));
                    theme::fill_rect(c, br, bid ? 0x0E253FD0u : 0x06101E90u, bid ? 0x08162AD8u : 0x040B1590u, alpha,
                                     is_lead_b ? theme::kGold : (bid ? theme::kCyanSoft : theme::kHairline), 5.f * sc, 1.0f * sc);
                    if (!bid) {
                        c.text(br.x + 8.f * sc, br.y + (br.h - 12.f * sc) * 0.5f, 12.f * sc,
                               theme::with_alpha(theme::kDim, alpha), "-");
                        continue;
                    }
                    theme::draw_portrait(c, face, mnu_face, bid, {br.x + 4.f * sc, br.y + (br.h - bsz) * 0.5f, bsz, bsz},
                                         sc, alpha, is_lead_b ? theme::kGold : theme::kCyanSoft);
                    const float btx = br.x + 8.f * sc + bsz;
                    const float btw = (std::max)(20.f * sc, br.x + br.w - btx - 4.f * sc);
                    const std::string bnm = ui::sdf::truncate_text(
                        resolve_owner_name(db, live, bid, english), btw,
                        [&](const std::string& s) { return ui::sdf::text_width(c, 12.f * sc, s.c_str()); });
                    c.text(btx, br.y + (is_lead_b ? 5.f : (br.h - 13.f * sc) * 0.5f), 12.f * sc,
                           theme::with_alpha(is_lead_b ? theme::kGoldBright : theme::kWhite, alpha), bnm.c_str());
                    if (is_lead_b) {
                        c.text(btx, br.y + br.h - 17.f * sc, 10.5f * sc, theme::with_alpha(theme::kGold, alpha),
                               english ? "Lead" : "首发");
                    }
                }
            }
        }

        // Bottom strip inside visual detail area: Reserve members portraits + Looks summary
        const Rect2D res_box{va.x, va.y + 3.f * (row_h + gap_m), va.w, res_h};
        theme::fill_rect(c, res_box, 0x081629C8u, 0x050F1ED0u, alpha, theme::kHairline, 7.f * sc, 1.0f * sc);
        float rx_cur = res_box.x + 10.f * sc;
        const char* res_lbl = english ? "Reserve:" : "待命成员：";
        c.text(rx_cur, res_box.y + (res_box.h - 13.f * sc) * 0.5f, 13.f * sc, theme::with_alpha(theme::kDim, alpha), res_lbl);
        float rlw = 0.f, rlh = 0.f;
        c.measure_text(13.f * sc, res_lbl, &rlw, &rlh);
        rx_cur += rlw + 8.f * sc;
        const float rsz = res_box.h - 12.f * sc;
        int shown_res = 0;
        for (size_t mi = 3; mi < p.members.size(); ++mi) {
            if (!p.members[mi]) continue;
            theme::draw_portrait(c, face, mnu_face, p.members[mi], {rx_cur, res_box.y + 6.f * sc, rsz, rsz}, sc, alpha,
                                 theme::kCyanSoft);
            rx_cur += rsz + 5.f * sc;
            ++shown_res;
        }
        if (shown_res == 0) {
            c.text(rx_cur, res_box.y + (res_box.h - 13.f * sc) * 0.5f, 13.f * sc, theme::with_alpha(theme::kDim, alpha),
                   english ? "None" : "无");
        }
        const std::string look_s = (english ? "Gear " : "装备 ") + std::to_string(p.equipment.size()) +
                                   (english ? " · Looks " : " · 外观 ") + std::to_string(p.look.size());
        float lkw = 0.f, lkh = 0.f;
        c.measure_text(12.5f * sc, look_s.c_str(), &lkw, &lkh);
        c.text(res_box.x + res_box.w - 10.f * sc - lkw, res_box.y + (res_box.h - lkh) * 0.5f, 12.5f * sc,
               theme::with_alpha(theme::kCyan, alpha), look_s.c_str());
    } else {
        // Structured text list: Gear/Arts Detail OR ConfirmOverwrite/Delete OR Review/SpendConfirm/Running/Report
        theme::fill_rect(c, L.detail_list.viewport, 0x08172BD0u, 0x051020D8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        std::vector<std::pair<std::string, uint32_t>> lines;

        if (phase == PartyPresetPhase::Browse || phase == PartyPresetPhase::ConfirmOverwrite ||
            phase == PartyPresetPhase::ConfirmDelete) {
            if (phase == PartyPresetPhase::ConfirmOverwrite) {
                lines.push_back({english ? "CONFIRM: Overwrite this snapshot with current live party?"
                                         : "确认：用当前实时队伍覆盖该预设快照？",
                                 theme::kGoldBright});
            } else if (phase == PartyPresetPhase::ConfirmDelete) {
                lines.push_back({english ? "CONFIRM: Permanently delete this preset from library?"
                                         : "确认：永久删除该队伍预设？（不可撤销）",
                                 theme::kCoral});
            }
            for (const auto& d : p.drivers) {
                std::string dl = resolve_owner_name(db, live, d.id, english) + " : ";
                int cnt = 0;
                for (int b = 0; b < 3; ++b) {
                    if (!d.blades[static_cast<size_t>(b)]) continue;
                    if (cnt++ > 0) dl += " / ";
                    dl += resolve_owner_name(db, live, d.blades[static_cast<size_t>(b)], english);
                }
                if (cnt == 0) dl += english ? "(no blades)" : "（无异刃）";
                lines.push_back({dl, theme::kWhite});
                // Accessories & Pouches for this driver
                std::string acc_s;
                for (const auto& sl : p.equipment) {
                    if (sl.owner_id == d.id && sl.kind == ::alvis::loadout::SlotKind::Accessory && sl.item_id) {
                        if (!acc_s.empty()) acc_s += " · ";
                        acc_s += resolve_item_name(catalog, sl.item_id, english);
                    }
                }
                if (!acc_s.empty()) {
                    lines.push_back({(english ? "  Acc: " : "  饰品：") + acc_s, theme::kCyan});
                }
                std::string pch_s;
                for (uint16_t pid : d.pouch) {
                    if (!pid) continue;
                    if (!pch_s.empty()) pch_s += " · ";
                    pch_s += resolve_item_name(catalog, pid, english);
                }
                if (!pch_s.empty()) {
                    lines.push_back({(english ? "  Pouch: " : "  收纳包：") + pch_s, theme::kMint});
                }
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
                    lines.push_back({kind + " · " + resolve_owner_name(db, live, u.owner, english) + " · " +
                                         resolve_item_name(catalog, u.item, english) +
                                         (english ? " (owned " : "（持有 ") + std::to_string(u.count) +
                                         (english ? ")" : "）"),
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
            const std::string fit_ln = ui::sdf::truncate_text(
                lines[static_cast<size_t>(idx)].first, rr.w - 20.f * sc,
                [&](const std::string& s) { return ui::sdf::text_width(c, 13.f * sc, s.c_str()); });
            c.text(rr.x + 10.f * sc, rr.y + 4.f * sc, 13.f * sc,
                   theme::with_alpha(lines[static_cast<size_t>(idx)].second, alpha), fit_ln.c_str());
        }
    }

    // Scope section label + 2x2 restore scope toggles
    c.text(rx, L.scope_pills[0].y - 18.f * sc, 12.f * sc, theme::with_alpha(theme::kDim, alpha),
           english ? "Restore Scope (toggle what to apply):" : "勾选本次恢复范围（支持部分恢复）：");
    const auto& sc_cfg = ctrl.scope();
    const bool flags[4] = {sc_cfg.party, sc_cfg.gear, sc_cfg.appearance, sc_cfg.forms};
    const char* s_zh[4] = {"队伍 / 异刃 / 武技", "饰品与辅助核心", "外观与幻化", "焰光 / 联动形态"};
    const char* s_en[4] = {"Party / Blades / Arts", "Accessories & Aux", "Outfits & Skins", "Aegis & Forms"};
    for (int i = 0; i < 4; ++i) {
        const std::string lbl = std::string(flags[i] ? "[✓] " : "[ ] ") + (english ? s_en[i] : s_zh[i]);
        theme::draw_pill(c, L.scope_pills[static_cast<size_t>(i)], sc, alpha, lbl.c_str(), flags[i],
                         content_focus && focus_subzone == 2 && sub_cursor == i);
    }

    // Bottom buttons on right card
    if (phase == PartyPresetPhase::Browse) {
        theme::draw_pill(c, L.primary_btn, sc, alpha, english ? "Preview & Restore [A]" : "预检并恢复所选 [A]", true,
                         content_focus && focus_subzone == 2 && sub_cursor == 4);
        theme::draw_pill(c, L.cancel_btn, sc, alpha, english ? "Nav Rail [B]" : "返回导航 [B]", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 5);
        c.text(rx, L.pouch_btn.y - 16.f * sc, 11.5f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Consumables (separate 2nd confirmation):" : "消耗道具恢复（需独立二次确认）：");
        theme::draw_pill(c, L.pouch_btn, sc, alpha, english ? "Pouch Items" : "恢复收纳包", false,
                         content_focus && focus_subzone == 2 && sub_cursor == 6);
        theme::draw_pill(c, L.chip_btn, sc, alpha, english ? "Core Chips" : "恢复核心晶片", false,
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
                                        data.party_gate ? *data.party_gate : kDefGate, live, db, data.catalog, now_sec,
                                        english, face, mnu_face, data.focus_subzone, data.sub_cursor);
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
