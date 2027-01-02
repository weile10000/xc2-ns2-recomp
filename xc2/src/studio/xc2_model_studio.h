// SPDX-License-Identifier: GPL-3.0-or-later
// Conduit Ontos / StudioViewport — Game-agnostic Vulkan offscreen 3D model showcase & portrait cache
// integrated into ConduitRT's ModalHub canvas (zero GPU cost when idle or static).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xc2::studio {

enum class CameraPreset : uint8_t {
    Full = 0,
    Head = 1,
};

enum class CameraMode : uint8_t {
    Studio = 0,     // Standard free-orbit studio inspection + spring bone tracking
    Confront = 1,   // Low-angle front-facing confrontation / opponent POV
    Resonance = 2,  // Blade Resonance dramatic pull-back reveal + gentle cinematic orbit
};

enum class StudioTheme : uint8_t {
    Aether = 0,     // Default deep teal cyclorama + Aether cyan/gold light-ring pedestal
    Resonance = 1,  // Blade Resonance starlit abyss + luminous core-crystal magic circle
    CloudSea = 2,   // Alrest cerulean sky + layered sunlit Cloud Sea + soft alabaster disc
    Obsidian = 3,   // Museum obsidian charcoal lightbox + warm champagne-gold display base
};

enum class ExpressionMode : uint8_t {
    Auto = 0,       // Adaptive: natural blink + idle warm smile / battle fierce / art-special shout / hit wince
    Smile = 1,      // Warm gentle smile + natural blinking
    Fierce = 2,     // Official combat glare (eye_battle) + focused brows
    Shout = 3,      // Battle cry / Special roar (eye_battle + shout mouth / peak lip_talk)
    Wince = 4,      // Hit / grimace / furrowed brows
    Surprise = 5,   // Wide-eyed surprise (eye_surprise + brow_surprise / mabu_over + mayu_hi + mouth_o)
    Closed = 6,     // Serene eyes closed (official eye_close + gentle smile)
    Neutral = 7,    // Base rest expression (+ natural blinking)
};

enum class VoiceMood : uint8_t {
    None = 0,
    Warm = 1,
    Fierce = 2,
    Shout = 3,
    Wince = 4,
};

enum class AnimCategory : uint8_t {
    Idle = 0,
    BattleIdle = 1,
    Art = 2,
    Special = 3,
    Hit = 4,
};

enum class WeaponStance : uint8_t {
    Drawn = 0,       // Held in EX_wp_R with Torna Vanguard combat stance (bl000109.mot)
    Sheathed = 1,    // Folded blade mounted diagonally on EX_back / JU_spB back sheath
    Unarmed = 2,     // Pure character showcase without weapon (unobstructed outfit & uniqueA/B/C idles)
};

struct ModelRequest {
    std::string key;                // stable cache key (e.g. "en/en010211|idle")
    std::string model_path;         // archive path stem under /model/ (e.g. "en/en010211", "bl/bl140101")
    std::string motion_path;        // optional .mot stem under /model/ (e.g. "en/en010201", "bl/bl000101")
    std::string facial_motion_path; // optional secondary .mot stem to harvest eye_close/eye_battle/lip_talk (e.g. Driver base .mot in Drawn stance)
    std::string clip_suffix;        // optional clip suffix (e.g. "idle")
    std::string head_bone;          // preferred head framing bone (e.g. "JU_head")
    std::string center_bone;        // preferred torso center bone (e.g. "JU_spA" / "JU_spB")
    // Optional mounted attachment (e.g. Aegis Sword "wp/wp010101" on "EX_wp_R" / "EX_back").
    std::string attach_model_path;
    std::string attach_motion_path;
    std::string attach_clip_suffix;
    std::string attach_bone;
    std::string attach_fallback_bone;
    bool attach_sheath_fallback = false;
    // Optional second attachment for dual-wield weapons (e.g. Twin Rings / Whipswords / Dual Scythes on EX_wp_L)
    // or side-by-side standalone dual weapon showcase when dual_standalone_pair is true.
    std::string attach_l_model_path;
    std::string attach_l_motion_path;
    std::string attach_l_clip_suffix;
    std::string attach_l_bone;
    std::string attach_l_fallback_bone;
    bool attach_l_sheath_fallback = false;
    bool dual_standalone_pair = false;
    bool lock_weapon_drawn_pose = false;
    bool hover_on_stage = false;
    bool preserve_camera = false;   // Keep current orbit/pan/zoom when swapping outfit/weapon/stance on the same actor
};

struct ViewportStatus {
    uint64_t tex_handle = 0;        // opaque HUD texture handle for CanvasBuildCtx::emit_sdf (0 if not ready)
    bool loading = false;
    bool failed = false;
    bool has_model = false;
    CameraPreset preset = CameraPreset::Full;
    CameraMode camera_mode = CameraMode::Studio;
    StudioTheme theme = StudioTheme::Obsidian;
    ExpressionMode expression_mode = ExpressionMode::Auto;
    bool has_facial = false;
    bool root_lock = false;
    bool can_root_lock = false;
    bool blend_active = false;
    std::string active_key;
    uint32_t vert_count = 0;
    uint32_t submesh_count = 0;
    uint32_t tex_count = 0;
    uint32_t clip_count = 0;
    int32_t clip_index = -1;
    float clip_time = 0.f;
    float clip_duration = 0.f;
    bool anim_playing = false;
    uint8_t avail_cats = 0;         // bitmask of (1u << uint8_t(AnimCategory))
    int8_t active_cat = -1;         // active AnimCategory (0..4) or -1
    uint8_t clip_stages = 1;        // 1..3 chained SAR1 stages (_00/_01/_02)
    uint8_t clip_stage_cur = 0;     // active stage index [0..clip_stages-1]
    uint32_t msaa_samples = 1;
    bool living_idle = false;       // true while auto-interleaving idle + uniqueA/B/C
    std::string clip_name;
};

// Starts background decode worker and registers the Pre-Canvas Vulkan render hook. Idempotent.
void init();
void shutdown();

// Toggle active visibility (when false, pre-canvas hook returns immediately with 0 GPU work).
void set_active(bool active);

// Advances live .mot animation when playing (strictly 0 CPU/GPU cost when paused or inactive).
void tick(float dt_sec);

// Requests a model to be loaded asynchronously and displayed in the 3D viewport.
void request_model(const ModelRequest& req);

struct ExternalCamera {
    bool enabled = false;
    float view[16] = {};
    float proj[16] = {};
    float eye_pos[3] = {};
    float target_pos[3] = {};
    float yaw_hint = 0.f;
    float pitch_hint = 0.f;
};

// Camera interaction (smooth ~0.25 s inertial damping; stops marking dirty once settled -> 0.00 ms GPU).
void set_viewport_aspect(float aspect);
void set_external_camera(const ExternalCamera& cam);
void clear_external_camera();
void set_camera_preset(CameraPreset preset);
void set_camera_mode(CameraMode mode);
void set_root_lock(bool locked);
void toggle_root_lock();
void set_studio_theme(StudioTheme theme);
// Composite the subject over the caller's backdrop instead of drawing the studio stage.
void set_subject_only(bool enabled);
void cycle_studio_theme(int delta = 1);
void set_expression_mode(ExpressionMode mode);
void cycle_expression_mode(int delta = 1);
void set_voice_lip_sync(bool speaking, float envelope_01, VoiceMood mood = VoiceMood::None);
void reset_camera();
void orbit(float dyaw_rad, float dpitch_rad);
void pan(float dright_norm, float dup_norm);
void zoom(float wheel_steps);

// Real-time .mot animation controls (only marks dirty while playing or on single-frame step).
void toggle_anim_playing();
void set_anim_playing(bool playing);
void step_anim(int frames);
void cycle_clip(int delta);
void select_anim_category(AnimCategory cat);

ViewportStatus status();

struct PortraitTex {
    uint64_t handle = 0;
    float u0 = 0.f, v0 = 0.f, u1 = 1.f, v1 = 1.f;
    explicit operator bool() const { return handle != 0; }
};

// Returns a cached HUD portrait atlas handle + UV sub-rect for `key` (handle==0 if not yet uploaded).
// Strictly read-only wrt Vulkan state: safe to call inside ModalHub on_draw().
PortraitTex portrait_texture(const std::string& key);

// Called from on_tick() to lazily check disk cache, queue missing visible portraits for background
// baking (lower priority than the active 3D viewport), and upload pending portraits on the present thread.
void preload_portrait(const std::string& key);
void queue_portrait_bake(const ModelRequest& req);
void pump_portraits();

// Computes a deterministic model cache key for a monster or blade entry.
std::string make_key(const std::string& model_path, const std::string& attach_model_path = {});

struct ScreenshotResult {
    bool ok = false;
    std::string path;
};

// Captures the HUD-free resolved 4x MSAA StudioViewport framebuffer to a PNG file asynchronously.
// Returns false if no model is loaded or a capture is already in flight.
bool request_screenshot(const std::string& output_path);
bool take_screenshot_result(ScreenshotResult& out);
// For a single owner of the offscreen viewport. Keep the subject selected until readback.
bool request_subject_frame();
bool take_subject_frame(std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height);

}  // namespace xc2::studio
