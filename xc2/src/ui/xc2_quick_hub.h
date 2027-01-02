// SPDX-License-Identifier: GPL-3.0-or-later
// ConduitRT XC2 Quick Hub registry, clean scene thumbnail capture, and Toast notification bus ([xc2] ui_conduit).
// Feature modules register via register_hub_module() without cross-module coupling.
// tick_quick_hub() runs once per frame on the present thread; draw callbacks stay strictly read-only.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "nxrt/overlay_canvas.h"

namespace nxrt::gfx {
class Renderer;
}

namespace xc2::ui {

struct HubInputEvent {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;   // Gamepad A / Enter / Space
    bool cancel = false;    // Gamepad B / Esc
    bool action_x = false;  // Gamepad X / N
    bool action_y = false;  // Gamepad Y / Delete
    bool action_l = false;  // L / Lock / Toggle helper (keyboard L / Pad Minus)
    bool tab_prev = false;  // Gamepad L/LB/L1 / Keyboard Q (forwarded to locked module for flat sub-tabs)
    bool tab_next = false;  // Gamepad R/RB/R1 / Keyboard E/Tab (forwarded to locked module for flat sub-tabs)
    bool mouse_in_safe = false;
    float mouse_x = -1.f;   // canvas pixels inside safe_rect (valid iff mouse_in_safe)
    float mouse_y = -1.f;
    bool mouse_click = false;
    bool mouse_down = false;
    bool mouse_pan_click = false;   // RMB or MMB rising edge
    bool mouse_pan_down = false;    // RMB or MMB held
    float mouse_wheel_y = 0.f;  // positive = scroll up, negative = scroll down
    float stick_lx = 0.f;       // left stick [-1..1] for 3D camera pan
    float stick_ly = 0.f;
    float stick_rx = 0.f;       // right stick [-1..1] for 3D model orbit
    float stick_ry = 0.f;
    bool pad_ls_held = false;   // L3 held (pan modifier in normal Codex view)
    bool zoom_in = false;       // Pad ZR
    bool zoom_out = false;      // Pad ZL
    bool reset_view = false;    // Keyboard R / Pad R3 (in 3D Codex)
    bool toggle_pure_view = false;  // Keyboard H / Pad L3 tap
    bool toggle_hud_hide = false;   // Keyboard U (zero-HUD inside Pure View)
    bool take_screenshot = false;   // Keyboard P (HUD-free Studio PNG capture)
    bool toggle_voice_drawer = false; // Keyboard V (Voice Studio drawer in 3D Codex)
    float dt_sec = 0.016f;
    float now_sec = 0.f;        // monotonic UI clock for double-click detection
};

struct HubModuleDesc {
    const char* id = nullptr;        // unique ASCII identifier, e.g. "save_slots"
    const char* title = nullptr;     // tab label, e.g. "存档管理"
    const char* subtitle = nullptr;  // short module header description
    const char* footer_hint = nullptr;
    const char* title_en = nullptr;
    const char* subtitle_en = nullptr;
    const char* footer_en = nullptr;
    int order = 100;                 // ascending tab sort order
    bool full_bleed = false;         // when true, draws across full 16:9 safe_rect with no outer F2 chrome
    bool hidden = false;             // when true, keeps background on_tick active without showing a top-bar tab

    std::function<void()> on_open;
    std::function<void()> on_close;
    // Optional focus-lock hooks: called when the user locks into the module from the F2 top bar
    // (by_mouse = true when triggered by clicking directly into the module body) or unlocks back to the top bar.
    std::function<void(bool by_mouse)> on_lock;
    std::function<void()> on_unlock;
    // Returns true if the module handled `cancel` internally (e.g. dismissed a confirmation dialog).
    std::function<bool(const HubInputEvent&, const nxrt::gfx::RectF& body_rect, float scale)> on_input;
    // Called every frame on the present thread (even while closed, so background tasks like Auto-Save can tick!).
    std::function<void(float dt_sec, bool hub_open)> on_tick;
    // Pure read-only rendering inside `body_rect`. MUST NOT mutate business state or touch disk.
    std::function<void(const nxrt::gfx::CanvasBuildCtx& ctx, const nxrt::gfx::RectF& body_rect, float alpha)> on_draw;
};

struct RawHubPoll {
    bool focused = false;
    bool f2_down = false;
    bool esc_down = false;
    bool enter_down = false;
    bool up_down = false;
    bool down_down = false;
    bool left_down = false;
    bool right_down = false;
    bool language_down = false;
    bool tab_prev_down = false;   // LB / Q
    bool tab_next_down = false;   // RB / E
    bool action_x_down = false;   // Pad X / N
    bool action_y_down = false;   // Pad Y / Delete
    bool action_l_down = false;   // Keyboard L / Pad Select
    bool pad_a_down = false;
    bool pad_b_down = false;
    int16_t stick_lx = 0;
    int16_t stick_ly = 0;
    int16_t stick_rx = 0;
    int16_t stick_ry = 0;
    bool pad_zl_down = false;
    bool pad_zr_down = false;
    bool pad_ls_down = false;
    bool pad_rs_down = false;
    bool reset_view_down = false;
    bool pure_view_down = false;
    bool hud_hide_down = false;
    bool screenshot_down = false;
    bool voice_drawer_down = false;
    bool mouse_valid = false;
    float mouse_nx = -1.f;
    float mouse_ny = -1.f;
    bool mouse_left_down = false;
    bool mouse_right_down = false;
    bool mouse_middle_down = false;
    float mouse_wheel_y = 0.f;
    float dt_sec = 0.005f;
};

void init_quick_hub(nxrt::gfx::Renderer* renderer = nullptr);
void shutdown_quick_hub();

bool quick_hub_enabled();
bool legacy_appearance_ui();
void set_fitting_unavailable(bool unavailable);
bool quick_hub_open();
bool quick_hub_locked();
void close_quick_hub();

// Registers a module tab in Quick Hub (safe to call before or after init_quick_hub).
void register_hub_module(HubModuleDesc desc);

// Requests switching the active Quick Hub tab to the module with matching `id` (applied on next tick).
bool switch_hub_module(const char* id);

// Returns from a full-bleed module (such as Alvis) back to the last non-full-bleed F2 Hub tab
// (defaulting to "save_slots").
bool return_to_hub_shell();

// Enqueues a transient XC2-styled toast notification on the Toast canvas (no-op when ui_conduit is off).
void push_toast(std::string title, std::string subtitle, uint32_t accent_rgba = 0x62E2F5FFu,
                float duration_sec = 3.2f, int32_t opt_face_cell = -1);

// Returns a copy of the latest clean (overlay-free) captured frame in RGBA8 (captured before Quick Hub opened,
// or on-demand for background Auto-Save). Returns false if no clean capture is available yet.
bool copy_latest_clean_frame(std::vector<uint8_t>* out_rgba, uint32_t* out_w, uint32_t* out_h,
                             uint64_t* out_gen = nullptr);

// Requests a clean (overlay-free) frame capture on the next frame (used by background Auto-Save).
// Returns the minimum generation counter that the newly requested capture will produce.
uint64_t request_clean_frame_capture();

// Called on the 5 ms HID thread: handles F2 open/close through InputArbiter and queues navigation events.
void poll_quick_hub_input(const RawHubPoll& raw);

// Called once per frame on the presenting thread (separated from pure read-only draw callbacks).
void tick_quick_hub(float dt_sec);

}  // namespace xc2::ui
