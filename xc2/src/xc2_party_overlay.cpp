// SPDX-License-Identifier: GPL-3.0-or-later
// LB-hold party-switch diamond overlay for XC2 (3.0.1) — works in both battle (E/W Drivers, N/S empty)
// and on the field (E/W Drivers, N/S Blades).
// Loads Driver & Blade portraits lazily from the player's own /menu/image/{face,mnu_face}.wilay (zero game assets in repo).

#include "xc2_party_overlay.h"
#include "xc2_party_switch.h"
#include "xc2_nav_mesh.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/play.h"

namespace xc2::party {
namespace {

struct PortraitUV {
    uint64_t tex_id = 0;
    float u0 = 0.f, v0 = 0.f, u1 = 0.f, v1 = 0.f;
};

struct CharacterPortraitAtlas {
    bool tried = false;
    uint64_t face_tex = 0;
    uint32_t face_cols = 8;
    uint32_t face_rows = 26;
    uint64_t menu_tex = 0;
    uint32_t menu_cols = 8;
    uint32_t menu_rows = 12;

    static uint32_t rd32(const uint8_t* p) {
        uint32_t v = 0;
        std::memcpy(&v, p, 4);
        return v;
    }

    // Applies a crisp per-pixel 45-degree diamond alpha mask to BC3 256x256 portrait cells in-place
    // so every portrait fills its diamond edge-to-edge without square corner bleed.
    static void mask_bc3_cells_diamond(std::vector<uint8_t>& lin, uint32_t w, uint32_t h, uint32_t max_cell) {
        const uint32_t bw = w / 4u;
        const uint32_t cell_cols = w / 256u;
        const uint32_t cell_rows = h / 256u;
        for (uint32_t cell = 0u; cell < max_cell; ++cell) {
            const uint32_t cc = cell % cell_cols;
            const uint32_t cr = cell / cell_cols;
            if (cr >= cell_rows) break;
            const uint32_t bx0 = cc * 64u;
            const uint32_t by0 = cr * 64u;
            for (uint32_t lby = 0; lby < 64u; ++lby) {
                for (uint32_t lbx = 0; lbx < 64u; ++lbx) {
                    const float cx_blk = static_cast<float>(lbx * 4u) + 1.5f - 127.5f;
                    const float cy_blk = static_cast<float>(lby * 4u) + 1.5f - 127.5f;
                    const float d_blk = std::fabs(cx_blk) + std::fabs(cy_blk);
                    uint8_t* blk = lin.data() + (static_cast<size_t>(by0 + lby) * bw + (bx0 + lbx)) * 16ull;
                    if (d_blk <= 118.0f) continue;  // fully inside diamond: keep original alpha
                    if (d_blk >= 130.0f) {
                        std::memset(blk, 0, 8);     // fully outside diamond: alpha = 0
                        continue;
                    }
                    uint64_t idx_bits = 0;
                    for (uint32_t py = 0; py < 4u; ++py) {
                        for (uint32_t px = 0; px < 4u; ++px) {
                            const float fx = static_cast<float>(lbx * 4u + px) - 127.5f;
                            const float fy = static_cast<float>(lby * 4u + py) - 127.5f;
                            const uint64_t code = (std::fabs(fx) + std::fabs(fy) <= 124.0f) ? 0ull : 1ull;
                            idx_bits |= (code << ((py * 4u + px) * 3u));
                        }
                    }
                    blk[0] = 255u;
                    blk[1] = 0u;
                    for (int k = 0; k < 6; ++k) blk[2 + k] = static_cast<uint8_t>((idx_bits >> (k * 8)) & 0xFFu);
                }
            }
        }
    }

    static bool untile_and_upload_wilay(const char* path,
                                        uint32_t cell_px,
                                        bool apply_diamond_mask,
                                        uint64_t& out_tex,
                                        uint32_t& out_cols,
                                        uint32_t& out_rows) {
        std::vector<uint8_t> raw;
        if (!xc2::nav::read_archive_file(path, raw) || raw.size() < 0x1040) return false;
        if (std::memcmp(raw.data() + raw.size() - 4, "LBIM", 4) != 0) return false;

        const uint8_t* lb = raw.data() + raw.size() - 0x28;
        const uint32_t img_sz = rd32(lb + 0x00);
        const uint32_t w = rd32(lb + 0x08);
        const uint32_t h = rd32(lb + 0x0C);
        const uint32_t fmt = rd32(lb + 0x18);
        if ((fmt != 68u && fmt != 77u) || w < cell_px || h < cell_px || (w & 3u) || (h & 3u)) return false;
        if (0x1000ull + img_sz > raw.size()) return false;

        const uint32_t bw = w / 4u;
        const uint32_t bh = h / 4u;
        const size_t lin_bytes = static_cast<size_t>(bw) * static_cast<size_t>(bh) * 16ull;
        if (img_sz < lin_bytes) return false;

        const uint32_t gobs_x = (bw * 16u + 63u) / 64u;
        uint32_t bh_gobs = 16u;
        while (bh_gobs > 1u && (bh_gobs / 2u) * 8u >= bh) bh_gobs /= 2u;
        const uint32_t gob_h = 8u * bh_gobs;
        const size_t block_bytes = 512ull * bh_gobs;

        const uint8_t* src = raw.data() + 0x1000;
        std::vector<uint8_t> lin(lin_bytes, 0);
        for (uint32_t y = 0; y < bh; ++y) {
            const uint32_t by = y / gob_h;
            const uint32_t gy = (y % gob_h) / 8u;
            const uint32_t ly = y & 7u;
            for (uint32_t bx = 0; bx < bw; ++bx) {
                const uint32_t x_byte = bx * 16u;
                const uint32_t gx = x_byte / 64u;
                const uint32_t lx = x_byte & 63u;
                const uint32_t gob_off =
                    ((lx & 0x20u) >> 5) * 256u +
                    ((ly & 0x06u) >> 1) * 64u +
                    ((lx & 0x10u) >> 4) * 32u +
                    (ly & 1u) * 16u +
                    (lx & 0x0Fu);
                const size_t src_off = (static_cast<size_t>(by) * gobs_x + gx) * block_bytes +
                                       static_cast<size_t>(gy) * 512ull + gob_off;
                if (src_off + 16ull <= img_sz) {
                    std::memcpy(lin.data() + (static_cast<size_t>(y) * bw + bx) * 16ull, src + src_off, 16);
                }
            }
        }

        if (apply_diamond_mask && fmt == 68u && cell_px == 256u) {
            mask_bc3_cells_diamond(lin, w, h, 64u);
        }

        out_tex = (fmt == 77u) ? nxrt::play::create_hud_texture_bc7(w, h, lin.data(), lin.size())
                               : nxrt::play::create_hud_texture_bc3(w, h, lin.data(), lin.size());
        if (!out_tex) return false;
        out_cols = w / cell_px;
        out_rows = h / cell_px;
        NXLOG_I("party", "loaded portrait atlas %s (%ux%u, %ux%u cells)", path, w, h, out_cols, out_rows);
        return true;
    }

    void ensure_loaded() {
        if (tried) return;
        tried = true;
        untile_and_upload_wilay("/menu/image/face.wilay", 256u, true, face_tex, face_cols, face_rows);
        untile_and_upload_wilay("/menu/image/mnu_face.wilay", 192u, false, menu_tex, menu_cols, menu_rows);
    }

    bool lookup(uint16_t char_id, PortraitUV& out) {
        ensure_loaded();
        const PortraitCellRef ref = portrait_for_character(char_id);
        uint64_t tex = 0;
        uint32_t cols = 0, rows = 0;
        if (ref.atlas == PortraitAtlasKind::FaceWilay) {
            tex = face_tex;
            cols = face_cols;
            rows = face_rows;
        } else if (ref.atlas == PortraitAtlasKind::MenuFaceWilay) {
            tex = menu_tex;
            cols = menu_cols;
            rows = menu_rows;
        } else {
            return false;
        }
        if (!tex || cols == 0 || rows == 0) return false;
        const uint32_t col = static_cast<uint32_t>(ref.cell) % cols;
        const uint32_t row = static_cast<uint32_t>(ref.cell) / cols;
        if (row >= rows) return false;
        const float pad_u = 0.02f / static_cast<float>(cols);
        const float pad_v = 0.02f / static_cast<float>(rows);
        out.tex_id = tex;
        out.u0 = static_cast<float>(col) / static_cast<float>(cols) + pad_u;
        out.v0 = static_cast<float>(row) / static_cast<float>(rows) + pad_v;
        out.u1 = static_cast<float>(col + 1) / static_cast<float>(cols) - pad_u;
        out.v1 = static_cast<float>(row + 1) / static_cast<float>(rows) - pad_v;
        return true;
    }
};

CharacterPortraitAtlas& portrait_atlas() {
    static CharacterPortraitAtlas s;
    return s;
}

void draw_diamond(const nxrt::gfx::HudCanvas& c,
                  float cx,
                  float cy,
                  float r,
                  uint16_t char_id,
                  float scale) {
    const float shadow_r = r + 3.0f * scale;
    c.quad_filled(cx, cy - shadow_r, cx + shadow_r, cy, cx, cy + shadow_r, cx - shadow_r, cy, 0x040912B0u);

    const bool has_char = (char_id != 0u);
    const uint32_t bg = has_char ? 0x0C1C2EE4u : 0x09131FB0u;
    c.quad_filled(cx, cy - r, cx + r, cy, cx, cy + r, cx - r, cy, bg);

    if (has_char) {
        PortraitUV uv{};
        if (portrait_atlas().lookup(char_id, uv)) {
            c.image(uv.tex_id, cx - r, cy - r, cx + r, cy + r, uv.u0, uv.v0, uv.u1, uv.v1, 0xFFFFFFFFu);
        }
    }

    const uint32_t outer_col = has_char ? 0xD8F1FFFFu : 0x7A8FA490u;
    const uint32_t inner_col = has_char ? 0x5CC8E8C8u : 0x4A607460u;
    const float outer_thick = (has_char ? 2.4f : 1.8f) * scale;
    const float inner_r = r - 4.0f * scale;
    c.quad(cx, cy - r, cx + r, cy, cx, cy + r, cx - r, cy, outer_col, outer_thick);
    if (inner_r > 4.0f) {
        c.quad(cx, cy - inner_r, cx + inner_r, cy, cx, cy + inner_r, cx - inner_r, cy, inner_col, 1.2f * scale);
    }
}

}  // namespace

void draw_overlay(const nxrt::gfx::HudCanvas& c) {
    if (!c.draw_list || c.width == 0 || c.height == 0) return;
    const SwitchHudPreview preview = switch_hud_preview();
    if (!preview.active) return;

    const float w = static_cast<float>(c.width);
    const float h = static_cast<float>(c.height);
    const float scale = h / 1080.0f;

    // Anchored to XC2's native bottom-right Arts palette cross (measured on 16:9: cx=0.9155*W, cy=0.815*H).
    const float cx = w - 0.1502f * h;
    const float cy = 0.8150f * h;
    const float offset = 0.0850f * h;
    const float radius = 0.0490f * h;

    // North = Next Blade (field), South = Prev Blade (field); both empty in battle.
    draw_diamond(c, cx, cy - offset, radius, preview.north_id, scale);
    draw_diamond(c, cx, cy + offset, radius, preview.south_id, scale);

    // West = Prev active Driver, East = Next active Driver.
    draw_diamond(c, cx - offset, cy, radius, preview.west_id, scale);
    draw_diamond(c, cx + offset, cy, radius, preview.east_id, scale);
}

}  // namespace xc2::party
