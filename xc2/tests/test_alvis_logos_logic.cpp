// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_logos_logic.h (P5-5 Standalone Logos Section).
// Covers:
//   - Edit boundary strictly OFF (read-only) by default; blocks adjustments & previews until unlocked
//   - Whitelist filtering (stackable non-gear only; blocks Accessories / Aux Cores / Key Items)
//   - Over-cap guard: clamps at native cap by default, blocks over-cap on unowned (qty 0),
//     allows explicit override up to 999 only when owned
//   - 20s confirmation timeout, single-step undo, and clearing undo when boundary locks or stock drifts.
// Zero Vulkan or Guest dependencies.

#include "../src/alvis/xc2_alvis_logos_logic.h"

#include <cstdio>

namespace {

using namespace xc2::alvis::logos_ui;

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

::alvis::bag::Catalog make_catalog() {
    ::alvis::bag::Catalog db{};
    auto add = [&](uint32_t id, uint32_t cat, const char* cn, const char* en, bool stack, bool gear) {
        ::alvis::bag::Item it{};
        it.id = id;
        it.category = cat;
        it.name = {cn, en};
        it.stack = stack;
        it.gear = gear;
        db.emplace(id, std::move(it));
    };
    add(10040, 1, "月物质晶片", "Moon Matter Chip", true, false);
    add(40001, 10, "纳尔佩亚果冻", "Narcipear Jelly", true, false);
    add(2001, 2, "力量腰带", "Power Belt", false, true);  // gear: MUST be excluded
    add(25001, 6, "贵重品", "Key Item", false, false);    // non-stack: MUST be excluded
    return db;
}

void test_default_locked_boundary_and_whitelist() {
    const auto db = make_catalog();
    ::alvis::bag::Holdings stock{};
    stock[10040] = {12, 0, 1, {}, {}};
    stock[40001] = {0, 0, 0, {}, {}};
    stock[2001] = {1, 0, 1, {}, {}};

    LogosController ctrl{};
    // Default MUST be locked (read-only)!
    EXPECT_TRUE(!ctrl.edits_unlocked());

    ctrl.rebuild_stack_rows(db, stock, false, 10);
    // Only 10040 and 40001 are whitelisted stackables; 2001 (gear) and 25001 (key) excluded.
    EXPECT_EQ(ctrl.stack_rows().size(), 2u);
    EXPECT_EQ(ctrl.selected_item_id(), 10040u);  // owned sorted first

    // Locked boundary blocks adjust, over-cap toggle, and preview!
    EXPECT_TRUE(!ctrl.adjust_target(1, 12, 99));
    EXPECT_TRUE(!ctrl.toggle_override_cap(12, 99));
    EXPECT_TRUE(!ctrl.stage_stack_preview(50, true, db, stock, 99, 1.0));
}

void test_over_cap_guard_and_single_step_undo() {
    const auto db = make_catalog();
    ::alvis::bag::Holdings stock{};
    stock[10040] = {12, 0, 1, {}, {}};
    stock[40001] = {0, 0, 0, {}, {}};

    LogosController ctrl{};
    ctrl.rebuild_stack_rows(db, stock, false, 10);
    ctrl.set_edits_unlocked(true);
    EXPECT_TRUE(ctrl.edits_unlocked());

    // Select unowned 40001 (qty 0): over-cap toggle MUST be rejected!
    ctrl.select_stack_row(1, 10, stock);
    EXPECT_EQ(ctrl.selected_item_id(), 40001u);
    EXPECT_TRUE(!ctrl.toggle_override_cap(0, 40));
    EXPECT_TRUE(!ctrl.override_cap());

    // Back to owned 10040 (qty 12, native cap 99): default clamps at 99
    ctrl.select_stack_row(0, 10, stock);
    EXPECT_EQ(ctrl.selected_item_id(), 10040u);
    ctrl.cycle_step();  // 10
    ctrl.cycle_step();  // 100
    EXPECT_TRUE(ctrl.adjust_target(2, 12, 99));  // 12 + 200 -> clamped to 99
    EXPECT_EQ(ctrl.target_qty(), 99u);

    // Enable over-cap -> allows up to 999
    EXPECT_TRUE(ctrl.toggle_override_cap(12, 99));
    EXPECT_TRUE(ctrl.override_cap());
    EXPECT_TRUE(ctrl.adjust_target(1, 12, 99));  // 99 + 100 = 199
    EXPECT_EQ(ctrl.target_qty(), 199u);

    // Preview & confirm -> SubmitPlan
    EXPECT_TRUE(ctrl.stage_stack_preview(50, true, db, stock, 99, 10.0));
    EXPECT_EQ(static_cast<int>(ctrl.stack_phase()), static_cast<int>(StackEditPhase::Review));
    EXPECT_TRUE(ctrl.staged_stack_plan().override_cap);

    // Timeout (>20s) blocks commit
    auto late = ctrl.confirm_stack_plan(50, true, stock, 35.0);
    EXPECT_EQ(static_cast<int>(late.kind), static_cast<int>(StackEditCommand::Kind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.stack_phase()), static_cast<int>(StackEditPhase::Browse));

    // Re-preview & commit within 20s
    EXPECT_TRUE(ctrl.stage_stack_preview(50, true, db, stock, 99, 40.0));
    auto cmd = ctrl.confirm_stack_plan(50, true, stock, 42.0);
    EXPECT_EQ(static_cast<int>(cmd.kind), static_cast<int>(StackEditCommand::Kind::SubmitPlan));
    EXPECT_EQ(cmd.plan.lines[0].after, 199u);

    // After native apply succeeds, stock becomes 199 and single-step Undo is armed!
    stock[10040].count = 199;
    ctrl.note_stack_result(true, false, cmd.plan);
    EXPECT_TRUE(ctrl.has_stack_undo());
    EXPECT_TRUE(ctrl.stage_stack_undo(50, true, stock, 45.0));
    auto ucmd = ctrl.confirm_stack_plan(50, true, stock, 46.0);
    EXPECT_EQ(static_cast<int>(ucmd.kind), static_cast<int>(StackEditCommand::Kind::SubmitUndo));
    EXPECT_EQ(ucmd.plan.lines[0].after, 12u);

    // Locking the edit boundary MUST immediately wipe undo and override_cap!
    ctrl.note_stack_result(true, false, cmd.plan);
    EXPECT_TRUE(ctrl.has_stack_undo());
    ctrl.set_edits_unlocked(false);
    EXPECT_TRUE(!ctrl.edits_unlocked());
    EXPECT_TRUE(!ctrl.has_stack_undo());
    EXPECT_TRUE(!ctrl.override_cap());

    // Stack category & search filtering
    ctrl.cycle_stack_category(1);  // Core Chips (cat 1)
    ctrl.rebuild_stack_rows(db, stock, false, 10);
    EXPECT_EQ(ctrl.stack_rows().size(), 1u);
    EXPECT_EQ(ctrl.stack_rows()[0], 10040u);
    ctrl.cycle_stack_category(-1);  // All Stacks
    ctrl.set_stack_search_text("jelly");
    ctrl.rebuild_stack_rows(db, stock, false, 10);
    EXPECT_EQ(ctrl.stack_rows().size(), 1u);
    EXPECT_EQ(ctrl.stack_rows()[0], 40001u);

    // Trainer layout keeps non-empty reserved rail & Gold extension areas
    const auto L = compute_logos_layout({0.f, 0.f, 1400.f, 800.f}, 1.0f, false);
    EXPECT_TRUE(L.module_rail.w > 150.f);
    EXPECT_TRUE(L.reserved_rail_card.h > 60.f);
    EXPECT_TRUE(L.gold_reserved_card.h > 40.f);
}

}  // namespace

int main() {
    test_default_locked_boundary_and_whitelist();
    test_over_cap_guard_and_single_step_undo();
    if (g_failures == 0) {
        std::printf("test_alvis_logos_logic: ALL PASS\n");
    }
    return g_failures == 0 ? 0 : 1;
}
