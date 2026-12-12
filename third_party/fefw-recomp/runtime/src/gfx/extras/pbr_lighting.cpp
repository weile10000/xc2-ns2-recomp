// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 1 PBR & screen-space lighting pass: G-Buffer capture, depth linearization,
// half-res XeGTAO, half-res screen-space contact shadows, and bilateral composite.
#include "extras/pbr_lighting.h"
#include "live_snapshot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/extras.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"
#include "vk_gauges.h"

namespace nxrt::extras {
namespace {

constexpr const char* kTag = "pbr";

// The official XC2 toon gradient LUTs the game module hands over (nxrt::extras::pbr_set_toon_grad_tables): four
// 512x256 RGBA8 ramps stacked in one storage buffer, day/night and DLC day/night.
constexpr uint32_t kToonGradWidth = 512;
constexpr uint32_t kToonGradHeight = 256;
constexpr uint32_t kToonGradTableBytes = kToonGradWidth * kToonGradHeight * 4u;

#include "extras/pbr_shaders.inc"

// ---- 4x4 column-major matrix helpers ----------------------------------------------------------------------------------------------
struct M4 {
    double m[16] = {};
    double& at(int r, int c) { return m[c * 4 + r]; }
    double at(int r, int c) const { return m[c * 4 + r]; }
};

M4 mul(const M4& a, const M4& b) {
    M4 o;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a.at(r, k) * b.at(k, c);
            o.at(r, c) = s;
        }
    return o;
}

bool inverse(const M4& in, M4& out) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            a[r][c] = in.at(r, c);
            a[r][c + 4] = r == c ? 1.0 : 0.0;
        }
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-300) return false;
        if (p != c)
            for (int k = 0; k < 8; ++k) std::swap(a[p][k], a[c][k]);
        const double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f != 0.0)
                for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out.at(r, c) = a[r][c + 4];
    return true;
}

struct CameraInfo {
    bool valid = false;
    M4 view;
    double p00 = 1.35, p11 = 2.4;
    double p22 = 0.0, p23 = 0.0, p32 = -1.0, zsgn = -1.0;
    double jit_x = 0.0, jit_y = 0.0;
};

bool extract_camera(const M4& v, const M4& vp, CameraInfo& cam) {
    for (double x : v.m)
        if (!std::isfinite(x)) return false;
    for (double x : vp.m)
        if (!std::isfinite(x)) return false;
    if (std::fabs(v.at(3, 0)) > 1e-3 || std::fabs(v.at(3, 1)) > 1e-3 ||
        std::fabs(v.at(3, 2)) > 1e-3 || std::fabs(v.at(3, 3) - 1.0) > 1e-3) {
        return false;
    }
    for (int r = 0; r < 3; ++r) {
        double len = 0;
        for (int c = 0; c < 3; ++c) len += v.at(r, c) * v.at(r, c);
        if (std::fabs(len - 1.0) > 0.05) return false;
    }
    M4 vinv;
    if (!inverse(v, vinv)) return false;
    const M4 p = mul(vp, vinv);
    if (std::fabs(std::fabs(p.at(3, 2)) - 1.0) > 0.05 ||
        std::fabs(p.at(0, 0)) < 0.05 || std::fabs(p.at(1, 1)) < 0.05) {
        return false;
    }
    cam.valid = true;
    cam.view = v;
    cam.p00 = std::fabs(p.at(0, 0));
    cam.p11 = std::fabs(p.at(1, 1));
    cam.p32 = p.at(3, 2);
    cam.zsgn = cam.p32 > 0.0 ? 1.0 : -1.0;
    cam.p22 = p.at(2, 2);
    cam.p23 = p.at(2, 3);
    cam.jit_x = p.at(0, 2) / cam.p32;
    cam.jit_y = p.at(1, 2) / cam.p32;
    return true;
}

// ---- Push constant structs (all <= 112 bytes) --------------------------------------------------------------------------------------
struct DepthLinPush {
    float inv_size[4];
    float proj_zw[4];
    float zmap[4];
    float fallback_nf[4];
};
static_assert(sizeof(DepthLinPush) == 64);

struct PrepHalfPush {
    float dims[4];
    float params[4];
};
static_assert(sizeof(PrepHalfPush) == 32);

struct SkyProbePush {
    float dims[4];
    float proj_xy[4];
    float inv_v_row0[4];
    float inv_v_row1[4];
    float inv_v_row2[4];
    float params[4];
};
static_assert(sizeof(SkyProbePush) == 96);

struct SsgiPush {
    float dims[4];
    float proj_xy[4];
    float params0[4];
    float params1[4];
};
static_assert(sizeof(SsgiPush) == 64);

struct ContactShadowsPush {
    float dims[4];
    float proj_xy[4];
    float light_dir_vs[4];
    float v_row0[4];
    float v_row1[4];
    float v_row2[4];
    float params[4];
};
static_assert(sizeof(ContactShadowsPush) == 112);

struct SsrPush {
    float dims[4];
    float proj_xy[4];
    float params0[4];
    float params1[4];
};
static_assert(sizeof(SsrPush) == 64);

struct TemporalPush {
    float dims[4];
    float curr_proj_xy[4];
    float prev_proj_xy[4];
    float c2p_row0[4];
    float c2p_row1[4];
    float c2p_row2[4];
    float params[4];
};
static_assert(sizeof(TemporalPush) == 112);

struct ShadowFilterPush {
    float dims[4];
    float params[4];
};
static_assert(sizeof(ShadowFilterPush) == 32);

struct CsmCopyPush {
    float dims[4];
};
static_assert(sizeof(CsmCopyPush) == 16);

struct FroxelPush {
    float c2p_row0[4];
    float c2p_row1[4];
    float c2p_row2[4];
    float prev_proj_xy[4];
    float vol_params[4];
    float vol_misc[4];
    float grid_dims[4];
};
static_assert(sizeof(FroxelPush) == 112);

struct FroxelIntPush {
    float params[4];
    float params2[4];
};
static_assert(sizeof(FroxelIntPush) == 32);

struct CompUbo {
    float dims[4];
    float proj_xy[4];
    float inv_v_row0[4];
    float inv_v_row1[4];
    float inv_v_row2[4];
    float inv_v_trans[4];
    float manual_sun_ws[4];
    float engine_sun_dir[4];
    float engine_sun_col[4];
    float engine_amb_col[4];
    float engine_char_dir[4];
    float pt_pos_rad[8][4];
    float pt_col_int[8][4];
    float cfg0[4];
    float cfg1[4];
    float cfg2[4];
    float cfg3[4];
    float cfg4[4];
    float cfg5[4];
    float cfg6[4];
    float cfg7[4];
    float cfg8[4];
    float cfg9[4];
    float cfg10[4];
    float cfg11[4];
    float csm_m0[16];
    float csm_m1[16];
    float csm_m2[16];
    float csm_dist[4];
    float csm_bias[4];
    float toon_cfg[4];      // x: official toon ramp enabled, y: strength, z: DLC table, w: day-weight override (-1 = auto)
    float eye_cfg2[4];      // x: environment colour, y: iris refraction/limbal depth, z: lid + sclera warmth
    float late_depth[4];
    float eye_cfg3[4];      // x: sky reflection on top of the environment colour
};
static_assert(sizeof(CompUbo) == 912);

// ---- Vulkan resource management ----------------------------------------------------------------------------------------------------
struct TrackedTex {
    gfx::Image img;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    void destroy(gfx::Device& dev) {
        if (img) dev.destroy_image(img);
        img = gfx::Image{};
        layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
};

struct TargetEntry {
    uint32_t w = 0, h = 0;
    VkFormat col_fmt = VK_FORMAT_UNDEFINED;
    VkFormat etc_fmt = VK_FORMAT_UNDEFINED;
    VkFormat nom_fmt = VK_FORMAT_UNDEFINED;
    TrackedTex gbuf_col, gbuf_etc, gbuf_nom, gbuf_vel;
    bool gbuf_vel_valid = false;
    float depth_transform[4] = {};
    TrackedTex lin_depth, shadow_raw, shadow_raw_full, shadow_mask, shadow_mask_raw;
    bool shadow_mask_valid = false;
    TrackedTex csm_depth[3];
    bool csm_valid = false;
    uint32_t csm_res = 0;
    TrackedTex radiance_half, lin_depth_half[2];
    TrackedTex sky_probe[2];
    TrackedTex gi_raw, ssr_raw;
    TrackedTex gi_hist[2], ssr_hist[2];
    TrackedTex froxel_raw[2], froxel_acc;
    bool hist_valid = false;
    bool froxel_hist_valid = false;
    uint32_t hist_idx = 0;
    // Material flags histogram: gbuf_etc is copied into this host-visible buffer and read back a few frames later.
    gfx::Buffer etc_readback;
    uint32_t etc_readback_w = 0, etc_readback_h = 0;
    PendingReadback histogram;
    CameraInfo prev_cam;
    uint64_t last_used = 0;

    void destroy(gfx::Device& dev) {
        gbuf_col.destroy(dev);
        gbuf_etc.destroy(dev);
        gbuf_nom.destroy(dev);
        gbuf_vel.destroy(dev);
        gbuf_vel_valid = false;
        lin_depth.destroy(dev);
        shadow_raw.destroy(dev);
        shadow_raw_full.destroy(dev);
        shadow_mask.destroy(dev);
        shadow_mask_raw.destroy(dev);
        shadow_mask_valid = false;
        for (auto& ct : csm_depth) ct.destroy(dev);
        csm_valid = false;
        csm_res = 0;
        radiance_half.destroy(dev);
        lin_depth_half[0].destroy(dev);
        lin_depth_half[1].destroy(dev);
        sky_probe[0].destroy(dev);
        sky_probe[1].destroy(dev);
        gi_raw.destroy(dev);
        ssr_raw.destroy(dev);
        gi_hist[0].destroy(dev);
        gi_hist[1].destroy(dev);
        ssr_hist[0].destroy(dev);
        ssr_hist[1].destroy(dev);
        froxel_raw[0].destroy(dev);
        froxel_raw[1].destroy(dev);
        froxel_acc.destroy(dev);
        hist_valid = false;
        froxel_hist_valid = false;
        hist_idx = 0;
        if (etc_readback) {
            dev.destroy_buffer(etc_readback);
            etc_readback = gfx::Buffer{};
        }
        etc_readback_w = etc_readback_h = 0;
        histogram = {};
    }
};

struct OutEntry {
    uint32_t w = 0, h = 0;
    TrackedTex out_color;
    uint64_t last_used = 0;

    void destroy(gfx::Device& dev) {
        out_color.destroy(dev);
    }
};

struct PipeObj {
    VkDescriptorSetLayout sl = VK_NULL_HANDLE;
    VkPipelineLayout pl = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    static constexpr uint32_t kRing = 16;
    VkDescriptorSet sets[kRing] = {};
    uint32_t next = 0;
};

struct State {
    std::mutex cam_mu;
    CameraInfo direct_cam;
    CameraInfo ubo_cam;
    uint64_t frame_counter = 0;

    std::mutex light_mu;
    PbrLightSnapshot light_snap;

    std::mutex csm_mu;
    PbrCsmSnapshot csm_snap;

    std::mutex diag_mu;
    PbrDiagSnapshot diag;
    PbrLookDevLive last_cfg_written;
    PbrDebugLive last_dbg_written;
    bool has_written_cfg = false;
    std::chrono::steady_clock::time_point last_diag_write{};
    std::chrono::steady_clock::time_point last_flags_hist_req{};
    bool has_flags_hist_req = false;
    // 256x256 joint (flags byte, toon row) counts, render thread only; published as the 64 largest pairs.
    std::vector<uint32_t> etc_joint;

    gfx::Device* dev = nullptr;
    bool init_tried = false, init_ok = false;
    VkSampler nearest = VK_NULL_HANDLE;
    VkSampler linear = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    PipeObj p_lin, p_prep, p_sky, p_ssgi, p_cs, p_ssr, p_temp, p_shadow_filter, p_csm_copy, p_froxel_inject, p_froxel_integrate, p_comp;
    gfx::Buffer comp_ubos[PipeObj::kRing] = {};

    // Official toon gradient LUTs (game module -> extras.h): the upload waits for the tables, then happens once.
    std::mutex toon_grad_mu;
    ToonGradTables toon_grad_in;
    bool toon_grad_has = false;
    gfx::Buffer toon_grad_buf;
    bool toon_grad_uploaded = false;   // an upload was attempted (valid or refused)
    bool toon_grad_valid = false;      // the composite may sample the tables

    static constexpr size_t kMaxEntries = 4;
    std::vector<TargetEntry> entries;
    std::vector<OutEntry> out_entries;
    TargetEntry* last_captured = nullptr;
    uint32_t last_w = 0, last_h = 0;
};

State& st() {
    static State s;
    return s;
}

std::string diag_json_path() {
    const std::string save_dir = config_get_str("fs", "save_dir", "");
    if (!save_dir.empty()) {
        std::error_code ec;
        std::filesystem::path p(save_dir);
        std::filesystem::path parent = p.parent_path();
        if (!parent.empty() && std::filesystem::exists(parent, ec)) {
            return (parent / "pbr_diag.json").string();
        }
    }
    return "pbr_diag.json";
}

void maybe_write_diag_json(bool force = false) {
    State& s = st();
    const PbrLookDevLive cfg = pbr_lookdev_live();
    const PbrDebugLive dbg = pbr_debug_live();
    const auto now = std::chrono::steady_clock::now();

    PbrDiagSnapshot snap;
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        const bool cfg_changed = !s.has_written_cfg ||
                                 std::memcmp(&cfg, &s.last_cfg_written, sizeof cfg) != 0 ||
                                 std::memcmp(&dbg, &s.last_dbg_written, sizeof dbg) != 0;
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - s.last_diag_write).count();
        if (!force && !(cfg_changed && elapsed_ms >= 100) && elapsed_ms < 1000) return;
        s.last_diag_write = now;
        s.last_cfg_written = cfg;
        s.last_dbg_written = dbg;
        s.has_written_cfg = true;
        snap = s.diag;
    }

    static const std::string path = diag_json_path();
    const std::string tmp_path = path + ".tmp";
    FILE* f = std::fopen(tmp_path.c_str(), "w");
    if (!f) return;

    // The flags histogram is a few hundred numbers, so it is assembled as text instead of hundreds of format specifiers.
    auto hist_text = [](const uint32_t* v, int n) {
        std::string out;
        out.reserve(static_cast<size_t>(n) * 8u);
        for (int i = 0; i < n; ++i) {
            if (i) out += ',';
            out += std::to_string(v[i]);
        }
        return out;
    };
    const std::string etc_a_hist_text = hist_text(snap.etc_a_hist, 256);
    const std::string etc_b_hist_text = hist_text(snap.etc_b_hist, 256);
    std::string etc_top_text = "[";
    {
        // Twelve most frequent Etc.a values as [value, pixels] pairs: the first thing to read in the file.
        bool first = true;
        bool taken[256] = {};
        for (int k = 0; k < 12; ++k) {
            int best_v = -1;
            uint32_t best_c = 0;
            for (int v = 0; v < 256; ++v) {
                if (taken[v]) continue;
                if (snap.etc_a_hist[v] > best_c) {
                    best_c = snap.etc_a_hist[v];
                    best_v = v;
                }
            }
            if (best_v < 0 || best_c == 0) break;
            taken[best_v] = true;
            if (!first) etc_top_text += ',';
            first = false;
            etc_top_text += '[';
            etc_top_text += std::to_string(best_v);
            etc_top_text += ',';
            etc_top_text += std::to_string(best_c);
            etc_top_text += ']';
        }
        etc_top_text += ']';
    }
    std::string etc_pairs_text = "[";
    for (uint32_t i = 0; i < snap.etc_pair_count && i < 64u; ++i) {
        if (i) etc_pairs_text += ',';
        etc_pairs_text += '[';
        etc_pairs_text += std::to_string(snap.etc_pair_a[i]);
        etc_pairs_text += ',';
        etc_pairs_text += std::to_string(snap.etc_pair_b[i]);
        etc_pairs_text += ',';
        etc_pairs_text += std::to_string(snap.etc_pair_n[i]);
        etc_pairs_text += ']';
    }
    etc_pairs_text += ']';
    std::string etc_bbox_text = "[";
    for (uint32_t i = 0; i < snap.etc_bbox_count && i < 8u; ++i) {
        if (i) etc_bbox_text += ',';
        etc_bbox_text += '[';
        etc_bbox_text += std::to_string(snap.etc_bbox_a[i]);
        etc_bbox_text += ',';
        etc_bbox_text += std::to_string(snap.etc_bbox_x0[i]);
        etc_bbox_text += ',';
        etc_bbox_text += std::to_string(snap.etc_bbox_y0[i]);
        etc_bbox_text += ',';
        etc_bbox_text += std::to_string(snap.etc_bbox_x1[i]);
        etc_bbox_text += ',';
        etc_bbox_text += std::to_string(snap.etc_bbox_y1[i]);
        etc_bbox_text += ',';
        etc_bbox_text += std::to_string(snap.etc_bbox_n[i]);
        etc_bbox_text += ']';
    }
    etc_bbox_text += ']';

    std::fprintf(f,
        "{\n"
        "  \"settings\": {\n"
        "    \"enabled\": %s,\n"
        "    \"debug_view\": %d,\n"
        "    \"gtao_enable\": %s,\n"
        "    \"gtao_strength\": %.3f,\n"
        "    \"gtao_radius\": %.3f,\n"
        "    \"contact_shadows_enable\": %s,\n"
        "    \"contact_shadows_strength\": %.3f,\n"
        "    \"contact_shadows_length\": %.3f,\n"
        "    \"toon_protection\": %.3f,\n"
        "    \"split_x\": %.3f,\n"
        "    \"sun_azimuth\": %.3f,\n"
        "    \"sun_elevation\": %.3f,\n"
        "    \"ssgi_enable\": %s,\n"
        "    \"ssgi_strength\": %.3f,\n"
        "    \"ssgi_saturation\": %.3f,\n"
        "    \"temporal_denoise\": %s,\n"
        "    \"ssr_enable\": %s,\n"
        "    \"ssr_strength\": %.3f,\n"
        "    \"ssr_max_roughness\": %.3f,\n"
        "    \"auto_sun\": %s,\n"
        "    \"ibl_enable\": %s,\n"
        "    \"ibl_strength\": %.3f,\n"
        "    \"wetness\": %.3f,\n"
        "    \"skylight_enable\": %s,\n"
        "    \"skylight_strength\": %.3f,\n"
        "    \"shadow_contrast\": %.3f,\n"
        "    \"atmo_enable\": %s,\n"
        "    \"atmo_strength\": %.3f,\n"
        "    \"atmo_density\": %.3f,\n"
        "    \"atmo_sun_halo\": %.3f,\n"
        "    \"relink_mode\": %s,\n"
        "    \"toon_grad_enable\": %s,\n"
        "    \"toon_grad_strength\": %.3f,\n"
        "    \"toon_grad_dlc\": %s,\n"
        "    \"toon_grad_albedo\": %s,\n"
        "    \"toon_grad_day_override\": %.3f,\n"
        "    \"flags_hist\": %s\n"
        "  },\n"
        "  \"diag\": {\n"
        "    \"gbuf_seen_frames\": %llu,\n"
        "    \"gbuf_captured_frames\": %llu,\n"
        "    \"tonemap_hits\": %llu,\n"
        "    \"eval_frames\": %llu,\n"
        "    \"gbuf_size\": [%u, %u],\n"
        "    \"scene_size\": [%u, %u],\n"
        "    \"gbuf_formats\": [%d, %d, %d],\n"
        "    \"depth_mode\": %d,\n"
        "    \"cam_source\": %d,\n"
        "    \"cam_proj\": [%.4f, %.4f, %.4f, %.4f],\n"
        "    \"gbuf_draws\": %u,\n"
        "    \"gbuf_draws_after_cap\": %u,\n"
        "    \"gbuf_tex_ids\": [%u, %u, %u, %u],\n"
        "    \"scene_tex_id\": %u,\n"
        "    \"capture_trigger\": \"%s\",\n"
        "    \"tonemap_hash\": \"%s\",\n"
        "    \"last_skip\": \"%s\",\n"
        "    \"etc_hist_valid\": %s,\n"
        "    \"etc_hist_frames\": %u,\n"
        "    \"etc_hist_size\": [%u, %u],\n"
        "    \"etc_matid_hist\": [%u, %u, %u, %u],\n"
        "    \"etc_a7_hist\": [%u, %u, %u, %u, %u, %u, %u, %u],\n"
        "    \"etc_a_top\": %s,\n"
        "    \"etc_a_hist\": [%s],\n"
        "    \"etc_b_hist\": [%s],\n"
        "    \"etc_pairs\": %s,\n"
        "    \"etc_a_bbox\": %s\n"
        "  }\n"
        "}\n",
        cfg.enabled ? "true" : "false", dbg.debug_view,
        cfg.gtao_enable ? "true" : "false", cfg.gtao_strength, cfg.gtao_radius,
        cfg.contact_shadows_enable ? "true" : "false", cfg.contact_shadows_strength, cfg.contact_shadows_length,
        cfg.toon_protection, dbg.split_x, dbg.sun_azimuth, dbg.sun_elevation,
        cfg.ssgi_enable ? "true" : "false", cfg.ssgi_strength, cfg.ssgi_saturation,
        cfg.temporal_denoise ? "true" : "false",
        cfg.ssr_enable ? "true" : "false", cfg.ssr_strength, cfg.ssr_max_roughness,
        cfg.auto_sun ? "true" : "false",
        cfg.ibl_enable ? "true" : "false", cfg.ibl_strength, cfg.wetness,
        cfg.skylight_enable ? "true" : "false", cfg.skylight_strength, cfg.shadow_contrast,
        cfg.atmo_enable ? "true" : "false", cfg.atmo_strength, cfg.atmo_density, cfg.atmo_sun_halo,
        cfg.relink_mode ? "true" : "false",
        cfg.toon_grad_enable ? "true" : "false", cfg.toon_grad_strength,
        cfg.toon_grad_dlc ? "true" : "false", dbg.toon_grad_albedo ? "true" : "false",
        dbg.toon_grad_day_override, dbg.flags_hist ? "true" : "false",
        static_cast<unsigned long long>(snap.gbuf_seen_frames),
        static_cast<unsigned long long>(snap.gbuf_captured_frames),
        static_cast<unsigned long long>(snap.tonemap_hits),
        static_cast<unsigned long long>(snap.eval_frames),
        snap.gbuf_w, snap.gbuf_h, snap.scene_w, snap.scene_h,
        snap.gbuf_col_fmt, snap.gbuf_etc_fmt, snap.gbuf_nom_fmt,
        snap.depth_mode, snap.cam_source,
        snap.cam_p00, snap.cam_p11, snap.cam_p22, snap.cam_p23,
        snap.gbuf_draws, snap.gbuf_draws_after_cap,
        snap.gbuf_tex_ids[0], snap.gbuf_tex_ids[1], snap.gbuf_tex_ids[2], snap.gbuf_tex_ids[3],
        snap.scene_tex_id, snap.capture_trigger,
        snap.tonemap_hash, snap.last_skip,
        snap.etc_hist_valid ? "true" : "false",
        snap.etc_hist_frames,
        snap.etc_hist_w, snap.etc_hist_h,
        snap.etc_matid_hist[0], snap.etc_matid_hist[1], snap.etc_matid_hist[2], snap.etc_matid_hist[3],
        snap.etc_a7_hist[0], snap.etc_a7_hist[1], snap.etc_a7_hist[2], snap.etc_a7_hist[3],
        snap.etc_a7_hist[4], snap.etc_a7_hist[5], snap.etc_a7_hist[6], snap.etc_a7_hist[7],
        etc_top_text.c_str(), etc_a_hist_text.c_str(), etc_b_hist_text.c_str(), etc_pairs_text.c_str(),
        etc_bbox_text.c_str());
    std::fclose(f);
    std::error_code ec;
    std::filesystem::rename(tmp_path, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(tmp_path, path, ec);
    }
}

void copy_str(char* dst, size_t n, const char* src) {
    if (!dst || n == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    std::snprintf(dst, n, "%s", src);
}

void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                 VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                 VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_l;
    b.newLayout = new_l;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &di);
}

void transition_tex(VkCommandBuffer cb, TrackedTex& t, VkImageLayout target,
                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    const bool dst_writes = (dst_access & (VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT)) != 0;
    if (t.layout == target && src_access == 0 && !dst_writes) return;
    img_barrier(cb, t.img.image, t.layout, target, src_stage, src_access, dst_stage, dst_access);
    t.layout = target;
}

bool make_pipe_obj(gfx::Device& dev, VkDescriptorPool pool, uint32_t num_samplers, uint32_t num_storage,
                   uint32_t num_ubos, uint32_t push_bytes, const uint32_t* code, size_t code_bytes, PipeObj& o,
                   uint32_t num_ssbos = 0) {
    VkDevice d = dev.device();
    const uint32_t total_binds = num_samplers + num_storage + num_ubos + num_ssbos;
    std::vector<VkDescriptorSetLayoutBinding> binds(total_binds);
    for (uint32_t i = 0; i < total_binds; ++i) {
        binds[i].binding = i;
        binds[i].descriptorType = (i < num_samplers)
            ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
            : (i < num_samplers + num_storage) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
            : (i < num_samplers + num_storage + num_ubos) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                          : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        binds[i].descriptorCount = 1;
        binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo sli = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sli.bindingCount = static_cast<uint32_t>(binds.size());
    sli.pBindings = binds.data();
    if (vkCreateDescriptorSetLayout(d, &sli, nullptr, &o.sl) != VK_SUCCESS) return false;
    vk_gauge_descriptor_set_layouts().add(1);

    VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes};
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &o.sl;
    pli.pushConstantRangeCount = push_bytes > 0 ? 1u : 0u;
    pli.pPushConstantRanges = push_bytes > 0 ? &pcr : nullptr;
    if (vkCreatePipelineLayout(d, &pli, nullptr, &o.pl) != VK_SUCCESS) return false;
    vk_gauge_pipeline_layouts().add(1);

    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = code_bytes;
    mi.pCode = code;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(d, &mi, nullptr, &mod) != VK_SUCCESS) return false;

    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
    ci.layout = o.pl;
    const VkResult res = vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &o.pipe);
    vkDestroyShaderModule(d, mod, nullptr);
    if (res != VK_SUCCESS) return false;
    vk_gauge_pipelines().add(1);

    VkDescriptorSetLayout ls[PipeObj::kRing];
    for (auto& x : ls) x = o.sl;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = PipeObj::kRing;
    ai.pSetLayouts = ls;
    if (vkAllocateDescriptorSets(d, &ai, o.sets) != VK_SUCCESS) return false;
    vk_gauge_descriptor_sets().add(PipeObj::kRing);
    return true;
}

void destroy_pipe_obj(VkDevice d, PipeObj& o) {
    if (o.pipe) { vkDestroyPipeline(d, o.pipe, nullptr); vk_gauge_pipelines().sub(1); o.pipe = VK_NULL_HANDLE; }
    if (o.pl) { vkDestroyPipelineLayout(d, o.pl, nullptr); vk_gauge_pipeline_layouts().sub(1); o.pl = VK_NULL_HANDLE; }
    if (o.sl) { vkDestroyDescriptorSetLayout(d, o.sl, nullptr); vk_gauge_descriptor_set_layouts().sub(1); o.sl = VK_NULL_HANDLE; }
    std::memset(o.sets, 0, sizeof o.sets);
    o.next = 0;
}

// Copies the tables the game module loaded into the GPU buffer. It runs on the render thread at most once (refused or
// not); the buffer exists from ensure_init, so the composite's descriptor is valid even before the tables arrive.
void upload_toon_grad_if_ready(gfx::Device& dev) {
    State& s = st();
    if (s.toon_grad_uploaded) return;
    ToonGradTables tables;
    {
        std::lock_guard<std::mutex> lk(s.toon_grad_mu);
        if (!s.toon_grad_has) return;
        tables = s.toon_grad_in;
    }
    s.toon_grad_uploaded = true;
    const size_t want = kToonGradTableBytes;
    if (tables.width != kToonGradWidth || tables.height != kToonGradHeight || tables.day.size() != want ||
        tables.night.size() != want || tables.dlc_day.size() != want || tables.dlc_night.size() != want) {
        NXLOG_E(kTag, "toon gradient tables have an unexpected shape (%ux%u, %zu/%zu/%zu/%zu B); ramp sampling stays off",
                tables.width, tables.height, tables.day.size(), tables.night.size(), tables.dlc_day.size(),
                tables.dlc_night.size());
        return;
    }
    if (!s.toon_grad_buf.mapped) return;
    auto* dst = static_cast<uint8_t*>(s.toon_grad_buf.mapped);
    std::memcpy(dst, tables.day.data(), want);
    std::memcpy(dst + want, tables.night.data(), want);
    std::memcpy(dst + 2 * want, tables.dlc_day.data(), want);
    std::memcpy(dst + 3 * want, tables.dlc_night.data(), want);
    dev.flush_buffer(s.toon_grad_buf);
    s.toon_grad_valid = true;
    NXLOG_I(kTag, "toon gradient tables uploaded to the composite (day/night/dlc, %u B each)", kToonGradTableBytes);
}

bool ensure_init(gfx::Device* dev) {
    State& s = st();
    if (!dev) return false;
    if (s.dev == dev && s.init_tried) return s.init_ok;
    if (s.dev && s.dev != dev) pbr_shutdown();

    s.dev = dev;
    s.init_tried = true;
    s.init_ok = false;
    VkDevice d = dev->device();

    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    if (vkCreateSampler(d, &sci, nullptr, &s.nearest) != VK_SUCCESS) { pbr_shutdown(); return false; }
    vk_gauge_samplers().add(1);

    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    if (vkCreateSampler(d, &sci, nullptr, &s.linear) != VK_SUCCESS) { pbr_shutdown(); return false; }
    vk_gauge_samplers().add(1);

    const VkDescriptorPoolSize ps[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1600},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 384},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 96},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
    };
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = PipeObj::kRing * 12;
    dpi.poolSizeCount = 4;
    dpi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(d, &dpi, nullptr, &s.pool) != VK_SUCCESS) { pbr_shutdown(); return false; }
    vk_gauge_descriptor_pools().add(1);

    if (!make_pipe_obj(*dev, s.pool, 1, 1, 0, sizeof(DepthLinPush), kPbrDepthLinearizeCs, sizeof(kPbrDepthLinearizeCs), s.p_lin) ||
        !make_pipe_obj(*dev, s.pool, 2, 2, 0, sizeof(PrepHalfPush), kPbrPrepHalfCs, sizeof(kPbrPrepHalfCs), s.p_prep) ||
        !make_pipe_obj(*dev, s.pool, 3, 1, 0, sizeof(SkyProbePush), kPbrSkyProbeCs, sizeof(kPbrSkyProbeCs), s.p_sky) ||
        !make_pipe_obj(*dev, s.pool, 4, 1, 0, sizeof(SsgiPush), kPbrSsgiCs, sizeof(kPbrSsgiCs), s.p_ssgi) ||
        !make_pipe_obj(*dev, s.pool, 4, 1, 1, sizeof(ContactShadowsPush), kPbrContactShadowsCs, sizeof(kPbrContactShadowsCs), s.p_cs) ||
        !make_pipe_obj(*dev, s.pool, 4, 1, 0, sizeof(SsrPush), kPbrSsrCs, sizeof(kPbrSsrCs), s.p_ssr) ||
        !make_pipe_obj(*dev, s.pool, 7, 2, 0, sizeof(TemporalPush), kPbrTemporalDenoiseCs, sizeof(kPbrTemporalDenoiseCs), s.p_temp) ||
        !make_pipe_obj(*dev, s.pool, 3, 1, 0, sizeof(ShadowFilterPush), kPbrShadowFilterCs, sizeof(kPbrShadowFilterCs), s.p_shadow_filter) ||
        !make_pipe_obj(*dev, s.pool, 1, 1, 0, sizeof(CsmCopyPush), kPbrCsmCopyCs, sizeof(kPbrCsmCopyCs), s.p_csm_copy) ||
        !make_pipe_obj(*dev, s.pool, 5, 1, 1, sizeof(FroxelPush), kPbrFroxelInjectCs, sizeof(kPbrFroxelInjectCs), s.p_froxel_inject) ||
        !make_pipe_obj(*dev, s.pool, 1, 1, 0, sizeof(FroxelIntPush), kPbrFroxelIntegrateCs, sizeof(kPbrFroxelIntegrateCs), s.p_froxel_integrate) ||
        !make_pipe_obj(*dev, s.pool, 15, 1, 1, 0, kPbrCompositeCs, sizeof(kPbrCompositeCs), s.p_comp, 1)) {
        NXLOG_E(kTag, "pipeline creation failed");
        pbr_shutdown();
        return false;
    }

    for (uint32_t i = 0; i < PipeObj::kRing; ++i) {
        if (dev->create_buffer(sizeof(CompUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, gfx::MemoryUse::Upload, &s.comp_ubos[i], "pbr_comp_ubo") != VK_SUCCESS) {
            NXLOG_E(kTag, "failed to create composite UBO");
            pbr_shutdown();
            return false;
        }
    }

    if (dev->create_buffer(static_cast<VkDeviceSize>(kToonGradTableBytes) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           gfx::MemoryUse::Upload, &s.toon_grad_buf, "pbr_toon_grad") != VK_SUCCESS) {
        NXLOG_E(kTag, "failed to create the toon gradient buffer");
        pbr_shutdown();
        return false;
    }
    if (s.toon_grad_buf.mapped) {
        std::memset(s.toon_grad_buf.mapped, 0, static_cast<size_t>(s.toon_grad_buf.size));
    }
    dev->flush_buffer(s.toon_grad_buf);

    s.init_ok = true;
    NXLOG_I(kTag, "Phase 2B PBR & screen-space lighting pipelines ready (SkyProbe + IBL + Atmo + SSGI + SSR + Temporal)");
    return true;
}

TargetEntry* get_or_create_entry(gfx::Device& dev, uint32_t w, uint32_t h,
                                 VkFormat col_fmt, VkFormat etc_fmt, VkFormat nom_fmt) {
    State& s = st();
    ++s.frame_counter;
    for (auto& e : s.entries) {
        if (e.w == w && e.h == h && e.col_fmt == col_fmt && e.etc_fmt == etc_fmt && e.nom_fmt == nom_fmt) {
            e.last_used = s.frame_counter;
            return &e;
        }
    }
    if (s.entries.size() >= State::kMaxEntries) {
        dev.wait_idle();
        auto oldest = std::min_element(s.entries.begin(), s.entries.end(),
                                       [](const TargetEntry& a, const TargetEntry& b) { return a.last_used < b.last_used; });
        if (s.last_captured == &(*oldest)) s.last_captured = nullptr;
        oldest->destroy(dev);
        s.entries.erase(oldest);
    }

    TargetEntry e;
    e.w = w;
    e.h = h;
    e.col_fmt = col_fmt;
    e.etc_fmt = etc_fmt;
    e.nom_fmt = nom_fmt;
    e.last_used = s.frame_counter;

    auto mk = [&](TrackedTex& dst, uint32_t tw, uint32_t th, VkFormat fmt, VkImageUsageFlags usage, const char* name) {
        gfx::ImageDesc d;
        d.format = fmt;
        d.width = tw;
        d.height = th;
        d.usage = usage;
        d.name = name;
        return dev.create_image(d, &dst.img) == VK_SUCCESS;
    };

    auto mk3d = [&](TrackedTex& dst, uint32_t tw, uint32_t th, uint32_t td, VkFormat fmt, VkImageUsageFlags usage, const char* name) {
        gfx::ImageDesc d;
        d.type = VK_IMAGE_TYPE_3D;
        d.format = fmt;
        d.width = tw;
        d.height = th;
        d.depth = td;
        d.usage = usage;
        d.name = name;
        return dev.create_image(d, &dst.img) == VK_SUCCESS;
    };

    const uint32_t hw = std::max(1u, (w + 1u) / 2u);
    const uint32_t hh = std::max(1u, (h + 1u) / 2u);
    const VkImageUsageFlags half_rw = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!mk(e.gbuf_col, w, h, col_fmt, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, "pbr_gbuf_col") ||
        !mk(e.gbuf_etc, w, h, etc_fmt,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            "pbr_gbuf_etc") ||
        !mk(e.gbuf_nom, w, h, nom_fmt, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, "pbr_gbuf_nom") ||
        !mk(e.gbuf_vel, w, h, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, "pbr_gbuf_vel") ||
        !mk(e.lin_depth, w, h, VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, "pbr_lin_depth") ||
        !mk(e.shadow_raw, hw, hh, VK_FORMAT_R16_SFLOAT, half_rw, "pbr_shadow_raw") ||
        !mk(e.shadow_raw_full, w, h, VK_FORMAT_R16_SFLOAT, half_rw, "pbr_shadow_raw_full") ||
        !mk(e.shadow_mask, w, h, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            "pbr_shadow_mask") ||
        !mk(e.shadow_mask_raw, w, h, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            "pbr_shadow_mask_raw") ||
        !mk(e.radiance_half, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_radiance_half") ||
        !mk(e.lin_depth_half[0], hw, hh, VK_FORMAT_R32_SFLOAT, half_rw, "pbr_lin_depth_half0") ||
        !mk(e.lin_depth_half[1], hw, hh, VK_FORMAT_R32_SFLOAT, half_rw, "pbr_lin_depth_half1") ||
        !mk(e.sky_probe[0], 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, half_rw, "pbr_sky_probe0") ||
        !mk(e.sky_probe[1], 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, half_rw, "pbr_sky_probe1") ||
        !mk(e.gi_raw, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_gi_raw") ||
        !mk(e.ssr_raw, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_ssr_raw") ||
        !mk(e.gi_hist[0], hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_gi_hist0") ||
        !mk(e.gi_hist[1], hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_gi_hist1") ||
        !mk(e.ssr_hist[0], hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_ssr_hist0") ||
        !mk(e.ssr_hist[1], hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_ssr_hist1") ||
        !mk(e.csm_depth[0], 1024, 1024, VK_FORMAT_R32_SFLOAT, half_rw, "pbr_csm_depth0") ||
        !mk(e.csm_depth[1], 1024, 1024, VK_FORMAT_R32_SFLOAT, half_rw, "pbr_csm_depth1") ||
        !mk(e.csm_depth[2], 1024, 1024, VK_FORMAT_R32_SFLOAT, half_rw, "pbr_csm_depth2") ||
        !mk3d(e.froxel_raw[0], 160, 90, 64, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_froxel_raw0") ||
        !mk3d(e.froxel_raw[1], 160, 90, 64, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_froxel_raw1") ||
        !mk3d(e.froxel_acc, 160, 90, 64, VK_FORMAT_R16G16B16A16_SFLOAT, half_rw, "pbr_froxel_acc")) {
        e.destroy(dev);
        NXLOG_E(kTag, "failed to create PBR G-buffer / Phase 2 targets (%ux%u)", w, h);
        return nullptr;
    }
    e.csm_res = 1024;

    s.entries.push_back(std::move(e));
    return &s.entries.back();
}

OutEntry* get_or_create_out_entry(gfx::Device& dev, uint32_t w, uint32_t h) {
    State& s = st();
    for (auto& o : s.out_entries) {
        if (o.w == w && o.h == h) {
            o.last_used = s.frame_counter;
            return &o;
        }
    }
    if (s.out_entries.size() >= State::kMaxEntries) {
        dev.wait_idle();
        auto oldest = std::min_element(s.out_entries.begin(), s.out_entries.end(),
                                       [](const OutEntry& a, const OutEntry& b) { return a.last_used < b.last_used; });
        oldest->destroy(dev);
        s.out_entries.erase(oldest);
    }

    OutEntry o;
    o.w = w;
    o.h = h;
    o.last_used = s.frame_counter;
    gfx::ImageDesc d;
    d.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    d.width = w;
    d.height = h;
    d.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    d.name = "pbr_out_color";
    if (dev.create_image(d, &o.out_color.img) != VK_SUCCESS) {
        NXLOG_E(kTag, "failed to create PBR output target (%ux%u)", w, h);
        return nullptr;
    }
    s.out_entries.push_back(std::move(o));
    return &s.out_entries.back();
}

void write_desc_compute(VkDevice d, VkDescriptorSet set,
                        const std::vector<std::pair<VkSampler, std::pair<VkImageView, VkImageLayout>>>& samplers,
                        const std::vector<VkImageView>& storage_views,
                        VkBuffer ubo = VK_NULL_HANDLE, VkDeviceSize ubo_size = 0,
                        VkBuffer ssbo = VK_NULL_HANDLE, VkDeviceSize ssbo_size = 0) {
    const size_t total = samplers.size() + storage_views.size();
    const size_t buffers = (ubo ? 1u : 0u) + (ssbo ? 1u : 0u);
    std::vector<VkDescriptorImageInfo> infos(total);
    std::vector<VkWriteDescriptorSet> writes(total + buffers);
    for (size_t i = 0; i < samplers.size(); ++i) {
        infos[i] = {samplers[i].first, samplers[i].second.first, samplers[i].second.second};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = static_cast<uint32_t>(i);
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &infos[i];
    }
    for (size_t j = 0; j < storage_views.size(); ++j) {
        const size_t idx = samplers.size() + j;
        infos[idx] = {VK_NULL_HANDLE, storage_views[j], VK_IMAGE_LAYOUT_GENERAL};
        writes[idx] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[idx].dstSet = set;
        writes[idx].dstBinding = static_cast<uint32_t>(idx);
        writes[idx].descriptorCount = 1;
        writes[idx].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[idx].pImageInfo = &infos[idx];
    }
    VkDescriptorBufferInfo buf_info = {ubo, 0, ubo_size};
    VkDescriptorBufferInfo ssbo_info = {ssbo, 0, ssbo_size};
    uint32_t next_binding = static_cast<uint32_t>(total);
    if (ubo != VK_NULL_HANDLE) {
        VkWriteDescriptorSet& w = writes[next_binding];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = next_binding++;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w.pBufferInfo = &buf_info;
    }
    if (ssbo != VK_NULL_HANDLE) {
        VkWriteDescriptorSet& w = writes[next_binding];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = next_binding;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &ssbo_info;
    }

    vkUpdateDescriptorSets(d, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void clear_tex_ro(VkCommandBuffer cb, TrackedTex& t, float r, float g, float b, float a) {
    transition_tex(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkClearColorValue cv = {{r, g, b, a}};
    VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, t.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rng);
    transition_tex(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

CameraInfo active_camera(int* out_src = nullptr) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.cam_mu);
    if (s.direct_cam.valid) { if (out_src) *out_src = 2; return s.direct_cam; }
    if (s.ubo_cam.valid) { if (out_src) *out_src = 1; return s.ubo_cam; }
    if (out_src) *out_src = 0;
    return CameraInfo{};
}

}  // namespace

bool pbr_lighting_wanted() {
    return pbr_lighting_enabled();
}

void pbr_set_toon_grad_tables(const ToonGradTables& tables) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.toon_grad_mu);
    s.toon_grad_in = tables;
    s.toon_grad_has = true;
    s.toon_grad_uploaded = false;
    s.toon_grad_valid = false;
}

bool pbr_toon_grad_available() {
    return st().toon_grad_valid;
}

PbrDiagSnapshot pbr_diag_snapshot() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.diag_mu);
    return s.diag;
}

void pbr_note_diag_gbuf_seen() {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        ++s.diag.gbuf_seen_frames;
    }
    maybe_write_diag_json();
}

void pbr_note_diag_gbuf_meta(uint32_t draws, uint32_t draws_after, uint32_t col_id, uint32_t etc_id, uint32_t nom_id, uint32_t dep_id, const char* trigger) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        s.diag.gbuf_draws = draws;
        s.diag.gbuf_draws_after_cap = draws_after;
        s.diag.gbuf_tex_ids[0] = col_id;
        s.diag.gbuf_tex_ids[1] = etc_id;
        s.diag.gbuf_tex_ids[2] = nom_id;
        s.diag.gbuf_tex_ids[3] = dep_id;
        if (trigger && trigger[0]) copy_str(s.diag.capture_trigger, sizeof s.diag.capture_trigger, trigger);
    }
    maybe_write_diag_json();
}

void pbr_note_diag_scene_tex(uint32_t scene_id) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        s.diag.scene_tex_id = scene_id;
    }
}

void pbr_note_diag_tonemap(const char* hash) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        ++s.diag.tonemap_hits;
        copy_str(s.diag.tonemap_hash, sizeof s.diag.tonemap_hash, hash);
    }
    maybe_write_diag_json();
}

void pbr_note_diag_skip(const char* reason) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        copy_str(s.diag.last_skip, sizeof s.diag.last_skip, reason);
    }
    maybe_write_diag_json();
}

void pbr_note_gbuffer_camera(const uint32_t* words, size_t n_words) {
    if (!words || n_words < 68) return;
    float f[68];
    std::memcpy(f, words, sizeof f);
    M4 vp, v;
    for (int i = 0; i < 16; ++i) {
        vp.m[i] = f[i];
        v.m[i] = f[52 + i];
    }
    CameraInfo cam;
    if (!extract_camera(v, vp, cam)) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.cam_mu);
    s.ubo_cam = cam;
}

void pbr_set_camera_matrices(const float view[16], const float vp[16]) {
    if (!view || !vp) return;
    M4 v, mvp;
    for (int i = 0; i < 16; ++i) {
        v.m[i] = view[i];
        mvp.m[i] = vp[i];
    }
    CameraInfo cam;
    if (!extract_camera(v, mvp, cam)) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.cam_mu);
    s.direct_cam = cam;
}

void pbr_set_light_snapshot(const PbrLightSnapshot& snap) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.light_mu);
    s.light_snap = snap;
}

PbrLightSnapshot pbr_light_snapshot() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.light_mu);
    return s.light_snap;
}

void pbr_set_csm_snapshot(const PbrCsmSnapshot& snap) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.csm_mu);
    s.csm_snap = snap;
}

PbrCsmSnapshot pbr_csm_snapshot() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.csm_mu);
    return s.csm_snap;
}

bool pbr_capture_gbuffer(void* gfx_device, VkCommandBuffer cb,
                         VkImage col, VkFormat col_fmt,
                         VkImage etc, VkFormat etc_fmt,
                         VkImage nom, VkFormat nom_fmt,
                         VkImageView depth_view, VkImageLayout depth_layout,
                         VkExtent2D extent, int depth_mode,
                         VkImage vel, VkFormat vel_fmt) {
    st().last_captured = nullptr;
    auto* dev = static_cast<gfx::Device*>(gfx_device);
    if (!ensure_init(dev) || !cb || !col || !etc || !nom || !depth_view || extent.width < 16 || extent.height < 16) {
        pbr_note_diag_skip("capture_bad_args");
        return false;
    }

    TargetEntry* e = get_or_create_entry(*dev, extent.width, extent.height, col_fmt, etc_fmt, nom_fmt);
    if (!e) {
        pbr_note_diag_skip("capture_alloc_fail");
        return false;
    }

    State& s = st();
    s.last_w = extent.width;
    s.last_h = extent.height;

    transition_tex(cb, e->gbuf_col, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    transition_tex(cb, e->gbuf_etc, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    transition_tex(cb, e->gbuf_nom, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkImageCopy region = {};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(cb, col, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e->gbuf_col.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    vkCmdCopyImage(cb, etc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e->gbuf_etc.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    vkCmdCopyImage(cb, nom, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e->gbuf_nom.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    transition_tex(cb, e->gbuf_col, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    transition_tex(cb, e->gbuf_etc, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    transition_tex(cb, e->gbuf_nom, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    if (vel && vel_fmt == VK_FORMAT_R16G16_SFLOAT) {
        transition_tex(cb, e->gbuf_vel, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdCopyImage(cb, vel, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e->gbuf_vel.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        transition_tex(cb, e->gbuf_vel, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        e->gbuf_vel_valid = true;
    } else {
        e->gbuf_vel_valid = false;
        if (e->gbuf_vel.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->gbuf_vel, 0.0f, 0.0f, 0.0f, 0.0f);
        }
    }

    transition_tex(cb, e->lin_depth, VK_IMAGE_LAYOUT_GENERAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    int cam_src = 0;
    const CameraInfo cam = active_camera(&cam_src);
    const bool rev_z = (depth_mode & 1) != 0;
    const bool neg1 = (depth_mode & 2) != 0;
    DepthLinPush pc = {};
    pc.inv_size[0] = 1.0f / static_cast<float>(extent.width);
    pc.inv_size[1] = 1.0f / static_cast<float>(extent.height);
    pc.inv_size[2] = static_cast<float>(extent.width);
    pc.inv_size[3] = static_cast<float>(extent.height);
    pc.proj_zw[0] = static_cast<float>(cam.p22);
    pc.proj_zw[1] = static_cast<float>(cam.p23);
    pc.proj_zw[2] = static_cast<float>(cam.p32);
    pc.proj_zw[3] = static_cast<float>(cam.zsgn);
    pc.zmap[0] = neg1 ? 2.0f : 1.0f;
    pc.zmap[1] = neg1 ? -1.0f : 0.0f;
    pc.zmap[2] = (cam.valid && std::fabs(cam.p23) > 1e-6) ? 1.0f : 0.0f;
    pc.zmap[3] = rev_z ? 1.0f : 0.0f;
    // Keep the exact projection used for this opaque capture.
    e->depth_transform[0] = pc.zmap[2] > 0.5f ? pc.proj_zw[3] * pc.proj_zw[1] : 0.0f;
    e->depth_transform[1] = pc.zmap[0] * pc.proj_zw[2];
    e->depth_transform[2] = pc.zmap[1] * pc.proj_zw[2] - pc.proj_zw[0];
    pc.fallback_nf[0] = 0.1f;
    pc.fallback_nf[1] = 5000.0f;

    VkDescriptorSet set = s.p_lin.sets[s.p_lin.next];
    s.p_lin.next = (s.p_lin.next + 1) % PipeObj::kRing;
    write_desc_compute(dev->device(), set, {{s.nearest, {depth_view, depth_layout}}}, {e->lin_depth.img.view});

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_lin.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_lin.pl, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cb, s.p_lin.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (extent.width + 7) / 8, (extent.height + 7) / 8, 1);

    transition_tex(cb, e->lin_depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        ++s.diag.gbuf_captured_frames;
        s.diag.gbuf_w = extent.width;
        s.diag.gbuf_h = extent.height;
        s.diag.gbuf_col_fmt = static_cast<int>(col_fmt);
        s.diag.gbuf_etc_fmt = static_cast<int>(etc_fmt);
        s.diag.gbuf_nom_fmt = static_cast<int>(nom_fmt);
        s.diag.depth_mode = depth_mode;
        s.diag.cam_source = cam_src;
        s.diag.cam_p00 = static_cast<float>(cam.p00);
        s.diag.cam_p11 = static_cast<float>(cam.p11);
        s.diag.cam_p22 = static_cast<float>(cam.p22);
        s.diag.cam_p23 = static_cast<float>(cam.p23);
    }
    s.last_captured = e;
    maybe_write_diag_json();
    return true;
}

bool pbr_capture_shadow_mask(void* gfx_device, VkCommandBuffer cb,
                             VkImage src_image, VkFormat src_format,
                             VkExtent2D extent) {
    auto* dev = static_cast<gfx::Device*>(gfx_device);
    State& s = st();
    TargetEntry* e = s.last_captured;
    if (!ensure_init(dev) || !cb || !src_image || !e || extent.width < 16 || extent.height < 16) {
        return false;
    }

    auto copy_or_blit_in = [&](TrackedTex& dst) {
        transition_tex(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        if (extent.width == e->w && extent.height == e->h && src_format == VK_FORMAT_R8G8B8A8_UNORM) {
            VkImageCopy region = {};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.extent = {e->w, e->h, 1};
            vkCmdCopyImage(cb, src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           dst.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        } else {
            VkImageBlit blit = {};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.dstOffsets[1] = {static_cast<int32_t>(e->w), static_cast<int32_t>(e->h), 1};
            vkCmdBlitImage(cb, src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           dst.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_LINEAR);
        }
    };

    const WorldOverrideLive wcfg = world_override_live();
    const bool do_filter = wcfg.shadow_soft_filter && wcfg.shadow_soft_radius > 0.05f &&
                           s.p_shadow_filter.pipe != VK_NULL_HANDLE;
    if (!do_filter) {
        copy_or_blit_in(e->shadow_mask);
        transition_tex(cb, e->shadow_mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        e->shadow_mask_valid = true;
        return false;
    }

    copy_or_blit_in(e->shadow_mask_raw);
    transition_tex(cb, e->shadow_mask_raw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    transition_tex(cb, e->shadow_mask, VK_IMAGE_LAYOUT_GENERAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    const uint32_t slot = s.p_shadow_filter.next;
    s.p_shadow_filter.next = (s.p_shadow_filter.next + 1) % PipeObj::kRing;
    VkDescriptorSet sf_set = s.p_shadow_filter.sets[slot];
    write_desc_compute(dev->device(), sf_set, {
        {s.linear, {e->shadow_mask_raw.img.view, e->shadow_mask_raw.layout}},
        {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
        {s.nearest, {e->gbuf_nom.img.view, e->gbuf_nom.layout}},
    }, {e->shadow_mask.img.view});

    ShadowFilterPush pc = {};
    pc.dims[0] = static_cast<float>(e->w);
    pc.dims[1] = static_cast<float>(e->h);
    pc.dims[2] = 1.0f / static_cast<float>(e->w);
    pc.dims[3] = 1.0f / static_cast<float>(e->h);
    pc.params[0] = std::clamp(wcfg.shadow_soft_radius, 0.5f, 4.0f);
    pc.params[1] = 0.015f;
    pc.params[2] = 8.0f;
    pc.params[3] = 1.0f;

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_shadow_filter.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_shadow_filter.pl, 0, 1, &sf_set, 0, nullptr);
    vkCmdPushConstants(cb, s.p_shadow_filter.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (e->w + 7) / 8, (e->h + 7) / 8, 1);

    transition_tex(cb, e->shadow_mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                   VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    e->shadow_mask_valid = true;
    return true;
}

void pbr_copy_shadow_mask_back(void* gfx_device, VkCommandBuffer cb,
                                VkImage dst_image, VkFormat dst_format,
                                VkExtent2D extent) {
    auto* dev = static_cast<gfx::Device*>(gfx_device);
    State& s = st();
    TargetEntry* e = s.last_captured;
    if (!ensure_init(dev) || !cb || !dst_image || !e || !e->shadow_mask_valid ||
        extent.width < 16 || extent.height < 16) {
        return;
    }

    transition_tex(cb, e->shadow_mask, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

    if (extent.width == e->w && extent.height == e->h && dst_format == VK_FORMAT_R8G8B8A8_UNORM) {
        VkImageCopy region = {};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {e->w, e->h, 1};
        vkCmdCopyImage(cb, e->shadow_mask.img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    } else {
        VkImageBlit blit = {};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<int32_t>(e->w), static_cast<int32_t>(e->h), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
        vkCmdBlitImage(cb, e->shadow_mask.img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
    }

    transition_tex(cb, e->shadow_mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

bool pbr_csm_capture_wanted() {
    static const bool env_verify = []() {
        const char* v = std::getenv("NXRT_PBR_CSM_VERIFY");
        return v && v[0] == '1';
    }();
    const PbrLookDevLive cfg = pbr_lookdev_live();
    const PbrDebugLive dbg = pbr_debug_live();
    return env_verify || dbg.debug_view == 17 || dbg.debug_view == 18 || (cfg.enabled && cfg.volumetric_enable);
}

void pbr_capture_csm_cascades(void* gfx_device, VkCommandBuffer cb,
                              const VkImageView views[3], const VkImageLayout layouts[3],
                              const VkExtent2D extents[3], uint32_t count) {
    auto* dev = static_cast<gfx::Device*>(gfx_device);
    State& s = st();
    TargetEntry* e = s.last_captured;
    if (!ensure_init(dev) || !cb || !e || count < 3 || s.p_csm_copy.pipe == VK_NULL_HANDLE || e->csm_res == 0) {
        return;
    }
    for (uint32_t i = 0; i < 3; ++i) {
        if (!views[i] || extents[i].width < 16 || extents[i].height < 16) return;
    }

    for (uint32_t i = 0; i < 3; ++i) {
        transition_tex(cb, e->csm_depth[i], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        const uint32_t slot = s.p_csm_copy.next;
        s.p_csm_copy.next = (s.p_csm_copy.next + 1) % PipeObj::kRing;
        VkDescriptorSet set = s.p_csm_copy.sets[slot];
        write_desc_compute(dev->device(), set, {
            {s.nearest, {views[i], layouts[i]}},
        }, {e->csm_depth[i].img.view});

        CsmCopyPush pc = {};
        pc.dims[0] = static_cast<float>(e->csm_res);
        pc.dims[1] = static_cast<float>(e->csm_res);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_csm_copy.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_csm_copy.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_csm_copy.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (e->csm_res + 7) / 8, (e->csm_res + 7) / 8, 1);

        transition_tex(cb, e->csm_depth[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    e->csm_valid = true;

    static bool s_logged_csm_cap = false;
    if (!s_logged_csm_cap) {
        s_logged_csm_cap = true;
        NXLOG_I(kTag, "captured CSM0..2 depth maps src=(%ux%u,%ux%u,%ux%u) -> %ux%u R32_SFLOAT",
                extents[0].width, extents[0].height,
                extents[1].width, extents[1].height,
                extents[2].width, extents[2].height,
                e->csm_res, e->csm_res);
    }
}

// ---- material flags histogram ------------------------------------------------------------------------------------------------
// The game writes a "flags byte" into the alpha of the second G-Buffer target (Etc). Its low two bits are what the composite
// calls mat_id and Etc.b is the toon-row source; the byte itself is a constant the game's own model shaders emit, so the only
// honest way to learn what the values mean is to measure a real frame. While the End page switch is on, this copies that target
// back every couple of seconds and publishes the distribution in pbr_diag.json. It observes; it does not change the picture.
constexpr uint32_t kFlagsHistIntervalMs = 2000;
void flags_hist_publish(gfx::Device& dev, TargetEntry* e) {
    if (!e->etc_readback || !e->etc_readback.mapped || e->etc_readback_w == 0 || e->etc_readback_h == 0) return;
    dev.invalidate_buffer(e->etc_readback);
    const uint8_t* px = static_cast<const uint8_t*>(e->etc_readback.mapped);
    const size_t n = static_cast<size_t>(e->etc_readback_w) * static_cast<size_t>(e->etc_readback_h);
    uint32_t a_hist[256] = {}, b_hist[256] = {}, a7[8] = {}, mid[4] = {};
    // Where each value lives, for the eight that will be published: a screenshot of debug view 20 is only useful if the
    // file also says which part of the 2560x1440 frame to crop.
    struct BBox {
        uint32_t x0 = ~0u, y0 = ~0u, x1 = 0, y1 = 0, n = 0;
    };
    BBox boxes[256];
    State& s = st();
    if (s.etc_joint.size() != 256u * 256u) {
        s.etc_joint.assign(256u * 256u, 0u);
    } else {
        std::fill(s.etc_joint.begin(), s.etc_joint.end(), 0u);
    }
    std::vector<uint32_t>& joint = s.etc_joint;
    const uint32_t w = e->etc_readback_w;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t a = px[i * 4u + 3u];
        const uint8_t b = px[i * 4u + 2u];
        ++a_hist[a];
        ++b_hist[b];
        ++a7[a & 7u];
        ++mid[a & 3u];
        ++joint[(static_cast<size_t>(a) << 8) | b];
        BBox& bb = boxes[a];
        const uint32_t x = static_cast<uint32_t>(i % w);
        const uint32_t y = static_cast<uint32_t>(i / w);
        if (x < bb.x0) bb.x0 = x;
        if (y < bb.y0) bb.y0 = y;
        if (x > bb.x1) bb.x1 = x;
        if (y > bb.y1) bb.y1 = y;
        ++bb.n;
    }

    // Only the largest pairs are kept: a frame shows a handful of distinct flags values, so the joint table is sparse.
    std::vector<std::pair<uint32_t, uint32_t>> pairs;   // (count, key)
    pairs.reserve(4096);
    for (uint32_t key = 0; key < 256u * 256u; ++key) {
        if (joint[key]) pairs.emplace_back(joint[key], key);
    }
    constexpr size_t kMaxPairs = 64;
    if (pairs.size() > kMaxPairs) {
        std::partial_sort(pairs.begin(), pairs.begin() + kMaxPairs, pairs.end(),
                          [](const std::pair<uint32_t, uint32_t>& x, const std::pair<uint32_t, uint32_t>& y) {
                              return x.first > y.first;
                          });
        pairs.resize(kMaxPairs);
    } else {
        std::sort(pairs.begin(), pairs.end(),
                  [](const std::pair<uint32_t, uint32_t>& x, const std::pair<uint32_t, uint32_t>& y) {
                      return x.first > y.first;
                  });
    }
    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        ++s.diag.etc_hist_frames;
        s.diag.etc_hist_valid = true;
        s.diag.etc_hist_w = e->etc_readback_w;
        s.diag.etc_hist_h = e->etc_readback_h;
        for (int i = 0; i < 256; ++i) {
            s.diag.etc_a_hist[i] = a_hist[i];
            s.diag.etc_b_hist[i] = b_hist[i];
        }
        for (int i = 0; i < 8; ++i) s.diag.etc_a7_hist[i] = a7[i];
        for (int i = 0; i < 4; ++i) s.diag.etc_matid_hist[i] = mid[i];
        s.diag.etc_pair_count = static_cast<uint32_t>(std::min<size_t>(pairs.size(), kMaxPairs));
        for (size_t i = 0; i < kMaxPairs; ++i) {
            if (i < pairs.size()) {
                s.diag.etc_pair_a[i] = (pairs[i].second >> 8) & 0xFFu;
                s.diag.etc_pair_b[i] = pairs[i].second & 0xFFu;
                s.diag.etc_pair_n[i] = pairs[i].first;
            } else {
                s.diag.etc_pair_a[i] = s.diag.etc_pair_b[i] = s.diag.etc_pair_n[i] = 0;
            }
        }
        // Bounding boxes of the eight most frequent values, same selection order as etc_a_top so the two entries line up.
        {
            bool taken[256] = {};
            uint32_t out = 0;
            for (uint32_t k = 0; k < 8; ++k) {
                int best_v = -1;
                uint32_t best_c = 0;
                for (int v = 0; v < 256; ++v) {
                    if (taken[v] || a_hist[v] == 0) continue;
                    if (a_hist[v] > best_c) {
                        best_c = a_hist[v];
                        best_v = v;
                    }
                }
                if (best_v < 0) break;
                taken[best_v] = true;
                const BBox& bb = boxes[best_v];
                s.diag.etc_bbox_a[out] = static_cast<uint32_t>(best_v);
                s.diag.etc_bbox_x0[out] = bb.x0;
                s.diag.etc_bbox_y0[out] = bb.y0;
                s.diag.etc_bbox_x1[out] = bb.x1;
                s.diag.etc_bbox_y1[out] = bb.y1;
                s.diag.etc_bbox_n[out] = bb.n;
                ++out;
            }
            for (uint32_t k = out; k < 8; ++k) {
                s.diag.etc_bbox_a[k] = s.diag.etc_bbox_x0[k] = s.diag.etc_bbox_y0[k] = 0;
                s.diag.etc_bbox_x1[k] = s.diag.etc_bbox_y1[k] = s.diag.etc_bbox_n[k] = 0;
            }
            s.diag.etc_bbox_count = out;
        }
    }

    uint32_t top_v[6] = {}, top_c[6] = {};
    for (int v = 0; v < 256; ++v) {
        const uint32_t c = a_hist[v];
        for (int k = 0; k < 6; ++k) {
            if (c > top_c[k]) {
                for (int j = 5; j > k; --j) {
                    top_c[j] = top_c[j - 1];
                    top_v[j] = top_v[j - 1];
                }
                top_c[k] = c;
                top_v[k] = static_cast<uint32_t>(v);
                break;
            }
        }
    }
    NXLOG_I(kTag,
            "flags histogram %ux%u: mat_id(flags&3)=%u/%u/%u/%u  top Etc.a = %u:%u %u:%u %u:%u %u:%u %u:%u %u:%u",
            e->etc_readback_w, e->etc_readback_h,
            mid[0], mid[1], mid[2], mid[3],
            top_v[0], top_c[0], top_v[1], top_c[1], top_v[2], top_c[2],
            top_v[3], top_c[3], top_v[4], top_c[4], top_v[5], top_c[5]);
    maybe_write_diag_json(true);
}

void flags_hist_tick(gfx::Device& dev, VkCommandBuffer cb, TargetEntry* e, const PbrDebugLive& dbg,
                     uint64_t serial, uint64_t completed) {
    if (!e || !cb) return;
    State& s = st();
    if (dev.device_lost()) return;
    if (e->histogram.retire(completed) && dbg.flags_hist) flags_hist_publish(dev, e);
    if (!dbg.flags_hist || e->histogram.serial || !serial) return;
    // Publication decodes bytes 2 and 3 of tightly packed RGBA8 texels.
    if (e->etc_fmt != VK_FORMAT_R8G8B8A8_UNORM && e->etc_fmt != VK_FORMAT_R8G8B8A8_SRGB &&
        e->etc_fmt != VK_FORMAT_R8G8B8A8_UINT) return;

    const auto now = std::chrono::steady_clock::now();
    if (s.has_flags_hist_req &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - s.last_flags_hist_req).count() <
            static_cast<long long>(kFlagsHistIntervalMs)) {
        return;
    }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(e->w) * static_cast<VkDeviceSize>(e->h) * 4u;
    if (!e->etc_readback || e->etc_readback.size < bytes) {
        if (e->etc_readback) {
            dev.destroy_buffer(e->etc_readback);
            e->etc_readback = gfx::Buffer{};
        }
        if (dev.create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &e->etc_readback,
                              "pbr_etc_readback") != VK_SUCCESS) {
            pbr_note_diag_skip("flags_hist_alloc_fail");
            return;
        }
    }

    transition_tex(cb, e->gbuf_etc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy region = {};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {e->w, e->h, 1};
    vkCmdCopyImageToBuffer(cb, e->gbuf_etc.img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e->etc_readback.buffer, 1,
                           &region);
    transition_tex(cb, e->gbuf_etc, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    e->etc_readback_w = e->w;
    e->etc_readback_h = e->h;
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                         1, &host, 0, nullptr, 0, nullptr);
    e->histogram.serial = serial;
    s.last_flags_hist_req = now;
    s.has_flags_hist_req = true;
}

VkImageView pbr_evaluate(void* gfx_device, VkCommandBuffer cb,
                         VkImageView scene_color, VkImageLayout scene_layout,
                         VkImageView late_depth, VkImageLayout late_layout,
                         VkExtent2D scene_extent, uint32_t frame_index,
                         uint64_t serial, uint64_t completed,
                         VkImage* out_image) {
    auto* dev = static_cast<gfx::Device*>(gfx_device);
    State& s = st();
    TargetEntry* e = s.last_captured;
    if (!ensure_init(dev) || !cb || !scene_color || !e || scene_extent.width < 16 || scene_extent.height < 16) {
        pbr_note_diag_skip(!e ? "eval_no_gbuf" : "eval_bad_args");
        return VK_NULL_HANDLE;
    }
    upload_toon_grad_if_ready(*dev);

    const PbrLookDevLive cfg = pbr_lookdev_live();
    const PbrDebugLive dbg = pbr_debug_live();
    if (!cfg.enabled) return VK_NULL_HANDLE;

    // Debug observation only: copy the Etc target back now and then so the flags byte can be counted for real.
    flags_hist_tick(*dev, cb, e, dbg, serial, completed);

    OutEntry* oe = get_or_create_out_entry(*dev, scene_extent.width, scene_extent.height);
    if (!oe) {
        pbr_note_diag_skip("eval_out_alloc_fail");
        return VK_NULL_HANDLE;
    }

    int cam_src = 0;
    const CameraInfo cam = active_camera(&cam_src);
    const float aspect = static_cast<float>(e->w) / static_cast<float>(std::max(1u, e->h));
    const float mul_x = cam.valid ? static_cast<float>(std::fabs(cam.p32) / cam.p00) : (aspect * 0.57735f);
    const float mul_y = cam.valid ? static_cast<float>(std::fabs(cam.p32) / cam.p11) : 0.57735f;
    const uint32_t hw = std::max(1u, (e->w + 1u) / 2u);
    const uint32_t hh = std::max(1u, (e->h + 1u) / 2u);

    const uint32_t curr_idx = e->hist_idx & 1u;
    const uint32_t prev_idx = 1u - curr_idx;

    const bool need_ssgi_pass = (dbg.debug_view == 0 && (cfg.gtao_enable || cfg.ssgi_enable)) ||
                                dbg.debug_view == 6 || dbg.debug_view == 9;
    const bool do_ssgi_bounce = (dbg.debug_view == 0 && cfg.ssgi_enable) || dbg.debug_view == 9;
    const bool need_cs = (dbg.debug_view == 0 && cfg.contact_shadows_enable) || dbg.debug_view == 7;
    const bool need_ssr = (dbg.debug_view == 0 && cfg.ssr_enable) || dbg.debug_view == 10;

    const PbrLightSnapshot ls = pbr_light_snapshot();
    CompUbo ubo = {};
    if (late_depth) std::copy_n(e->depth_transform, 4, ubo.late_depth);
    ubo.dims[0] = static_cast<float>(scene_extent.width);
    ubo.dims[1] = static_cast<float>(scene_extent.height);
    ubo.dims[2] = 1.0f / ubo.dims[0];
    ubo.dims[3] = 1.0f / ubo.dims[1];
    ubo.proj_xy[0] = mul_x;
    ubo.proj_xy[1] = mul_y;
    ubo.proj_xy[2] = static_cast<float>(cam.jit_x);
    ubo.proj_xy[3] = static_cast<float>(cam.jit_y);
    if (cam.valid) {
        for (int c = 0; c < 3; ++c) {
            ubo.inv_v_row0[c] = static_cast<float>(cam.view.at(c, 0));
            ubo.inv_v_row1[c] = static_cast<float>(cam.view.at(c, 1));
            ubo.inv_v_row2[c] = static_cast<float>(cam.view.at(c, 2));
        }
        ubo.inv_v_row0[3] = 1.0f;
        M4 inv_v;
        if (inverse(cam.view, inv_v)) {
            ubo.inv_v_trans[0] = static_cast<float>(inv_v.at(0, 3));
            ubo.inv_v_trans[1] = static_cast<float>(inv_v.at(1, 3));
            ubo.inv_v_trans[2] = static_cast<float>(inv_v.at(2, 3));
            ubo.inv_v_trans[3] = 1.0f;
        }
    } else {
        ubo.inv_v_row0[0] = 1.0f;
        ubo.inv_v_row1[1] = 1.0f;
        ubo.inv_v_row2[2] = 1.0f;
        ubo.inv_v_row0[3] = 0.0f;
    }
    const double ce = std::cos(dbg.sun_elevation), se = std::sin(dbg.sun_elevation);
    const double ca = std::cos(dbg.sun_azimuth), sa = std::sin(dbg.sun_azimuth);
    ubo.manual_sun_ws[0] = static_cast<float>(ce * ca);
    ubo.manual_sun_ws[1] = static_cast<float>(se);
    ubo.manual_sun_ws[2] = static_cast<float>(ce * sa);
    ubo.manual_sun_ws[3] = cfg.auto_sun ? 1.0f : 0.0f;
    ubo.engine_sun_dir[0] = ls.sun_dir_ws[0];
    ubo.engine_sun_dir[1] = ls.sun_dir_ws[1];
    ubo.engine_sun_dir[2] = ls.sun_dir_ws[2];
    ubo.engine_sun_dir[3] = ls.valid ? std::clamp(ls.sun_weight, 0.0f, 1.0f) : 0.0f;
    ubo.engine_sun_col[0] = ls.sun_color[0];
    ubo.engine_sun_col[1] = ls.sun_color[1];
    ubo.engine_sun_col[2] = ls.sun_color[2];
    ubo.engine_sun_col[3] = ls.sun_intensity;
    ubo.engine_amb_col[0] = ls.ambient_color[0];
    ubo.engine_amb_col[1] = ls.ambient_color[1];
    ubo.engine_amb_col[2] = ls.ambient_color[2];
    ubo.engine_amb_col[3] = ls.valid ? 1.0f : 0.0f;
    ubo.engine_char_dir[0] = ls.char_dir_ws[0];
    ubo.engine_char_dir[1] = ls.char_dir_ws[1];
    ubo.engine_char_dir[2] = ls.char_dir_ws[2];
    const uint32_t n_pts = ls.valid ? (std::min)(ls.point_light_count, PbrLightSnapshot::kMaxPointLights) : 0u;
    ubo.engine_char_dir[3] = static_cast<float>(n_pts);
    for (uint32_t i = 0; i < n_pts; ++i) {
        const auto& pt = ls.point_lights[i];
        ubo.pt_pos_rad[i][0] = pt.pos_ws[0];
        ubo.pt_pos_rad[i][1] = pt.pos_ws[1];
        ubo.pt_pos_rad[i][2] = pt.pos_ws[2];
        ubo.pt_pos_rad[i][3] = pt.radius;
        ubo.pt_col_int[i][0] = pt.color[0];
        ubo.pt_col_int[i][1] = pt.color[1];
        ubo.pt_col_int[i][2] = pt.color[2];
        ubo.pt_col_int[i][3] = pt.intensity;
    }
    ubo.cfg0[0] = std::clamp(cfg.gtao_strength, 0.0f, 2.0f);
    ubo.cfg0[1] = std::clamp(cfg.contact_shadows_strength, 0.0f, 1.0f);
    ubo.cfg0[2] = std::clamp(cfg.toon_protection, 0.0f, 1.0f);
    ubo.cfg0[3] = std::clamp(dbg.split_x, 0.0f, 1.0f);
    ubo.cfg1[0] = static_cast<float>(std::clamp(dbg.debug_view, 0, 21));
    ubo.cfg1[1] = cfg.gtao_enable ? 1.0f : 0.0f;
    ubo.cfg1[2] = cfg.contact_shadows_enable ? 1.0f : 0.0f;
    ubo.cfg1[3] = cfg.ssgi_enable ? 1.0f : 0.0f;
    ubo.cfg2[0] = std::clamp(cfg.ssgi_strength, 0.0f, 3.0f);
    ubo.cfg2[1] = std::clamp(cfg.ssgi_saturation, 0.0f, 2.0f);
    ubo.cfg2[2] = cfg.ssr_enable ? 1.0f : 0.0f;
    ubo.cfg2[3] = std::clamp(cfg.ssr_strength, 0.0f, 2.0f);
    ubo.cfg3[0] = cfg.ibl_enable ? 1.0f : 0.0f;
    ubo.cfg3[1] = std::clamp(cfg.ibl_strength, 0.0f, 2.5f);
    ubo.cfg3[2] = std::clamp(cfg.wetness, 0.0f, 1.0f);
    ubo.cfg3[3] = cfg.skylight_enable ? 1.0f : 0.0f;
    ubo.cfg4[0] = std::clamp(cfg.skylight_strength, 0.0f, 2.0f);
    ubo.cfg4[1] = std::clamp(cfg.shadow_contrast, 0.0f, 1.0f);
    ubo.cfg4[2] = cfg.atmo_enable ? 1.0f : 0.0f;
    ubo.cfg4[3] = std::clamp(cfg.atmo_strength, 0.0f, 1.5f);
    ubo.cfg5[0] = std::clamp(cfg.atmo_density, 0.05f, 3.0f);
    ubo.cfg5[1] = std::clamp(cfg.atmo_sun_halo, 0.0f, 2.5f);
    ubo.cfg5[2] = std::clamp(cfg.atmo_start_dist, 10.0f, 200.0f);
    ubo.cfg5[3] = cfg.relink_mode ? 1.0f : 0.0f;
    ubo.cfg6[0] = std::clamp(cfg.relink_ao_tint, 0.0f, 1.0f);
    ubo.cfg6[1] = std::clamp(cfg.relink_shadow_tint, 0.0f, 1.0f);
    ubo.cfg6[2] = std::clamp(cfg.relink_shadow_sat, 0.8f, 1.6f);
    ubo.cfg6[3] = std::clamp(cfg.relink_terminator_sss, 0.0f, 1.5f);
    ubo.cfg7[0] = std::clamp(cfg.relink_rim_strength, 0.0f, 1.5f);
    ubo.cfg7[1] = std::clamp(cfg.relink_rim_width, 0.5f, 4.0f);
    ubo.cfg7[2] = std::clamp(cfg.relink_rough_floor, 0.04f, 0.75f);
    ubo.cfg7[3] = std::clamp(cfg.relink_metal_boost, 0.5f, 2.5f);
    ubo.cfg8[0] = cfg.eye_enable ? std::clamp(cfg.eye_strength, 0.0f, 1.5f) : 0.0f;   // 4.5d eye strength (was the Mat=3 foliage SSS slot)
    ubo.cfg8[1] = std::clamp(cfg.relink_black_lift, 0.0f, 0.01f);
    ubo.cfg8[2] = e->shadow_mask_valid ? 1.0f : 0.0f;
    ubo.cfg8[3] = cfg.point_light_pbr_enable ? std::clamp(cfg.point_light_pbr_strength, 0.0f, 2.5f) : 0.0f;
    ubo.cfg9[0] = std::clamp(cfg.char_shadow_weight, 0.0f, 1.0f);
    ubo.cfg9[1] = std::clamp(cfg.char_armor_spec, 0.5f, 2.0f);
    const bool cs_full = cfg.contact_shadows_full_res;
    ubo.cfg9[2] = cs_full ? 1.0f : 0.0f;
    const bool outdoor_night = ls.valid && ls.has_time_of_day && ls.sun_simulated &&
                               (ls.sun_dir_ws[1] > 0.08f) && (std::clamp(ls.sun_weight, 0.0f, 1.0f) < 0.25f);
    const float moon_eff = (cfg.moon_enable && outdoor_night) ? std::clamp(cfg.moon_strength, 0.0f, 2.0f) : 0.0f;
    ubo.cfg9[3] = moon_eff;
    ubo.cfg10[0] = std::clamp(cfg.relink_char_light_couple, 0.0f, 1.5f);
    const bool wd_on = cfg.world_detail_enable;
    ubo.cfg10[1] = wd_on ? std::clamp(cfg.macro_variation, 0.0f, 1.5f) : 0.0f;
    ubo.cfg10[2] = wd_on ? std::clamp(cfg.micro_normal_strength, 0.0f, 1.5f) : 0.0f;
    ubo.cfg10[3] = wd_on ? std::clamp(cfg.delight_strength, 0.0f, 1.0f) : 0.0f;
    ubo.cfg11[0] = (wd_on && cfg.atmo_enable) ? std::clamp(cfg.atmo_height_fog, 0.0f, 2.0f) : 0.0f;
    ubo.cfg11[1] = wd_on ? std::clamp(cfg.crystal_refract_strength, 0.0f, 1.5f) : 0.0f;
    const PbrCsmSnapshot csms = pbr_csm_snapshot();
    const bool do_froxel = (cfg.volumetric_enable && (dbg.debug_view == 0 || dbg.debug_view == 18)) || dbg.debug_view == 18;
    const bool froxel_ready = do_froxel && cam.valid;
    ubo.cfg11[2] = cfg.volumetric_enable ? std::clamp(cfg.volumetric_strength, 0.0f, 2.0f) : 0.0f;
    ubo.cfg11[3] = froxel_ready ? 1.0f : 0.0f;

    for (int i = 0; i < 16; ++i) {
        ubo.csm_m0[i] = csms.mat[0][i];
        ubo.csm_m1[i] = csms.mat[1][i];
        ubo.csm_m2[i] = csms.mat[2][i];
    }
    ubo.csm_dist[0] = csms.dist[0];
    ubo.csm_dist[1] = csms.dist[1];
    ubo.csm_dist[2] = csms.dist[2];
    ubo.csm_dist[3] = (e->csm_valid && csms.valid) ? 1.0f : 0.0f;
    ubo.csm_bias[0] = csms.bias[0];
    ubo.csm_bias[1] = csms.bias[1];
    ubo.csm_bias[2] = csms.bias[2];
    ubo.csm_bias[3] = 0.0f;
    // x: 1 = multiply the finished rgb (first version), 2 = multiply the base albedo (the game's own placement)
    ubo.toon_cfg[0] = (s.toon_grad_valid && cfg.toon_grad_enable) ? (dbg.toon_grad_albedo ? 2.0f : 1.0f) : 0.0f;
    ubo.toon_cfg[1] = std::clamp(cfg.toon_grad_strength, 0.0f, 1.0f);
    ubo.toon_cfg[2] = cfg.toon_grad_dlc ? 1.0f : 0.0f;
    ubo.toon_cfg[3] = std::clamp(dbg.toon_grad_day_override, -1.0f, 1.0f);
    ubo.eye_cfg2[0] = std::clamp(cfg.eye_ssr_strength, 0.0f, 2.0f);
    ubo.eye_cfg2[1] = std::clamp(cfg.eye_depth_strength, 0.0f, 2.0f);
    ubo.eye_cfg2[2] = std::clamp(cfg.eye_lid_strength, 0.0f, 2.0f);
    ubo.eye_cfg2[3] = 0.0f;
    ubo.eye_cfg3[0] = std::clamp(cfg.eye_sky_strength, 0.0f, 2.0f);
    ubo.eye_cfg3[1] = std::clamp(cfg.eye_layer_strength, 0.0f, 2.0f);
    ubo.eye_cfg3[2] = std::clamp(cfg.eye_highlight_strength, 0.0f, 2.0f);
    ubo.eye_cfg3[3] = 0.0f;

    if (cam.valid && csms.valid && ubo.inv_v_trans[3] > 0.5f) {
        static bool s_logged_csm_proj = false;
        if (!s_logged_csm_proj) {
            s_logged_csm_proj = true;
            const float px = ubo.inv_v_trans[0] - ubo.inv_v_row0[2] * 5.0f;
            const float py = ubo.inv_v_trans[1] - ubo.inv_v_row1[2] * 5.0f;
            const float pz = ubo.inv_v_trans[2] - ubo.inv_v_row2[2] * 5.0f;
            auto mul_col = [](const float m[16], float x, float y, float z, float o[4]) {
                for (int r = 0; r < 4; ++r)
                    o[r] = m[0 + r] * x + m[4 + r] * y + m[8 + r] * z + m[12 + r];
            };
            auto mul_row = [](const float m[16], float x, float y, float z, float o[4]) {
                for (int r = 0; r < 4; ++r)
                    o[r] = m[r * 4 + 0] * x + m[r * 4 + 1] * y + m[r * 4 + 2] * z + m[r * 4 + 3];
            };
            float wc[4], wr[4], vc[4], vr[4];
            mul_col(csms.mat[0], px, py, pz, wc);
            mul_row(csms.mat[0], px, py, pz, wr);
            mul_col(csms.mat[0], 0.0f, 0.0f, -5.0f, vc);
            mul_row(csms.mat[0], 0.0f, 0.0f, -5.0f, vr);
            NXLOG_I(kTag,
                    "CSM0 proj test cam=(%.2f,%.2f,%.2f) p_ws=(%.2f,%.2f,%.2f) | "
                    "WS_col=(%.4f,%.4f,%.4f,%.4f) WS_row=(%.4f,%.4f,%.4f,%.4f) | "
                    "VS_col=(%.4f,%.4f,%.4f,%.4f) VS_row=(%.4f,%.4f,%.4f,%.4f)",
                    ubo.inv_v_trans[0], ubo.inv_v_trans[1], ubo.inv_v_trans[2], px, py, pz,
                    wc[0], wc[1], wc[2], wc[3], wr[0], wr[1], wr[2], wr[3],
                    vc[0], vc[1], vc[2], vc[3], vr[0], vr[1], vr[2], vr[3]);
        }
    }

    const uint32_t cslot = s.p_comp.next;
    s.p_comp.next = (s.p_comp.next + 1) % PipeObj::kRing;
    if (s.comp_ubos[cslot].mapped) {
        std::memcpy(s.comp_ubos[cslot].mapped, &ubo, sizeof ubo);
        dev->flush_buffer(s.comp_ubos[cslot]);
    }

    // Pass 1: Prepare half-res HDR radiance (with firefly clamping) & current half-res linear depth
    {
        transition_tex(cb, e->radiance_half, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transition_tex(cb, e->lin_depth_half[curr_idx], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        PrepHalfPush pc = {};
        pc.dims[0] = static_cast<float>(hw);
        pc.dims[1] = static_cast<float>(hh);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.params[0] = 6.0f;

        VkDescriptorSet set = s.p_prep.sets[s.p_prep.next];
        s.p_prep.next = (s.p_prep.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.linear, {scene_color, scene_layout}},
            {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
        }, {e->radiance_half.img.view, e->lin_depth_half[curr_idx].img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_prep.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_prep.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_prep.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (hw + 7) / 8, (hh + 7) / 8, 1);

        transition_tex(cb, e->radiance_half, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition_tex(cb, e->lin_depth_half[curr_idx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // Pass 1b: Dynamic GPU Sky & Sun Auto-Probe (256-sample temporal hemisphere average)
    {
        if (e->sky_probe[prev_idx].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->sky_probe[prev_idx], 0.25f, 0.45f, 0.85f, 0.0f);
        }
        transition_tex(cb, e->sky_probe[curr_idx], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        SkyProbePush pc = {};
        pc.dims[0] = static_cast<float>(hw);
        pc.dims[1] = static_cast<float>(hh);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.proj_xy[0] = mul_x;
        pc.proj_xy[1] = mul_y;
        pc.proj_xy[2] = static_cast<float>(cam.jit_x);
        pc.proj_xy[3] = static_cast<float>(cam.jit_y);
        if (cam.valid) {
            for (int c = 0; c < 3; ++c) {
                pc.inv_v_row0[c] = static_cast<float>(cam.view.at(c, 0));
                pc.inv_v_row1[c] = static_cast<float>(cam.view.at(c, 1));
                pc.inv_v_row2[c] = static_cast<float>(cam.view.at(c, 2));
            }
        } else {
            pc.inv_v_row0[0] = 1.0f;
            pc.inv_v_row1[1] = 1.0f;
            pc.inv_v_row2[2] = 1.0f;
        }
        pc.params[0] = e->hist_valid ? 0.0f : 1.0f;
        pc.params[1] = 0.06f;
        pc.params[2] = cam.valid ? 1.0f : 0.0f;

        VkDescriptorSet set = s.p_sky.sets[s.p_sky.next];
        s.p_sky.next = (s.p_sky.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.linear, {e->radiance_half.img.view, e->radiance_half.layout}},
            {s.nearest, {e->lin_depth_half[curr_idx].img.view, e->lin_depth_half[curr_idx].layout}},
            {s.nearest, {e->sky_probe[prev_idx].img.view, e->sky_probe[prev_idx].layout}},
        }, {e->sky_probe[curr_idx].img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_sky.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_sky.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_sky.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, 1, 1, 1);

        transition_tex(cb, e->sky_probe[curr_idx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // Pass 2: Combined XeGTAO + 1-bounce SSGI
    if (need_ssgi_pass) {
        transition_tex(cb, e->gi_raw, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        SsgiPush pc = {};
        pc.dims[0] = static_cast<float>(hw);
        pc.dims[1] = static_cast<float>(hh);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.proj_xy[0] = mul_x;
        pc.proj_xy[1] = mul_y;
        pc.proj_xy[2] = static_cast<float>(cam.jit_x);
        pc.proj_xy[3] = static_cast<float>(cam.jit_y);
        pc.params0[0] = std::clamp(cfg.gtao_radius, 0.1f, 8.0f);
        pc.params0[1] = 0.85f;
        pc.params0[2] = static_cast<float>(frame_index & 63u);
        pc.params0[3] = cfg.temporal_denoise ? 1.0f : 0.0f;
        pc.params1[0] = do_ssgi_bounce ? 1.0f : 0.0f;
        pc.params1[1] = 2.4f;
        pc.params1[2] = 0.0f;
        pc.params1[3] = (do_ssgi_bounce && wd_on) ? std::clamp(cfg.ssgi_emissive_boost, 0.0f, 2.5f) : 0.0f;

        VkDescriptorSet set = s.p_ssgi.sets[s.p_ssgi.next];
        s.p_ssgi.next = (s.p_ssgi.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
            {s.nearest, {e->gbuf_nom.img.view, e->gbuf_nom.layout}},
            {s.nearest, {e->gbuf_etc.img.view, e->gbuf_etc.layout}},
            {s.linear, {e->radiance_half.img.view, e->radiance_half.layout}},
        }, {e->gi_raw.img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_ssgi.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_ssgi.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_ssgi.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (hw + 7) / 8, (hh + 7) / 8, 1);

        transition_tex(cb, e->gi_raw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else if (e->gi_raw.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        clear_tex_ro(cb, e->gi_raw, 0.0f, 0.0f, 0.0f, 1.0f);
    }

    // Pass 3: Screen-space Contact Shadows
    TrackedTex& cs_dst = cs_full ? e->shadow_raw_full : e->shadow_raw;
    const uint32_t cs_w = cs_full ? e->w : hw;
    const uint32_t cs_h = cs_full ? e->h : hh;
    if (need_cs) {
        transition_tex(cb, cs_dst, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        double wx = ce * ca, wy = se, wz = ce * sa;
        float cs_mode = cfg.auto_sun ? 1.0f : 0.0f;
        float pt_radius = 0.0f;
        double lx = wx, ly = wy, lz = wz;
        bool is_pt_pos = false;

        if (cfg.auto_sun && ls.valid) {
            const float sun_w = std::clamp(ls.sun_weight, 0.0f, 1.0f);
            if (sun_w >= 0.15f) {
                wx = ls.sun_dir_ws[0]; wy = ls.sun_dir_ws[1]; wz = ls.sun_dir_ws[2];
                cs_mode = 2.0f;
            } else if (cam.valid && (ls.point_light_count > 0 || moon_eff > 0.001f)) {
                if (ls.point_light_count > 0) {
                    const auto& pt = ls.point_lights[0];
                    lx = cam.view.at(0, 0) * pt.pos_ws[0] + cam.view.at(0, 1) * pt.pos_ws[1] + cam.view.at(0, 2) * pt.pos_ws[2] + cam.view.at(0, 3);
                    ly = cam.view.at(1, 0) * pt.pos_ws[0] + cam.view.at(1, 1) * pt.pos_ws[1] + cam.view.at(1, 2) * pt.pos_ws[2] + cam.view.at(1, 3);
                    lz = cam.view.at(2, 0) * pt.pos_ws[0] + cam.view.at(2, 1) * pt.pos_ws[1] + cam.view.at(2, 2) * pt.pos_ws[2] + cam.view.at(2, 3);
                    pt_radius = pt.radius;
                    is_pt_pos = true;
                } else {
                    wx = ls.sun_dir_ws[0]; wy = ls.sun_dir_ws[1]; wz = ls.sun_dir_ws[2];
                }
                cs_mode = 3.0f;
            } else {
                wx = ls.sun_dir_ws[0]; wy = ls.sun_dir_ws[1]; wz = ls.sun_dir_ws[2];
                cs_mode = 2.0f;
            }
        }
        if (!is_pt_pos) {
            lx = wx; ly = wy; lz = wz;
            if (cam.valid) {
                lx = cam.view.at(0, 0) * wx + cam.view.at(0, 1) * wy + cam.view.at(0, 2) * wz;
                ly = cam.view.at(1, 0) * wx + cam.view.at(1, 1) * wy + cam.view.at(1, 2) * wz;
                lz = cam.view.at(2, 0) * wx + cam.view.at(2, 1) * wy + cam.view.at(2, 2) * wz;
                const double len = std::sqrt(lx * lx + ly * ly + lz * lz);
                if (len > 1e-6) { lx /= len; ly /= len; lz /= len; }
            }
        }

        ContactShadowsPush pc = {};
        pc.dims[0] = static_cast<float>(cs_w);
        pc.dims[1] = static_cast<float>(cs_h);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.proj_xy[0] = mul_x;
        pc.proj_xy[1] = mul_y;
        pc.proj_xy[2] = static_cast<float>(cam.jit_x);
        pc.proj_xy[3] = static_cast<float>(cam.jit_y);
        pc.light_dir_vs[0] = static_cast<float>(lx);
        pc.light_dir_vs[1] = static_cast<float>(ly);
        pc.light_dir_vs[2] = static_cast<float>(lz);
        pc.light_dir_vs[3] = std::clamp(cfg.contact_shadows_length, 0.01f, 0.40f);
        if (cam.valid) {
            for (int c = 0; c < 3; ++c) {
                pc.v_row0[c] = static_cast<float>(cam.view.at(0, c));
                pc.v_row1[c] = static_cast<float>(cam.view.at(1, c));
                pc.v_row2[c] = static_cast<float>(cam.view.at(2, c));
            }
            pc.v_row0[3] = 1.0f;
        } else {
            pc.v_row0[0] = 1.0f;
            pc.v_row1[1] = 1.0f;
            pc.v_row2[2] = 1.0f;
            pc.v_row0[3] = 0.0f;
        }
        pc.v_row1[3] = pt_radius;
        pc.params[0] = 0.35f;
        pc.params[1] = static_cast<float>(frame_index & 63u);
        pc.params[2] = 0.0f;
        pc.params[3] = cs_mode;

        VkDescriptorSet set = s.p_cs.sets[s.p_cs.next];
        s.p_cs.next = (s.p_cs.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
            {s.nearest, {e->gbuf_nom.img.view, e->gbuf_nom.layout}},
            {s.nearest, {e->gbuf_etc.img.view, e->gbuf_etc.layout}},
            {s.nearest, {e->sky_probe[curr_idx].img.view, e->sky_probe[curr_idx].layout}},
        }, {cs_dst.img.view}, s.comp_ubos[cslot].buffer, sizeof ubo);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_cs.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_cs.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_cs.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (cs_w + 7) / 8, (cs_h + 7) / 8, 1);

        transition_tex(cb, cs_dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else if (cs_dst.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        clear_tex_ro(cb, cs_dst, 1.0f, 0.0f, 0.0f, 0.0f);
    }

    // Pass 4: Half-res Screen-Space Reflections
    if (need_ssr) {
        transition_tex(cb, e->ssr_raw, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        SsrPush pc = {};
        pc.dims[0] = static_cast<float>(hw);
        pc.dims[1] = static_cast<float>(hh);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.proj_xy[0] = mul_x;
        pc.proj_xy[1] = mul_y;
        pc.proj_xy[2] = static_cast<float>(cam.jit_x);
        pc.proj_xy[3] = static_cast<float>(cam.jit_y);
        pc.params0[0] = std::clamp(cfg.ssr_max_roughness, 0.1f, 0.95f);
        pc.params0[1] = static_cast<float>(frame_index & 63u);
        pc.params0[2] = cfg.temporal_denoise ? 1.0f : 0.0f;
        pc.params0[3] = std::clamp(cfg.toon_protection, 0.0f, 1.0f);
        pc.params1[0] = 0.25f;
        pc.params1[1] = 60.0f;
        pc.params1[2] = 0.0f;

        VkDescriptorSet set = s.p_ssr.sets[s.p_ssr.next];
        s.p_ssr.next = (s.p_ssr.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
            {s.nearest, {e->gbuf_nom.img.view, e->gbuf_nom.layout}},
            {s.nearest, {e->gbuf_etc.img.view, e->gbuf_etc.layout}},
            {s.linear, {e->radiance_half.img.view, e->radiance_half.layout}},
        }, {e->ssr_raw.img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_ssr.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_ssr.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_ssr.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (hw + 7) / 8, (hh + 7) / 8, 1);

        transition_tex(cb, e->ssr_raw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else if (e->ssr_raw.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        clear_tex_ro(cb, e->ssr_raw, 0.0f, 0.0f, 0.0f, 0.0f);
    }

    M4 curr_view_inv;
    const bool inv_ok = cam.valid && inverse(cam.view, curr_view_inv);
    M4 c2p;
    for (int i = 0; i < 4; ++i) c2p.at(i, i) = 1.0;

    bool reset_history = !e->hist_valid || !cam.valid || !e->prev_cam.valid || !inv_ok;
    if (!reset_history) {
        c2p = mul(e->prev_cam.view, curr_view_inv);
        const double tx = c2p.at(0, 3), ty = c2p.at(1, 3), tz = c2p.at(2, 3);
        if (tx * tx + ty * ty + tz * tz > 15.0 * 15.0 || c2p.at(2, 2) < 0.7) {
            reset_history = true;
        }
    }

    const float prev_mul_x = e->prev_cam.valid ? static_cast<float>(std::fabs(e->prev_cam.p32) / e->prev_cam.p00) : mul_x;
    const float prev_mul_y = e->prev_cam.valid ? static_cast<float>(std::fabs(e->prev_cam.p32) / e->prev_cam.p11) : mul_y;

    // Pass 5: Temporal Reprojection & Variance Clamping Denoiser
    {
        if (e->lin_depth_half[prev_idx].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->lin_depth_half[prev_idx], 10000.0f, 0.0f, 0.0f, 0.0f);
        }
        if (e->gi_hist[prev_idx].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->gi_hist[prev_idx], 0.0f, 0.0f, 0.0f, 1.0f);
        }
        if (e->ssr_hist[prev_idx].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->ssr_hist[prev_idx], 0.0f, 0.0f, 0.0f, 0.0f);
        }

        transition_tex(cb, e->gi_hist[curr_idx], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transition_tex(cb, e->ssr_hist[curr_idx], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        TemporalPush pc = {};
        pc.dims[0] = static_cast<float>(hw);
        pc.dims[1] = static_cast<float>(hh);
        pc.dims[2] = 1.0f / pc.dims[0];
        pc.dims[3] = 1.0f / pc.dims[1];
        pc.curr_proj_xy[0] = mul_x;
        pc.curr_proj_xy[1] = mul_y;
        pc.curr_proj_xy[2] = static_cast<float>(cam.jit_x);
        pc.curr_proj_xy[3] = static_cast<float>(cam.jit_y);
        pc.prev_proj_xy[0] = prev_mul_x;
        pc.prev_proj_xy[1] = prev_mul_y;
        pc.prev_proj_xy[2] = static_cast<float>(e->prev_cam.jit_x);
        pc.prev_proj_xy[3] = static_cast<float>(e->prev_cam.jit_y);
        for (int c = 0; c < 4; ++c) {
            pc.c2p_row0[c] = static_cast<float>(c2p.at(0, c));
            pc.c2p_row1[c] = static_cast<float>(c2p.at(1, c));
            pc.c2p_row2[c] = static_cast<float>(c2p.at(2, c));
        }
        if (e->gbuf_vel.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->gbuf_vel, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        pc.params[0] = 0.12f;
        pc.params[1] = reset_history ? 1.0f : 0.0f;
        pc.params[2] = 0.08f;
        pc.params[3] = !cfg.temporal_denoise ? 0.0f : ((cfg.temporal_motion_vectors && e->gbuf_vel_valid) ? 2.0f : 1.0f);

        VkDescriptorSet set = s.p_temp.sets[s.p_temp.next];
        s.p_temp.next = (s.p_temp.next + 1) % PipeObj::kRing;
        write_desc_compute(dev->device(), set, {
            {s.nearest, {e->lin_depth_half[curr_idx].img.view, e->lin_depth_half[curr_idx].layout}},
            {s.linear, {e->lin_depth_half[prev_idx].img.view, e->lin_depth_half[prev_idx].layout}},
            {s.nearest, {e->gi_raw.img.view, e->gi_raw.layout}},
            {s.linear, {e->gi_hist[prev_idx].img.view, e->gi_hist[prev_idx].layout}},
            {s.nearest, {e->ssr_raw.img.view, e->ssr_raw.layout}},
            {s.linear, {e->ssr_hist[prev_idx].img.view, e->ssr_hist[prev_idx].layout}},
            {s.nearest, {e->gbuf_vel.img.view, e->gbuf_vel.layout}},
        }, {e->gi_hist[curr_idx].img.view, e->ssr_hist[curr_idx].img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_temp.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_temp.pl, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.p_temp.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (hw + 7) / 8, (hh + 7) / 8, 1);

        transition_tex(cb, e->gi_hist[curr_idx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition_tex(cb, e->ssr_hist[curr_idx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    for (int i = 0; i < 3; ++i) {
        if (e->csm_depth[i].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->csm_depth[i], 1.0f, 0.0f, 0.0f, 0.0f);
        }
    }

    // Pass 5.5: True 3D Froxel Volumetric Injection + Front-to-Back Integration (160x90x64)
    if (froxel_ready && s.p_froxel_inject.pipe != VK_NULL_HANDLE && s.p_froxel_integrate.pipe != VK_NULL_HANDLE) {
        if (e->froxel_raw[prev_idx].layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->froxel_raw[prev_idx], 0.0f, 0.0f, 0.0f, 0.0f);
        }
        transition_tex(cb, e->froxel_raw[curr_idx], VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        FroxelPush fpc = {};
        for (int c = 0; c < 4; ++c) {
            fpc.c2p_row0[c] = static_cast<float>(c2p.at(0, c));
            fpc.c2p_row1[c] = static_cast<float>(c2p.at(1, c));
            fpc.c2p_row2[c] = static_cast<float>(c2p.at(2, c));
        }
        fpc.prev_proj_xy[0] = prev_mul_x;
        fpc.prev_proj_xy[1] = prev_mul_y;
        fpc.prev_proj_xy[2] = static_cast<float>(e->prev_cam.jit_x);
        fpc.prev_proj_xy[3] = static_cast<float>(e->prev_cam.jit_y);
        fpc.vol_params[0] = std::clamp(cfg.volumetric_density, 0.05f, 2.0f);
        fpc.vol_params[1] = std::clamp(cfg.volumetric_anisotropy, 0.10f, 0.92f);
        fpc.vol_params[2] = std::clamp(cfg.volumetric_pt_boost, 0.0f, 2.5f);
        fpc.vol_params[3] = std::clamp(cfg.volumetric_height_falloff, 0.0f, 0.15f);
        fpc.vol_misc[0] = 0.5f;
        fpc.vol_misc[1] = 260.0f;
        fpc.vol_misc[2] = std::fmod(static_cast<float>(frame_index) * 0.6180339887f, 1.0f);
        fpc.vol_misc[3] = (!e->froxel_hist_valid || reset_history) ? 1.0f : 0.0f;
        fpc.grid_dims[0] = 160.0f;
        fpc.grid_dims[1] = 90.0f;
        fpc.grid_dims[2] = 64.0f;
        fpc.grid_dims[3] = 1.0f / 64.0f;

        const uint32_t islot = s.p_froxel_inject.next;
        s.p_froxel_inject.next = (s.p_froxel_inject.next + 1) % PipeObj::kRing;
        VkDescriptorSet iset = s.p_froxel_inject.sets[islot];
        write_desc_compute(dev->device(), iset, {
            {s.nearest, {e->csm_depth[0].img.view, e->csm_depth[0].layout}},
            {s.nearest, {e->csm_depth[1].img.view, e->csm_depth[1].layout}},
            {s.nearest, {e->csm_depth[2].img.view, e->csm_depth[2].layout}},
            {s.nearest, {e->sky_probe[curr_idx].img.view, e->sky_probe[curr_idx].layout}},
            {s.linear, {e->froxel_raw[prev_idx].img.view, e->froxel_raw[prev_idx].layout}},
        }, {e->froxel_raw[curr_idx].img.view}, s.comp_ubos[cslot].buffer, sizeof ubo);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_froxel_inject.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_froxel_inject.pl, 0, 1, &iset, 0, nullptr);
        vkCmdPushConstants(cb, s.p_froxel_inject.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof fpc, &fpc);
        vkCmdDispatch(cb, 20, 12, 64);

        transition_tex(cb, e->froxel_raw[curr_idx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        transition_tex(cb, e->froxel_acc, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        FroxelIntPush ipc = {};
        ipc.params[0] = 160.0f;
        ipc.params[1] = 90.0f;
        ipc.params[2] = 0.5f;
        ipc.params[3] = 260.0f;
        ipc.params2[0] = ubo.engine_sun_dir[3];

        const uint32_t rslot = s.p_froxel_integrate.next;
        s.p_froxel_integrate.next = (s.p_froxel_integrate.next + 1) % PipeObj::kRing;
        VkDescriptorSet rset = s.p_froxel_integrate.sets[rslot];
        write_desc_compute(dev->device(), rset, {
            {s.nearest, {e->froxel_raw[curr_idx].img.view, e->froxel_raw[curr_idx].layout}},
        }, {e->froxel_acc.img.view});

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_froxel_integrate.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_froxel_integrate.pl, 0, 1, &rset, 0, nullptr);
        vkCmdPushConstants(cb, s.p_froxel_integrate.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof ipc, &ipc);
        vkCmdDispatch(cb, 20, 12, 1);

        transition_tex(cb, e->froxel_acc, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        e->froxel_hist_valid = true;
    } else {
        e->froxel_hist_valid = false;
        if (e->froxel_acc.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            clear_tex_ro(cb, e->froxel_acc, 0.0f, 0.0f, 0.0f, 1.0f);
        }
    }

    // Pass 6: Full-res bilateral upsample & Phase 2B composite
    transition_tex(cb, oe->out_color, VK_IMAGE_LAYOUT_GENERAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    if (!e->shadow_mask_valid) {
        clear_tex_ro(cb, e->shadow_mask, 1.0f, 1.0f, 1.0f, 1.0f);
    }

    VkDescriptorSet cset = s.p_comp.sets[cslot];
    write_desc_compute(dev->device(), cset, {
        {s.nearest, {scene_color, scene_layout}},
        {s.nearest, {e->gbuf_col.img.view, e->gbuf_col.layout}},
        {s.nearest, {e->gbuf_etc.img.view, e->gbuf_etc.layout}},
        {s.nearest, {e->gbuf_nom.img.view, e->gbuf_nom.layout}},
        {s.nearest, {e->lin_depth.img.view, e->lin_depth.layout}},
        {s.linear, {e->gi_hist[curr_idx].img.view, e->gi_hist[curr_idx].layout}},
        {s.linear, {cs_dst.img.view, cs_dst.layout}},
        {s.linear, {e->ssr_hist[curr_idx].img.view, e->ssr_hist[curr_idx].layout}},
        {s.nearest, {e->sky_probe[curr_idx].img.view, e->sky_probe[curr_idx].layout}},
        {s.linear, {e->shadow_mask.img.view, e->shadow_mask.layout}},
        {s.nearest, {e->csm_depth[0].img.view, e->csm_depth[0].layout}},
        {s.nearest, {e->csm_depth[1].img.view, e->csm_depth[1].layout}},
        {s.nearest, {e->csm_depth[2].img.view, e->csm_depth[2].layout}},
        {s.linear, {e->froxel_acc.img.view, e->froxel_acc.layout}},
        {s.nearest, {late_depth ? late_depth : e->lin_depth.img.view,
                     late_depth ? late_layout : e->lin_depth.layout}},
    }, {oe->out_color.img.view}, s.comp_ubos[cslot].buffer, sizeof ubo,
       s.toon_grad_buf.buffer, s.toon_grad_buf.size);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_comp.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.p_comp.pl, 0, 1, &cset, 0, nullptr);
    vkCmdDispatch(cb, (scene_extent.width + 7) / 8, (scene_extent.height + 7) / 8, 1);

    img_barrier(cb, oe->out_color.img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);

    e->prev_cam = cam;
    e->hist_valid = true;
    e->hist_idx ^= 1u;
    e->shadow_mask_valid = false;
    e->csm_valid = false;

    {
        std::lock_guard<std::mutex> lk(s.diag_mu);
        ++s.diag.eval_frames;
        s.diag.scene_w = scene_extent.width;
        s.diag.scene_h = scene_extent.height;
        s.diag.cam_source = cam_src;
        copy_str(s.diag.last_skip, sizeof s.diag.last_skip, "ok");
    }
    maybe_write_diag_json();

    if (out_image) *out_image = oe->out_color.img.image;
    return oe->out_color.img.view;
}

void pbr_shutdown() {
    State& s = st();
    if (!s.dev) return;
    VkDevice d = s.dev->device();
    s.dev->wait_idle();
    for (auto& e : s.entries) e.destroy(*s.dev);
    s.entries.clear();
    for (auto& o : s.out_entries) o.destroy(*s.dev);
    s.out_entries.clear();
    s.last_captured = nullptr;
    destroy_pipe_obj(d, s.p_lin);
    destroy_pipe_obj(d, s.p_prep);
    destroy_pipe_obj(d, s.p_sky);
    destroy_pipe_obj(d, s.p_ssgi);
    destroy_pipe_obj(d, s.p_cs);
    destroy_pipe_obj(d, s.p_ssr);
    destroy_pipe_obj(d, s.p_temp);
    destroy_pipe_obj(d, s.p_shadow_filter);
    destroy_pipe_obj(d, s.p_csm_copy);
    destroy_pipe_obj(d, s.p_froxel_inject);
    destroy_pipe_obj(d, s.p_froxel_integrate);
    destroy_pipe_obj(d, s.p_comp);
    for (auto& b : s.comp_ubos) {
        if (b) { s.dev->destroy_buffer(b); b = gfx::Buffer{}; }
    }
    if (s.toon_grad_buf) {
        s.dev->destroy_buffer(s.toon_grad_buf);
        s.toon_grad_buf = gfx::Buffer{};
    }
    s.toon_grad_uploaded = false;
    s.toon_grad_valid = false;
    if (s.pool) { vkDestroyDescriptorPool(d, s.pool, nullptr); vk_gauge_descriptor_pools().sub(1); s.pool = VK_NULL_HANDLE; }
    if (s.nearest) { vkDestroySampler(d, s.nearest, nullptr); vk_gauge_samplers().sub(1); s.nearest = VK_NULL_HANDLE; }
    if (s.linear) { vkDestroySampler(d, s.linear, nullptr); vk_gauge_samplers().sub(1); s.linear = VK_NULL_HANDLE; }
    s.dev = nullptr;
    s.init_tried = false;
    s.init_ok = false;
}

}  // namespace nxrt::extras
