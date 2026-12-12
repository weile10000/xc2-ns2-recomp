// SPDX-License-Identifier: GPL-3.0-or-later
// Wardrobe pure logic for XC2 3.0.1: the outfit catalog and the override decisions (no runtime or game memory).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace xc2::wardrobe {

enum class Kind : uint8_t { Driver, Blade };

// The bdat table whose row holds the outfit's Model column (and the owner column the game checks it against).
// DriverModel2 reads CHR_Dr::Model2 (e.g. Rex's Chapter 8+ Master Driver suit).
// PcEquipAlt resolves an alternate variant of an ITM_PcEquip outfit (Mòrag's Hair Up Obligatory Leave swimsuit).
enum class Source : uint8_t { PcEquip, OrbEquip, HanaAssist, DriverModel2, PcEquipAlt };

struct Outfit {
    const char* value;    // nxrt.ini value
    const char* name_en;
    const char* name_zh;  // the game's own Chinese item name
    Source source;
    uint16_t item_id;
};

struct Character {
    const char* key;      // nxrt.ini key in [xc2]
    Kind kind;
    uint16_t id;          // CHR_Dr / CHR_Bl row id
    const char* name_en;
    const char* name_zh;
    const Outfit* outfits;
    uint8_t outfit_count;
};

// Row values shared by every character.
constexpr const char* kValueGame = "game";        // leave the game's choice (accessory, Aux Core, New Style option)
constexpr const char* kValueClassic = "classic";  // the original look, whatever is equipped

// ---- catalog (item ids from ITM_PcEquip / ITM_OrbEquip / ITM_HanaAssist; each row's Model is that outfit) ----------

inline constexpr Outfit kRex[] = {
    {"master_driver", "Master Driver", "天之圣杯御刃者", Source::DriverModel2, 1},
    {"prototype_suit", "Prototype Suit", "穿着试验品深潜服的莱克斯", Source::PcEquip, 648},
    {"cloud_sea_king", "Cloud Sea King", "穿着云海大王打捞服的莱克斯", Source::PcEquip, 654},
    {"cloud_sea_shark", "Cloud Sea Shark", "穿着云海鲨泳装的莱克斯", Source::PcEquip, 681},
};
inline constexpr Outfit kNia[] = {
    {"candy_stripe", "Candy Stripe", "穿着粉红套装的尼娅", Source::PcEquip, 649},
    {"blood_witch", "Blood Witch", "穿着潜行套装的尼娅", Source::PcEquip, 655},
    {"fancy_sundress", "Fancy Sundress", "穿着时髦泳装的尼娅", Source::PcEquip, 682},
};
inline constexpr Outfit kTora[] = {
    {"buster_mode", "Buster-Mode", "咻咻模式的虎", Source::PcEquip, 650},
    {"best_girl_fan", "Best Girl Fan", "穿着推荐异刃T泳装的虎", Source::PcEquip, 683},
    {"skullface_punk", "Skullface Punk", "嗷嗷模式的虎", Source::PcEquip, 686},
};
inline constexpr Outfit kMorag[] = {
    {"dress_uniform", "Dress Uniform", "穿着礼服的梅勒芙", Source::PcEquip, 651},
    {"scarlet_inquisitor", "Scarlet Inquisitor", "穿着深红礼服的梅勒芙", Source::PcEquip, 656},
    {"obligatory_leave", "Obligatory Leave", "无可奈何穿着泳装的梅勒芙", Source::PcEquip, 684},
    {"obligatory_leave_hair_up", "Obligatory Leave (Hair Up)", "无可奈何穿着泳装的梅勒芙（盘发）", Source::PcEquipAlt, 684},
};
inline constexpr Outfit kZeke[] = {
    {"embercake", "Embercake", "深红霸王形态的齐格", Source::PcEquip, 652},
    {"surfinator", "Surfinator", "穿着南国霸王泳装的齐格", Source::PcEquip, 685},
    {"shining_justice", "Shining Justice", "绚烂霸王形态的齐格", Source::PcEquip, 687},
};
inline constexpr Outfit kPyra[] = {
    {"disguised", "Disguised", "穿着带耳朵的斗篷的焰", Source::OrbEquip, 17407},
    {"mythra_style", "Mythra-Style", "像小光的焰", Source::OrbEquip, 17408},
    {"blue_sky", "Blue Sky", "苍穹的焰", Source::OrbEquip, 17413},
    {"pro_swimmer", "Pro Swimmer", "穿着竞赛泳装的焰", Source::OrbEquip, 17418},
    {"new_style", "New Style", "焰·新造型", Source::OrbEquip, 17427},
};
inline constexpr Outfit kMythra[] = {
    {"pyra_style", "Pyra-Style", "变成焰的色彩的光", Source::OrbEquip, 17409},
    {"carbon", "Carbon", "美丽的黑色光", Source::OrbEquip, 17414},
    {"radiant_beach", "Radiant Beach", "穿着耀眼泳装的光", Source::OrbEquip, 17419},
    {"massive_melee", "Massive Melee", "穿着多人战斗专用服装的光", Source::OrbEquip, 17425},
    {"new_style", "New Style", "光·新造型", Source::OrbEquip, 17428},
};
inline constexpr Outfit kDromarch[] = {
    {"savage", "Savage", "传统毛色的白虎", Source::OrbEquip, 17410},
    {"obsidian", "Obsidian", "毛色高雅的黑色白虎", Source::OrbEquip, 17415},
};
inline constexpr Outfit kBrighid[] = {
    {"crimson_orchid", "Crimson Orchid", "赤炎舞动的迦具土", Source::OrbEquip, 17411},
    {"jade_orchid", "Jade Orchid", "大慈大悲的绿炎迦具土", Source::OrbEquip, 17416},
    {"water_lily", "Water Lily", "穿着白蔷薇泳装的迦具土", Source::OrbEquip, 17420},
};
inline constexpr Outfit kPandoria[] = {
    {"mermaid_blue", "Mermaid-Blue", "人鱼蓝的彩歌", Source::OrbEquip, 17412},
    {"magical_pink", "Magical Pink", "魔幻粉的彩歌", Source::OrbEquip, 17417},
    {"beach_date", "Beach Date", "穿着浪漫泳装的彩歌", Source::OrbEquip, 17421},
};
inline constexpr Outfit kNiaBlade[] = {
    {"loyal_bellflower", "Loyal Bellflower", "穿着风铃草礼服的尼娅", Source::OrbEquip, 17422},
    {"sincere_primrose", "Sincere Primrose", "穿着樱草花礼服的尼娅", Source::OrbEquip, 17423},
    {"devoted_marigold", "Devoted Marigold", "穿着雏菊礼服的尼娅", Source::OrbEquip, 17424},
};
inline constexpr Outfit kPoppiAlpha[] = {
    {"cornflower", "Cornflower", "蓝色定制花JS", Source::HanaAssist, 60471},
    {"swim_lesson", "Swim Lesson", "穿着清凉泳装的花JS", Source::HanaAssist, 60472},
};
inline constexpr Outfit kPoppiQt[] = {
    {"antique_princess", "Antique Princess", "紫色定制花JK", Source::HanaAssist, 60473},
};
inline constexpr Outfit kPoppiQtPi[] = {
    {"nano_orange", "Nano Orange", "橙色定制花JD", Source::HanaAssist, 60474},
};

template <size_t N>
constexpr uint8_t count_of(const Outfit (&)[N]) {
    return static_cast<uint8_t>(N);
}

inline constexpr Character kCharacters[] = {
    {"wardrobe_rex", Kind::Driver, 1, "Rex", "莱克斯", kRex, count_of(kRex)},
    {"wardrobe_nia", Kind::Driver, 2, "Nia", "尼娅", kNia, count_of(kNia)},
    {"wardrobe_tora", Kind::Driver, 4, "Tora", "虎", kTora, count_of(kTora)},
    {"wardrobe_morag", Kind::Driver, 6, "Mòrag", "梅勒芙", kMorag, count_of(kMorag)},
    {"wardrobe_zeke", Kind::Driver, 3, "Zeke", "齐格", kZeke, count_of(kZeke)},
    {"wardrobe_pyra", Kind::Blade, 1001, "Pyra", "焰", kPyra, count_of(kPyra)},
    {"wardrobe_mythra", Kind::Blade, 1002, "Mythra", "光", kMythra, count_of(kMythra)},
    {"wardrobe_dromarch", Kind::Blade, 1004, "Dromarch", "白虎", kDromarch, count_of(kDromarch)},
    {"wardrobe_brighid", Kind::Blade, 1009, "Brighid", "迦具土", kBrighid, count_of(kBrighid)},
    {"wardrobe_pandoria", Kind::Blade, 1010, "Pandoria", "彩歌", kPandoria, count_of(kPandoria)},
    {"wardrobe_nia_blade", Kind::Blade, 1011, "Nia (Blade)", "尼娅（异刃）", kNiaBlade, count_of(kNiaBlade)},
    {"wardrobe_poppi_a", Kind::Blade, 1005, "Poppi α", "花JS", kPoppiAlpha, count_of(kPoppiAlpha)},
    {"wardrobe_poppi_qt", Kind::Blade, 1006, "Poppi QT", "花JK", kPoppiQt, count_of(kPoppiQt)},
    {"wardrobe_poppi_qtpi", Kind::Blade, 1007, "Poppi QTπ", "花JD", kPoppiQtPi, count_of(kPoppiQtPi)},
};
constexpr size_t kCharacterCount = sizeof(kCharacters) / sizeof(kCharacters[0]);

inline int find_character(Kind kind, uint32_t id) {
    for (size_t i = 0; i < kCharacterCount; ++i) {
        if (kCharacters[i].kind == kind && kCharacters[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

// ---- picks ---------------------------------------------------------------------------------------------------------

// One character's row as a small number: 0 = game, 1 = classic, 2 + n = outfit n. Also the F1 option index.
// A mod costume occupies a pick past the stock outfits: 2 + outfit_count + j (j indexes the caller's mod list).
constexpr uint8_t kPickGame = 0;
constexpr uint8_t kPickClassic = 1;
constexpr uint8_t kPickFirstOutfit = 2;

// Model paths a mod pack supplies for this character (e.g. "bl/bl150201"), in slot order. The caller owns the
// strings; the header only indexes them. Empty span = no mods, every helper reduces to the stock behaviour.
using Mods = std::span<const std::string_view>;

inline uint8_t option_count(const Character& ch, Mods mods = {}) {
    return static_cast<uint8_t>(kPickFirstOutfit + ch.outfit_count + mods.size());
}

// j >= 0 when pick addresses mod slot j, -1 otherwise.
inline int mod_slot(const Character& ch, Mods mods, uint8_t pick) {
    if (mods.empty()) return -1;
    const int j = static_cast<int>(pick) - static_cast<int>(kPickFirstOutfit + ch.outfit_count);
    return (j >= 0 && j < static_cast<int>(mods.size())) ? j : -1;
}

// An unknown or empty value reads as "game", so a hand-edited typo never changes a look. A mod slot is named by
// its model path, so the ini value round-trips what the F1 row stores.
inline uint8_t parse_pick(const Character& ch, std::string_view value, Mods mods = {}) {
    if (value == kValueClassic) return kPickClassic;
    for (uint8_t i = 0; i < ch.outfit_count; ++i) {
        if (value == ch.outfits[i].value) return static_cast<uint8_t>(kPickFirstOutfit + i);
    }
    for (size_t j = 0; j < mods.size(); ++j) {
        if (value == mods[j]) return static_cast<uint8_t>(kPickFirstOutfit + ch.outfit_count + j);
    }
    return kPickGame;
}

inline std::string_view pick_value(const Character& ch, uint8_t pick, Mods mods = {}) {
    if (pick == kPickClassic) return kValueClassic;
    if (pick >= kPickFirstOutfit && pick < kPickFirstOutfit + ch.outfit_count)
        return ch.outfits[pick - kPickFirstOutfit].value;
    if (const int j = mod_slot(ch, mods, pick); j >= 0) return mods[static_cast<size_t>(j)];
    return kValueGame;
}

// The pick that is actually in effect: none while the wardrobe is off or in Torna (Ira), whose cast is left stock.
inline uint8_t effective_pick(bool enabled, bool ira, uint8_t pick) {
    return (enabled && !ira) ? pick : kPickGame;
}

// What the outfit hook does for one call.
struct Override {
    enum class Action : uint8_t { Stock, Classic, Outfit, Mod } action = Action::Stock;
    const Outfit* outfit = nullptr;
    std::string_view model;  // Action::Mod: the model path the mod pack serves (e.g. "bl/bl150201")
};

inline Override decide(const Character& ch, uint8_t effective, Mods mods = {}) {
    Override o;
    if (effective == kPickClassic) {
        o.action = Override::Action::Classic;
    } else if (effective >= kPickFirstOutfit && effective < kPickFirstOutfit + ch.outfit_count) {
        o.action = Override::Action::Outfit;
        o.outfit = &ch.outfits[effective - kPickFirstOutfit];
    } else if (const int j = mod_slot(ch, mods, effective); j >= 0) {
        o.action = Override::Action::Mod;
        o.model = mods[static_cast<size_t>(j)];
    }
    return o;
}

// ---- refresh bookkeeping -------------------------------------------------------------------------------------------

// A character's model may need a reload when the pick in effect changes (a row change, or the master toggle).
inline bool needs_refresh(bool was_enabled, uint8_t was_pick, bool enabled, uint8_t pick) {
    return effective_pick(was_enabled, false, was_pick) != effective_pick(enabled, false, pick);
}

// Mòrag's Obligatory Leave swimsuit has a second model the game swaps in when asked for the alternate look
// (f_71003420d0: driver 6, flag set, "pc/pc110601" -> "pc/pc110602").
constexpr uint32_t kMoragDriverId = 6;
inline bool morag_alt_model(uint32_t driver_id, bool alt_flag, std::string_view model) {
    return driver_id == kMoragDriverId && alt_flag && model == "pc/pc110601";
}

// PartyChangeRequest::fillFromCurrentParty always stores Pyra's equipped-blade id (1001) on Rex for both Aegis forms;
// Mythra (1002) only exists at model-build time (when isMythraActive && getBladeSlot(1002) == 3). Resolve the visible
// blade id for in-party matching without mutating the request's equipped-blade slots (leaving 1001 intact matches the
// game's own outfit-change reload f_7100327570 and prevents enqueuePartyChange from dropping the Aegis slot).
constexpr uint32_t kRexDriverId = 1;
constexpr uint16_t kPyraBladeId = 1001;
constexpr uint16_t kMythraBladeId = 1002;
inline uint16_t resolve_display_blade_id(uint32_t driver_id, uint16_t blade_id, bool mythra_active) {
    if (driver_id == kRexDriverId && blade_id == kPyraBladeId && mythra_active) return kMythraBladeId;
    return blade_id;
}

// ---- dynamic wardrobe rows (any Blade or Driver without stock costumes) ---------------------------------------------
// Shown in F1 > Gameplay > Wardrobe ONLY when a mod for that character is dropped into wardrobe/.
// Each row has options: 0 = "game" (Unchanged), 1 + j = mods[j] (no Classic option since there are no stock outfits).

struct ExtraCharacterName {
    Kind kind;
    uint16_t id;
    const char* key;
    const char* name_en;
    const char* name_zh;
};

// Display names and nxrt.ini keys for playable Blades and Drivers outside kCharacters (CHR_Dr / CHR_Bl IDs).
inline constexpr ExtraCharacterName kExtraCharacterNames[] = {
    {Kind::Driver, 5, "wardrobe_vandham", "Vandham", "范达姆"},
    {Kind::Blade, 1003, "wardrobe_pneuma", "Pneuma", "灵"},
    {Kind::Blade, 1008, "wardrobe_roc", "Roc", "朱雀"},
    {Kind::Blade, 1014, "wardrobe_aegaeon", "Aegaeon", "绵津见"},
    {Kind::Blade, 1015, "wardrobe_godfrey", "Godfrey", "红莲"},
    {Kind::Blade, 1016, "wardrobe_wulfric", "Wulfric", "凛音"},
    {Kind::Blade, 1017, "wardrobe_perceval", "Perceval", "婆娑罗"},
    {Kind::Blade, 1018, "wardrobe_vale", "Vale", "式"},
    {Kind::Blade, 1019, "wardrobe_agate", "Agate", "玛瑙"},
    {Kind::Blade, 1020, "wardrobe_gorg", "Gorg", "雄黄"},
    {Kind::Blade, 1021, "wardrobe_boreas", "Boreas", "韦驮天"},
    {Kind::Blade, 1022, "wardrobe_dagas", "Dagas", "雷鼓"},
    {Kind::Blade, 1023, "wardrobe_kasandra", "Kasandra", "重音"},
    {Kind::Blade, 1024, "wardrobe_praxis", "Praxis", "水分"},
    {Kind::Blade, 1025, "wardrobe_theory", "Theory", "世织"},
    {Kind::Blade, 1026, "wardrobe_perun", "Perun", "八重切"},
    {Kind::Blade, 1027, "wardrobe_kora", "Kora", "结"},
    {Kind::Blade, 1028, "wardrobe_azami", "Azami", "蓟"},
    {Kind::Blade, 1029, "wardrobe_ursula", "Ursula", "七冰"},
    {Kind::Blade, 1030, "wardrobe_newt", "Newt", "纽兹"},
    {Kind::Blade, 1031, "wardrobe_nim", "Nim", "月"},
    {Kind::Blade, 1032, "wardrobe_sheba", "Sheba", "凛音"},
    {Kind::Blade, 1033, "wardrobe_vess", "Vess", "鸣"},
    {Kind::Blade, 1034, "wardrobe_adenine", "Adenine", "式"},
    {Kind::Blade, 1035, "wardrobe_electra", "Electra", "雷鼓"},
    {Kind::Blade, 1036, "wardrobe_zenobia", "Zenobia", "八重切"},
    {Kind::Blade, 1037, "wardrobe_finch", "Finch", "宇迦"},
    {Kind::Blade, 1038, "wardrobe_floren", "Floren", "萤"},
    {Kind::Blade, 1039, "wardrobe_kosmos", "KOS-MOS", "KOS-MOS"},
    {Kind::Blade, 1040, "wardrobe_herald", "Herald", "天威"},
    {Kind::Blade, 1041, "wardrobe_dahlia", "Dahlia", "月莲"},
    {Kind::Blade, 1042, "wardrobe_sever", "Sever", "神威"},
    {Kind::Blade, 1043, "wardrobe_akhos", "Akhos", "义经"},
    {Kind::Blade, 1044, "wardrobe_patroka", "Patroka", "弁庆"},
    {Kind::Blade, 1045, "wardrobe_mikhail", "Mikhail", "佐田彦"},
    {Kind::Blade, 1046, "wardrobe_obrona", "Obrona", "神八"},
    {Kind::Blade, 1047, "wardrobe_perdido", "Perdido", "罗刹"},
    {Kind::Blade, 1048, "wardrobe_cressidus", "Cressidus", "灭"},
    {Kind::Blade, 1104, "wardrobe_telos", "T-elos", "T-elos"},
    {Kind::Blade, 1105, "wardrobe_poppibuster", "Poppibuster", "花巴斯特"},
    {Kind::Blade, 1106, "wardrobe_shulk", "Shulk", "修尔克"},
    {Kind::Blade, 1107, "wardrobe_fiora", "Fiora", "菲奥伦"},
    {Kind::Blade, 1108, "wardrobe_corvin", "Corvin", "神八"},
    {Kind::Blade, 1109, "wardrobe_crossette", "Crossette", "火花"},
    {Kind::Blade, 1111, "wardrobe_elma", "Elma", "艾尔玛"},
    {Kind::Blade, 1113, "wardrobe_momo", "MOMO", "MOMO"},
};

inline const ExtraCharacterName* find_extra_character_name(Kind kind, uint32_t id) {
    for (const ExtraCharacterName& entry : kExtraCharacterNames) {
        if (entry.kind == kind && entry.id == id) return &entry;
    }
    return nullptr;
}

// Maps a standard story costume model path (group 00..14, variant 01..04, e.g. "bl/bl000201", "bl/bl100102",
// "pc/pc110602") to its index in kCharacters, or -1 if it belongs to a Rare/Torna/DLC Blade (group >= 20) or an
// extra character. Model numbers (YY in pcXXYYZZ / blXXYYZZ) do not always match CHR_Dr / CHR_Bl row IDs (e.g.
// Tora is pc..03.. / CHR_Dr 4, Blade Nia is bl..04.. / CHR_Bl 1011), so we map them explicitly.
inline int stock_character_index_for_source_model(std::string_view source_model) {
    const size_t slash = source_model.find_last_of('/');
    const std::string_view stem = (slash == std::string_view::npos) ? source_model : source_model.substr(slash + 1);
    if (stem.size() != 8) return -1;
    for (size_t k = 2; k < 8; ++k) {
        if (stem[k] < '0' || stem[k] > '9') return -1;
    }
    const int group = (stem[2] - '0') * 10 + (stem[3] - '0');
    if (group >= 20) return -1;  // bl20..bl99 are Common/Rare/Torna/DLC Blades, not story outfits
    const int variant = (stem[6] - '0') * 10 + (stem[7] - '0');
    if (variant < 1 || variant > 4) return -1;
    const uint32_t model_num = static_cast<uint32_t>((stem[4] - '0') * 10 + (stem[5] - '0'));
    if (stem.substr(0, 2) == "pc") {
        switch (model_num) {
        case 1: return find_character(Kind::Driver, 1);  // Rex
        case 2: return find_character(Kind::Driver, 2);  // Nia
        case 3: return find_character(Kind::Driver, 4);  // Tora
        case 5: return find_character(Kind::Driver, 3);  // Zeke
        case 6: return find_character(Kind::Driver, 6);  // Mòrag
        default: return -1;
        }
    }
    if (stem.substr(0, 2) == "bl") {
        switch (model_num) {
        case 1: return find_character(Kind::Blade, 1001);   // Pyra
        case 2: return find_character(Kind::Blade, 1002);   // Mythra
        case 4: return find_character(Kind::Blade, 1011);   // Nia (Blade)
        case 5: return find_character(Kind::Blade, 1004);   // Dromarch
        case 6: return find_character(Kind::Blade, 1005);   // Poppi α
        case 7: return find_character(Kind::Blade, 1006);   // Poppi QT
        case 8: return find_character(Kind::Blade, 1007);   // Poppi QTπ
        case 9: return find_character(Kind::Blade, 1010);   // Pandoria
        case 10: return find_character(Kind::Blade, 1009);  // Brighid
        default: return -1;
        }
    }
    return -1;
}

constexpr uint8_t kDynamicFirstMod = 1;  // 0 = kPickGame ("game"), 1 + j = mods[j]

inline int dynamic_mod_slot(Mods mods, uint8_t pick) {
    if (mods.empty() || pick < kDynamicFirstMod) return -1;
    const size_t idx = static_cast<size_t>(pick - kDynamicFirstMod);
    return (idx < mods.size()) ? static_cast<int>(idx) : -1;
}

inline uint8_t parse_dynamic_pick(std::string_view value, Mods mods) {
    for (size_t j = 0; j < mods.size(); ++j) {
        if (value == mods[j]) return static_cast<uint8_t>(kDynamicFirstMod + j);
    }
    return kPickGame;
}

inline std::string_view dynamic_pick_value(uint8_t pick, Mods mods) {
    if (const int slot = dynamic_mod_slot(mods, pick); slot >= 0) return mods[static_cast<size_t>(slot)];
    return kValueGame;
}

// Prefer a playable "...01" model over a cutscene variant ("...02") from the same drop-in folder.
inline bool prefer_dropin_model_path(std::string_view existing, std::string_view candidate) {
    auto is_primary = [](std::string_view path) {
        return path.size() >= 2 && path.substr(path.size() - 2) == "01";
    };
    return !is_primary(existing) && is_primary(candidate);
}

}  // namespace xc2::wardrobe
