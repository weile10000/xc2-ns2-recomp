// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/xc2_wardrobe_logic.h (no game data or runtime required).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

#include "../src/xc2_wardrobe_logic.h"

namespace {

using namespace xc2::wardrobe;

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

const Character& character(Kind kind, uint32_t id) {
    const int i = find_character(kind, id);
    EXPECT_TRUE(i >= 0);
    return kCharacters[i < 0 ? 0 : i];
}

void test_catalog_is_consistent() {
    std::set<std::string> keys;
    std::set<std::pair<int, uint32_t>> ids;
    for (const Character& ch : kCharacters) {
        EXPECT_TRUE(keys.insert(ch.key).second);
        EXPECT_TRUE(ids.insert({static_cast<int>(ch.kind), ch.id}).second);
        EXPECT_TRUE(std::strncmp(ch.key, "wardrobe_", 9) == 0);
        EXPECT_TRUE(ch.outfit_count > 0);
        std::set<std::string> values{kValueGame, kValueClassic};
        for (uint8_t i = 0; i < ch.outfit_count; ++i) {
            const Outfit& o = ch.outfits[i];
            EXPECT_TRUE(values.insert(o.value).second);  // unique per character, never "game" / "classic"
            // Drivers wear accessories, alt variants, or story Model2 (Master Driver Rex); Blades wear Aux Cores, and Poppi wears parts.
            if (ch.kind == Kind::Driver)
                EXPECT_TRUE(o.source == Source::PcEquip || o.source == Source::DriverModel2 ||
                            o.source == Source::PcEquipAlt);
            else if (ch.id >= 1005 && ch.id <= 1007) EXPECT_TRUE(o.source == Source::HanaAssist);
            else EXPECT_TRUE(o.source == Source::OrbEquip);
        }
    }
    // Pneuma and the Torna cast have no rows.
    EXPECT_EQ(find_character(Kind::Blade, 1003), -1);
    EXPECT_EQ(find_character(Kind::Blade, 1129), -1);
    EXPECT_EQ(find_character(Kind::Driver, 22), -1);
}

void test_pyra_and_mythra_are_separate() {
    const Character& pyra = character(Kind::Blade, 1001);
    const Character& mythra = character(Kind::Blade, 1002);
    EXPECT_TRUE(&pyra != &mythra);
    // Each has its own New Style item (the game uses 17427 for Pyra, 17428 for Mythra).
    const uint8_t p = parse_pick(pyra, "new_style");
    const uint8_t m = parse_pick(mythra, "new_style");
    EXPECT_EQ(decide(pyra, p).outfit->item_id, 17427);
    EXPECT_EQ(decide(mythra, m).outfit->item_id, 17428);
    // A Pyra-only value means nothing for Mythra.
    EXPECT_EQ(parse_pick(mythra, "pro_swimmer"), kPickGame);
    EXPECT_EQ(parse_pick(pyra, "radiant_beach"), kPickGame);
}

void test_nia_has_driver_and_blade_rows() {
    const Character& driver = character(Kind::Driver, 2);
    const Character& blade = character(Kind::Blade, 1011);
    EXPECT_TRUE(std::strcmp(driver.key, blade.key) != 0);
    EXPECT_EQ(decide(driver, parse_pick(driver, "fancy_sundress")).outfit->item_id, 682);
    EXPECT_EQ(decide(blade, parse_pick(blade, "loyal_bellflower")).outfit->item_id, 17422);
}

void test_parse_and_value_round_trip() {
    for (const Character& ch : kCharacters) {
        for (uint8_t pick = 0; pick < option_count(ch); ++pick) EXPECT_EQ(parse_pick(ch, pick_value(ch, pick)), pick);
        EXPECT_EQ(parse_pick(ch, ""), kPickGame);
        EXPECT_EQ(parse_pick(ch, "Pro_Swimmer "), kPickGame);  // typos never change a look
        EXPECT_TRUE(pick_value(ch, 200) == kValueGame);
    }
}

void test_decide() {
    const Character& rex = character(Kind::Driver, 1);
    EXPECT_TRUE(decide(rex, kPickGame).action == Override::Action::Stock);
    EXPECT_TRUE(decide(rex, kPickClassic).action == Override::Action::Classic);
    const Override md = decide(rex, parse_pick(rex, "master_driver"));
    EXPECT_TRUE(md.action == Override::Action::Outfit);
    EXPECT_TRUE(md.outfit->source == Source::DriverModel2);
    EXPECT_EQ(md.outfit->item_id, 1);
    const Override o = decide(rex, parse_pick(rex, "cloud_sea_shark"));
    EXPECT_TRUE(o.action == Override::Action::Outfit);
    EXPECT_EQ(o.outfit->item_id, 681);
    EXPECT_TRUE(decide(rex, 99).action == Override::Action::Stock);
}

void test_effective_pick() {
    EXPECT_EQ(effective_pick(true, false, 3), 3);
    EXPECT_EQ(effective_pick(false, false, 3), kPickGame);  // wardrobe off
    EXPECT_EQ(effective_pick(true, true, 3), kPickGame);    // Torna
    EXPECT_EQ(effective_pick(true, false, kPickClassic), kPickClassic);
}

void test_needs_refresh() {
    EXPECT_TRUE(!needs_refresh(false, kPickGame, false, kPickGame));
    EXPECT_TRUE(!needs_refresh(false, 3, false, 4));          // rows change while off: nothing shows
    EXPECT_TRUE(needs_refresh(false, 3, true, 3));            // turning on shows the pick
    EXPECT_TRUE(needs_refresh(true, 3, false, 3));            // turning off gives the game's choice back
    EXPECT_TRUE(!needs_refresh(false, kPickGame, true, kPickGame));
    EXPECT_TRUE(needs_refresh(true, kPickClassic, true, 2));
    EXPECT_TRUE(!needs_refresh(true, 2, true, 2));
}

void test_variant_order() {
    const Character& c = character(Kind::Blade, 1002);
    constexpr std::string_view a = "bl/bl150201", b = "bl/bl150202";
    const std::string_view only_a[]{a}, only_b[]{b}, both[]{a, b}, reversed[]{b, a};
    const auto first = kPickFirstOutfit + c.outfit_count;
    EXPECT_EQ(parse_pick(c, a, Mods{only_a}), first);
    EXPECT_EQ(parse_pick(c, b, Mods{only_b}), first);
    EXPECT_EQ(parse_pick(c, b, Mods{both}), first + 1);
    EXPECT_EQ(parse_pick(c, b, Mods{only_a}), kPickGame);
    EXPECT_EQ(parse_pick(c, b, Mods{reversed}), first);
    EXPECT_TRUE(decide(c, parse_pick(c, b, Mods{reversed}), Mods{reversed}).model == b);
}

void test_mod_slots() {
    const Character& mythra = character(Kind::Blade, 1002);
    const std::string_view mods[] = {"bl/bl150201", "bl/bl160201"};
    const Mods m{mods};
    EXPECT_EQ(option_count(mythra, m), mythra.outfit_count + kPickFirstOutfit + 2);
    EXPECT_EQ(parse_pick(mythra, "bl/bl150201", m), kPickFirstOutfit + mythra.outfit_count);
    EXPECT_EQ(parse_pick(mythra, "bl/bl160201", m), kPickFirstOutfit + mythra.outfit_count + 1);
    EXPECT_EQ(parse_pick(mythra, "bl/bl170201", m), kPickGame);   // not a slot this launch has
    EXPECT_EQ(parse_pick(mythra, "BL/BL150201", m), kPickGame);   // paths are lowered by the discoverer
    for (int j = 0; j < 2; ++j) {  // the row's ini value round-trips to its own pick
        const uint8_t pick = static_cast<uint8_t>(kPickFirstOutfit + mythra.outfit_count + j);
        EXPECT_EQ(parse_pick(mythra, pick_value(mythra, pick, m), m), pick);
    }
    const Override o = decide(mythra, static_cast<uint8_t>(kPickFirstOutfit + mythra.outfit_count), m);
    EXPECT_TRUE(o.action == Override::Action::Mod);
    EXPECT_TRUE(o.model == "bl/bl150201");
    // Stock outfits are untouched by a mod slot, and an empty Mods degrades every helper to stock behaviour.
    EXPECT_TRUE(decide(mythra, parse_pick(mythra, "carbon", m), m).action == Override::Action::Outfit);
    EXPECT_EQ(option_count(mythra), mythra.outfit_count + kPickFirstOutfit);
    EXPECT_EQ(parse_pick(mythra, "bl/bl150201"), kPickGame);
    EXPECT_EQ(mod_slot(mythra, m, kPickClassic), -1);
    EXPECT_EQ(mod_slot(mythra, m, static_cast<uint8_t>(kPickFirstOutfit + mythra.outfit_count + 2)), -1);
    EXPECT_TRUE(decide(mythra, 200, m).action == Override::Action::Stock);
}

void test_morag_alt_model() {
    EXPECT_TRUE(morag_alt_model(6, true, "pc/pc110601"));
    EXPECT_TRUE(!morag_alt_model(6, false, "pc/pc110601"));
    EXPECT_TRUE(!morag_alt_model(6, true, "pc/pc100601"));
    EXPECT_TRUE(!morag_alt_model(1, true, "pc/pc110601"));
    const Character& morag = character(Kind::Driver, 6);
    const Override hair_up = decide(morag, parse_pick(morag, "obligatory_leave_hair_up"));
    EXPECT_TRUE(hair_up.action == Override::Action::Outfit);
    EXPECT_TRUE(hair_up.outfit->source == Source::PcEquipAlt);
    EXPECT_EQ(hair_up.outfit->item_id, 684);
}

void test_aegis_display_blade_id() {
    // PartyChangeRequest always holds Pyra's equipped-blade id (1001) on Rex; resolve to Mythra (1002) only when active.
    EXPECT_EQ(resolve_display_blade_id(kRexDriverId, kPyraBladeId, true), kMythraBladeId);
    EXPECT_EQ(resolve_display_blade_id(kRexDriverId, kPyraBladeId, false), kPyraBladeId);
    // Other blades on Rex and other drivers are unaffected.
    EXPECT_EQ(resolve_display_blade_id(kRexDriverId, 1011, true), 1011);
    EXPECT_EQ(resolve_display_blade_id(2, kPyraBladeId, true), kPyraBladeId);
}

void test_dynamic_characters_and_source_models() {
    // Stock story costumes (group 00..14, variant 01..04) resolve directly to kCharacters.
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl000201"), find_character(Kind::Blade, 1002));
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl110201"), find_character(Kind::Blade, 1002));
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl100102"), find_character(Kind::Blade, 1001));  // Mythra-Style Pyra
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl000102"), find_character(Kind::Blade, 1001));  // Disguised Pyra
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl120403"), find_character(Kind::Blade, 1011));  // Blade Nia dress
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc000103"), find_character(Kind::Driver, 1));    // Master Driver Rex
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc000301"), find_character(Kind::Driver, 4));    // Tora
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc000501"), find_character(Kind::Driver, 3));    // Zeke
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc110602"), find_character(Kind::Driver, 6));    // Mòrag swimsuit alt
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl000501"), find_character(Kind::Blade, 1004));  // Dromarch
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl000901"), find_character(Kind::Blade, 1010));  // Pandoria
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl001001"), find_character(Kind::Blade, 1009));  // Brighid
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc000201"), find_character(Kind::Driver, 2));
    // Rare/Torna/DLC Blades (group >= 20) MUST NOT collide with story Blades (e.g. bl300101 / bl500101 != Pyra).
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl300101"), -1);
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl500101"), -1);
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl500201"), -1);
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl400101"), -1);
    // Story characters without stock costumes (e.g. Pneuma bl000301, Vandham pc000701) return -1 so they get dynamic rows.
    EXPECT_EQ(stock_character_index_for_source_model("bl/bl000301"), -1);
    EXPECT_EQ(stock_character_index_for_source_model("pc/pc000701"), -1);

    // Extra character name catalog lookup.
    const ExtraCharacterName* kosmos = find_extra_character_name(Kind::Blade, 1039);
    EXPECT_TRUE(kosmos != nullptr && std::string_view(kosmos->name_en) == "KOS-MOS");
    const ExtraCharacterName* fiora = find_extra_character_name(Kind::Blade, 1107);
    EXPECT_TRUE(fiora != nullptr && std::string_view(fiora->name_en) == "Fiora");
    EXPECT_TRUE(find_extra_character_name(Kind::Blade, 9999) == nullptr);

    // Dynamic pick helpers: 0 = game, 1 + j = mods[j].
    const std::string_view mods[] = {"mod:KOS-MOS Alt", "mod:KOS-MOS Casual"};
    const Mods m{mods};
    EXPECT_EQ(parse_dynamic_pick("game", m), kPickGame);
    EXPECT_EQ(parse_dynamic_pick("mod:KOS-MOS Alt", m), 1);
    EXPECT_EQ(parse_dynamic_pick("mod:KOS-MOS Casual", m), 2);
    EXPECT_EQ(parse_dynamic_pick("mod:Unknown", m), kPickGame);
    EXPECT_TRUE(dynamic_pick_value(0, m) == kValueGame);
    EXPECT_TRUE(dynamic_pick_value(1, m) == "mod:KOS-MOS Alt");
    EXPECT_TRUE(dynamic_pick_value(2, m) == "mod:KOS-MOS Casual");
    EXPECT_EQ(dynamic_mod_slot(m, 0), -1);
    EXPECT_EQ(dynamic_mod_slot(m, 1), 0);
    EXPECT_EQ(dynamic_mod_slot(m, 2), 1);
    EXPECT_EQ(dynamic_mod_slot(m, 3), -1);

    // A playable "...01" model wins over a "...02" variant.
    EXPECT_TRUE(prefer_dropin_model_path("bl/bl150102", "bl/bl150101"));
    EXPECT_TRUE(!prefer_dropin_model_path("bl/bl150101", "bl/bl150102"));
    EXPECT_TRUE(!prefer_dropin_model_path("bl/bl150101", "bl/bl160101"));
    EXPECT_TRUE(!prefer_dropin_model_path("bl/bl150102", "bl/bl160102"));
}

}  // namespace

int main() {
    test_catalog_is_consistent();
    test_dynamic_characters_and_source_models();
    test_pyra_and_mythra_are_separate();
    test_nia_has_driver_and_blade_rows();
    test_parse_and_value_round_trip();
    test_decide();
    test_effective_pick();
    test_needs_refresh();
    test_mod_slots();
    test_variant_order();
    test_morag_alt_model();
    test_aegis_display_blade_id();

    if (g_failures != 0) {
        std::fprintf(stderr, "wardrobe_logic tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("wardrobe_logic tests: all passed\n");
    return 0;
}
