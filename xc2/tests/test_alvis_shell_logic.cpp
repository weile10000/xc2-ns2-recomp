// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_shell_logic.h (P5-2B common framework).
// Zero Vulkan or Guest dependencies.

#include "../src/alvis/xc2_alvis_shell_logic.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace {

using namespace xc2::alvis::shell;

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

bool rects_overlap(const Rect2D& a, const Rect2D& b) {
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}

void test_layout_across_resolutions() {
    struct Case {
        Rect2D safe;
        float sc;
        bool expect_compact;
    };
    const Case cases[] = {
        {{0.f, 0.f, 1280.f, 720.f}, 720.f / 1080.f, true},
        {{0.f, 0.f, 1920.f, 1080.f}, 1.0f, false},
        {{0.f, 0.f, 2560.f, 1440.f}, 1440.f / 1080.f, false},
        {{0.f, 0.f, 3840.f, 2160.f}, 2.0f, false},
        {{440.f, 0.f, 2560.f, 1440.f}, 1440.f / 1080.f, false},  // 3440x1440 ultrawide 16:9 safe zone
    };
    for (const auto& tc : cases) {
        const auto L = compute_shell_layout(tc.safe, tc.sc);
        EXPECT_EQ(L.compact, tc.expect_compact);
        EXPECT_TRUE(L.left_rail.x >= tc.safe.x - 0.1f);
        EXPECT_TRUE(L.left_rail.w >= 170.f * tc.sc && L.left_rail.w <= 270.f * tc.sc);
        EXPECT_TRUE(!rects_overlap(L.left_rail, L.header));
        EXPECT_TRUE(!rects_overlap(L.left_rail, L.workspace));
        EXPECT_TRUE(!rects_overlap(L.left_rail, L.footer));
        EXPECT_TRUE(!rects_overlap(L.header, L.workspace));
        EXPECT_TRUE(!rects_overlap(L.workspace, L.footer));
        EXPECT_TRUE(L.footer.y + L.footer.h <= tc.safe.y + tc.safe.h + 0.1f);
        // Bottom rail buttons must stay below the last section button.
        const auto& last_nav = L.nav_items[kSectionCount - 1];
        EXPECT_TRUE(last_nav.y + last_nav.h < L.lang_btn.y);
        EXPECT_TRUE(L.lang_btn.y + L.lang_btn.h < L.return_f2_btn.y);
        EXPECT_TRUE(L.return_f2_btn.y + L.return_f2_btn.h <= L.left_rail.y + L.left_rail.h);

        const auto G = compute_party_geometry(L, tc.sc);
        EXPECT_TRUE(!rects_overlap(G.left_card, G.right_card));
        EXPECT_TRUE(G.list.visible_rows >= 4);

        const auto three = split_three_col(L.workspace, 0.30f, 0.34f, 16.f * tc.sc);
        EXPECT_TRUE(!rects_overlap(three.left, three.center));
        EXPECT_TRUE(!rects_overlap(three.center, three.right));
    }
}

void test_gamepad_navigation_and_f2_return() {
    const Rect2D safe{0.f, 0.f, 1920.f, 1080.f};
    const auto L = compute_shell_layout(safe, 1.0f);
    const auto G = compute_party_geometry(L, 1.0f);
    ShellController ctrl;

    EXPECT_EQ(static_cast<int>(ctrl.active_section()), static_cast<int>(Section::Party));
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::Content));

    // Move down twice in Party content list & cycle filter to Active (1).
    ShellInput in{};
    in.now_sec = 1.0;
    in.down = true;
    ctrl.handle_input(in, L, G, 1.0f, 5, kPartyFilterCount);
    ctrl.handle_input(in, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(ctrl.page_memory(Section::Party).selected, 2);

    in = {};
    in.now_sec = 1.2;
    in.action_x = true;
    ctrl.handle_input(in, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(ctrl.page_memory(Section::Party).filter, 1);

    // Directional Left in Content must stay strictly locked in Content (Scheme 2); only B returns to LeftRail!
    in = {};
    in.now_sec = 1.3;
    in.left = true;
    ctrl.handle_input(in, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::Content));

    in = {};
    in.now_sec = 1.35;
    in.cancel = true;
    ctrl.handle_input(in, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::LeftRail));
    EXPECT_EQ(ctrl.rail_cursor(), 0);

    // Move Down to Character (1) -> active section updates, Party memory stays preserved!
    in = {};
    in.now_sec = 1.4;
    in.down = true;
    ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.active_section()), static_cast<int>(Section::Character));
    EXPECT_EQ(ctrl.page_memory(Section::Party).selected, 2);
    EXPECT_EQ(ctrl.page_memory(Section::Party).filter, 1);

    // Directional Right in LeftRail must NOT leak into Content; press A/Confirm to lock into Content.
    in = {};
    in.now_sec = 1.45;
    in.right = true;
    ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::LeftRail));

    in = {};
    in.now_sec = 1.5;
    in.confirm = true;
    ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::Content));

    in = {};
    in.now_sec = 1.6;
    in.confirm = true;
    auto cmd = ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(CommandKind::JumpLegacyModule));
    EXPECT_TRUE(cmd.module_id && std::string(cmd.module_id) == "wardrobe");

    // Press B/Cancel in Content -> moves back to LeftRail; press B again in LeftRail -> ReturnToF2!
    in = {};
    in.now_sec = 1.7;
    in.cancel = true;
    cmd = ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(CommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::LeftRail));

    cmd = ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(CommandKind::ReturnToF2));

    // Stepping down to ReturnF2 item and pressing A also emits ReturnToF2.
    for (int i = 0; i < 10; ++i) {
        in = {};
        in.now_sec = 2.0 + i * 0.1;
        in.down = true;
        ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    }
    EXPECT_EQ(ctrl.rail_cursor(), kRailReturnF2Index);
    in = {};
    in.now_sec = 3.5;
    in.confirm = true;
    cmd = ctrl.handle_input(in, L, G, 1.0f, 0, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(CommandKind::ReturnToF2));
}

void test_mouse_and_stale_confirmation_clearing() {
    const Rect2D safe{0.f, 0.f, 1920.f, 1080.f};
    const auto L = compute_shell_layout(safe, 1.0f);
    const auto G = compute_party_geometry(L, 1.0f);
    ShellController ctrl;

    // Arm a confirmation at t = 10.0s (expires at t = 30.0s).
    ctrl.arm_confirmation("确认换位", "Confirm swap", 10.0);
    EXPECT_TRUE(ctrl.confirmation().active);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::ModalConfirm));

    // Clicking background nav rail while modal is open must NOT switch pages (no click-through).
    ShellInput click{};
    click.now_sec = 12.0;
    click.mouse_in_safe = true;
    click.mouse_click = true;
    click.mouse_x = L.nav_items[2].x + 20.f;
    click.mouse_y = L.nav_items[2].y + 20.f;
    ctrl.handle_input(click, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.active_section()), static_cast<int>(Section::Party));
    EXPECT_TRUE(ctrl.confirmation().active);

    // Passing 20s timeout automatically expires & clears confirmation.
    EXPECT_TRUE(ctrl.tick_expiry(30.5));
    EXPECT_TRUE(!ctrl.confirmation().active);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::Content));

    // Re-arm and switch sections programmatically -> confirmation is cleared immediately.
    ctrl.arm_confirmation("确认", "Confirm", 31.0);
    EXPECT_TRUE(ctrl.confirmation().active);
    ctrl.select_section(Section::Inventory);
    EXPECT_TRUE(!ctrl.confirmation().active);

    // Mouse click on Party nav item switches back; click row 3 selects row 3.
    click = {};
    click.now_sec = 32.0;
    click.mouse_in_safe = true;
    click.mouse_click = true;
    click.mouse_x = L.nav_items[0].x + 30.f;
    click.mouse_y = L.nav_items[0].y + 20.f;
    ctrl.handle_input(click, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(ctrl.active_section()), static_cast<int>(Section::Party));

    const auto r3 = G.list.row_rect(3);
    click.mouse_x = r3.x + 20.f;
    click.mouse_y = r3.y + 20.f;
    ctrl.handle_input(click, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(ctrl.page_memory(Section::Party).selected, 3);
    EXPECT_EQ(static_cast<int>(ctrl.focus_zone()), static_cast<int>(FocusZone::Content));

    // Mouse click on Return F2 button emits ReturnToF2.
    click.mouse_x = L.return_f2_btn.x + 20.f;
    click.mouse_y = L.return_f2_btn.y + 15.f;
    const auto cmd = ctrl.handle_input(click, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(CommandKind::ReturnToF2));

    // Mouse click on Language toggle emits ToggleLanguage.
    click.mouse_x = L.lang_btn.x + 20.f;
    click.mouse_y = L.lang_btn.y + 15.f;
    const auto lcmd = ctrl.handle_input(click, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(static_cast<int>(lcmd.kind), static_cast<int>(CommandKind::ToggleLanguage));

    // Mouse wheel outside list viewport must NOT change selection.
    ShellInput wheel{};
    wheel.now_sec = 33.0;
    wheel.mouse_in_safe = true;
    wheel.mouse_x = G.right_card.x + 40.f;
    wheel.mouse_y = G.right_card.y + 40.f;
    wheel.mouse_wheel_y = -1.f;
    ctrl.handle_input(wheel, L, G, 1.0f, 5, kPartyFilterCount);
    EXPECT_EQ(ctrl.page_memory(Section::Party).selected, 3);
}

void test_party_view_model() {
    xc2::codex::LiveProgressSnapshot snap{};
    // Empty / invalid snapshot handled safely.
    const auto empty_vm = build_party_view_model(snap);
    EXPECT_TRUE(!empty_vm.valid);
    EXPECT_EQ(empty_vm.rows.size(), 0u);

    snap.valid = true;
    snap.in_game = true;
    snap.chapter = 8;
    snap.unlocked_slots = 3;
    snap.roster.members = {1, 2, 4, 6, 3, 0, 0, 0, 0, 0};
    snap.roster.gear[1].blades = {1001, 1008, 0, 0, 0};
    snap.roster.gear[2].blades = {1004, 0, 0, 0, 0};
    snap.roster.gear[4].blades = {1005, 1006, 1007, 0, 0};
    snap.roster.gear[6].blades = {1009, 1014, 0, 0, 0};
    snap.roster.gear[3].blades = {1010, 0, 0, 0, 0};
    snap.driver_status[1].level = 84;
    snap.driver_status[6].level = 83;

    const auto vm = build_party_view_model(snap);
    EXPECT_TRUE(vm.valid && vm.in_game);
    EXPECT_EQ(vm.rows.size(), 5u);
    EXPECT_EQ(vm.active_count(), 3);
    EXPECT_EQ(vm.reserve_count(), 2);
    EXPECT_TRUE(vm.rows[0].leader && vm.rows[0].active);
    EXPECT_TRUE(vm.rows[0].display_name(false) == "莱克斯");
    EXPECT_TRUE(vm.rows[0].display_name(true) == "Rex");
    EXPECT_EQ(vm.rows[0].face_cell, 8);
    EXPECT_TRUE(vm.rows[0].blade_name(0, false) == "焰");
    EXPECT_TRUE(!vm.rows[3].active && !vm.rows[3].leader);
    EXPECT_TRUE(vm.rows[3].display_name(false) == "梅勒芙");

    EXPECT_EQ(vm.filtered_indices(PartyFilter::All).size(), 5u);
    EXPECT_EQ(vm.filtered_indices(PartyFilter::Active).size(), 3u);
    EXPECT_EQ(vm.filtered_indices(PartyFilter::Reserve).size(), 2u);
}

}  // namespace

int main() {
    test_layout_across_resolutions();
    test_gamepad_navigation_and_f2_return();
    test_mouse_and_stale_confirmation_clearing();
    test_party_view_model();
    if (g_failures) {
        std::fprintf(stderr, "test_alvis_shell_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_alvis_shell_logic: ALL PASS\n");
    return 0;
}
