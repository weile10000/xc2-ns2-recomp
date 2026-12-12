// SPDX-License-Identifier: GPL-3.0-or-later
// Optional Model LOD, Procedural Grass Distance + Heap Expansion, Town-Safe NPC Pop-In,
// and 4K Cascaded / Character Shadow Resolution Enhancements for XC2 (Switch 2 Edition 3.0.1).
#include "xc2_gfx_enhance.h"
#include "xc2_gfx_enhance_logic.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "nxrt/config.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace xc2::gfx_enhance {
namespace {

struct AtomicConfig {
    std::atomic<bool> draw_distance{false};
    std::atomic<float> lod_dist_mult{3.0f};
    std::atomic<bool> lod_smart_cap{true};
    std::atomic<bool> lod_affect_shadow{false};
    std::atomic<float> grass_dist_mult{2.0f};
    std::atomic<int> grass_heap_extra_mb{8};
    std::atomic<float> npc_dist_mult{2.0f};
    std::atomic<bool> npc_pool_guard{true};

    std::atomic<bool> shadow_enhance{false};
    std::atomic<int> shadow_res_mode{2};
    std::atomic<int> char_shadow_mode{2};
    std::atomic<bool> shadow_full_res{true};
};

AtomicConfig g_cfg;
std::atomic<bool> g_heap_expanded{false};
std::atomic<bool> g_heap_alloc_ok{false};
std::atomic<uint64_t> g_heap_extra_bytes{0};
std::atomic<bool> g_shw_pool_4k_ok{false};
std::atomic<uint64_t> g_grass_dirty_bits{0};

uint64_t g_shw_env_ptr = 0;
uint8_t g_shw_env_half_vanilla = 0;

bool g_prev_draw_distance = false;
float g_prev_grass_mult = 2.0f;

thread_local float g_tl_grass_inner_r = kVanillaRingInnerMeters;

Config load_snapshot() {
    Config c;
    c.draw_distance = g_cfg.draw_distance.load(std::memory_order_relaxed);
    c.lod_dist_mult = g_cfg.lod_dist_mult.load(std::memory_order_relaxed);
    c.lod_smart_cap = g_cfg.lod_smart_cap.load(std::memory_order_relaxed);
    c.lod_affect_shadow = g_cfg.lod_affect_shadow.load(std::memory_order_relaxed);
    c.grass_dist_mult = g_cfg.grass_dist_mult.load(std::memory_order_relaxed);
    c.grass_heap_extra_mb = g_cfg.grass_heap_extra_mb.load(std::memory_order_relaxed);
    c.npc_dist_mult = g_cfg.npc_dist_mult.load(std::memory_order_relaxed);
    c.npc_pool_guard = g_cfg.npc_pool_guard.load(std::memory_order_relaxed);
    c.shadow_enhance = g_cfg.shadow_enhance.load(std::memory_order_relaxed);
    c.shadow_res_mode = g_cfg.shadow_res_mode.load(std::memory_order_relaxed);
    c.char_shadow_mode = g_cfg.char_shadow_mode.load(std::memory_order_relaxed);
    c.shadow_full_res = g_cfg.shadow_full_res.load(std::memory_order_relaxed);
    return c;
}

Config read_config_from_ini() {
    Config c;
    c.draw_distance = nxrt::config_get_bool("xc2", "draw_distance", false);
    c.lod_dist_mult = static_cast<float>(nxrt::config_get_double("xc2", "lod_dist_mult", 3.0));
    c.lod_smart_cap = nxrt::config_get_bool("xc2", "lod_smart_cap", true);
    c.lod_affect_shadow = nxrt::config_get_bool("xc2", "lod_affect_shadow", false);
    c.grass_dist_mult = static_cast<float>(nxrt::config_get_double("xc2", "grass_dist_mult", 2.0));
    c.grass_heap_extra_mb = static_cast<int>(nxrt::config_get_int("xc2", "grass_heap_extra_mb", 8));
    c.npc_dist_mult = static_cast<float>(nxrt::config_get_double("xc2", "npc_dist_mult", 2.0));
    c.npc_pool_guard = nxrt::config_get_bool("xc2", "npc_pool_guard", true);
    c.shadow_enhance = nxrt::config_get_bool("xc2", "shadow_enhance", false);
    c.shadow_res_mode = static_cast<int>(nxrt::config_get_int("xc2", "shadow_res_mode", 2));
    c.char_shadow_mode = static_cast<int>(nxrt::config_get_int("xc2", "char_shadow_mode", 2));
    c.shadow_full_res = nxrt::config_get_bool("xc2", "shadow_full_res", true);
    return sanitize_config(c);
}

void store_config(const Config& c) {
    g_cfg.draw_distance.store(c.draw_distance, std::memory_order_relaxed);
    g_cfg.lod_dist_mult.store(c.lod_dist_mult, std::memory_order_relaxed);
    g_cfg.lod_smart_cap.store(c.lod_smart_cap, std::memory_order_relaxed);
    g_cfg.lod_affect_shadow.store(c.lod_affect_shadow, std::memory_order_relaxed);
    g_cfg.grass_dist_mult.store(c.grass_dist_mult, std::memory_order_relaxed);
    g_cfg.grass_heap_extra_mb.store(c.grass_heap_extra_mb, std::memory_order_relaxed);
    g_cfg.npc_dist_mult.store(c.npc_dist_mult, std::memory_order_relaxed);
    g_cfg.npc_pool_guard.store(c.npc_pool_guard, std::memory_order_relaxed);
    g_cfg.shadow_enhance.store(c.shadow_enhance, std::memory_order_relaxed);
    g_cfg.shadow_res_mode.store(c.shadow_res_mode, std::memory_order_relaxed);
    g_cfg.char_shadow_mode.store(c.char_shadow_mode, std::memory_order_relaxed);
    g_cfg.shadow_full_res.store(c.shadow_full_res, std::memory_order_relaxed);
}

template <typename T>
bool read_guest(uint64_t addr, T& out) {
    if (!addr || !nxrt::mem::is_mapped(addr, sizeof(T))) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
    return true;
}

// ---- Model / Prop / Static Map LOD hooks ----------------------------------------------------------------------------

void hook_lod_simd_v2_sq(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const float m = cfg.lod_dist_mult;
    if (m > kMultEpsilon && c->v[2].f[0] > 0.0f && c->v[2].f[0] < kSentinelDist) {
        c->v[2].f[0] *= (m * m);
    }
}

void hook_lod_bvh_sq(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const float m = cfg.lod_dist_mult;
    c->v[2].f[0] = scale_map_lod_dist_sq(c->v[2].f[0], m, cfg.lod_smart_cap);
}

void hook_lod_reg_lin(::Ctx* c, uint64_t, void* user) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const float m = cfg.lod_dist_mult;
    const int vreg = static_cast<int>(reinterpret_cast<uintptr_t>(user));
    if (m > kMultEpsilon && c->v[vreg].f[0] > 0.0f && c->v[vreg].f[0] < kSentinelDist) {
        c->v[vreg].f[0] *= m;
    }
}

void hook_lod_map_smart(::Ctx* c, uint64_t, void* user) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const float m = cfg.lod_dist_mult;
    const int vreg = static_cast<int>(reinterpret_cast<uintptr_t>(user));
    c->v[vreg].f[0] = scale_map_lod_dist(c->v[vreg].f[0], m, cfg.lod_smart_cap);
}

void hook_lod_shadow_pass(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance || !cfg.lod_affect_shadow) return;
    c->v[0].f[0] = scale_map_lod_dist(c->v[0].f[0], cfg.lod_dist_mult, cfg.lod_smart_cap);
}

void hook_lod_stream_v0(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const float m = cfg.lod_dist_mult;
    if (m > kMultEpsilon && c->v[0].f[0] > 0.0f && c->v[0].f[0] < kSentinelDist) {
        c->v[0].f[0] *= (m > kStreamMaxMult) ? kStreamMaxMult : m;
    }
}

// ---- Procedural Grass Distance, Cache Invalidation, and Heap Expansion hooks ----------------------------------------

void hook_grass_heap_malloc_size(::Ctx* c, uint64_t, void*) {
    const uint64_t extra = g_heap_extra_bytes.load(std::memory_order_relaxed);
    if (extra > 0 && c->x[1] > 0 && c->x[1] < 0x1000000ULL) {
        c->x[1] += extra;
    }
}

void hook_grass_heap_malloc_ret(::Ctx* c, uint64_t, void*) {
    const bool ok = (c->x[0] != 0);
    g_heap_alloc_ok.store(ok, std::memory_order_relaxed);
    NXLOG_I("gfx_enh", "procedural grass heap expanded +%u MiB (%s)",
            static_cast<unsigned>(g_heap_extra_bytes.load(std::memory_order_relaxed) >> 20),
            ok ? "ok" : "alloc failed");
}

void hook_grass_heap_ptr_x8(::Ctx* c, uint64_t, void*) {
    if (g_heap_alloc_ok.load(std::memory_order_relaxed)) {
        c->x[8] += g_heap_extra_bytes.load(std::memory_order_relaxed);
    }
}

void hook_grass_heap_free_x10(::Ctx* c, uint64_t, void*) {
    if (g_heap_alloc_ok.load(std::memory_order_relaxed)) {
        c->x[10] += g_heap_extra_bytes.load(std::memory_order_relaxed);
    }
}

void hook_grass_reg_lin(::Ctx* c, uint64_t, void* user) {
    const Config cfg = load_snapshot();
    const float m = effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed));
    const int vreg = static_cast<int>(reinterpret_cast<uintptr_t>(user));
    if (m > kMultEpsilon && c->v[vreg].f[0] > 0.0f && c->v[vreg].f[0] < kSentinelDist) {
        c->v[vreg].f[0] *= m;
    }
}

void hook_grass_stream_v8(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    const float m = effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed));
    if (m > kMultEpsilon && c->v[8].f[0] > 0.0f && c->v[8].f[0] < kSentinelDist) {
        c->v[8].f[0] *= (m > kStreamMaxMult) ? kStreamMaxMult : m;
    }
}

void hook_grass_layer_radius(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    const float m = effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed));
    c->v[8].f[0] = scale_grass_layer_radius(c->v[8].f[0], m);
}

void hook_grass_dense_grid(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    const float m = effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed));
    const uint32_t mode = static_cast<uint32_t>(c->x[5]);
    c->v[8].f[0] = scale_grass_dense_radius(c->v[8].f[0], mode, m);
}

void hook_grass_ring_keep(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    const float m = effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed));
    const float inner = compute_grass_ring_inner(c->v[14].f[0], m);
    if (m > kMultEpsilon) c->v[12].f[0] = inner;
    g_tl_grass_inner_r = inner;
}

void hook_grass_ring_span_base(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed)) > kMultEpsilon) {
        c->v[0].f[0] = -c->v[12].f[0];
    }
}

void hook_grass_ring_gen(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    if (effective_grass_mult(cfg, g_heap_expanded.load(std::memory_order_relaxed)) > kMultEpsilon) {
        c->v[0].f[0] = g_tl_grass_inner_r;
    }
}

void hook_grass_cam_inval(::Ctx* c, uint64_t, void*) {
    const uint64_t dirty = g_grass_dirty_bits.load(std::memory_order_relaxed);
    if (dirty == 0) return;
    const uint64_t bit = 1ULL << (static_cast<uint32_t>(c->x[24]) & 63u);
    if ((dirty & bit) == 0) return;
    g_grass_dirty_bits.fetch_and(~bit, std::memory_order_relaxed);
    if (c->x[1] && nxrt::mem::is_mapped(c->x[1], 16)) {
        float cx = 0.0f;
        std::memcpy(&cx, reinterpret_cast<const void*>(c->x[1]), sizeof(cx));
        cx += 9999.0f;
        std::memcpy(reinterpret_cast<void*>(c->x[1]), &cx, sizeof(cx));
    }
}

// ---- NPC / Crowd / Field Entity Pop-In hooks ------------------------------------------------------------------------

void hook_npc_pop_thresh(::Ctx* c, uint64_t addr, void* user) {
    const Config cfg = load_snapshot();
    if (!cfg.draw_distance) return;
    const uint64_t packed = reinterpret_cast<uintptr_t>(user);
    const int vreg = static_cast<int>(packed & 0xFFu);
    const auto kind = static_cast<NpcPopKind>((packed >> 8) & 0xFFu);
    (void)addr;
    const float m = effective_npc_mult(cfg, kind);
    if (m > kMultEpsilon && c->v[vreg].f[0] > 0.0f && c->v[vreg].f[0] < kSentinelDist) {
        c->v[vreg].f[0] *= (m * m);
    }
}

// ---- Cascaded Shadow Map & Dedicated Character Shadow hooks ---------------------------------------------------------

void hook_shadow_pool_4k(::Ctx* c, uint64_t, void*) {
    c->x[2] = 4096ULL;
    c->x[3] = 4096ULL;
    g_shw_pool_4k_ok.store(true, std::memory_order_relaxed);
}

void hook_csm_cascade(::Ctx* c, uint64_t, void* user) {
    const Config cfg = load_snapshot();
    const int ci = static_cast<int>(reinterpret_cast<uintptr_t>(user));
    if (ci == 0) {
        const uint64_t env_ptr = c->x[22];
        if (env_ptr && nxrt::mem::is_mapped(env_ptr, 0x620)) {
            uint8_t cur_half = 0;
            std::memcpy(&cur_half, reinterpret_cast<const void*>(env_ptr + 0x60CULL), 1);
            if (env_ptr != g_shw_env_ptr) {
                g_shw_env_ptr = env_ptr;
                g_shw_env_half_vanilla = cur_half;
            }
            const uint8_t desired = (cfg.shadow_enhance && cfg.shadow_full_res) ? 0u : g_shw_env_half_vanilla;
            if (cur_half != desired) {
                std::memcpy(reinterpret_cast<void*>(env_ptr + 0x60CULL), &desired, 1);
            }
        }
    }
    const uint32_t van = static_cast<uint32_t>(c->x[8]);
    const uint32_t dst = target_env_shadow_res(cfg, ci, van, g_shw_pool_4k_ok.load(std::memory_order_relaxed));
    if (dst != van) c->x[8] = static_cast<uint64_t>(dst);
}

void hook_char_shadow_acquire(::Ctx* c, uint64_t, void*) {
    const Config cfg = load_snapshot();
    const int kind = static_cast<int>(static_cast<int32_t>(c->x[2]));
    c->v[8].f[0] = target_char_shadow_res(cfg, kind, c->v[8].f[0]);
}

void hook_char_shadow_rebuild_check(::Ctx* c, uint64_t, void* user) {
    if ((c->x[8] & 1ULL) == 0ULL) return;
    const bool is_type1 = (user != nullptr);
    const uint64_t model = c->x[19];
    uint64_t cs = 0;
    uint64_t rt = 0;
    if (!read_guest(model + 0x28ULL, cs) || !cs || !read_guest(cs + 0x40ULL, rt) || !rt) return;
    if (!nxrt::mem::is_mapped(rt, 0x87C)) return;

    float cur_res = 0.0f;
    int16_t kind = 0;
    int16_t orig_idx = 0;
    std::memcpy(&cur_res, reinterpret_cast<const void*>(rt + 0x870ULL), sizeof(cur_res));
    std::memcpy(&kind, reinterpret_cast<const void*>(rt + 0x878ULL), sizeof(kind));
    std::memcpy(&orig_idx, reinterpret_cast<const void*>(rt + 0x87AULL), sizeof(orig_idx));

    if (is_type1) {
        kind = 1;
        if (orig_idx <= 0 || orig_idx > 6) orig_idx = 4;
    }

    const Config cfg = load_snapshot();
    const float van = vanilla_char_shadow_res(orig_idx);
    const float want = target_char_shadow_res(cfg, kind, van);
    if (should_rebuild_char_shadow(cur_res, want)) {
        c->x[8] &= ~1ULL;
    }
}

void arm_npc_site(uint64_t main_base, uint64_t rva, int vreg) {
    const NpcPopKind kind = classify_npc_pop_rva(rva);
    const uintptr_t packed = static_cast<uintptr_t>((static_cast<uint32_t>(kind) << 8) | static_cast<uint32_t>(vreg));
    nxrt::hook_add_inline(main_base + rva, hook_npc_pop_thresh, reinterpret_cast<void*>(packed));
}

}  // namespace

void sync_config() {
    const Config c = read_config_from_ini();
    const bool changed = (c.draw_distance != g_prev_draw_distance) ||
                         (std::fabs(c.grass_dist_mult - g_prev_grass_mult) > 0.01f);
    g_prev_draw_distance = c.draw_distance;
    g_prev_grass_mult = c.grass_dist_mult;
    store_config(c);
    if (changed) {
        g_grass_dirty_bits.store(~0ULL, std::memory_order_relaxed);
    }
}

bool draw_distance_enabled() {
    return g_cfg.draw_distance.load(std::memory_order_relaxed);
}

bool shadow_enhance_enabled() {
    return g_cfg.shadow_enhance.load(std::memory_order_relaxed);
}

void arm_301(uint64_t main_base) {
    const Config c = read_config_from_ini();
    store_config(c);
    g_prev_draw_distance = c.draw_distance;
    g_prev_grass_mult = c.grass_dist_mult;

    NXLOG_I("gfx_enh", "draw_distance=%s (lod=%.2fx, npc=%.2fx, pool_guard=%d) [world-object LOD + grass radii + NPC spawn distances; shadow/CSM stay on the [pbr] world side]",
            c.draw_distance ? "on" : "off", c.lod_dist_mult, c.npc_dist_mult, c.npc_pool_guard ? 1 : 0);

    // 1. Model / Prop / Static Map LOD
    nxrt::hook_add_inline(main_base + 0x817270ULL, hook_lod_simd_v2_sq);
    nxrt::hook_add_inline(main_base + 0x819210ULL, hook_lod_simd_v2_sq);
    nxrt::hook_add_inline(main_base + 0x88e8d0ULL, hook_lod_bvh_sq);
    nxrt::hook_add_inline(main_base + 0x8173c4ULL, hook_lod_reg_lin, reinterpret_cast<void*>(8));
    nxrt::hook_add_inline(main_base + 0x8193e4ULL, hook_lod_reg_lin, reinterpret_cast<void*>(1));
    nxrt::hook_add_inline(main_base + 0x81d290ULL, hook_lod_reg_lin, reinterpret_cast<void*>(2));
    nxrt::hook_add_inline(main_base + 0x812e14ULL, hook_lod_reg_lin, reinterpret_cast<void*>(11));
    nxrt::hook_add_inline(main_base + 0x88ea68ULL, hook_lod_map_smart, reinterpret_cast<void*>(8));
    nxrt::hook_add_inline(main_base + 0x890b38ULL, hook_lod_map_smart, reinterpret_cast<void*>(2));
    nxrt::hook_add_inline(main_base + 0x88f910ULL, hook_lod_shadow_pass);
    nxrt::hook_add_inline(main_base + 0x828ab4ULL, hook_lod_stream_v0);

    // 3. NPC / Crowd / Field Entity Pop-In & Despawn thresholds (Y^2 in s3, XZ^2 in s1)
    static constexpr uint64_t kNpcS3Sites[] = {
        0x67ea20ULL, 0x67eb50ULL, 0x67ec80ULL, 0x67edb0ULL,
        0x687d28ULL, 0x687e4cULL, 0x68188cULL, 0x681e88ULL,
        0x69e904ULL, 0x69eb64ULL, 0x6a7bf0ULL, 0x6a7cb4ULL, 0x6a7e04ULL,
        0x67012cULL, 0x6762b4ULL, 0x676390ULL, 0x6802c0ULL, 0x680420ULL,
        0x6824e0ULL, 0x6949fcULL, 0x694d30ULL, 0x69708cULL, 0x697238ULL,
        0x6a1454ULL, 0x6a8d6cULL, 0x6a9088ULL,
    };
    static constexpr uint64_t kNpcS1Sites[] = {
        0x67ea48ULL, 0x67eb78ULL, 0x67eca8ULL, 0x67edd8ULL,
        0x687d3cULL, 0x687e60ULL, 0x687f58ULL, 0x6818a0ULL, 0x681e9cULL,
        0x69e918ULL, 0x69eb8cULL, 0x6a7c04ULL, 0x6a7cc8ULL, 0x6a7e18ULL,
        0x670154ULL, 0x6762c8ULL, 0x6763a4ULL, 0x6802e8ULL, 0x680448ULL,
        0x6824f4ULL, 0x694a24ULL, 0x694d58ULL, 0x6970b4ULL, 0x697260ULL,
        0x6a1468ULL, 0x6a8d80ULL, 0x6a909cULL,
    };
    for (uint64_t rva : kNpcS3Sites) arm_npc_site(main_base, rva, 3);
    for (uint64_t rva : kNpcS1Sites) arm_npc_site(main_base, rva, 1);

}

}  // namespace xc2::gfx_enhance
