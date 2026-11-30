// SPDX-License-Identifier: GPL-3.0-or-later
// Round-trip tests for the BC3 (DXT5) encoder in nxrt/tex_patch.h (src/gfx/nvn/nvn_tex_patch.cpp):
// RGBA8 -> encode_bc3_rgba -> spec-conformant BC3 decode, verifying invalid-arg checks, flat colours,
// opposing two-colour edges, multi-block colour/alpha gradients, and transparent-border UI glyphs.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <nxrt/tex_patch.h>

#include "test_framework.h"
NXTEST_GROUP(gfx_nvn_tex_patch)

namespace {

void decode_rgb565(uint16_t c, uint8_t out[3]) {
    const int r5 = (c >> 11) & 31, g6 = (c >> 5) & 63, b5 = c & 31;
    out[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
    out[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
    out[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

// Reference BC3 (DXT5) decoder per Khronos Data Format / D3D10 specification.
void decode_bc3_block(const uint8_t blk[16], uint8_t* rgba, uint32_t stride_px) {
    const uint8_t a0 = blk[0], a1 = blk[1];
    uint8_t apal[8];
    apal[0] = a0;
    apal[1] = a1;
    if (a0 > a1) {
        for (int k = 1; k <= 6; ++k) apal[k + 1] = static_cast<uint8_t>(((7 - k) * a0 + k * a1) / 7);
    } else {
        for (int k = 1; k <= 4; ++k) apal[k + 1] = static_cast<uint8_t>(((5 - k) * a0 + k * a1) / 5);
        apal[6] = 0;
        apal[7] = 255;
    }
    uint64_t abits = 0;
    for (int b = 0; b < 6; ++b) abits |= static_cast<uint64_t>(blk[2 + b]) << (8 * b);

    const uint16_t c0 = static_cast<uint16_t>(blk[8] | (blk[9] << 8));
    const uint16_t c1 = static_cast<uint16_t>(blk[10] | (blk[11] << 8));
    uint8_t cpal[4][3];
    decode_rgb565(c0, cpal[0]);
    decode_rgb565(c1, cpal[1]);
    for (int ch = 0; ch < 3; ++ch) {
        cpal[2][ch] = static_cast<uint8_t>((2 * cpal[0][ch] + cpal[1][ch]) / 3);
        cpal[3][ch] = static_cast<uint8_t>((cpal[0][ch] + 2 * cpal[1][ch]) / 3);
    }
    const uint32_t cbits = static_cast<uint32_t>(blk[12]) | (static_cast<uint32_t>(blk[13]) << 8) |
                           (static_cast<uint32_t>(blk[14]) << 16) | (static_cast<uint32_t>(blk[15]) << 24);

    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint32_t i = y * 4 + x;
            const uint32_t ai = static_cast<uint32_t>((abits >> (3 * i)) & 7u);
            const uint32_t ci = (cbits >> (2 * i)) & 3u;
            uint8_t* dst = rgba + (static_cast<size_t>(y) * stride_px + x) * 4;
            dst[0] = cpal[ci][0];
            dst[1] = cpal[ci][1];
            dst[2] = cpal[ci][2];
            dst[3] = apal[ai];
        }
    }
}

std::vector<uint8_t> decode_bc3_rgba(uint32_t w, uint32_t h, const std::vector<uint8_t>& blocks) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4, 0);
    const uint32_t bw = w / 4, bh = h / 4;
    for (uint32_t by = 0; by < bh; ++by) {
        for (uint32_t bx = 0; bx < bw; ++bx) {
            const uint8_t* blk = blocks.data() + (static_cast<size_t>(by) * bw + bx) * 16;
            uint8_t* dst = out.data() + (static_cast<size_t>(by * 4) * w + bx * 4) * 4;
            decode_bc3_block(blk, dst, w);
        }
    }
    return out;
}

}  // namespace

NXTEST(bc3_rejects_invalid_args) {
    const std::vector<uint8_t> dummy(16 * 4, 255);
    std::vector<uint8_t> out;
    CHECK(!nxrt::gfx::encode_bc3_rgba(4, 4, nullptr, &out));
    CHECK(!nxrt::gfx::encode_bc3_rgba(4, 4, dummy.data(), nullptr));
    CHECK(!nxrt::gfx::encode_bc3_rgba(0, 4, dummy.data(), &out));
    CHECK(!nxrt::gfx::encode_bc3_rgba(4, 0, dummy.data(), &out));
    CHECK(!nxrt::gfx::encode_bc3_rgba(6, 4, dummy.data(), &out));
    CHECK(!nxrt::gfx::encode_bc3_rgba(4, 5, dummy.data(), &out));
}

NXTEST(bc3_roundtrip_flat_colors) {
    const uint8_t samples[][4] = {
        {0, 0, 0, 255},
        {255, 255, 255, 255},
        {230, 48, 64, 255},
        {42, 184, 240, 180},
        {127, 128, 129, 32},
    };
    for (const auto& c : samples) {
        std::vector<uint8_t> src(4 * 4 * 4);
        for (size_t i = 0; i < 16; ++i) {
            src[i * 4 + 0] = c[0];
            src[i * 4 + 1] = c[1];
            src[i * 4 + 2] = c[2];
            src[i * 4 + 3] = c[3];
        }
        std::vector<uint8_t> blocks;
        REQUIRE(nxrt::gfx::encode_bc3_rgba(4, 4, src.data(), &blocks));
        REQUIRE(blocks.size() == 16u);
        const std::vector<uint8_t> dec = decode_bc3_rgba(4, 4, blocks);
        for (size_t i = 0; i < 16; ++i) {
            // RGB565 quantization bound: <= 4 for R/B (5-bit), <= 2 for G (6-bit); exact alpha.
            CHECK(std::abs(int(dec[i * 4 + 0]) - int(c[0])) <= 4);
            CHECK(std::abs(int(dec[i * 4 + 1]) - int(c[1])) <= 2);
            CHECK(std::abs(int(dec[i * 4 + 2]) - int(c[2])) <= 4);
            CHECK_EQ(dec[i * 4 + 3], c[3]);
        }
    }
}

NXTEST(bc3_roundtrip_opposing_two_color_edges) {
    // Opposing hues within one 4x4 block (e.g. PS Circle red vs Cross blue, Triangle green vs Square magenta):
    // farthest-pair endpoint selection must recover both colours accurately rather than RGB bbox corners.
    const uint8_t pairs[][2][4] = {
        {{255, 0, 0, 255}, {0, 0, 255, 255}},
        {{0, 255, 0, 255}, {255, 0, 255, 255}},
        {{240, 96, 80, 255}, {64, 168, 248, 200}},
    };
    for (const auto& pair : pairs) {
        std::vector<uint8_t> src(4 * 4 * 4);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                const uint8_t* c = (x < 2) ? pair[0] : pair[1];
                uint8_t* dst = &src[(static_cast<size_t>(y) * 4 + x) * 4];
                dst[0] = c[0]; dst[1] = c[1]; dst[2] = c[2]; dst[3] = c[3];
            }
        }
        std::vector<uint8_t> blocks;
        REQUIRE(nxrt::gfx::encode_bc3_rgba(4, 4, src.data(), &blocks));
        const std::vector<uint8_t> dec = decode_bc3_rgba(4, 4, blocks);
        for (size_t i = 0; i < 16; ++i) {
            CHECK(std::abs(int(dec[i * 4 + 0]) - int(src[i * 4 + 0])) <= 4);
            CHECK(std::abs(int(dec[i * 4 + 1]) - int(src[i * 4 + 1])) <= 2);
            CHECK(std::abs(int(dec[i * 4 + 2]) - int(src[i * 4 + 2])) <= 4);
            CHECK_EQ(dec[i * 4 + 3], src[i * 4 + 3]);
        }
    }
}

NXTEST(bc3_roundtrip_gradients_and_alpha_ramp) {
    // 16x12 multi-block image: smooth 3D RGB gradient along X and independent alpha ramp along Y.
    constexpr uint32_t kW = 16, kH = 12;
    std::vector<uint8_t> src(static_cast<size_t>(kW) * kH * 4);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * kW + x) * 4];
            p[0] = static_cast<uint8_t>((x * 255) / (kW - 1));
            p[1] = static_cast<uint8_t>(24 + (x * 200) / (kW - 1));
            p[2] = static_cast<uint8_t>(255 - (x * 255) / (kW - 1));
            p[3] = static_cast<uint8_t>(16 + (y * 239) / (kH - 1));
        }
    }
    std::vector<uint8_t> blocks;
    REQUIRE(nxrt::gfx::encode_bc3_rgba(kW, kH, src.data(), &blocks));
    REQUIRE(blocks.size() == static_cast<size_t>((kW / 4) * (kH / 4)) * 16u);
    const std::vector<uint8_t> dec = decode_bc3_rgba(kW, kH, blocks);

    int max_rgb_err = 0, max_a_err = 0;
    double rgb_sq = 0.0, a_sq = 0.0;
    const size_t n = static_cast<size_t>(kW) * kH;
    for (size_t i = 0; i < n; ++i) {
        for (int ch = 0; ch < 3; ++ch) {
            const int d = std::abs(int(dec[i * 4 + ch]) - int(src[i * 4 + ch]));
            max_rgb_err = std::max(max_rgb_err, d);
            rgb_sq += double(d) * d;
        }
        const int da = std::abs(int(dec[i * 4 + 3]) - int(src[i * 4 + 3]));
        max_a_err = std::max(max_a_err, da);
        a_sq += double(da) * da;
    }
    const double rgb_rmse = std::sqrt(rgb_sq / double(n * 3));
    const double a_rmse = std::sqrt(a_sq / double(n));
    CHECK(max_rgb_err <= 12);
    CHECK(max_a_err <= 8);
    CHECK(rgb_rmse <= 5.0);
    CHECK(a_rmse <= 4.0);
}

NXTEST(bc3_roundtrip_transparent_border_and_empty_block) {
    // 8x4: left block is a bright anti-aliased glyph over transparent black; right block is fully transparent.
    constexpr uint32_t kW = 8, kH = 4;
    std::vector<uint8_t> src(static_cast<size_t>(kW) * kH * 4, 0);
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * kW + x) * 4];
            if (x >= 1 && x <= 2 && y >= 1 && y <= 2) {
                p[0] = 56; p[1] = 204; p[2] = 248; p[3] = 255;
            } else if ((x == 1 || x == 2) && (y == 0 || y == 3)) {
                p[0] = 56; p[1] = 204; p[2] = 248; p[3] = 112;
            } else {
                p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 0;
            }
        }
    }
    std::vector<uint8_t> blocks;
    REQUIRE(nxrt::gfx::encode_bc3_rgba(kW, kH, src.data(), &blocks));
    const std::vector<uint8_t> dec = decode_bc3_rgba(kW, kH, blocks);

    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const uint8_t* s = &src[(static_cast<size_t>(y) * kW + x) * 4];
            const uint8_t* d = &dec[(static_cast<size_t>(y) * kW + x) * 4];
            CHECK(std::abs(int(d[3]) - int(s[3])) <= 4);
            if (s[3] > 8) {
                // Transparent black neighbours must not contaminate the glyph's RGB endpoints.
                CHECK(std::abs(int(d[0]) - int(s[0])) <= 4);
                CHECK(std::abs(int(d[1]) - int(s[1])) <= 2);
                CHECK(std::abs(int(d[2]) - int(s[2])) <= 4);
            }
        }
    }
}
