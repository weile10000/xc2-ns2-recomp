// SPDX-License-Identifier: GPL-3.0-or-later
// Texture rectangle patch (nxrt/tex_patch.h): each level the rectangle covers is untiled, the rectangle's blocks are replaced, the level is
// tiled back into the game's storage and the texture is marked CPU-written (the registry's normal path to a re-upload).
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

#include <nxrt/tex_patch.h>

#include "astc2bc7.h"
#include "nvn_core.h"
#include "nvn_format.h"
#include "nvn_texture_layout.h"

namespace nxrt::gfx {
namespace {

using nvn::be::Texture;

std::mutex g_mu;   // one patch at a time (each rewrites whole levels)

Texture* bc7_texture(const void* guest) {
    Texture* t = nvn::be::host_of<Texture>(guest);
    if (!t || t->destroyed.load() || !t->mem || !t->block_linear || !t->fmt) return nullptr;
    if (t->fmt->nvn != NVN_FORMAT_BPTC_UNORM && t->fmt->nvn != NVN_FORMAT_BPTC_UNORM_SRGB) return nullptr;
    return t;
}

// The levels the level-0 rectangle (x, y, w, h) covers whole: the rectangle halves per level and must stay block aligned (4 texels).
uint32_t rect_levels(const Texture* t, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t n = 0;
    for (uint32_t l = 0; l < std::max(t->levels, 1u) && l < 16; ++l) {
        const uint32_t m = (4u << l) - 1;
        if ((x | y | w | h) & m) break;
        ++n;
    }
    return n;
}

// Runs fn(level's blocks as a linear row-major array, blocks per row) on one level of one layer and, when `write`, writes the level back.
template <class Fn> bool with_level(Texture* t, uint32_t level, uint32_t x, uint32_t y, uint32_t w, uint32_t h, bool write, Fn fn,
                                    uint32_t layer = 0) {
    if ((x | y | w | h) & 3u || w == 0 || h == 0) return false;
    const nvn::be::TexLayout tl = nvn::be::compute_texture_layout(t->b);
    if (!tl.valid || !tl.block_linear || level >= tl.layout.levels.size() || layer >= std::max(tl.layers, 1u)) return false;
    const tegra::LevelLayout& lv = tl.layout.levels[level];
    const uint64_t at = lv.tiled_offset + static_cast<uint64_t>(layer) * tl.layout.tiled_layer_stride;
    if (x + w > lv.width || y + h > lv.height || at + lv.tiled_size > t->storage_size) return false;
    std::vector<uint8_t> lin(static_cast<size_t>(lv.linear_slice_size));
    std::lock_guard<std::mutex> lk(g_mu);
    uint8_t* tiled = t->mem + at;
    tegra::untile_level(tl.desc, lv, tiled, lin.data());
    fn(lin.data(), static_cast<size_t>(lv.linear_row_stride));
    if (!write) return true;
    tegra::tile_level(tl.desc, lv, lin.data(), tiled);
    return true;
}

void mark_written(Texture* t) {
    t->cpu_dirty.store(true);
    nvn::be::textures_cpu_wrote(t->mem, t->storage_size);
}

// Half size, alpha-weighted 2x2 box filter of straight-alpha RGBA.
std::vector<uint8_t> half(const std::vector<uint8_t>& src, uint32_t w, uint32_t h) {
    const uint32_t hw = w / 2, hh = h / 2;
    std::vector<uint8_t> out(static_cast<size_t>(hw) * hh * 4);
    for (uint32_t y = 0; y < hh; ++y)
        for (uint32_t x = 0; x < hw; ++x) {
            float c[3] = {0, 0, 0}, a = 0;
            for (uint32_t k = 0; k < 4; ++k) {
                const uint8_t* p = &src[(static_cast<size_t>(2 * y + k / 2) * w + 2 * x + k % 2) * 4];
                for (int ch = 0; ch < 3; ++ch) c[ch] += p[ch] * static_cast<float>(p[3]);
                a += p[3];
            }
            uint8_t* o = &out[(static_cast<size_t>(y) * hw + x) * 4];
            for (int ch = 0; ch < 3; ++ch) o[ch] = static_cast<uint8_t>(a > 0 ? std::min(255.f, c[ch] / a + 0.5f) : 0);
            o[3] = static_cast<uint8_t>(a / 4 + 0.5f);
        }
    return out;
}

}  // namespace

bool guest_texture_info(const void* guest, GuestTexInfo* out) {
    const Texture* t = nvn::be::host_of<Texture>(guest);
    if (!t || t->destroyed.load()) return false;
    out->id = t->id;
    out->width = static_cast<uint32_t>(t->b.width);
    out->height = static_cast<uint32_t>(t->b.height);
    out->levels = t->levels;
    out->layers = t->layers;
    out->bc7 = bc7_texture(guest) != nullptr;
    out->srgb = t->fmt && t->fmt->srgb;
    return true;
}

namespace {

bool patch(Texture* t, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* rgba, std::vector<uint8_t>* saved) {
    if (!t || !rgba) return false;
    const uint32_t n = rect_levels(t, x, y, w, h);
    if (n == 0) return false;
    std::vector<uint8_t> img(rgba, rgba + static_cast<size_t>(w) * h * 4), old;
    bool ok = true;
    for (uint32_t l = 0; l < n && ok; ++l) {
        const uint32_t lw = w >> l, lh = h >> l, lx = x >> l, ly = y >> l;
        if (l) img = half(img, lw * 2, lh * 2);
        std::vector<uint8_t> enc(static_cast<size_t>(lw / 4) * (lh / 4) * 16);
        a2b_options opt{};
        opt.quality = A2B_DEFAULT_QUALITY;
        opt.threads = 1;
        opt.allow_opaque_mode6 = 0;
        if (a2b_encode_bc7(lw, lh, img.data(), &opt, enc.data(), enc.size(), nullptr) != A2B_OK) return false;
        const size_t row = static_cast<size_t>(lw / 4) * 16;
        ok = with_level(t, l, lx, ly, lw, lh, true, [&](uint8_t* lin, size_t stride) {
            for (uint32_t by = 0; by < lh / 4; ++by) {
                uint8_t* dst = lin + (ly / 4 + by) * stride + static_cast<size_t>(lx / 4) * 16;
                old.insert(old.end(), dst, dst + row);
                std::memcpy(dst, enc.data() + by * row, row);
            }
        });
    }
    if (saved) *saved = std::move(old);
    mark_written(t);
    return ok;
}

bool is_bc7(const Texture& t) {
    return !t.destroyed.load() && t.mem && t.block_linear && t.fmt && (t.fmt->nvn == NVN_FORMAT_BPTC_UNORM || t.fmt->nvn == NVN_FORMAT_BPTC_UNORM_SRGB);
}

}  // namespace

bool texture_patch_bc7(const void* guest, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* rgba, std::vector<uint8_t>* saved) {
    return patch(bc7_texture(guest), x, y, w, h, rgba, saved);
}

int texture_patch_bc7_matching(const Bc7Match& m, const uint8_t* rgba, std::vector<uint32_t>* checked) {
    struct Want { uint32_t w, h; const std::vector<uint32_t>* skip; } want{m.width, m.height, checked};
    auto pred = [](const Texture& t, void* u) {
        const Want& wt = *static_cast<const Want*>(u);
        if (!is_bc7(t) || static_cast<uint32_t>(t.b.width) != wt.w || static_cast<uint32_t>(t.b.height) != wt.h) return false;
        if (!(t.prep_flags.load() & 1)) return false;   // not drawn yet: the game may still be filling it (looked at once it was uploaded)
        return !wt.skip || std::find(wt.skip->begin(), wt.skip->end(), t.id) == wt.skip->end();
    };
    int n = 0;
    for (const nvn::be::Ref<Texture>& r : nvn::be::texture_registry_collect(pred, &want)) {
        Texture* t = r.get();
        if (checked) checked->push_back(t->id);
        uint64_t hash = 0xcbf29ce484222325ull;   // FNV-1a 64 of the rectangle's blocks, row by row
        const bool read = with_level(t, 0, m.x, m.y, m.w, m.h, false, [&](uint8_t* lin, size_t stride) {
            for (uint32_t by = 0; by < m.h / 4; ++by) {
                const uint8_t* row = lin + (m.y / 4 + by) * stride + static_cast<size_t>(m.x / 4) * 16;
                for (size_t i = 0; i < static_cast<size_t>(m.w / 4) * 16; ++i) hash = (hash ^ row[i]) * 0x100000001b3ull;
            }
        });
        if (read && hash == m.hash && patch(t, m.x, m.y, m.w, m.h, rgba, nullptr)) ++n;
    }
    return n;
}

bool texture_put_bc7_blocks(const void* guest, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* blocks, size_t size) {
    Texture* t = bc7_texture(guest);
    if (!t || !blocks) return false;
    const uint32_t n = rect_levels(t, x, y, w, h);
    size_t at = 0;
    bool ok = n != 0;
    for (uint32_t l = 0; l < n && ok; ++l) {
        const uint32_t lw = w >> l, lh = h >> l, lx = x >> l, ly = y >> l;
        const size_t row = static_cast<size_t>(lw / 4) * 16;
        if (at + row * (lh / 4) > size) break;
        ok = with_level(t, l, lx, ly, lw, lh, true, [&](uint8_t* lin, size_t stride) {
            for (uint32_t by = 0; by < lh / 4; ++by, at += row) std::memcpy(lin + (ly / 4 + by) * stride + static_cast<size_t>(lx / 4) * 16, blocks + at, row);
        });
    }
    mark_written(t);
    return ok;
}

// ---- any 4x4 block texture, known by its storage --------------------------------------------------------------------------------------
using nvn::be::Ref;

namespace {

bool block4(const Texture& t) {
    return !t.destroyed.load() && t.mem && t.block_linear && t.fmt && t.fmt->compressed && t.fmt->block_w == 4 && t.fmt->block_h == 4;
}

Ref<Texture> texture_by_id(uint32_t id) {
    auto pred = [](const Texture& t, void* u) { return t.id == *static_cast<const uint32_t*>(u) && block4(t); };
    std::vector<Ref<Texture>> v = nvn::be::texture_registry_collect(pred, &id);
    return v.empty() ? Ref<Texture>() : std::move(v.front());
}

}  // namespace

std::vector<uint32_t> texture_find_by_content(const TexContentMatch& m, const std::vector<uint32_t>* skip) {
    struct Want { const TexContentMatch* m; const std::vector<uint32_t>* skip; } want{&m, skip};
    auto pred = [](const Texture& t, void* u) {
        const Want& wt = *static_cast<const Want*>(u);
        if (!block4(t) || (wt.m->nvn_format != 0 && t.fmt->nvn != wt.m->nvn_format) || static_cast<uint32_t>(t.b.width) != wt.m->width ||
            static_cast<uint32_t>(t.b.height) != wt.m->height || std::max(t.layers, 1u) != std::max(wt.m->layers, 1u))
            return false;
        return !wt.skip || std::find(wt.skip->begin(), wt.skip->end(), t.id) == wt.skip->end();
    };
    std::vector<uint32_t> out;
    if (!m.data || !m.size) return out;
    for (const Ref<Texture>& r : nvn::be::texture_registry_collect(pred, &want)) {
        const Texture* t = r.get();
        if (t->storage_size >= m.size && std::memcmp(t->mem, m.data, m.size) == 0) out.push_back(t->id);
    }
    return out;
}

namespace {

// Compact high-quality RGBA8 -> BC3 (DXT5) 4x4 block encoder for crisp UI glyph atlases.
uint16_t pack_rgb565(int r, int g, int b) {
    const uint16_t r5 = static_cast<uint16_t>((std::clamp(r, 0, 255) * 31 + 127) / 255);
    const uint16_t g6 = static_cast<uint16_t>((std::clamp(g, 0, 255) * 63 + 127) / 255);
    const uint16_t b5 = static_cast<uint16_t>((std::clamp(b, 0, 255) * 31 + 127) / 255);
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

void unpack_rgb565(uint16_t c, int out[3]) {
    const int r5 = (c >> 11) & 31, g6 = (c >> 5) & 63, b5 = c & 31;
    out[0] = (r5 << 3) | (r5 >> 2);
    out[1] = (g6 << 2) | (g6 >> 4);
    out[2] = (b5 << 3) | (b5 >> 2);
}

void encode_bc3_block(const uint8_t* rgba, uint32_t stride_px, uint8_t out[16]) {
    uint8_t a_min = 255, a_max = 0;
    uint8_t mid_min = 255, mid_max = 0;
    bool has_mid = false;
    int vis_idx[16];
    int n_vis = 0;
    uint8_t px[16][4];
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t* p = rgba + (static_cast<size_t>(y) * stride_px + x) * 4;
            const int i = static_cast<int>(y * 4 + x);
            px[i][0] = p[0]; px[i][1] = p[1]; px[i][2] = p[2]; px[i][3] = p[3];
            if (p[3] < a_min) a_min = p[3];
            if (p[3] > a_max) a_max = p[3];
            if (p[3] > 0 && p[3] < 255) {
                has_mid = true;
                if (p[3] < mid_min) mid_min = p[3];
                if (p[3] > mid_max) mid_max = p[3];
            }
            if (p[3] > 8) vis_idx[n_vis++] = i;
        }
    }
    // Alpha block: choose the lower-error of 8-value ramp (a0 > a1) and 6-value ramp with exact 0/255 (a0 <= a1).
    if (a_max == a_min) {
        out[0] = a_max; out[1] = a_min;
        std::memset(out + 2, 0, 6);
    } else {
        auto eval_alpha = [&](uint8_t e0, uint8_t e1, uint64_t& bits) -> int {
            uint8_t pal[8];
            pal[0] = e0;
            pal[1] = e1;
            if (e0 > e1) {
                for (int k = 1; k <= 6; ++k) pal[k + 1] = static_cast<uint8_t>(((7 - k) * e0 + k * e1) / 7);
            } else {
                for (int k = 1; k <= 4; ++k) pal[k + 1] = static_cast<uint8_t>(((5 - k) * e0 + k * e1) / 5);
                pal[6] = 0;
                pal[7] = 255;
            }
            bits = 0;
            int err = 0;
            for (int i = 0; i < 16; ++i) {
                int best = 0, best_d = 9999;
                for (int k = 0; k < 8; ++k) {
                    const int d = std::abs(int(px[i][3]) - int(pal[k]));
                    if (d < best_d) { best_d = d; best = k; }
                }
                err += best_d * best_d;
                bits |= static_cast<uint64_t>(best) << (3 * i);
            }
            return err;
        };
        uint8_t best_a0 = a_max, best_a1 = a_min;
        uint64_t best_abits = 0;
        int best_err = eval_alpha(a_max, a_min, best_abits);
        if (has_mid && (a_min == 0 || a_max == 255)) {
            uint64_t bits6 = 0;
            const int err6 = eval_alpha(mid_min, mid_max, bits6);
            if (err6 < best_err) {
                best_a0 = mid_min;
                best_a1 = mid_max;
                best_abits = bits6;
            }
        }
        out[0] = best_a0; out[1] = best_a1;
        for (int b = 0; b < 6; ++b) out[2 + b] = static_cast<uint8_t>((best_abits >> (8 * b)) & 0xFFu);
    }
    // Color block (4-color opaque mode: c0 >= c1). Pick the farthest pair among visible pixels so opposing hues
    // (e.g. red vs blue) get exact endpoints instead of RGB bounding-box corners.
    if (n_vis == 0) {
        std::memset(out + 8, 0, 8);
        return;
    }
    int best_i = vis_idx[0], best_j = vis_idx[0], best_dist = -1;
    for (int a = 0; a < n_vis; ++a) {
        for (int b = a + 1; b < n_vis; ++b) {
            const int ia = vis_idx[a], ib = vis_idx[b];
            const int dr = int(px[ia][0]) - int(px[ib][0]);
            const int dg = int(px[ia][1]) - int(px[ib][1]);
            const int db = int(px[ia][2]) - int(px[ib][2]);
            const int d = dr * dr + dg * dg + db * db;
            if (d > best_dist) { best_dist = d; best_i = ia; best_j = ib; }
        }
    }
    uint16_t c0 = pack_rgb565(px[best_i][0], px[best_i][1], px[best_i][2]);
    uint16_t c1 = pack_rgb565(px[best_j][0], px[best_j][1], px[best_j][2]);
    if (c0 < c1) std::swap(c0, c1);
    int pal[4][3];
    unpack_rgb565(c0, pal[0]);
    unpack_rgb565(c1, pal[1]);
    for (int ch = 0; ch < 3; ++ch) {
        pal[2][ch] = (2 * pal[0][ch] + pal[1][ch]) / 3;
        pal[3][ch] = (pal[0][ch] + 2 * pal[1][ch]) / 3;
    }
    uint32_t cbits = 0;
    if (c0 != c1) {
        for (int i = 0; i < 16; ++i) {
            int best = 0, best_d = 0x7fffffff;
            for (int k = 0; k < 4; ++k) {
                const int dr = int(px[i][0]) - pal[k][0];
                const int dg = int(px[i][1]) - pal[k][1];
                const int db = int(px[i][2]) - pal[k][2];
                const int d = dr * dr + dg * dg + db * db;
                if (d < best_d) { best_d = d; best = k; }
            }
            cbits |= static_cast<uint32_t>(best) << (2 * i);
        }
    }
    out[8]  = static_cast<uint8_t>(c0 & 0xFFu);
    out[9]  = static_cast<uint8_t>((c0 >> 8) & 0xFFu);
    out[10] = static_cast<uint8_t>(c1 & 0xFFu);
    out[11] = static_cast<uint8_t>((c1 >> 8) & 0xFFu);
    out[12] = static_cast<uint8_t>(cbits & 0xFFu);
    out[13] = static_cast<uint8_t>((cbits >> 8) & 0xFFu);
    out[14] = static_cast<uint8_t>((cbits >> 16) & 0xFFu);
    out[15] = static_cast<uint8_t>((cbits >> 24) & 0xFFu);
}

}  // namespace

bool encode_bc3_rgba(uint32_t w, uint32_t h, const uint8_t* rgba, std::vector<uint8_t>* out) {
    if (!rgba || !out || w == 0 || h == 0 || ((w | h) & 3u)) return false;
    const uint32_t bw = w / 4, bh = h / 4;
    out->resize(static_cast<size_t>(bw) * bh * 16);
    for (uint32_t by = 0; by < bh; ++by) {
        for (uint32_t bx = 0; bx < bw; ++bx) {
            const uint8_t* src = rgba + (static_cast<size_t>(by * 4) * w + bx * 4) * 4;
            encode_bc3_block(src, w, out->data() + (static_cast<size_t>(by) * bw + bx) * 16);
        }
    }
    return true;
}

bool texture_patch_rgba(uint32_t id, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* rgba) {
    if (!rgba || ((x | y | w | h) & 3u) || w == 0 || h == 0) return false;
    Ref<Texture> r = texture_by_id(id);
    if (!r) return false;
    const int fmt = r->fmt->nvn;
    std::vector<uint8_t> enc;
    if (fmt == NVN_FORMAT_BPTC_UNORM || fmt == NVN_FORMAT_BPTC_UNORM_SRGB) {
        enc.resize(static_cast<size_t>(w / 4) * (h / 4) * 16);
        a2b_options opt{};
        opt.quality = A2B_DEFAULT_QUALITY;
        opt.threads = 1;
        opt.allow_opaque_mode6 = 0;
        if (a2b_encode_bc7(w, h, rgba, &opt, enc.data(), enc.size(), nullptr) != A2B_OK) return false;
    } else if (fmt == NVN_FORMAT_RGBA_DXT5 || fmt == NVN_FORMAT_RGBA_DXT5_SRGB) {
        if (!encode_bc3_rgba(w, h, rgba, &enc)) return false;
    } else {
        return false;
    }
    return texture_write_blocks(id, layer, x, y, w, h, enc.data(), enc.size());
}

bool texture_read_blocks(uint32_t id, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, std::vector<uint8_t>* blocks) {
    Ref<Texture> r = texture_by_id(id);
    if (!r || !blocks) return false;
    const size_t unit = r->fmt->bytes, row = static_cast<size_t>(w / 4) * unit;
    blocks->clear();
    return with_level(r.get(), 0, x, y, w, h, false, [&](uint8_t* lin, size_t stride) {
        for (uint32_t by = 0; by < h / 4; ++by) {
            const uint8_t* src = lin + (y / 4 + by) * stride + static_cast<size_t>(x / 4) * unit;
            blocks->insert(blocks->end(), src, src + row);
        }
    }, layer);
}

bool texture_write_blocks(uint32_t id, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* blocks, size_t size) {
    Ref<Texture> r = texture_by_id(id);
    if (!r || !blocks) return false;
    const size_t unit = r->fmt->bytes, row = static_cast<size_t>(w / 4) * unit;
    if (size < row * (h / 4)) return false;
    const bool ok = with_level(r.get(), 0, x, y, w, h, true, [&](uint8_t* lin, size_t stride) {
        for (uint32_t by = 0; by < h / 4; ++by)
            std::memcpy(lin + (y / 4 + by) * stride + static_cast<size_t>(x / 4) * unit, blocks + by * row, row);
    }, layer);
    if (ok) mark_written(r.get());
    return ok;
}

bool texture_read_bc7_level(const void* guest, uint32_t level, std::vector<uint8_t>* blocks, uint32_t* width, uint32_t* height) {
    Texture* t = bc7_texture(guest);
    if (!t || !blocks) return false;
    const nvn::be::TexLayout tl = nvn::be::compute_texture_layout(t->b);
    if (!tl.valid || !tl.block_linear || level >= tl.layout.levels.size()) return false;
    const tegra::LevelLayout& lv = tl.layout.levels[level];
    const uint32_t lw = lv.width & ~3u, lh = lv.height & ~3u;
    if (!lw || !lh) return false;
    blocks->clear();
    const size_t row = static_cast<size_t>(lw / 4) * 16;
    const bool ok = with_level(t, level, 0, 0, lw, lh, false, [&](uint8_t* lin, size_t stride) {
        for (uint32_t by = 0; by < lh / 4; ++by) blocks->insert(blocks->end(), lin + by * stride, lin + by * stride + row);
    });
    if (width) *width = lw;
    if (height) *height = lh;
    return ok;
}

}  // namespace nxrt::gfx
