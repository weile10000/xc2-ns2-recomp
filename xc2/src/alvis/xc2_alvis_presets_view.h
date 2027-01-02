// SPDX-License-Identifier: GPL-3.0-or-later
// Pure read-only Fusion V1 renderer for Alvis Presets Center (F2-Save-style 17 fixed slots):
//   - Left: Pinned Slot 00 (Auto-Backup Before Switch) + 16 Manual Slots (01..16) with F2 visual
//     3-group Driver/Blade snapshot strips, scenario tag chips, lock badges & empty slot prompts.
//   - Right: Spacious Live-Diff Inspector highlighting changed/missing members & gear in real time,
//     toggleable to full itemized breakdown, with a single sleek bottom action bar.
//   - Centered Modal Overlays: Save/Rename+Tag Dialog, Load Confirmation (with vector checkboxes,
//     maximize-load skipped list, and default-OFF opt-in consumables), SpendConfirm, Delete, Running/Report.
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
    int focus_subzone = 0;  // 0=slot list, 1=right action bar (0..4)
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

inline std::string resolve_item_name(const ::alvis::bag::Catalog* catalog, const guide::world::Index* db,
                                     uint32_t item_id, bool en) {
    if (!item_id) return en ? "Empty" : "空位";
    if (catalog) {
        if (auto it = catalog->find(item_id); it != catalog->end()) {
            return it->second.name.get(en);
        }
    }
    if (db) {
        if (auto it = db->shops.pouch_items.find(item_id); it != db->shops.pouch_items.end()) {
            return it->second.name.get(en);
        }
        if (auto it = db->shops.chips.find(item_id); it != db->shops.chips.end()) {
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

// Draws a crisp vector checkbox + label (never relies on Unicode checkmark glyphs missing from SDF font).
inline void draw_vector_checkbox(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& r, float sc, float alpha,
                                 const char* label, bool checked, bool focused, bool warn_style = false) {
    const uint32_t bg_top = focused ? 0x2B4466ECu : checked ? (warn_style ? 0x3D2C12DCu : 0x123250DCu) : 0x0A182AC8u;
    const uint32_t bg_bot = focused ? 0x1A2C46ECu : checked ? (warn_style ? 0x24190AE4u : 0x0B2138E4u) : 0x06101ED0u;
    const uint32_t border = focused ? theme::kGoldBright
                                    : checked ? (warn_style ? theme::kAmber : theme::kCyan) : theme::kHairline;
    theme::fill_rect(c, r, bg_top, bg_bot, alpha, border, 6.f * sc, focused ? 1.8f * sc : 1.1f * sc);

    const float box_sz = 14.f * sc;
    const float bx = r.x + 10.f * sc;
    const float by = r.y + (r.h - box_sz) * 0.5f;
    theme::fill_rect(c, {bx, by, box_sz, box_sz}, 0x05101EE8u, 0x030B16F0u, alpha,
                     checked ? (warn_style ? theme::kAmber : theme::kCyan) : theme::kMuted, 3.f * sc, 1.3f * sc);
    if (checked) {
        const float pad = 3.f * sc;
        const uint32_t fill = warn_style ? theme::kGoldBright : theme::kCyan;
        theme::fill_rect(c, {bx + pad, by + pad, box_sz - 2.f * pad, box_sz - 2.f * pad},
                         fill, fill, alpha, 0u, 1.5f * sc, 0.f);
    }

    const float tx = bx + box_sz + 8.f * sc;
    const float max_w = (std::max)(20.f * sc, r.x + r.w - tx - 8.f * sc);
    const std::string fit = ui::sdf::truncate_text(
        label ? label : "", max_w, [&](const std::string& s) { return ui::sdf::text_width(c, 13.f * sc, s.c_str()); });
    float tw = 0.f, th = 0.f;
    c.measure_text(13.f * sc, fit.c_str(), &tw, &th);
    const uint32_t txt_col = focused ? theme::kGoldBright
                                     : checked ? (warn_style ? theme::kAmber : theme::kWhite) : theme::kMuted;
    c.text(tx, r.y + (r.h - th) * 0.5f, 13.f * sc, theme::with_alpha(txt_col, alpha), fit.c_str());
}

// Draws F2 Save Manager style horizontal 3-group active party snapshot (Gold Driver + up to 3 Cyan Blades per group).
inline void draw_f2_party_snapshot_strip(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& area, float sc, float alpha,
                                         const std::array<uint16_t, 3>& active_drivers,
                                         const std::array<std::array<uint16_t, 3>, 3>& active_blades, bool selected,
                                         const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face) {
    struct Group {
        uint16_t driver_id = 0;
        std::array<uint16_t, 3> blades{};
        int blade_cnt = 0;
    };
    Group groups[3]{};
    int grp_cnt = 0;
    for (size_t gi = 0; gi < 3u; ++gi) {
        const uint16_t did = active_drivers[gi];
        if (!did) continue;
        Group g{};
        g.driver_id = did;
        for (size_t bi = 0; bi < 3u; ++bi) {
            if (active_blades[gi][bi]) g.blades[static_cast<size_t>(g.blade_cnt++)] = active_blades[gi][bi];
        }
        groups[grp_cnt++] = g;
    }
    if (grp_cnt == 0) return;

    constexpr float kBaseDrv = 40.f;
    constexpr float kBaseBld = 29.f;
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
    const float max_h = (std::max)(26.f * sc, area.h);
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
            theme::fill_rect(c, {px + grp_gap * 0.5f - 0.6f * sc, py + 4.f * ps, 1.2f * sc, drv_sz - 8.f * ps},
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

inline void draw_preset_strip(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& area, float sc, float alpha,
                              const party_presets::Preset& p, bool selected, const ui::WilayAtlas* face,
                              const ui::WilayAtlas* mnu_face) {
    std::array<uint16_t, 3> drv{};
    std::array<std::array<uint16_t, 3>, 3> bld{};
    for (size_t i = 0; i < 3u; ++i) {
        drv[i] = p.members[i];
        if (drv[i]) {
            if (const auto* pd = find_preset_driver(p, drv[i])) {
                for (size_t bi = 0; bi < 3u; ++bi) bld[i][bi] = pd->blades[bi];
            }
        }
    }
    draw_f2_party_snapshot_strip(c, area, sc, alpha, drv, bld, selected, face, mnu_face);
}

inline void draw_live_strip(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& area, float sc, float alpha,
                            const codex::LiveProgressSnapshot& live, bool selected, const ui::WilayAtlas* face,
                            const ui::WilayAtlas* mnu_face) {
    std::array<uint16_t, 3> drv{};
    std::array<std::array<uint16_t, 3>, 3> bld{};
    for (size_t i = 0; i < 3u; ++i) {
        drv[i] = live.roster.members[i];
        if (drv[i]) {
            if (drv[i] < live.roster.gear.size()) {
                for (size_t bi = 0; bi < 3u; ++bi) bld[i][bi] = live.roster.gear[drv[i]].blades[bi];
            } else if (auto it = live.driver_status.find(drv[i]); it != live.driver_status.end()) {
                bld[i] = it->second.blades;
            }
        }
    }
    draw_f2_party_snapshot_strip(c, area, sc, alpha, drv, bld, selected, face, mnu_face);
}

inline std::string format_progress_stamp(const SlotMeta& m, bool english) {
    std::string out;
    if (m.chapter > 0) {
        if (m.ng_plus) out += english ? "NG+ " : "二周目 ";
        out += (english ? "Ch." : "第") + std::to_string(m.chapter) + (english ? "" : "章");
    }
    if (!m.saved_at.empty()) {
        if (!out.empty()) out += " · ";
        out += m.saved_at;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Centered Modal Overlay Renderer (SaveDialog / Review / SpendConfirm / Delete / Running / Report)
// ---------------------------------------------------------------------------

inline void draw_presets_modal(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& body, const PresetsLayout& L,
                               float sc, bool compact, float alpha, const PartyPresetsController& ctrl,
                               const PartyPresetLiveGate& gate, const codex::LiveProgressSnapshot& live,
                               const guide::world::Index* db, const ::alvis::bag::Catalog* catalog, double now_sec,
                               bool english, const ui::WilayAtlas* face, const ui::WilayAtlas* mnu_face) {
    // Translucent dark scrim over workspace
    theme::fill_rect(c, body, 0x020814CCu, 0x01050ED8u, alpha);

    const auto phase = ctrl.phase();
    const bool warn_border = (phase == PartyPresetPhase::SpendConfirm || phase == PartyPresetPhase::ConfirmDelete);
    const Rect2D mb = L.modal_box;
    const float mpad = (compact ? 18.f : 24.f) * sc;
    const float mx = mb.x + mpad;

    theme::fill_rect(c, mb, 0x0A1B32F2u, 0x061122F6u, alpha,
                     warn_border ? theme::kAmber : theme::kCyan, 12.f * sc, 2.0f * sc);

    char slot_num[16]{};
    std::snprintf(slot_num, sizeof slot_num, "%02d", ctrl.selected_slot());
    const auto& entry = ctrl.selected_entry();

    if (phase == PartyPresetPhase::SaveDialog) {
        const auto mode = ctrl.save_dialog_mode();
        std::string title;
        if (mode == SaveDialogMode::Rename) {
            title = (english ? "Rename & Tag · Slot " : "改名与标签 · ") + std::string(slot_num) + (english ? "" : " 号槽位");
        } else if (mode == SaveDialogMode::Overwrite) {
            title = (english ? "Overwrite Slot " : "覆盖保存至 ") + std::string(slot_num) + (english ? "" : " 号槽位");
        } else {
            title = (english ? "Save Current Party to Slot " : "保存当前队伍至 ") + std::string(slot_num) + (english ? "" : " 号槽位");
        }
        c.text(mx, mb.y + (compact ? 18.f : 22.f) * sc, (compact ? 19.f : 21.f) * sc,
               theme::with_alpha(theme::kWhite, alpha), title.c_str());

        const char* sub = mode == SaveDialogMode::Rename
                              ? (english ? "Pick a quick scenario tag below or type a custom name."
                                         : "点选下方快捷场景标签，或直接键盘输入自定义预设名。")
                              : (english ? "Captures active/reserve party, blades, arts, gear, look & pouch snapshot."
                                         : "将记录当前出战/待命阵容、异刃、武技、装备、外观与收纳包快照。");
        c.text(mx, mb.y + (compact ? 48.f : 54.f) * sc, 13.f * sc, theme::with_alpha(theme::kCyan, alpha), sub);

        // Name Input Box
        c.text(mx, L.modal_name_box.y - 18.f * sc, 12.f * sc, theme::with_alpha(theme::kDim, alpha),
               english ? "Preset Name (click box or press [H] to type):" : "预设名称（点击输入框或按 [H] 键盘输入）：");
        const bool typing = ctrl.is_typing();
        theme::fill_rect(c, L.modal_name_box, typing ? 0x132E4CF0u : 0x091A2EE8u, 0x061222F0u, alpha,
                         typing ? theme::kGoldBright : theme::kCyanSoft, 8.f * sc, typing ? 1.8f * sc : 1.1f * sc);
        std::string disp = ctrl.draft_name();
        if (typing) disp += "|";
        if (disp.empty()) disp = english ? "(Type custom name or select a tag below)" : "（可输入名称或直接点选下方快捷标签）";
        c.text(L.modal_name_box.x + 14.f * sc, L.modal_name_box.y + (L.modal_name_box.h - 16.f * sc) * 0.5f,
               16.f * sc, theme::with_alpha(ctrl.draft_name().empty() && !typing ? theme::kMuted : theme::kWhite, alpha),
               disp.c_str());

        // 2x4 Quick Scenario Tag Pills
        c.text(mx, L.modal_tag_pills[0].y - 20.f * sc, 12.f * sc, theme::with_alpha(theme::kDim, alpha),
               english ? "Quick Scenario Tags (gamepad & mouse friendly):" : "快捷场景标签（手柄左右可快速选定）：");
        for (int i = 0; i < kPresetTagCount; ++i) {
            const auto& tg = kPresetTags[static_cast<size_t>(i)];
            const bool active = (ctrl.draft_tag() == tg.id);
            const bool focused = (!typing && ctrl.modal_cursor() == i);
            theme::draw_pill(c, L.modal_tag_pills[static_cast<size_t>(i)], sc, alpha,
                             english ? tg.en : tg.zh, active, focused);
        }

        // Live party visual preview inside SaveDialog (between tags and confirm buttons)
        const float pv_y = L.modal_tag_pills[7].y + L.modal_tag_pills[7].h + (compact ? 16.f : 20.f) * sc;
        const float pv_h = (std::max)(44.f * sc, L.modal_confirm_btn.y - pv_y - (compact ? 14.f : 18.f) * sc);
        const Rect2D pv_box{mx, pv_y, mb.w - mpad * 2.f, pv_h};
        theme::fill_rect(c, pv_box, 0x071526D4u, 0x050E1BD8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        c.text(pv_box.x + 12.f * sc, pv_box.y + 8.f * sc, 12.f * sc, theme::with_alpha(theme::kMuted, alpha),
               mode == SaveDialogMode::Rename ? (english ? "Saved Squad:" : "槽位阵容：")
                                              : (english ? "Live Party to Capture:" : "即将保存的实时队伍："));
        if (mode == SaveDialogMode::Rename && entry.occupied) {
            draw_preset_strip(c, {pv_box.x + 12.f * sc, pv_box.y + 26.f * sc, pv_box.w - 24.f * sc, pv_box.h - 32.f * sc},
                              sc, alpha, entry.preset, true, face, mnu_face);
        } else if (live.valid && live.in_game) {
            draw_live_strip(c, {pv_box.x + 12.f * sc, pv_box.y + 26.f * sc, pv_box.w - 24.f * sc, pv_box.h - 32.f * sc},
                            sc, alpha, live, true, face, mnu_face);
        }

        const char* ok_lbl = mode == SaveDialogMode::Rename ? (english ? "Save Name & Tag [A]" : "确认修改 [A]")
                             : mode == SaveDialogMode::Overwrite ? (english ? "Confirm Overwrite [A]" : "确认覆盖保存 [A]")
                                                                 : (english ? "Confirm Save [A]" : "确认保存到槽位 [A]");
        theme::draw_pill(c, L.modal_confirm_btn, sc, alpha, ok_lbl, true, !typing && ctrl.modal_cursor() == 8);
        theme::draw_pill(c, L.modal_cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false,
                         !typing && ctrl.modal_cursor() == 9);
        return;
    }

    if (phase == PartyPresetPhase::ConfirmDelete) {
        const std::string title = (english ? "Clear Slot " : "确认清空 ") + std::string(slot_num) + " · " + entry.preset.name;
        c.text(mx, mb.y + 24.f * sc, 21.f * sc, theme::with_alpha(theme::kAmber, alpha), title.c_str());
        c.text(mx, mb.y + 62.f * sc, 14.5f * sc, theme::with_alpha(theme::kWhite, alpha),
               english ? "This will remove the saved party preset from this slot. Your live party and items are unaffected."
                       : "将清空该预设槽位中的快照记录，不会影响你当前游戏内的队伍与任何道具。");
        if (entry.occupied) {
            const Rect2D pv_box{mx, mb.y + 106.f * sc, mb.w - mpad * 2.f, 78.f * sc};
            theme::fill_rect(c, pv_box, 0x071526D4u, 0x050E1BD8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
            draw_preset_strip(c, {pv_box.x + 14.f * sc, pv_box.y + 12.f * sc, pv_box.w - 28.f * sc, pv_box.h - 24.f * sc},
                              sc, alpha, entry.preset, true, face, mnu_face);
        }
        theme::draw_pill(c, L.modal_confirm_btn, sc, alpha, english ? "Confirm Clear [A]" : "确认清空槽位 [A]", false, true);
        theme::draw_pill(c, L.modal_cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false, false);
        return;
    }

    // Review / SpendConfirm / Running / Report Modal
    std::string title;
    if (phase == PartyPresetPhase::Review) {
        title = (english ? "Load Preset · " : "加载确认 · ") + std::string(slot_num) + " " + entry.preset.name;
    } else if (phase == PartyPresetPhase::SpendConfirm) {
        title = (english ? "Confirm Consumables · " : "消耗品二次确认 · ") + std::string(slot_num) + " " + entry.preset.name;
    } else if (phase == PartyPresetPhase::Running) {
        title = (english ? "Applying Preset... · " : "正在切换队伍... · ") + std::string(slot_num) + " " + entry.preset.name;
    } else {
        title = (english ? "Load Report · " : "切换完成报告 · ") + std::string(slot_num) + " " + entry.preset.name;
    }
    c.text(mx, mb.y + (compact ? 18.f : 22.f) * sc, (compact ? 19.f : 21.f) * sc,
           theme::with_alpha(phase == PartyPresetPhase::SpendConfirm ? theme::kAmber : theme::kWhite, alpha), title.c_str());

    // Countdown / status subtitle
    std::string sub_line;
    uint32_t sub_col = theme::kCyan;
    if (phase == PartyPresetPhase::Review || phase == PartyPresetPhase::SpendConfirm) {
        char buf[128]{};
        const int rem = static_cast<int>(std::ceil(ctrl.remaining_confirm_sec(now_sec)));
        std::snprintf(buf, sizeof buf,
                      english ? "Valid %ds · Live memory rechecked before every step · Auto-backups current party to Slot 00"
                              : "复核有效 %ds · 每步写入前强制重检实时状态 · 加载前自动备份当前队伍至 00 号位",
                      rem);
        sub_line = buf;
        sub_col = (phase == PartyPresetPhase::SpendConfirm) ? theme::kAmber : theme::kGold;
    } else if (phase == PartyPresetPhase::Running) {
        sub_line = ctrl.running_consumables_stage()
                       ? (english ? "Stage 2/2: Applying selected Pouch / Core Chip consumables..."
                                  : "阶段 2/2：正在应用勾选的收纳包 / 核心晶片...")
                       : (english ? "Stage 1: Applying Party, Blades, Arts & Equipment sequentially..."
                                  : "正在按序写入队伍、异刃、武技与装备，按 [B] 可随时停止后续步骤...");
        sub_col = theme::kCyan;
    } else {
        const bool ok_all = (ctrl.run_result() == formation::Result::Applied && !ctrl.look_failed() && !ctrl.cancelled());
        sub_line = ok_all ? (english ? "All available changes applied & verified against live memory."
                                     : "可用范围内的队伍配置已全部生效并通过实时内存校验。")
                          : (english ? "Partially completed; completed steps are never rolled back."
                                     : "部分步骤未完成；已生效步骤绝不回滚，下方为最新实况。");
        sub_col = ok_all ? theme::kMint : theme::kAmber;
    }
    c.text(mx, mb.y + (compact ? 46.f : 52.f) * sc, 12.5f * sc, theme::with_alpha(sub_col, alpha), sub_line.c_str());

    // Build scrollable detail lines for modal_list
    std::vector<std::pair<std::string, uint32_t>> lines;
    const auto& pl = ctrl.plan();
    const auto& cpl = ctrl.consumable_plan();

    if (phase == PartyPresetPhase::Review) {
        if (entry.meta.chapter > 0 && live.valid && (entry.meta.ng_plus != live.ng_plus || entry.meta.chapter > live.chapter + 1)) {
            lines.push_back({english ? "[Cross-Progress Notice] Saved at different NG+/Chapter; unavailable items will be skipped safely."
                                     : "[跨进度提示] 该预设保存于不同周目/章节，未解锁或缺失项将自动跳过，仅最大化加载可用项。",
                             theme::kAmber});
        }
        if (pl.issue != party_presets::Issue::None) {
            lines.push_back({std::string(english ? "Blocked: " : "当前无法加载：") + issue_label(pl.issue, english),
                             theme::kCoral});
        } else {
            lines.push_back({(english ? "Will Apply: Party/Blades " : "本次变更：编成/异刃 ") +
                                 std::to_string(pl.edits.size()) +
                                 (english ? " · Arts " : " · 武技 ") + std::to_string(pl.assignments.size()) +
                                 (english ? " · Gear " : " · 饰品/辅核 ") + std::to_string(pl.gear.size()) +
                                 (ctrl.has_appearance_plan() ? (english ? " · Look" : " · 外观") : ""),
                             theme::kMint});
            if ((ctrl.want_pouch() || ctrl.want_chip()) && cpl.issue == party_presets::Issue::None) {
                lines.push_back({(english ? "Selected Consumables (requires 2nd confirmation): " : "已勾选顺带消耗品（需二次确认）：") +
                                     std::to_string(cpl.uses.size()) + (english ? " item(s)" : " 项"),
                                 theme::kGoldBright});
            }
            if (pl.size() == 0 && !ctrl.has_appearance_plan() && cpl.uses.empty()) {
                lines.push_back({english ? "Current party already matches all selected scopes (nothing to write)."
                                         : "所选范围内当前队伍已与预设完全一致，无需写入。",
                                 theme::kMuted});
            }
        }

        // Combined missing/skipped items list (Reassure maximize-load!)
        std::vector<party_presets::Skipped> all_skipped = pl.skipped;
        if (ctrl.want_pouch() || ctrl.want_chip()) {
            for (const auto& sk : cpl.skipped) all_skipped.push_back(sk);
        }
        if (!all_skipped.empty()) {
            lines.push_back({(english ? "Unavailable / Skipped (" : "以下 ") + std::to_string(all_skipped.size()) +
                                 (english ? " — remaining items will still maximize-load):"
                                          : " 项缺失或受限将自动跳过，其余将在可用范围内最大化加载："),
                             theme::kAmber});
            for (const auto& sk : all_skipped) {
                std::string s = "  - ";
                if (sk.owner) s += "[" + resolve_owner_name(db, live, sk.owner, english) + "] ";
                if (sk.item) s += resolve_item_name(catalog, db, sk.item, english) + " · ";
                s += issue_label(sk.why, english);
                lines.push_back({s, theme::kCoral});
            }
        }
    } else if (phase == PartyPresetPhase::SpendConfirm) {
        const auto& ulist = !cpl.uses.empty() ? cpl.uses : pl.uses;
        lines.push_back({english ? "The following consumable items will be PERMANENTLY CONSUMED from your bag:"
                                 : "以下收纳包道具或核心晶片将被实际消耗（消耗后不可自动退回）：",
                         theme::kGoldBright});
        for (const auto& u : ulist) {
            const std::string owner = resolve_owner_name(db, live, u.owner, english);
            const std::string item = resolve_item_name(catalog, db, u.item, english);
            const char* kind = u.weapon_type ? (english ? "Core Chip" : "核心晶片") : (english ? "Pouch" : "收纳包");
            lines.push_back({std::string("  * [") + kind + "] " + owner + " <- " + item +
                                 (english ? "  (In Bag: " : "  （当前库存：") + std::to_string(u.count) +
                                 (english ? ")" : "）"),
                             theme::kWhite});
        }
        if (pl.size() > 0 || ctrl.has_appearance_plan()) {
            lines.push_back({english ? "Execution order: Stage 1 Party/Gear/Look -> Stage 2 Consumables (aborted if Stage 1 fails)."
                                     : "执行顺序：先完成队伍/装备/外观切换，再自动执行上述消耗品（若前步中断则绝不扣消耗品）。",
                             theme::kCyan});
        }
    } else if (phase == PartyPresetPhase::Running || phase == PartyPresetPhase::Report) {
        const size_t total = (std::max)(ctrl.total_planned_steps(), ctrl.verified_steps());
        lines.push_back({(english ? "Verified steps: " : "已核实生效步骤：") +
                             std::to_string(ctrl.verified_steps()) + " / " + std::to_string(total),
                         (ctrl.run_result() == formation::Result::Applied && !ctrl.cancelled()) ? theme::kMint : theme::kAmber});
        if (phase == PartyPresetPhase::Report) {
            if (ctrl.cancelled()) {
                lines.push_back({english ? "STOPPED BY USER: Completed steps were NOT rolled back."
                                         : "已由用户中断：已完成步骤不回滚，当前实况回读如下：",
                                 theme::kAmber});
            } else if (ctrl.run_result() != formation::Result::Applied) {
                lines.push_back({english ? "INTERRUPTED: Remaining steps halted; completed steps NOT rolled back."
                                         : "执行中断：已停止后续步骤并保留已完成变更，当前实况如下：",
                                 theme::kCoral});
            }
            if (ctrl.look_failed()) {
                lines.push_back({english ? "Note: Appearance was skipped or could not be applied."
                                         : "提示：外观部分未应用或跳过，可在试衣间核对。",
                                 theme::kAmber});
            }
            const auto& actuals = english ? ctrl.report_actual_lines_en() : ctrl.report_actual_lines_zh();
            for (const auto& al : actuals) lines.push_back({al, theme::kWhite});
            if (!pl.skipped.empty()) {
                lines.push_back({(english ? "Skipped items (" : "本次自动跳过缺失/受限项（") +
                                     std::to_string(pl.skipped.size()) + (english ? "):" : "）："),
                                 theme::kAmber});
                for (const auto& sk : pl.skipped) {
                    std::string s = "  - ";
                    if (sk.owner) s += "[" + resolve_owner_name(db, live, sk.owner, english) + "] ";
                    if (sk.item) s += resolve_item_name(catalog, db, sk.item, english) + " · ";
                    s += issue_label(sk.why, english);
                    lines.push_back({s, theme::kMuted});
                }
            }
        }
    }

    // Draw modal_list box (expanded vertically when checkboxes are hidden in SpendConfirm/Running/Report)
    Rect2D list_vp = L.modal_list.viewport;
    if (phase != PartyPresetPhase::Review) {
        list_vp.h = (std::max)(120.f * sc, L.modal_confirm_btn.y - list_vp.y - 16.f * sc);
    }
    theme::fill_rect(c, list_vp, 0x061222DCu, 0x040C18E4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
    const auto ml = shell::compute_list_metrics(list_vp, (compact ? 24.f : 26.f) * sc, 3.f * sc);
    for (int vis = 0; vis < ml.visible_rows; ++vis) {
        const int idx = ctrl.detail_scroll() + vis;
        if (idx >= static_cast<int>(lines.size())) break;
        const auto rr = ml.row_rect(vis);
        const std::string fit_ln = ui::sdf::truncate_text(
            lines[static_cast<size_t>(idx)].first, rr.w - 20.f * sc,
            [&](const std::string& s) { return ui::sdf::text_width(c, 13.f * sc, s.c_str()); });
        c.text(rr.x + 10.f * sc, rr.y + 4.f * sc, 13.f * sc,
               theme::with_alpha(lines[static_cast<size_t>(idx)].second, alpha), fit_ln.c_str());
    }

    // Review Modal: 4 Scope Checkboxes + 2 Default-OFF Opt-in Consumable Checkboxes
    if (phase == PartyPresetPhase::Review) {
        c.text(mx, L.modal_scope_checks[0].y - 18.f * sc, 12.f * sc, theme::with_alpha(theme::kDim, alpha),
               english ? "Restore Scope (uncheck to partial-load, e.g. Gear Only):"
                       : "恢复范围（可按需取消勾选，例如仅勾选饰品/辅核以单独换装）：");
        const auto& sc_cfg = ctrl.scope();
        const bool sflags[4] = {sc_cfg.party, sc_cfg.gear, sc_cfg.appearance, sc_cfg.forms};
        const char* s_zh[4] = {"队伍 / 异刃 / 武技", "饰品与辅助核心", "外观与幻化", "焰光 / 联动形态"};
        const char* s_en[4] = {"Party / Blades / Arts", "Accessories & Aux", "Outfits & Skins", "Aegis & Forms"};
        for (int i = 0; i < 4; ++i) {
            draw_vector_checkbox(c, L.modal_scope_checks[static_cast<size_t>(i)], sc, alpha,
                                 english ? s_en[i] : s_zh[i], sflags[i], ctrl.modal_cursor() == i, false);
        }

        c.text(mx, L.modal_consumable_checks[0].y - 18.f * sc, 12.f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Optional Consumables (OFF by default · requires 2nd confirmation):"
                       : "可选消耗品（默认不勾选 · 勾选后需二次确认并顺带加载）：");
        draw_vector_checkbox(c, L.modal_consumable_checks[0], sc, alpha,
                             english ? "Also Restore Pouch Items (consumes)" : "顺带恢复收纳包（消耗道具）",
                             ctrl.want_pouch(), ctrl.modal_cursor() == 4, true);
        draw_vector_checkbox(c, L.modal_consumable_checks[1], sc, alpha,
                             english ? "Also Restore Core Chips (consumes)" : "顺带恢复核心晶片（消耗道具）",
                             ctrl.want_chip(), ctrl.modal_cursor() == 5, true);
    }

    // Bottom Modal Action Buttons
    if (phase == PartyPresetPhase::Review) {
        const bool can_go = ctrl.review_is_executable(live, gate, now_sec);
        const char* ok_lbl = ctrl.has_selected_consumables()
                                 ? (english ? "Next: Confirm Consumables [A]" : "下一步：消耗品二次确认 [A]")
                                 : (english ? "Confirm Load [A]" : "确认加载队伍 [A]");
        theme::draw_pill(c, L.modal_confirm_btn, sc, alpha, ok_lbl, can_go, ctrl.modal_cursor() == 6);
        theme::draw_pill(c, L.modal_cancel_btn, sc, alpha, english ? "Cancel [B]" : "取消 [B]", false,
                         ctrl.modal_cursor() == 7);
    } else if (phase == PartyPresetPhase::SpendConfirm) {
        const bool can_go = ctrl.review_is_executable(live, gate, now_sec);
        theme::draw_pill(c, L.modal_confirm_btn, sc, alpha,
                         english ? "CONFIRM SPEND & LOAD [A]" : "确认消耗并执行加载 [A]", can_go, true);
        theme::draw_pill(c, L.modal_cancel_btn, sc, alpha, english ? "Back [B]" : "返回修改 [B]", false, false);
    } else if (phase == PartyPresetPhase::Running) {
        theme::draw_pill(c, L.modal_cancel_btn, sc, alpha, english ? "Stop Remaining [B]" : "停止后续步骤 [B]", false, true);
    } else if (phase == PartyPresetPhase::Report) {
        theme::draw_pill(c, L.modal_confirm_btn, sc, alpha, english ? "Done [A/B]" : "完成关闭 [A/B]", true, true);
    }
}

// ---------------------------------------------------------------------------
// Main F2-Save-Style 17-Slot Library + Right Live-Diff Inspector
// ---------------------------------------------------------------------------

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

    // -----------------------------------------------------------------------
    // Left Card: Fixed 17-Slot Library (00 Auto-Backup + 01..16 Manual)
    // -----------------------------------------------------------------------
    const std::string lhdr = (english ? "Party Presets (" : "队伍预设槽位（") +
                             std::to_string(ctrl.occupied_manual_count()) + "/" +
                             std::to_string(kManualSlotCount) + (english ? ")" : "）");
    c.text(L.left_card.x + pad, L.left_card.y + (compact ? 12.f : 16.f) * sc, (compact ? 17.5f : 19.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    const char* iso_badge = english ? "Save-Root Bound · Double-Click Load/Save" : "绑定存档根 · 双击加载/保存";
    float ibw = 0.f, ibh = 0.f;
    c.measure_text(11.5f * sc, iso_badge, &ibw, &ibh);
    c.text(L.left_card.x + L.left_card.w - pad - ibw, L.left_card.y + (compact ? 15.f : 19.f) * sc, 11.5f * sc,
           theme::with_alpha(theme::kCyan, alpha), iso_badge);

    if (!ctrl.library_ready()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 16.f * sc, 14.5f * sc, theme::with_alpha(theme::kAmber, alpha),
               english ? "Library unavailable or modified externally." : "预设库不可用或已被外部修改，请检查后重进。");
    } else {
        for (int vis = 0; vis < L.list.visible_rows; ++vis) {
            const int slot_idx = ctrl.scroll_top() + vis;
            if (slot_idx >= kTotalSlotCount) break;
            const auto& e = ctrl.slot_at(slot_idx);
            const auto r = L.list.row_rect(vis);
            const bool is_auto = (slot_idx == kAutoBackupSlot);
            const bool sel = (slot_idx == ctrl.selected_slot());
            const bool gold = sel && content_focus && focus_subzone == 0;

            if (gold) {
                theme::draw_gold_focus_box(c, r, sc, alpha);
            } else if (sel) {
                theme::fill_rect(c, r, 0x12304AE4u, 0x0A1C30E4u, alpha, theme::kCyan, 8.f * sc, 1.6f * sc);
            } else if (is_auto) {
                theme::fill_rect(c, r, 0x152236D0u, 0x0C1524D8u, alpha, 0xE6B85C88u, 8.f * sc, 1.1f * sc);
            } else if (e.occupied) {
                theme::fill_rect(c, r, 0x091627CCu, 0x06101ED4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
            } else {
                theme::fill_rect(c, r, 0x060F1C96u, 0x040A14A4u, alpha, 0x2C4C6A66u, 8.f * sc, 0.9f * sc);
            }

            char num_buf[16]{};
            std::snprintf(num_buf, sizeof num_buf, "%02d", slot_idx);

            if (!e.occupied) {
                const std::string empty_title =
                    is_auto ? (english ? "00 · Auto-Backup Before Switch" : "00 · 换队前自动快照")
                            : (std::string(num_buf) + (english ? " · Empty Preset Slot" : " · 空预设位"));
                c.text(r.x + 14.f * sc, r.y + (compact ? 18.f : 22.f) * sc, (compact ? 14.5f : 15.5f) * sc,
                       theme::with_alpha(gold ? theme::kGoldBright : is_auto ? theme::kAmber : theme::kMuted, alpha),
                       empty_title.c_str());
                const char* empty_hint =
                    is_auto ? (english ? "Automatically captured whenever you load any manual preset (01-16)."
                                       : "加载任意手动预设（01–16）前自动备份当前队伍，方便一键还原。")
                            : (english ? "+ Double-click or press [A] to save your current live party here"
                                       : "+ 鼠标双击或按 [A] 保存当前队伍到此槽位");
                c.text(r.x + 14.f * sc, r.y + (compact ? 44.f : 50.f) * sc, 12.f * sc,
                       theme::with_alpha(sel ? theme::kCyan : theme::kDim, alpha), empty_hint);
                continue;
            }

            // Occupied Slot Top Row: "01 · Name" + Tag Badge + Lock Badge + Right Meta
            const std::string title = std::string(num_buf) + " · " +
                                      (is_auto ? (english ? "Auto-Backup Before Switch" : "换队前自动快照")
                                               : e.preset.name);
            const std::string fit_title = ui::sdf::truncate_text(
                title, r.w * 0.48f, [&](const std::string& s) { return ui::sdf::text_width(c, 15.f * sc, s.c_str()); });
            c.text(r.x + 12.f * sc, r.y + 7.f * sc, (compact ? 14.5f : 15.5f) * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : is_auto ? theme::kAmber : theme::kWhite, alpha),
                   fit_title.c_str());

            float tag_x = r.x + 12.f * sc + ui::sdf::text_width(c, (compact ? 14.5f : 15.5f) * sc, fit_title.c_str()) + 8.f * sc;
            if (!is_auto && e.meta.tag_id < 7) {
                const auto& tg = preset_tag_info(e.meta.tag_id);
                const char* tlbl = english ? tg.en : tg.zh;
                const float tw = ui::sdf::text_width(c, 10.5f * sc, tlbl) + 12.f * sc;
                theme::fill_rect(c, {tag_x, r.y + 7.f * sc, tw, 17.f * sc}, 0x0C2238CCu, 0x071526D4u, alpha,
                                 tg.color, 4.f * sc, 0.9f * sc);
                c.text(tag_x + 6.f * sc, r.y + 9.f * sc, 10.5f * sc, theme::with_alpha(tg.color, alpha), tlbl);
                tag_x += tw + 6.f * sc;
            }
            if (e.meta.locked) {
                const char* llbl = english ? "LOCKED" : "已锁定";
                const float lw = ui::sdf::text_width(c, 10.5f * sc, llbl) + 10.f * sc;
                theme::fill_rect(c, {tag_x, r.y + 7.f * sc, lw, 17.f * sc}, 0x3D290ED8u, 0x281A08E0u, alpha,
                                 theme::kAmber, 4.f * sc, 0.9f * sc);
                c.text(tag_x + 5.f * sc, r.y + 9.f * sc, 10.5f * sc, theme::with_alpha(theme::kGoldBright, alpha), llbl);
            }

            // Right meta stamp (progress stamp or gear summary)
            std::string rmeta = format_progress_stamp(e.meta, english);
            if (rmeta.empty()) {
                int res_n = 0;
                for (size_t mi = 3; mi < e.preset.members.size(); ++mi) if (e.preset.members[mi]) ++res_n;
                rmeta = (res_n > 0 ? ("+" + std::to_string(res_n) + (english ? " Res · " : " 待命 · ")) : "") +
                        (english ? "Gear " : "装备 ") + std::to_string(e.preset.equipment.size());
            }
            float bw = 0.f, bh = 0.f;
            c.measure_text(11.f * sc, rmeta.c_str(), &bw, &bh);
            c.text(r.x + r.w - 12.f * sc - bw, r.y + 9.f * sc, 11.f * sc,
                   theme::with_alpha(sel ? theme::kCyan : theme::kMuted, alpha), rmeta.c_str());

            // Occupied Slot Core: F2 Save Manager style 3-group Active Party Visual Snapshot
            const float strip_y = r.y + (compact ? 28.f : 32.f) * sc;
            const float strip_h = (std::max)(32.f * sc, r.y + r.h - strip_y - 6.f * sc);
            draw_preset_strip(c, {r.x + 12.f * sc, strip_y, r.w - 24.f * sc, strip_h}, sc, alpha, e.preset, sel, face, mnu_face);
        }

        // Scrollbar rail on left 17-slot list
        const auto thumb = ui::sdf::compute_scrollbar_thumb(L.list.viewport.y, L.list.viewport.h, L.list.visible_rows,
                                                            kTotalSlotCount, ctrl.scroll_top(), 24.f * sc);
        if (thumb.visible) {
            const float sx = L.list.viewport.x + L.list.viewport.w + 3.f * sc;
            theme::fill_rect(c, {sx, L.list.viewport.y, 4.f * sc, L.list.viewport.h}, 0x223E5A66u, 0x223E5A66u, alpha);
            theme::fill_rect(c, {sx, thumb.y, 4.f * sc, thumb.h}, theme::kCyan, 0x3BAAD8FFu, alpha);
        }
    }

    // -----------------------------------------------------------------------
    // Right Card: Spacious Live-Diff Inspector + Single-Row Action Bar
    // -----------------------------------------------------------------------
    const float rx = L.right_card.x + pad;
    const float rw = L.right_card.w - pad * 2.f;
    const auto& sel_entry = ctrl.selected_entry();
    const bool is_auto = (ctrl.selected_slot() == kAutoBackupSlot);

    char snum[16]{};
    std::snprintf(snum, sizeof snum, "%02d", ctrl.selected_slot());

    if (!sel_entry.occupied) {
        const std::string rhdr = is_auto ? (english ? "00 · Auto-Backup Slot" : "00 · 换队前自动快照位")
                                         : (std::string(snum) + (english ? " · Empty Preset Slot" : " · 空预设槽位"));
        c.text(rx, L.right_card.y + (compact ? 12.f : 16.f) * sc, (compact ? 18.f : 20.f) * sc,
               theme::with_alpha(is_auto ? theme::kAmber : theme::kCyan, alpha), rhdr.c_str());

        if (!ctrl.notice(english).empty()) {
            c.text(rx, L.right_card.y + (compact ? 40.f : 46.f) * sc, 13.f * sc,
                   theme::with_alpha(ctrl.notice_warn() ? theme::kAmber : theme::kMint, alpha),
                   ctrl.notice(english).c_str());
        } else {
            c.text(rx, L.right_card.y + (compact ? 40.f : 46.f) * sc, 13.f * sc,
                   theme::with_alpha(theme::kMuted, alpha),
                   is_auto ? (english ? "Automatically saves your previous party right before you load any manual slot."
                                      : "每次加载手动预设（01–16）前自动保存原队伍，打完素材/开完宝箱随时一键切回。")
                           : (english ? "Double-click this slot or press [A] to save your live party with a scenario tag."
                                      : "双击该槽位或按 [A] 即可将当前实时队伍保存到此槽位，并选择快捷场景标签。"));
        }

        // Show preview of the live party ready to be captured!
        const Rect2D va = L.visual_detail_area;
        theme::fill_rect(c, va, 0x071526C8u, 0x050E1AD4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        c.text(va.x + 14.f * sc, va.y + 14.f * sc, 14.f * sc, theme::with_alpha(theme::kCyan, alpha),
               english ? "Current Live Party (Ready to Capture):" : "当前大地图实时队伍预览：");
        if (live.valid && live.in_game) {
            draw_live_strip(c, {va.x + 14.f * sc, va.y + 48.f * sc, va.w - 28.f * sc, 64.f * sc},
                            sc, alpha, live, true, face, mnu_face);
            char stat_buf[160]{};
            if (live.is_torna) {
                std::snprintf(stat_buf, sizeof stat_buf,
                              english ? "Torna DLC%s · Equipment Slots: %zu · Torna-Isolated Library"
                                      : "黄金之国伊拉%s · 全队装备记录：%zu 槽 · 伊拉独立预设库",
                              live.ng_plus ? (english ? " (NG+)" : "（二周目）") : "",
                              live.equipment.size());
            } else {
                std::snprintf(stat_buf, sizeof stat_buf,
                              english ? "Chapter %u%s · Equipment Slots: %zu · Save-Root Isolated"
                                      : "当前进度：第 %u 章%s · 全队装备记录：%zu 槽 · 已绑定当前存档根",
                              live.chapter, live.ng_plus ? (english ? " (NG+)" : "（二周目）") : "",
                              live.equipment.size());
            }
            c.text(va.x + 14.f * sc, va.y + 128.f * sc, 13.f * sc, theme::with_alpha(theme::kWhite, alpha), stat_buf);
            c.text(va.x + 14.f * sc, va.y + 156.f * sc, 12.5f * sc, theme::with_alpha(theme::kMuted, alpha),
                   live.is_torna
                       ? (english ? "Tip: Includes Torna Squads, Accessories, Vanguard Charms, Aux Cores, Arts, Core Chips & Pouch items."
                                  : "将完整记录：伊拉小队、饰品、武器护符、辅助核心、武技、核心晶片与收纳包。")
                       : (english ? "Tip: Includes Active/Reserve Drivers, Blades, Arts, Accessories, Aux Cores, Outfits & Pouch items."
                                  : "将完整记录：出战与待命御刃者、异刃、武技、饰品、辅助核心、试衣外观与收纳包。"));
        } else {
            c.text(va.x + 14.f * sc, va.y + 52.f * sc, 14.f * sc, theme::with_alpha(theme::kAmber, alpha),
                   english ? "Enter live field exploration to capture a party snapshot."
                           : "进入大地图自由探索状态后即可保存队伍快照。");
        }

        if (!is_auto) {
            const Rect2D save_bar{rx, L.action_btns[0].y, rw, L.action_btns[0].h};
            theme::draw_pill(c, save_bar, sc, alpha,
                             english ? "+ Save Current Party to This Slot [A]" : "+ 保存当前队伍到此槽位 [A]",
                             true, content_focus && focus_subzone == 1);
        }
        if (ctrl.is_modal()) {
            draw_presets_modal(c, body, L, sc, compact, alpha, ctrl, gate, live, db, catalog, now_sec, english, face, mnu_face);
        }
        return;
    }

    // Occupied Selected Slot Inspector
    const auto& p = sel_entry.preset;
    const auto preview = ctrl.compute_live_preview(live, db, gate);

    const std::string rhdr = std::string(snum) + " · " +
                             (is_auto ? (english ? "Auto-Backup Before Switch" : "换队前自动快照") : p.name);
    c.text(rx, L.right_card.y + (compact ? 12.f : 16.f) * sc, (compact ? 18.f : 20.f) * sc,
           theme::with_alpha(is_auto ? theme::kAmber : theme::kWhite, alpha), rhdr.c_str());

    theme::draw_pill(c, L.detail_toggle_btn, sc, alpha,
                     ctrl.show_gear_detail() ? (english ? "View: Squad" : "切回阵容图")
                                             : (english ? "View: Gear" : "查看装备明细"),
                     ctrl.show_gear_detail(), false);

    // Live-Diff Status Line under header
    std::string status_line;
    uint32_t status_col = theme::kCyan;
    if (!ctrl.notice(english).empty()) {
        status_line = ctrl.notice(english);
        status_col = ctrl.notice_warn() ? theme::kAmber : theme::kMint;
    } else if (preview.computed) {
        if (!preview.skipped.empty()) {
            status_line = (preview.cross_progress_warn ? (english ? "[Cross-Progress] " : "[跨进度] ") : "") +
                          std::string(english ? "Diff: Party " : "实时对比：编成 ") + std::to_string(preview.party_steps) +
                          (english ? " · Gear " : " · 装备 ") + std::to_string(preview.gear_steps) +
                          (english ? " · Unavailable " : " · 缺失/受限 ") + std::to_string(preview.skipped.size()) +
                          (english ? " (will maximize-load)" : " 项（将自动跳过并最大化加载）");
            status_col = theme::kAmber;
        } else if (preview.has_changes) {
            status_line = (english ? "Ready · Diff: Party/Blades " : "实时就绪 · 将变更：编成 ") +
                          std::to_string(preview.party_steps) +
                          (english ? " · Arts " : " · 武技 ") + std::to_string(preview.art_steps) +
                          (english ? " · Gear " : " · 装备 ") + std::to_string(preview.gear_steps) +
                          (english ? " (no missing items)" : "（无缺件）");
            status_col = theme::kMint;
        } else {
            status_line = english ? "● Matches current live party & gear" : "● 与当前实时队伍编成及装备一致";
            status_col = theme::kCyan;
        }
    } else {
        status_line = english ? "○ Read-only preview (enter base-game field to load)"
                              : "○ 只读预览（加载需在本篇大地图自由探索状态）";
        status_col = theme::kMuted;
    }
    const std::string fit_status = ui::sdf::truncate_text(
        status_line, rw, [&](const std::string& s) { return ui::sdf::text_width(c, 12.5f * sc, s.c_str()); });
    c.text(rx, L.right_card.y + (compact ? 40.f : 46.f) * sc, 12.5f * sc, theme::with_alpha(status_col, alpha),
           fit_status.c_str());

    // Middle Viewport: Visual Squad Cards (with Live-Diff Highlights!) OR Itemized Gear List
    if (!ctrl.show_gear_detail()) {
        const Rect2D va = L.visual_detail_area;
        const bool has_skip_bar = !preview.skipped.empty();
        const float gap_m = (compact ? 6.f : 8.f) * sc;
        const float skip_h = has_skip_bar ? (compact ? 38.f : 44.f) * sc : 0.f;
        const float res_h = (compact ? 40.f : 46.f) * sc;
        const float row_h = (std::max)(56.f * sc, (va.h - res_h - skip_h - gap_m * (has_skip_bar ? 4.f : 3.f)) / 3.f);

        for (int mi = 0; mi < 3; ++mi) {
            const Rect2D mr{va.x, va.y + static_cast<float>(mi) * (row_h + gap_m), va.w, row_h};
            const uint16_t did = p.members[static_cast<size_t>(mi)];
            const bool drv_miss = did && preview.missing_owners.contains(did);
            const bool drv_diff = did && preview.changed_drivers.contains(did);
            const uint32_t m_brd = drv_miss ? theme::kCoral : (mi == 0 && did) ? theme::kGold : drv_diff ? theme::kCyan : theme::kHairline;
            theme::fill_rect(c, mr, did ? 0x0B1F36D8u : 0x071222B0u, did ? 0x071426E0u : 0x050D1AB8u, alpha,
                             m_brd, 8.f * sc, (drv_miss || mi == 0 || drv_diff) ? 1.35f * sc : 1.0f * sc);
            if (!did) {
                c.text(mr.x + 12.f * sc, mr.y + (mr.h - 14.f * sc) * 0.5f, 14.f * sc,
                       theme::with_alpha(theme::kDim, alpha),
                       english ? "(Empty Active Slot)" : "（空出战槽位）");
                continue;
            }

            const float drv_sz = (std::min)(mr.h - 16.f * sc, (compact ? 46.f : 54.f) * sc);
            const float dx = mr.x + 10.f * sc;
            const float dy = mr.y + (mr.h - drv_sz) * 0.5f;
            theme::draw_portrait(c, face, mnu_face, did, {dx, dy, drv_sz, drv_sz}, sc, alpha,
                                 mi == 0 ? theme::kGoldBright : theme::kGold);

            const float info_x = dx + drv_sz + 10.f * sc;
            const std::string dname = resolve_owner_name(db, live, did, english) +
                                      (mi == 0 ? (english ? " *Lead" : " ★ 队长") : "");
            c.text(info_x, mr.y + 8.f * sc, (compact ? 14.f : 15.f) * sc,
                   theme::with_alpha(mi == 0 ? theme::kGoldBright : theme::kWhite, alpha), dname.c_str());

            // Live-diff tag on Driver
            if (drv_miss || drv_diff) {
                const char* dt = drv_miss ? (english ? "Unavailable" : "受限/未入队") : (english ? "Changed" : "将变更");
                const uint32_t dc = drv_miss ? theme::kCoral : theme::kCyan;
                const float dtw = ui::sdf::text_width(c, 10.5f * sc, dt) + 10.f * sc;
                const float dtx = info_x + ui::sdf::text_width(c, (compact ? 14.f : 15.f) * sc, dname.c_str()) + 6.f * sc;
                if (dtx + dtw < mr.x + mr.w * 0.42f) {
                    theme::fill_rect(c, {dtx, mr.y + 8.f * sc, dtw, 16.f * sc}, 0x0A1C30D0u, 0x061220D8u, alpha,
                                     dc, 4.f * sc, 0.9f * sc);
                    c.text(dtx + 5.f * sc, mr.y + 10.f * sc, 10.5f * sc, theme::with_alpha(dc, alpha), dt);
                }
            }

            // Count accessories, aux cores, pouch for this driver + engaged blades
            int acc_n = 0, aux_n = 0, pouch_n = 0;
            const auto* pd = find_preset_driver(p, did);
            if (pd) {
                for (uint16_t pid : pd->pouch) if (pid) ++pouch_n;
            }
            for (const auto& sl : p.equipment) {
                if (!sl.item_id) continue;
                if (sl.owner_id == did) ++acc_n;
                else if (pd) {
                    for (size_t bi = 0; bi < 3u; ++bi) {
                        if (pd->blades[bi] && sl.owner_id == pd->blades[bi]) ++aux_n;
                    }
                }
            }
            char sub_buf[96]{};
            std::snprintf(sub_buf, sizeof sub_buf,
                          english ? "Acc %d · Aux %d · Pouch %d" : "饰品 %d · 辅核 %d · 收纳 %d",
                          acc_n, aux_n, pouch_n);
            c.text(info_x, mr.y + mr.h - 20.f * sc, 11.5f * sc, theme::with_alpha(theme::kMuted, alpha), sub_buf);

            // Right half of member card: 3 Engaged Blade chips with Live-Diff / Missing highlights
            const float blades_x = mr.x + mr.w * 0.42f;
            const float blades_w = mr.x + mr.w - blades_x - 10.f * sc;
            const float b_gap = 6.f * sc;
            const float chip_w = (std::max)(44.f * sc, (blades_w - 2.f * b_gap) / 3.f);
            const float chip_h = mr.h - 12.f * sc;
            for (size_t bi = 0; bi < 3u; ++bi) {
                const Rect2D br{blades_x + static_cast<float>(bi) * (chip_w + b_gap), mr.y + 6.f * sc, chip_w, chip_h};
                const uint16_t bid = pd ? pd->blades[bi] : 0;
                const bool is_lead_b = (pd && bid && pd->lead == bi);
                const bool b_miss = bid && (preview.missing_owners.contains(bid) || preview.missing_items.contains(bid));
                const bool b_diff = bid && preview.changed_blades.contains(bid);
                const uint32_t b_brd = b_miss ? theme::kCoral : is_lead_b ? theme::kGold : b_diff ? theme::kCyan : theme::kHairline;
                theme::fill_rect(c, br, bid ? 0x0F2640C8u : 0x06101E90u, bid ? 0x08172AD4u : 0x040B1698u, alpha,
                                 b_brd, 6.f * sc, (b_miss || is_lead_b || b_diff) ? 1.25f * sc : 0.8f * sc);
                if (!bid) {
                    c.text(br.x + 8.f * sc, br.y + (br.h - 12.f * sc) * 0.5f, 11.5f * sc,
                           theme::with_alpha(theme::kDim, alpha), "-");
                    continue;
                }
                const float bsz = (std::min)(br.h - 10.f * sc, (compact ? 32.f : 36.f) * sc);
                theme::draw_portrait(c, face, mnu_face, bid, {br.x + 5.f * sc, br.y + (br.h - bsz) * 0.5f, bsz, bsz},
                                     sc, alpha, b_miss ? theme::kCoral : is_lead_b ? theme::kGoldBright : theme::kCyan);
                const float btx = br.x + bsz + 9.f * sc;
                const float bmaxw = (std::max)(20.f * sc, br.x + br.w - btx - 4.f * sc);
                const std::string bname = ui::sdf::truncate_text(
                    resolve_owner_name(db, live, bid, english), bmaxw,
                    [&](const std::string& s) { return ui::sdf::text_width(c, 11.5f * sc, s.c_str()); });
                c.text(btx, br.y + (compact ? 6.f : 8.f) * sc, 11.5f * sc,
                       theme::with_alpha(b_miss ? theme::kCoral : is_lead_b ? theme::kGoldBright : theme::kWhite, alpha),
                       bname.c_str());
                if (b_miss) {
                    c.text(btx, br.y + br.h - 16.f * sc, 10.f * sc, theme::with_alpha(theme::kCoral, alpha),
                           english ? "Missing" : "受限/派遣");
                } else if (is_lead_b) {
                    c.text(btx, br.y + br.h - 16.f * sc, 10.f * sc, theme::with_alpha(theme::kGold, alpha),
                           english ? "Lead" : "首发");
                } else if (b_diff) {
                    c.text(btx, br.y + br.h - 16.f * sc, 10.f * sc, theme::with_alpha(theme::kCyan, alpha),
                           english ? "Change" : "将变更");
                }
            }
        }

        // Reserve members & summary strip
        const float res_y = va.y + 3.f * (row_h + gap_m);
        const Rect2D res_box{va.x, res_y, va.w, res_h};
        theme::fill_rect(c, res_box, 0x071526CCu, 0x050E1BD4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        c.text(res_box.x + 10.f * sc, res_box.y + (res_box.h - 12.f * sc) * 0.5f, 12.f * sc,
               theme::with_alpha(theme::kMuted, alpha), english ? "Reserve:" : "待命成员：");
        float rpx = res_box.x + (compact ? 70.f : 78.f) * sc;
        const float rsz = (std::min)(res_box.h - 10.f * sc, 30.f * sc);
        int res_cnt = 0;
        for (size_t mi = 3; mi < p.members.size(); ++mi) {
            if (!p.members[mi]) continue;
            theme::draw_portrait(c, face, mnu_face, p.members[mi],
                                 {rpx, res_box.y + (res_box.h - rsz) * 0.5f, rsz, rsz},
                                 sc, alpha, 0x7BA6C4CCu);
            rpx += rsz + 5.f * sc;
            ++res_cnt;
        }
        if (res_cnt == 0) {
            c.text(rpx, res_box.y + (res_box.h - 12.f * sc) * 0.5f, 12.f * sc,
                   theme::with_alpha(theme::kDim, alpha), english ? "None" : "无");
        }
        std::string tail_meta = format_progress_stamp(sel_entry.meta, english);
        if (!tail_meta.empty()) tail_meta += " · ";
        tail_meta += (english ? "Gear " : "装备 ") + std::to_string(p.equipment.size()) +
                     (p.look.empty() ? "" : (english ? " · Look" : " · 外观"));
        float tmw = 0.f, tmh = 0.f;
        c.measure_text(11.5f * sc, tail_meta.c_str(), &tmw, &tmh);
        c.text(res_box.x + res_box.w - 10.f * sc - tmw, res_box.y + (res_box.h - tmh) * 0.5f, 11.5f * sc,
               theme::with_alpha(theme::kCyan, alpha), tail_meta.c_str());

        // Live Missing/Skipped Callout Strip (visible immediately on browse if any item was sold/dispatched!)
        if (has_skip_bar) {
            const Rect2D sk_box{va.x, res_y + res_h + gap_m, va.w, skip_h};
            theme::fill_rect(c, sk_box, 0x3A2410D8u, 0x241508E0u, alpha, theme::kAmber, 7.f * sc, 1.1f * sc);
            std::string sk_txt = (english ? "Missing/Unavailable (" : "未加载项预检（") +
                                 std::to_string(preview.skipped.size()) + (english ? "): " : "）：");
            const size_t max_show = (std::min)(preview.skipped.size(), size_t{3});
            for (size_t i = 0; i < max_show; ++i) {
                if (i) sk_txt += " · ";
                const auto& sk = preview.skipped[i];
                if (sk.item) sk_txt += resolve_item_name(catalog, db, sk.item, english);
                else if (sk.owner) sk_txt += resolve_owner_name(db, live, sk.owner, english);
                else sk_txt += issue_label(sk.why, english);
            }
            if (preview.skipped.size() > max_show) sk_txt += "...";
            const std::string fit_sk = ui::sdf::truncate_text(
                sk_txt, sk_box.w - 20.f * sc,
                [&](const std::string& s) { return ui::sdf::text_width(c, 12.f * sc, s.c_str()); });
            c.text(sk_box.x + 10.f * sc, sk_box.y + (sk_box.h - 12.f * sc) * 0.5f, 12.f * sc,
                   theme::with_alpha(theme::kGoldBright, alpha), fit_sk.c_str());
        }
    } else {
        // Itemized Gear / Pouch / Arts Breakdown with Missing Highlights
        std::vector<std::pair<std::string, uint32_t>> lines;
        for (const auto& d : p.drivers) {
            std::string header = "● " + resolve_owner_name(db, live, d.id, english) + "  (";
            for (size_t bi = 0; bi < 3u; ++bi) {
                if (!d.blades[bi]) continue;
                if (bi > 0 && header.back() != '(') header += " / ";
                header += resolve_owner_name(db, live, d.blades[bi], english);
            }
            header += ")";
            lines.push_back({header, theme::kGold});
            for (const auto& sl : p.equipment) {
                if (sl.owner_id == d.id && sl.item_id) {
                    const bool miss = preview.missing_items.contains(sl.item_id);
                    lines.push_back({std::string(english ? "  Acc: " : "  饰品：") +
                                         resolve_item_name(catalog, db, sl.item_id, english) +
                                         (miss ? (english ? " [MISSING]" : " [缺少空闲副本]") : ""),
                                     miss ? theme::kCoral : theme::kWhite});
                }
            }
            for (uint16_t pid : d.pouch) {
                if (!pid) continue;
                const int owned = live.pouch_owned_count(pid);
                lines.push_back({std::string(english ? "  Pouch: " : "  收纳包：") +
                                     resolve_item_name(catalog, db, pid, english) +
                                     (owned > 0 ? (english ? " (Bag " : "（库存 ") + std::to_string(owned) +
                                                      (english ? ")" : "）")
                                                : (english ? " [OUT OF STOCK]" : " [缺货]")),
                                 owned > 0 ? theme::kCyan : theme::kAmber});
            }
        }
        theme::fill_rect(c, L.detail_list.viewport, 0x061222C8u, 0x040C18D4u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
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

    // Single Sleek Bottom Action Bar on Right Card
    if (is_auto) {
        const Rect2D load_bar{rx, L.action_btns[0].y, rw, L.action_btns[0].h};
        theme::draw_pill(c, load_bar, sc, alpha,
                         english ? "Restore Pre-Switch Party [A]" : "一键还原换队前队伍 [A]",
                         true, content_focus && focus_subzone == 1);
    } else {
        const bool locked = sel_entry.meta.locked;
        theme::draw_pill(c, L.action_btns[0], sc, alpha, english ? "Load Party [A]" : "加载此队伍 [A]", true,
                         content_focus && focus_subzone == 1 && sub_cursor == 0);
        theme::draw_pill(c, L.action_btns[1], sc, alpha, english ? "Overwrite [X]" : "覆盖 [X]", false,
                         content_focus && focus_subzone == 1 && sub_cursor == 1);
        theme::draw_pill(c, L.action_btns[2], sc, alpha, english ? "Name/Tag [Y]" : "改名/标签 [Y]", false,
                         content_focus && focus_subzone == 1 && sub_cursor == 2);
        theme::draw_pill(c, L.action_btns[3], sc, alpha,
                         locked ? (english ? "Unlock" : "解锁") : (english ? "Lock" : "锁定"),
                         locked, content_focus && focus_subzone == 1 && sub_cursor == 3);
        theme::draw_pill(c, L.action_btns[4], sc, alpha, english ? "Clear" : "清空", false,
                         content_focus && focus_subzone == 1 && sub_cursor == 4);
    }

    // Centered Modal Overlay (rendered on top when active)
    if (ctrl.is_modal()) {
        draw_presets_modal(c, body, L, sc, compact, alpha, ctrl, gate, live, db, catalog, now_sec, english, face, mnu_face);
    }
}

}  // namespace detail

// Unified F2-Save-style Presets Center workspace (single slot library, no redundant Gear-Only subtab).
inline void draw_presets_workspace(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& workspace, float sc, bool compact,
                                   float alpha, const shell::ShellController& shell_ctrl, const PresetsViewData& data,
                                   const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                   double now_sec, bool english, const ui::WilayAtlas* face,
                                   const ui::WilayAtlas* mnu_face) {
    if (data.party_ctrl && data.party_gate) {
        detail::draw_party_presets_view(c, workspace, sc, compact, alpha, shell_ctrl, *data.party_ctrl,
                                        *data.party_gate, live, db, data.catalog, now_sec, english, face, mnu_face,
                                        data.focus_subzone, data.sub_cursor);
    }
}

}  // namespace xc2::alvis::presets_ui
