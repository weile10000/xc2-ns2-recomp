// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/alvis/xc2_alvis_inventory_logic.h (P5-5 Inventory + P4.3 Bulk Sell).
// Covers:
//   - Category / Filter / Sort / Pinyin-keyword / Wearer search
//   - Favorite protection auto-clearing sell marks
//   - Default-enabled P4.3 Bulk Clearance Sell blocking NoSell, unsellable categories, favorites,
//     and equipped gear, computing exact native 50% Gold payout + 999,999,999 cap + 20s timeout.
// Zero Vulkan or Guest dependencies.

#include "../src/alvis/xc2_alvis_inventory_logic.h"

#include <cstdio>

namespace {

using namespace xc2::alvis::inventory_ui;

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
    auto add = [&](uint32_t id, uint32_t cat, uint32_t rarity, uint32_t price, const char* cn, const char* en,
                   const char* kw, bool gear, bool no_sell = false) {
        ::alvis::bag::Item it{};
        it.id = id;
        it.category = cat;
        it.rarity = rarity;
        it.price = price;
        it.name = {cn, en};
        it.keywords = kw;
        it.gear = gear;
        it.stack = !gear && cat != 6;
        it.no_sell = no_sell;
        db.emplace(id, std::move(it));
    };
    add(2001, 2, 2, 4000, "肌肉腰带", "Brawny Belt", "肌肉腰带 brawny belt jryd", true, false);
    add(2002, 2, 2, 3000, "力量腰带", "Power Belt", "力量腰带 power belt llyd", true, false);
    add(2003, 2, 2, 5000, "剧情饰品", "Story Ring", "剧情饰品 story ring jqsp", true, true);      // NoSell!
    add(25001, 6, 0, 1000, "重要钥匙", "Key", "重要钥匙 key zyys", false, false);                // Unsellable category (6)!
    add(45001, 11, 2, 2000, "史诗核心水晶", "Legendary Core", "史诗核心水晶 sshxsj", false, false); // Unsellable category (11)!
    add(30001, 7, 1, 800, "云海蟹", "Cloud Crab", "云海蟹 cloud crab yhx", false, false);        // Sellable collectible
    return db;
}

void test_search_pinyin_and_wearer() {
    const auto db = make_catalog();
    ::alvis::bag::Holdings stock{};
    stock[2001] = {3, 1, 3, {1}, {10, 11, 12}, 5000, 12};  // older meta, 2 spare, 1 equipped by Rex
    stock[2002] = {1, 1, 1, {2}, {20}, 8000, 20};          // newest meta, 0 spare, all equipped by Nia
    stock[30001] = {5, 0, 1, {}, {}, 8000, 5};             // same meta as 2002, lower serial
    std::map<uint32_t, std::string> owners{{1, "莱克斯 rex lks"}, {2, "尼娅 nia ny"}};
    ::alvis::bag::Selection favs{};

    InventoryController ctrl{};
    EXPECT_EQ(static_cast<int>(ctrl.query().sort), static_cast<int>(::alvis::bag::Sort::Newest));
    ctrl.rebuild(db, stock, favs, owners, false, 10);
    EXPECT_EQ(ctrl.rows().size(), 3u);
    // Default sort is Newest -> Oldest: (8000,20) > (8000,5) > (5000,12)
    EXPECT_EQ(ctrl.rows()[0], 2002u);
    EXPECT_EQ(ctrl.rows()[1], 30001u);
    EXPECT_EQ(ctrl.rows()[2], 2001u);

    // Pinyin initials search "jryd" -> matches 肌肉腰带 (2001)
    ctrl.apply_search_keys("jryd");
    ctrl.rebuild(db, stock, favs, owners, false, 10, false);
    EXPECT_EQ(ctrl.rows().size(), 1u);
    EXPECT_EQ(ctrl.rows()[0], 2001u);

    // Backspace clears search, then search wearer "nia" -> matches 2002
    ctrl.set_search_text("nia");
    ctrl.rebuild(db, stock, favs, owners, false, 10, false);
    EXPECT_EQ(ctrl.rows().size(), 1u);
    EXPECT_EQ(ctrl.rows()[0], 2002u);
}

void test_p43_bulk_sell_guards_and_payout() {
    const auto db = make_catalog();
    ::alvis::bag::Holdings stock{};
    stock[2001] = {3, 1, 3, {1}, {10, 11, 12}};  // 2 spare @ 2000G = 4000G
    stock[2002] = {1, 1, 1, {2}, {20}};          // all equipped -> BLOCKED
    stock[2003] = {2, 0, 2, {}, {30, 31}};       // NoSell -> BLOCKED
    stock[25001] = {1, 0, 1, {}, {}};            // Key item (cat 6) -> BLOCKED
    stock[45001] = {10, 0, 1, {}, {}};           // Core crystal (cat 11) -> BLOCKED
    stock[30001] = {5, 0, 1, {}, {}};            // 5 collectibles @ 400G = 2000G
    ::alvis::bag::Selection favs{};
    std::map<uint32_t, std::string> owners{};

    InventoryController ctrl{};
    ctrl.rebuild(db, stock, favs, owners, false, 10);

    // Guard checks:
    EXPECT_TRUE(!ctrl.toggle_sell_mark(2002, db, stock, favs));   // equipped
    EXPECT_TRUE(!ctrl.toggle_sell_mark(2003, db, stock, favs));   // NoSell
    EXPECT_TRUE(!ctrl.toggle_sell_mark(25001, db, stock, favs));  // unsellable category 6
    EXPECT_TRUE(!ctrl.toggle_sell_mark(45001, db, stock, favs));  // unsellable category 11

    // Mark visible sellable selects ONLY 2001 (2 spare) and 30001 (5 qty)
    const size_t added = ctrl.select_all_visible_sellable(db, stock, favs);
    EXPECT_EQ(added, 2u);
    EXPECT_EQ(ctrl.marked_gold_preview(db, stock, favs), 6000u);  // 2*2000 + 5*400

    // Favoriting 2001 immediately strips it from sell_marked!
    favs.insert(2001);
    ctrl.rebuild(db, stock, favs, owners, false, 10);
    EXPECT_TRUE(!ctrl.sell_marked().contains(2001));
    EXPECT_TRUE(!ctrl.toggle_sell_mark(2001, db, stock, favs));
    EXPECT_EQ(ctrl.marked_gold_preview(db, stock, favs), 2000u);

    // Review & 20s timeout + 999,999,999 Gold cap
    EXPECT_TRUE(ctrl.begin_sell_review(42, true, 999999500u, db, stock, favs, 10.0));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(InventoryPhase::SellReview));
    EXPECT_EQ(ctrl.sell_plan().raw_gold_gain(), 2000u);
    EXPECT_EQ(ctrl.sell_plan().gold_after(), 999999999u);  // capped cleanly!

    // Confirm after 20s expires without submitting
    auto late = ctrl.confirm_sell(42, true, db, stock, favs, 35.0);
    EXPECT_EQ(static_cast<int>(late.kind), static_cast<int>(InventoryCommandKind::Consumed));
    EXPECT_EQ(static_cast<int>(ctrl.phase()), static_cast<int>(InventoryPhase::SellSelect));

    // Confirm within 20s submits SellPlan
    EXPECT_TRUE(ctrl.begin_sell_review(42, true, 10000u, db, stock, favs, 40.0));
    auto ok = ctrl.confirm_sell(42, true, db, stock, favs, 45.0);
    EXPECT_EQ(static_cast<int>(ok.kind), static_cast<int>(InventoryCommandKind::SubmitBulkSell));
    EXPECT_EQ(ok.sell_plan.lines.size(), 1u);
    EXPECT_EQ(ok.sell_plan.lines[0].qty, 5u);
    EXPECT_EQ(ok.sell_plan.lines[0].unit_price, 400u);
}

void test_owner_sort_and_format() {
    ::alvis::bag::Catalog db{};
    auto add = [&](uint32_t id, uint32_t cat, const char* cn, const char* en) {
        ::alvis::bag::Item it{};
        it.id = id;
        it.category = cat;
        it.name = {cn, en};
        it.gear = true;
        db.emplace(id, std::move(it));
    };
    add(2001, 2, "饰品A", "Acc A");
    add(2002, 2, "饰品B", "Acc B");
    add(2003, 2, "饰品C", "Acc C");
    add(3001, 3, "核心A", "Aux A");
    add(3002, 3, "核心B", "Aux B");

    ::alvis::bag::Holdings stock{};
    stock[2001] = {2, 2, 2, {5, 1}, {1, 2}, 100, 1};       // unsorted owners [5, 1] -> min Driver #1
    stock[2002] = {1, 1, 1, {2}, {3}, 200, 2};             // Driver #2
    stock[2003] = {1, 0, 1, {}, {4}, 300, 3};              // Spare (no owner)
    stock[3001] = {1, 1, 1, {1004}, {5}, 400, 4};          // Blade #1004
    stock[3002] = {1, 1, 1, {1001}, {6}, 500, 5};          // Blade #1001

    InventoryController ctrl{};
    ::alvis::bag::Selection favs{};
    std::map<uint32_t, std::string> names{};

    // Switching filter to Equipped from default Newest auto-switches to Sort::Owner
    ctrl.set_filter(::alvis::bag::Filter::Equipped);
    EXPECT_EQ(static_cast<int>(ctrl.query().sort), static_cast<int>(::alvis::bag::Sort::Owner));
    ctrl.rebuild(db, stock, favs, names, false, 10, false);
    // Expected order: Driver #1 (2001) -> Driver #2 (2002) -> Blade #1001 (3002) -> Blade #1004 (3001)
    EXPECT_EQ(ctrl.rows().size(), 4u);
    EXPECT_EQ(ctrl.rows()[0], 2001u);
    EXPECT_EQ(ctrl.rows()[1], 2002u);
    EXPECT_EQ(ctrl.rows()[2], 3002u);
    EXPECT_EQ(ctrl.rows()[3], 3001u);

    // Owned filter + Sort::Owner places unoccupied 2003 after all occupied gear
    ctrl.set_filter(::alvis::bag::Filter::Owned);
    ctrl.set_sort(::alvis::bag::Sort::Owner);
    ctrl.rebuild(db, stock, favs, names, false, 10, false);
    EXPECT_EQ(ctrl.rows().size(), 5u);
    EXPECT_EQ(ctrl.rows()[4], 2003u);

    // Duplicate wearer formatting & Driver -> Blade ordering: [1001, 1, 2, 1] -> "莱克斯×2 · 尼亚 · 焰"
    const std::string fmt = ::alvis::bag::format_owners(
        std::vector<uint32_t>{1001u, 1u, 2u, 1u},
        [](uint32_t oid) -> std::string {
            if (oid == 1u) return "莱克斯";
            if (oid == 2u) return "尼亚";
            if (oid == 1001u) return "焰";
            return "#" + std::to_string(oid);
        });
    EXPECT_TRUE(fmt == "莱克斯\xC3\x97" "2 · 尼亚 · 焰");
}

}  // namespace

int main() {
    test_search_pinyin_and_wearer();
    test_p43_bulk_sell_guards_and_payout();
    test_owner_sort_and_format();
    if (g_failures == 0) {
        std::printf("test_alvis_inventory_logic: ALL PASS\n");
    }
    return g_failures == 0 ? 0 : 1;
}
