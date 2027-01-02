// SPDX-License-Identifier: GPL-3.0-or-later
// Shared Fusion V1 visual theme primitives and cached twilight sky/cloud backdrop for Alvis P5.
// Uses only ConduitRT OverlayCanvas SDF/text primitives and local native menu textures.
#pragma once

#include "alvis/xc2_alvis_shell_logic.h"
#include "nxrt/overlay_canvas.h"
#include "nxrt/play.h"
#include "ui/xc2_atlas_cache.h"
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "ui/xc2_sdf_widgets.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace xc2::alvis::theme {

using Color = uint32_t;

// Settled Fusion V1 color tokens (deep navy glass, cyan context, single warm gold focus).
inline constexpr Color kWhite       = 0xF3F8FFFFu;
inline constexpr Color kCyan        = 0x5CE8FFFFu;
inline constexpr Color kCyanSoft    = 0x3A88B8AAu;
inline constexpr Color kMuted       = 0x9BC0DBFFu;
inline constexpr Color kDim         = 0x6F8FA8FFu;
inline constexpr Color kGold        = 0xF5D27AFFu;
inline constexpr Color kGoldBright  = 0xFFE59EFFu;
inline constexpr Color kMint        = 0x6BF0B4FFu;
inline constexpr Color kCoral       = 0xFF8378FFu;
inline constexpr Color kAmber       = 0xF5B159FFu;

inline constexpr Color kRailTop     = 0x071429F0u;
inline constexpr Color kRailBot     = 0x040C1AF6u;
inline constexpr Color kCardTop     = 0x0F2644E4u;
inline constexpr Color kCardBot     = 0x07152AEBu;
inline constexpr Color kCardBorder  = 0x4D9BC4A8u;
inline constexpr Color kFooterTop   = 0x061326F4u;
inline constexpr Color kFooterBot   = 0x040B18FAu;
inline constexpr Color kGoldRowTop  = 0x7A5724CCu;
inline constexpr Color kGoldRowBot  = 0x47331AD4u;
inline constexpr Color kCyanSlotTop = 0x124B74B8u;
inline constexpr Color kCyanSlotBot = 0x0A304EC8u;
inline constexpr Color kHairline    = 0x66BCE044u;

inline Color with_alpha(Color rgba, float mul) {
    const uint32_t base_a = rgba & 0xFFu;
    const uint32_t a = static_cast<uint32_t>(std::clamp(static_cast<float>(base_a) * mul, 0.f, 255.f));
    return (rgba & 0xFFFFFF00u) | a;
}

inline void fill_rect(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& r, Color top, Color bot,
                      float alpha, Color border = 0u, float bevel = 0.f, float border_px = 1.4f,
                      float glow_px = 0.f, Color glow_col = 0u) {
    nxrt::gfx::SdfDrawParams p{};
    p.x = r.x;
    p.y = r.y;
    p.w = r.w;
    p.h = r.h;
    p.bevel_px = bevel;
    p.border_px = border ? border_px : 0.f;
    p.glow_softness_px = glow_px;
    p.focus_t = glow_px > 0.f ? 0.40f : 0.f;
    p.alpha = alpha;
    p.fill_rgba0 = top;
    p.fill_rgba1 = bot;
    p.border_rgba = border;
    p.glow_rgba = glow_col;
    p.mode = bevel > 0.f ? nxrt::gfx::SdfMode::ChamferBox : nxrt::gfx::SdfMode::RoundBox;
    p.radius_px = 0.f;
    c.emit_sdf(p);
}

inline void hline(const nxrt::gfx::CanvasBuildCtx& c, float x, float y, float w, float h, Color col, float alpha) {
    fill_rect(c, {x, y, w, h}, col, col, alpha);
}

inline void draw_card(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& r, float sc, float alpha,
                      bool cyan_accent = true) {
    fill_rect(c, r, kCardTop, kCardBot, alpha, kCardBorder, 14.f * sc, 1.4f * sc);
    if (cyan_accent) {
        hline(c, r.x + 22.f * sc, r.y + 1.f * sc, (std::min)(72.f * sc, r.w * 0.30f), 3.f * sc, kCyan, alpha);
    }
}

inline void draw_gold_focus_box(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& r, float sc, float alpha) {
    fill_rect(c, r, kGoldRowTop, kGoldRowBot, alpha, kGold, 8.f * sc, 1.6f * sc, 6.f * sc, 0xF5C76B55u);
}

inline void draw_cyan_context_box(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& r, float sc, float alpha) {
    fill_rect(c, r, kCyanSlotTop, kCyanSlotBot, alpha, kCyan, 8.f * sc, 1.5f * sc, 4.f * sc, 0x5CE8FF40u);
}

inline void draw_pill(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& r, float sc, float alpha,
                      const char* text, bool active_cyan, bool focused_gold) {
    if (focused_gold) {
        draw_gold_focus_box(c, r, sc, alpha);
    } else if (active_cyan) {
        draw_cyan_context_box(c, r, sc, alpha);
    } else {
        fill_rect(c, r, 0x0D223DC8u, 0x081629D0u, alpha, 0x4E8BB566u, 6.f * sc, 1.0f * sc);
    }
    const float font_px = 14.5f * sc;
    float tw = 0.f, th = 0.f;
    c.measure_text(font_px, text ? text : "", &tw, &th);
    const Color tc = focused_gold ? kGoldBright : active_cyan ? kCyan : kMuted;
    c.text(r.x + (r.w - tw) * 0.5f, r.y + (r.h - th) * 0.5f, font_px, with_alpha(tc, alpha), text ? text : "");
}

inline void draw_image(const nxrt::gfx::CanvasBuildCtx& c, uint64_t tex, const shell::Rect2D& r, float alpha,
                       float u0 = 0.f, float v0 = 0.f, float u1 = 1.f, float v1 = 1.f, float bevel = 0.f) {
    if (!tex) return;
    nxrt::gfx::SdfDrawParams p{};
    p.x = r.x;
    p.y = r.y;
    p.w = r.w;
    p.h = r.h;
    p.bevel_px = bevel;
    p.border_px = 0.f;
    p.glow_softness_px = 0.f;
    p.alpha = alpha;
    p.fill_rgba0 = 0xFFFFFFFFu;
    p.fill_rgba1 = 0xFFFFFFFFu;
    p.mode = nxrt::gfx::SdfMode::ChamferTex;
    p.u0 = u0;
    p.v0 = v0;
    p.u1 = u1;
    p.v1 = v1;
    c.emit_sdf(p, tex);
}

inline void draw_portrait(const nxrt::gfx::CanvasBuildCtx& c, const ui::WilayAtlas* face,
                          const ui::WilayAtlas* mnu_face, uint16_t char_id, const shell::Rect2D& r,
                          float sc, float alpha, Color border_rgba = 0x5CE8FF66u) {
    const auto ref = party::portrait_for_character(char_id);
    const ui::WilayAtlas* atlas =
        ref.atlas == party::PortraitAtlasKind::FaceWilay        ? face
        : ref.atlas == party::PortraitAtlasKind::MenuFaceWilay  ? mnu_face
        : ref.atlas == party::PortraitAtlasKind::TornaFaceWilay ? ui::acquire_wilay("/menu/image/dlc3_btl_face.wilay")
                                                                : nullptr;
    const uint32_t dim = ref.atlas == party::PortraitAtlasKind::MenuFaceWilay ? 192u : 256u;
    ui::AtlasCellUV uv{};
    if (atlas && ui::compute_cell_uv(atlas, dim, ref.cell, 0.015f, uv)) {
        draw_image(c, uv.tex_handle, r, alpha, uv.u0, uv.v0, uv.u1, uv.v1, 6.f * sc);
        if (border_rgba) {
            fill_rect(c, r, 0u, 0u, alpha, border_rgba, 6.f * sc, 1.2f * sc);
        }
        return;
    }
    // Graceful non-blocking placeholder when atlas or portrait mapping is unavailable.
    fill_rect(c, r, 0x102744D8u, 0x09182CE0u, alpha, border_rgba ? border_rgba : kCardBorder, 6.f * sc, 1.2f * sc);
    const std::string tag = "#" + std::to_string(char_id);
    float tw = 0.f, th = 0.f;
    c.measure_text(13.f * sc, tag.c_str(), &tw, &th);
    c.text(r.x + (r.w - tw) * 0.5f, r.y + (r.h - th) * 0.5f, 13.f * sc, with_alpha(kMuted, alpha), tag.c_str());
}

// Verified 1:1 cell index mapping for /menu/image/all_item.wilay (1152x1296 BC7, 8x9 grid of 144x144 white silhouettes).
// Covers every XC2 inventory category and subtype without mismatch or blank cells.
inline constexpr uint32_t kAllItemCellPx = 144u;

inline int all_item_cell(uint32_t category, uint32_t icon_id = 0u) {
    switch (category) {
        case 1u:  return 0;   // Core Chip
        case 2u:  return icon_id <= 9u ? static_cast<int>(36u + icon_id) : 1;   // Accessory subtypes 0..9 -> 36..45
        case 3u:  return 2;   // Aux Core (refined)
        case 5u:  return 3;   // Salvage Cylinder
        case 6u:  return 4;   // Key Item
        case 7u:  return (icon_id >= 4u && icon_id <= 11u) ? static_cast<int>(16u + (icon_id - 4u)) : 5; // Collectibles 4..11 -> 16..23
        case 8u:  return 6;   // Treasure
        case 9u:  return 7;   // Unrefined Aux Core
        case 10u: return (icon_id >= 12u && icon_id <= 23u) ? static_cast<int>(24u + (icon_id - 12u)) : 8; // Pouch 12..23 -> 24..35
        case 11u: return 9;   // Core Crystal
        case 12u: return 11;  // Booster
        case 14u: return 12;  // Information
        case 15u: return 14;  // Event Item
        case 16u: return 46;  // Poppi Role CPU
        case 17u: return 47;  // Poppi Element Core
        case 18u: return 48;  // Poppi Arts Card
        case 19u: return 49;  // Poppi Specials RAM
        case 20u: return 50;  // Poppi Skill RAM
        default:  return 64;  // '?' fallback
    }
}

inline bool draw_all_item_cell(const nxrt::gfx::CanvasBuildCtx& c, const ui::WilayAtlas* item_atlas, int cell,
                               const shell::Rect2D& r, float alpha, Color tint = 0xFFFFFFFFu,
                               Color frame_bg_top = 0x102844C8u, Color frame_bg_bot = 0x08172AD8u,
                               Color frame_border = 0x4E96C088u, float bevel_px = 5.f) {
    ui::AtlasCellUV uv{};
    if (!item_atlas || cell < 0 || !ui::compute_cell_uv(item_atlas, kAllItemCellPx, static_cast<uint32_t>(cell), 0.015f, uv)) {
        return false;
    }
    if (frame_bg_top || frame_border) {
        fill_rect(c, r, frame_bg_top, frame_bg_bot, alpha, frame_border, bevel_px, 1.0f);
    }
    const float inset = r.w * 0.12f;
    nxrt::gfx::SdfDrawParams p{};
    p.mode = nxrt::gfx::SdfMode::ChamferTex;
    p.x = r.x + inset;
    p.y = r.y + inset;
    p.w = r.w - inset * 2.f;
    p.h = r.h - inset * 2.f;
    p.bevel_px = 0.f;
    p.border_px = 0.f;
    p.glow_softness_px = 0.f;
    p.alpha = alpha;
    p.u0 = uv.u0; p.v0 = uv.v0; p.u1 = uv.u1; p.v1 = uv.v1;
    p.fill_rgba0 = tint;
    p.fill_rgba1 = tint;
    c.emit_sdf(p, uv.tex_handle);
    return true;
}

// Vector ALVIS tri-prong emblem drawn purely with SDF primitives (no special font glyphs).
inline void draw_alvis_emblem(const nxrt::gfx::CanvasBuildCtx& c, float cx, float cy, float radius, float alpha) {
    const float bar_w = radius * 0.24f;
    const float bar_h = radius * 1.15f;
    fill_rect(c, {cx - bar_w * 0.5f, cy - radius * 0.92f, bar_w, bar_h}, kGoldBright, kGold, alpha, 0u, bar_w * 0.3f);
    fill_rect(c, {cx - radius * 0.72f, cy + radius * 0.16f, radius * 1.44f, bar_w * 0.92f}, kGold, 0xC9973EFFu,
              alpha, 0u, bar_w * 0.3f);
    fill_rect(c, {cx - radius * 0.26f, cy - radius * 0.24f, radius * 0.52f, radius * 0.52f}, kCyan, 0x2692C4FFu,
              alpha, kGoldBright, radius * 0.18f, 1.2f);
}

// Shared gamepad badge + label pair for the fixed bottom action bar.
inline float draw_footer_hint(const nxrt::gfx::CanvasBuildCtx& c, float x, float cy, float sc, float alpha,
                              const char* key_label, const char* desc, Color badge_col = kGold) {
    const float badge_h = 24.f * sc;
    float kw = 0.f, kh = 0.f;
    c.measure_text(13.f * sc, key_label, &kw, &kh);
    const float badge_w = (std::max)(badge_h, kw + 14.f * sc);
    const shell::Rect2D br{x, cy - badge_h * 0.5f, badge_w, badge_h};
    fill_rect(c, br, 0x0C1F38E8u, 0x071324F0u, alpha, badge_col, 6.f * sc, 1.3f * sc);
    c.text(br.x + (br.w - kw) * 0.5f, br.y + (br.h - kh) * 0.5f, 13.f * sc, with_alpha(badge_col, alpha), key_label);

    float dw = 0.f, dh = 0.f;
    c.measure_text(14.5f * sc, desc, &dw, &dh);
    const float tx = br.x + br.w + 8.f * sc;
    c.text(tx, cy - dh * 0.5f, 14.5f * sc, with_alpha(kWhite, alpha), desc);
    return tx + dw + 24.f * sc;
}

// Procedural twilight Alrest sky LUT + native cloud band (proven in P5-2A).
class BackdropCache {
public:
    void draw(const nxrt::gfx::CanvasBuildCtx& c, const shell::Rect2D& safe, float alpha) {
        ensure_loaded();
        if (sky_tex_) {
            draw_image(c, sky_tex_, safe, alpha);
        } else {
            fill_rect(c, safe, 0x0B1F42FFu, 0x051024FFu, alpha);
        }
        // Subtle deterministic starfield in the upper sky band.
        unsigned seed = 27u;
        const float star_h = safe.h * 0.36f;
        for (int i = 0; i < 180; ++i) {
            seed = 1664525u * seed + 1013904223u;
            const float sx = safe.x + static_cast<float>(seed % 1920u) * (safe.w / 1920.f);
            const float sy = safe.y + static_cast<float>((seed >> 16) % 390u) * (star_h / 390.f);
            const float sz = (i % 17 == 0 ? 2.6f : 1.4f) * c.scale;
            hline(c, sx, sy, sz, sz, i % 17 == 0 ? 0xFFF0C9AAu : 0xABCFFF78u, alpha);
        }
        if (cloud_atlas_ && cloud_atlas_->tex_handle) {
            const float cloud_y = safe.y + safe.h * 0.435f;
            draw_image(c, cloud_atlas_->tex_handle, {safe.x, cloud_y, safe.w, safe.h - (cloud_y - safe.y)},
                       alpha * 0.92f, 0.97f, 0.f, 0.26f, 1.f);
        }
        // Subtle darkening wash for high UI contrast.
        fill_rect(c, safe, 0x07183440u, 0x03112680u, alpha);
    }

    void release() {
        sky_tex_ = 0;
        cloud_atlas_ = nullptr;
        attempted_ = false;
    }

private:
    static float mist(float x, float y) {
        auto hash = [](int ix, int iy) {
            unsigned v = static_cast<unsigned>(ix) * 0x9e3779b9u + static_cast<unsigned>(iy) * 0xa341316cu;
            v = (v ^ (v >> 16)) * 0x7feb352du;
            v = (v ^ (v >> 15)) * 0x846ca68bu;
            return static_cast<float>((v ^ (v >> 16)) & 65535u) / 65535.f;
        };
        auto blend = [](float a, float b, float t) { return a + (b - a) * t * t * (3.f - 2.f * t); };
        float sum = 0.f, weight = 0.5f;
        for (int i = 0; i < 6; ++i) {
            const int ix = static_cast<int>(std::floor(x));
            const int iy = static_cast<int>(std::floor(y));
            sum += weight * blend(blend(hash(ix, iy), hash(ix + 1, iy), x - ix),
                                  blend(hash(ix, iy + 1), hash(ix + 1, iy + 1), x - ix), y - iy);
            x = x * 2.07f + 3.3f;
            y = y * 2.03f + 1.7f;
            weight *= 0.54f;
        }
        return sum;
    }

    void ensure_loaded() {
        if (attempted_) return;
        attempted_ = true;
        cloud_atlas_ = ui::acquire_wilay("/menu/image/mnu077_bg_cloud_2_a.wilay");
        constexpr int w = 640, h = 360;
        std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4u);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const float u = static_cast<float>(x) / w;
                const float v = static_cast<float>(y) / h;
                const float dx = (u - 0.62f) * 1.78f;
                const float dy = v - 0.52f;
                const float d = std::sqrt(dx * dx + dy * dy);
                const float horizon = std::exp(-std::abs(dy) * 4.9f);
                const float glow = std::exp(-d * 5.0f) + 0.55f * std::exp(-d * 20.0f);
                const float vapor = mist(u * 8.f + 12.f, v * 17.f + 4.f);
                const float haze = std::clamp((vapor - 0.49f) * 5.f, 0.f, 1.f) * (std::min)(1.f, v * 3.f);
                const float light = haze * (0.45f + glow) * 0.80f;
                auto* p = pixels.data() + 4 * (y * w + x);
                auto byte = [](float n) { return static_cast<uint8_t>(std::clamp(n, 0.f, 255.f)); };
                p[0] = byte(4.f + 112.f * horizon + 235.f * glow + 82.f * light);
                p[1] = byte(17.f + 98.f * horizon + 112.f * glow + 60.f * light);
                p[2] = byte(50.f + 132.f * horizon + 34.f * glow + 76.f * light);
                p[3] = 255u;
            }
        }
        sky_tex_ = nxrt::play::create_hud_texture_rgba8(w, h, pixels.data(), pixels.size());
    }

    bool attempted_ = false;
    uint64_t sky_tex_ = 0;
    const ui::WilayAtlas* cloud_atlas_ = nullptr;
};

}  // namespace xc2::alvis::theme
