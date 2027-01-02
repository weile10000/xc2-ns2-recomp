// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in offscreen render fixture. No guest execution, save reads, input or live commands.
#pragma once
#include "alvis/xc2_alvis_shell.h"
#include "nxrt/overlay_canvas.h"
#include "nxrt/play.h"
#include "studio/xc2_model_studio.h"
#include "ui/xc2_atlas_cache.h"
#include "xc2_nav_mesh.h"
#include "xc2_party_logic.h"
#include <thread>
#include <cmath>

namespace xc2::alvis {
namespace sample {
using Color = uint32_t;
constexpr Color white = 0xf3f8ffff, cyan = 0x7deafcff, muted = 0xa8c8e3ff, gold = 0xffda83ff;
struct Paint {
    const nxrt::gfx::CanvasBuildCtx &c;
    void panel(float x, float y, float w, float h, Color a, Color b, Color edge = 0, float bevel = 0) const {
        nxrt::gfx::SdfDrawParams p{};
        p.x = x;
        p.y = y;
        p.w = w;
        p.h = h;
        p.bevel_px = bevel;
        p.border_px = edge ? 1.5f : 0;
        p.glow_softness_px = edge == gold ? 5 : 0;
        p.glow_rgba = 0xffcd6650;
        p.border_rgba = edge;
        p.fill_rgba0 = a;
        p.fill_rgba1 = b;
        c.emit_sdf(p);
    }
    void line(float x, float y, float w, Color col = 0x83d9ff50, float h = 1) const {
        panel(x, y, w, h, col, col);
    }
    void text(float x, float y, float size, const char *s, Color col = white) const { c.text(x, y, size, col, s); }
    void image(uint64_t tex, float x, float y, float w, float h, float alpha = 1, float u = 0, float v = 0,
               float u1 = 1, float v1 = 1, float bevel = 0) const {
        if (!tex)
            return;
        nxrt::gfx::SdfDrawParams p{};
        p.x = x;
        p.y = y;
        p.w = w;
        p.h = h;
        p.bevel_px = bevel;
        p.border_px = p.glow_softness_px = 0;
        p.mode = nxrt::gfx::SdfMode::ChamferTex;
        p.alpha = alpha;
        p.u0 = u;
        p.v0 = v;
        p.u1 = u1;
        p.v1 = v1;
        p.fill_rgba0 = p.fill_rgba1 = 0xffffffffu;
        c.emit_sdf(p, tex);
    }
    void cell(const ui::WilayAtlas *atlas, unsigned dim, int id, float x, float y, float size) const {
        ui::AtlasCellUV uv{};
        if (id >= 0 && ui::compute_cell_uv(atlas, dim, id, .013f, uv))
            image(uv.tex_handle, x, y, size, size, 1, uv.u0, uv.v0, uv.u1, uv.v1, 6);
    }
    void card(float x, float y, float w, float h) const {
        panel(x, y, w, h, 0x122f51ff, 0x06162cff, 0x70cef1bd, 16);
        line(x + 25, y + 1, 64, cyan, 3);
    }
};

// Small shared sky LUT, generated once. The cloud band is the native menu texture.
inline float mist(float x, float y) {
    auto hash = [](int x, int y) {
        unsigned v = unsigned(x) * 0x9e3779b9u + unsigned(y) * 0xa341316cu;
        v = (v ^ (v >> 16)) * 0x7feb352du;
        v = (v ^ (v >> 15)) * 0x846ca68bu;
        return float((v ^ (v >> 16)) & 65535) / 65535.f;
    };
    auto blend = [](float a, float b, float t) { return a + (b - a) * t * t * (3 - 2 * t); };
    float sum = 0, weight = .5f;
    for (int i = 0; i < 7; ++i) {
        int ix = int(x), iy = int(y);
        sum += weight * blend(blend(hash(ix, iy), hash(ix + 1, iy), x - ix),
                              blend(hash(ix, iy + 1), hash(ix + 1, iy + 1), x - ix), y - iy);
        x = x * 2.07f + 3.3f;
        y = y * 2.03f + 1.7f;
        weight *= .54f;
    }
    return sum;
}
inline uint64_t sky_texture() {
    constexpr int w = 960, h = 540;
    std::vector<uint8_t> pixels(w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float u = float(x) / w, v = float(y) / h;
            const float dx = (u - .62f) * 1.78f, dy = v - .52f;
            const float d = std::sqrt(dx * dx + dy * dy);
            const float horizon = std::exp(-std::abs(dy) * 4.9f);
            const float glow = std::exp(-d * 5.f) + .65f * std::exp(-d * 22.f);
            const float sun = std::clamp((.034f - d) * 600.f, 0.f, 1.f);
            const float vapor = mist(u * 8.f + 12.f, v * 17.f + 4.f);
            const float haze = std::clamp((vapor - .49f) * 5.f, 0.f, 1.f) * (std::min)(1.f, v * 3.f);
            const float light = haze * (.45f + glow) * .85f;
            auto *p = pixels.data() + 4 * (y * w + x);
            auto byte = [](float n) { return uint8_t(std::clamp(n, 0.f, 255.f)); };
            p[0] = byte(2 + 128 * horizon + 297 * glow + 120 * sun + 93 * light);
            p[1] = byte(15 + 111 * horizon + 130 * glow + 120 * sun + 66 * light);
            p[2] = byte(49 + 143 * horizon + 29 * glow + 100 * sun + 82 * light);
            p[3] = 255;
        }
    return nxrt::play::create_hud_texture_rgba8(w, h, pixels.data(), pixels.size());
}

struct Sample {
    const ui::WilayAtlas *faces{}, *items{}, *cloud{};
    uint64_t sky{}, rex{}, live{};
    bool team{}, blade{};
    bool load() {
        faces = ui::acquire_wilay("/menu/image/face.wilay");
        items = ui::acquire_wilay("/menu/image/accessory.wilay");
        cloud = ui::acquire_wilay("/menu/image/mnu077_bg_cloud_2_a.wilay");
        sky = sky_texture();
        return faces && items && cloud && sky;
    }
    void draw(const nxrt::gfx::CanvasBuildCtx &c) const {
        Paint p{c};
        p.image(sky, 0, 0, 1920, 1080);
        unsigned seed = 27;
        for (int i = 0; i < 390; i++) {
            seed = 1664525u * seed + 1013904223u;
            const float x = float(seed % 1920), y = float((seed >> 16) % 390);
            const float s = i % 17 == 0 ? 3 : 1.5f;
            p.line(x, y, s, i % 17 == 0 ? 0xfff0c9bc : 0xabcfff8a, s);
        }
        if (cloud) {

            p.image(cloud->tex_handle, 0, 469, 1920, 611, 1, .97f, 0, .26f, 1);
        }
        p.panel(0, 0, 1920, 1080, 0x0b255000, 0x03152e68);
        if (team) {
            p.image(rex, 842, 163, 758, 520, 1, 0, 0, 1, 520.f / 758);
            p.image(live, 1170, 113, 790, 570, 1, 0, 0, 1, 570.f / 790);
        } else if (blade)
            p.image(live, 884, 171, 1030, 654, 1, 0, 0, 1, 654.f / 1030);
        else
            p.image(live, 493, 145, 969, 969);
        p.panel(0, 0, 1920, 135, 0x020f28b0, 0x06163400);
        p.text(72, 41, 40, "A L V I S", gold);
        p.line(278, 41, 2, 0x77d7f2a0, 44);
        p.text(315, 34, 49, blade ? "异刃选择" : team ? "队伍管理" : "角色装备");
        p.text(562, 50, 27, blade ? "莱克斯   /   槽位 02" : team ? "换位预览" : "莱克斯   /   饰品", muted);
        p.text(1575, 52, 22, "P5-2A     /     渲染样板", cyan);
        p.line(72, 115, 1776);
        p.line(72, 113, 148, cyan, 4);
        if (blade)
            draw_blade(p);
        else if (team)
            draw_team(p);
        else
            draw_gear(p);
        p.panel(0, 987, 1920, 93, 0x061429ff, 0x040b1bff);
        p.line(0, 987, 1920, 0x66dbeed0, 2);
        p.text(72, 1016, 25, "只读预览", cyan);
        p.text(234, 1016, 25, "示例配置    /    未应用", muted);
        p.text(1450, 1018, 22,
               blade  ? "实时模型    /    原生异刃头像"
               : team ? "缓存半身像    +    实时模型"
                      : "实时模型    /    原生饰品分类图标",
               muted);
    }
    void draw_gear(const Paint &p) const {
        p.card(72, 167, 518, 256);
        p.cell(faces, 256, party::driver_face_cell(1), 99, 189, 78);
        p.text(203, 192, 34, "莱克斯");
        p.text(204, 237, 21, "御刃者   /   饰品槽位", muted);
        p.panel(96, 289, 470, 55, 0x13638d89, 0x0b426aad, cyan, 7);
        p.text(120, 300, 28, "01     力量腰带", cyan);
        p.text(120, 363, 28, "02     贝壳项链");
        p.card(72, 459, 518, 470);
        p.text(106, 488, 33, "可用饰品");
        p.text(477, 495, 23, "持有", muted);
        const int ids[] = {4, 6, 5, 3, 0};
        const char *labels[] = {"肌肉腰带", "英雄护腕", "力量戒指", "贝壳项链", "冲刺鞋"};
        const char *qty[] = {"× 2", "× 1", "× 3", "× 2", "× 1"};
        for (int i = 0; i < 5; i++) {
            const float y = 550 + i * 71;
            if (!i)
                p.panel(94, y, 474, 66, 0x956828aa, 0x533b20b0, gold, 10);
            else
                p.line(109, y + 66, 440);
            p.cell(items, 96, ids[i], 116, y + 10, 46);
            p.text(190, y + 14, 30, labels[i], i ? white : gold);
            p.text(485, y + 16, 27, qty[i], i ? muted : gold);
        }
        p.card(1350, 265, 498, 543);
        p.text(1384, 298, 34, "替换预览");
        p.line(1386, 357, 425);
        p.cell(items, 96, 4, 1428, 383, 74);
        p.cell(items, 96, 4, 1696, 383, 74);
        p.text(1573, 396, 42, "→", gold);
        p.text(1406, 476, 28, "力量腰带");
        p.text(1676, 476, 28, "肌肉腰带", gold);
        p.line(1386, 533, 425);
        const char *stats[] = {"力量", "以太力", "敏捷", "灵巧"};
        const char *values[] = {"320", "248", "126", "182"};
        for (int i = 0; i < 4; i++) {
            const float y = 561 + i * 57;
            p.text(1391, y, 28, stats[i], muted);
            p.text(1570, y, 29, values[i]);
            p.text(1668, y, 28, "→", muted);
            p.text(1750, y, 29, i ? values[i] : "352", i ? white : 0x80f6c6ff);
        }
    }
    void draw_blade(const Paint &p) const {
        p.card(72, 164, 848, 765);
        const char *slots[] = {"01    焰   ·   首发", "02    空位", "03    朱雀"};
        for (int i = 0; i < 3; i++) {
            const float x = 105 + i * 270;
            if (i == 1)
                p.panel(x, 196, 246, 62, 0x195585ff, 0x143453ff, cyan, 8);
            p.text(x + 30, 209, 29, slots[i], i == 1 ? cyan : white);
        }
        p.line(105, 288, 779);
        p.text(132, 315, 24, "异刃", muted);
        p.text(430, 315, 24, "属性", muted);
        p.text(555, 315, 24, "定位", muted);
        p.text(724, 315, 24, "状态", muted);
        const int ids[] = {1024, 1014, 1015, 1025, 1029, 1008};
        const char *names[] = {"水分", "绵津见", "红莲", "星织", "七冰", "朱雀"};
        const char *element[] = {"水", "水", "冰", "冰", "冰", "风"};
        const char *role[] = {"攻击", "防御", "防御", "防御", "回复", "攻击"};
        for (int i = 0; i < 6; i++) {
            const float y = 370 + i * 88;
            if (!i)
                p.panel(100, y, 787, 83, 0x66401cee, 0x453524dd, gold, 9);
            else
                p.line(110, y + 83, 768);
            p.cell(faces, 256, party::portrait_for_character(ids[i]).cell, 122, y + 7, 69);
            p.text(221, y + 21, 31, names[i], i ? white : gold);
            p.text(441, y + 22, 29, element[i], i == 5 ? 0x7feaceff : cyan);
            p.text(555, y + 22, 29, role[i]);
            p.text(725, y + 22, 29,
                   i == 1   ? "使用中"
                   : i == 4 ? "派遣中"
                   : i == 5 ? "已装备"
                            : "可装备",
                   i == 1 || i >= 4 ? muted : 0x8af1cdff);
        }
        p.card(1001, 792, 839, 138);
        p.text(1084, 833, 43, "水分");
        p.text(1280, 850, 25, "水属性    /    攻击    /    长枪", cyan);
    }
    void draw_team(const Paint &p) const {
        p.card(72, 166, 850, 760);
        p.text(220, 199, 31, "当前编成", cyan);
        p.text(620, 199, 31, "换位后", cyan);
        p.line(102, 259, 787);
        const int id[] = {1, 2, 4, 6, 3};
        const char *names[] = {"莱克斯", "尼娅", "虎", "梅勒芙", "齐格"};
        for (int i = 0; i < 5; i++) {
            const float y = 282 + 117 * i + (i >= 3 ? 36 : 0);
            const bool swap = i == 0 || i == 3;
            if (i == 0 || i == 3)
                p.text(103, y + 32, 25, i ? "待命" : "出战", cyan);
            if (i == 3)
                p.line(103, y - 25, 785);
            if (swap)
                p.panel(190, y, 702, 102, 0x584423eb, 0x182736f0, 0xd8b566ff, 10);
            for (int k = 0; k < 2; k++) {
                const int j = swap && k ? 3 - i : i;
                const float x = 210 + k * 388;
                p.cell(faces, 256, party::driver_face_cell(id[j]), x, y + 10, 82);
                p.text(x + 101, y + (i ? 31 : 12), 31, names[j], swap ? gold : white);
                if (!i)
                    p.text(x + 101, y + 57, 22, "队长", cyan);
            }
            p.text(520, y + 31, 30, "→", swap ? gold : muted);
        }
        p.card(941, 653, 925, 273);
        p.text(1015, 680, 34, "换位影响");
        p.line(1015, 741, 770);
        const char *key[] = {"连击覆盖", "属性覆盖", "连击路线", "场技达标"};
        const char *val[] = {"4 → 3", "6 → 5", "12 → 10", "546 → 546"};
        for (int i = 0; i < 4; i++) {
            const float x = 1015 + i * 208;
            p.text(x, 773, 25, key[i], muted);
            p.text(x, 824, 32, val[i], i == 3 ? white : 0xffb9a2ff);
        }
    }
};

inline bool render(nxrt::gfx::Renderer &renderer, Sample &sample) {
    std::vector<uint8_t> common;
    nav::ArchiveTable dr, bl;
    if (!nav::read_archive_file("/bdat/common.bdat", common) || !dr.load(common, "CHR_Dr") ||
        !bl.load(common, "CHR_Bl"))
        return false;
    for (unsigned id : {1u, 6u, 1024u}) {
        sample.blade = id == 1024;
        const auto &drivers = sample.blade ? bl : dr;
        if (id < drivers.first || id - drivers.first >= drivers.count)
            return false;
        const auto row = id - drivers.first;
        studio::ModelRequest req{};
        req.model_path = drivers.text(row, "Model");
        req.motion_path = drivers.text(row, "Motion");
        req.key = req.model_path + "#unarmed";
        req.head_bone = "JU_head";
        req.center_bone = "JU_spB";
        req.clip_suffix = "idle";
        sample.team = id == 6;
        studio::request_model(req);
        int ready = 0;
        bool done = false;
        for (int i = 0; i < 360 && !done; ++i) {
            if (i == 3 && id == 1 && !sample.load())
                return false;
            studio::tick(1.f / 60);
            auto model = studio::status();
            if (model.failed)
                return false;
            if (!model.loading && model.has_model && model.active_key == req.key)
                ++ready;
            else
                ready = 0;
            if (ready == 1) {
                studio::set_camera_preset(studio::CameraPreset::Head);
                studio::zoom(-3.2f);
                studio::pan(0.f, sample.team ? -.104f : sample.blade ? -.14f : -.18f);
                studio::orbit(sample.team ? .09f : sample.blade ? .01f : -.53f, -.14f);
                studio::set_expression_mode(studio::ExpressionMode::Neutral);
                studio::set_anim_playing(true);
            }
            sample.live = model.loading ? 0 : model.tex_handle;
            if (ready == 48 && id == 1 && !studio::request_subject_frame())
                return false;
            nxrt::gfx::FrameInfo frame{};
            if (!renderer.begin_frame(&frame))
                return false;
            std::vector<uint8_t> pixels;
            uint32_t w = 0, h = 0;
            const bool capture = ready == 48 || ready == 78;
            if (capture)
                renderer.capture_next_frame(&pixels, &w, &h);
            renderer.end_frame();
            if (capture) {
                const char *file = sample.blade  ? (ready == 48 ? "blade.png" : "blade-motion.png")
                                   : sample.team ? (ready == 48 ? "party.png" : "party-motion.png")
                                                 : (ready == 48 ? "gear.png" : "gear-motion.png");
                if (w != 1920 || h != 1080 || pixels.size() != size_t(w) * h * 4 ||
                    !nxrt::gfx::save_png_rgba(file, pixels.data(), w, h))
                    return false;
                NXLOG_I("alvis", "%s %ux%u model=%s clip=%s t=%.3f", file, w, h, model.active_key.c_str(),
                        model.clip_name.c_str(), model.clip_time);
                done = ready == 78;
            }
            if (id == 1 && !sample.rex && studio::take_subject_frame(pixels, w, h))
                sample.rex = nxrt::play::create_hud_texture_rgba8(w, h, pixels.data(), pixels.size());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!done || !sample.rex)
            return false;
    }
    return true;
}
} // namespace sample
inline int render_shell_sample(nxrt::gfx::Device& device, nxrt::gfx::Renderer& renderer) {
    const char* root = std::getenv("NXRT_FS_ROMFS");
    if (!root || !*root) return 2;
    nxrt::play::StartOptions opts{};
    opts.device = &device;
    opts.renderer = &renderer;
    if (!nxrt::play::start(opts)) return 3;
    nav::mesh_init(root);

    // Deterministic read-only sample snapshot exercising real native portraits and P5-2B layout.
    codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.chapter = 8;
    snap.ng_plus = false;
    snap.unlocked_slots = 3;
    snap.roster.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};
    snap.roster.gear[1].blades = {1001, 1008, 1024, 0, 0};
    snap.roster.gear[2].blades = {1004, 1029, 0, 0, 0};
    snap.roster.gear[4].blades = {1005, 1006, 1007, 0, 0};
    snap.roster.gear[6].blades = {1009, 1014, 0, 0, 0};
    snap.roster.gear[3].blades = {1010, 1025, 0, 0, 0};
    snap.driver_status[1].level = 84;
    snap.driver_status[2].level = 83;
    snap.driver_status[4].level = 82;
    snap.driver_status[6].level = 84;
    snap.driver_status[3].level = 83;
    const auto vm = shell::build_party_view_model(snap);

    shell::ShellController ctrl{};
    bool english = false;
    const auto token = nxrt::gfx::register_canvas(
        nxrt::gfx::CanvasLayerId::ModalHub, {}, [&](const nxrt::gfx::CanvasBuildCtx& c) {
            draw_shell_frame(c, c.safe_rect, 1.0f, ctrl, vm, english);
        });

    auto capture_one = [&](const char* file) -> bool {
        for (int f = 0; f < 4; ++f) {
            nxrt::gfx::FrameInfo frame{};
            if (!renderer.begin_frame(&frame)) return false;
            std::vector<uint8_t> pixels;
            uint32_t w = 0, h = 0;
            const bool want = (f == 3);
            if (want) renderer.capture_next_frame(&pixels, &w, &h);
            renderer.end_frame();
            if (want) {
                if (w != 1920 || h != 1080 || pixels.size() != size_t(w) * h * 4 ||
                    !nxrt::gfx::save_png_rgba(file, pixels.data(), w, h))
                    return false;
                NXLOG_I("alvis", "p52b %s %ux%u", file, w, h);
            }
        }
        return true;
    };

    bool ok = token != 0;
    if (ok) {
        english = false;
        ctrl.select_section(shell::Section::Party);
        ctrl.set_focus_zone(shell::FocusZone::Content);
        ok = capture_one("p52b-party-zh.png");
    }
    if (ok) {
        english = true;
        ctrl.select_section(shell::Section::Party);
        ctrl.set_focus_zone(shell::FocusZone::LeftRail);
        ok = capture_one("p52b-party-en.png");
    }
    if (ok) {
        english = false;
        ctrl.select_section(shell::Section::Character);
        ctrl.set_focus_zone(shell::FocusZone::Content);
        ok = capture_one("p52b-character-zh.png");
    }

    renderer.wait_idle();
    nxrt::gfx::unregister_canvas(token);
    shutdown_shell();
    ui::reset_atlas_cache();
    nav::mesh_shutdown();
    nxrt::play::stop();
    nxrt::play::release_overlay();
    return ok ? 0 : 4;
}

inline int render_party_p53a_sample(nxrt::gfx::Device& device, nxrt::gfx::Renderer& renderer) {
    const char* root = std::getenv("NXRT_FS_ROMFS");
    if (!root || !*root) return 2;
    nxrt::play::StartOptions opts{};
    opts.device = &device;
    opts.renderer = &renderer;
    if (!nxrt::play::start(opts)) return 3;
    nav::mesh_init(root);

    codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.chapter = 8;
    snap.unlocked_slots = 3;
    snap.roster.unlocked = 3;
    snap.roster.scenario = 8000;
    snap.roster.leader_kind = 3;
    snap.roster.leader_id = 1;
    snap.roster.control = {1, 2, 3};
    snap.roster.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};
    snap.roster.gear[1].blades = {1001, 1008, 1024, 0, 0};
    snap.roster.gear[2].blades = {1004, 1029, 0, 0, 0};
    snap.roster.gear[4].blades = {1005, 1006, 1007, 0, 0};
    snap.roster.gear[6].blades = {1009, 1014, 0, 0, 0};
    snap.roster.gear[3].blades = {1010, 1025, 0, 0, 0};
    snap.driver_status[1].level = 84;
    snap.driver_status[2].level = 83;
    snap.driver_status[4].level = 82;
    snap.driver_status[6].level = 84;
    snap.driver_status[3].level = 83;
    const auto vm = shell::build_party_view_model(snap);

    party_ui::PartyLiveGate gate{};
    gate.in_game = true;
    gate.epoch = 42;
    gate.roster = snap.roster;

    party_ui::PartyImpactSummary impact{};
    impact.available = true;
    impact.db_loaded = true;
    impact.chain_before = 4; impact.chain_after = 3;
    impact.elements_before = 6; impact.elements_after = 5;
    impact.routes_before = 12; impact.routes_after = 10; impact.routes_total = 25;
    impact.field_before = 546; impact.field_after = 546; impact.field_total = 663;
    impact.detail_lines_zh = {"- 水属性", "- 猛击武技覆盖"};
    impact.detail_lines_en = {"- Water", "- Smash coverage"};

    shell::ShellController ctrl{};
    party_ui::PartySwapController swap{};
    bool english = false;
    double now_sec = 10.0;

    const auto token = nxrt::gfx::register_canvas(
        nxrt::gfx::CanvasLayerId::ModalHub, {}, [&](const nxrt::gfx::CanvasBuildCtx& c) {
            ShellRenderBundle bundle{};
            bundle.swap = &swap;
            bundle.party_gate = &gate;
            bundle.impact = &impact;
            bundle.party_subtab = blades_ui::PartySubTab::Formation;
            bundle.now_sec = now_sec;
            draw_shell_frame(c, c.safe_rect, 1.0f, ctrl, vm, english, &bundle);
        });

    auto capture_one = [&](const char* file) -> bool {
        for (int f = 0; f < 4; ++f) {
            nxrt::gfx::FrameInfo frame{};
            if (!renderer.begin_frame(&frame)) return false;
            std::vector<uint8_t> pixels;
            uint32_t w = 0, h = 0;
            const bool want = (f == 3);
            if (want) renderer.capture_next_frame(&pixels, &w, &h);
            renderer.end_frame();
            if (want) {
                if (w != 1920 || h != 1080 || pixels.size() != size_t(w) * h * 4 ||
                    !nxrt::gfx::save_png_rgba(file, pixels.data(), w, h))
                    return false;
                NXLOG_I("alvis", "p53a %s %ux%u", file, w, h);
            }
        }
        return true;
    };

    bool ok = token != 0;
    if (ok) {
        english = false;
        ctrl.select_section(shell::Section::Party);
        ctrl.set_focus_zone(shell::FocusZone::Content);
        ctrl.page_memory(shell::Section::Party).selected = 3;  // focus 04 Morag
        swap.start_select_target(0, gate, now_sec);            // source 01 Rex
        ok = capture_one("p53a-select-target-zh.png");
    }
    if (ok) {
        english = false;
        swap.stage_swap(0, 3, gate, now_sec);                  // 1 <-> 4 Rex <-> Morag
        now_sec = 13.0;                                        // 17s remaining
        ok = capture_one("p53a-swap-review-zh.png");
    }
    if (ok) {
        english = true;
        ok = capture_one("p53a-swap-review-en.png");
    }

    renderer.wait_idle();
    nxrt::gfx::unregister_canvas(token);
    shutdown_shell();
    ui::reset_atlas_cache();
    nav::mesh_shutdown();
    nxrt::play::stop();
    nxrt::play::release_overlay();
    return ok ? 0 : 4;
}

inline int render_p53b_sample(nxrt::gfx::Device& device, nxrt::gfx::Renderer& renderer) {
    const char* root = std::getenv("NXRT_FS_ROMFS");
    if (!root || !*root) return 2;
    nxrt::play::StartOptions opts{};
    opts.device = &device;
    opts.renderer = &renderer;
    if (!nxrt::play::start(opts)) return 3;
    nav::mesh_init(root);

    codex::LiveProgressSnapshot snap{};
    snap.valid = true;
    snap.in_game = true;
    snap.chapter = 8;
    snap.unlocked_slots = 3;
    snap.roster.unlocked = 3;
    snap.roster.scenario = 8000;
    snap.roster.leader_kind = 3;
    snap.roster.leader_id = 1;
    snap.roster.control = {1, 2, 3};
    snap.roster.overdrives = 3;
    snap.roster.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};
    snap.roster.gear[1].blades = {1001, 0, 1008, 1002, 0};
    snap.roster.gear[1].bonded = {1, 0, 1, 1, 0};
    snap.roster.gear[2].blades = {1004, 0, 0, 0, 0};
    snap.roster.gear[2].bonded = {2, 0, 0, 0, 0};
    snap.roster.gear[4].blades = {1005, 1006, 1007, 0, 0};
    snap.roster.gear[6].blades = {1009, 1014, 0, 0, 0};
    snap.roster.gear[3].blades = {1010, 0, 0, 0, 0};
    snap.driver_status[1].level = 84; snap.driver_status[1].blades = {1001, 0, 1008}; snap.driver_status[1].lead_blade = 1001; snap.driver_status[1].arts[1] = {10, 0, 0};
    snap.driver_status[2].level = 83; snap.driver_status[2].blades = {1004, 0, 0}; snap.driver_status[2].lead_blade = 1004; snap.driver_status[2].arts[2] = {20, 0, 0};
    snap.driver_status[4].level = 82; snap.driver_status[4].blades = {1005, 1006, 1007}; snap.driver_status[4].lead_blade = 1005; snap.driver_status[4].arts[3] = {30, 0, 0};

    auto add_bl = [&](uint16_t id, uint16_t bond, uint16_t own, uint8_t elem, uint8_t wt, uint8_t state = 1,
                      uint16_t fsk = 0, uint8_t flv = 0) {
        auto& bs = snap.blade_status[id];
        bs.state = state;
        bs.bonded_driver = bond;
        bs.owner_driver = own;
        bs.element = elem;
        bs.weapon_type = wt;
        bs.hana_element = elem;
        bs.hana_role = 2;
        if (fsk) bs.field_skills[0] = {fsk, flv};
        const uint16_t idx = static_cast<uint16_t>(id - (id >= 1014 && id <= 1189 ? 994 : 1001));
        snap.roster.records.push_back({id, state, bond, own, idx, 0, 0, wt});
    };
    add_bl(1001, 1, 1, 1, 1, 1, 1, 3);  // Pyra: Fire Mastery Lv.3
    add_bl(1008, 1, 1, 3, 1, 1, 3, 3);  // Roc: Wind Mastery Lv.3
    add_bl(1024, 1, 0, 2, 1, 1, 2, 2);  // Praxis: Water Mastery Lv.2 + Superstrength Lv.1
    snap.blade_status[1024].field_skills[1] = {5, 1};
    add_bl(1014, 6, 6, 2, 4, 1, 2, 3);  // Aegaeon
    add_bl(1015, 1, 0, 6, 4, 1, 4, 2);  // Godfrey
    add_bl(1029, 2, 0, 6, 2, 2, 4, 3);  // Ursula (Merc)
    add_bl(1004, 2, 2, 2, 2, 1, 2, 3);  // Dromarch
    add_bl(1005, 4, 4, 4, 3, 1, 1, 2);  // Poppi alpha
    add_bl(1006, 4, 4, 1, 3, 1, 1, 2);  // Poppi QT
    add_bl(1007, 4, 4, 6, 3, 1, 4, 3);  // Poppi QTpi
    snap.roster.mercs[0] = 1029;
    snap.roster.teams[0] = 1;
    snap.roster.missions[0] = 101;

    guide::world::Index db{};
    auto add_blade_name = [&](uint16_t id, const char* zh, const char* en) {
        guide::world::BladeEntry e{};
        e.id = id;
        e.name = {zh, en};
        db.showcase.blades.push_back(std::move(e));
    };
    add_blade_name(1001, "焰", "Pyra");
    add_blade_name(1002, "光", "Mythra");
    add_blade_name(1004, "白虎", "Dromarch");
    add_blade_name(1005, "花JS", "Poppi alpha");
    add_blade_name(1006, "花JK", "Poppi QT");
    add_blade_name(1007, "花JD", "Poppi QTpi");
    add_blade_name(1008, "朱雀", "Roc");
    add_blade_name(1009, "迦具土", "Brighid");
    add_blade_name(1010, "彩歌", "Pandoria");
    add_blade_name(1014, "绵津见", "Aegaeon");
    add_blade_name(1015, "红莲", "Godfrey");
    add_blade_name(1024, "水分", "Praxis");
    add_blade_name(1029, "七冰", "Ursula");
    db.driver_classes[{0, 1, 1}] = {"大师攻击者", "Master Attacker"};
    db.driver_classes[{1, 1, 1}] = {"大师攻击者", "Master Attacker"};
    db.weapon_roles = {{1, 1}, {2, 3}, {3, 2}, {4, 2}};
    for (uint32_t e = 1; e <= 8; ++e) db.hana_elements[e] = static_cast<uint8_t>(e);
    db.hana_roles[2] = 2;
    db.wpn_type_names[1] = {"圣杯之剑 / 长枪", "Aegis / Megalance"};
    db.wpn_type_names[2] = {"双环 / 拳套", "Twin Rings / Knuckle"};
    db.wpn_type_names[3] = {"人造盾剑", "Poppi"};
    db.wpn_type_names[4] = {"武士刀 / 盾锤", "Katana / Shield Hammer"};
    db.arts_by_weapon[{1, 1}] = {10};
    db.arts_by_weapon[{2, 2}] = {20};
    db.arts_by_weapon[{4, 3}] = {30};
    db.art_details[10].combo_mask = 1u << 0;
    db.art_details[20].combo_mask = 1u << 1;
    db.art_details[30].combo_mask = 1u << 2;
    db.blade_routes = {{1, 2, 1}, {1, 2, 6}, {2, 2, 2}, {3, 3, 4}, {4, 1, 3}, {6, 2, 3}};
    db.field_names[1] = {"火属性之力", "Fire Mastery"};
    db.field_names[2] = {"水属性之力", "Water Mastery"};
    db.field_names[3] = {"风属性之力", "Wind Mastery"};
    db.field_names[4] = {"冰属性之力", "Ice Mastery"};
    db.field_names[5] = {"怪力", "Superstrength"};
    auto add_check = [&](uint16_t sk, uint8_t lv) {
        guide::world::FieldCheck fc{};
        fc.needs[0] = {sk, lv};
        db.field_checks.push_back(fc);
    };
    add_check(1, 5);
    add_check(1, 9);
    add_check(2, 5);
    db.field_individual.push_back({1, 3});

    const auto vm = shell::build_party_view_model(snap);
    blades_ui::BladeLiveGate bgate{true, false, false, 77, true, snap.roster};
    blades_ui::BladeEditController bedit{};
    bedit.set_driver(1);
    auto brows = guide::blades::collect(db, snap, 1);
    int praxis_idx = 0;
    for (int i = 0; i < static_cast<int>(brows.size()); ++i) {
        if (brows[static_cast<size_t>(i)].id == 1024) { praxis_idx = i; break; }
    }
    bedit.set_selection(praxis_idx, static_cast<int>(brows.size()), 6, 1024, false, 1.0);
    const auto bacts = blades_ui::collect_blade_actions(bgate, 1, brows[static_cast<size_t>(praxis_idx)]);

    const auto frep = guide::field::analyze(db, snap);
    blades_ui::FieldSkillsState fstate{};
    const auto fids = blades_ui::collect_field_skill_ids(frep, fstate.mode);
    const std::vector<guide::FieldLink> flinks{{guide::FieldLinkKind::Blade, 1001}};

    shell::ShellController ctrl{};
    ctrl.select_section(shell::Section::Party);
    ctrl.set_focus_zone(shell::FocusZone::Content);
    blades_ui::PartySubTab subtab = blades_ui::PartySubTab::Blades;

    const auto token = nxrt::gfx::register_canvas(
        nxrt::gfx::CanvasLayerId::ModalHub, {}, [&](const nxrt::gfx::CanvasBuildCtx& c) {
            ShellRenderBundle bundle{};
            bundle.party_subtab = subtab;
            bundle.blade_edit = &bedit;
            bundle.blade_gate = &bgate;
            bundle.live_snap = &snap;
            bundle.codex_db = &db;
            bundle.blade_rows = &brows;
            bundle.blade_actions = &bacts;
            bundle.field_state = &fstate;
            bundle.field_report = &frep;
            bundle.field_skill_ids = &fids;
            bundle.field_links = &flinks;
            bundle.now_sec = 2.0;
            draw_shell_frame(c, c.safe_rect, 1.0f, ctrl, vm, false, &bundle);
        });

    auto capture_one = [&](const char* file) -> bool {
        for (int f = 0; f < 4; ++f) {
            nxrt::gfx::FrameInfo frame{};
            if (!renderer.begin_frame(&frame)) return false;
            std::vector<uint8_t> pixels;
            uint32_t w = 0, h = 0;
            const bool want = (f == 3);
            if (want) renderer.capture_next_frame(&pixels, &w, &h);
            renderer.end_frame();
            if (want) {
                if (w != 1920 || h != 1080 || pixels.size() != size_t(w) * h * 4 ||
                    !nxrt::gfx::save_png_rgba(file, pixels.data(), w, h))
                    return false;
                NXLOG_I("alvis", "p53b %s %ux%u", file, w, h);
            }
        }
        return true;
    };

    bool ok = token != 0;
    if (ok) { subtab = blades_ui::PartySubTab::Blades; ok = capture_one("p53b-blades-zh.png"); }
    if (ok) { subtab = blades_ui::PartySubTab::Synergy; ok = capture_one("p53b-synergy-zh.png"); }
    if (ok) { subtab = blades_ui::PartySubTab::FieldSkills; ok = capture_one("p53b-field-zh.png"); }

    renderer.wait_idle();
    nxrt::gfx::unregister_canvas(token);
    shutdown_shell();
    ui::reset_atlas_cache();
    nav::mesh_shutdown();
    nxrt::play::stop();
    nxrt::play::release_overlay();
    return ok ? 0 : 4;
}

inline int render_sample(nxrt::gfx::Device &device, nxrt::gfx::Renderer &renderer) {
    if (const char* mode = std::getenv("XC2_ALVIS_RENDER_SAMPLE")) {
        if (std::string(mode) == "p52b") return render_shell_sample(device, renderer);
        if (std::string(mode) == "p53a") return render_party_p53a_sample(device, renderer);
        if (std::string(mode) == "p53b") return render_p53b_sample(device, renderer);
    }
    const char *root = std::getenv("NXRT_FS_ROMFS");
    if (!root || !*root)
        return 2;
    nxrt::play::StartOptions opts{};
    opts.device = &device;
    opts.renderer = &renderer;
    if (!nxrt::play::start(opts))
        return 3;
    nav::mesh_init(root);
    studio::init();
    studio::set_active(true);
    studio::set_subject_only(true);
    studio::set_studio_theme(studio::StudioTheme::CloudSea);
    studio::set_viewport_aspect(1.f);
    sample::Sample scene;
    const auto token =
        nxrt::gfx::register_canvas(nxrt::gfx::CanvasLayerId::ModalHub, {}, [&](const auto &c) { scene.draw(c); });
    const bool ok = token && sample::render(renderer, scene);
    renderer.wait_idle();
    nxrt::gfx::unregister_canvas(token);
    studio::set_subject_only(false);
    studio::shutdown();
    ui::reset_atlas_cache();
    nav::mesh_shutdown();
    nxrt::play::stop();
    nxrt::play::release_overlay();
    return ok ? 0 : 4;
}
} // namespace xc2::alvis
