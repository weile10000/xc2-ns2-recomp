// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/alvis/inventory.h"
#include "../src/alvis/loadout.h"
#include <cassert>
#include <initializer_list>
#include <sstream>

using namespace alvis;

void inventory_tests() {
    using namespace alvis::bag;
    Catalog db;
    db[10] = {10, 1, 2, 500, {"Chip", "Chip"}, "chip 10", true, false, {}};
    db[11] = {11, 1, 0, 20, {"Low", "Low"}, "low 11", true, false, {}};
    db[21] = {21, 2, 1, 90, {"Gear", "Gear"}, "gear 21", false, true, {}};
    Holdings inv;
    inv[10] = {10, 0, 1, {}, {}};
    inv[21] = {2, 1, 2, {3}, {123, 234}};
    Query q;
    auto run = [&]() { return search(db, inv, q, {21}, {10}); };
    assert(run().size() == 2);
    q.filter = Filter::Missing;
    assert(run().at(0) == 11);
    q.filter = Filter::All;
    q.text = "cHiP";
    assert(run().at(0) == 10);
    q.text = "21";
    q.category = 1;
    assert(run().empty());
    q.text.clear();
    q.sort = Sort::Price;
    assert(run().at(0) == 10);
    q.category = 0;
    for (auto f : {Filter::Equipped, Filter::Spare, Filter::Favorites}) {
        q.filter = f;
        assert(run().size() == 1 && run()[0] == 21);
    }
    q.filter = Filter::Marked;
    assert(run().at(0) == 10);

    // Pinyin/English sort keys, tie-breaking on equal rarity/quantity, and effect sorting.
    Catalog db2;
    db2[1] = {1, 2, 2, 100, {"狼兽鞋", "Wolf Boots"}, "1", false, true, {"暴击+20%", "Crit +20%"}, "lang", "wolf boots", "baoji", "crit", 20.0, true};
    db2[2] = {2, 2, 2, 100, {"保险阀", "Alpha Ring"}, "2", false, true, {"暴击+10%", "Crit +10%"}, "bao", "alpha ring", "baoji", "crit", 10.0, true};
    db2[3] = {3, 2, 2, 100, {"阿伐腰带", "Zeta Belt"}, "3", false, true, {"HP+30%", "HP +30%"}, "afa", "zeta belt", "hp", "hp", 30.0, true};
    db2[4] = {4, 6, 0, 10, {"杂物", "Misc"}, "4", false, false, {}, "za", "misc", "", "", 0.0, false};
    Holdings inv2;
    inv2[1] = {1, 0, 1, {}, {}};
    inv2[2] = {1, 0, 1, {}, {}};
    inv2[3] = {1, 0, 1, {}, {}};
    inv2[4] = {1, 0, 1, {}, {}};
    Query q2;
    q2.filter = Filter::All;
    q2.sort = Sort::Rarity;
    q2.english = false;
    auto r_cn = search(db2, inv2, q2, {}, {});
    assert((r_cn == std::vector<uint32_t>{3, 2, 1, 4})); // equal rarity tie-breaks by CN key: afa < bao < lang
    q2.english = true;
    auto r_en = search(db2, inv2, q2, {}, {});
    assert((r_en == std::vector<uint32_t>{2, 1, 3, 4})); // equal rarity tie-breaks by EN key: alpha < wolf < zeta
    q2.sort = Sort::EffectAsc;
    q2.english = false;
    auto r_eff_asc = search(db2, inv2, q2, {}, {});
    assert((r_eff_asc == std::vector<uint32_t>{2, 1, 3, 4})); // baoji 10 -> 20, then hp 30, then no-effect
    q2.sort = Sort::EffectDesc;
    auto r_eff_desc = search(db2, inv2, q2, {}, {});
    assert((r_eff_desc == std::vector<uint32_t>{1, 2, 3, 4})); // baoji 20 -> 10, then hp 30, then no-effect

    Plan plan{Title::XC2, 1, {{10, 10, 0, 20}, {11, 0, 9, 10}}, false};
    assert(plan.valid(Title::XC2, 1, inv));

    // Three-game shared loadout snapshot, diff preview, conflict/missing detection, and serialization.
    {
        using namespace alvis::loadout;
        Preset p{"Boss Build", Title::XC2,
                 {{1, SlotKind::Accessory, 0, 85, 10},
                  {1, SlotKind::Accessory, 1, 86, 11},
                  {1, SlotKind::Accessory, 2, 0, 0},
                  {1001, SlotKind::AuxCore, 0, 17005, 20}}};
        std::vector<EquippedSlot> cur = {
            {1, SlotKind::Accessory, 0, 85, 10},   // unchanged
            {1, SlotKind::Accessory, 1, 0, 0},     // will Equip 86 (missing!)
            {1, SlotKind::Accessory, 2, 87, 12},   // will Unequip 87
            {1001, SlotKind::AuxCore, 0, 17001, 21}, // will Replace with 17005 (conflict with 1002!)
            {1002, SlotKind::AuxCore, 0, 17005, 20},
        };
        Holdings h;
        h[85] = {1, 1, 1, {1}, {10}};
        h[87] = {1, 1, 1, {1}, {12}};
        h[17001] = {1, 1, 1, {1001}, {21}};
        h[17005] = {1, 1, 1, {1002}, {20}};
        auto d = diff_preset(p, cur, h);
        assert(d.missing_count == 1 && d.unequip_count == 1 && d.replace_count == 1 && d.conflict_count == 1);
        assert(d.changes.size() == 3);
        const std::string blob = serialize_presets({p});
        std::istringstream is(blob);
        const auto parsed = parse_presets(is);
        assert(parsed.size() == 1 && parsed[0] == p);

        // ApplyPlan: unequip-before-equip, releases conflict wearer 1002 before equipping 1001, skips missing 86.
        auto plan = build_apply_plan(Title::XC2, 7, p, cur, h);
        assert(plan.valid(Title::XC2, 7) && plan.missing_count == 1);
        assert(plan.unequip_steps.size() == 3); // 1/slot2 (87), 1001/slot0 (17001), and conflict 1002/slot0 (17005)
        assert(plan.equip_steps.size() == 1 && plan.equip_steps[0].owner_id == 1001 &&
               plan.equip_steps[0].item_id == 17005);
    }
    assert(!plan.valid(Title::XC3, 1, inv) && !plan.valid(Title::XC2, 2, inv));
    plan.lines.push_back(plan.lines[0]);
    assert(!plan.valid(Title::XC2, 1, inv));
    plan.lines.pop_back();
    inv[10].count = 11;
    assert(!plan.valid(Title::XC2, 1, inv));
    inv[10].count = 10;
    plan.lines[1].after = 11;
    assert(!plan.valid(Title::XC2, 1, inv));

    // P4.3 Bulk Clearance Sell: 50% native price, NoSell/category/favorite/equipped protections.
    {
        Catalog sdb;
        sdb[100] = {100, 2, 2, 1000, {"Acc", "Acc"}, "acc", false, true, {}, "", "", "", "", 0.0, false, false};
        sdb[101] = {101, 2, 2, 1000, {"NoSellAcc", "NoSellAcc"}, "ns", false, true, {}, "", "", "", "", 0.0, false, true};
        sdb[102] = {102, 6, 0, 500, {"Key", "Key"}, "key", false, false, {}, "", "", "", "", 0.0, false, false};
        sdb[103] = {103, 10, 1, 200, {"Pouch", "Pouch"}, "pouch", true, false, {}, "", "", "", "", 0.0, false, false};
        Holdings sinv;
        sinv[100] = {3, 1, 3, {1}, {10, 11, 12}}; // 2 spare copies, 1 worn
        sinv[101] = {2, 0, 2, {}, {20, 21}};     // NoSell
        sinv[102] = {1, 0, 1, {}, {}};           // Key item (unsellable category)
        sinv[103] = {5, 0, 1, {}, {}};           // Stackable pouch
        Selection favs{103};
        assert(sell_unit_price(sdb[100]) == 500u);
        assert(sell_unit_price(sdb[101]) == 0u);
        assert(sell_unit_price(sdb[102]) == 0u);
        assert(sell_unit_price(sdb[103]) == 100u);
        assert(sellable_quantity(sdb[100], sinv[100], favs) == 2u); // only spare copies!
        assert(sellable_quantity(sdb[101], sinv[101], favs) == 0u); // NoSell protected
        assert(sellable_quantity(sdb[102], sinv[102], favs) == 0u); // Key category protected
        assert(sellable_quantity(sdb[103], sinv[103], favs) == 0u); // Favorited protected
        assert(sellable_quantity(sdb[103], sinv[103], {}) == 5u);   // Unfavorited -> sellable

        SellPlan sp{Title::XC2, 1, SellPlan::kGoldCap - 200u, {{100, 3, 2, 500, true}}};
        assert(sp.valid(Title::XC2, 1, sdb, sinv, favs));
        assert(sp.raw_gold_gain() == 1000u && sp.gold_after() == SellPlan::kGoldCap);
        // Reject selling more than spare copies (3 > 2)
        sp.lines[0].qty = 3;
        assert(!sp.valid(Title::XC2, 1, sdb, sinv, favs));
        // Reject selling a favorited item
        SellPlan sp_fav{Title::XC2, 1, 0, {{103, 5, 5, 100, false}}};
        assert(!sp_fav.valid(Title::XC2, 1, sdb, sinv, favs));
        assert(sp_fav.valid(Title::XC2, 1, sdb, sinv, {}));
    }
}

int main() {
    inventory_tests();
    for (auto title : {Title::XC1, Title::XC2, Title::XC3}) {
        // Synthetic adapters with distinct caps; no assumptions about XC1/3 layouts.
        Sample s{{title, Field::Currency, title == Title::XC2 ? 999999999u : 500u}, 1, 30, true};
        Editor e;
        int writes = 0;
        auto commit = [&](uint32_t old, uint32_t next) {
            assert(s.value == old);
            s.value = next;
            ++writes;
            return true;
        };
        assert(!e.preview(s, s.value));
        assert(!e.preview(s, s.spec.maximum + 1));
        auto invalid = s;
        invalid.writable = false;
        assert(!e.preview(invalid, 1));
        invalid = s;
        invalid.epoch = 0;
        assert(!e.preview(invalid, 1));
        assert(!e.preview(s, 5, true));
        assert(e.preview(s, 0));
        e.tick(s, commit);
        assert(!writes && e.status() == Result::Confirm);
        e.cancel();
        e.confirm();
        e.tick(s, commit);
        assert(!writes);
        for (int i = 0; i < 5; ++i) {
            auto changed = s;
            if (i == 0)
                ++changed.epoch;
            if (i == 1)
                ++changed.value;
            if (i == 2)
                changed.writable = false;
            if (i == 3)
                changed.spec.title = title == Title::XC2 ? Title::XC3 : Title::XC2;
            if (i == 4)
                --changed.spec.maximum;
            assert(e.preview(s, 0));
            e.confirm();
            e.tick(changed, commit);
            assert(!writes && e.status() == Result::Expired);
        }
        assert(e.preview(s, s.spec.maximum));
        e.confirm();
        e.tick(s, commit);
        e.tick(s, commit);
        assert(writes == 1 && s.value == s.spec.maximum && e.inverse()->target == 30);
        assert(!e.preview(s, 29, true));
        assert(e.preview(s, 30, true));
        e.confirm();
        e.tick(s, commit);
        assert(s.value == 30 && writes == 2 && !e.inverse() && e.status() == Result::Restored);
        assert(e.preview(s, 0));
        e.confirm();
        e.tick(s, commit);
        s.value = 5;
        e.tick(s, commit);
        assert(!e.inverse() && !e.preview(s, 30, true));
        assert(e.preview(s, 1));
        e.confirm();
        e.tick(s, [](uint32_t, uint32_t) { return false; });
        assert(e.status() == Result::Failed && !e.inverse() && !e.plan());
    }
}
