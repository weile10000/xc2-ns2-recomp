// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/ui/xc2_quick_hub_logic.h (no game data or Vulkan required).

#include <cmath>
#include <cstdio>
#include <cstdint>

#include "../src/ui/xc2_quick_hub_logic.h"
#include "../src/ui/xc2_hub_language.h"

namespace {

using namespace xc2::ui::logic;

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                                \
    do {                                                                                                 \
        if (!(cond)) {                                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

#define EXPECT_EQ(actual, expected)                                                                      \
    do {                                                                                                 \
        const auto _a = (actual);                                                                        \
        const auto _e = (expected);                                                                      \
        if (!(_a == _e)) {                                                                               \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s (%lld vs %lld)\n", __FILE__, __LINE__, #actual,   \
                         #expected, static_cast<long long>(_a), static_cast<long long>(_e));             \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

void test_21x9_safe_rect_hit_test() {
    // 3440x1440 ultrawide -> centered 16:9 safe rect is 2560x1440 at x = 440.
    const Rect2D safe{440.f, 0.f, 2560.f, 1440.f};
    float ox = 0.f, oy = 0.f;
    // Left letterbox bar (x = 200) must be rejected.
    EXPECT_TRUE(!map_mouse_in_safe_rect(200.f / 3440.f, 0.5f, 3440.f, 1440.f, safe, &ox, &oy));
    // Right letterbox bar (x = 3200) must be rejected.
    EXPECT_TRUE(!map_mouse_in_safe_rect(3200.f / 3440.f, 0.5f, 3440.f, 1440.f, safe, &ox, &oy));
    // Center inside safe rect must succeed.
    EXPECT_TRUE(map_mouse_in_safe_rect(0.5f, 0.5f, 3440.f, 1440.f, safe, &ox, &oy));
    EXPECT_TRUE(std::fabs(ox - 1720.f) < 0.01f);
    EXPECT_TRUE(std::fabs(oy - 720.f) < 0.01f);
    // Out-of-bounds normalized coords rejected.
    EXPECT_TRUE(!map_mouse_in_safe_rect(-0.1f, 0.5f, 1920.f, 1080.f, {0, 0, 1920, 1080}, &ox, &oy));
}

void test_wrap_and_scroll() {
    EXPECT_EQ(wrap_index(-1, 8), 7);
    EXPECT_EQ(wrap_index(8, 8), 0);
    EXPECT_EQ(wrap_index(3, 8), 3);
    EXPECT_EQ(wrap_index(5, 0), 0);

    // 8 rows total, 6 visible.
    EXPECT_EQ(adjust_scroll_offset(0, 0, 6, 8), 0);
    EXPECT_EQ(adjust_scroll_offset(5, 0, 6, 8), 0);
    EXPECT_EQ(adjust_scroll_offset(6, 0, 6, 8), 1);
    EXPECT_EQ(adjust_scroll_offset(7, 0, 6, 8), 2);
    EXPECT_EQ(adjust_scroll_offset(1, 2, 6, 8), 1);
    EXPECT_EQ(adjust_scroll_offset(3, 0, 6, 4), 0);
}

void test_repeater_and_stick_gate() {
    DirectionalRepeater r;
    // Rising edge fires immediately.
    EXPECT_TRUE(r.update(true, 0.005f));
    // Held below initial delay -> no repeat.
    for (int i = 0; i < 60; ++i) {
        EXPECT_TRUE(!r.update(true, 0.005f));
    }
    // Cross initial delay + repeat period -> fires repeat.
    int fires = 0;
    for (int i = 0; i < 60; ++i) {
        if (r.update(true, 0.005f)) ++fires;
    }
    EXPECT_TRUE(fires >= 2);
    // Release resets immediately.
    EXPECT_TRUE(!r.update(false, 0.005f));
    EXPECT_TRUE(r.update(true, 0.005f));

    StickAxisGate g;
    EXPECT_EQ(g.update(12000), 0);
    EXPECT_EQ(g.update(20000), 1);
    EXPECT_EQ(g.update(11000), 1);   // hysteresis holds
    EXPECT_EQ(g.update(9000), 0);    // below release drops to 0
    EXPECT_EQ(g.update(-20000), -1);
    EXPECT_EQ(g.update(20000), 1);   // direct flip works
}

void test_toast_queue_and_layout() {
    ToastQueue q;
    EXPECT_TRUE(q.empty());
    q.push("A", "subA", 0xFFFFFFFFu, 1.0f);
    q.push("B", "subB", 0xFFFFFFFFu, 2.0f);
    q.push("C", "subC", 0xFFFFFFFFu, 2.0f);
    q.push("D", "subD", 0xFFFFFFFFu, 2.0f);
    EXPECT_EQ(q.items().size(), ToastQueue::kMaxVisible);
    EXPECT_TRUE(q.items()[0].title == "B");

    // Advance 2.5 seconds in small ticks -> all expire cleanly.
    for (int i = 0; i < 50; ++i) q.tick(0.05f);
    EXPECT_TRUE(q.empty());

    const HubLayout L = compute_hub_layout({0.f, 0.f, 1920.f, 1080.f}, 1.0f, 1.0f);
    EXPECT_TRUE(L.panel.w > 800.f && L.panel.h > 600.f);
    EXPECT_TRUE(L.panel.y >= 36.f);
    EXPECT_TRUE(L.body.y >= L.tab_bar.y + L.tab_bar.h + 14.f);
    EXPECT_TRUE(L.footer.y > L.body.y + L.body.h);

    // 21:9 ultrawide (3440x1440) and short window (1280x600): panel & header stay cleanly clear of top edge.
    const HubLayout L_uw = compute_hub_layout({440.f, 0.f, 2560.f, 1440.f}, 1440.f / 1080.f, 1.0f);
    EXPECT_TRUE(L_uw.panel.y >= 36.f * (1440.f / 1080.f));
    EXPECT_TRUE(L_uw.body.y > L_uw.tab_bar.y + L_uw.tab_bar.h);
    const HubLayout L_short = compute_hub_layout({106.f, 0.f, 1066.f, 600.f}, 600.f / 1080.f, 1.0f);
    EXPECT_TRUE(L_short.panel.y >= 16.f);
    EXPECT_TRUE(L_short.footer.y + L_short.footer.h <= 600.f);

    // Fullscreen Expanded layout fills 16:9 safe_rect with narrow margins across 1080p / 21:9 / 4K.
    const HubLayout L_exp = compute_hub_layout({0.f, 0.f, 1920.f, 1080.f}, 1.0f, 1.0f, true);
    EXPECT_TRUE(L_exp.panel.w > 1800.f && L_exp.panel.h > 1000.f);
    EXPECT_TRUE(L_exp.panel.x >= 16.f && L_exp.panel.x + L_exp.panel.w <= 1920.f - 16.f);
    EXPECT_TRUE(L_exp.panel.y >= 12.f && L_exp.panel.y + L_exp.panel.h <= 1080.f - 12.f);
    EXPECT_TRUE(L_exp.body.w > L.body.w * 1.8f && L_exp.body.h > L.body.h * 1.4f);

    const HubLayout L_uw_exp = compute_hub_layout({440.f, 0.f, 2560.f, 1440.f}, 1440.f / 1080.f, 1.0f, true);
    EXPECT_TRUE(L_uw_exp.panel.x >= 440.f && L_uw_exp.panel.x + L_uw_exp.panel.w <= 440.f + 2560.f);
    EXPECT_TRUE(L_uw_exp.body.w > 2400.f);
}

}  // namespace

int main() {
    using namespace xc2::ui;
    for (float sc : {0.5f, 1.f, 2.f}) {
        const Rect2D bar{100, 70, 932*sc, 34*sc};
        const auto exp = expand_button(bar, sc);
        const auto fnt = font_scale_button(bar, sc);
        const auto zh = language_button(bar, false, sc);
        const auto en = language_button(bar, true, sc);
        // Font-size button sits cleanly between Expand and "[G / R3]" + "中文 / EN"
        EXPECT_TRUE(exp.x + exp.w <= fnt.x - 4.f * sc);
        EXPECT_TRUE(fnt.x + fnt.w <= zh.x - 68.f * sc);
        // 3, 4, 5, and 6 top-level Hub tabs must all stay strictly left of Expand + Font + "[G / R3]" + "中文 / EN"
        for (int ntabs : {3, 4, 5, 6}) {
            const auto tab = compute_tab_rect(bar, ntabs - 1, ntabs, sc);
            EXPECT_TRUE(tab.x + tab.w <= exp.x - 4.f * sc);
        }
        EXPECT_TRUE(en.x > zh.x + zh.w);
        EXPECT_TRUE(point_in_rect(en.x + 20*sc, en.y + 15*sc, en));
        EXPECT_TRUE(!point_in_rect(en.x + 20*sc, en.y + 15*sc, zh));
        EXPECT_TRUE(point_in_rect(fnt.x + 20*sc, fnt.y + 15*sc, fnt));
        EXPECT_TRUE(!point_in_rect(fnt.x + 20*sc, fnt.y + 15*sc, exp));
    }
    EXPECT_EQ(hub_text_scale_percent(next_hub_text_scale(1.00f)), 115);
    EXPECT_EQ(hub_text_scale_percent(next_hub_text_scale(1.15f)), 130);
    EXPECT_EQ(hub_text_scale_percent(next_hub_text_scale(1.30f)), 100);
    hub_language.store(HubLanguage::English);
    EXPECT_TRUE(hub_message("自动保存 02") == "Auto 02");
    EXPECT_TRUE(hub_message("第 3 章 · 战争 · 二周目") == "Chapter 3 · NG+");
    EXPECT_TRUE(hub_message("2026 [载入前备份]") == "2026 [Pre-load]");
    EXPECT_TRUE(hub_message("Slot 42") == "Slot 42");
    for (const auto& phrase : hub_phrases) {
        EXPECT_TRUE(!phrase.original.empty());
        EXPECT_TRUE(hub_message(phrase.original) == phrase.english);
    }
    hub_language.store(HubLanguage::Chinese);
    EXPECT_TRUE(hub_message("自动保存 02") == "自动保存 02");
    test_21x9_safe_rect_hit_test();
    test_wrap_and_scroll();
    test_repeater_and_stick_gate();
    test_toast_queue_and_layout();
    if (g_failures) {
        std::fprintf(stderr, "test_quick_hub_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_quick_hub_logic: ALL PASS\n");
    return 0;
}
