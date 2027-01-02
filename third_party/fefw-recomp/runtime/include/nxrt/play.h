// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode (S8): the PC front end of the recompiled game. One window, the SDL event pump on the game's main thread, the frame
// limiter on the presenting thread, real controller / keyboard / mouse input into the hid service, raw mouse aim, and the F1 settings page.
//
// Start-up order in a launcher (game-build/src/mpr_main.cpp):
//   nxrt::init();  play::load();                     // reads controls.ini (or [play] controls) and the [play] keys of nxrt.ini
//   window + gfx::Device + gfx::Renderer             // window size and present mode come from play::display()
//   nvn::install_backend({... limiter = play::limiter(), keep_aspect = play::display().keep_aspect})
//   play::start({...});                              // input source, hooks, overlay page; the game may run from here
// What is about one game (the frame-boundary site, raw mouse aim, camera look, lock-on, display hooks, menu widgets, context detection, F1
// entries) comes from the registered game module's play table (nxrt/game.h, src/gfx/play/play_game.h; docs/GAME_BOUNDARY.md). The game must
// have been lifted with entry hooks at those sites (Metroid Prime Remastered: recomp/games/mpr/main.sites). Without them the window still
// opens but nothing is pumped (a warning says so after a few seconds).
//
// Configuration (nxrt.ini section [play], environment NXRT_PLAY_<KEY>):
//   controls = controls.ini     the settings file (play_types.h documents the format); written with the factory settings when missing
//   capture_mouse = 1           capture the pointer (relative mode) while the game is being played
//   pitch_limit_deg = 0         > 0: pitch limit of the mouse aim in degrees instead of the game's tweak value
//   quit_on_close = 1           closing the window ends the process (exit code 0)
//   game_base = 0x7100000000    base of the game's main module
//   log_status = 0              1: one status line per second in the log (context, aim state, input counts)
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "nxrt/frame_limiter.h"
#include "nxrt/gfx.h"
#include "nxrt/overlay.h"

namespace nxrt::play {

// Loads the settings file and creates the frame limiter. Idempotent. Returns false (and uses the factory settings) when the file is invalid.
bool load();
// What the launcher needs from the settings before the window exists.
struct DisplayConfig {
    int width = 1280, height = 720;         // windowed client size
    std::string window_mode = "windowed";   // "windowed" "borderless" "exclusive"
    bool vsync = false;
    int fps_cap = 60;                       // 0 = unlimited
    bool keep_aspect = true;
    gfx::PresentMode present_mode = gfx::PresentMode::Immediate;   // what the vsync setting asks for (the renderer falls back to what the surface supports)
};
DisplayConfig display();
FrameLimiter* limiter();                    // owned by play mode; pass to nvn::BackendDesc::limiter
std::string settings_path();

struct StartOptions {
    gfx::Device* device = nullptr;          // needed for the overlay
    gfx::Renderer* renderer = nullptr;      // needed for the overlay and for present-mode changes; null = no graphics (unit tests)
    bool window = false;                    // a platform window exists: pump its events, capture the pointer, fullscreen, quit on close
    bool overlay = true;                    // create the F1 overlay (needs device and renderer)
    bool external_frame_boundary = false;   // caller drives frame pacing via frame_boundary_tick() instead of GamePlay::frame_update
};
bool start(const StartOptions& opt);        // after nxrt::init, the renderer and the NVN back end; installs the hid input source and the hooks
void stop();                                // saves changed settings, removes the hooks and the input source
// After stop(), before destroying a caller-owned renderer/device. No frames may be in progress.
void release_overlay();
// Run only the frame-boundary pacing and low-latency markers (no SDL event pump, settings, or input drain).
// Used by games without GamePlay::frame_update (e.g. XC2 3.0.1 ml::DevGraphNx::renderSyncSys).
void frame_boundary_tick();
void set_hud_callback(std::function<void(const gfx::HudCanvas&)> fn);   // optional foreground HUD drawn over the game frame
uint64_t create_hud_texture_bc3(uint32_t w, uint32_t h, const void* bc3_linear, size_t bytes);  // upload BC3 texture for HudCanvas::image
uint64_t create_hud_texture_bc7(uint32_t w, uint32_t h, const void* bc7_linear, size_t bytes);  // upload BC7 texture (menu face atlas)
uint64_t create_hud_texture_rgba8(uint32_t w, uint32_t h, const void* rgba8, size_t bytes);     // upload RGBA8 texture (UI thumbnails)
uint64_t register_external_hud_texture(uint64_t vk_image_view);                                 // wrap external VkImageView as HUD texture
void destroy_hud_texture(uint64_t handle);                                                      // release a HUD texture handle
void set_picker(gfx::PickerCallbacks cb);                                // optional searchable destination picker window (e.g. F4)
void toggle_picker();                                                    // toggle destination picker window
bool overlay_blocks_game();                 // true while the F1 overlay (or on-screen keyboard) wants keyboard/mouse/pad input
bool overlay_wants_cursor();                // true while any overlay (including standalone End PBR panel) needs a free mouse pointer

// The binding engine's contribution at `now_ns`: Switch buttons plus stick deflection in -1..1. Play mode installs its
// own input source (PlaySource) that already merges this, but a game whose own source replaces it (xc2_boot's LiveInput
// does, on purpose) gets nothing from the keyboard unless it asks for this. False when play mode is not running.
bool binding_output(uint64_t now_ns, uint64_t* buttons, float* lx, float* ly, float* rx, float* ry);
// Activation edge counter for a play::Act slot (static_cast<int>(Act::...)), for game-side custom actions bound in F1.
uint64_t act_activations(int act);

// Hands the pointer to an external input source (xc2_boot's LiveInput turns the counts into right-stick camera
// movement). While this is on, play mode stops capturing and releasing the mouse itself, and stops reading the
// counts for its own aim, so the two never fight over the same deltas.
void set_external_mouse_capture(bool on);

// Live gamepad tuning read by external input sources (e.g. xc2_boot's LiveInput). Lock-free snapshot.
struct LivePadConfig {
    bool label_abxy = false;
    int prompt_style = 4;                   // 0=Switch, 1=Xbox, 2=PlayStation, 3=Keyboard, 4=Auto (matches PromptStyle enum)
    int prompt_confirm = 0;                 // [prompts] confirm: 0=South (Xbox A, PlayStation Cross), 1=East (Xbox B, PlayStation Circle)
    int last_device = 0;                    // the device used last, for [prompts] style auto: 0 none, 1 keyboard/mouse, 2 pad (LastDevice)
    float stick_deadzone = 0.10f;
    float right_deadzone = 0.10f;
    float stick_max = 1.0f;                 // left stick outer-range scale (0.5..1.0; issue #76)
    float look_sens = 1.0f;
    float mouse_stick_scale = 8.0f;         // keyboard/mouse camera: mouse counts for a full right-stick deflection
    bool mouse_camera_capture = true;       // live toggle from F1 Mouse group (issue #78)
    int ls_center_x = 0, ls_center_y = 0;   // left-stick centre from the F1 calibration, subtracted before the dead zone
    float raw_ls_x = 0, raw_ls_y = 0;       // the left stick as the pad reports it, for the calibration readout
    int rs_center_x = 0, rs_center_y = 0;
    float raw_rs_x = 0, raw_rs_y = 0;
    bool invert_y = false;
    bool rumble = true;
    float rumble_scale = 1.0f;
};
LivePadConfig live_pad_config();

// The binding context, for a game that knows better than the play layer when it is in a menu. Play mode normally decides this once per
// frame from its own frame hook (GamePlay::frame_update); a game without that hook can report it here instead, once per rendered frame.
// Nothing else changes: a binding of the given context applies, an `all` binding still applies unless the same input has a binding of
// that context. Call it only while the game is running, from the render thread. Values are nxrt::play::Ctx (All 0, Play 1, Alt 2, Map 3,
// Menu 4, Inspect 5); an out-of-range value is ignored.
void set_external_context(int ctx);
int external_context();

// [prompts] style keyboard, for games that draw their own prompt glyphs (XC2): the short label of the input bound to each prompt
// slot, in the order the game patches its button cells: A, B, X, Y, Minus, Plus, L, R, ZL, ZR, ZL2, ZR2. "" when nothing is bound.
// Recomputed when the bindings change; `epoch` is the settings epoch it was computed for, so a caller can skip its own work while it
// stays the same. Any thread (takes the settings lock briefly).
struct PromptKeyLabels {
    uint64_t epoch = 0;
    // 0..11: the twelve button cells of the game's prompt atlases, in the order it patches them.
    // 12..15: the axis prompts, which are not buttons: the left stick's horizontal pair, the right stick's, the d-pad's horizontal
    // pair and its vertical pair, each written as one character per side ("AD", "JL", "ZC").
    char label[16][16] = {};
};
PromptKeyLabels live_prompt_key_labels();
// The epoch of the bindings the labels above were computed for, as a lock-free atomic: a caller that caches the labels can compare this
// every frame and only take the (locked) snapshot above when it actually changed.
uint64_t live_prompt_key_epoch();
// Publishes the external input source's mapped Switch state (buttons + sticks -32767..32767) so the F1 menu's
// gamepad navigation (- + + chord, A/B/D-pad) and Live Switch Pad Monitor work live. Returns the Switch button mask
// currently held back from the game by the overlay (e.g. buttons still held right after closing the menu).
uint64_t note_external_pad(uint64_t buttons, int lx, int ly, int rx, int ry);
// The left stick as the pad reports it (-1..1, y up), published by the external input source so the F1 calibration can
// show it and the player can see how far the rest position has drifted (issue #76).
void publish_raw_left_stick(float x, float y);
void publish_raw_right_stick(float x, float y);

// Optional game-module callback for live output resolution / ultrawide / render-quality transitions.
// out_w, out_h: target output resolution in pixels (for "Auto", the current window pixel size);
// quality_key: [upscale] render_quality key ("native", "quality", "balanced", "performance", "ultra_performance", "console");
// ultrawide_auto: true when [xc2] ultrawide != "off".
// Returns true when accepted for live application (no restart needed).
using LiveResolutionCallback = std::function<bool(int out_w, int out_h, const char* quality_key, bool ultrawide_auto)>;
void set_live_resolution_callback(LiveResolutionCallback cb);
bool has_live_resolution_callback();
// Returns true when the given (out_w, out_h, quality_key, ultrawide_auto) tuple can be applied live by the game module.
using LiveResolutionQuery = std::function<bool(int out_w, int out_h, const char* quality_key, bool ultrawide_auto)>;
void set_live_resolution_query(LiveResolutionQuery q);

// Optional game-module callback for live field HUD scale adjustments ([xc2] ui_scale, 0.50..1.25).
using LiveUiScaleCallback = std::function<void(float scale)>;
void set_live_ui_scale_callback(LiveUiScaleCallback cb);
bool has_live_ui_scale_callback();

// Counters for the tests and the log.
struct Stats {
    uint64_t frames = 0;                    // Update hook calls
    uint64_t process_input_calls = 0;
    uint64_t aim_frames = 0;                // ProcessInput calls where the mouse aim was applied
    uint64_t events = 0;                    // input events drained
    uint64_t mouse_counts_applied = 0;      // sum of |dx| + |dy| taken by the aim
    bool pump_thread_mismatch = false;      // the Update hook ran on another thread than start() was called on
};
Stats stats();

// The frame clock of a game that drives the frame boundary itself (StartOptions::external_frame_boundary, one
// frame_boundary_tick per presented frame). Stats::frames counts Update hook calls and such a game makes none, so this is
// the pair a caller measures a frame period with. Both stay 0 until the first boundary.
struct FrameClock {
    uint64_t frames = 0;                    // boundary ticks, one per presented frame
    uint64_t ns = 0;                        // when the last of them ran
};
FrameClock frame_clock();

}  // namespace nxrt::play
