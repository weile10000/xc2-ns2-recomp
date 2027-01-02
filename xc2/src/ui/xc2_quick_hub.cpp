// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/xc2_hub_language.h"
#include "ui/xc2_quick_hub.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/services.h"
#include "xc2_nav_mesh.h"
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include "nxrt/gfx.h"
#include "nxrt/input_arbiter.h"
#include "nxrt/log.h"
#include "nxrt/overlay_canvas.h"
#include "nxrt/play.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_pad_labels.h"
#include "ui/xc2_quick_hub_logic.h"
#include "ui/xc2_ui_sfx.h"
#include "xc2_prompts.h"

namespace xc2::ui {
namespace {

constexpr const char* kTag = "xc2.ui";

// Build both sets of area labels off the present thread. The native save
// stores a map-jump ID, which is distinct from the live field map ID.
struct SaveAreas {
    std::map<uint32_t, std::string> names[2];
};
std::atomic<std::shared_ptr<const SaveAreas>> areas;
std::future<std::shared_ptr<SaveAreas>> area_job;

std::shared_ptr<SaveAreas> load_areas() {
    auto result = std::make_shared<SaveAreas>();
    std::vector<uint8_t> common, ms;
    nav::ArchiveTable maps, jumps, messages;
    if (!nav::read_archive_file("/bdat/common.bdat", common) || !maps.load(common, "FLD_maplist"))
        return result;
    for (int i = 0; i < 2; ++i) {
        if (!nav::read_archive_file(i ? "/bdat/gb/common_ms.bdat" : "/bdat/cn/common_ms.bdat", ms) ||
            !messages.load(ms, "fld_mapinfo")) continue;
        for (auto table : {"SYS_MapJumpList", "SYS_MapJumpEvList"}) {
            if (!jumps.load(common, table)) continue;
            for (uint32_t row = 0; row < jumps.count; ++row) {
                auto id = jumps.number(row, "MapList");
                if (!id) continue;
                auto name = maps.number(id - maps.first, "nameID");
                auto text = messages.text(name - messages.first, "name");
                if (!text.empty()) result->names[i].try_emplace(jumps.first + row, std::move(text));
            }
        }
    }
    return result;
}

struct QueuedAction {
    bool language = false;
    bool pad_rs_click = false;
    bool tab_prev = false;
    bool tab_next = false;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;
    bool cancel = false;
    bool action_x = false;
    bool action_y = false;
    bool action_l = false;
    bool reset_view = false;
    bool toggle_pure_view = false;
    bool toggle_hud_hide = false;
    bool take_screenshot = false;
    bool toggle_voice_drawer = false;
    bool mouse_click = false;
    bool mouse_down = false;
    bool mouse_pan_click = false;
    bool mouse_pan_down = false;
    float mouse_nx = -1.f;
    float mouse_ny = -1.f;
    bool mouse_valid = false;
    float mouse_wheel_y = 0.f;
};

struct HubState {
    std::atomic<bool> enabled{false};
    std::atomic<bool> fitting_unavailable{false};
    std::atomic<bool> hub_open{false};
    std::atomic<bool> hub_locked{false};
    std::atomic<bool> hub_expanded{false};
    bool hub_expanded_loaded = false;
    std::atomic<float> hub_text_scale{1.0f};
    bool hub_text_scale_loaded = false;
    std::atomic<bool> pending_open_after_cap{false};
    std::atomic<float> anim_time{0.f};
    std::atomic<float> hub_open_t{0.f};
    std::atomic<uint32_t> last_vp_w{1920};
    std::atomic<uint32_t> last_vp_h{1080};

    nxrt::gfx::Renderer* renderer = nullptr;
    uint32_t toast_token = 0;
    uint32_t hub_token = 0;

    // Clean (overlay-free) frame capture buffer for save thumbnails (SDR / HDR10 / scRGB tonemapped RGBA8).
    std::mutex cap_mu;
    bool cap_in_flight = false;
    bool cap_requested = false;
    std::vector<uint8_t> cap_staging;
    uint32_t cap_staging_w = 0;
    uint32_t cap_staging_h = 0;
    std::vector<uint8_t> clean_rgba;
    uint32_t clean_w = 0;
    uint32_t clean_h = 0;
    uint64_t clean_gen = 0;

    std::mutex mu;
    std::vector<HubModuleDesc> modules;
    std::vector<HubModuleDesc> bg_modules;
    int active_tab = 0;
    std::string pending_module_id;
    std::string last_shell_tab_id = "save_slots";
    bool open_notified = false;
    logic::ToastQueue toasts;
    std::vector<logic::ToastItem> draw_toasts;

    std::mutex input_mu;
    std::vector<QueuedAction> queued;
    float latest_mouse_nx = -1.f;
    float latest_mouse_ny = -1.f;
    bool latest_mouse_valid = false;
    bool latest_mouse_down = false;
    bool latest_mouse_pan_down = false;
    float latest_stick_lx = 0.f;
    float latest_stick_ly = 0.f;
    float latest_stick_rx = 0.f;
    float latest_stick_ry = 0.f;
    bool latest_pad_ls_held = false;
    bool latest_zoom_in = false;
    bool latest_zoom_out = false;

    // HID-thread-only edge/repeat trackers.
    bool prev_f2 = false;
    bool prev_esc = false;
    bool prev_enter = false;
    bool prev_language = false;
    bool prev_tab_prev = false;
    bool prev_tab_next = false;
    bool prev_x = false;
    bool prev_y = false;
    bool prev_l = false;
    bool prev_r = false;
    bool prev_pure = false;
    bool prev_hud_hide = false;
    bool prev_screenshot = false;
    bool prev_voice = false;
    bool prev_ls = false;
    bool prev_rs = false;
    bool ls_used_for_pan = false;
    bool prev_a = false;
    bool prev_b = false;
    bool prev_lmb = false;
    bool prev_pan_mb = false;
    logic::StickAxisGate stick_x_gate;
    logic::StickAxisGate stick_y_gate;
    logic::DirectionalRepeater rep_up;
    logic::DirectionalRepeater rep_down;
    logic::DirectionalRepeater rep_left;
    logic::DirectionalRepeater rep_right;
};

HubState& st() {
    static HubState s;
    return s;
}

nxrt::gfx::RectF to_gfx_rect(const logic::Rect2D& r) { return {r.x, r.y, r.w, r.h}; }
logic::Rect2D to_logic_rect(const nxrt::gfx::RectF& r) { return {r.x, r.y, r.w, r.h}; }

void set_hub_open(bool want) {
    auto& s = st();
    if (want) {
        if (nxrt::input::global_arbiter().has_higher_active_layer(nxrt::input::InputLayerId::ModalOverlay)) {
            return;
        }
        if (!s.hub_open.load(std::memory_order_acquire) && nxrt::play::overlay_blocks_game()) {
            return;
        }
        // Defer visual open by 1 frame so we can grab an overlay-free scene thumbnail first!
        if (s.renderer && !s.hub_open.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(s.cap_mu);
            s.cap_requested = true;
            s.pending_open_after_cap.store(true, std::memory_order_release);
            // Still claim ModalOverlay immediately so input is locked from frame 0.
            // Always start in F2 top-bar browse state (remembering the last active tab).
            s.hub_locked.store(false, std::memory_order_release);
            s.hub_open.store(true, std::memory_order_release);
            nxrt::input::global_arbiter().set_layer_active(
                nxrt::input::InputLayerId::ModalOverlay, true, nxrt::input::LayerPolicy::modal_all());
            NXLOG_I(kTag, "ConduitRT QuickHub opened (capturing clean scene thumbnail)");
            return;
        }
    } else {
        s.pending_open_after_cap.store(false, std::memory_order_release);
        s.hub_locked.store(false, std::memory_order_release);
    }

    const bool prev = s.hub_open.exchange(want, std::memory_order_acq_rel);
    if (prev == want) return;
    if (want) s.hub_locked.store(false, std::memory_order_release);
    nxrt::input::global_arbiter().set_layer_active(
        nxrt::input::InputLayerId::ModalOverlay, want, nxrt::input::LayerPolicy::modal_all());
    NXLOG_I(kTag, "ConduitRT QuickHub %s", want ? "opened" : "closed");
}

void draw_toast(const nxrt::gfx::CanvasBuildCtx& c) {
    auto& s = st();
    if (!s.enabled.load(std::memory_order_relaxed)) return;
    // Keep clean thumbnail capture completely free of Toast overlay too.
    if (s.pending_open_after_cap.load(std::memory_order_acquire)) return;

    std::vector<logic::ToastItem> items;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.draw_toasts.empty()) return;
        items = s.draw_toasts;
    }

    const float sc = c.scale;
    const float card_w = 432.f * sc;
    const float card_h = 74.f * sc;
    const float gap = 10.f * sc;
    float cur_y = c.safe_rect.y + 24.f * sc;

    const WilayAtlas* face = nullptr;
    for (const auto& it : items) {
        const float a = it.alpha();
        if (a <= 0.005f) continue;
        const float slide = (1.f - it.slide_t()) * 22.f * sc;
        const float x = c.safe_rect.x + 26.f * sc - slide;

        nxrt::gfx::SdfDrawParams card{};
        card.x = x; card.y = cur_y; card.w = card_w; card.h = card_h;
        card.bevel_px = 12.f * sc;
        card.border_px = 1.6f * sc;
        card.glow_softness_px = 7.f * sc;
        card.focus_t = 0.35f;
        card.alpha = a * 0.96f;
        card.fill_rgba0 = 0x0A182AE8u;
        card.fill_rgba1 = 0x050C17F0u;
        card.border_rgba = it.accent_rgba;
        card.glow_rgba = (it.accent_rgba & 0xFFFFFF00u) | 0x4Cu;
        card.mode = nxrt::gfx::SdfMode::ChamferBox;
        c.emit_sdf(card);

        float tx = x + 18.f * sc;
        if (it.face_cell >= 0) {
            if (!face) face = acquire_wilay("/menu/image/face.wilay");
            AtlasCellUV uv{};
            if (compute_cell_uv(face, 256u, static_cast<uint32_t>(it.face_cell), 0.03f, uv)) {
                const float dia = 54.f * sc;
                nxrt::gfx::SdfDrawParams p{};
                p.x = x + 12.f * sc; p.y = cur_y + (card_h - dia) * 0.5f; p.w = dia; p.h = dia;
                p.border_px = 1.6f * sc; p.glow_softness_px = 4.f * sc; p.alpha = a;
                p.fill_rgba0 = 0xFFFFFFFFu; p.fill_rgba1 = 0xFFFFFFFFu;
                p.border_rgba = 0xF5D27AFFu; p.glow_rgba = 0x5CE1E655u;
                p.mode = nxrt::gfx::SdfMode::DiamondTex;
                p.u0 = uv.u0; p.v0 = uv.v0; p.u1 = uv.u1; p.v1 = uv.v1;
                c.emit_sdf(p, uv.tex_handle);
                tx = x + 78.f * sc;
            }
        } else {
            nxrt::gfx::SdfDrawParams bar{};
            bar.x = x + 10.f * sc; bar.y = cur_y + 14.f * sc; bar.w = 3.5f * sc; bar.h = card_h - 28.f * sc;
            bar.radius_px = 1.5f * sc; bar.border_px = 0.f; bar.glow_softness_px = 3.f * sc; bar.alpha = a;
            bar.fill_rgba0 = it.accent_rgba; bar.fill_rgba1 = it.accent_rgba;
            bar.border_rgba = 0u; bar.glow_rgba = (it.accent_rgba & 0xFFFFFF00u) | 0x66u;
            bar.mode = nxrt::gfx::SdfMode::RoundBox;
            c.emit_sdf(bar);
            tx = x + 24.f * sc;
        }

        const uint32_t alpha_byte = static_cast<uint32_t>(std::clamp(a * 255.f, 0.f, 255.f));
        const uint32_t title_col = 0xF0FAFF00u | alpha_byte;
        const uint32_t out_col = 0x03091200u | static_cast<uint32_t>(std::clamp(a * 224.f, 0.f, 224.f));
        const uint32_t sub_col = 0x9BD4E800u | static_cast<uint32_t>(std::clamp(a * 235.f, 0.f, 235.f));
        c.text_outlined(tx, cur_y + 13.f * sc, 16.5f * sc, title_col, out_col, hub_message(it.title).c_str());
        if (!it.subtitle.empty()) {
            c.text(tx, cur_y + 39.f * sc, 13.5f * sc, sub_col, hub_message(it.subtitle).c_str());
        }
        cur_y += card_h + gap;
    }
}

void draw_quick_hub(const nxrt::gfx::CanvasBuildCtx& c) {
    auto& s = st();
    if (!s.enabled.load(std::memory_order_relaxed)) return;
    s.last_vp_w.store(c.width, std::memory_order_relaxed);
    s.last_vp_h.store(c.height, std::memory_order_relaxed);

    // Wait 1 frame while capturing the clean (overlay-free) scene thumbnail.
    if (s.pending_open_after_cap.load(std::memory_order_acquire)) return;

    const float open_t = s.hub_open_t.load(std::memory_order_relaxed);
    if (open_t <= 0.005f) return;

    const float text_scale = logic::clamp_hub_text_scale(s.hub_text_scale.load(std::memory_order_relaxed));
    nxrt::gfx::CanvasBuildCtx scaled_c = c;
    scaled_c.scale = c.scale * text_scale;
    const float sc = scaled_c.scale;
    const bool expanded = s.hub_expanded.load(std::memory_order_relaxed);
    const logic::HubLayout L = logic::compute_hub_layout(to_logic_rect(c.safe_rect), sc, open_t, expanded);

    const bool locked_early = s.hub_locked.load(std::memory_order_acquire);
    bool will_be_exclusive = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.modules.empty()) {
            const int idx = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
            will_be_exclusive = s.modules[static_cast<size_t>(idx)].full_bleed && locked_early;
        }
    }

    // Full-screen backdrop scrim (opaque deep navy in exclusive full-bleed Alvis to prevent ultrawide edge bleed).
    {
        nxrt::gfx::SdfDrawParams scrim{};
        scrim.x = c.output_rect.x; scrim.y = c.output_rect.y; scrim.w = c.output_rect.w; scrim.h = c.output_rect.h;
        scrim.bevel_px = 0.f; scrim.border_px = 0.f; scrim.glow_softness_px = 0.f;
        scrim.alpha = will_be_exclusive ? (open_t * 0.98f) : (open_t * 0.48f);
        scrim.fill_rgba0 = will_be_exclusive ? 0x040B16FFu : 0x020710D8u;
        scrim.fill_rgba1 = will_be_exclusive ? 0x030812FFu : 0x020710D8u;
        scrim.mode = nxrt::gfx::SdfMode::RoundBox;
        c.emit_sdf(scrim);
    }

    struct TabHeader {
        const char* title;
        const char* subtitle;
        const char* footer_hint;
    };
    std::vector<TabHeader> tabs;
    int active = 0;
    bool active_full_bleed = false;
    std::function<void(const nxrt::gfx::CanvasBuildCtx&, const nxrt::gfx::RectF&, float)> active_draw;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        active = s.modules.empty() ? 0 : std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
        tabs.reserve(s.modules.size());
        for (const auto& m : s.modules) {
            const bool english = hub_english();
            tabs.push_back({english && m.title_en ? m.title_en : (m.title ? m.title : "Module"),
                            english && m.subtitle_en ? m.subtitle_en : (m.subtitle ? m.subtitle : ""),
                            english && m.footer_en ? m.footer_en : m.footer_hint});
        }
        if (!s.modules.empty()) {
            const auto& cur = s.modules[static_cast<size_t>(active)];
            active_full_bleed = cur.full_bleed;
            active_draw = cur.on_draw;
        }
    }

    const bool locked = s.hub_locked.load(std::memory_order_acquire);
    if (active_full_bleed && locked) {
        if (active_draw) {
            active_draw(scaled_c, c.safe_rect, open_t);
        }
        return;
    }

    // Main chamfered panel.
    {
        nxrt::gfx::SdfDrawParams panel{};
        panel.x = L.panel.x; panel.y = L.panel.y; panel.w = L.panel.w; panel.h = L.panel.h;
        panel.bevel_px = 20.f * sc; panel.border_px = 2.0f * sc; panel.glow_softness_px = 14.f * sc;
        panel.focus_t = 0.38f + 0.12f * std::sin(s.anim_time.load(std::memory_order_relaxed) * 1.4f);
        panel.alpha = open_t;
        panel.fill_rgba0 = 0x0A172AF2u; panel.fill_rgba1 = 0x040B16F8u;
        panel.border_rgba = 0x6BE7F8FFu; panel.glow_rgba = 0x2AB8E05Cu;
        panel.mode = nxrt::gfx::SdfMode::ChamferBox;
        c.emit_sdf(panel);
    }

    const uint32_t a_byte = static_cast<uint32_t>(std::clamp(open_t * 255.f, 0.f, 255.f));
    const uint32_t out_col = 0x03091200u | static_cast<uint32_t>(std::clamp(open_t * 232.f, 0.f, 232.f));

    c.text_outlined(L.header.x + 4.f * sc, L.header.y + 2.f * sc, 22.f * sc,
                    0xF2FBFF00u | a_byte, out_col, "◆  QUICK HUB");
    if (!tabs.empty() && tabs[static_cast<size_t>(active)].subtitle[0] != '\0') {
        c.text(L.header.x + 178.f * sc, L.header.y + 8.f * sc, 14.f * sc,
               0x9BD4E800u | static_cast<uint32_t>(std::clamp(open_t * 230.f, 0.f, 230.f)),
               tabs[static_cast<size_t>(active)].subtitle);
    }
    const auto& pl = pad_labels(pad_label_style_from_int(xc2::prompts::active_prompt_style()));
    char top_hint_buf[160];
    if (!locked) {
        if (hub_english()) {
            std::snprintf(top_hint_buf, sizeof(top_hint_buf), "[%s / Left-Right] Switch   [%s] Enter   [%s / F2] Close",
                          pl.lr, pl.confirm, pl.cancel);
        } else {
            std::snprintf(top_hint_buf, sizeof(top_hint_buf), "[%s · ←/→] 切换大项   [%s] 锁定进入   [%s / F2] 关闭",
                          pl.lr, pl.confirm, pl.cancel);
        }
    } else {
        if (hub_english()) {
            std::snprintf(top_hint_buf, sizeof(top_hint_buf), "[%s] Sub-tabs   [%s] Back to Top Bar   [F2] Close",
                          pl.lr, pl.cancel);
        } else {
            std::snprintf(top_hint_buf, sizeof(top_hint_buf), "[%s] 子项页签   [%s] 返回顶栏   [F2] 关闭",
                          pl.lr, pl.cancel);
        }
    }
    const char* top_hint = top_hint_buf;
    float hw = 0.f, hh = 0.f;
    c.measure_text(13.5f * sc, top_hint, &hw, &hh);
    c.text(L.header.x + L.header.w - hw, L.header.y + 9.f * sc, 13.5f * sc,
           0x87AFC400u | static_cast<uint32_t>(std::clamp(open_t * 224.f, 0.f, 224.f)), top_hint);

    {
        const auto er = logic::expand_button(L.tab_bar, sc);
        nxrt::gfx::SdfDrawParams eb{};
        eb.x = er.x; eb.y = er.y; eb.w = er.w; eb.h = er.h;
        eb.mode = nxrt::gfx::SdfMode::ChamferBox;
        eb.bevel_px = 7.f * sc; eb.border_px = 1.3f * sc; eb.alpha = open_t;
        eb.fill_rgba0 = expanded ? 0x174462FFu : 0x0A1B2EE0u;
        eb.fill_rgba1 = expanded ? 0x102F4AFFu : 0x071526E0u;
        eb.border_rgba = expanded ? 0x6BE7F8FFu : 0x4A85A388u;
        c.emit_sdf(eb);
        const char* ename = expanded ? xc2::ui::tr("还原", "Compact") : xc2::ui::tr("全屏", "Expand");
        float ew = 0, eh = 0;
        c.measure_text(14.5f * sc, ename, &ew, &eh);
        c.text(er.x + (er.w - ew) * 0.5f, er.y + (er.h - eh) * 0.5f, 14.5f * sc,
               (expanded ? 0x8CF2FFFFu : 0xA8C8DA00u) | a_byte, ename);
    }

    {
        const auto fr = logic::font_scale_button(L.tab_bar, sc);
        const int pct = logic::hub_text_scale_percent(text_scale);
        const bool boosted = pct > 100;
        nxrt::gfx::SdfDrawParams fb{};
        fb.x = fr.x; fb.y = fr.y; fb.w = fr.w; fb.h = fr.h;
        fb.mode = nxrt::gfx::SdfMode::ChamferBox;
        fb.bevel_px = 7.f * sc; fb.border_px = 1.3f * sc; fb.alpha = open_t;
        fb.fill_rgba0 = boosted ? 0x174462FFu : 0x0A1B2EE0u;
        fb.fill_rgba1 = boosted ? 0x102F4AFFu : 0x071526E0u;
        fb.border_rgba = boosted ? 0x6BE7F8FFu : 0x4A85A388u;
        c.emit_sdf(fb);
        char fname[24];
        std::snprintf(fname, sizeof(fname), "%s %d%%", hub_english() ? "A" : "字", pct);
        float fw = 0, fh = 0;
        c.measure_text(14.5f * sc, fname, &fw, &fh);
        c.text(fr.x + (fr.w - fw) * 0.5f, fr.y + (fr.h - fh) * 0.5f, 14.5f * sc,
               (boosted ? 0x8CF2FFFFu : 0xA8C8DA00u) | a_byte, fname);
    }

    const auto left = logic::language_button(L.tab_bar, false, sc);
    c.text(left.x - 64.f * sc, left.y + 9.f * sc, 13.f * sc, 0x94BDD500u | a_byte, "[G / R3]");
    for (bool english : {false, true}) {
        const auto r = logic::language_button(L.tab_bar, english, sc);
        const bool selected = hub_english() == english;
        nxrt::gfx::SdfDrawParams chip{};
        chip.x = r.x; chip.y = r.y; chip.w = r.w; chip.h = r.h;
        chip.mode = nxrt::gfx::SdfMode::ChamferBox;
        chip.bevel_px = 7.f * sc; chip.border_px = 1.3f * sc; chip.alpha = open_t;
        chip.fill_rgba0 = selected ? 0x174462FFu : 0x0A1B2EE0u;
        chip.fill_rgba1 = selected ? 0x102F4AFFu : 0x071526E0u;
        chip.border_rgba = selected ? 0xF5D27AFFu : 0x4A85A388u;
        c.emit_sdf(chip);
        const char* name = english ? "EN" : "中文";
        float w = 0, h = 0;
        c.measure_text(15.f * sc, name, &w, &h);
        c.text(r.x + (r.w-w)*.5f, r.y + (r.h-h)*.5f, 15.f * sc,
               (selected ? 0xFFE59D00u : 0xA8C8DA00u) | a_byte, name);
    }
    const int ntabs = static_cast<int>(tabs.size());
    for (int i = 0; i < ntabs; ++i) {
        const logic::Rect2D tr = logic::compute_tab_rect(L.tab_bar, i, ntabs, sc);
        const bool sel = (i == active);
        const bool bar_focus = sel && !locked;
        nxrt::gfx::SdfDrawParams tab{};
        tab.x = tr.x; tab.y = tr.y; tab.w = tr.w; tab.h = tr.h;
        tab.bevel_px = 8.f * sc; tab.border_px = bar_focus ? 2.1f * sc : sel ? 1.5f * sc : 1.0f * sc;
        tab.glow_softness_px = bar_focus ? 9.f * sc : sel ? 4.f * sc : 0.f;
        tab.focus_t = bar_focus ? 0.88f : sel ? 0.35f : 0.f;
        tab.alpha = open_t;
        tab.fill_rgba0 = bar_focus ? 0x263B58F2u : sel ? 0x13304DE8u : 0x0B192CCCu;
        tab.fill_rgba1 = bar_focus ? 0x182840F2u : sel ? 0x0D223AE8u : 0x071220CCu;
        tab.border_rgba = bar_focus ? 0xF5D27AFFu : sel ? 0x6BE7F8FFu : 0x4A85A388u;
        tab.glow_rgba = bar_focus ? 0xF5D27A78u : 0x5CE1E644u;
        tab.mode = nxrt::gfx::SdfMode::ChamferBox;
        c.emit_sdf(tab);

        float tw = 0.f, th = 0.f;
        c.measure_text(15.f * sc, tabs[static_cast<size_t>(i)].title, &tw, &th);
        c.text(tr.x + (tr.w - tw) * 0.5f, tr.y + (tr.h - th) * 0.5f, 15.f * sc,
               bar_focus ? (0xFFF6DC00u | a_byte)
                         : sel ? (0xB8F4FF00u | a_byte)
                               : (0xA8C8DA00u | static_cast<uint32_t>(std::clamp(open_t * 224.f, 0.f, 224.f))),
               tabs[static_cast<size_t>(i)].title);
    }

    {
        nxrt::gfx::SdfDrawParams div{};
        div.x = L.body.x; div.y = L.tab_bar.y + L.tab_bar.h + 8.f * sc; div.w = L.body.w; div.h = 1.2f * sc;
        div.alpha = open_t * 0.55f;
        div.fill_rgba0 = 0x5CE1E688u; div.fill_rgba1 = 0x5CE1E622u;
        div.mode = nxrt::gfx::SdfMode::RoundBox;
        c.emit_sdf(div);
    }

    if (active_draw) {
        active_draw(scaled_c, to_gfx_rect(L.body), open_t);
    } else {
        c.text(L.body.x + 16.f * sc, L.body.y + 18.f * sc, 16.f * sc,
               0xA8C8DA00u | a_byte, xc2::ui::tr("暂无已注册模块", "No modules available"));
    }

    const char* foot = (!tabs.empty() && tabs[static_cast<size_t>(active)].footer_hint)
                           ? tabs[static_cast<size_t>(active)].footer_hint
                           : xc2::ui::tr("[↑/↓] 选择   [A / Enter / 双击] 确认   [B / Esc] 返回或关闭", "[↑/↓] Select   [A / Enter] Confirm   [B / Esc] Back");
    c.text(L.footer.x + 2.f * sc, L.footer.y + 4.f * sc, 13.f * sc,
           0x8BA8BC00u | static_cast<uint32_t>(std::clamp(open_t * 230.f, 0.f, 230.f)), foot);
}

}  // namespace

std::string hub_save_area(uint32_t jump_id, bool torna, const std::string& original) {
    if (hub_language.load() != HubLanguage::Follow) {
        if (torna) return tr("黄金之国伊拉", "Torna");
        if (auto cache = areas.load()) {
            const auto& names = cache->names[hub_english() ? 1 : 0];
            if (auto it = names.find(jump_id); it != names.end()) return it->second;
        }
    }
    return hub_message(original);
}

void register_hub_module(HubModuleDesc desc) {
    if (!desc.id || !desc.title) return;
    auto& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    auto& dst = desc.hidden ? s.bg_modules : s.modules;
    auto& other = desc.hidden ? s.modules : s.bg_modules;
    other.erase(std::remove_if(other.begin(), other.end(),
                               [&](const HubModuleDesc& m) { return m.id && std::string(m.id) == desc.id; }),
                other.end());
    for (auto& m : dst) {
        if (m.id && std::string(m.id) == desc.id) {
            m = std::move(desc);
            return;
        }
    }
    dst.push_back(std::move(desc));
    std::stable_sort(dst.begin(), dst.end(),
                     [](const HubModuleDesc& a, const HubModuleDesc& b) { return a.order < b.order; });
}

bool switch_hub_module(const char* id) {
    if (!id || !*id) return false;
    auto& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    for (const auto& m : s.modules) {
        if (m.id && std::string(m.id) == id) {
            s.pending_module_id = id;
            return true;
        }
    }
    return false;
}

bool return_to_hub_shell() {
    auto& s = st();
    std::function<void()> unlock_cb;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.hub_locked.exchange(false, std::memory_order_acq_rel) && !s.modules.empty()) {
            const int active = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
            unlock_cb = s.modules[static_cast<size_t>(active)].on_unlock;
        }
    }
    if (unlock_cb) unlock_cb();
    return true;
}

void push_toast(std::string title, std::string subtitle, uint32_t accent_rgba,
                float duration_sec, int32_t opt_face_cell) {
    auto& s = st();
    if (!s.enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lk(s.mu);
    s.toasts.push(std::move(title), std::move(subtitle), accent_rgba, duration_sec, opt_face_cell);
}

bool copy_latest_clean_frame(std::vector<uint8_t>* out_rgba, uint32_t* out_w, uint32_t* out_h,
                             uint64_t* out_gen) {
    auto& s = st();
    std::lock_guard<std::mutex> lk(s.cap_mu);
    if (s.clean_rgba.empty() || s.clean_w == 0 || s.clean_h == 0) return false;
    if (out_rgba) *out_rgba = s.clean_rgba;
    if (out_w) *out_w = s.clean_w;
    if (out_h) *out_h = s.clean_h;
    if (out_gen) *out_gen = s.clean_gen;
    return true;
}

uint64_t request_clean_frame_capture() {
    auto& s = st();
    if (!s.renderer || s.hub_open.load(std::memory_order_acquire)) return 0;
    std::lock_guard<std::mutex> lk(s.cap_mu);
    s.cap_requested = true;
    return s.clean_gen + 1u;
}

void init_quick_hub(nxrt::gfx::Renderer* renderer) {
    auto& s = st();
    s.renderer = renderer;
    const bool en = nxrt::config_get_bool("xc2", "ui_conduit", true);
    s.fitting_unavailable.store(false);
    if (!en) return;

    using L = nxrt::services::Language;
    const auto language = nxrt::services::profile().language;
    hub_language.store(language == L::AmericanEnglish || language == L::BritishEnglish
                       ? HubLanguage::English : HubLanguage::Follow);
    nxrt::gfx::CanvasDesc toast_desc{};
    toast_desc.anchor_safe_16x9 = true;
    toast_desc.allow_sbs_mirror = true;
    s.toast_token = nxrt::gfx::register_canvas(nxrt::gfx::CanvasLayerId::Toast, toast_desc, draw_toast);

    nxrt::gfx::CanvasDesc hub_desc{};
    hub_desc.anchor_safe_16x9 = true;
    hub_desc.allow_sbs_mirror = true;
    s.hub_token = nxrt::gfx::register_canvas(nxrt::gfx::CanvasLayerId::ModalHub, hub_desc, draw_quick_hub);

    if (!s.hub_token) {
        shutdown_quick_hub();
        return;
    }
    s.enabled.store(true, std::memory_order_release);
    push_toast(tr("ConduitRT Quick Hub 就绪", "ConduitRT Quick Hub ready"),
               tr("按 [F2] 打开存档管理、世界图鉴和 Alvis 界面", "Press [F2] for saves, World Codex and Alvis UI"), 0x62E2F5FFu, 4.0f, 8);
    NXLOG_I(kTag, "ConduitRT QuickHub armed ([xc2] ui_conduit = true, press F2 to toggle)");
}

void shutdown_quick_hub() {
    auto& s = st();
    s.pending_open_after_cap.store(false, std::memory_order_release);
    if (s.hub_open.exchange(false, std::memory_order_acq_rel)) {
        nxrt::input::global_arbiter().set_layer_active(nxrt::input::InputLayerId::ModalOverlay, false);
    }
    if (s.toast_token) {
        nxrt::gfx::unregister_canvas(s.toast_token);
        s.toast_token = 0;
    }
    if (s.hub_token) {
        nxrt::gfx::unregister_canvas(s.hub_token);
        s.hub_token = 0;
    }
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.toasts.clear();
        s.draw_toasts.clear();
        s.open_notified = false;
    }
    {
        std::lock_guard<std::mutex> lk(s.cap_mu);
        s.clean_rgba.clear();
        s.cap_staging.clear();
        s.cap_in_flight = false;
        s.cap_requested = false;
    }
    s.renderer = nullptr;
    s.enabled.store(false, std::memory_order_relaxed);
}

bool legacy_appearance_ui() {
    return !quick_hub_enabled() || st().fitting_unavailable.load();
}

void set_fitting_unavailable(bool unavailable) {
    st().fitting_unavailable.store(unavailable);
}

bool quick_hub_enabled() { return st().enabled.load(std::memory_order_relaxed); }
bool quick_hub_open() { return st().hub_open.load(std::memory_order_acquire); }
bool quick_hub_locked() { return st().hub_locked.load(std::memory_order_acquire); }
void close_quick_hub() { set_hub_open(false); }

void poll_quick_hub_input(const RawHubPoll& raw) {
    auto& s = st();
    if (!s.enabled.load(std::memory_order_relaxed)) return;

    if (!raw.focused) {
        s.prev_language = s.prev_f2 = s.prev_esc = s.prev_enter = s.prev_tab_prev = s.prev_tab_next = false;
        s.prev_x = s.prev_y = s.prev_l = s.prev_r = s.prev_pure = s.prev_hud_hide = s.prev_screenshot = s.prev_voice = s.prev_ls = s.prev_rs = false;
        s.ls_used_for_pan = false;
        s.prev_a = s.prev_b = s.prev_lmb = s.prev_pan_mb = false;
        s.stick_x_gate.reset(); s.stick_y_gate.reset();
        s.rep_up.reset(); s.rep_down.reset(); s.rep_left.reset(); s.rep_right.reset();
        return;
    }

    const bool pan_mb_now = raw.mouse_right_down || raw.mouse_middle_down;
    const bool language_edge = raw.language_down && !s.prev_language;
    s.prev_language = raw.language_down;
    const bool f2_edge = raw.f2_down && !s.prev_f2;
    const bool esc_edge = raw.esc_down && !s.prev_esc;
    const bool enter_edge = raw.enter_down && !s.prev_enter;
    const bool tab_prev_edge = raw.tab_prev_down && !s.prev_tab_prev;
    const bool tab_next_edge = raw.tab_next_down && !s.prev_tab_next;
    const bool x_edge = raw.action_x_down && !s.prev_x;
    const bool y_edge = raw.action_y_down && !s.prev_y;
    const bool l_edge = raw.action_l_down && !s.prev_l;
    const bool r_edge = raw.reset_view_down && !s.prev_r;
    const bool pure_key_edge = raw.pure_view_down && !s.prev_pure;
    const bool hud_hide_edge = raw.hud_hide_down && !s.prev_hud_hide;
    const bool screenshot_edge = raw.screenshot_down && !s.prev_screenshot;
    const bool voice_edge = raw.voice_drawer_down && !s.prev_voice;
    const bool rs_edge = raw.pad_rs_down && !s.prev_rs;
    if (raw.pad_ls_down && (std::abs(raw.stick_lx) > 6500 || std::abs(raw.stick_ly) > 6500)) {
        s.ls_used_for_pan = true;
    }
    const bool ls_tap_edge = !raw.pad_ls_down && s.prev_ls && !s.ls_used_for_pan;
    if (!raw.pad_ls_down) s.ls_used_for_pan = false;
    const bool a_edge = raw.pad_a_down && !s.prev_a;
    const bool b_edge = raw.pad_b_down && !s.prev_b;
    const bool lmb_edge = raw.mouse_left_down && !s.prev_lmb;
    const bool pan_mb_edge = pan_mb_now && !s.prev_pan_mb;

    s.prev_f2 = raw.f2_down;
    s.prev_esc = raw.esc_down;
    s.prev_enter = raw.enter_down;
    s.prev_tab_prev = raw.tab_prev_down;
    s.prev_tab_next = raw.tab_next_down;
    s.prev_x = raw.action_x_down;
    s.prev_y = raw.action_y_down;
    s.prev_l = raw.action_l_down;
    s.prev_r = raw.reset_view_down;
    s.prev_pure = raw.pure_view_down;
    s.prev_hud_hide = raw.hud_hide_down;
    s.prev_screenshot = raw.screenshot_down;
    s.prev_voice = raw.voice_drawer_down;
    s.prev_ls = raw.pad_ls_down;
    s.prev_rs = raw.pad_rs_down;
    s.prev_a = raw.pad_a_down;
    s.prev_b = raw.pad_b_down;
    s.prev_lmb = raw.mouse_left_down;
    s.prev_pan_mb = pan_mb_now;

    const bool open = s.hub_open.load(std::memory_order_acquire);
    const bool higher_active =
        nxrt::input::global_arbiter().has_higher_active_layer(nxrt::input::InputLayerId::ModalOverlay);

    if (higher_active) {
        s.rep_up.reset(); s.rep_down.reset(); s.rep_left.reset(); s.rep_right.reset();
        return;
    }

    if (f2_edge) {
        set_hub_open(!open);
        s.rep_up.reset(); s.rep_down.reset(); s.rep_left.reset(); s.rep_right.reset();
        return;
    }

    if (!open) {
        s.stick_x_gate.reset(); s.stick_y_gate.reset();
        s.rep_up.reset(); s.rep_down.reset(); s.rep_left.reset(); s.rep_right.reset();
        return;
    }

    // While L3 is held for 3D camera panning, suppress stick-driven menu list scrolling.
    const int sx = raw.pad_ls_down ? 0 : s.stick_x_gate.update(raw.stick_lx);
    const int sy = raw.pad_ls_down ? 0 : s.stick_y_gate.update(raw.stick_ly);
    const bool up_edge = s.rep_up.update(raw.up_down || sy > 0, raw.dt_sec);
    const bool down_edge = s.rep_down.update(raw.down_down || sy < 0, raw.dt_sec);
    const bool left_edge = s.rep_left.update(raw.left_down || sx < 0, raw.dt_sec);
    const bool right_edge = s.rep_right.update(raw.right_down || sx > 0, raw.dt_sec);

    const bool pure_edge = pure_key_edge || ls_tap_edge;
    const bool wheel_evt = std::fabs(raw.mouse_wheel_y) > 0.001f;
    const bool any_event = language_edge || rs_edge || tab_prev_edge || tab_next_edge || up_edge || down_edge || left_edge || right_edge ||
                           enter_edge || a_edge || esc_edge || b_edge || x_edge || y_edge || l_edge || r_edge || pure_edge || hud_hide_edge ||
                           screenshot_edge || voice_edge || lmb_edge || pan_mb_edge || wheel_evt;

    auto norm_stick = [](int16_t v) -> float {
        const float f = static_cast<float>(v) / 32767.0f;
        return std::fabs(f) < 0.16f ? 0.f : f;
    };

    std::lock_guard<std::mutex> lk(s.input_mu);
    s.latest_mouse_valid = raw.mouse_valid;
    s.latest_mouse_nx = raw.mouse_nx;
    s.latest_mouse_ny = raw.mouse_ny;
    s.latest_mouse_down = raw.mouse_left_down;
    s.latest_mouse_pan_down = pan_mb_now;
    s.latest_stick_lx = norm_stick(raw.stick_lx);
    s.latest_stick_ly = norm_stick(raw.stick_ly);
    s.latest_stick_rx = norm_stick(raw.stick_rx);
    s.latest_stick_ry = norm_stick(raw.stick_ry);
    s.latest_pad_ls_held = raw.pad_ls_down;
    s.latest_zoom_in = raw.pad_zr_down;
    s.latest_zoom_out = raw.pad_zl_down;
    if (any_event) {
        QueuedAction qa{};
        qa.language = language_edge;
        qa.pad_rs_click = rs_edge;
        qa.tab_prev = tab_prev_edge;
        qa.tab_next = tab_next_edge;
        qa.up = up_edge;
        qa.down = down_edge;
        qa.left = left_edge;
        qa.right = right_edge;
        qa.confirm = enter_edge || a_edge;
        qa.cancel = esc_edge || b_edge;
        qa.action_x = x_edge;
        qa.action_y = y_edge;
        qa.action_l = l_edge;
        qa.reset_view = r_edge;
        qa.toggle_pure_view = pure_edge;
        qa.toggle_hud_hide = hud_hide_edge;
        qa.take_screenshot = screenshot_edge;
        qa.toggle_voice_drawer = voice_edge;
        qa.mouse_click = lmb_edge;
        qa.mouse_down = raw.mouse_left_down;
        qa.mouse_pan_click = pan_mb_edge;
        qa.mouse_pan_down = pan_mb_now;
        qa.mouse_valid = raw.mouse_valid;
        qa.mouse_nx = raw.mouse_nx;
        qa.mouse_ny = raw.mouse_ny;
        qa.mouse_wheel_y = raw.mouse_wheel_y;
        if (s.queued.size() < 32) s.queued.push_back(qa);
    }
}

void tick_quick_hub(float dt_sec) {
    auto& s = st();
    if (!s.enabled.load(std::memory_order_relaxed)) return;

    const float dt = std::clamp(dt_sec, 0.0f, 0.1f);
    const float now_t = s.anim_time.load(std::memory_order_relaxed) + dt;
    s.anim_time.store(now_t, std::memory_order_relaxed);

    // Step 0: drive clean (overlay-free) frame capture state machine on the present thread.
    if (s.renderer) {
        std::lock_guard<std::mutex> lk(s.cap_mu);
        if (s.cap_in_flight && !s.renderer->capture_pending()) {
            s.cap_in_flight = false;
            if (!s.cap_staging.empty() && s.cap_staging_w > 0 && s.cap_staging_h > 0) {
                s.clean_rgba.swap(s.cap_staging);
                s.clean_w = s.cap_staging_w;
                s.clean_h = s.cap_staging_h;
                ++s.clean_gen;
            }
            s.cap_staging.clear();
            s.pending_open_after_cap.store(false, std::memory_order_release);
        }
        if (s.cap_requested && !s.cap_in_flight && !s.renderer->capture_pending()) {
            s.cap_requested = false;
            s.cap_staging.clear();
            s.cap_staging_w = 0;
            s.cap_staging_h = 0;
            s.cap_in_flight = true;
            s.renderer->capture_next_frame_scaled(&s.cap_staging, 320u, 180u, &s.cap_staging_w, &s.cap_staging_h);
        }
    } else if (s.pending_open_after_cap.load(std::memory_order_acquire)) {
        s.pending_open_after_cap.store(false, std::memory_order_release);
    }

    const bool open = s.hub_open.load(std::memory_order_acquire);
    const bool visually_open = open && !s.pending_open_after_cap.load(std::memory_order_acquire);
    const float target = visually_open ? 1.0f : 0.0f;
    const float cur = s.hub_open_t.load(std::memory_order_relaxed);
    const float alpha = 1.0f - std::exp(-18.0f * dt);
    float next = cur + (target - cur) * alpha;
    if (std::fabs(next - target) < 0.002f) next = target;
    s.hub_open_t.store(next, std::memory_order_relaxed);

    std::vector<QueuedAction> actions;
    float hover_nx = -1.f, hover_ny = -1.f;
    bool hover_valid = false;
    bool hover_down = false;
    bool hover_pan_down = false;
    float stick_lx = 0.f, stick_ly = 0.f;
    float stick_rx = 0.f, stick_ry = 0.f;
    bool pad_ls_held = false;
    bool zoom_in = false, zoom_out = false;
    {
        std::lock_guard<std::mutex> lk(s.input_mu);
        actions.swap(s.queued);
        hover_nx = s.latest_mouse_nx;
        hover_ny = s.latest_mouse_ny;
        hover_valid = s.latest_mouse_valid;
        hover_down = s.latest_mouse_down;
        hover_pan_down = s.latest_mouse_pan_down;
        stick_lx = s.latest_stick_lx;
        stick_ly = s.latest_stick_ly;
        stick_rx = s.latest_stick_rx;
        stick_ry = s.latest_stick_ry;
        pad_ls_held = s.latest_pad_ls_held;
        zoom_in = s.latest_zoom_in;
        zoom_out = s.latest_zoom_out;
    }

    // Lifecycle transitions (on_open / on_close) fire once clean capture completes.
    std::function<void()> lifecycle_cb;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (visually_open && !s.open_notified) {
            s.open_notified = true;
            sfx::play(sfx::Cue::Open);
            if (!s.modules.empty()) {
                s.active_tab = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
                const auto& cur = s.modules[static_cast<size_t>(s.active_tab)];
                if (!cur.full_bleed && cur.id) s.last_shell_tab_id = cur.id;
                lifecycle_cb = cur.on_open;
            }
        } else if (!open && s.open_notified) {
            s.open_notified = false;
            sfx::play(sfx::Cue::Close);
            if (!s.modules.empty()) {
                s.active_tab = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
                lifecycle_cb = s.modules[static_cast<size_t>(s.active_tab)].on_close;
            }
        }
    }
    if (lifecycle_cb) lifecycle_cb();

    const uint32_t vp_w = s.last_vp_w.load(std::memory_order_relaxed);
    const uint32_t vp_h = s.last_vp_h.load(std::memory_order_relaxed);
    const nxrt::gfx::RectF safe_gfx = nxrt::gfx::compute_safe_rect_16x9(vp_w, vp_h);
    if (!s.hub_expanded_loaded) {
        s.hub_expanded_loaded = true;
        s.hub_expanded.store(nxrt::config_get_bool("xc2", "hub_expanded", false), std::memory_order_relaxed);
    }
    if (!s.hub_text_scale_loaded) {
        s.hub_text_scale_loaded = true;
        const float loaded_sc = logic::clamp_hub_text_scale(
            static_cast<float>(nxrt::config_get_double("xc2", "hub_text_scale", 1.0)));
        s.hub_text_scale.store(loaded_sc, std::memory_order_relaxed);
    }
    const bool expanded = s.hub_expanded.load(std::memory_order_relaxed);
    const logic::Rect2D safe_rect = to_logic_rect(safe_gfx);
    const float base_sc = (safe_rect.h > 0.f) ? (safe_rect.h / 1080.0f) : 1.0f;
    const float sc = base_sc * logic::clamp_hub_text_scale(s.hub_text_scale.load(std::memory_order_relaxed));
    const logic::HubLayout L = logic::compute_hub_layout(safe_rect, sc, next, expanded);

    if (visually_open && !areas.load()) {
        try {
            if (!area_job.valid()) area_job = std::async(std::launch::async, load_areas);
            if (area_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                areas.store(area_job.get());
        } catch (const std::exception& e) {
            NXLOG_W(kTag, "area labels unavailable: %s", e.what());
            areas.store(std::make_shared<SaveAreas>());
        }
    }
    if (visually_open) {
        auto switch_tab = [&](int new_idx) {
            std::function<void()> close_cb, open_cb;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                if (s.modules.empty()) return;
                const int clamped = logic::wrap_index(new_idx, static_cast<int>(s.modules.size()));
                if (clamped == s.active_tab) return;
                const auto& prev_mod = s.modules[static_cast<size_t>(s.active_tab)];
                if (!prev_mod.full_bleed && prev_mod.id) s.last_shell_tab_id = prev_mod.id;
                close_cb = prev_mod.on_close;
                s.active_tab = clamped;
                const auto& next_mod = s.modules[static_cast<size_t>(s.active_tab)];
                if (!next_mod.full_bleed && next_mod.id) s.last_shell_tab_id = next_mod.id;
                open_cb = next_mod.on_open;
            }
            sfx::play(sfx::Cue::Tab);
            if (close_cb) close_cb();
            if (open_cb) open_cb();
        };
        {
            int target_idx = -1;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                if (!s.pending_module_id.empty()) {
                    for (size_t i = 0; i < s.modules.size(); ++i) {
                        if (s.modules[i].id && s.pending_module_id == s.modules[i].id) {
                            target_idx = static_cast<int>(i);
                            break;
                        }
                    }
                    s.pending_module_id.clear();
                }
            }
            if (target_idx >= 0) switch_tab(target_idx);
        }

        const bool locked_now = s.hub_locked.load(std::memory_order_acquire);
        const bool has_analog = locked_now &&
                                ((std::fabs(stick_rx) > 0.001f) || (std::fabs(stick_ry) > 0.001f) ||
                                 (std::fabs(stick_lx) > 0.001f) || (std::fabs(stick_ly) > 0.001f) ||
                                 zoom_in || zoom_out);
        if (actions.empty() && (hover_valid || has_analog || !hover_down || !hover_pan_down)) {
            float mx = -1.f, my = -1.f;
            const bool in_safe = hover_valid &&
                logic::map_mouse_in_safe_rect(hover_nx, hover_ny, static_cast<float>(vp_w),
                                              static_cast<float>(vp_h), safe_rect, &mx, &my);
            if (in_safe || !hover_down || !hover_pan_down || has_analog) {
                bool active_full_bleed = false;
                std::function<bool(const HubInputEvent&, const nxrt::gfx::RectF&, float)> input_cb;
                {
                    std::lock_guard<std::mutex> lk(s.mu);
                    if (!s.modules.empty()) {
                        const auto& cur = s.modules[static_cast<size_t>(s.active_tab)];
                        active_full_bleed = cur.full_bleed;
                        input_cb = cur.on_input;
                    }
                }
                if (input_cb) {
                    const bool exclusive = active_full_bleed && locked_now;
                    HubInputEvent ev{};
                    ev.mouse_in_safe = in_safe;
                    ev.mouse_x = mx;
                    ev.mouse_y = my;
                    ev.mouse_down = in_safe && hover_down && locked_now;
                    ev.mouse_pan_down = in_safe && hover_pan_down && locked_now;
                    if (locked_now) {
                        ev.stick_lx = stick_lx;
                        ev.stick_ly = stick_ly;
                        ev.stick_rx = stick_rx;
                        ev.stick_ry = stick_ry;
                        ev.pad_ls_held = pad_ls_held;
                        ev.zoom_in = zoom_in;
                        ev.zoom_out = zoom_out;
                    }
                    ev.dt_sec = dt;
                    ev.now_sec = now_t;
                    input_cb(ev, to_gfx_rect(exclusive ? safe_rect : L.body), sc);
                }
            }
        }

        auto lock_active = [&](bool by_mouse) {
            std::function<void(bool)> lock_cb;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                s.hub_locked.store(true, std::memory_order_release);
                if (!s.modules.empty()) {
                    const int idx = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
                    lock_cb = s.modules[static_cast<size_t>(idx)].on_lock;
                }
            }
            if (lock_cb) lock_cb(by_mouse);
        };
        auto unlock_active = [&]() {
            std::function<void()> unlock_cb;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                s.hub_locked.store(false, std::memory_order_release);
                if (!s.modules.empty()) {
                    const int idx = std::clamp(s.active_tab, 0, static_cast<int>(s.modules.size()) - 1);
                    unlock_cb = s.modules[static_cast<size_t>(idx)].on_unlock;
                }
            }
            if (unlock_cb) unlock_cb();
        };

        for (const auto& qa : actions) {
            if (!s.hub_open.load(std::memory_order_acquire)) break;

            int ntabs = 0, cur_tab = 0;
            bool is_codex_tab = false;
            bool active_full_bleed = false;
            std::function<bool(const HubInputEvent&, const nxrt::gfx::RectF&, float)> input_cb;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                ntabs = static_cast<int>(s.modules.size());
                cur_tab = s.active_tab;
                if (ntabs > 0) {
                    const auto& mod = s.modules[static_cast<size_t>(cur_tab)];
                    input_cb = mod.on_input;
                    active_full_bleed = mod.full_bleed;
                    is_codex_tab = (mod.id && (std::string(mod.id) == "world_codex" ||
                                               std::string(mod.id) == "wardrobe" ||
                                               std::string(mod.id) == "alvis_shell"));
                }
            }

            if (qa.language || (qa.pad_rs_click && !is_codex_tab)) {
                hub_language.store(hub_english() ? HubLanguage::Chinese : HubLanguage::English);
                sfx::play(sfx::Cue::Tab);
                continue;
            }

            const bool locked = s.hub_locked.load(std::memory_order_acquire);
            const bool exclusive = active_full_bleed && locked;

            float mx = -1.f, my = -1.f;
            const bool in_safe = qa.mouse_valid &&
                                 logic::map_mouse_in_safe_rect(qa.mouse_nx, qa.mouse_ny, static_cast<float>(vp_w),
                                                               static_cast<float>(vp_h), safe_rect, &mx, &my);

            // Top-bar chrome buttons remain clickable whenever the F2 top bar is visible (!exclusive).
            if (qa.mouse_click && !exclusive) {
                if (!in_safe) continue;
                if (logic::point_in_rect(mx, my, logic::expand_button(L.tab_bar, sc))) {
                    const bool next_exp = !s.hub_expanded.load(std::memory_order_relaxed);
                    s.hub_expanded.store(next_exp, std::memory_order_relaxed);
                    const std::string val = next_exp ? "true" : "false";
                    std::string werr;
                    if (!nxrt::config_write_keys("xc2", {{"hub_expanded", val}}, &werr)) {
                        nxrt::config_set("xc2", "hub_expanded", val.c_str());
                    }
                    sfx::play(sfx::Cue::Tab);
                    continue;
                }
                if (logic::point_in_rect(mx, my, logic::font_scale_button(L.tab_bar, sc))) {
                    const float next_sc = logic::next_hub_text_scale(s.hub_text_scale.load(std::memory_order_relaxed));
                    s.hub_text_scale.store(next_sc, std::memory_order_relaxed);
                    char sbuf[16];
                    std::snprintf(sbuf, sizeof(sbuf), "%.2f", next_sc);
                    std::string werr;
                    if (!nxrt::config_write_keys("xc2", {{"hub_text_scale", sbuf}}, &werr)) {
                        nxrt::config_set("xc2", "hub_text_scale", sbuf);
                    }
                    sfx::play(sfx::Cue::Tab);
                    continue;
                }
                if (logic::point_in_rect(mx, my, logic::language_button(L.tab_bar, false, sc))) {
                    hub_language.store(HubLanguage::Chinese);
                    sfx::play(sfx::Cue::Tab);
                    continue;
                }
                if (logic::point_in_rect(mx, my, logic::language_button(L.tab_bar, true, sc))) {
                    hub_language.store(HubLanguage::English);
                    sfx::play(sfx::Cue::Tab);
                    continue;
                }
                bool hit_tab = false;
                for (int i = 0; i < ntabs; ++i) {
                    if (logic::point_in_rect(mx, my, logic::compute_tab_rect(L.tab_bar, i, ntabs, sc))) {
                        if (i == cur_tab && !locked) {
                            // Clicking the already-selected top-bar tab enters/locks it (e.g. expands Alvis).
                            sfx::play(sfx::Cue::Confirm);
                            lock_active(false);
                        } else if (i != cur_tab) {
                            if (locked) unlock_active();
                            switch_tab(i);
                        }
                        hit_tab = true;
                        break;
                    }
                }
                if (hit_tab) continue;
            }

            // Unlocked F2 Top-Bar Browse state:
            //   - Left/Right or L/R switches F2 top-level tabs
            //   - Confirm (A / Enter) locks into the active module (auto-exclusive for Alvis)
            //   - Cancel (B / Esc) closes Quick Hub
            //   - Direct mouse click or wheel inside L.body auto-locks & forwards the event immediately (zero extra click)
            if (!locked) {
                const bool wheel_in_body =
                    std::fabs(qa.mouse_wheel_y) > 0.001f && in_safe && logic::point_in_rect(mx, my, L.body);
                const bool click_in_body =
                    (qa.mouse_click || qa.mouse_pan_click) && in_safe && logic::point_in_rect(mx, my, L.body);
                if (!click_in_body && !wheel_in_body) {
                    if ((qa.tab_prev || qa.left) && ntabs > 1) {
                        switch_tab(cur_tab - 1);
                        continue;
                    }
                    if ((qa.tab_next || qa.right) && ntabs > 1) {
                        switch_tab(cur_tab + 1);
                        continue;
                    }
                    if (qa.confirm) {
                        sfx::play(sfx::Cue::Confirm);
                        lock_active(false);
                        continue;
                    }
                    if (qa.cancel) {
                        set_hub_open(false);
                        continue;
                    }
                    continue;
                }
                if (click_in_body) {
                    // Auto-lock and immediately hit-test against L.body (the exact geometry the user clicked on!).
                    lock_active(true);
                }
            }

            // Use the exact rect that was rendered on screen when the event occurred (L.body for unlocked click/wheel,
            // safe_rect for locked exclusive Alvis, L.body for locked framed modules).
            const logic::Rect2D dispatch_rect = exclusive ? safe_rect : L.body;

            HubInputEvent ev{};
            ev.up = qa.up;
            ev.down = qa.down;
            ev.left = qa.left;
            ev.right = qa.right;
            ev.confirm = qa.confirm;
            ev.cancel = qa.cancel;
            ev.action_x = qa.action_x;
            ev.action_y = qa.action_y;
            ev.action_l = qa.action_l;
            ev.tab_prev = qa.tab_prev;
            ev.tab_next = qa.tab_next;
            ev.reset_view = qa.reset_view || (qa.pad_rs_click && is_codex_tab);
            ev.toggle_pure_view = qa.toggle_pure_view;
            ev.toggle_hud_hide = qa.toggle_hud_hide;
            ev.take_screenshot = qa.take_screenshot;
            ev.toggle_voice_drawer = qa.toggle_voice_drawer;
            ev.mouse_in_safe = in_safe;
            ev.mouse_x = mx;
            ev.mouse_y = my;
            ev.mouse_click = qa.mouse_click && in_safe;
            ev.mouse_down = qa.mouse_down;
            ev.mouse_pan_click = qa.mouse_pan_click && in_safe;
            ev.mouse_pan_down = qa.mouse_pan_down && in_safe;
            ev.mouse_wheel_y = qa.mouse_wheel_y;
            ev.stick_lx = stick_lx;
            ev.stick_ly = stick_ly;
            ev.stick_rx = stick_rx;
            ev.stick_ry = stick_ry;
            ev.pad_ls_held = pad_ls_held;
            ev.zoom_in = zoom_in;
            ev.zoom_out = zoom_out;
            ev.dt_sec = dt;
            ev.now_sec = now_t;

            const bool consumed_cancel = input_cb ? input_cb(ev, to_gfx_rect(dispatch_rect), sc) : false;
            if (ev.cancel && !consumed_cancel) {
                // Step back to F2 top-bar browse state instead of closing the whole hub on the first B.
                unlock_active();
            }
        }
    }

    // Tick ALL registered modules (including hidden modules integrated into Alvis) + toast queue.
    std::vector<std::function<void(float, bool)>> tick_cbs;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        for (const auto& m : s.modules) {
            if (m.on_tick) tick_cbs.push_back(m.on_tick);
        }
        for (const auto& m : s.bg_modules) {
            if (m.on_tick) tick_cbs.push_back(m.on_tick);
        }
        s.toasts.tick(dt);
        s.draw_toasts = s.toasts.items();
    }
    for (const auto& cb : tick_cbs) cb(dt, visually_open);
}

}  // namespace xc2::ui
