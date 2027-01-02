// SPDX-License-Identifier: GPL-3.0-or-later
#include "pbr/xc2_pbr_lighting.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

#include "nxrt/dispatch.h"
#include "nxrt/extras.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

#include "xc2_game_state.h"
#include "xc2_nav_overlay.h"
#include "xc2_toon_grad.h"

namespace xc2::pbr {
namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kRadToDeg = 57.2957795f;
constexpr float kCsmLatchStepDeg = 0.25f;

uint64_t g_csm_main_base = 0;
std::atomic<float> s_active_sun_elev_deg{45.0f};

struct CsmSunLatch {
    bool valid = false;
    uint64_t cache_man = 0;
    uint32_t map_id = 0;
    float dir[3] = {0.0f, -1.0f, 0.0f};
    float sx = 0.0f;
    float sz = 0.0f;
    float zenith = 45.0f;
    float min_pitch = 18.0f;
};
std::mutex s_csm_latch_mu;
CsmSunLatch s_csm_latch;

void trigger_csm_immediate_rebuild(uint64_t cache_man) {
    if (!cache_man) return;
    // Bit 9 (0x200): immediate frustum-visible rebuild across all cascades in DrPixlShadowCacheMan::render (f_710084b6e0 @ L_710084b94c), auto-cleared same frame.
    // Bit 4 (0x10): raise background rebuild budget x26 from 1 -> 6 tiles/frame, auto-cleared same frame.
    if (nxrt::mem::is_mapped(cache_man, 4)) {
        uint32_t fl = 0;
        std::memcpy(&fl, reinterpret_cast<const void*>(cache_man), 4);
        fl |= 0x210u;
        std::memcpy(reinterpret_cast<void*>(cache_man), &fl, 4);
    }
    // Match engine teleport path (L_710084b820): 4 frames of x26=6 background rebuilds to finish off-frustum tiles cleanly.
    if (nxrt::mem::is_mapped(cache_man + 104768ull, 2)) {
        uint16_t fast_cnt = 0;
        std::memcpy(&fast_cnt, reinterpret_cast<const void*>(cache_man + 104768ull), 2);
        if (fast_cnt < 4u) {
            fast_cnt = 4u;
            std::memcpy(reinterpret_cast<void*>(cache_man + 104768ull), &fast_cnt, 2);
        }
    }
}

void clear_csm_latch_and_rebuild(uint64_t cache_man) {
    bool was_valid = false;
    {
        std::lock_guard<std::mutex> lk(s_csm_latch_mu);
        was_valid = s_csm_latch.valid;
        s_csm_latch.valid = false;
        s_csm_latch.cache_man = 0;
        s_csm_latch.map_id = 0;
    }
    if (was_valid) {
        trigger_csm_immediate_rebuild(cache_man);
    }
}

void compute_csm_target_dir(float sx, float sz, float horiz, float applied_zenith, float out_dir[3]) {
    const float az_rad = applied_zenith * kDegToRad;
    const float sin_z = std::sin(az_rad);
    const float cos_z = std::cos(az_rad);
    const float inv_h = (horiz > 1e-5f) ? (1.0f / horiz) : 0.0f;
    out_dir[0] = sin_z * sx * inv_h;
    out_dir[1] = -cos_z;
    out_dir[2] = sin_z * sz * inv_h;
}

uint32_t read_live_map_id_301(uint64_t main_base) {
    uint32_t map_id = 0;
    if (main_base && xc2::game::read_current_map_id(main_base, map_id)) {
        return map_id;
    }
    return 0u;
}

bool read_light_man_sun_travel_301(uint64_t main_base, float out_travel[3]) {
    if (!main_base) return false;
    auto read_u64 = [](uint64_t addr, uint64_t& out) -> bool {
        if (addr < 0x10000ull || !nxrt::mem::is_mapped(addr, 8)) return false;
        std::memcpy(&out, reinterpret_cast<const void*>(addr), 8);
        return true;
    };
    uint64_t ctx = 0;
    if (!read_u64(main_base + 0x11c4090ull, ctx) || !ctx) return false;
    uint64_t lm = 0;
    if (!read_u64(ctx + 1456ull, lm) || lm < 0x10000ull) return false;
    if (!nxrt::mem::is_mapped(lm + 272ull, 12)) return false;
    std::memcpy(out_travel, reinterpret_cast<const void*>(lm + 272ull), 12);
    return true;
}

bool iequals_ascii(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

bool is_closed_sky_map_res(const char* map_res) {
    if (!map_res || map_res[0] == '\0') return false;
    // Kingdom of Uraya stomach (luminous cavern without external sky sun).
    return iequals_ascii(map_res, "ma07a") || iequals_ascii(map_res, "ma07b");
}

bool resolve_cached_map_res_301(uint32_t map_id, char (&out_res)[16]) {
    out_res[0] = '\0';
    if (map_id == 0u) return false;
    static std::mutex s_map_res_mu;
    static uint32_t s_cached_map_id = 0u;
    static char s_cached_map_res[16] = {};
    {
        std::lock_guard<std::mutex> lk(s_map_res_mu);
        if (s_cached_map_id == map_id && s_cached_map_res[0] != '\0') {
            std::memcpy(out_res, s_cached_map_res, sizeof out_res);
            return true;
        }
    }
    char resolved[16] = {};
    if (!xc2::nav::resolve_map_label(map_id, nullptr, 0, resolved, sizeof resolved) || resolved[0] == '\0') {
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(s_map_res_mu);
        s_cached_map_id = map_id;
        std::memcpy(s_cached_map_res, resolved, sizeof s_cached_map_res);
    }
    std::memcpy(out_res, resolved, sizeof out_res);
    return true;
}

bool is_sim_sun_allowed_301(uint64_t main_base, int32_t dir_count, float raw_sun_intensity, float raw_sun_luma) {
    const uint32_t live_map_id = read_live_map_id_301(main_base);
    const bool has_live_map = (live_map_id != 0u);
    const auto env = nxrt::extras::world_env_debug_snapshot();
    char live_map_res[16] = {};
    bool has_map_res = false;
    if (has_live_map) {
        has_map_res = resolve_cached_map_res_301(live_map_id, live_map_res);
        if (!has_map_res && env.valid && env.map_id == live_map_id && env.map_res[0] != '\0') {
            std::snprintf(live_map_res, sizeof live_map_res, "%s", env.map_res);
            has_map_res = (live_map_res[0] != '\0');
        }
    }
    const bool env_closed_sky = env.valid && has_live_map && env.map_id == live_map_id && is_closed_sky_map_res(env.map_res);
    const char* map_str = has_map_res ? live_map_res : "-";

    const char* reason = "outdoor";
    bool allowed = true;
    if (xc2::game::is_event_active()) {
        allowed = false;
        reason = "cutscene";
    } else if (dir_count <= 0) {
        allowed = false;
        reason = "no_dir_light";
    } else if (!has_live_map) {
        allowed = false;
        reason = "no_live_map";
    } else if (!has_map_res) {
        allowed = false;
        reason = "no_map_res";
    } else if (is_closed_sky_map_res(live_map_res) || env_closed_sky) {
        allowed = false;
        reason = "closed_sky_map";
    } else if (raw_sun_intensity <= 0.001f && raw_sun_luma <= 0.01f) {
        allowed = false;
        reason = "dark_interior";
    }

    static std::mutex s_gate_mu;
    static bool s_gate_init = false;
    static bool s_gate_prev_allowed = false;
    static const char* s_gate_prev_reason = "";
    static uint32_t s_gate_prev_map_id = 0;
    const uint32_t cur_map_id = has_live_map ? live_map_id : 0u;
    bool log_gate = false;
    {
        std::lock_guard<std::mutex> lk(s_gate_mu);
        if (!s_gate_init || s_gate_prev_allowed != allowed ||
            s_gate_prev_reason != reason || s_gate_prev_map_id != cur_map_id) {
            s_gate_init = true;
            s_gate_prev_allowed = allowed;
            s_gate_prev_reason = reason;
            s_gate_prev_map_id = cur_map_id;
            log_gate = true;
        }
    }
    if (log_gate) {
        NXLOG_I("xc2-csm", "sim_sun_arc %s: reason=%s map=%s(#%u) dc=%d int=%.3f luma=%.3f",
                allowed ? "active" : "bypassed", reason, map_str, cur_map_id,
                dir_count, raw_sun_intensity, raw_sun_luma);
    }
    return allowed;
}

bool resolve_active_csm_elev_deg_301(const nxrt::extras::WorldOverrideLive& cfg,
                                     const nxrt::extras::PbrDebugLive& dbg,
                                     uint64_t cache_man,
                                     float& out_elev_deg) {
    if (!cfg.csm_enable || (!cfg.csm_true_sun_angle && !dbg.sim_sun_arc)) return false;
    const float min_p = std::clamp(cfg.csm_min_sun_pitch, 10.0f, 75.0f);
    const auto snap = nxrt::extras::pbr_light_snapshot();
    if (dbg.sim_sun_arc && snap.valid && snap.sun_simulated) {
        const float sx = -snap.sun_dir_ws[0];
        const float sy = -snap.sun_dir_ws[1];
        const float sz = -snap.sun_dir_ws[2];
        if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return false;
        const float horiz = std::hypot(sx, sz);
        if (horiz < 1e-4f && std::fabs(sy) < 1e-4f) return false;
        const float true_pitch = std::atan2(std::fabs(sy), horiz) * kRadToDeg;
        const float applied = std::clamp(true_pitch, min_p, 85.0f);
        const float applied_zenith = 90.0f - applied;
        float tgt_dir[3] = {};
        compute_csm_target_dir(sx, sz, horiz, applied_zenith, tgt_dir);
        const float kLatchCos = std::cos(kCsmLatchStepDeg * kDegToRad);
        const uint32_t cur_map_id = read_live_map_id_301(g_csm_main_base);
        bool latch_matches = false;
        float latch_zenith = applied_zenith;
        {
            std::lock_guard<std::mutex> lk(s_csm_latch_mu);
            const float dot = tgt_dir[0] * s_csm_latch.dir[0] +
                              tgt_dir[1] * s_csm_latch.dir[1] +
                              tgt_dir[2] * s_csm_latch.dir[2];
            latch_matches = s_csm_latch.valid &&
                            (cache_man == 0 || s_csm_latch.cache_man == cache_man) &&
                            s_csm_latch.map_id == cur_map_id &&
                            std::fabs(min_p - s_csm_latch.min_pitch) <= 0.05f &&
                            dot >= kLatchCos;
            if (latch_matches) {
                latch_zenith = s_csm_latch.zenith;
            }
        }
        out_elev_deg = latch_matches ? (90.0f - latch_zenith) : applied;
        return true;
    }
    if (cfg.csm_true_sun_angle) {
        float sun_vec[3] = {};
        bool have_sun = read_light_man_sun_travel_301(g_csm_main_base, sun_vec);
        if (!have_sun && snap.valid) {
            sun_vec[0] = -snap.sun_dir_ws[0];
            sun_vec[1] = -snap.sun_dir_ws[1];
            sun_vec[2] = -snap.sun_dir_ws[2];
            have_sun = true;
        }
        if (have_sun &&
            std::isfinite(sun_vec[0]) && std::isfinite(sun_vec[1]) && std::isfinite(sun_vec[2])) {
            const float horiz = std::hypot(sun_vec[0], sun_vec[2]);
            if (horiz >= 1e-4f || std::fabs(sun_vec[1]) >= 1e-4f) {
                const float true_pitch = std::atan2(std::fabs(sun_vec[1]), horiz) * kRadToDeg;
                out_elev_deg = std::clamp(true_pitch, min_p, 85.0f);
                return true;
            }
        }
        out_elev_deg = s_active_sun_elev_deg.load(std::memory_order_relaxed);
        return true;
    }
    return false;
}

float csm_low_elev_bias_comp(float max_comp, uint64_t cache_man = 0) {
    const auto cfg = nxrt::extras::world_override_live();
    const auto dbg = nxrt::extras::pbr_debug_live();
    float elev_deg = 45.0f;
    if (!resolve_active_csm_elev_deg_301(cfg, dbg, cache_man, elev_deg)) return 1.0f;
    elev_deg = std::clamp(elev_deg, 12.0f, 85.0f);
    const float s = (std::max)(std::sin(elev_deg * kDegToRad), 0.25f);
    return std::clamp(0.55f / s, 1.0f, max_comp);
}

struct LightManDirOverrideGuard {
    uint64_t light_man = 0;
    float orig_272[3] = {};
    float orig_400[3] = {};
    bool active = false;

    explicit LightManDirOverrideGuard(uint64_t main_base) {
        if (!main_base || !nxrt::extras::pbr_sim_sun_enabled()) return;
        const auto snap = nxrt::extras::pbr_light_snapshot();
        if (!snap.valid || !snap.sun_simulated) return;
        auto read_u64 = [](uint64_t addr, uint64_t& out) -> bool {
            if (addr < 0x10000ull || !nxrt::mem::is_mapped(addr, 8)) return false;
            std::memcpy(&out, reinterpret_cast<const void*>(addr), 8);
            return true;
        };
        uint64_t ctx = 0;
        if (!read_u64(main_base + 0x11c4090ull, ctx) || !ctx) return;
        uint64_t lm = 0;
        if (!read_u64(ctx + 1456ull, lm) || lm < 0x10000ull) return;
        if (!nxrt::mem::is_mapped(lm, 448)) return;

        auto fin3 = [](const float v[3]) {
            return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
        };
        if (!fin3(snap.sun_dir_ws)) return;

        std::memcpy(orig_272, reinterpret_cast<const void*>(lm + 272ull), sizeof orig_272);
        std::memcpy(orig_400, reinterpret_cast<const void*>(lm + 400ull), sizeof orig_400);

        const float sun_travel[3] = {
            -snap.sun_dir_ws[0],
            -snap.sun_dir_ws[1],
            -snap.sun_dir_ws[2],
        };
        // DrLightMan+272 (sun_travel) and +400 (dir0_travel) are travel vectors (-dir_ws).
        // Leave +336 (camera-relative anime character key light) untouched.
        std::memcpy(reinterpret_cast<void*>(lm + 272ull), sun_travel, sizeof sun_travel);
        std::memcpy(reinterpret_cast<void*>(lm + 400ull), sun_travel, sizeof sun_travel);
        light_man = lm;
        active = true;
    }

    ~LightManDirOverrideGuard() {
        if (!active || !light_man) return;
        std::memcpy(reinterpret_cast<void*>(light_man + 272ull), orig_272, sizeof orig_272);
        std::memcpy(reinterpret_cast<void*>(light_man + 400ull), orig_400, sizeof orig_400);
    }

    LightManDirOverrideGuard(const LightManDirOverrideGuard&) = delete;
    LightManDirOverrideGuard& operator=(const LightManDirOverrideGuard&) = delete;
};

void csm_scale_res(::Ctx* c, int cascade_idx) {
    if (!c) return;
    static std::atomic<bool> s_csm_casc3_dirty{false};
    const bool restore_casc3 = cascade_idx == 2 && s_csm_casc3_dirty.load(std::memory_order_relaxed);
    if (!nxrt::extras::world_csm_enabled() && !restore_casc3) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) {
        if (cascade_idx == 2 && c->x[19] && nxrt::mem::is_mapped(c->x[19] + 0x18d34ull, 4)) {
            uint32_t cur3 = 0;
            std::memcpy(&cur3, reinterpret_cast<const void*>(c->x[19] + 0x18d34ull), 4);
            if (cur3 != 256u) {
                const uint32_t v = 256u;
                std::memcpy(reinterpret_cast<void*>(c->x[19] + 0x18d34ull), &v, 4);
                c->x[23] = 1u;
            }
            s_csm_casc3_dirty.store(false, std::memory_order_relaxed);
        }
        return;
    }
    const uint32_t orig = static_cast<uint32_t>(c->x[8]);
    if (orig < 64u || orig > 2048u) return;
    const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
    uint32_t scaled = static_cast<uint32_t>(std::lround(static_cast<float>(orig) * rs));
    scaled = (scaled + 31u) & ~63u;
    scaled = std::clamp(scaled, 256u, 4096u);
    c->x[8] = scaled;

    if (cascade_idx == 2 && c->x[19] && nxrt::mem::is_mapped(c->x[19] + 0x18d34ull, 4)) {
        uint32_t cur3 = 0;
        std::memcpy(&cur3, reinterpret_cast<const void*>(c->x[19] + 0x18d34ull), 4);
        uint32_t tgt3 = static_cast<uint32_t>(std::lround(256.0f * rs));
        tgt3 = std::clamp((tgt3 + 31u) & ~63u, 256u, 1024u);
        if (cur3 != tgt3) {
            std::memcpy(reinterpret_cast<void*>(c->x[19] + 0x18d34ull), &tgt3, 4);
            c->x[23] = 1u;
        }
        if (tgt3 != 256u) s_csm_casc3_dirty.store(true, std::memory_order_relaxed);
    }

    static std::atomic<uint32_t> s_last_logged_res{0};
    if (cascade_idx == 0 && s_last_logged_res.exchange(scaled, std::memory_order_relaxed) != scaled) {
        NXLOG_I("xc2-csm", "CSM cascade resolution live override: %u -> %u (%.2fx, dist=%.2fx, dbias=%.2fx, nbias=%.2f)",
                orig, scaled, rs, cfg.csm_dist_scale, cfg.csm_depth_bias, cfg.csm_normal_bias);
    }
}

void csm_scale_dist(::Ctx* c, int cascade_idx) {
    if (!c || !nxrt::extras::world_csm_enabled()) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) return;
    const float d = c->v[0].f[0];
    if (!std::isfinite(d) || d <= 0.1f || d > 10000.0f) return;
    const float ds = nxrt::extras::clamp_shadow_dist(cfg.csm_dist_scale);
    // C0 (16m) & C1 (80m) take full dist scale to push out near/mid cascade pop-in;
    // C2 (434m) uses gentler half-slope scaling so distant draw calls do not tank FPS.
    const float eff = (cascade_idx == 2) ? (1.0f + (ds - 1.0f) * 0.5f) : ds;
    c->v[0].f[0] = d * eff;
    static std::atomic<int> s_last_range_dm[3] = {-1, -1, -1};   // decimetres, so tiny jitter is not logged
    const int range_dm = static_cast<int>(d * eff * 10.0f);
    if (s_last_range_dm[cascade_idx].exchange(range_dm, std::memory_order_relaxed) != range_dm) {
        NXLOG_I("xc2-csm", "shadow cascade %d range: %.1f m -> %.1f m (%.2fx)", cascade_idx, d, d * eff, ds);
    }
}

void csm_scale_bias(::Ctx* c, float floor_bias) {
    if (!c || !nxrt::extras::world_csm_enabled()) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) return;
    uint32_t bits = static_cast<uint32_t>(c->x[8]);
    float orig_bias = 0.0f;
    std::memcpy(&orig_bias, &bits, 4);
    if (!std::isfinite(orig_bias) || orig_bias <= 0.0f) return;
    const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
    const float ds = nxrt::extras::clamp_shadow_dist(cfg.csm_dist_scale);
    const float bs = std::clamp(cfg.csm_depth_bias, 0.25f, 3.0f);
    const float d32_mul = cfg.csm_d32_depth ? 0.65f : 1.0f;
    const float d32_floor = cfg.csm_d32_depth ? (floor_bias * 0.4f) : floor_bias;
    const float new_bias = (std::max)(d32_floor, orig_bias * (ds / rs) * bs * d32_mul * csm_low_elev_bias_comp(1.85f, c->x[19]));
    std::memcpy(&bits, &new_bias, 4);
    c->x[8] = bits;
}

void csm_maybe_resize_char_shadow_rt(::Ctx* c, uint64_t obj, bool enable, float res_scale) {
    if (!c || !obj || !g_csm_main_base) return;
    if (!nxrt::mem::is_mapped(obj + 64ull, 8)) return;
    uint64_t rt = 0;
    std::memcpy(&rt, reinterpret_cast<const void*>(obj + 64ull), 8);
    if (!rt || !nxrt::mem::is_mapped(rt + 2160ull, 12)) return;

    float cur_sz = 0.0f;
    uint16_t sz_enum = 0;
    std::memcpy(&cur_sz, reinterpret_cast<const void*>(rt + 2160ull), 4);
    std::memcpy(&sz_enum, reinterpret_cast<const void*>(rt + 2170ull), 2);
    static constexpr float kVanillaSizeTbl[6] = {128.0f, 256.0f, 512.0f, 1024.0f, 1536.0f, 2048.0f};
    if (sz_enum < 1 || sz_enum > 6) return;
    const float vanilla_sz = kVanillaSizeTbl[sz_enum - 1];
    float target_sz = vanilla_sz;
    if (enable) {
        uint32_t scaled = static_cast<uint32_t>(std::lround(vanilla_sz * nxrt::extras::clamp_shadow_res(res_scale)));
        scaled = std::clamp((scaled + 31u) & ~63u, 256u, 4096u);
        target_sz = static_cast<float>(scaled);
    }
    if (std::fabs(cur_sz - target_sz) < 0.5f) return;

    auto fn_destroy = nxrt::fn_lookup(g_csm_main_base + 0x8df5a0ull);
    auto fn_create = nxrt::fn_lookup(g_csm_main_base + 0x8df5b0ull);
    if (!fn_destroy || !fn_create) return;
    if (!nxrt::mem::is_mapped(g_csm_main_base + 0xe70970ull, 8)) return;
    uint64_t fmt_ptr = 0;
    std::memcpy(&fmt_ptr, reinterpret_cast<const void*>(g_csm_main_base + 0xe70970ull), 8);
    if (!fmt_ptr || !nxrt::mem::is_mapped(fmt_ptr, 4)) return;
    uint32_t fmt = 0;
    std::memcpy(&fmt, reinterpret_cast<const void*>(fmt_ptr), 4);

    ::Ctx saved = *c;
    c->x[0] = rt;
    fn_destroy(c);
    *c = saved;
    c->x[0] = rt;
    c->x[1] = fmt;
    c->x[2] = 0;
    c->x[3] = 0;
    c->v[0].f[0] = target_sz;
    c->v[1].f[0] = target_sz;
    fn_create(c);
    *c = saved;
    std::memcpy(reinterpret_cast<void*>(rt + 2160ull), &target_sz, 4);
    NXLOG_I("xc2-csm", "DrPixlShadowObjDir (character/dynamic shadow) live resize: %.0f -> %.0f", cur_sz, target_sz);
}

void compute_sim_sun_dir_301(float tod, float azim_offset_deg, float min_pitch_deg, float out_dir[3]) {
    float t = std::fmod(tod, 1.0f);
    if (t < 0.0f) t += 1.0f;
    const float hour = t * 24.0f;

    auto smoothstep_h = [](float e0, float e1, float x) -> float {
        const float v = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return v * v * (3.0f - 2.0f * v);
    };
    auto eval_day = [](float h, float& lx, float& ly, float& lz) {
        const float u = std::clamp((h - 5.25f) / 14.0f, 0.0f, 1.0f);
        const float theta = u * 3.14159265f;
        const float tilt = 24.0f * kDegToRad;
        lx = std::cos(theta);
        ly = (std::max)(std::sin(theta) * std::cos(tilt), 0.0f);
        lz = std::sin(theta) * std::sin(tilt);
    };
    auto eval_night = [](float h, float& lx, float& ly, float& lz) {
        const float night_h = (h >= 18.75f) ? (h - 18.75f) : (h + 5.25f);
        const float u = std::clamp(night_h / 11.0f, 0.0f, 1.0f);
        const float theta = u * 3.14159265f;
        const float tilt = 32.0f * kDegToRad;
        lx = -std::cos(theta);
        ly = (std::max)(std::sin(theta) * std::cos(tilt), 0.0f);
        lz = -std::sin(theta) * std::sin(tilt);
    };

    float lx = 0.0f, ly = 1.0f, lz = 0.0f;
    bool is_night = false;
    if (hour >= 5.25f && hour < 5.75f) {
        float nx = 0.0f, ny = 1.0f, nz = 0.0f, dx = 0.0f, dy = 1.0f, dz = 0.0f;
        eval_night(hour, nx, ny, nz);
        eval_day(hour, dx, dy, dz);
        const float w = smoothstep_h(5.25f, 5.75f, hour);
        lx = nx + (dx - nx) * w;
        ly = ny + (dy - ny) * w;
        lz = nz + (dz - nz) * w;
        is_night = (w < 0.5f);
    } else if (hour >= 5.75f && hour < 18.75f) {
        eval_day(hour, lx, ly, lz);
    } else if (hour >= 18.75f && hour < 19.25f) {
        float dx = 0.0f, dy = 1.0f, dz = 0.0f, nx = 0.0f, ny = 1.0f, nz = 0.0f;
        eval_day(hour, dx, dy, dz);
        eval_night(hour, nx, ny, nz);
        const float w = smoothstep_h(18.75f, 19.25f, hour);
        lx = dx + (nx - dx) * w;
        ly = dy + (ny - dy) * w;
        lz = dz + (nz - dz) * w;
        is_night = (w >= 0.5f);
    } else {
        eval_night(hour, lx, ly, lz);
        is_night = true;
    }

    const float base_azim = (143.0f + azim_offset_deg) * kDegToRad;
    const float ca = std::cos(base_azim);
    const float sa = std::sin(base_azim);
    const float rx = lx * ca - lz * sa;
    const float ry = (std::max)(ly, 0.0f);
    const float rz = lx * sa + lz * ca;

    const float horiz = std::hypot(rx, rz);
    float hx = 1.0f, hz = 0.0f;
    if (horiz > 1e-5f) {
        hx = rx / horiz;
        hz = rz / horiz;
    }
    const float raw_elev = std::atan2(ry, horiz);
    const float min_deg = is_night ? (std::max)(std::clamp(min_pitch_deg, 10.0f, 75.0f), 15.0f)
                                   : std::clamp(min_pitch_deg, 10.0f, 75.0f);
    const float pitch = std::clamp(raw_elev, min_deg * kDegToRad, 85.0f * kDegToRad);
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    const float ox = cp * hx;
    const float oy = sp;
    const float oz = cp * hz;
    const float len = std::sqrt(ox * ox + oy * oy + oz * oz);
    const float inv = (len > 1e-5f) ? (1.0f / len) : 1.0f;
    out_dir[0] = ox * inv;
    out_dir[1] = oy * inv;
    out_dir[2] = oz * inv;
}

void sample_xc2_light_snapshot_301(uint64_t main_base) {
    if (!nxrt::extras::pbr_lighting_enabled() && !nxrt::extras::pbr_sim_sun_enabled()) return;
    // One-time: the official toon gradient LUTs go from the player's own bf2 archive to the PBR composite (XC2 toon_grad).
    xc2::toon_grad::ensure_loaded();
    auto read_t = [](uint64_t addr, auto& out) -> bool {
        if (addr < 0x10000ull || addr > (UINT64_MAX - sizeof(out))) return false;
        if (!nxrt::mem::is_mapped(addr, sizeof(out))) return false;
        std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(out));
        return true;
    };
    {
        float v_mat[16] = {}, vp_mat[16] = {};
        if (read_t(main_base + 0x11a9a60ull, v_mat) && read_t(main_base + 0x11a9ae0ull, vp_mat)) {
            nxrt::extras::pbr_set_camera_matrices(v_mat, vp_mat);
        }
    }
    auto norm3 = [](const float v[3], float out[3], float sign) -> bool {
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
        const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (len < 1e-5f) return false;
        const float inv = sign / len;
        out[0] = v[0] * inv;
        out[1] = v[1] * inv;
        out[2] = v[2] * inv;
        return true;
    };
    auto finite3 = [](const float v[3]) -> bool {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
               std::fabs(v[0]) < 1e6f && std::fabs(v[1]) < 1e6f && std::fabs(v[2]) < 1e6f;
    };

    uint64_t ctx = 0;
    if (!read_t(main_base + 0x11c4090ull, ctx) || !ctx) return;
    uint64_t light_man = 0;
    if (!read_t(ctx + 1456ull, light_man) || !light_man) return;

    // Verify core DrLightMan span is mapped before reading fields.
    if (light_man < 0x10000ull || !nxrt::mem::is_mapped(light_man, 448)) return;

    nxrt::extras::PbrLightSnapshot snap{};

    float sun_travel[3] = {}, sun_col[3] = {}, amb_col[3] = {}, char_travel[3] = {};
    float sun_int = 0.0f;
    int32_t dir_count = 0;
    if (!read_t(light_man + 272ull, sun_travel) ||
        !read_t(light_man + 288ull, sun_col) ||
        !read_t(light_man + 300ull, amb_col) ||
        !read_t(light_man + 336ull, char_travel) ||
        !read_t(light_man + 352ull, sun_int) ||
        !read_t(light_man + 360ull, dir_count)) {
        return;
    }

    if (!norm3(sun_travel, snap.sun_dir_ws, -1.0f)) {
        snap.sun_dir_ws[0] = 0.0f; snap.sun_dir_ws[1] = 1.0f; snap.sun_dir_ws[2] = 0.0f;
    }
    if (finite3(sun_col)) {
        snap.sun_color[0] = (std::max)(0.0f, sun_col[0]);
        snap.sun_color[1] = (std::max)(0.0f, sun_col[1]);
        snap.sun_color[2] = (std::max)(0.0f, sun_col[2]);
    }
    snap.sun_intensity = std::isfinite(sun_int) ? (std::max)(0.0f, sun_int) : 0.0f;

    float tod = -1.0f;
    if (read_t(ctx + 7520ull, tod) && std::isfinite(tod) && tod >= 0.0f && tod <= 2.0f) {
        tod = std::fmod(tod, 1.0f);
        if (tod < 0.0f) tod += 1.0f;
        snap.has_time_of_day = true;
        snap.time_of_day = tod;
    }

    const float raw_sun_luma = 0.2126f * snap.sun_color[0] + 0.7152f * snap.sun_color[1] + 0.0722f * snap.sun_color[2];
    const float raw_sun_intensity = snap.sun_intensity;

    const auto wcfg = nxrt::extras::world_override_live();
    const auto dbg_cfg = nxrt::extras::pbr_debug_live();
    if (dbg_cfg.sim_sun_arc && snap.has_time_of_day) {
        if (is_sim_sun_allowed_301(main_base, dir_count, raw_sun_intensity, raw_sun_luma)) {
            const float min_pitch = wcfg.csm_enable ? wcfg.csm_min_sun_pitch : 12.0f;
            compute_sim_sun_dir_301(snap.time_of_day, dbg_cfg.sim_sun_azim_offset, min_pitch, snap.sun_dir_ws);
            snap.sun_simulated = true;
        }
    }

    if (finite3(amb_col)) {
        snap.ambient_color[0] = (std::max)(0.0f, amb_col[0]);
        snap.ambient_color[1] = (std::max)(0.0f, amb_col[1]);
        snap.ambient_color[2] = (std::max)(0.0f, amb_col[2]);
    }
    if (!norm3(char_travel, snap.char_dir_ws, -1.0f)) {
        snap.char_dir_ws[0] = snap.sun_dir_ws[0];
        snap.char_dir_ws[1] = snap.sun_dir_ws[1];
        snap.char_dir_ws[2] = snap.sun_dir_ws[2];
    }

    if (dir_count >= 2) {
        float sec_col[3] = {}, sec_travel[3] = {};
        if (read_t(light_man + 376ull, sec_col) && read_t(light_man + 416ull, sec_travel) &&
            finite3(sec_col) && norm3(sec_travel, snap.sec_dir_ws, -1.0f)) {
            snap.has_secondary_dir = true;
            snap.sec_color[0] = (std::max)(0.0f, sec_col[0]);
            snap.sec_color[1] = (std::max)(0.0f, sec_col[1]);
            snap.sec_color[2] = (std::max)(0.0f, sec_col[2]);
        }
    }

    float cam_pos[3] = {};
    const bool have_cam = read_t(main_base + 0x11a9b20ull, cam_pos) && finite3(cam_pos);

    auto smoothstep_f = [](float e0, float e1, float x) -> float {
        const float v = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return v * v * (3.0f - 2.0f * v);
    };
    const float sun_luma = raw_sun_luma;
    const float raw_sun_weight = smoothstep_f(0.02f, 0.35f, raw_sun_intensity) *
                                 smoothstep_f(0.08f, 0.65f, sun_luma);

    {
        static std::mutex s_smooth_mu;
        static struct {
            bool initialized = false;
            std::chrono::steady_clock::time_point last_tp{};
            bool prev_has_tod = false;
            float prev_tod = 0.0f;
            bool prev_sim = false;
            bool prev_have_cam = false;
            float prev_cam_pos[3] = {};
            float sun_weight = 0.0f;
            float sun_intensity = 0.0f;
            float sun_color[3] = {1.0f, 1.0f, 1.0f};
            float sun_dir_ws[3] = {0.0f, 1.0f, 0.0f};
        } s_smooth;

        const auto now_tp = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lk(s_smooth_mu);
        const float dt = s_smooth.initialized
            ? std::chrono::duration<float>(now_tp - s_smooth.last_tp).count()
            : 0.0f;

        if (s_smooth.initialized && dt < 1e-4f) {
            snap.sun_weight = s_smooth.sun_weight;
            snap.sun_intensity = s_smooth.sun_intensity;
            for (int i = 0; i < 3; ++i) {
                snap.sun_color[i] = s_smooth.sun_color[i];
                snap.sun_dir_ws[i] = s_smooth.sun_dir_ws[i];
            }
        } else {
            bool hard_reset = !s_smooth.initialized || (wcfg.sun_smooth_time <= 0.01f) || (dt > 0.5f);
            if (!hard_reset && snap.has_time_of_day && s_smooth.prev_has_tod) {
                float tod_delta = std::fabs(snap.time_of_day - s_smooth.prev_tod);
                if (tod_delta > 0.5f) tod_delta = 1.0f - tod_delta;
                if (tod_delta > 0.04f) {
                    hard_reset = true;
                }
            }
            if (!hard_reset && have_cam && s_smooth.prev_have_cam) {
                const float dx = cam_pos[0] - s_smooth.prev_cam_pos[0];
                const float dy = cam_pos[1] - s_smooth.prev_cam_pos[1];
                const float dz = cam_pos[2] - s_smooth.prev_cam_pos[2];
                if (dx * dx + dy * dy + dz * dz > 50.0f * 50.0f) {
                    hard_reset = true;
                }
            }

            if (hard_reset) {
                s_smooth.initialized = true;
                s_smooth.sun_weight = raw_sun_weight;
                s_smooth.sun_intensity = snap.sun_intensity;
                for (int i = 0; i < 3; ++i) {
                    s_smooth.sun_color[i] = snap.sun_color[i];
                    s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                }
            } else {
                float tau_w = std::clamp(wcfg.sun_smooth_time, 0.05f, 4.0f);
                float tau_dir = (std::max)(0.25f, tau_w * 0.5f);
                if (snap.has_time_of_day && s_smooth.prev_has_tod) {
                    float tod_delta = std::fabs(snap.time_of_day - s_smooth.prev_tod);
                    if (tod_delta > 0.5f) tod_delta = 1.0f - tod_delta;
                    if (tod_delta > 0.04f || (dt > 1e-4f && (tod_delta / dt) > 0.03f)) {
                        tau_w = (std::min)(tau_w, 0.12f);
                        tau_dir = (std::min)(tau_dir, 0.12f);
                    }
                }
                if (snap.sun_simulated != s_smooth.prev_sim) {
                    tau_w = (std::min)(tau_w, 0.12f);
                    tau_dir = (std::min)(tau_dir, 0.12f);
                }

                const float dt_clamped = std::clamp(dt, 1e-4f, 0.1f);
                const float alpha_w = 1.0f - std::exp(-dt_clamped / tau_w);
                const float alpha_dir = 1.0f - std::exp(-dt_clamped / tau_dir);

                s_smooth.sun_weight += (raw_sun_weight - s_smooth.sun_weight) * alpha_w;
                s_smooth.sun_intensity += (snap.sun_intensity - s_smooth.sun_intensity) * alpha_w;
                for (int i = 0; i < 3; ++i) {
                    s_smooth.sun_color[i] += (snap.sun_color[i] - s_smooth.sun_color[i]) * alpha_w;
                }

                const float dot = s_smooth.sun_dir_ws[0] * snap.sun_dir_ws[0] +
                                  s_smooth.sun_dir_ws[1] * snap.sun_dir_ws[1] +
                                  s_smooth.sun_dir_ws[2] * snap.sun_dir_ws[2];
                if (dot < -0.95f) {
                    for (int i = 0; i < 3; ++i) s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                } else {
                    float bx = s_smooth.sun_dir_ws[0] + (snap.sun_dir_ws[0] - s_smooth.sun_dir_ws[0]) * alpha_dir;
                    float by = s_smooth.sun_dir_ws[1] + (snap.sun_dir_ws[1] - s_smooth.sun_dir_ws[1]) * alpha_dir;
                    float bz = s_smooth.sun_dir_ws[2] + (snap.sun_dir_ws[2] - s_smooth.sun_dir_ws[2]) * alpha_dir;
                    const float blen = std::sqrt(bx * bx + by * by + bz * bz);
                    if (blen > 1e-5f) {
                        const float inv = 1.0f / blen;
                        s_smooth.sun_dir_ws[0] = bx * inv;
                        s_smooth.sun_dir_ws[1] = by * inv;
                        s_smooth.sun_dir_ws[2] = bz * inv;
                    } else {
                        for (int i = 0; i < 3; ++i) s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                    }
                }
            }

            s_smooth.last_tp = now_tp;
            s_smooth.prev_has_tod = snap.has_time_of_day;
            s_smooth.prev_tod = snap.time_of_day;
            s_smooth.prev_sim = snap.sun_simulated;
            s_smooth.prev_have_cam = have_cam;
            if (have_cam) {
                for (int i = 0; i < 3; ++i) s_smooth.prev_cam_pos[i] = cam_pos[i];
            }

            snap.sun_weight = s_smooth.sun_weight;
            snap.sun_intensity = s_smooth.sun_intensity;
            for (int i = 0; i < 3; ++i) {
                snap.sun_color[i] = s_smooth.sun_color[i];
                snap.sun_dir_ws[i] = s_smooth.sun_dir_ws[i];
            }
        }
    }
    snap.sun_active = (snap.sun_weight > 0.05f);

    struct RankedLight {
        nxrt::extras::PbrPointLight pt;
        float score = 0.0f;
    };
    RankedLight cands[512];
    uint32_t cand_count = 0;

    auto push_candidate = [&](const float pos[3], const float col[3], float rad) {
        if (!finite3(pos) || !finite3(col) || !std::isfinite(rad) || rad <= 0.05f || rad >= 5000.0f) return;
        const float r = (std::max)(0.0f, col[0]);
        const float g = (std::max)(0.0f, col[1]);
        const float b = (std::max)(0.0f, col[2]);
        const float max_c = (std::max)({r, g, b});
        if (max_c <= 1e-4f) return;
        ++snap.visible_point_lights;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        float score = luma * rad;
        if (have_cam) {
            const float dx = pos[0] - cam_pos[0];
            const float dy = pos[1] - cam_pos[1];
            const float dz = pos[2] - cam_pos[2];
            const float dist_sq = dx * dx + dy * dy + dz * dz;
            score = (luma * rad * rad) / (dist_sq + rad * rad + 1.0f);
        }
        if (cand_count < std::size(cands)) {
            RankedLight& rl = cands[cand_count++];
            rl.pt.pos_ws[0] = pos[0];
            rl.pt.pos_ws[1] = pos[1];
            rl.pt.pos_ws[2] = pos[2];
            rl.pt.radius = rad;
            rl.pt.color[0] = r;
            rl.pt.color[1] = g;
            rl.pt.color[2] = b;
            rl.pt.intensity = luma;
            rl.score = score;
        }
    };

    auto sample_deferred_collector = [&]() {
        uint64_t dr_draw = 0, dr_light_pass = 0, pos_collector = 0;
        if (!read_t(ctx + 128ull, dr_draw) || !dr_draw) return;
        if (!read_t(dr_draw + 24ull, dr_light_pass) || !dr_light_pass) return;
        if (!read_t(dr_light_pass + 80ull, pos_collector) || !pos_collector) return;

        int32_t raw_ring = -1;
        if (!read_t(main_base + 0x11c4f40ull, raw_ring) || raw_ring < 0 || raw_ring >= 4) return;

        uint64_t cam_man = 0, cam = 0;
        if (!read_t(ctx + 1448ull, cam_man) || !cam_man) return;
        if (!read_t(cam_man + 16ull, cam) || cam < 0x10000ull) return;
        if (!nxrt::mem::is_mapped(cam, 128)) return;

        float m0[3] = {}, m1[3] = {}, m2[3] = {}, tv[3] = {};
        if (!read_t(cam + 64ull, m0) ||
            !read_t(cam + 80ull, m1) ||
            !read_t(cam + 96ull, m2) ||
            !read_t(cam + 112ull, tv)) {
            return;
        }
        if (!finite3(m0) || !finite3(m1) || !finite3(m2) || !finite3(tv)) return;
        auto len_sq_ok = [](const float v[3]) {
            const float ls = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
            return ls >= 0.5f && ls <= 2.0f;
        };
        if (!len_sq_ok(m0) || !len_sq_ok(m1) || !len_sq_ok(m2)) return;

        auto vs_to_ws = [&](const float v[3], float out[3]) {
            const float dx = v[0] - tv[0];
            const float dy = v[1] - tv[1];
            const float dz = v[2] - tv[2];
            out[0] = dx * m0[0] + dy * m0[1] + dz * m0[2];
            out[1] = dx * m1[0] + dy * m1[1] + dz * m1[2];
            out[2] = dx * m2[0] + dy * m2[1] + dz * m2[2];
        };

        auto ingest_light_buf = [&](uint64_t buf, uint32_t count, uint64_t stride) {
            if (buf < 0x10000ull || count == 0) return;
            if (!nxrt::mem::is_mapped(buf, static_cast<size_t>(count) * stride)) return;
            for (uint32_t i = 0; i < count; ++i) {
                const uint64_t entry = buf + static_cast<uint64_t>(i) * stride;
                float col[3] = {}, pos_vs[3] = {}, rad = 0.0f;
                if (!read_t(entry + 0ull, col) ||
                    !read_t(entry + 16ull, pos_vs) ||
                    !read_t(entry + 28ull, rad)) {
                    break;
                }
                ++snap.total_point_lights;
                if (!finite3(pos_vs)) continue;
                float pos[3] = {};
                vs_to_ws(pos_vs, pos);
                push_candidate(pos, col, rad);
            }
        };

        // 3.0.1 active path: ml::DrShdLgtClustered (DrMan+8008 == 1, DrShdLgtHybrid+24, double-buffered ring_idx & 1).
        uint32_t lgt_mode = 1u;
        read_t(ctx + 8008ull, lgt_mode);
        if (lgt_mode == 1u) {
            uint64_t clustered = 0;
            if (read_t(pos_collector + 24ull, clustered) && clustered >= 0x10000ull &&
                nxrt::mem::is_mapped(clustered, 0x6b0)) {
                const uint64_t dbl_ring = static_cast<uint64_t>(raw_ring & 1);
                uint32_t pt_count = 0, sp_count = 0;
                read_t(clustered + 368ull, pt_count);
                read_t(clustered + 372ull, sp_count);
                if (pt_count > 256u) pt_count = 256u;
                if (sp_count > 256u) sp_count = 256u;
                uint64_t pt_buf = 0, sp_buf = 0;
                read_t(clustered + 32ull + dbl_ring * 8ull, pt_buf);
                read_t(clustered + 88ull + dbl_ring * 8ull, sp_buf);
                ingest_light_buf(pt_buf, pt_count, 48ull);
                ingest_light_buf(sp_buf, sp_count, 64ull);
                if (snap.total_point_lights > 0) return;
            }
        }

        // Legacy fallback: ml::DrShdLgtTileBasedDr (DrShdLgtHybrid+32).
        uint64_t tiled = 0;
        if (!read_t(pos_collector + 32ull, tiled) || tiled < 0x10000ull) return;
        if (!nxrt::mem::is_mapped(tiled, 928)) return;
        uint32_t pt_count = 0, sp_count = 0;
        if (!read_t(tiled + 232ull, pt_count)) pt_count = 0;
        if (!read_t(tiled + 236ull, sp_count)) sp_count = 0;
        if (pt_count > 256u) pt_count = 256u;
        if (sp_count > 256u) sp_count = 256u;
        uint64_t pt_buf = 0, sp_buf = 0;
        read_t(tiled + 24ull + static_cast<uint64_t>(raw_ring) * 8ull, pt_buf);
        read_t(tiled + 80ull + static_cast<uint64_t>(raw_ring) * 8ull, sp_buf);
        ingest_light_buf(pt_buf, pt_count, 48ull);
        ingest_light_buf(sp_buf, sp_count, 64ull);
    };

    auto walk_list = [&](uint64_t head_off, uint32_t max_nodes, uint64_t col_off, uint64_t rad_off) {
        uint64_t node = 0;
        if (!read_t(light_man + head_off, node)) return;
        for (uint32_t i = 0; i < max_nodes && node >= 0x10000ull; ++i) {
            if (!nxrt::mem::is_mapped(node, rad_off + 4ull)) break;
            ++snap.total_point_lights;
            uint64_t next = 0;
            uint32_t flags = 0;
            float pos[3] = {}, col[3] = {}, rad = 0.0f;
            if (!read_t(node + 16ull, next) ||
                !read_t(node + 28ull, flags) ||
                !read_t(node + 112ull, pos) ||
                !read_t(node + col_off, col) ||
                !read_t(node + rad_off, rad)) {
                break;
            }
            if ((flags & 0x40800001u) == 0u) {
                push_candidate(pos, col, rad);
            }
            if (next == node) break;
            node = next;
        }
    };

    sample_deferred_collector();
    if (snap.total_point_lights == 0) {
        walk_list(32ull, 256u, 144ull, 156ull);  // DrPointLight list (0xc0 stride)
        walk_list(48ull, 128u, 176ull, 192ull);  // DrSpotLight list (0xf0 stride)
    }

    if (cand_count > nxrt::extras::PbrLightSnapshot::kMaxPointLights) {
        std::partial_sort(cands, cands + nxrt::extras::PbrLightSnapshot::kMaxPointLights, cands + cand_count,
                          [](const RankedLight& a, const RankedLight& b) { return a.score > b.score; });
    } else if (cand_count > 1) {
        std::sort(cands, cands + cand_count,
                  [](const RankedLight& a, const RankedLight& b) { return a.score > b.score; });
    }
    snap.point_light_count = (std::min)(cand_count, nxrt::extras::PbrLightSnapshot::kMaxPointLights);
    for (uint32_t i = 0; i < snap.point_light_count; ++i) {
        snap.point_lights[i] = cands[i].pt;
    }

    snap.valid = true;
    nxrt::extras::pbr_set_light_snapshot(snap);

    static std::mutex s_log_mu;
    static struct {
        bool initialized = false;
        int last_sun_flag = -1;
        bool last_has_sec = false;
        float last_sun_dir[3] = {0.0f, 1.0f, 0.0f};
        float last_sec_dir[3] = {0.0f, 1.0f, 0.0f};
        float last_sun_col[3] = {0.0f, 0.0f, 0.0f};
        int64_t last_log_ms = 0;
    } s_log;

    const int sun_flag = snap.sun_active ? 1 : 0;
    bool should_log = false;
    {
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard<std::mutex> lk(s_log_mu);
        const bool first = !s_log.initialized;
        const bool sun_flipped = (s_log.last_sun_flag != sun_flag);
        const float sun_dot = snap.sun_dir_ws[0] * s_log.last_sun_dir[0] +
                              snap.sun_dir_ws[1] * s_log.last_sun_dir[1] +
                              snap.sun_dir_ws[2] * s_log.last_sun_dir[2];
        const bool sun_dir_changed = (sun_dot < 0.9994f);
        bool sec_dir_changed = (snap.has_secondary_dir != s_log.last_has_sec);
        if (snap.has_secondary_dir && s_log.last_has_sec) {
            const float sec_dot = snap.sec_dir_ws[0] * s_log.last_sec_dir[0] +
                                  snap.sec_dir_ws[1] * s_log.last_sec_dir[1] +
                                  snap.sec_dir_ws[2] * s_log.last_sec_dir[2];
            if (sec_dot < 0.9994f) sec_dir_changed = true;
        }
        const bool col_changed =
            (std::fabs(snap.sun_color[0] - s_log.last_sun_col[0]) > 0.25f) ||
            (std::fabs(snap.sun_color[1] - s_log.last_sun_col[1]) > 0.25f) ||
            (std::fabs(snap.sun_color[2] - s_log.last_sun_col[2]) > 0.25f);
        const int64_t elapsed = now_ms - s_log.last_log_ms;
        if (first || sun_flipped || elapsed >= 10000 ||
            ((sun_dir_changed || sec_dir_changed || col_changed) && elapsed >= 1000)) {
            should_log = true;
            s_log.initialized = true;
            s_log.last_sun_flag = sun_flag;
            s_log.last_has_sec = snap.has_secondary_dir;
            for (int i = 0; i < 3; ++i) {
                s_log.last_sun_dir[i] = snap.sun_dir_ws[i];
                s_log.last_sec_dir[i] = snap.sec_dir_ws[i];
                s_log.last_sun_col[i] = snap.sun_color[i];
            }
            s_log.last_log_ms = now_ms;
        }
    }

    if (should_log) {
        const int tod_mins = snap.has_time_of_day ? (static_cast<int>(snap.time_of_day * 1440.0f) % 1440) : 0;
        const int tod_hh = tod_mins / 60;
        const int tod_mm = tod_mins % 60;
        const float tod_raw = snap.has_time_of_day ? snap.time_of_day : -1.0f;
        const int sim_flag = snap.sun_simulated ? 1 : 0;
        if (snap.has_secondary_dir) {
            NXLOG_I("xc2-light",
                    "snapshot: sun=%d w=%.2f dc=%d tod=%02d:%02d(%.3f) sim=%d dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f "
                    "amb=(%.2f,%.2f,%.2f) chr=(%.2f,%.2f,%.2f) sec=(%.2f,%.2f,%.2f) "
                    "scol=(%.2f,%.2f,%.2f) pts=%u/%u/%u",
                    sun_flag, snap.sun_weight, dir_count, tod_hh, tod_mm, tod_raw, sim_flag,
                    snap.sun_dir_ws[0], snap.sun_dir_ws[1], snap.sun_dir_ws[2],
                    snap.sun_color[0], snap.sun_color[1], snap.sun_color[2], snap.sun_intensity,
                    snap.ambient_color[0], snap.ambient_color[1], snap.ambient_color[2],
                    snap.char_dir_ws[0], snap.char_dir_ws[1], snap.char_dir_ws[2],
                    snap.sec_dir_ws[0], snap.sec_dir_ws[1], snap.sec_dir_ws[2],
                    snap.sec_color[0], snap.sec_color[1], snap.sec_color[2],
                    snap.point_light_count, snap.visible_point_lights, snap.total_point_lights);
        } else {
            NXLOG_I("xc2-light",
                    "snapshot: sun=%d w=%.2f dc=%d tod=%02d:%02d(%.3f) sim=%d dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f "
                    "amb=(%.2f,%.2f,%.2f) chr=(%.2f,%.2f,%.2f) pts=%u/%u/%u",
                    sun_flag, snap.sun_weight, dir_count, tod_hh, tod_mm, tod_raw, sim_flag,
                    snap.sun_dir_ws[0], snap.sun_dir_ws[1], snap.sun_dir_ws[2],
                    snap.sun_color[0], snap.sun_color[1], snap.sun_color[2], snap.sun_intensity,
                    snap.ambient_color[0], snap.ambient_color[1], snap.ambient_color[2],
                    snap.char_dir_ws[0], snap.char_dir_ws[1], snap.char_dir_ws[2],
                    snap.point_light_count, snap.visible_point_lights, snap.total_point_lights);
        }

        uint64_t dl_node = 0;
        if (read_t(light_man + 16ull, dl_node)) {
            for (uint32_t i = 0; i < 6u && dl_node >= 0x10000ull; ++i) {
                if (!nxrt::mem::is_mapped(dl_node, 152ull)) break;
                uint64_t next = 0;
                uint32_t flags = 0;
                float dl_dir[3] = {}, dl_col[3] = {}, dl_int = 0.0f;
                if (!read_t(dl_node + 16ull, next) ||
                    !read_t(dl_node + 28ull, flags) ||
                    !read_t(dl_node + 112ull, dl_dir) ||
                    !read_t(dl_node + 128ull, dl_col) ||
                    !read_t(dl_node + 144ull, dl_int)) {
                    break;
                }
                NXLOG_I("xc2-light",
                        "dir_list[%u]: fl=0x%x dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f",
                        i, flags, dl_dir[0], dl_dir[1], dl_dir[2],
                        dl_col[0], dl_col[1], dl_col[2], dl_int);
                if (next == dl_node) break;
                dl_node = next;
            }
        }
    }
}

}  // namespace

void arm_301(uint64_t main_base) {
    static std::atomic<bool> s_armed{false};
    if (s_armed.exchange(true, std::memory_order_relaxed)) return;
    g_csm_main_base = main_base;

    // Cascade 0/1/2 resolution, split distances (env[908/912/916] = 16/80/434m), and per-cascade depth bias in DrPixlShadowCacheMan::update (0x7100845f20)
    nxrt::hook_add_inline(main_base + 0x846078ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 0); });
    nxrt::hook_add_inline(main_base + 0x846158ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 1); });
    nxrt::hook_add_inline(main_base + 0x846244ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 2); });

    nxrt::hook_add_inline(main_base + 0x84609cull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 0); });
    nxrt::hook_add_inline(main_base + 0x846180ull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 1); });
    nxrt::hook_add_inline(main_base + 0x84626cull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 2); });

    nxrt::hook_add_inline(main_base + 0x84610cull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 2.5e-5f); });
    nxrt::hook_add_inline(main_base + 0x8461f8ull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 1.2e-4f); });
    nxrt::hook_add_inline(main_base + 0x8462ccull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 5.0e-4f); });

    // DrPixlShadowCacheMan::update (0x7100845f20): override baked overhead env[892] shadow pitch with true or simulated sun elevation
    nxrt::hook_add_inline(main_base + 0x8463a8ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        const uint64_t cache_man = c->x[19];
        if (!nxrt::extras::world_csm_enabled()) {
            s_active_sun_elev_deg.store(45.0f, std::memory_order_relaxed);
            clear_csm_latch_and_rebuild(cache_man);
            return;
        }
        const auto cfg = nxrt::extras::world_override_live();
        const auto dbg = nxrt::extras::pbr_debug_live();

        if (!cfg.csm_enable || (!cfg.csm_true_sun_angle && !dbg.sim_sun_arc)) {
            s_active_sun_elev_deg.store(45.0f, std::memory_order_relaxed);
            clear_csm_latch_and_rebuild(cache_man);
            return;
        }
        const float orig_zenith = c->v[2].f[0];
        float sx = c->v[0].f[0];
        float sz = c->v[1].f[0];
        float sy = 0.0f;
        bool use_sim = false;
        if (dbg.sim_sun_arc) {
            const auto snap = nxrt::extras::pbr_light_snapshot();
            if (snap.valid && snap.sun_simulated) {
                sx = -snap.sun_dir_ws[0];
                sy = -snap.sun_dir_ws[1];
                sz = -snap.sun_dir_ws[2];
                use_sim = true;
            }
        }
        if (!use_sim) {
            clear_csm_latch_and_rebuild(cache_man);
            if (!cfg.csm_true_sun_angle) {
                s_active_sun_elev_deg.store(45.0f, std::memory_order_relaxed);
                return;
            }
            const uint64_t sun_ptr = c->x[8];
            if (!sun_ptr || !nxrt::mem::is_mapped(sun_ptr + 272ull, 12)) return;
            std::memcpy(&sy, reinterpret_cast<const void*>(sun_ptr + 276ull), 4);
        }
        if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return;
        const float horiz = std::hypot(sx, sz);
        if (horiz < 1e-4f && std::fabs(sy) < 1e-4f) return;
        const float true_pitch = std::atan2(std::fabs(sy), horiz) * kRadToDeg;
        const float min_p = std::clamp(cfg.csm_min_sun_pitch, 10.0f, 75.0f);
        const float applied = std::clamp(true_pitch, min_p, 85.0f);
        // env[892] is zenith angle (y = -cos(theta), xz = sin(theta)*horiz)
        const float applied_zenith = 90.0f - applied;

        float out_sx = sx;
        float out_sz = sz;
        float out_zenith = applied_zenith;
        if (use_sim) {
            float tgt_dir[3] = {};
            compute_csm_target_dir(sx, sz, horiz, applied_zenith, tgt_dir);
            const float kLatchCos = std::cos(kCsmLatchStepDeg * kDegToRad);
            const uint32_t cur_map_id = read_live_map_id_301(g_csm_main_base);
            bool did_relatch = false;
            {
                std::lock_guard<std::mutex> lk(s_csm_latch_mu);
                const float dot = tgt_dir[0] * s_csm_latch.dir[0] +
                                  tgt_dir[1] * s_csm_latch.dir[1] +
                                  tgt_dir[2] * s_csm_latch.dir[2];
                const bool need_relatch = !s_csm_latch.valid ||
                                          s_csm_latch.cache_man != cache_man ||
                                          s_csm_latch.map_id != cur_map_id ||
                                          std::fabs(min_p - s_csm_latch.min_pitch) > 0.05f ||
                                          dot < kLatchCos;
                did_relatch = need_relatch;
                if (need_relatch) {
                    s_csm_latch.valid = true;
                    s_csm_latch.cache_man = cache_man;
                    s_csm_latch.map_id = cur_map_id;
                    s_csm_latch.dir[0] = tgt_dir[0];
                    s_csm_latch.dir[1] = tgt_dir[1];
                    s_csm_latch.dir[2] = tgt_dir[2];
                    s_csm_latch.sx = sx;
                    s_csm_latch.sz = sz;
                    s_csm_latch.zenith = applied_zenith;
                    s_csm_latch.min_pitch = min_p;
                }
                out_sx = s_csm_latch.sx;
                out_sz = s_csm_latch.sz;
                out_zenith = s_csm_latch.zenith;
            }
            if (did_relatch) {
                trigger_csm_immediate_rebuild(cache_man);
            }
            c->v[0].f[0] = out_sx;
            c->v[1].f[0] = out_sz;
        }

        const float out_elev = 90.0f - out_zenith;
        s_active_sun_elev_deg.store(out_elev, std::memory_order_relaxed);
        static std::atomic<float> s_last_logged{-999.0f};
        const float prev = s_last_logged.load(std::memory_order_relaxed);
        if (prev < -100.0f || std::fabs(out_elev - prev) >= 2.0f) {
            s_last_logged.store(out_elev, std::memory_order_relaxed);
            NXLOG_I("xc2-csm", "shadow pitch override (%s): env_zenith=%.1f deg (elev=%.1f), sun=(%.3f,%.3f,%.3f) true_elev=%.1f deg -> elev=%.1f deg (zenith=%.1f, min=%.0f)",
                    use_sim ? "sim" : "engine", orig_zenith, 90.0f - orig_zenith, out_sx, sy, out_sz, true_pitch, out_elev, out_zenith, min_p);
        }
        c->v[2].f[0] = out_zenith;
    });

    // SunShadowMask pass (0x7100841b30): capture CSM cascades 0..2 matrices + keep gDistAlpha[0] in lockstep with csm_char_dist
    nxrt::hook_add_inline(main_base + 0x8422b8ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        const bool want_pbr = nxrt::extras::pbr_lighting_enabled();
        const bool want_csm = nxrt::extras::world_csm_enabled();
        if (!want_pbr && !want_csm) return;
        const uint64_t sman = c->x[23];
        if (want_pbr && sman && nxrt::mem::is_mapped(sman + 0x5c50ull, 0x12830ull - 0x5c50ull)) {
            static constexpr uint64_t kCascBase[3] = {0x5c50ull, 0xc1f0ull, 0x12790ull};
            static constexpr uint64_t kMatOff[3]   = {0x5cb0ull, 0xc250ull, 0x127f0ull};
            static std::atomic<uint64_t> s_csm_serial{0};
            nxrt::extras::PbrCsmSnapshot snap;
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                float hdr[4] = {};
                std::memcpy(hdr, reinterpret_cast<const void*>(sman + kCascBase[i]), sizeof hdr);
                snap.dist[i] = hdr[0];
                snap.bias[i] = hdr[2];
                snap.zdepth[i] = hdr[3];
                std::memcpy(snap.mat[i], reinterpret_cast<const void*>(sman + kMatOff[i]), sizeof(snap.mat[i]));
                if (!std::isfinite(snap.dist[i]) || !std::isfinite(snap.bias[i]) || !std::isfinite(snap.zdepth[i])) {
                    ok = false;
                }
                for (float v : snap.mat[i]) {
                    if (!std::isfinite(v)) ok = false;
                }
            }
            if (ok) {
                snap.valid = true;
                snap.serial = s_csm_serial.fetch_add(1, std::memory_order_relaxed) + 1;
                nxrt::extras::pbr_set_csm_snapshot(snap);
                static bool s_logged_csm_mat = false;
                if (!s_logged_csm_mat) {
                    s_logged_csm_mat = true;
                    const float* m = snap.mat[0];
                    NXLOG_I("xc2-csm",
                            "captured CSM0..2 mats: dist=(%.2f,%.2f,%.2f) bias=(%.6g,%.6g,%.6g) zdepth=(%.1f,%.1f,%.1f) "
                            "gMat1=[%.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f]",
                            snap.dist[0], snap.dist[1], snap.dist[2],
                            snap.bias[0], snap.bias[1], snap.bias[2],
                            snap.zdepth[0], snap.zdepth[1], snap.zdepth[2],
                            m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                            m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
                }
            }
        }
        if (!want_csm || !c->x[2]) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.csm_enable) return;
        const float char_scale = std::clamp(cfg.csm_char_dist, 10.0f, 100.0f) / 100.0f;
        if (std::fabs(char_scale - 1.0f) <= 1e-4f) return;
        const uint64_t buf = c->x[2];
        if (!nxrt::mem::is_mapped(buf, 16)) return;
        float vals[4];
        std::memcpy(vals, reinterpret_cast<const void*>(buf), sizeof vals);
        vals[0] *= char_scale;
        vals[1] *= char_scale;
        std::memcpy(reinterpret_cast<void*>(buf), vals, sizeof vals);
    });

    // SunShadowMask pass (0x7100841b30): soften & slow native cloud shadow (shadowCloudSize / shadowCloudStr / shadowCloudScrollSpeed)
    nxrt::hook_add_inline(main_base + 0x8429bcull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[0].f[0];
        if (!std::isfinite(orig) || orig <= 1e-3f) return;
        const float scl = std::clamp(cfg.cloud_shadow_scale, 0.5f, 3.0f);
        c->v[0].f[0] = (std::max)(1.0f, orig * scl);
    });
    nxrt::hook_add_inline(main_base + 0x842a64ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[1].f[0];
        if (!std::isfinite(orig)) return;
        const float mult = std::clamp(cfg.cloud_shadow_strength, 0.0f, 1.5f);
        c->v[1].f[0] = std::clamp(orig * mult, 0.0f, 1.0f);
    });
    nxrt::hook_add_inline(main_base + 0x842a80ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[0].f[0];
        if (!std::isfinite(orig)) return;
        const float mult = std::clamp(cfg.cloud_shadow_speed, 0.0f, 2.0f);
        const float applied = orig * mult;
        c->v[0].f[0] = applied;

        static std::mutex s_cloud_log_mu;
        static float s_last_orig = -1.0f;
        static float s_last_mult = -1.0f;
        static float s_last_str = -1.0f;
        static float s_last_scl = -1.0f;
        bool log_now = false;
        {
            std::lock_guard<std::mutex> lk(s_cloud_log_mu);
            if (s_last_orig < 0.0f ||
                std::fabs(orig - s_last_orig) > 0.05f ||
                std::fabs(mult - s_last_mult) > 0.02f ||
                std::fabs(cfg.cloud_shadow_strength - s_last_str) > 0.02f ||
                std::fabs(cfg.cloud_shadow_scale - s_last_scl) > 0.05f) {
                log_now = true;
                s_last_orig = orig;
                s_last_mult = mult;
                s_last_str = cfg.cloud_shadow_strength;
                s_last_scl = cfg.cloud_shadow_scale;
            }
        }
        if (log_now) {
            NXLOG_I("xc2-cloud", "cloud shadow override: speed %.2f -> %.2f (%.2fx), str_mul=%.2fx, scale=%.2fx",
                    orig, applied, mult, cfg.cloud_shadow_strength, cfg.cloud_shadow_scale);
        }
    });

    // DrPixlShadowObjDir::update (0x7100861230): live-resize character/dynamic shadow RT + focus DIRSHW_FARMAX (100m -> csm_char_dist) + bias
    nxrt::hook_add_inline(main_base + 0x861448ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        // Keep restoring stock values for a while after CSM goes off (several objects, retries).
        static constexpr int kRestoreCalls = 600;
        static std::atomic<int> s_csm_char_restore{0};
        const bool csm_on = nxrt::extras::world_csm_enabled();
        if (!csm_on && s_csm_char_restore.load(std::memory_order_relaxed) <= 0) return;
        const auto cfg = nxrt::extras::world_override_live();
        const uint64_t obj = c->x[20];
        csm_maybe_resize_char_shadow_rt(c, obj, cfg.csm_enable, cfg.csm_res_scale);
        if (!cfg.csm_enable) {
            if (obj && nxrt::mem::is_mapped(obj + 372ull, 4)) {
                const float vanilla_bias = 1.0e-4f;
                std::memcpy(reinterpret_cast<void*>(obj + 372ull), &vanilla_bias, 4);
            }
            s_csm_char_restore.fetch_sub(1, std::memory_order_relaxed);
            return;
        }
        s_csm_char_restore.store(kRestoreCalls, std::memory_order_relaxed);
        const float char_dist = std::clamp(cfg.csm_char_dist, 10.0f, 100.0f);
        const float char_scale = char_dist / 100.0f;
        const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
        const float bs = std::clamp(cfg.csm_depth_bias, 0.25f, 3.0f);
        c->v[3].f[0] = char_dist;
        if (obj && nxrt::mem::is_mapped(obj + 372ull, 4)) {
            const float d32_mul = cfg.csm_d32_depth ? 0.65f : 1.0f;
            const float d32_floor = cfg.csm_d32_depth ? 6.0e-6f : 1.5e-5f;
            const float new_bias = (std::max)(d32_floor, 1.0e-4f * (char_scale / rs) * bs * d32_mul * csm_low_elev_bias_comp(1.50f));
            std::memcpy(reinterpret_cast<void*>(obj + 372ull), &new_bias, 4);
        }
    });

    // Sample DrLightMan + DrShdLgtClustered on main renderSyncSys (0xb8eaa0) and via zero-relift virtual
    // dispatch intercept on ml::DrShdLgtHybrid::render (0x8ab690; replaces dead 0x841120 entry hook, §1117).
    nxrt::hook_add_entry(main_base + 0xb8eaa0ull, [](::Ctx*, uint64_t, void*) -> int {
        if (g_csm_main_base) sample_xc2_light_snapshot_301(g_csm_main_base);
        return 0;
    });
    static nxrt::GuestFn s_orig_lgt_hybrid_render_8ab690 = nullptr;
    static std::atomic<bool> s_logged_lgt_hybrid_8ab690{false};
    s_orig_lgt_hybrid_render_8ab690 = nxrt::fn_lookup(main_base + 0x8ab690ull);
    if (s_orig_lgt_hybrid_render_8ab690) {
        nxrt::fn_register(main_base + 0x8ab690ull, [](::Ctx* c) {
            {
                LightManDirOverrideGuard dir_guard(g_csm_main_base);
                if (s_orig_lgt_hybrid_render_8ab690) s_orig_lgt_hybrid_render_8ab690(c);
            }
            if (g_csm_main_base) {
                sample_xc2_light_snapshot_301(g_csm_main_base);
                if (!s_logged_lgt_hybrid_8ab690.exchange(true, std::memory_order_relaxed)) {
                    NXLOG_I("xc2-csm", "DrShdLgtHybrid::render (0x8ab690) virtual hook active (DrShdLgtClustered reader + RAII dir sync)");
                }
            }
        });
    } else {
        NXLOG_W("xc2-csm", "fn_lookup(0x8ab690) returned null; DrShdLgtHybrid::render hook not installed");
    }

    NXLOG_I("xc2-csm", "hooked CSM res/splits/bias (0x846078..0x8462cc) + true sun pitch (0x8463a8) + gDistAlpha[0] (0x8422b8) + cloud shadow (0x8429bc/a64/a80) + DrPixlShadowObjDir live resize (0x861448) + DrLightMan/DrShdLgtClustered (0xb8eaa0, vtable 0x8ab690)");
}

}  // namespace xc2::pbr
