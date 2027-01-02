// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P2 state machines and helpers for StudioViewport ownership,
// mutually exclusive overlay drawers, decluttered controls, Codex 3+3 tab ordering,
// pure-view zero-HUD mode, PNG screenshot naming, and FP16->RGBA8 conversion.
// Zero ImGui / Vulkan / Guest dependencies.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

namespace xc2::ui::studio_logic {

// Single active 3D StudioViewport owner across all peer Quick Hub modules.
enum class ViewportOwner : uint8_t {
    None = 0,
    WorldCodex = 1,
    FittingRoom = 2,
    PhotoStudio = 3,
    AlvisShell = 4,
};

// Mutually exclusive viewport overlay drawers (at most one open at any time).
enum class OverlayDrawer : uint8_t {
    None = 0,
    StudioSettings = 1,  // Collapsible [影棚] low-frequency controls popover
    Voice = 2,           // Voice Studio drawer
    QuickFit = 3,        // Codex Quick Fitting drawer / Fitting Room Appearance Picker
    FittingPresets = 4,  // Standalone Fitting Room 8-slot Team Presets drawer
    FittingTools = 5,    // Standalone Fitting Room Quick Tools popover
    FittingGear = 6,     // Standalone Fitting Room Alvis Gear & Loadouts drawer
    FittingStatus = 7,   // Standalone Fitting Room Read-Only Status drawer (Blades, Affinity, Chip/Pouch/Arts)
};

// Canonical World Codex 10-tab visual order:
//   Group 1 (3D Showcase): Blades (4), Drivers (3), Weapons (5)
//   Group 2 (World & Reference): Monsters (0), Drops (1), Gather (2), Shops (8), Quests (9), Lessons (6), Heart-to-Hearts (7)
inline constexpr std::array<int, 10> kCodexTabOrder = {4, 3, 5, 0, 1, 2, 8, 9, 6, 7};
inline constexpr int kCodexDefaultMode = 4;  // Blades first on initial open

inline int codex_tab_position(int mode) {
    for (int i = 0; i < int(kCodexTabOrder.size()); ++i) {
        if (kCodexTabOrder[static_cast<size_t>(i)] == mode) return i;
    }
    return 0;
}

inline int next_codex_mode(int current_mode, int step = 1) {
    const int pos = codex_tab_position(current_mode);
    constexpr int n = int(kCodexTabOrder.size());
    const int next_pos = ((pos + step) % n + n) % n;
    return kCodexTabOrder[static_cast<size_t>(next_pos)];
}

inline bool is_codex_showcase_mode(int mode) {
    return mode == 3 || mode == 4 || mode == 5;
}

// Single-owner StudioViewport session & overlay state machine.
struct ViewportSessionState {
    ViewportOwner owner = ViewportOwner::None;
    OverlayDrawer drawer = OverlayDrawer::None;
    bool pure_view = false;
    bool pure_hud_hidden = false;
    bool anim_bar_expanded = true;

    struct ClaimResult {
        bool owner_changed = false;
        ViewportOwner prev_owner = ViewportOwner::None;
        bool should_stop_voice = false;
    };

    ClaimResult claim(ViewportOwner next_owner, bool default_anim_bar_expanded) {
        ClaimResult res{};
        res.prev_owner = owner;
        if (owner != next_owner) {
            res.owner_changed = true;
            res.should_stop_voice = (owner != ViewportOwner::None);
            owner = next_owner;
            drawer = OverlayDrawer::None;
            pure_view = false;
            pure_hud_hidden = false;
            anim_bar_expanded = default_anim_bar_expanded;
        }
        return res;
    }

    bool release(ViewportOwner releasing_owner) {
        if (owner != releasing_owner || owner == ViewportOwner::None) return false;
        owner = ViewportOwner::None;
        drawer = OverlayDrawer::None;
        pure_view = false;
        pure_hud_hidden = false;
        return true;
    }

    bool is_owned_by(ViewportOwner who) const {
        return owner == who && owner != ViewportOwner::None;
    }

    void toggle_drawer(OverlayDrawer target) {
        if (target == OverlayDrawer::None) {
            drawer = OverlayDrawer::None;
            return;
        }
        if (pure_hud_hidden) pure_hud_hidden = false;
        drawer = (drawer == target) ? OverlayDrawer::None : target;
    }

    void open_drawer(OverlayDrawer target) {
        if (target != OverlayDrawer::None && pure_hud_hidden) pure_hud_hidden = false;
        drawer = target;
    }

    void close_drawers() {
        drawer = OverlayDrawer::None;
    }

    void set_pure_view(bool enabled) {
        if (pure_view == enabled) return;
        pure_view = enabled;
        pure_hud_hidden = false;
        if (enabled && drawer != OverlayDrawer::StudioSettings) {
            drawer = OverlayDrawer::None;
        }
    }

    void set_pure_hud_hidden(bool hidden) {
        if (!pure_view) {
            pure_hud_hidden = false;
            return;
        }
        pure_hud_hidden = hidden;
        if (hidden) drawer = OverlayDrawer::None;
    }

    // Layered cancel (B / Esc) unwinding:
    //   1. Zero-HUD -> show pure-view controls
    //   2. Any open drawer -> close drawer
    //   3. Pure View -> exit Pure View
    // Returns true if consumed internally; false if caller should handle cancel.
    bool handle_cancel() {
        if (pure_hud_hidden) {
            pure_hud_hidden = false;
            return true;
        }
        if (drawer != OverlayDrawer::None) {
            drawer = OverlayDrawer::None;
            return true;
        }
        if (pure_view) {
            pure_view = false;
            return true;
        }
        return false;
    }
};

// Frame-step (<1f / 1f>) controls are only shown while animation is paused to reduce visual clutter.
inline bool show_frame_step_buttons(bool anim_playing) {
    return !anim_playing;
}

// Merged Full/Head preset toggle: returns true if the next preset should be Head, false for Full.
inline bool toggle_head_preset_target(bool currently_studio_head) {
    return !currently_studio_head;
}

// Sanitizes a character/monster/weapon title into a safe ASCII/alphanumeric filename tag.
inline std::string sanitize_screenshot_tag(const std::string& raw, size_t max_len = 28) {
    std::string out;
    out.reserve(std::min(raw.size(), max_len));
    bool prev_us = false;
    for (unsigned char ch : raw) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(static_cast<char>(ch));
            prev_us = false;
        } else if (ch == '-') {
            if (!out.empty() && out.back() != '-') {
                out.push_back('-');
                prev_us = false;
            }
        } else if (ch == '_' || ch == ' ') {
            if (!out.empty() && !prev_us) {
                out.push_back('_');
                prev_us = true;
            }
        }
        if (out.size() >= max_len) break;
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "studio";
    return out;
}

inline std::string format_screenshot_filename(int year, int mon, int day, int hour, int min, int sec,
                                              const std::string& tag, uint32_t seq = 0) {
    const std::string clean = sanitize_screenshot_tag(tag);
    char buf[160]{};
    if (seq > 0) {
        std::snprintf(buf, sizeof buf, "xc2_studio_%04d%02d%02d_%02d%02d%02d_%s_%u.png",
                      year, mon, day, hour, min, sec, clean.c_str(), static_cast<unsigned>(seq));
    } else {
        std::snprintf(buf, sizeof buf, "xc2_studio_%04d%02d%02d_%02d%02d%02d_%s.png",
                      year, mon, day, hour, min, sec, clean.c_str());
    }
    return buf;
}

// Exact IEEE-754 binary16 -> float32 decoder for reading back RGBA16F StudioViewport frames.
inline float fp16_to_f32(uint16_t h) {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp  = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            // Subnormal binary16 -> normalized float32
            float v = static_cast<float>(mant) * (1.0f / 16777216.0f);  // 2^-24
            return (sign != 0u) ? -v : v;
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out = 0.f;
    static_assert(sizeof(out) == sizeof(bits));
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline uint8_t fp16_srgb_to_u8(uint16_t h) {
    const float v = fp16_to_f32(h);
    if (!std::isfinite(v) || v <= 0.f) return 0u;
    if (v >= 1.f) return 255u;
    return static_cast<uint8_t>(v * 255.f + 0.5f);
}

// Pure try-on draft state helper shared by Quick Fitting and Standalone Fitting Room.
struct FittingDraft {
    int outfit_idx = 0;
    bool fit_game = true;
    int weapon_idx = -1;
    bool outfit_changed = false;
    bool weapon_changed = false;

    int saved_outfit_idx = 0;
    bool saved_fit_game = true;
    int saved_weapon_idx = -1;

    void snapshot_baseline(int o_idx, bool is_game, int w_idx) {
        outfit_idx = saved_outfit_idx = o_idx;
        fit_game = saved_fit_game = is_game;
        weapon_idx = saved_weapon_idx = w_idx;
        outfit_changed = false;
        weapon_changed = false;
    }

    void preview_outfit(int o_idx, bool is_game) {
        outfit_idx = o_idx;
        fit_game = is_game;
        outfit_changed = true;
    }

    void preview_weapon(int w_idx) {
        weapon_idx = w_idx;
        weapon_changed = true;
    }

    bool dirty() const {
        return outfit_changed || weapon_changed;
    }

    void cancel() {
        outfit_idx = saved_outfit_idx;
        fit_game = saved_fit_game;
        weapon_idx = saved_weapon_idx;
        outfit_changed = false;
        weapon_changed = false;
    }
};

struct DockSpan {
    float x = 0.f;
    float w = 0.f;
};

// Computes 8 non-overlapping horizontal spans for the Standalone Fitting Room dock row 2:
// [0:apply_char, 1:reload_f1, 2:slot_selector(elastic), 3:preview, 4:apply_team, 5:save_f1, 6:rename, 7:delete]
// Mathematically guaranteed to fit inside [x0, x0 + total_w] without right-edge overflow.
inline std::array<DockSpan, 8> compute_wardrobe_dock_row2(float x0, float total_w, float s) {
    std::array<float, 8> w = {
        72.f * s,  // apply_char
        48.f * s,  // reload_f1
        0.f,       // slot_selector (elastic)
        46.f * s,  // preview
        68.f * s,  // apply_team
        68.f * s,  // save_f1
        44.f * s,  // rename
        44.f * s,  // delete
    };
    const float gap = 4.f * s;
    const float group_extra = 4.f * s;
    const float gaps_total = 7.f * gap + group_extra;
    float fixed_sum = 0.f;
    for (int i = 0; i < 8; ++i) fixed_sum += w[static_cast<size_t>(i)];
    const float min_slot_w = 104.f * s;
    const float avail_for_btns = std::max(1.f, total_w - gaps_total);
    if (avail_for_btns >= fixed_sum + min_slot_w) {
        w[2] = avail_for_btns - fixed_sum;
    } else {
        w[2] = min_slot_w;
        const float k = avail_for_btns / (fixed_sum + min_slot_w);
        for (float& bw : w) bw *= k;
    }
    std::array<DockSpan, 8> out{};
    float x = x0;
    for (int i = 0; i < 8; ++i) {
        out[static_cast<size_t>(i)] = {x, w[static_cast<size_t>(i)]};
        x += w[static_cast<size_t>(i)] + gap;
        if (i == 1) x += group_extra;
    }
    return out;
}

// ---- P3 Standalone Fitting Room layout & roster sorting helpers (zero ImGui/Vulkan deps) ----

// Roster sort tier: 0 = Active Party, 1 = Has Pending Draft, 2 = Joined/Owned, 3 = Unlocked, 4 = Locked.
inline int wardrobe_roster_tier(bool in_party, bool has_draft, bool owned_or_joined, bool unlocked) {
    if (in_party) return 0;
    if (has_draft) return 1;
    if (owned_or_joined) return 2;
    if (unlocked) return 3;
    return 4;
}

// 6 compact filter tabs over the left roster panel:
// [0:Party, 1:All, 2:Drivers, 3:Blades, 4:Common, 5:Mods]
inline std::array<DockSpan, 6> compute_wardrobe_filter_tabs(float x0, float total_w, float s) {
    const float gap = 3.f * s;
    const float w = std::max(1.f, (total_w - 5.f * gap) / 6.f);
    std::array<DockSpan, 6> out{};
    for (int i = 0; i < 6; ++i) {
        out[static_cast<size_t>(i)] = {x0 + i * (w + gap), w};
    }
    return out;
}

// P3 Dock Row 1: [0:outfit(elastic), 1:weapon(elastic), 2:picker, 3:stance0, 4:stance1, 5:stance2]
inline std::array<DockSpan, 6> compute_wardrobe_dock_p3_row1(float x0, float total_w, float s) {
    const float gap = 4.f * s;
    const float group_gap = 6.f * s;
    const float gaps = 4.f * gap + group_gap;
    float picker_w = 54.f * s;
    float stance_w = 56.f * s;
    const float fixed = picker_w + 3.f * stance_w;
    const float min_sel = 110.f * s;
    const float avail = std::max(1.f, total_w - gaps);
    float sel_w = 0.f;
    if (avail >= fixed + 2.f * min_sel) {
        sel_w = (avail - fixed) * 0.5f;
    } else {
        const float k = avail / (fixed + 2.f * min_sel);
        picker_w *= k;
        stance_w *= k;
        sel_w = min_sel * k;
    }
    const std::array<float, 6> ws = {sel_w, sel_w, picker_w, stance_w, stance_w, stance_w};
    std::array<DockSpan, 6> out{};
    float x = x0;
    for (int i = 0; i < 6; ++i) {
        out[static_cast<size_t>(i)] = {x, ws[static_cast<size_t>(i)]};
        x += ws[static_cast<size_t>(i)] + ((i == 2) ? group_gap : gap);
    }
    return out;
}

// P3 Dock Row 2 (F1 parity + Multi-Char Draft Apply):
// [0:cross_toggle, 1:lock_own, 2:lock_all, 3:reset_char, 4:reset_all, 5:discard, 6:apply_all(elastic)]
inline std::array<DockSpan, 7> compute_wardrobe_dock_p3_row2(float x0, float total_w, float s) {
    std::array<float, 7> w = {
        86.f * s,  // cross-type toggle
        62.f * s,  // lock own default weapon
        76.f * s,  // lock all unique defaults
        68.f * s,  // reset current char to stock
        68.f * s,  // reset whole team to stock
        68.f * s,  // discard staged draft
        0.f,       // apply pending team plan (elastic, primary CTA)
    };
    const float gap = 4.f * s;
    const float group_gap = 8.f * s;
    const float gaps = 5.f * gap + group_gap;
    float fixed_sum = 0.f;
    for (int i = 0; i < 6; ++i) fixed_sum += w[static_cast<size_t>(i)];
    const float min_apply_w = 108.f * s;
    const float avail = std::max(1.f, total_w - gaps);
    if (avail >= fixed_sum + min_apply_w) {
        w[6] = avail - fixed_sum;
    } else {
        w[6] = min_apply_w;
        const float k = avail / (fixed_sum + min_apply_w);
        for (float& bw : w) bw *= k;
    }
    std::array<DockSpan, 7> out{};
    static_assert(out.size() == w.size(), "P3 row2 span count must match fixed button count");
    float x = x0;
    for (int i = 0; i < static_cast<int>(out.size()); ++i) {
        out[static_cast<size_t>(i)] = {x, w[static_cast<size_t>(i)]};
        x += w[static_cast<size_t>(i)] + ((i == 4) ? group_gap : gap);
    }
    return out;
}

// P3 Dock Row 3 (Persistent 8-slot Snapshots):
// [0:slot_selector(elastic), 1:load_to_draft, 2:apply_slot, 3:save_applied, 4:rename, 5:delete]
inline std::array<DockSpan, 6> compute_wardrobe_dock_p3_row3(float x0, float total_w, float s) {
    std::array<float, 6> w = {
        0.f,       // slot selector (elastic)
        74.f * s,  // load snapshot -> draft
        74.f * s,  // apply snapshot directly
        76.f * s,  // save applied F1 -> snapshot
        48.f * s,  // rename
        48.f * s,  // delete
    };
    const float gap = 4.f * s;
    const float gaps = 5.f * gap;
    float fixed_sum = 0.f;
    for (int i = 1; i < 6; ++i) fixed_sum += w[static_cast<size_t>(i)];
    const float min_slot_w = 140.f * s;
    const float avail = std::max(1.f, total_w - gaps);
    if (avail >= fixed_sum + min_slot_w) {
        w[0] = avail - fixed_sum;
    } else {
        w[0] = min_slot_w;
        const float k = avail / (fixed_sum + min_slot_w);
        for (float& bw : w) bw *= k;
    }
    std::array<DockSpan, 6> out{};
    float x = x0;
    for (int i = 0; i < 6; ++i) {
        out[static_cast<size_t>(i)] = {x, w[static_cast<size_t>(i)]};
        x += w[static_cast<size_t>(i)] + gap;
    }
    return out;
}

// P3 decluttered 2-row Fitting Room dock (replaces the old 3-row 19-pill dock):
// Row 1: [0:outfit(elastic), 1:weapon(elastic), 2:picker, 3:stance0, 4:stance1, 5:stance2] (reuse compute_wardrobe_dock_p3_row1)
// Row 2: [0:presets_btn, 1:tools_btn, 2:revert_btn, 3:apply_cta(elastic)] — only 4 clean buttons!
inline std::array<DockSpan, 4> compute_wardrobe_dock_v2_row2(float x0, float total_w, float s) {
    std::array<float, 4> w = {
        152.f * s,  // 套装方案 (1/8)
        104.f * s,  // 快捷工具
        98.f * s,   // 撤销试穿
        0.f,        // 确认换装 (N) Y (elastic primary CTA)
    };
    const float gap = 6.f * s;
    const float group_gap = 12.f * s;
    const float gaps = 2.f * gap + group_gap;
    const float fixed_sum = w[0] + w[1] + w[2];
    const float min_cta_w = 136.f * s;
    const float avail = std::max(1.f, total_w - gaps);
    if (avail >= fixed_sum + min_cta_w) {
        w[3] = avail - fixed_sum;
    } else {
        w[3] = min_cta_w;
        const float k = avail / (fixed_sum + min_cta_w);
        for (float& bw : w) bw *= k;
    }
    std::array<DockSpan, 4> out{};
    float x = x0;
    for (int i = 0; i < 4; ++i) {
        out[static_cast<size_t>(i)] = {x, w[static_cast<size_t>(i)]};
        x += w[static_cast<size_t>(i)] + ((i == 1) ? group_gap : gap);
    }
    return out;
}

}  // namespace xc2::ui::studio_logic
