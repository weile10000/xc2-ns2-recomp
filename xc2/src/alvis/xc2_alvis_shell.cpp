// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module (P5-2B common framework + P5-3A Party Management).
// Provides the Fusion V1 left-rail shell, Return-to-F2 navigation, bilingual ZH/EN UI,
// single-gold-focus gamepad & mouse routing, preserved per-page rows/filters, stale
// confirmation expiry, and live Party swap + read-only impact preview + native commit.
#include "alvis/xc2_alvis_shell.h"
#include "alvis/xc2_alvis_party_view.h"
#include "alvis/xc2_alvis_theme.h"
#include "alvis/xc2_inventory.h"
#include "saves/xc2_save_slots.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_codex_shared.h"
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
    bool open = false;
    shell::ShellController ctrl{};
    codex::LiveProgressSnapshot live_snap{};
    shell::PartyViewModel party_vm{};
    party_ui::PartySwapController swap{};
    party_ui::PartyLiveGate live_gate{};
    party_ui::PartyImpactSummary impact{};
    uint64_t last_progress_rev = UINT64_MAX;
    uint64_t last_impact_sig = 0;
    double last_now_sec = 0.0;
    theme::BackdropCache backdrop{};
};

ShellModuleState& mod() {
    static ShellModuleState s;
    return s;
}

shell::Rect2D to_r2(const Rect& r) { return {r.x, r.y, r.w, r.h}; }

void sync_status_bridge(bool active) {
    xc2::inventory::status_active(active, false);
}

uint64_t plan_signature(const std::optional<formation::Plan>& p, bool db_loaded) {
    if (!p) return 0u;
    uint64_t h = p->epoch * 1315423911ull;
    h ^= (static_cast<uint64_t>(p->from) << 8) | static_cast<uint64_t>(p->to);
    h ^= db_loaded ? 0x55AA55AAull : 0x11223344ull;
    return h ? h : 1u;
}

void refresh_party_locked(ShellModuleState& s, bool force = false) {
    auto& store = guide::shared_codex_store();
    store.ensure_loading();
    store.poll_and_refresh(force);

    const uint64_t rev = saves::codex_progress_rev();
    if (force || rev != s.last_progress_rev) {
        s.last_progress_rev = rev;
        s.live_snap = saves::codex_progress_snapshot();
        s.party_vm = shell::build_party_view_model(s.live_snap);
    }

    const bool menu_open = xc2::inventory::formation_menu_open();
    s.live_gate.in_game = s.live_snap.valid && s.live_snap.in_game;
    s.live_gate.is_torna = s.live_snap.is_torna;
    s.live_gate.menu_open = menu_open;
    s.live_gate.epoch = (s.live_gate.in_game && !menu_open) ? xc2::inventory::status_epoch() : 0u;
    s.live_gate.roster = s.live_snap.roster;

    const auto native_res = s.swap.is_pending() ? xc2::inventory::formation_result() : s.swap.last_result();
    s.swap.sync_live(s.live_gate, native_res, s.last_now_sec);

    const uint64_t sig = plan_signature(s.swap.staged_plan(), store.loaded);
    if (sig != s.last_impact_sig) {
        s.last_impact_sig = sig;
        if (s.swap.staged_plan()) {
            s.impact = party_ui::compute_party_impact(store.loaded ? &store.index : nullptr,
                                                      s.live_snap, *s.swap.staged_plan());
        } else {
            s.impact = {};
        }
    }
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
                      const shell::ShellController& ctrl, const shell::PartyViewModel& party_vm, bool english,
                      const party_ui::PartySwapController* swap_ptr, const party_ui::PartyLiveGate* gate_ptr,
                      const party_ui::PartyImpactSummary* impact_ptr, double now_sec) {
    static const party_ui::PartySwapController kDefaultSwap{};
    static const party_ui::PartyLiveGate kDefaultGate{};
    static const party_ui::PartyImpactSummary kDefaultImpact{};
    const auto& swap = swap_ptr ? *swap_ptr : kDefaultSwap;
    const auto& gate = gate_ptr ? *gate_ptr : kDefaultGate;
    const auto& impact = impact_ptr ? *impact_ptr : kDefaultImpact;

    const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : c.scale;
    const shell::Rect2D safe = to_r2(safe_rect);
    const shell::ShellLayout L = shell::compute_shell_layout(safe, sc);
    const shell::PartyPanelGeometry G = shell::compute_party_geometry(L, sc);

    // 1. Full-bleed twilight sky + native cloud sea backdrop.
    mod().backdrop.draw(c, safe, alpha);

    // 2. Left fixed navigation rail.
    theme::fill_rect(c, L.left_rail, theme::kRailTop, theme::kRailBot, alpha);
    theme::hline(c, L.left_rail.x + L.left_rail.w - 1.5f * sc, L.left_rail.y, 1.5f * sc, L.left_rail.h,
                 0x5CE8FF66u, alpha);

    const float emb_cx = L.brand_box.x + 42.f * sc;
    const float emb_cy = L.brand_box.y + L.brand_box.h * 0.50f;
    theme::draw_alvis_emblem(c, emb_cx, emb_cy, (L.compact ? 17.f : 20.f) * sc, alpha);
    c.text(emb_cx + 28.f * sc, emb_cy - (L.compact ? 12.f : 14.f) * sc, (L.compact ? 22.f : 26.f) * sc,
           theme::with_alpha(theme::kWhite, alpha), "ALVIS");

    for (int i = 0; i < shell::kSectionCount; ++i) {
        const auto sec = static_cast<shell::Section>(i);
        const auto& meta = shell::section_meta(sec);
        const auto& r = L.nav_items[static_cast<size_t>(i)];
        const bool is_active = (ctrl.active_section() == sec);
        const bool is_gold = ctrl.is_rail_focused(i) && swap.phase() != party_ui::SwapPhase::Review;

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

    theme::draw_pill(c, L.lang_btn, sc, alpha, "中文 / EN [G]", false, false);
    const bool ret_gold = ctrl.is_rail_focused(shell::kRailReturnF2Index) && swap.phase() != party_ui::SwapPhase::Review;
    theme::draw_pill(c, L.return_f2_btn, sc, alpha, english ? "< F2 Hub" : "< 返回 F2", false, ret_gold);

    // 3. Top Header Bar.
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
    const char* sub =
        ctrl.active_section() == shell::Section::Party
            ? (swap.phase() == party_ui::SwapPhase::Review       ? (english ? "/ Swap Preview" : "/ 换位预览")
               : swap.phase() == party_ui::SwapPhase::SelectTarget ? (english ? "/ Pick Target" : "/ 选择换位目标")
               : swap.phase() == party_ui::SwapPhase::Pending      ? (english ? "/ Syncing..." : "/ 原生编成中…")
                                                                   : (english ? "/ Active & Reserve" : "/ 出战与待命"))
            : (english ? "/ Framework Ready" : "/ 框架就绪");
    c.text(hdr_x + tw + 16.f * sc, L.header.y + (L.compact ? 26.f : 32.f) * sc, (L.compact ? 16.f : 18.f) * sc,
           theme::with_alpha(theme::kMuted, alpha), sub);

    const bool unapplied = (ctrl.active_section() == shell::Section::Party &&
                            (swap.phase() == party_ui::SwapPhase::Review || swap.phase() == party_ui::SwapPhase::SelectTarget));
    const char* badge = unapplied ? (english ? "UNAPPLIED" : "未应用")
                                  : (english ? "P5-3A · ALVIS" : "P5-3A · ALVIS");
    float bw = 0.f, bh = 0.f;
    c.measure_text(13.5f * sc, badge, &bw, &bh);
    const shell::Rect2D hdr_pill{L.workspace.x + L.workspace.w - bw - 26.f * sc,
                                 L.header.y + (L.compact ? 24.f : 28.f) * sc, bw + 26.f * sc, 28.f * sc};
    theme::fill_rect(c, hdr_pill, unapplied ? 0x3D2E14D8u : 0x0C233ED0u, unapplied ? 0x241B0CE0u : 0x07152AD8u,
                     alpha, unapplied ? theme::kGold : theme::kCyanSoft, 6.f * sc, 1.1f * sc);
    c.text(hdr_pill.x + 13.f * sc, hdr_pill.y + (hdr_pill.h - bh) * 0.5f, 13.5f * sc,
           theme::with_alpha(unapplied ? theme::kGoldBright : theme::kCyan, alpha), badge);

    // 4. Main Workspace Content.
    const ui::WilayAtlas* face = ui::acquire_wilay("/menu/image/face.wilay");
    const ui::WilayAtlas* mnu_face = ui::acquire_wilay("/menu/image/mnu_face.wilay");
    if (ctrl.active_section() == shell::Section::Party) {
        party_ui::draw_party_page(c, L, G, sc, alpha, ctrl, party_vm, swap, gate, impact, now_sec, english, face, mnu_face);
    } else {
        draw_migration_bridge(c, L, G, sc, alpha, ctrl, english);
    }

    // 5. Fixed Bottom Action Bar.
    theme::fill_rect(c, L.footer, theme::kFooterTop, theme::kFooterBot, alpha);
    theme::hline(c, L.footer.x, L.footer.y, L.footer.w, 1.5f * sc, 0x5CE8FF66u, alpha);

    const float fy = L.footer.y + L.footer.h * 0.5f;
    const char* left_status =
        (ctrl.active_section() == shell::Section::Party && swap.phase() == party_ui::SwapPhase::Review)
            ? (english ? "Review & Confirm · Cancel leaves live party untouched" : "换位复核 · 取消或超时不会写入游戏")
        : (ctrl.active_section() == shell::Section::Party && swap.phase() == party_ui::SwapPhase::Pending)
            ? (english ? "Submitting native formation..." : "正在等待原生编成核验…")
        : ctrl.focus_zone() == shell::FocusZone::LeftRail
            ? (english ? "Focus: Navigation Rail" : "焦点：左侧导航栏")
            : (english ? "State Preserved Across Tabs" : "切页保留行与筛选 · 返回不丢上下文");
    float lsh = 0.f, lsw = 0.f;
    c.measure_text(14.f * sc, left_status, &lsw, &lsh);
    c.text(L.workspace.x, fy - lsh * 0.5f, 14.f * sc, theme::with_alpha(theme::kCyan, alpha), left_status);

    float rx = L.workspace.x + L.workspace.w - (L.compact ? 500.f : 610.f) * sc;
    if (ctrl.active_section() == shell::Section::Party && swap.phase() == party_ui::SwapPhase::Review) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Confirm Apply" : "确认应用", theme::kGold);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Cancel (No Write)" : "取消（不写入）", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party && swap.phase() == party_ui::SwapPhase::SelectTarget) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Preview Swap" : "进入对比预览", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Filter" : "切换筛选", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Cancel Source" : "取消起点", theme::kMuted);
    } else if (ctrl.focus_zone() == shell::FocusZone::LeftRail) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Enter / F2" : "进入 / 返回F2", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "->", english ? "Content" : "进入内容", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Back to F2" : "返回 F2", theme::kMuted);
    } else if (ctrl.active_section() == shell::Section::Party) {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Swap" : "换位", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "Y", english ? "Leader" : "设为队长", theme::kCyan);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "X", english ? "Filter" : "筛选", theme::kCyan);
        theme::draw_footer_hint(c, rx, fy, sc, alpha, "B", english ? "Nav Rail" : "导航栏", theme::kMuted);
    } else {
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "A", english ? "Open Module" : "打开现有模块", theme::kGold);
        rx = theme::draw_footer_hint(c, rx, fy, sc, alpha, "<-", english ? "Nav Rail" : "切回导航", theme::kCyan);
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
    d.subtitle = "全幅融合界面 · 队伍与公共框架（P5-3A）";
    d.subtitle_en = "Full-bleed Alvis workspace (P5-3A)";
    d.order = 25;
    d.full_bleed = true;
    d.on_open = [] {
        bool need_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = true;
            st.ctrl.clear_confirmation();
            st.swap.on_leave_page();
            need_bridge = (st.ctrl.active_section() == shell::Section::Party) || st.swap.is_pending();
        }
        sync_status_bridge(need_bridge);
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, true);
        }
    };
    d.on_close = [] {
        bool keep_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.open = false;
            st.ctrl.on_close();
            st.swap.on_leave_page();
            keep_bridge = st.swap.is_pending();
        }
        if (!keep_bridge) sync_status_bridge(false);
    };
    d.on_tick = [](float dt, bool hub_open) {
        bool stop_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.last_now_sec += static_cast<double>(std::clamp(dt, 0.f, 0.1f));
            st.ctrl.tick_expiry(st.last_now_sec);
            if (hub_open || st.swap.is_pending()) {
                const bool was_pending = st.swap.is_pending();
                refresh_party_locked(st, false);
                if (was_pending && !st.swap.is_pending() && !st.open) {
                    stop_bridge = true;
                }
            }
        }
        if (stop_bridge) sync_status_bridge(false);
    };
    d.on_input = [](const ui::HubInputEvent& e, const Rect& safe_rect, float scale) -> bool {
        shell::ShellCommand cmd{};
        std::optional<formation::Plan> submit_plan;
        bool bridge_active = false;
        bool update_bridge = false;
        {
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            refresh_party_locked(st, false);

            const float sc = safe_rect.h > 0.f ? (safe_rect.h / 1080.f) : scale;
            const shell::ShellLayout L = shell::compute_shell_layout(to_r2(safe_rect), sc);
            const shell::PartyPanelGeometry G = shell::compute_party_geometry(L, sc);
            const auto filter = static_cast<shell::PartyFilter>(
                std::clamp(st.ctrl.page_memory(shell::Section::Party).filter, 0, shell::kPartyFilterCount - 1));
            const auto visible_ids = st.party_vm.filtered_indices(filter);
            const int total_rows =
                st.ctrl.active_section() == shell::Section::Party ? static_cast<int>(visible_ids.size()) : 0;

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
            st.last_now_sec = in.now_sec;

            // Route Party swap actions first when in Party Review/Pending or Party Content focus.
            const bool in_party = (st.ctrl.active_section() == shell::Section::Party);
            const bool modal_swap = in_party && (st.swap.phase() == party_ui::SwapPhase::Review ||
                                                 st.swap.phase() == party_ui::SwapPhase::Pending);
            const bool party_content = in_party && st.ctrl.focus_zone() == shell::FocusZone::Content;

            int focused_roster_slot = -1;
            if (in_party && total_rows > 0) {
                const int sel = std::clamp(st.ctrl.page_memory(shell::Section::Party).selected, 0, total_rows - 1);
                focused_roster_slot = st.party_vm.rows[static_cast<size_t>(visible_ids[static_cast<size_t>(sel)])].roster_slot;
            }

            if (modal_swap || party_content) {
                const auto btns = party_ui::compute_review_buttons(G.right_card, sc, L.compact);
                const auto sw_cmd = st.swap.handle_party_action(in, st.live_gate, focused_roster_slot, btns);
                if (sw_cmd.kind == party_ui::SwapCommandKind::SubmitPlan) {
                    submit_plan = sw_cmd.plan;
                    cmd.kind = shell::CommandKind::Consumed;
                } else if (sw_cmd.kind == party_ui::SwapCommandKind::Consumed || modal_swap) {
                    cmd.kind = shell::CommandKind::Consumed;
                }
            }

            if (cmd.kind == shell::CommandKind::None) {
                const auto prev_sec = st.ctrl.active_section();
                cmd = st.ctrl.handle_input(in, L, G, sc, total_rows, shell::kPartyFilterCount);
                if (st.ctrl.active_section() != prev_sec) {
                    st.swap.on_leave_page();
                    update_bridge = true;
                    bridge_active = (st.ctrl.active_section() == shell::Section::Party) || st.swap.is_pending();
                }
            }

            // Recompute impact immediately when Review enters on this frame.
            const auto& store = guide::shared_codex_store();
            const uint64_t sig = plan_signature(st.swap.staged_plan(), store.loaded);
            if (sig != st.last_impact_sig) {
                st.last_impact_sig = sig;
                if (st.swap.staged_plan()) {
                    st.impact = party_ui::compute_party_impact(store.loaded ? &store.index : nullptr,
                                                              st.live_snap, *st.swap.staged_plan());
                } else {
                    st.impact = {};
                }
            }
        }

        if (submit_plan) {
            const auto res = xc2::inventory::submit_formation(*submit_plan);
            auto& st = mod();
            std::lock_guard<std::mutex> lock(st.mu);
            st.swap.note_submit_result(res);
            return true;
        }
        if (update_bridge) sync_status_bridge(bridge_active);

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
        draw_shell_frame(c, safe_rect, alpha, st.ctrl, st.party_vm, ui::hub_english(),
                         &st.swap, &st.live_gate, &st.impact, st.last_now_sec);
    };
    ui::register_hub_module(std::move(d));
}

void shutdown_shell() {
    {
        auto& s = mod();
        std::lock_guard<std::mutex> lk(s.mu);
        s.open = false;
        s.ctrl.on_close();
        s.swap.on_leave_page();
        s.backdrop.release();
    }
    sync_status_bridge(false);
}

}  // namespace xc2::alvis
