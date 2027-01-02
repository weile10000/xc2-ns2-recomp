// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_guide_data.h"
#include "../env/xc2_world_env_debug.h"
#include "../xc2_wardrobe_logic.h"
#include "../xc2_weapon_transmog_logic.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace xc2::guide::world {
using Table = nav::ArchiveTable;
struct Text {
    std::string cn, en;
    const std::string &get(bool english) const { return english ? en : cn; }
};
enum class Target { Spawn, Patrol, Grave };
enum class Evidence { Missing, Ambiguous, Invalid, Static, Observed };
enum class ItemKind : uint8_t {
    Accessory = 0,
    Chip = 1,
    AuxCore = 2,
    Crystal = 3,
    Collectible = 4,
    KeyItem = 5,
};
struct Landmark {
    Point pos;
    Text name;
    Text subarea; // Level-2 Skip-Travel group/floor from MNU_MapGroup/MNU_MapInfo; empty if absent or duplicate
    uint32_t row{}, jump{}, msgId{}, menuGroup{}, menuMapImage{};
    std::optional<Point> landing;
};

// Format native 3-level Skip-Travel hierarchy: "Titan/Area › Sub-area/Floor › Landmark".
// Omits missing or duplicate levels cleanly without guessing.
inline std::string format_landmark_path(const Text &area, const Landmark &lm, bool english) {
    const std::string &l1 = area.get(english);
    const std::string &l2 = lm.subarea.get(english);
    const std::string &l3 = lm.name.get(english);
    std::string out;
    if (!l1.empty()) out = l1;
    if (!l2.empty() && l2 != l1 && l2 != l3) {
        if (!out.empty()) out += " › ";
        out += l2;
    }
    if (!l3.empty() && l3 != l1) {
        if (!out.empty()) out += " › ";
        out += l3;
    }
    return out;
}
struct Stats {
    uint8_t category{}; // 0..8 -> menu_enemy_category (1..9)
    uint16_t genus{};   // RSC_En.TypeGenus -> RSC_EnGenus -> btl_engenus_ms
    Text categoryName, genusName;
    uint8_t element{};  // 0=None, 1=Fire, 2=Water, 3=Wind, 4=Earth, 5=Electric, 6=Ice, 7=Light, 8=Dark
    uint8_t lvMin{}, lvMax{}, lvRand{};
    uint32_t hp{}, strength{}, ether{}, dex{}, agility{}, luck{};
    uint16_t critRate{}, guardRate{};
    int8_t rstPhys{}, rstEther{}; // signed % from RstPower / RstEther
    uint16_t rstCombo{}, ivdCombo{}; // bits 0..5 -> Knockback, Blowdown, Break, Topple, Launch, Smash
    uint16_t expRev{}, goldRev{}, wpRev{}, spRev{};
};
struct Drop {
    uint32_t itemId{};
    ItemKind kind{};
    Text name;
    uint16_t prob{}; // per-mille (e.g. 140 = 14.0%, 1000 = 100%)
    bool firstNamed{};
    bool isQuest{};
    bool isBonus{};
};
struct ConditionItem {
    Text name;
    uint32_t count{}; // 0 = must not hold, >=1 = must hold at least count
};
struct ConditionGimmick {
    Text target;
    Text skills;
    bool cleared{};
};
struct SpawnConditions {
    bool party{}, story{}, quest{}, flag{}, exclusion{}, other{}, any_of{};
    uint32_t tide{}, env_time{}, env_weather{}, env_tide{};
    std::vector<ConditionItem> items;
    std::vector<ConditionGimmick> gimmicks;
    std::vector<Text> field_skills;
    std::vector<Text> quests_main, quests_torna;
};
struct MapClimate {
    std::array<Text, 5> weather;
    std::array<uint32_t, 5> ids{};
    bool tidal{};
};
struct EnvironmentIndex {
    std::array<Text, 8> times;
    std::map<uint32_t, MapClimate> climates;
    std::map<uint32_t, SpawnConditions> conditions;
};
enum class Match { Unknown, Yes, No };
struct SpawnNote {
    std::string text;
    Match match = Match::Unknown;
};

// Direct masks belong to the selected pop, never to the book or the first site.
inline SpawnNote spawn_note(const EnvironmentIndex &env, uint32_t map, uint32_t time, uint32_t weather,
                            uint32_t condition, bool story, bool quest, bool en,
                            const env_debug::FieldEnvironment &now) {
    SpawnNote out;
    auto add = [&](const std::string &part) {
        if (!out.text.empty()) out.text += " · ";
        out.text += part;
    };
    const auto climate = env.climates.find(map);
    const auto *area = climate == env.climates.end() ? nullptr : &climate->second;
    const auto it = env.conditions.find(condition);
    SpawnConditions gates{};
    if (condition && it == env.conditions.end()) gates.other = true;
    else if (condition) gates = it->second;
    bool unknown = false, mismatch = false, compared = false;
    std::string current;
    auto compare = [&](uint32_t mask, uint32_t current) {
        if (!current || !mask) unknown = true;
        else {
            compared = true;
            mismatch |= !(mask & current);
        }
    };
    auto names = [&](const auto &labels, uint32_t mask, bool slots) {
        std::string result;
        for (size_t i = 0; i < labels.size(); ++i) {
            if (!(mask & (1u << i))) continue;
            if (slots && area && !area->ids[i]) continue;
            const auto &name = labels[i].get(en);
            if (name.empty()) return std::string{};
            bool duplicate = false;
            for (size_t j = 0; j < i; ++j)
                if ((mask & (1u << j)) && labels[j].get(en) == name) duplicate = true;
            if (duplicate) continue;
            if (!result.empty()) result += "/";
            result += name;
        }
        return result;
    };
    const bool live = map && now.map == map;
    if (time != 256) {
        const auto label = time <= 255 ? names(env.times, time, false) : std::string{};
        add(label.empty() ? (en ? "Time ?" : "时段待核") : label);
        compare(time, live && !label.empty() ? now.time_mask : 0);
        if (live && now.time_mask) {
            char clock[16]{};
            std::snprintf(clock, sizeof clock, "%02d:%02d", now.hour, now.minute);
            current = clock;
        }
    }
    if (weather != 255) {
        const auto label = area && weather <= 31 ? names(area->weather, weather, true) : std::string{};
        add(label.empty() ? (en ? "Weather ?" : "天气待核") : label);
        uint32_t valid = 0;
        if (live && area && !label.empty())
            for (unsigned i = 0; i < 5; ++i)
                if (now.weather_mask == (1u << i) && area->ids[i] &&
                    (area->ids[i] == now.weather_id || (i == 4 && !now.weather_id))) {
                    // Native setWeatherSlot stores ID 0 for slot five (0x2d6d90).
                    valid = now.weather_mask;
                    if (!current.empty()) current += " ";
                    current += area->weather[i].get(en);
                }
        compare(weather, valid);
    }
    if (gates.tide) {
        add(gates.tide == 1 ? (en ? "High tide" : "涨潮") : (en ? "Low tide" : "退潮"));
        compare(gates.tide, live ? now.tide : 0);
        if (live && now.tide) {
            if (!current.empty()) current += " ";
            current += now.tide == 1 ? (en ? "High tide" : "涨潮") : (en ? "Low tide" : "退潮");
        }
    }
    if (story || gates.story) add(en ? "Story" : "主线");
    if (quest || gates.quest) add(en ? "Quest" : "任务");
    if (gates.party) add(en ? "Party" : "队伍");
    if (!gates.gimmicks.empty()) add(en ? "Gimmick" : "机关");
    if (!gates.field_skills.empty()) add(en ? "Field skill" : "场景技能");
    if (!gates.items.empty()) add(en ? "Item" : "道具");
    if (gates.flag) add(en ? "Flag" : "旗标");
    if (gates.exclusion) add(en ? "Exclusions" : "排除条件");
    if (gates.other) add(en ? "Other" : "其他条件");
    if (!out.text.empty()) out.text = (en ? "Spawn  " : "出现  ") + out.text;
    if (live && compared) {
        out.match = mismatch ? Match::No : unknown ? Match::Unknown : Match::Yes;
        std::string status = (en ? "Now " : "当前 ") + current;
        if (mismatch) status += en ? " (mismatch)" : "（不符）";
        else if (!unknown) status += en ? " (fits, check spawn)" : "（环境相符，刷新待查）";
        else status += en ? " (partial)" : "（部分未知）";
        add(status);
    }
    if (area && area->tidal && !gates.tide) {
        if (live && now.tide)
            add(now.tide == 1 ? (en ? "Access: high tide" : "通行参考：当前涨潮")
                              : (en ? "Access: low tide" : "通行参考：当前退潮"));
        else add(en ? "Tides may affect access" : "潮位可能影响通行");
    }
    return out;
}

struct Site {
    uint32_t pop{};
    bool patrol{}, conditional{}, story{};
    uint32_t weather{}, time{}, scenarioMin{}, scenarioMax{}, condition{}, quest{};
    Evidence evidence{};
    uint32_t hash{};
    std::string key;
    std::optional<Point> spawn;
    std::vector<Point> route;
};
struct Entry {
    uint32_t config{}, book{}, level{}, map{}, pop{}, grave{};
    bool isUnique = true;
    bool torna{}, conditional{}, story{};
    uint32_t weather{}, time{}, scenarioMin{}, scenarioMax{}, condition{}, quest{};
    Text name, area;
    Stats stats;
    std::vector<Drop> drops;
    std::vector<Site> sites;
    Evidence fieldEvidence{}, graveEvidence{};
    bool patrol{};
    uint32_t fieldHash{}, graveHash{};
    std::string fieldKey, graveKey;
    std::string resource;
    std::string model, motion, headBone, centerBone;
    std::optional<Point> spawn, tomb;
    std::vector<Point> route;
};
struct DropSource {
    size_t entryIndex{};
    uint16_t prob{};
    bool firstNamed{};
    bool isQuest{};
    bool isBonus{};
};
struct DropEntry {
    uint32_t itemId{};
    ItemKind kind{};
    Text name;
    std::vector<DropSource> sources;
};
enum class BladeGroup : uint8_t {
    Story = 0,
    Rare = 1,
    TornaNg = 2,
    Dlc = 3,
    TornaVanguard = 4,
    Common = 5,
};

struct OutfitVariant {
    std::string model;
    std::string motion_override; // optional; empty = use character base motion
    Text name;
    bool is_default = false;
    bool is_ns2 = false;
    std::string f1_value{}; // empty for gallery-only variants
    bool is_mod = false;
};

struct DriverEntry {
    uint32_t id = 0; // CHR_Dr row id
    bool torna = false;
    Text name;
    std::vector<OutfitVariant> outfits;
    std::string base_motion;
    std::string battle_motion; // <mot>_<wt:02d> for main-game drivers, base_motion for Torna
    std::string head_bone;
    std::string center_bone;
    std::set<uint32_t> linked_blades; // Table presets, not live ownership
    uint32_t def_blade_id = 0; // CHR_Dr.DefBlade1 (e.g. 1124=Lora, 1125=Addam, 1126=Hugo in Torna)
    uint8_t wpn_type = 0;
    uint8_t role = 0; // 1=TNK, 2=ATK, 3=HLR
    uint16_t def_wpn_r = 0;
    uint16_t def_wpn_l = 0;
    Text wpn_type_name;
    std::string wpn_r_model, wpn_r_motion;
    std::string wpn_l_model, wpn_l_motion;
    std::string mount_r_out, mount_l_out;
    std::string mount_r_in, mount_l_in;
    uint32_t hp99{}, str99{}, eth99{}, dex99{}, agi99{}, lck99{};
    uint16_t voice_id = 0; // CHR_Dr.Voice (Wwise speaker_id, e.g. 1=Rex, 701=Lora)
};

struct BladeEntry {
    uint32_t id = 0; // CHR_Bl row id
    BladeGroup group = BladeGroup::Story;
    bool torna = false;
    uint8_t element = 0; // 0..8
    uint8_t role = 0;    // 1=TNK, 2=ATK, 3=HLR (from ITM_PcWpnType.Role)
    uint8_t wpn_type = 0;
    uint16_t def_wpn_r = 0;
    uint16_t def_wpn_l = 0;
    Text name;
    Text wpn_type_name;
    Text cast;        // Voice actor from menu_cast_name
    Text illustrator; // Illustrator from menu_ilust_name
    std::vector<OutfitVariant> outfits;
    std::string base_motion;
    std::string drawn_motion; // *09.mot Vanguard combat motion when available
    std::string head_bone;
    std::string center_bone;
    std::string wpn_r_model, wpn_r_motion;
    std::string wpn_l_model, wpn_l_motion;
    std::string mount_r_out, mount_l_out;
    std::string mount_r_in, mount_l_in;
    uint8_t orb_num = 0;
    int8_t p_armor = 0, e_armor = 0;
    uint16_t voice_id = 0;                   // CHR_Bl.Voice (Wwise speaker_id, e.g. 11=Pyra, 54=KOS-MOS)
    std::array<std::string, 3> menu_voices{}; // CHR_Bl.MnuVoice1..3 ("voice_<id>_Play")
};

struct WeaponEntry {
    uint8_t wpn_type = 0;
    uint8_t role = 0; // 1=TNK, 2=ATK, 3=HLR
    uint16_t rsc_r = 0;
    uint16_t rsc_l = 0;
    bool is_exclusive = false;
    bool is_dual = false;
    uint32_t exclusive_owner_id = 0; // CHR_Bl id or Torna CHR_Dr id when signature
    bool owner_is_driver = false;
    uint16_t damage = 0;
    uint16_t crit_rate = 0;
    uint16_t guard_rate = 0;
    Text name;
    Text wpn_type_name;
    Text owner_name; // Signature Blade/Driver name (empty for shared Core Chip weapons)
    Text source_tag; // Exclusive Blade tag or Core Chip name(s)
    std::string model_r, motion_r;
    std::string model_l, motion_l;
};

struct WeaponOwnerRef {
    uint32_t id = 0; // CHR_Bl id (or CHR_Dr id when is_driver)
    bool is_driver = false;
    uint8_t wpn_type = 0;
    uint8_t role = 0;
    uint8_t element = 0;
    uint16_t def_rsc_r = 0;
    uint16_t def_rsc_l = 0;
    Text name;
    Text wpn_type_name;
};

struct WeaponTypeInfo {
    uint8_t id = 0;
    uint8_t role = 0;
    Text name;
};

struct ShowcaseIndex {
    std::vector<DriverEntry> drivers;
    std::vector<BladeEntry> blades;
    std::vector<BladeEntry> common_blades;  // All F1-classified Common Blade templates (CHR_Bl)
    std::vector<WeaponEntry> weapons;
    std::vector<WeaponTypeInfo> weapon_types;
    std::vector<WeaponOwnerRef> weapon_owners;
    std::set<uint32_t> weapon_users;
    std::map<uint32_t, uint32_t> default_weapons;
    std::vector<std::pair<uint32_t, uint32_t>> unique_default_weapons;  // canonical_id -> packed {r, l} (F1 parity)
};

inline bool weapon_is_owner_signature(const WeaponEntry &we, const WeaponOwnerRef &owner) {
    if (we.exclusive_owner_id != 0u && we.exclusive_owner_id == owner.id && we.owner_is_driver == owner.is_driver)
        return true;
    if (we.wpn_type == owner.wpn_type &&
        (owner.def_rsc_r != 0u || owner.def_rsc_l != 0u) &&
        we.rsc_r == owner.def_rsc_r && we.rsc_l == owner.def_rsc_l)
        return true;
    return false;
}

inline bool weapon_matches_owner(const WeaponEntry &we, const WeaponOwnerRef &owner) {
    if (weapon_is_owner_signature(we, owner)) return true;
    return !we.is_exclusive && we.wpn_type == owner.wpn_type;
}

// Keys are CHR_Bl and CHR_EnArrange ids, never enemy book numbers.
// Group alternatives share a single node and counter.
enum class Requirement { Unknown, NoTask, Battle, Collect, Use, Reach, Talk, BladeQuest, Quest, Trust, FieldSkill, Stat,
                         Chart, Party, Craft, MercRank, MercMission, Development, Unique, Delivery, Dig, Deeds, Visit };
struct AffinityGate {
    uint32_t type, ref, minimum{}, maximum{};
    Requirement kind = Requirement::Unknown;
    uint32_t set_id{};
    bool objective{};
    uint32_t exclude_min{}, exclude_max{}, talk{}, quest_id{};
    bool excluded(uint32_t scenario) const {
        return exclude_min && scenario >= exclude_min && scenario <= exclude_max;
    }
    bool story() const { return type == 1 && minimum && maximum >= minimum; }
};
struct AffinityNode {
    uint32_t blade, role, level, purpose, slot, battle, config, required, count_flag, condition;
    Text description;
    uint32_t goal{}, task_type{}, task_id{}, branch{}, stat{};
    Requirement kind = Requirement::Unknown;
    std::vector<AffinityGate> gates;
    Text ability;
    uint32_t set_id{}, quest{};

    std::vector<uint32_t> alternatives;
    uint32_t enemy_group{}, material{}, pouch_item{};
    bool group_normal{}, group_unique{};

    // A scenario comparison is evidence for this range alone, never a node unlock.
    bool can_route(bool free, uint32_t scenario, const auto &met) const {
        if (free) return true;
        for (const auto &g : gates) {
            if (g.kind == Requirement::Chart && met(*this, g)) continue;
            if (!g.story() || scenario < g.minimum || scenario > g.maximum || g.excluded(scenario)) return false;
        }
        return true;
    }
};

struct AffinityLink {
    static constexpr size_t none = size_t(-1);
    size_t row, destination;
    bool partner = false, active = false;
};

struct AffinityIndex {
    std::vector<AffinityNode> rows;
    std::map<uint32_t, std::vector<size_t>> by_blade, by_config;
    size_t closed = 0;
    std::map<uint32_t, std::vector<size_t>> monsters, blades;
    // Gallery and playable rows may share a character but use different charts.
    std::map<uint32_t, uint32_t> alternate_chart;
    // Field skills can be prerequisites without belonging to the 35 displayed nodes.
    std::vector<AffinityNode> field_requirements;

    uint32_t chart_for(uint32_t gallery_id, const auto &has_chart) const {
        const auto it = alternate_chart.find(gallery_id);
        if (it != alternate_chart.end() && !has_chart(gallery_id) &&
            (!by_blade.contains(gallery_id) || has_chart(it->second))) return it->second;
        return gallery_id;
    }

    // Bind after sorting. Keep all map variants, but never invent a gallery
    // entry for an outfit or NPC that only exists in the source tables.
    void bind(const std::vector<Entry> &entries, const std::vector<BladeEntry> &gallery) {
        monsters.clear();
        blades.clear();
        for (size_t i = 0; i < entries.size(); ++i)
            if (by_config.count(entries[i].config)) monsters[entries[i].config].push_back(i);
        for (size_t i = 0; i < gallery.size(); ++i) {
            const auto id = gallery[i].id;
            if (by_blade.count(id)) blades[id].push_back(i);
            if (auto it = alternate_chart.find(id); it != alternate_chart.end())
                blades[it->second].push_back(i);
        }
    }

    const AffinityNode *prerequisite(const AffinityNode &node, const AffinityGate &gate) const {
        if (gate.kind != Requirement::Chart || !gate.set_id || !gate.minimum || gate.minimum > 5) return nullptr;
        const auto it = by_blade.find(node.blade);
        if (it == by_blade.end()) return nullptr;
        for (auto i : it->second) {
            const auto &candidate = rows[i];
            if (candidate.set_id == gate.set_id && candidate.level == gate.minimum) return &candidate;
        }
        for (const auto &candidate : field_requirements)
            if (candidate.blade == node.blade && candidate.set_id == gate.set_id &&
                candidate.level == gate.minimum) return &candidate;
        return nullptr;
    }

    struct NoEvidence {
        bool operator()(const AffinityNode &, const AffinityGate &) const { return false; }
    };
    template<class Visible, class Met = NoEvidence>
    std::vector<AffinityLink> resolve(bool from_blade, uint32_t id, Visible visible,
                                      bool free = false, uint32_t scenario = 0, Met met = {}) const {
        std::vector<AffinityLink> result;
        const auto &sources = from_blade ? by_blade : by_config;
        const auto &targets = from_blade ? monsters : blades;
        const auto source = sources.find(id);
        if (source == sources.end()) return result;
        for (auto i : source->second) {
            const auto before = result.size();
            auto append = [&](uint32_t key) {
                if (auto dest = targets.find(key); dest != targets.end())
                    for (auto j : dest->second)
                        if (visible(j)) result.push_back({i, j});
            };
            if (rows[i].can_route(free, scenario, met)) {
                append(from_blade ? rows[i].config : rows[i].blade);
                if (from_blade)
                    for (auto config : rows[i].alternatives) append(config);
            }
            if (from_blade && result.size() == before) result.push_back({i, AffinityLink::none});
        }
        return result;
    }

    void add(AffinityNode row) {
        by_blade[row.blade].push_back(rows.size());
        if (row.config) by_config[row.config].push_back(rows.size());
        for (auto config : row.alternatives) by_config[config].push_back(rows.size());
        rows.push_back(std::move(row));
    }
};

// Estimates arrive in walk / staged approach order. Row zero is the player.
// A usable local path wins even if another start has a shorter first leg.
template<class Discovered>
inline const nav::LandmarkEstimate *talk_approach(const std::vector<nav::LandmarkEstimate> &routes,
                                                const std::vector<uint32_t> &rows, Discovered discovered) {
    const nav::LandmarkEstimate *best = nullptr;
    for (const auto &route : routes) {
        if (route.index < 0 || size_t(route.index) >= rows.size() ||
            (route.kind != nav::RouteKind::Complete && route.kind != nav::RouteKind::Partial))
            continue;
        const auto row = rows[route.index];
        if (!row)
            return &route;
        if (!best || (!discovered(rows[best->index]) && discovered(row)))
            best = &route;
    }
    return best;
}

struct TalkSite {
    uint32_t map{};
    Point point{};
    Text area, inn;
};
struct TalkGate {
    uint32_t type{}, id{}, low{}, high{}, except_low{}, except_high{}, quest_flag{};
    Text name;
};
struct Talk {
    uint32_t id{}, event{};
    Text name;
    bool staged{}, checked{};
    TalkSite first, final;
    std::vector<TalkGate> before, appearance, interaction;
    std::vector<size_t> nodes;
    std::set<uint32_t> people;
    const TalkSite *step(int state) const {
        if (!checked || state < 0 || state > 1) return nullptr;
        const auto &site = staged && !state ? first : final;
        return site.map ? &site : nullptr;
    }
};
struct GatheringSite {
    uint32_t map{}, row{}, time{}, weather{}, condition{}, weight{}, minimum{}, maximum{};
    Point point{};
    Text area, type, skill;
    bool torna{}, salvage{};
    uint32_t skill_id{};
};
struct Material {
    Text name, tag;
    std::vector<GatheringSite> sites;
    size_t drop = size_t(-1);
    bool key{}, shop{}, extra{};
    Text category;
    std::vector<Text> rewards;
    bool quest_drop{};
};
enum class ShopItemKind : uint8_t { Unknown, Pouch, Chip, Accessory, Cylinder, Info, Treasure, KeyItem, Crystal, AuxCore };
struct ShopNpc {
    uint32_t map{}, pop_row{}, scen_min{}, scen_max{}, quest_flag{}, condition{};
    uint8_t dev_town{};
    Point point{};
    Text area, npc_name;
    bool torna{}, has_point{};
};
struct ShopCondItem {
    uint32_t item_id{}, count{};
    Text name;
    bool is_contract{};
    std::vector<Text> merc_missions, quests;
    std::vector<uint32_t> quest_uids;
};
struct ShopCondQuest {
    uint32_t quest_id{}, min_stage{}, max_stage{};
    Text title;
    bool is_blade{}, is_mini{}, is_torna{};
};
struct ShopCondition {
    bool any_of{};
    uint32_t scen_min{}, scen_max{}, not_scen_min{}, not_scen_max{};
    uint32_t merc_rank_min{}, merc_rank_max{};
    uint32_t community_lv_min{}, community_lv_max{};
    uint32_t talk_id{};
    Text talk_name;
    std::vector<ShopCondItem> items;
    std::vector<ShopCondQuest> quests;
    std::vector<Text> party_names;
    uint32_t ach_set{}, ach_val{};
    uint32_t env_time{}, env_weather{}, env_tide{};
    bool has_party{}, has_flag{}, has_other{};
};
struct ShopStockSlot {
    uint32_t item_id{}, price{}, condition_id{};
    ShopItemKind kind{};
    Text name;
    bool is_add{}, deed_excluded{};
    uint8_t slot_bit{};
};
struct ShopCraftOutput {
    uint32_t item_id{}, condition_id{};
    ShopItemKind kind{};
    Text name;
    bool is_add{};
};
struct ShopDeed {
    uint32_t item_id{}, priv_flag{}, required_mask{}, price{};
    Text name, effect;
};
struct ShopEntry {
    uint32_t id{}, icon_id{}, map{};
    uint8_t shop_type{}, dev_town{};
    bool torna{}, is_special{};
    Text name, category, area, dev_town_name;
    std::array<uint8_t, 5> discounts{};
    std::vector<ShopStockSlot> stock;
    std::vector<ShopCraftOutput> crafts;
    ShopDeed deed;
    std::vector<ShopNpc> npcs;
};
struct PouchSource {
    uint32_t shop_id{}, condition_id{};
    size_t slot_idx{};
    bool is_add{}, is_craft{};
};
struct PouchItemEntry {
    uint32_t id{}, price{}, duration_min{}, max_hold{}, trust{};
    uint8_t cat_idx{};
    Text name, category, effects;
    std::vector<PouchSource> sources;
    std::vector<Text> rewards;
};
struct ChipShopRef {
    uint32_t shop_id{}, condition_id{};
    size_t slot_idx{};
    bool is_add{};
};
struct ChipItemEntry {
    uint32_t id{}, price{}, price_ira{};
    uint8_t rank{};
    Text name;
    std::vector<ChipShopRef> shops;
    size_t drop_idx = size_t(-1);
    std::vector<Text> rewards;
};
struct ShopCatalog {
    std::map<uint32_t, ShopEntry> shops;
    std::map<uint32_t, PouchItemEntry> pouch_items;
    std::map<uint32_t, Text> pouch_categories;
    std::map<uint32_t, ChipItemEntry> chips;
    std::map<uint32_t, ShopCondition> conditions;
};
enum class QuestKind : uint8_t { Side = 0, Blade = 1, Merc = 2, Torna = 3 };
inline constexpr uint32_t quest_uid(uint32_t id, bool torna) {
    return (torna ? 100000u : 0u) + id;
}
struct QuestAnchor {
    uint32_t map{}, pop_row{}, npc_id{};
    bool torna{}, has_point{};
    Point point{};
    Text area, npc_name;
    uint32_t scen_min{}, scen_max{}, time_mask{}, quest_flag{}, condition{};
};
struct QuestStage {
    uint32_t id{}, flag_cld{}, next_a{}, next_b{}, map_id{};
    std::vector<Text> logs;
    std::vector<uint32_t> enemy_configs;
    std::vector<uint32_t> material_ids;
    std::vector<uint32_t> npc_ids;
    std::optional<QuestAnchor> anchor;
};
struct QuestRewardItem {
    uint32_t item_id{}, count{};
    Text name;
    bool is_pouch{}, is_chip{}, is_material{}, is_contract{};
};
struct QuestAffinityRef {
    uint32_t blade_id{};
    size_t row{};
    Text desc;
};
struct QuestEntry {
    uint32_t uid{}, id{}, flag_prt{}, zone_map{}, client_npc{};
    QuestKind kind{};
    bool torna{}, is_story_sub{}, is_mini{}, repeatable{};
    Text title, summary, result_a, result_b, zone_name, client_name;
    std::vector<uint32_t> blade_ids;
    std::vector<Text> field_skill_names;
    std::vector<uint32_t> field_skill_ids;
    uint32_t reward_exp{}, reward_gold{}, reward_sp{}, reward_trust{}, reward_dev{};
    std::vector<QuestRewardItem> reward_items;
    std::vector<uint32_t> unlocked_shops;
    std::vector<uint32_t> community_flags;
    std::vector<QuestAffinityRef> affinity_blades;
    // Mercenary Mission fields (kind == QuestKind::Merc)
    uint32_t merc_id{}, duration_min{}, merc_category{}, unlock_cond{};
    std::vector<Text> merc_reqs;
    // Accept / placement metadata
    uint32_t accept_cond{}, accept_scen_min{}, accept_scen_max{}, accept_time{};
    std::vector<QuestAnchor> anchors;
    std::vector<QuestStage> stages;
};
struct CommunityLocation {
    uint8_t area_num{};
    Text area_name, landmark_name;
    uint32_t cond_id{};
};
struct CommunityMember {
    uint32_t hitonowa_flag{}, meet_flag{}, primary_npc{};
    std::vector<uint32_t> npc_ids;
    Text name, job, quote;
    std::vector<CommunityLocation> locations;
    std::vector<uint32_t> quest_uids;
    std::vector<QuestAnchor> anchors;
};
struct QuestCatalog {
    std::map<uint32_t, QuestEntry> quests;
    std::unordered_map<uint32_t, uint32_t> child_to_parent; // child quest_uid -> root quest_uid
    std::map<uint32_t, CommunityMember> community;
    std::array<uint32_t, 6> community_thresholds{1u, 16u, 32u, 48u, 64u, 89u};
    std::map<uint32_t, ShopCondition> conditions;
    std::map<uint32_t, std::vector<uint32_t>> item_to_quests;
    const QuestEntry *find(uint32_t id, bool torna) const {
        const uint32_t u = quest_uid(id, torna);
        if (const auto it = quests.find(u); it != quests.end()) return &it->second;
        if (const auto cit = child_to_parent.find(u); cit != child_to_parent.end()) {
            const auto pit = quests.find(cit->second);
            return pit == quests.end() ? nullptr : &pit->second;
        }
        return nullptr;
    }
    const QuestEntry *find_uid(uint32_t uid) const {
        const auto it = quests.find(uid);
        return it == quests.end() ? nullptr : &it->second;
    }
    const CommunityMember *find_community(uint32_t hflag) const {
        const auto it = community.find(hflag);
        return it == community.end() ? nullptr : &it->second;
    }
};
struct BladeCombatInfo {
    std::array<Text, 3> specials;      // BArts1..3 -> BTL_Arts_Bl (btl_arts_bl_ms)
    std::array<Text, 3> blade_arts;    // NArts1..3 -> BTL_Arts_BlSp (btl_arts_blsp_ms)
    std::array<Text, 3> battle_skills; // BSkill1..3 -> BTL_Skill_Bl (btl_skill_bl_name)
};
struct PouchPreferences {
    std::array<uint16_t, 2> items{}, categories{};
    enum class Match { None, Category, Item };
    Match match(const PouchItemEntry &p) const {
        if (p.id && (items[0] == p.id || items[1] == p.id)) return Match::Item;
        // PouchItemEntry uses the menu message index (1..12), not the raw category (12..23).
        const unsigned raw = 11u + p.cat_idx;
        if (p.cat_idx && raw <= 23 && (categories[0] == raw || categories[1] == raw)) return Match::Category;
        return Match::None;
    }
    bool operator==(const PouchPreferences &) const = default;
};

struct DriverArt {
    uint8_t combo_mask{}; // One bit per Driver Combo stage, even on multi-hit Arts.
    struct Rank {
        uint32_t power{}, recast{}, cost{};
        Text effect;
    };
    Text caption;
    std::array<Rank, 5> ranks{};
};
struct DriverSkillInfo {
    Text name;
    Text effect;
};
struct WeaponStatInfo {
    Text name;
    Text chip_name, special;
    uint16_t rsc_r{}, rsc_l{};
    bool has_special = false;
    const WeaponEntry *preview(const ShowcaseIndex &sc) const {
        if (!rsc_r && !rsc_l) return nullptr;
        for (const auto &we : sc.weapons)
            if (we.wpn_type == wpn_type && we.rsc_r == rsc_r && we.rsc_l == rsc_l &&
                (!rsc_r || !we.model_r.empty()) && (!rsc_l || !we.model_l.empty())) return &we;
        return nullptr;
    }
    uint32_t chip_id = 0;
    uint16_t wpn_type = 0;
    uint16_t damage = 0;
    uint16_t crit_rate = 0;
    uint16_t guard_rate = 0;
};
struct FieldRequirement {
    uint32_t skill{}, level{};
};
struct FieldCheck {
    uint32_t id{};
    std::array<FieldRequirement, 2> needs{};
};
struct Index {
    std::map<uint32_t, Text> field_names;
    std::vector<FieldCheck> field_checks;
    std::vector<FieldRequirement> field_individual;
    std::map<uint32_t, Material> materials;
    ShopCatalog shops;
    QuestCatalog quests;
    std::vector<Talk> talks;
    std::map<std::string, Text> talk_actions;
    EnvironmentIndex environment;
    AffinityIndex affinity;
    std::vector<Entry> entries;
    std::vector<DropEntry> drops;
    std::array<Text, 9> categories;
    std::map<uint32_t, std::vector<Landmark>> landmarks;
    std::map<uint32_t, std::string> resources;
    ShowcaseIndex showcase;
    std::unordered_map<uint32_t, Text> driver_arts;
    std::unordered_map<uint32_t, DriverArt> art_details;
    std::unordered_map<uint32_t, DriverSkillInfo> driver_skills;
    std::vector<std::array<uint8_t, 3>> blade_routes;
    std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> arts_by_weapon;
    std::unordered_map<uint32_t, BladeCombatInfo> blade_combat;
    std::unordered_map<uint32_t, PouchPreferences> driver_preferences;
    std::unordered_map<uint32_t, WeaponStatInfo> weapon_stats;
    std::map<uint32_t, std::array<uint32_t, 38>> chip_weapons;
    std::unordered_map<uint32_t, Text> wpn_type_names;
    std::unordered_map<uint32_t, uint8_t> weapon_roles, hana_roles, hana_elements;
    std::map<std::array<uint8_t, 3>, Text> driver_classes;
    std::unordered_map<uint32_t, Text> blade_names;
    std::unordered_map<uint32_t, Text> common_blade_names;  // bld_bladename (1..325), indexed by GfDataBlade +0x834
};

inline std::string make_vanguard_motion_stem(const std::string &base_mot) {
    if (base_mot.size() >= 4 && base_mot.rfind("bl/", 0) == 0) {
        return base_mot.substr(0, base_mot.size() - 2) + "09";
    }
    return {};
}

inline std::string make_driver_battle_motion_stem(const std::string &base_mot, uint32_t wt_motion) {
    if (base_mot.empty() || !wt_motion || wt_motion > 99u) return {};
    char buf[16]{};
    std::snprintf(buf, sizeof buf, "_%02u", wt_motion);
    return base_mot + buf;
}

inline uint32_t driver_mount_row_id(uint32_t dr_id) {
    if (dr_id >= 1u && dr_id <= 13u) return dr_id;
    if (dr_id >= 17u && dr_id <= 25u) return dr_id - 3u; // MT#14..22 map to Torna CHR_Dr#17..25
    return 0u;
}

inline std::string clean_msg_line(std::string s) {
    s = plain(s);
    for (char &ch : s) {
        if (ch == '\n' || ch == '\r') ch = ' ';
    }
    // Collapse consecutive spaces
    std::string out;
    out.reserve(s.size());
    bool prev_sp = false;
    for (char ch : s) {
        if (ch == ' ') {
            if (!out.empty() && !prev_sp) out.push_back(' ');
            prev_sp = true;
        } else {
            out.push_back(ch);
            prev_sp = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Detect untranslated Japanese kana (Hiragana U+3041..3096, Katakana letters U+30A1..30FA;
// excludes middle dot U+30FB and prolonged sound mark U+30FC).
inline bool text_has_kana(const std::string &s) {
    for (size_t i = 0; i + 2 < s.size(); ++i) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        const auto b1 = static_cast<unsigned char>(s[i + 1]);
        const auto b2 = static_cast<unsigned char>(s[i + 2]);
        if (b0 != 0xE3u) continue;
        const uint32_t cp = ((b0 & 0x0Fu) << 12u) | ((b1 & 0x3Fu) << 6u) | (b2 & 0x3Fu);
        if ((cp >= 0x3041u && cp <= 0x3096u) || (cp >= 0x30A1u && cp <= 0x30FAu)) return true;
    }
    return false;
}

inline int8_t signed_i8(uint32_t v) {
    return static_cast<int8_t>(v & 0xFFu);
}

inline uint32_t scale_stat(uint32_t base, uint32_t param_rev, uint32_t arrange_rev) {
    const double p = param_rev ? (static_cast<double>(param_rev) / 1000.0) : 1.0;
    const double a = arrange_rev ? (static_cast<double>(arrange_rev) / 1000.0) : 1.0;
    const double val = static_cast<double>(base) * p * a;
    return val > 0.5 ? static_cast<uint32_t>(std::llround(val)) : 0u;
}

// FNV-1a over the local transform(s). A changed map or mod invalidates the
// observation even when its row numbers have not changed.
inline uint32_t fingerprint(std::span<const Point> points) {
    uint32_t h = 2166136261u;
    for (auto b : std::as_bytes(points))
        h = (h ^ std::to_integer<uint8_t>(b)) * 16777619u;
    return h;
}

inline bool valid(Point p) {
    return std::abs(p.x) < 100000 && std::abs(p.y) < 100000 && std::abs(p.z) < 100000;
}

// Keep observation provenance separate from permission to pin. The old
// patrol observation applies to one rematch segment only, never the route.
inline bool observed_segment(const Entry &e, size_t segment) {
    return e.map == 6 && !e.torna && e.resource == "ma05a" && e.config == 707 && e.pop == 5170 &&
           e.grave == 78 && segment == 6 && e.route.size() == 13 && fingerprint(e.route) == 0x889c5c65u;
}

inline std::string identity(const Entry &e) {
    return std::to_string(e.map) + "/" + e.resource + (e.torna ? "/T/" : "/M/") + std::to_string(e.config) +
           "/" + std::to_string(e.pop);
}

inline std::string site_identity(const Entry &e, uint32_t pop_id) {
    return std::to_string(e.map) + "/" + e.resource + (e.torna ? "/T/" : "/M/") + std::to_string(e.config) +
           "/" + std::to_string(pop_id);
}

inline void record_site_link(const Entry &e, Site &s) {
    if (s.spawn && valid(*s.spawn) &&
        (!s.patrol || (s.route.size() >= 2 && std::all_of(s.route.begin(), s.route.end(), valid) &&
                       !std::memcmp(&*s.spawn, &s.route.front(), sizeof(Point))))) {
        s.evidence = Evidence::Static;
        s.key = site_identity(e, s.pop);
        s.hash = s.patrol ? fingerprint(s.route) : fingerprint({&*s.spawn, 1});
    }
}

inline void record_links(Entry &e) {
    if (e.spawn && valid(*e.spawn) &&
        (!e.patrol || (e.route.size() >= 2 && std::all_of(e.route.begin(), e.route.end(), valid) &&
                       !std::memcmp(&*e.spawn, &e.route.front(), sizeof(Point))))) {
        e.fieldEvidence = Evidence::Static;
        e.fieldKey = identity(e);
        e.fieldHash = e.patrol ? fingerprint(e.route) : fingerprint({&*e.spawn, 1});
    }
    if (e.grave && e.tomb && valid(*e.tomb)) {
        e.graveKey = identity(e) + "/" + std::to_string(e.grave);
        e.graveHash = fingerprint({&*e.tomb, 1});
        const bool observed =
            e.map == 6 && !e.torna && e.resource == "ma05a" &&
            ((e.config == 705 && e.pop == 5073 && e.grave == 3 && e.graveHash == 0xac098b73u) ||
             (e.config == 707 && e.pop == 5170 && e.grave == 78 && e.graveHash == 0xf7a7135au));
        e.graveEvidence = observed ? Evidence::Observed : Evidence::Static;
    }
}

struct RoutePick {
    size_t segment{};
    float fraction{};
};
inline Point along(Point a, Point b, float t) {
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
}
inline std::optional<Point> destination(const Entry &e, Target t, uint32_t live, bool torna,
                                        std::optional<RoutePick> pick = {}) {
    if (!live || live != e.map || e.torna != torna || !e.config || !e.pop || e.resource.empty())
        return {};
    if (t == Target::Grave) {
        if (e.graveEvidence < Evidence::Static || !e.grave || !e.tomb || !valid(*e.tomb) ||
            e.graveKey != identity(e) + "/" + std::to_string(e.grave) ||
            fingerprint({&*e.tomb, 1}) != e.graveHash)
            return {};
        return e.tomb;
    }
    if (e.fieldEvidence < Evidence::Static || !e.spawn || !valid(*e.spawn) || e.fieldKey != identity(e))
        return {};
    if (t == Target::Spawn && !e.patrol && e.route.empty() && fingerprint({&*e.spawn, 1}) == e.fieldHash)
        return e.spawn;
    if (t != Target::Patrol || !e.patrol || !pick || e.route.size() < 2 ||
        pick->segment >= e.route.size() - 1 || !(pick->fraction >= 0 && pick->fraction <= 1) ||
        fingerprint(e.route) != e.fieldHash || std::memcmp(&*e.spawn, &e.route.front(), sizeof(Point)))
        return {};
    return along(e.route[pick->segment], e.route[pick->segment + 1], pick->fraction);
}

inline std::optional<Point> site_destination(const Entry &e, size_t site_idx, uint32_t live, bool torna,
                                             std::optional<RoutePick> pick = {}) {
    if (!live || live != e.map || e.torna != torna || !e.config || e.resource.empty() ||
        site_idx >= e.sites.size())
        return {};
    const auto &s = e.sites[site_idx];
    if (s.evidence < Evidence::Static || !s.pop || !s.spawn || !valid(*s.spawn) ||
        s.key != site_identity(e, s.pop))
        return {};
    if (!s.patrol) {
        if (!s.route.empty() || fingerprint({&*s.spawn, 1}) != s.hash)
            return {};
        return s.spawn;
    }
    if (!pick || s.route.size() < 2 || pick->segment >= s.route.size() - 1 ||
        !(pick->fraction >= 0 && pick->fraction <= 1) || fingerprint(s.route) != s.hash ||
        std::memcmp(&*s.spawn, &s.route.front(), sizeof(Point)))
        return {};
    return along(s.route[pick->segment], s.route[pick->segment + 1], pick->fraction);
}

inline void build_drop_index(Index &index) {
    std::map<uint32_t, DropEntry> by_item;
    for (size_t ei = 0; ei < index.entries.size(); ++ei) {
        const auto &e = index.entries[ei];
        for (const auto &d : e.drops) {
            if (!d.itemId)
                continue;
            auto &de = by_item[d.itemId];
            if (!de.itemId) {
                de.itemId = d.itemId;
                de.kind = d.kind;
                de.name = d.name;
            }
            // Merge duplicate slots of the same item on the same monster by keeping highest prob / flags.
            auto it = std::find_if(de.sources.begin(), de.sources.end(),
                                   [&](const DropSource &s) { return s.entryIndex == ei; });
            if (it != de.sources.end()) {
                it->prob = std::max(it->prob, d.prob);
                it->firstNamed = it->firstNamed || d.firstNamed;
                it->isQuest = it->isQuest || d.isQuest;
                it->isBonus = it->isBonus || d.isBonus;
            } else {
                de.sources.push_back({ei, d.prob, d.firstNamed, d.isQuest, d.isBonus});
            }
        }
    }
    index.drops.clear();
    index.drops.reserve(by_item.size());
    for (auto &[id, de] : by_item) {
        std::stable_sort(de.sources.begin(), de.sources.end(), [&](const DropSource &a, const DropSource &b) {
            if (a.prob != b.prob)
                return a.prob > b.prob;
            const auto &ea = index.entries[a.entryIndex];
            const auto &eb = index.entries[b.entryIndex];
            if (ea.isUnique != eb.isUnique)
                return ea.isUnique > eb.isUnique;
            return ea.level < eb.level;
        });
        index.drops.push_back(std::move(de));
    }
    std::stable_sort(index.drops.begin(), index.drops.end(), [](const DropEntry &a, const DropEntry &b) {
        if (a.kind != b.kind)
            return static_cast<uint8_t>(a.kind) < static_cast<uint8_t>(b.kind);
        return a.itemId < b.itemId;
    });
}

// Sort projections and endpoints together. A disconnected projection should
// not hide an accessible endpoint on the same segment.
inline std::vector<RoutePick> choices(const std::vector<Point> &route, Point player) {
    std::vector<std::pair<float, RoutePick>> ranked;
    if (!valid(player))
        return {};
    for (size_t i = 0; i + 1 < route.size(); ++i) {
        const auto a = route[i], b = route[i + 1];
        if (!valid(a) || !valid(b))
            return {};
        const float dx = b.x - a.x, dz = b.z - a.z, dy = b.y - a.y;
        const float len = dx * dx + dz * dz;
        const float t = len > .0001f ? ((player.x - a.x) * dx + (player.z - a.z) * dz) / len
                                     : (std::abs(dy) > .001f ? (player.y - a.y) / dy : 0.f);
        auto add = [&](float f) {
            auto p = along(a, b, f);
            const float h = p.y - player.y;
            ranked.push_back({std::hypot(p.x - player.x, p.z - player.z) + 2 * std::abs(h), {i, f}});
        };
        if (!i)
            add(0);
        if (t > 0 && t < 1)
            add(t);
        // A long span can cross a walkable strip even when both ends and
        // the closest projection are out over water or on another floor.
        const int steps = std::clamp(int(std::ceil(std::sqrt(len) / 10.f)), 1, 64);
        for (int j = 1; j < steps; ++j)
            add(float(j) / steps);
        add(1);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](auto &a, auto &b) { return a.first < b.first; });
    std::vector<RoutePick> out;
    for (auto &v : ranked)
        out.push_back(v.second);
    return out;
}

struct Object {
    Point origin;
    std::vector<Point> route;
};
using Objects = std::map<std::string, Object>;

// LVLB chunk +20 is the first INFO row, not an offset into STRG.
// Non-enemy objects can share the file and string order is unrelated.
inline Objects objects(const Bytes &b, bool graves, std::map<std::string, Evidence> *issues = nullptr,
                       std::string_view only = {}) {
    if (b.size() < 32 || std::memcmp(b.data(), "LVLB", 4))
        return {};
    struct Block {
        size_t data, count, first, stride, end;
    };
    std::map<std::string, Block> blocks;
    for (size_t off = 32; off < b.size();) {
        if (b.size() - off < 32)
            return {};
        const size_t len = word(b, off + 4), n = word(b, off + 12), stride = word(b, off + 16);
        if (len < 32 || len > b.size() - off || (stride && n > (len - 32) / stride))
            return {};
        if (!blocks
                 .emplace(std::string(reinterpret_cast<const char *>(b.data() + off), 4),
                          Block{off + 32, n, word(b, off + 20), stride, off + len})
                 .second)
            return {};
        off += len;
    }
    const auto info = blocks["INFO"], xf = blocks["XFRM"], paths = blocks["ENRP"];
    if (info.stride != 16 || xf.stride != 64 || !blocks.contains("STRG"))
        return {};
    const auto strings = blocks.at("STRG");
    std::set<std::string> names;
    Objects out;
    std::vector<bool> used(info.count);
    for (const auto &[tag, block] : blocks) {
        if (tag == "XFRM" || tag == "STRG" || tag == "INFO")
            continue;
        if (block.first > info.count || block.count > info.count - block.first)
            return {};
        for (size_t j = 0; j < block.count; ++j) {
            const size_t row = block.first + j;
            if (used[row])
                return {};
            used[row] = true;
            const size_t key = strings.data + word(b, info.data + 16 * row);
            if (key <= strings.data || key >= strings.end || b[key - 1] || !b[key])
                continue;
            auto start = reinterpret_cast<const char *>(b.data() + key);
            auto end = static_cast<const char *>(std::memchr(start, 0, strings.end - key));
            if (!end || end == start)
                continue;
            std::string name(start, end);
            if (!names.insert(name).second) {
                out.erase(name);
                if (issues)
                    (*issues)[name] = Evidence::Ambiguous;
                continue;
            }
            if (issues)
                (*issues)[name] = Evidence::Invalid;
            if (!only.empty() ? tag != only : graves ? tag != "GRAV" : (tag != "ENEM" && tag != "RENM"))
                continue;
            const size_t transform = word(b, info.data + 16 * row + 8);
            if (transform >= xf.count)
                continue;
            Object obj{};
            std::memcpy(&obj.origin, b.data() + xf.data + 64 * transform, sizeof(Point));
            if (!valid(obj.origin))
                continue;
            if (tag == "RENM") {
                if (block.stride != 24 || paths.stride != 48)
                    continue;
                const auto lo = word(b, block.data + j * 24), hi = word(b, block.data + j * 24 + 4);
                if (lo >= hi || hi > paths.count || hi - lo < 2)
                    continue;
                for (size_t i = lo; i < hi; ++i) {
                    Point p{};
                    std::memcpy(&p, b.data() + paths.data + 48 * i, sizeof p);
                    if (!valid(p))
                        break;
                    obj.route.push_back(p);
                }
                if (obj.route.size() != hi - lo ||
                    std::memcmp(&obj.origin, &obj.route.front(), sizeof(Point)))
                    continue;
            }
            if (issues)
                issues->erase(name);
            out.emplace(std::move(name), std::move(obj));
        }
    }
    if (std::find(used.begin(), used.end(), false) != used.end())
        return {};
    return out;
}

// Task slots and nested ConditionList slots are separate domains. Keep gaps
// and the original branch number without inferring AND/OR from slot order.
template<class Field, class Emit>
inline void visit_affinity_slots(Field field, Emit emit) {
    for (uint32_t slot = 1; slot <= 4; ++slot) {
        const auto get = [&](const char *key) { return field((key + std::to_string(slot)).c_str()); };
        const auto type = get("TaskType"), id = get("TaskID");
        if (type || id || get("TaskCondition") || get("TaskLog"))
            emit(slot, type, id, get("Branch"), get("TaskCondition"), get("TaskLog"));
    }
}

inline AffinityIndex load_affinity(const Table &blades, const Table &configs, const Bytes &common, const Bytes &gmk,
                                   const Bytes &ms_cn, const Bytes &ms_en) {
    Table sets, goals, quests, tasks, battles, cn, en;
    if (!sets.load(common, "FLD_AchievementSet") || !goals.load(common, "FLD_AchievementList") ||
        !quests.load(common, "FLD_QuestListAchievement") || !tasks.load(common, "FLD_QuestTaskAchievement") ||
        !battles.load(common, "FLD_QuestBattle")) return {};
    Table groups;
    groups.load(common, "FLD_EnemyGroup");
    cn.load(ms_cn, "fld_quest_achievement");
    en.load(ms_en, "fld_quest_achievement");
    const auto num = [](const Table &t, uint32_t id, const char *col) {
        return id && id >= t.first ? t.number(id - t.first, col) : 0u;
    };
    const auto message = [](const Table &t, uint32_t id) {
        return id && id >= t.first ? clean_msg_line(t.text(id - t.first, "name")) : std::string{};
    };
    constexpr const char *roles[] = {"KeyAchievement", "ArtsAchievement1", "ArtsAchievement2",
        "ArtsAchievement3", "SkillAchievement1", "SkillAchievement2", "SkillAchievement3"};
    Table arts, skills, arts_cn, arts_en, skills_cn, skills_en;
    arts.load(common, "BTL_Arts_Bl");
    skills.load(common, "BTL_Skill_Bl");
    arts_cn.load(ms_cn, "btl_arts_bl_ms");
    arts_en.load(ms_en, "btl_arts_bl_ms");
    skills_cn.load(ms_cn, "btl_skill_bl_name");
    skills_en.load(ms_en, "btl_skill_bl_name");
    Table affinity_levels, parties;
    affinity_levels.load(common, "FLD_ConditionAchievement");
    parties.load(common, "FLD_ConditionPT");
    Table conditions, objectives, scenarios, quest_flags, blade_quests, flags, talks, ideas, stats, collect, use;
    conditions.load(common, "FLD_ConditionList");
    objectives.load(common, "FLD_QuestCondition");
    scenarios.load(common, "FLD_ConditionScenario");
    quest_flags.load(common, "FLD_ConditionQuest");
    blade_quests.load(common, "FLD_QuestListBlade");
    flags.load(common, "FLD_ConditionFlag");
    talks.load(gmk, "FLD_KizunaTalk");
    ideas.load(common, "FLD_ConditionIdea");
    stats.load(common, "FLD_Achievement");
    collect.load(common, "FLD_QuestCollect");
    use.load(common, "FLD_QuestUse");
    const auto expand = [&](AffinityNode &node, uint32_t list, bool objective) {
        if (!list) return;
        const auto start = node.gates.size();
        for (int j = 1; j <= 8; ++j) {
            const auto suffix = std::to_string(j);
            const auto type = num(conditions, list, ("ConditionType" + suffix).c_str());
            const auto ref = num(conditions, list, ("Condition" + suffix).c_str());
            if (!type && !ref) continue;
            AffinityGate g{type, ref};
            g.objective = objective;
            if (type == 1) {
                g.exclude_min = num(scenarios, ref, "NotScenarioMin");
                g.exclude_max = num(scenarios, ref, "NotScenarioMax");
                if ((g.exclude_min || g.exclude_max) && (!g.exclude_min || g.exclude_max < g.exclude_min)) {
                    node.gates.push_back(g);
                    continue;
                }
                g.minimum = num(scenarios, ref, "ScenarioMin");
                g.maximum = num(scenarios, ref, "ScenarioMax");
            } else if (type == 2) {
                const auto q = num(quest_flags, ref, "QuestFlag1");
                if (q) {
                    g.quest_id = q;
                    g.kind = q >= blade_quests.first && q - blade_quests.first < blade_quests.count
                        ? Requirement::BladeQuest : Requirement::Quest;
                }
            } else if (type == 9) {
                g.set_id = num(affinity_levels, ref, "AchievementSetID");
                g.minimum = num(affinity_levels, ref, "Value");
                if (g.set_id && g.minimum && g.minimum <= 5) g.kind = Requirement::Chart;
            } else if (type == 6 && num(parties, ref, "PCID1")) {
                g.kind = Requirement::Party;
            } else if (type == 4) {
                const auto bits = num(flags, ref, "FlagType"), id = num(flags, ref, "FlagID");
                const auto lo = num(flags, ref, "FlagMin"), hi = num(flags, ref, "FlagMax");
                // Verified 3.0.1 flag families. A flag threshold is not necessarily a player count.
                if (bits == 2 && lo == 2 && hi == 2 && num(talks, id, "EventID")) {
                    g.kind = Requirement::Talk;
                    g.talk = id;
                }
                else if (bits == 4 && id == 2 && lo && hi == 5) {
                    g.kind = Requirement::MercRank;
                    g.minimum = lo;
                } else if (bits == 4 && (id == 636 || id == 637 || id == 638 || id == 639 ||
                                         id == 640 || id == 642) && lo && hi == 5) {
                    g.kind = Requirement::Development;
                    g.minimum = lo;
                } else if (bits == 4 && lo == 4 && hi == 4 &&
                           ((id >= 223 && id <= 226) || (id >= 237 && id <= 243))) {
                    g.kind = Requirement::MercMission;
                } else if (objective && bits == 8) {
                    if (node.blade >= 1127 && node.blade <= 1132 && id == 4278 + (node.blade - 1127))
                        g.kind = Requirement::Craft;
                    else if (id == 2164) { g.kind = Requirement::Unique; g.minimum = lo; }
                    else if (id >= 2248 && id <= 2251) g.kind = Requirement::Delivery;
                    else if (id == 2139) g.kind = Requirement::Dig;
                    else if (id == 2134) g.kind = Requirement::Deeds;
                } else if (objective && bits == 1 && id == 50172) g.kind = Requirement::Visit;
            } else if (type == 7 && num(ideas, ref, "TrustPoint")) {
                g.kind = Requirement::Trust;
                g.minimum = num(ideas, ref, "TrustPoint");
            }
            node.gates.push_back(g);
        }
        if (start == node.gates.size() || num(conditions, list, "Premise"))
            node.gates.push_back({0, list});
        if (objective) {
            const auto &first = node.gates[start];
            if (std::all_of(node.gates.begin() + start, node.gates.end(), [&](const auto &g) {
                    return g.kind == first.kind && g.minimum == first.minimum;
                })) {
                node.kind = first.kind;
                if (first.kind != Requirement::Chart && !first.story()) node.required = first.minimum;
            }
        }
    };
    AffinityIndex out;
    for (const auto [gallery, playable] : {std::pair{1042u, 1049u}, std::pair{1022u, 1050u}}) {
        const auto name = num(blades, gallery, "Name");
        if (name && name == num(blades, playable, "Name") &&
            blades.text(gallery - blades.first, "Model") == blades.text(playable - blades.first, "Model") &&
            num(blades, playable, "KeyAchievement"))
            out.alternate_chart.emplace(gallery, playable);
    }
    for (uint32_t i = 0; i < blades.count; ++i) {
        for (uint32_t role = 0; role < std::size(roles); ++role) {
            const auto set = blades.number(i, roles[role]);
            if (!set) continue;
            Text ability;
    uint32_t set_id{}, quest{};
            if (role) {
                const bool special = role <= 3;
                const auto column = (special ? "BArts" : "BSkill") + std::to_string(special ? role : role - 3);
                const auto name = num(special ? arts : skills, blades.number(i, column.c_str()), "Name");
                ability = {message(special ? arts_cn : skills_cn, name), message(special ? arts_en : skills_en, name)};
            }
            for (uint32_t level = 1; level <= 5; ++level) {
                const auto goal = num(sets, set, ("AchievementID" + std::to_string(level)).c_str());
                const auto quest = num(goals, goal, "Task");
                const auto next = num(quests, quest, "NextQuestA");
                if (!goal) continue;
                AffinityNode base{};
                base.blade = blades.first + i;
                base.role = role;
                base.level = level;
                base.goal = goal;
                base.set_id = set;
                base.quest = quest;
                if (!quest && goal >= goals.first && goal - goals.first < goals.count)
                    base.kind = Requirement::NoTask;
                base.ability = ability;
                const auto purpose = num(quests, next, "PurposeID");
                if (!quest || num(quests, next, "PRTQuestID") != quest ||
                    !purpose || purpose < tasks.first || purpose - tasks.first >= tasks.count) {
                    out.add(base);
                    continue;
                }
                ++out.closed;
                base.purpose = purpose;
                expand(base, num(tasks, purpose, "PreCondition"), false);
                const auto before = out.rows.size();
                visit_affinity_slots([&](const char *key) { return num(tasks, purpose, key); },
                    [&](uint32_t slot, uint32_t type, uint32_t id, uint32_t branch, uint32_t condition, uint32_t log) {
                    auto row = base;
                    row.slot = slot;
                    row.task_type = type;
                    row.task_id = id;
                    row.branch = branch;
                    row.condition = condition;
                    expand(row, row.condition, false);
                    row.description = {message(cn, log), message(en, log)};
                    switch (type) {
                    case 1:
                        row.kind = Requirement::Battle;
                        row.battle = id;
                        row.required = num(battles, id, "Count");
                        row.count_flag = num(battles, id, "CountFlag");
                        if (num(battles, id, "TargetOff") || num(battles, id, "EnemySpeciesID") ||
                            num(battles, id, "EnemyRaceID")) break;
                        row.enemy_group = num(battles, id, "EnemyGroupID");
                        if (!row.enemy_group && num(battles, id, "Refer") == 1)
                            row.config = num(battles, id, "EnemyID");
                        else if (row.enemy_group && num(battles, id, "Refer") == 2 && !num(battles, id, "EnemyID")) {
                            bool normal = true, unique = true;
                            for (int k = 1; k <= 12; ++k) {
                                const auto config = num(groups, row.enemy_group, ("EnemyID" + std::to_string(k)).c_str());
                                if (!config) continue;
                                if (config < configs.first || config - configs.first >= configs.count) {
                                    normal = unique = false;
                                    continue;
                                }
                                if (num(configs, config, "Flag") & 1u) normal = false;
                                else unique = false;
                                auto &v = row.alternatives;
                                if (std::find(v.begin(), v.end(), config) == v.end()) v.push_back(config);
                            }
                            row.group_normal = normal && !row.alternatives.empty();
                            row.group_unique = unique && !row.alternatives.empty();
                        }
                        break;
                    case 3:
                        row.kind = Requirement::Collect;
                        row.required = num(collect, id, "Count");
                        row.material = num(collect, id, "ItemID");
                        break;
                    case 4:
                        row.kind = Requirement::Use;
                        row.required = num(use, id, "ItemNumber");
                        row.pouch_item = num(use, id, "ItemID");
                        break;
                    case 5: row.kind = Requirement::Reach; break;
                    case 10: expand(row, num(objectives, id, "ConditionID"), true); break;
                    case 11: row.kind = Requirement::FieldSkill; break;
                    case 12:
                        row.kind = Requirement::Stat;
                        row.stat = num(stats, id, "StatsID");
                        row.required = num(stats, id, "Count");
                        break;
                    }
                    out.add(std::move(row));
                });
                if (out.rows.size() == before) out.add(std::move(base));
            }
        }
    }
    for (const auto &node : out.rows) {
        for (const auto &gate : node.gates) {
            if (gate.kind != Requirement::Chart || out.prerequisite(node, gate)) continue;
            for (uint32_t skill = 1; skill <= 3; ++skill) {
                // The spelling is the retail column name.
                const auto column = "FskillAchivement" + std::to_string(skill);
                if (num(blades, node.blade, column.c_str()) != gate.set_id) continue;
                const auto field = "AchievementID" + std::to_string(gate.minimum);
                const auto goal = num(sets, gate.set_id, field.c_str());
                if (!goal) continue;
                AffinityNode required{};
                required.blade = node.blade;
                required.role = 6 + skill;
                required.level = gate.minimum;
                required.set_id = gate.set_id;
                required.goal = goal;
                required.quest = num(goals, goal, "Task");
                out.field_requirements.push_back(std::move(required));
                break;
            }
        }
    }
    return out;
}

// FormationId is one-based in the map's bound FRPC collection. Its duplicated
// position and object hash must agree with the INFO -> XFRM record.
inline std::map<uint32_t, Point> formation_points(const Bytes &b) {
    if (b.size() < 32 || std::memcmp(b.data(), "LVLB", 4)) return {};
    struct Block { size_t data{}, count{}, stride{}, first{}; };
    std::map<std::string, Block> blocks;
    for (size_t i = 32; i < b.size();) {
        if (b.size() - i < 32) return {};
        const size_t len = word(b, i + 4), n = word(b, i + 12), stride = word(b, i + 16);
        if (len < 32 || len > b.size() - i || (stride && n > (len - 32) / stride)) return {};
        if (!blocks.emplace(std::string(reinterpret_cast<const char*>(b.data()+i),4),
                            Block{i+32,n,stride,word(b,i+20)}).second) return {};
        i += len;
    }
    auto f = blocks["FRPC"], info = blocks["INFO"], xf = blocks["XFRM"];
    if (f.stride < 28 || info.stride != 16 || xf.stride != 64 ||
        f.first > info.count || f.count > info.count - f.first) return {};
    std::map<uint32_t, Point> out;
    for (size_t i = 0; i < f.count; ++i) {
        const auto xi = word(b, info.data + (f.first+i)*16 + 8);
        if (xi >= xf.count) continue;
        const auto at = f.data + i*f.stride, ref = xf.data + xi*64;
        if (word(b,at+24) != word(b,ref+48) || std::memcmp(b.data()+at,b.data()+ref,sizeof(Point))) continue;
        Point p{};
        std::memcpy(&p,b.data()+at,sizeof p);
        if (valid(p)) out.emplace(uint32_t(i+1),p);
    }
    return out;
}

} // namespace xc2::guide::world
#include "xc2_codex_talks.h"
#include "xc2_codex_materials.h"
#include "xc2_codex_shops.h"
#include "xc2_codex_quests.h"
namespace xc2::guide::world {
inline std::string enhance_text(std::string text, float p1, float p2) {
    for (const auto &[key, param] : {std::pair{"Param1", p1}, std::pair{"Param2", p2}}) {
        const auto token = std::string("[ML:Enhance kind=") + key + " ]";
        const auto value = format_shop_float(param);
        for (auto pos = text.find(token); pos != std::string::npos; pos = text.find(token))
            text.replace(pos, token.size(), value);
    }
    return clean_msg_line(std::move(text));
}

inline Index load_index() {
    Index index;
    Bytes common, gmk, ms_cn, ms_gb, blob;
    Table configs, params, param_tbl, param_rev, rsc_en, rsc_genus, maps, graves;
    Table drop_item, drop_quest;
    Table cn, en, areas_cn, areas_en, lm_cn, lm_en, cat_cn, cat_en, gen_cn, gen_en;
    if (!nav::read_archive_file("/bdat/common.bdat", common) ||
        !nav::read_archive_file("/bdat/common_gmk.bdat", gmk) || !configs.load(common, "CHR_EnArrange") ||
        !maps.load(common, "FLD_maplist") || !graves.load(gmk, "FLD_GravePopList") ||
        !nav::read_archive_file("/bdat/cn/common_ms.bdat", ms_cn) || !cn.load(ms_cn, "fld_enemyname") ||
        !areas_cn.load(ms_cn, "fld_mapinfo") ||
        !nav::read_archive_file("/bdat/gb/common_ms.bdat", ms_gb) || !en.load(ms_gb, "fld_enemyname") ||
        !areas_en.load(ms_gb, "fld_mapinfo"))
        return {};

    params.load(common, "CHR_EnParam");
    param_tbl.load(common, "CHR_EnParamTable");
    param_rev.load(common, "CHR_EnParam_Rev");
    rsc_en.load(common, "RSC_En");
    rsc_genus.load(common, "RSC_EnGenus");
    drop_item.load(common, "BTL_EnDropItem");
    drop_quest.load(common, "BTL_EnDropQuest");

    lm_cn.load(ms_cn, "fld_landmark");
    lm_en.load(ms_gb, "fld_landmark");
    cat_cn.load(ms_cn, "menu_enemy_category");
    cat_en.load(ms_gb, "menu_enemy_category");
    gen_cn.load(ms_cn, "btl_engenus_ms");
    gen_en.load(ms_gb, "btl_engenus_ms");

    for (uint32_t i = 0; i < 9; ++i) {
        if (i < cat_cn.count)
            index.categories[i].cn = plain(cat_cn.text(i, "name"));
        if (i < cat_en.count)
            index.categories[i].en = plain(cat_en.text(i, "name"));
    }

    // The original seven drop tables plus the separate Torna key item range.
    struct ItemLookup {
        Table data, msg_cn, msg_gb;
        ItemKind kind{};
    };
    std::array<ItemLookup, 8> item_tables{};
    auto init_item = [&](size_t idx, const char *dt, const char *mt, ItemKind kind) {
        item_tables[idx].kind = kind;
        item_tables[idx].data.load(common, dt);
        item_tables[idx].msg_cn.load(ms_cn, mt);
        item_tables[idx].msg_gb.load(ms_gb, mt);
    };
    init_item(0, "ITM_PcEquip",        "itm_pcequip",      ItemKind::Accessory);
    init_item(1, "ITM_PcWpnChip",      "itm_pcwpnchip_ms", ItemKind::Chip);
    init_item(2, "ITM_Orb",            "itm_orb",          ItemKind::AuxCore);
    init_item(3, "ITM_OrbEquip",       "itm_orb",          ItemKind::AuxCore);
    init_item(4, "ITM_CrystalList",    "itm_crystal",      ItemKind::Crystal);
    init_item(5, "ITM_CollectionList", "itm_collection",   ItemKind::Collectible);
    init_item(6, "ITM_PreciousList",   "itm_precious",     ItemKind::KeyItem);

    init_item(7, "ITM_PreciousListIra", "itm_precious", ItemKind::KeyItem);
    auto resolve_item = [&](uint32_t iid, ItemKind &out_kind, Text &out_name) -> bool {
        if (!iid)
            return false;
        for (const auto &it : item_tables) {
            if (!it.data.count || iid < it.data.first || iid - it.data.first >= it.data.count)
                continue;
            const auto msg = it.data.number(iid - it.data.first, "Name");
            if (!msg)
                return false;
            out_kind = it.kind;
            out_name.cn = (msg >= it.msg_cn.first && msg - it.msg_cn.first < it.msg_cn.count)
                              ? plain(it.msg_cn.text(msg - it.msg_cn.first, "name"))
                              : std::string{};
            out_name.en = (msg >= it.msg_gb.first && msg - it.msg_gb.first < it.msg_gb.count)
                              ? plain(it.msg_gb.text(msg - it.msg_gb.first, "name"))
                              : std::string{};
            if (out_name.cn.empty())
                out_name.cn = out_name.en;
            if (out_name.en.empty())
                out_name.en = out_name.cn;
            return !out_name.cn.empty();
        }
        return false;
    };

    auto populate_meta = [&](Entry &e, uint32_t row) {
        e.level = configs.number(row, "Lv");
        e.book = configs.number(row, "BookID");
        e.stats.lvMin = static_cast<uint8_t>(configs.number(row, "LvMin"));
        e.stats.lvMax = static_cast<uint8_t>(configs.number(row, "LvMax"));
        e.stats.lvRand = static_cast<uint8_t>(configs.number(row, "LvRand"));
        e.stats.expRev = static_cast<uint16_t>(configs.number(row, "ExpRev"));
        e.stats.goldRev = static_cast<uint16_t>(configs.number(row, "GoldRev"));
        e.stats.wpRev = static_cast<uint16_t>(configs.number(row, "WPRev"));
        e.stats.spRev = static_cast<uint16_t>(configs.number(row, "SPRev"));

        const auto pid = configs.number(row, "ParamID");
        if (params.count && pid >= params.first && pid - params.first < params.count) {
            const auto prow = pid - params.first;
            e.stats.element = static_cast<uint8_t>(params.number(prow, "Atr"));
            e.stats.critRate = static_cast<uint16_t>(params.number(prow, "CriticalRate"));
            e.stats.guardRate = static_cast<uint16_t>(params.number(prow, "GuardRate"));
            e.stats.rstPhys = signed_i8(params.number(prow, "RstPower"));
            e.stats.rstEther = signed_i8(params.number(prow, "RstEther"));
            e.stats.rstCombo = static_cast<uint16_t>(params.number(prow, "RstFiCombo"));
            e.stats.ivdCombo = static_cast<uint16_t>(params.number(prow, "IvdFiCombo"));

            // Base stats from CHR_EnParamTable[Lv] * CHR_EnParam.*Rev * CHR_EnParam_Rev[ParamRev].*Rev
            if (param_tbl.count && e.level >= param_tbl.first && e.level - param_tbl.first < param_tbl.count) {
                const auto lrow = e.level - param_tbl.first;
                const auto prev_id = configs.number(row, "ParamRev");
                const bool has_rev =
                    param_rev.count && prev_id >= param_rev.first && prev_id - param_rev.first < param_rev.count;
                const auto rev_row = has_rev ? (prev_id - param_rev.first) : 0u;
                auto rev = [&](const char *col) -> uint32_t {
                    return has_rev ? param_rev.number(rev_row, col) : 1000u;
                };
                e.stats.hp = scale_stat(param_tbl.number(lrow, "HpMaxBase"),
                                        params.number(prow, "HpMaxRev"), rev("HpMaxRev"));
                e.stats.strength = scale_stat(param_tbl.number(lrow, "StrengthBase"),
                                              params.number(prow, "StrengthRev"), rev("StrengthRev"));
                e.stats.ether = scale_stat(param_tbl.number(lrow, "PowEtherBase"),
                                           params.number(prow, "PowEtherRev"), rev("PowEtherRev"));
                e.stats.dex = scale_stat(param_tbl.number(lrow, "DexBase"),
                                         params.number(prow, "DexRev"), rev("DexRev"));
                e.stats.agility = scale_stat(param_tbl.number(lrow, "AgilityBase"),
                                             params.number(prow, "AgilityRev"), rev("AgilityRev"));
                e.stats.luck = scale_stat(param_tbl.number(lrow, "LuckBase"),
                                          params.number(prow, "LuckRev"), rev("LuckRev"));
            }

            const auto rid = params.number(prow, "ResourceID");
            if (rsc_en.count && rid >= rsc_en.first && rid - rsc_en.first < rsc_en.count) {
                const auto rrow = rid - rsc_en.first;
                e.model = rsc_en.text(rrow, "Model");
                e.motion = rsc_en.text(rrow, "Motion");
                e.headBone = rsc_en.text(rrow, "SearchBaseBone");
                e.centerBone = rsc_en.text(rrow, "CenterBone");
                const auto tf = rsc_en.number(rrow, "TypeFamily");
                if (tf < 9) {
                    e.stats.category = static_cast<uint8_t>(tf);
                    e.stats.categoryName = index.categories[tf];
                }
                const auto tg = rsc_en.number(rrow, "TypeGenus");
                e.stats.genus = static_cast<uint16_t>(tg);
                if (rsc_genus.count && tg >= rsc_genus.first && tg - rsc_genus.first < rsc_genus.count) {
                    const auto gn = rsc_genus.number(tg - rsc_genus.first, "NAME");
                    if (gn >= gen_cn.first && gn - gen_cn.first < gen_cn.count)
                        e.stats.genusName.cn = plain(gen_cn.text(gn - gen_cn.first, "name"));
                    if (gn >= gen_en.first && gn - gen_en.first < gen_en.count)
                        e.stats.genusName.en = plain(gen_en.text(gn - gen_en.first, "name"));
                }
            }
        }

        // Audited drop tables (DropTableID, DropTableID3 -> BTL_EnDropItem; DropTableID2 -> BTL_EnDropQuest).
        auto add_drop_item_table = [&](uint32_t tid, bool bonus) {
            if (!drop_item.count || !tid || tid < drop_item.first || tid - drop_item.first >= drop_item.count)
                return;
            const auto drow = tid - drop_item.first;
            static constexpr const char *kItemCols[8] = {"ItemID1", "ItemID2", "ItemID3", "ItemID4",
                                                         "ItemID5", "ItemID6", "ItemID7", "ItemID8"};
            static constexpr const char *kProbCols[8] = {"DropProb1", "DropProb2", "DropProb3", "DropProb4",
                                                         "DropProb5", "DropProb6", "DropProb7", "DropProb8"};
            static constexpr const char *kFirstCols[8] = {"FirstNamed1", "FirstNamed2", "FirstNamed3", "FirstNamed4",
                                                          "FirstNamed5", "FirstNamed6", "FirstNamed7", "FirstNamed8"};
            for (int k = 0; k < 8; ++k) {
                const auto iid = drop_item.number(drow, kItemCols[k]);
                if (!iid)
                    continue;
                Drop d{};
                d.itemId = iid;
                d.prob = static_cast<uint16_t>(drop_item.number(drow, kProbCols[k]));
                d.firstNamed = drop_item.number(drow, kFirstCols[k]) != 0;
                d.isBonus = bonus;
                if (resolve_item(iid, d.kind, d.name))
                    e.drops.push_back(std::move(d));
            }
        };
        add_drop_item_table(configs.number(row, "DropTableID"), false);
        add_drop_item_table(configs.number(row, "DropTableID3"), true);
        const auto dt2 = configs.number(row, "DropTableID2");
        if (drop_quest.count && dt2 >= drop_quest.first && dt2 - drop_quest.first < drop_quest.count) {
            const auto drow = dt2 - drop_quest.first;
            static constexpr const char *kQItemCols[4] = {"ItemID1", "ItemID2", "ItemID3", "ItemID4"};
            static constexpr const char *kQProbCols[4] = {"DropProb1", "DropProb2", "DropProb3", "DropProb4"};
            for (int k = 0; k < 4; ++k) {
                const auto iid = drop_quest.number(drow, kQItemCols[k]);
                if (!iid)
                    continue;
                Drop d{};
                d.itemId = iid;
                d.prob = static_cast<uint16_t>(drop_quest.number(drow, kQProbCols[k]));
                d.isQuest = true;
                if (resolve_item(iid, d.kind, d.name))
                    e.drops.push_back(std::move(d));
            }
        }
    };

    Table chr_bl;
    if (chr_bl.load(common, "CHR_Bl"))
        index.affinity = load_affinity(chr_bl, configs, common, gmk, ms_cn, ms_gb);
    auto &env = index.environment;
    Table times, weather, conditions, scenarios, quests, party, environment;
    Table cond_items, cond_gmk, cond_fs, map_gmk, fs_setting, fs_list;
    Table q_norm, q_norm_ira, q_mini, q_mini_ira, q_blade, q_main, q_main_ira;
    Table gmk_cn, gmk_en, fsk_cn, fsk_en;
    Table qn_cn, qn_en, qm_cn, qm_en, qb_cn, qb_en, qs_cn, qs_en;
    times.load(common, "FLD_TimeInfo");
    weather.load(common, "FLD_WeatherInfo");
    conditions.load(common, "FLD_ConditionList");
    scenarios.load(common, "FLD_ConditionScenario");
    quests.load(common, "FLD_ConditionQuest");
    party.load(common, "FLD_ConditionPT");
    environment.load(common, "FLD_ConditionEnv");
    cond_items.load(common, "FLD_ConditionItem");
    cond_gmk.load(common, "FLD_ConditionMapGimmick");
    cond_fs.load(common, "FLD_ConditionFieldSkiiLevel");
    map_gmk.load(gmk, "FLD_MapGimmick");
    fs_setting.load(common, "FLD_FieldSkillSetting");
    fs_list.load(common, "FLD_FieldSkillList");
    q_norm.load(common, "FLD_QuestListNormal");
    q_norm_ira.load(common, "FLD_QuestListNormalIra");
    q_mini.load(common, "FLD_QuestListMini");
    q_mini_ira.load(common, "FLD_QuestListMiniIra");
    q_blade.load(common, "FLD_QuestListBlade");
    q_main.load(common, "FLD_QuestList");
    q_main_ira.load(common, "FLD_QuestListIra");
    gmk_cn.load(ms_cn, "fld_gmkname");
    gmk_en.load(ms_gb, "fld_gmkname");
    fsk_cn.load(ms_cn, "fld_fieldskilltxt");
    fsk_en.load(ms_gb, "fld_fieldskilltxt");
    qn_cn.load(ms_cn, "fld_quest_normal");
    qn_en.load(ms_gb, "fld_quest_normal");
    qm_cn.load(ms_cn, "fld_quest_mini");
    qm_en.load(ms_gb, "fld_quest_mini");
    qb_cn.load(ms_cn, "fld_quest_blade");
    qb_en.load(ms_gb, "fld_quest_blade");
    qs_cn.load(ms_cn, "fld_quest_main");
    qs_en.load(ms_gb, "fld_quest_main");
    auto value = [](const Table &table, uint32_t id, const char *key) {
        return id && id >= table.first && id - table.first < table.count ? table.number(id - table.first, key) : 0u;
    };
    auto msg_pair = [](const Table &tcn, const Table &ten, uint32_t msg) {
        auto get = [&](const Table &t) {
            return msg && msg >= t.first && msg - t.first < t.count ? clean_msg_line(t.text(msg - t.first, "name")) : std::string{};
        };
        Text out{get(tcn), get(ten)};
        if (out.cn.empty()) out.cn = out.en;
        if (out.en.empty()) out.en = out.cn;
        return out;
    };
    for (uint32_t i = 0; i < fs_list.count; ++i)
        index.field_names.emplace(fs_list.first + i, msg_pair(fsk_cn, fsk_en, fs_list.number(i, "Name")));
    for (uint32_t i = 0; i < fs_setting.count; ++i) {
        FieldCheck check{fs_setting.first + i};
        check.needs[0] = {fs_setting.number(i, "FieldSkillID1"), fs_setting.number(i, "FieldSkillLevel1")};
        check.needs[1] = {fs_setting.number(i, "FieldSkillID2"), fs_setting.number(i, "FieldSkillLevel2")};
        if (check.needs[0].skill || check.needs[1].skill) index.field_checks.push_back(check);
    }
    for (uint32_t i = 0; i < cond_fs.count; ++i) {
        const auto skill = cond_fs.number(i, "FieldSkillID"), level = cond_fs.number(i, "Level");
        if (skill && level) index.field_individual.push_back({skill, level});
    }
    auto label = [&](uint32_t msg) { return msg_pair(areas_cn, areas_en, msg); };
    auto lookup_quest = [&](uint32_t qid, bool torna) -> Text {
        if (!qid) return {};
        auto from = [&](const Table &qt, const Table &tcn, const Table &ten) -> Text {
            if (!qt.count || qid < qt.first || qid - qt.first >= qt.count) return {};
            auto title = value(qt, qid, "QuestTitle");
            if (!title) {
                const auto prt = value(qt, qid, "PRTQuestID");
                if (prt) title = value(qt, prt, "QuestTitle");
            }
            return msg_pair(tcn, ten, title);
        };
        if (torna) {
            if (auto t = from(q_norm_ira, qn_cn, qn_en); !t.cn.empty()) return t;
            if (auto t = from(q_mini_ira, qm_cn, qm_en); !t.cn.empty()) return t;
            return from(q_main_ira, qs_cn, qs_en);
        }
        if (auto t = from(q_norm, qn_cn, qn_en); !t.cn.empty()) return t;
        if (auto t = from(q_mini, qm_cn, qm_en); !t.cn.empty()) return t;
        if (auto t = from(q_blade, qb_cn, qb_en); !t.cn.empty()) return t;
        return from(q_main, qs_cn, qs_en);
    };
    auto push_unique_text = [](std::vector<Text> &dst, Text t) {
        if (t.cn.empty() && t.en.empty()) return;
        for (const auto &v : dst)
            if (v.cn == t.cn && v.en == t.en) return;
        dst.push_back(std::move(t));
    };
    for (uint32_t i = 0; i < env.times.size(); ++i) env.times[i] = label(value(times, i, "msg"));
    auto read_condition = [&](uint32_t list) {
        if (!list || env.conditions.contains(list)) return;
        auto &g = env.conditions[list];
        g.any_of = value(conditions, list, "Premise") != 0;
        unsigned used = 0;
        for (int k = 1; k <= 8; ++k) {
            const auto slot = std::to_string(k);
            const auto type = value(conditions, list, ("ConditionType" + slot).c_str());
            const auto ref = value(conditions, list, ("Condition" + slot).c_str());
            if (!type && !ref) continue;
            ++used;
            if (type == 1 && value(scenarios, ref, "ScenarioMin")) {
                g.story = true;
                g.exclusion |= value(scenarios, ref, "NotScenarioMin") || value(scenarios, ref, "NotScenarioMax");
            } else if (type == 2 && ref) {
                g.quest = true;
                g.exclusion |= value(quests, ref, "NotQuestFlag1") || value(quests, ref, "NotQuestFlag2");
                for (const char *col : {"QuestFlag1", "QuestFlag2"}) {
                    const auto qid = value(quests, ref, col);
                    if (!qid) continue;
                    push_unique_text(g.quests_main, lookup_quest(qid, false));
                    push_unique_text(g.quests_torna, lookup_quest(qid, true));
                }
            } else if (type == 3 && ref) {
                const auto tr = value(environment, ref, "TimeRange");
                const auto wt = value(environment, ref, "Weather");
                const auto ch = value(environment, ref, "CloudHeight");
                if (tr) g.env_time |= tr;
                if (wt) g.env_weather |= wt;
                if (ch >= 1 && ch <= 2) g.env_tide = ch;
                if (!tr && !wt && ch >= 1 && ch <= 2) g.tide = ch;
                else if (!tr && !wt && !ch) g.other = true;
            } else if (type == 4 && ref) {
                g.flag = true;
            } else if (type == 5 && ref) {
                const auto iid = value(cond_items, ref, "ItemID");
                const auto num = value(cond_items, ref, "Number");
                ItemKind kind{};
                Text nm;
                if (iid && resolve_item(iid, kind, nm)) g.items.push_back({std::move(nm), num});
                else g.other = true;
            } else if (type == 6 && value(party, ref, "PCID1")) {
                g.party = true;
            } else if (type == 10 && ref) {
                const auto fid = value(cond_fs, ref, "FieldSkillID");
                const auto lv = value(cond_fs, ref, "Level");
                const auto nm = msg_pair(fsk_cn, fsk_en, value(fs_list, fid, "Name"));
                if (!nm.cn.empty() && lv) {
                    const auto suffix = " Lv." + std::to_string(lv);
                    push_unique_text(g.field_skills, {nm.cn + suffix, nm.en + suffix});
                } else g.other = true;
            } else if (type == 12 && ref) {
                const auto mgid = value(cond_gmk, ref, "MapGimmickID");
                const bool cleared = value(cond_gmk, ref, "EndCheck") != 0;
                const auto tgt = msg_pair(gmk_cn, gmk_en, value(map_gmk, mgid, "tgtMSG_ID"));
                const auto fsid = value(map_gmk, mgid, "FSID");
                Text skills;
                if (fsid) {
                    for (const char *sfx : {"1", "2"}) {
                        const auto sid = value(fs_setting, fsid, (std::string("FieldSkillID") + sfx).c_str());
                        const auto slv = value(fs_setting, fsid, (std::string("FieldSkillLevel") + sfx).c_str());
                        const auto sn = msg_pair(fsk_cn, fsk_en, value(fs_list, sid, "Name"));
                        if (!sid || sn.cn.empty()) continue;
                        if (!skills.cn.empty()) { skills.cn += " · "; skills.en += " · "; }
                        skills.cn += sn.cn + (slv ? " Lv." + std::to_string(slv) : "");
                        skills.en += sn.en + (slv ? " Lv." + std::to_string(slv) : "");
                    }
                }
                if (!tgt.cn.empty() || !skills.cn.empty())
                    g.gimmicks.push_back({std::move(tgt), std::move(skills), cleared});
                else g.other = true;
            } else {
                g.other = true;
            }
        }
        // Do not flatten compound conditions into unconditional environment checks.
        if (!used) g.other = true;
        if (!used || g.any_of || (used > 1 && g.tide)) g.tide = 0;
    };
    std::map<uint32_t, Text> map_areas;
    for (uint32_t i = 0; i < maps.count; ++i) {
        auto res = maps.text(i, "resource");
        if (!res.empty() && res == maps.text(i, "select")) {
            const uint32_t mid = maps.first + i;
            index.resources.emplace(mid, res);
            auto &climate = env.climates[mid];
            climate.tidal = maps.number(i, "ebb_pop_rate") != 0;
            constexpr const char *slots[] = {"wa_type", "wb_type", "wc_type", "wd_type"};
            for (unsigned slot = 0; slot < 4; ++slot) {
                const auto id = climate.ids[slot] = maps.number(i, slots[slot]);
                if (id) climate.weather[slot] = label(value(weather, id, "msg"));
            }
            climate.ids[4] = 21; // 3.0.1 getMapWeatherId default slot
            climate.weather[4] = {"晴天", "Clear"};
            const auto area_id = maps.number(i, "nameID");
            if (area_id) {
                Text a{
                    (area_id >= areas_cn.first && area_id - areas_cn.first < areas_cn.count)
                        ? plain(areas_cn.text(area_id - areas_cn.first, "name"))
                        : std::string{},
                    (area_id >= areas_en.first && area_id - areas_en.first < areas_en.count)
                        ? plain(areas_en.text(area_id - areas_en.first, "name"))
                        : std::string{},
                };
                if (!a.cn.empty() && !a.en.empty())
                    map_areas.emplace(mid, std::move(a));
            }
        }
    }

    std::map<uint32_t, std::vector<Entry>> zones;
    std::set<uint32_t> seen, repeated, torna_maps{52u, 53u};
    for (bool torna : {false, true}) {
        Table roster;
        if (!roster.load(common, torna ? "BTL_NamedListIra" : "BTL_NamedList"))
            return {};
        for (uint32_t i = 0; i < roster.count; ++i) {
            Entry e;
            e.isUnique = true;
            e.torna = torna;
            e.config = roster.number(i, "EnemyID");
            const auto row = e.config - configs.first;
            if (row >= configs.count || !(configs.number(row, "Flag") & 1u) || configs.number(row, "BladeID"))
                continue;
            if (!seen.insert(e.config).second) {
                repeated.insert(e.config);
                continue;
            }
            e.map = configs.number(row, "ZoneID");
            if (!index.resources.contains(e.map))
                continue;
            if (torna)
                torna_maps.insert(e.map);
            e.resource = index.resources.at(e.map);
            populate_meta(e, row);
            const auto msg = configs.number(row, "Name"), area = maps.number(e.map - maps.first, "nameID");
            e.name = {plain(cn.text(msg - cn.first, "name")), plain(en.text(msg - en.first, "name"))};
            e.area = {plain(areas_cn.text(area - areas_cn.first, "name")),
                      plain(areas_en.text(area - areas_en.first, "name"))};
            if (!e.name.cn.empty() && !e.name.en.empty())
                zones[e.map].push_back(std::move(e));
        }
    }

    // Ensure every regular named field map is also scanned for Normal Monsters & landmarks.
    for (const auto &[mid, area_name] : map_areas) {
        if (!zones.contains(mid))
            zones[mid];
    }

    Table jumps, sets, mnu_grp, mnu_info, lvl_cn, lvl_en;
    mnu_grp.load(common, "MNU_MapGroup");
    mnu_info.load(common, "MNU_MapInfo");
    lvl_cn.load(ms_cn, "mnu_map_level_name_ms");
    lvl_en.load(ms_gb, "mnu_map_level_name_ms");
    auto resolve_level_msg = [](const Table &mt, uint32_t id) -> std::string {
        if (!id || !mt.count || id < mt.first || id - mt.first >= mt.count) return {};
        return clean_msg_line(mt.text(id - mt.first, "name"));
    };
    auto resolve_subarea_one = [&](uint32_t grp, uint32_t img, const Table &mt,
                                   const std::string &l1, const std::string &l3) -> std::string {
        std::string sub;
        if (grp && mnu_grp.count && grp >= mnu_grp.first && grp - mnu_grp.first < mnu_grp.count) {
            sub = resolve_level_msg(mt, mnu_grp.number(grp - mnu_grp.first, "disp_name"));
        }
        if ((sub.empty() || sub == l1) &&
            img && mnu_info.count && img >= mnu_info.first && img - mnu_info.first < mnu_info.count) {
            sub = resolve_level_msg(mt, mnu_info.number(img - mnu_info.first, "disp_name"));
        }
        if (sub == l1 || sub == l3) sub.clear();
        return sub;
    };
    std::map<uint32_t, std::string> formations;
    if (jumps.load(common, "SYS_MapJumpList") && sets.load(gmk, "RSC_GmkSetList")) {
        for (uint32_t i = 0; i < sets.count; ++i) {
            const auto id = sets.number(i, "mapId");
            if (index.resources.count(id) && sets.text(i,"landmark") == index.resources.at(id) + "_landmark" &&
                sets.text(i,"formPc") == index.resources.at(id) + "_frm")
                formations[id] = sets.text(i,"formPc");
        }
    }
    for (auto &[id, entries] : zones) {
        const auto &res = index.resources.at(id);
        const Text area_label = map_areas.count(id) ? map_areas.at(id) : Text{};
        Table lm;
        if (lm.load(gmk, res + "_FLD_LandmarkPop") &&
            nav::read_archive_file("/gmk/" + res + "_landmark.lvb", blob)) {
            const auto points = anchors(blob);
            std::map<uint32_t, Point> landings;
            if (formations.count(id) && nav::read_archive_file("/gmk/" + formations.at(id) + ".lvb", blob))
                landings = formation_points(blob);
            for (uint32_t i = 0; i < lm.count; ++i) {
                const auto msg = lm.number(i, "MSGID");
                auto it = points.find(lm.text(i, "name"));
                if (!msg || lm.number(i, "category") > 1 || it == points.end() || !valid(it->second))
                    continue;
                Text label{plain(lm_cn.text(msg - lm_cn.first, "name")),
                           plain(lm_en.text(msg - lm_en.first, "name"))};
                if (label.cn.empty() || label.en.empty()) continue;
                const auto jump = lm.number(i, "MAPJUMPID");
                const auto mgrp = lm.number(i, "menuGroup");
                const auto mimg = lm.number(i, "menuMapImage");
                Text sub{resolve_subarea_one(mgrp, mimg, lvl_cn, area_label.cn, label.cn),
                         resolve_subarea_one(mgrp, mimg, lvl_en, area_label.en, label.en)};
                Landmark item{it->second, std::move(label), std::move(sub), lm.first + i, jump, msg, mgrp, mimg, {}};
                if (jump && jump >= jumps.first && jumps.number(jump - jumps.first,"MapList") == id) {
                    const auto fid = jumps.number(jump - jumps.first,"FormationId");
                    if (landings.count(fid)) item.landing = landings.at(fid);
                }
                index.landmarks[id].push_back(std::move(item));
            }
        }
        Table pop;
        std::map<std::string, Evidence> fieldIssues, graveIssues;
        const bool loaded = pop.load(gmk, res + "_FLD_EnemyPop");
        Objects enemy, tombs;
        if (loaded && nav::read_archive_file("/gmk/" + res + "_enemy.lvb", blob))
            enemy = objects(blob, false, &fieldIssues);
        if (loaded && nav::read_archive_file("/gmk/" + res + "_grave.lvb", blob))
            tombs = objects(blob, true, &graveIssues);

        std::map<uint32_t, std::vector<uint32_t>> rows;
        std::map<uint32_t, std::vector<uint32_t>> normal_rows;
        if (loaded) {
            for (uint32_t i = 0; i < pop.count; ++i) {
                std::set<uint32_t> row_seen;
                for (auto field : {"ene1ID", "ene2ID", "ene3ID", "ene4ID"}) {
                    const auto c = pop.number(i, field);
                    if (!c)
                        continue;
                    if (seen.contains(c)) {
                        rows[c].push_back(i);
                    } else if (row_seen.insert(c).second && c >= configs.first && c - configs.first < configs.count) {
                        normal_rows[c].push_back(i);
                    }
                }
            }
        }

        // 1. Unique Monsters (2A.2C, exact existing verification rules preserved).
        for (auto &e : entries) {
            e.story = true;
            if (repeated.contains(e.config) || rows[e.config].size() > 1) {
                e.fieldEvidence = e.graveEvidence = Evidence::Ambiguous;
            } else if (rows[e.config].size() == 1) {
                const auto i = rows[e.config].front();
                e.pop = pop.first + i;
                e.scenarioMin = pop.number(i, "ScenarioFlagMin");
                e.scenarioMax = pop.number(i, "ScenarioFlagMax");
                e.condition = pop.number(i, "Condition");
                read_condition(e.condition);
                e.quest = pop.number(i, "QuestFlag");
                e.time = pop.number(i, "POP_TIME");
                e.weather = pop.number(i, "popWeather");
                e.story = e.scenarioMin || e.scenarioMax || e.condition || e.quest;
                e.conditional = e.story || e.weather != 255 || e.time != 256;
                const auto key = pop.text(i, "name");
                e.fieldEvidence = fieldIssues[key];
                if (auto it = enemy.find(key); it != enemy.end()) {
                    e.spawn = it->second.origin;
                    e.route = it->second.route;
                    e.patrol = !e.route.empty();
                }
                unsigned matches = 0;
                for (uint32_t j = 0; j < graves.count; ++j) {
                    if (graves.number(j, "en_popID") != e.pop)
                        continue;
                    auto keyName = graves.text(j, "name");
                    auto it = tombs.find(keyName);
                    if (it == tombs.end() && !graveIssues.contains(keyName))
                        continue;
                    if (++matches > 1) {
                        e.graveEvidence = Evidence::Ambiguous;
                        e.grave = 0;
                        e.tomb.reset();
                        break;
                    }
                    if (it == tombs.end()) {
                        e.graveEvidence = graveIssues.at(keyName);
                        continue;
                    }
                    e.grave = graves.first + j;
                    e.tomb = it->second.origin;
                }
                record_links(e);
            }
            index.entries.push_back(std::move(e));
        }

        // 2. Normal Monsters (BookID or explicit affinity target, ZoneID == map, bilingual name, >= 1 verified static LVLB site).
        const auto area_it = map_areas.find(id);
        if (loaded && area_it != map_areas.end()) {
            const bool is_torna = torna_maps.contains(id);
            for (const auto &[cfg_id, pop_indices] : normal_rows) {
                const auto row = cfg_id - configs.first;
                if ((configs.number(row, "Flag") & 1u) || configs.number(row, "BladeID"))
                    continue;
                if ((!configs.number(row, "BookID") && !index.affinity.by_config.contains(cfg_id)) ||
                    configs.number(row, "ZoneID") != id)
                    continue;
                const auto msg = configs.number(row, "Name");
                if (!msg || msg < cn.first || msg - cn.first >= cn.count || msg < en.first ||
                    msg - en.first >= en.count)
                    continue;
                Text ename{plain(cn.text(msg - cn.first, "name")), plain(en.text(msg - en.first, "name"))};
                if (ename.cn.empty() || ename.en.empty())
                    continue;

                Entry e;
                e.isUnique = false;
                e.torna = is_torna;
                e.config = cfg_id;
                e.map = id;
                e.resource = res;
                e.name = std::move(ename);
                e.area = area_it->second;

                bool all_story = true;
                for (uint32_t pi : pop_indices) {
                    const auto key = pop.text(pi, "name");
                    auto oit = enemy.find(key);
                    if (oit == enemy.end())
                        continue;
                    Site s{};
                    s.pop = pop.first + pi;
                    s.scenarioMin = pop.number(pi, "ScenarioFlagMin");
                    s.scenarioMax = pop.number(pi, "ScenarioFlagMax");
                    s.condition = pop.number(pi, "Condition");
                    read_condition(s.condition);
                    s.quest = pop.number(pi, "QuestFlag");
                    s.time = pop.number(pi, "POP_TIME");
                    s.weather = pop.number(pi, "popWeather");
                    s.story = s.scenarioMin || s.scenarioMax || s.condition || s.quest;
                    s.conditional = s.story || s.weather != 255 || s.time != 256;
                    s.spawn = oit->second.origin;
                    s.route = oit->second.route;
                    s.patrol = !s.route.empty();
                    record_site_link(e, s);
                    if (s.evidence >= Evidence::Static) {
                        if (!s.story)
                            all_story = false;
                        e.sites.push_back(std::move(s));
                    }
                }
                if (e.sites.empty())
                    continue;

                // Keep unconditional sites before story-gated ones so default site 0 is immediately accessible.
                std::stable_sort(e.sites.begin(), e.sites.end(), [](const Site &a, const Site &b) {
                    if (a.story != b.story)
                        return !a.story;
                    return a.pop < b.pop;
                });

                populate_meta(e, row);
                const auto &s0 = e.sites.front();
                e.pop = s0.pop;
                e.spawn = s0.spawn;
                e.route = s0.route;
                e.patrol = s0.patrol;
                e.time = s0.time;
                e.weather = s0.weather;
                e.scenarioMin = s0.scenarioMin;
                e.scenarioMax = s0.scenarioMax;
                e.condition = s0.condition;
                e.quest = s0.quest;
                e.story = all_story;
                e.conditional = s0.conditional;
                record_links(e);
                index.entries.push_back(std::move(e));
            }
        }
    }
    std::stable_sort(index.entries.begin(), index.entries.end(), [](const Entry &a, const Entry &b) {
        if (a.level != b.level)
            return a.level < b.level;
        if (a.isUnique != b.isUnique)
            return a.isUnique > b.isUnique;
        return a.config < b.config;
    });
    build_drop_index(index);
    load_materials(index, common, gmk, ms_cn, ms_gb, item_tables[5].data, configs, drop_quest, map_areas, torna_maps, resolve_item, read_condition);

    // Phase 3: Populate Drivers, Full Blades, and Full Weapons showcase catalog from the already-read BDATs.
    {
        auto &sc = index.showcase;
        Table chr_dr, chr_ir, rsc_wpn, rsc_mnt, itm_wpn, itm_wt, itm_chip;
        Table itm_pceq, itm_orb, itm_hana;
        Table dr_cn, dr_en, bl_cn, bl_en, wpn_cn, wpn_en, wt_cn, wt_en, chip_cn, chip_en;
        Table cast_cn, cast_en, ilust_cn, ilust_en;

        const bool has_core = chr_dr.load(common, "CHR_Dr") && chr_bl.count &&
                              rsc_wpn.load(common, "RSC_PcWpn") && itm_wpn.load(common, "ITM_PcWpn") &&
                              itm_wt.load(common, "ITM_PcWpnType");
        if (has_core) {
            Table party;
            party.load(common, "IRA_Party");
            chr_ir.load(common, "CHR_Ir");
            rsc_mnt.load(common, "RSC_PcWpnMount");
            itm_chip.load(common, "ITM_PcWpnChip");
            itm_pceq.load(common, "ITM_PcEquip");
            itm_orb.load(common, "ITM_OrbEquip");
            itm_hana.load(common, "ITM_HanaAssist");

            dr_cn.load(ms_cn, "chr_dr_ms");          dr_en.load(ms_gb, "chr_dr_ms");
            bl_cn.load(ms_cn, "chr_bl_ms");          bl_en.load(ms_gb, "chr_bl_ms");
            wpn_cn.load(ms_cn, "itm_pcwpn_ms");      wpn_en.load(ms_gb, "itm_pcwpn_ms");
            wt_cn.load(ms_cn, "itm_pcwpntype_ms");   wt_en.load(ms_gb, "itm_pcwpntype_ms");
            chip_cn.load(ms_cn, "itm_pcwpnchip_ms"); chip_en.load(ms_gb, "itm_pcwpnchip_ms");
            cast_cn.load(ms_cn, "menu_cast_name");   cast_en.load(ms_gb, "menu_cast_name");
            ilust_cn.load(ms_cn, "menu_ilust_name"); ilust_en.load(ms_gb, "menu_ilust_name");

            auto ms_pair = [](const Table &tcn, const Table &ten, uint32_t id) -> Text {
                Text t{};
                if (!id) return t;
                if (tcn.count && id >= tcn.first && id - tcn.first < tcn.count)
                    t.cn = clean_msg_line(tcn.text(id - tcn.first, "name"));
                if (ten.count && id >= ten.first && id - ten.first < ten.count)
                    t.en = clean_msg_line(ten.text(id - ten.first, "name"));
                if (t.cn.empty()) t.cn = t.en;
                if (t.en.empty()) t.en = t.cn;
                return t;
            };
            auto model_ok = [](const std::string &stem) -> bool {
                return !stem.empty() && nav::archive_file_exists("/model/" + stem + ".wimdo");
            };
            auto mot_ok = [](const std::string &stem) -> bool {
                return !stem.empty() && nav::archive_file_exists("/model/" + stem + ".mot");
            };
            auto rsc_resolve = [&](uint32_t rsc_id, std::string &out_m, std::string &out_mot) -> bool {
                if (!rsc_id || rsc_id < rsc_wpn.first || rsc_id - rsc_wpn.first >= rsc_wpn.count) return false;
                const uint32_t row = rsc_id - rsc_wpn.first;
                std::string m = rsc_wpn.text(row, "Model");
                if (!model_ok(m)) return false;
                std::string mot = rsc_wpn.text(row, "Motion");
                if (!mot_ok(mot)) mot.clear();
                out_m = std::move(m);
                out_mot = std::move(mot);
                return true;
            };
            auto wt_info = [&](uint32_t wt_id, uint8_t &out_role, uint32_t &out_mot) -> Text {
                out_role = 0;
                out_mot = 0;
                if (!wt_id || wt_id < itm_wt.first || wt_id - itm_wt.first >= itm_wt.count) return {};
                const uint32_t r = wt_id - itm_wt.first;
                out_role = static_cast<uint8_t>(itm_wt.number(r, "Role"));
                out_mot = itm_wt.number(r, "Motion");
                return ms_pair(wt_cn, wt_en, itm_wt.number(r, "Name"));
            };
            auto mount_bone = [&](uint32_t mount_row_id, uint32_t wt_id, bool is_left, bool is_out) -> std::string {
                if (!rsc_mnt.count || !mount_row_id || !wt_id || wt_id > 38u ||
                    mount_row_id < rsc_mnt.first || mount_row_id - rsc_mnt.first >= rsc_mnt.count)
                    return {};
                char col[24]{};
                std::snprintf(col, sizeof col, "Wpn%02u%c%s", wt_id, is_left ? 'l' : 'r', is_out ? "Out" : "In");
                return rsc_mnt.text(mount_row_id - rsc_mnt.first, col);
            };
            auto resolve_blade_wpns = [&](uint32_t bl_id, uint32_t &out_wt, uint16_t &out_rr, uint16_t &out_rl) {
                out_wt = 0; out_rr = 0; out_rl = 0;
                if (!bl_id || bl_id < chr_bl.first || bl_id - chr_bl.first >= chr_bl.count) return;
                const uint32_t br = bl_id - chr_bl.first;
                out_wt = chr_bl.number(br, "WeaponType");
                const uint32_t pr = chr_bl.number(br, "PrivateWpnR");
                const uint32_t pl = chr_bl.number(br, "PrivateWpnL");
                const uint32_t dw = chr_bl.number(br, "DefWeapon");
                uint32_t wr = 0, wl = 0;
                if (dw && dw >= itm_wpn.first && dw - itm_wpn.first < itm_wpn.count) {
                    wr = itm_wpn.number(dw - itm_wpn.first, "RscR");
                    wl = itm_wpn.number(dw - itm_wpn.first, "RscL");
                }
                if (pr || pl) {
                    out_rr = static_cast<uint16_t>(pr);
                    out_rl = static_cast<uint16_t>(pl);
                } else {
                    out_rr = static_cast<uint16_t>(wr);
                    out_rl = static_cast<uint16_t>(wl);
                }
            };
            // F1 covers additional common and Torna rows outside the curated gallery.
            for (uint32_t row = 0; row < chr_bl.count; ++row) {
                const auto id = chr_bl.first + row;
                uint32_t wt = 0;
                uint16_t r = 0, l = 0;
                resolve_blade_wpns(id, wt, r, l);
                if (!wt) continue;
                const uint32_t canon = weapon_transmog::canonical_blade_id(id);
                sc.weapon_users.insert(id);
                sc.weapon_users.insert(canon);
                std::string m, mot;
                if ((r || l) && (!r || rsc_resolve(r, m, mot)) && (!l || rsc_resolve(l, m, mot))) {
                    const uint32_t packed = uint32_t(r) | (uint32_t(l) << 16);
                    sc.default_weapons[id] = packed;
                    if (!sc.default_weapons.contains(canon)) sc.default_weapons[canon] = packed;
                }
            }
            auto append_wardrobe_outfits = [&](wardrobe::Kind kind, uint32_t cid, std::vector<OutfitVariant> &dst) {
                const int widx = wardrobe::find_character(kind, cid);
                if (widx < 0) return;
                const auto &wch = wardrobe::kCharacters[widx];
                for (uint8_t oi = 0; oi < wch.outfit_count; ++oi) {
                    const auto &o = wch.outfits[oi];
                    std::string m;
                    if (o.source == wardrobe::Source::DriverModel2) {
                        if (cid >= chr_dr.first && cid - chr_dr.first < chr_dr.count)
                            m = chr_dr.text(cid - chr_dr.first, "Model2");
                    } else if (o.source == wardrobe::Source::PcEquip) {
                        if (itm_pceq.count && o.item_id >= itm_pceq.first && o.item_id - itm_pceq.first < itm_pceq.count)
                            m = itm_pceq.text(o.item_id - itm_pceq.first, "Model");
                    } else if (o.source == wardrobe::Source::PcEquipAlt) {
                        if (itm_pceq.count && o.item_id >= itm_pceq.first && o.item_id - itm_pceq.first < itm_pceq.count) {
                            m = itm_pceq.text(o.item_id - itm_pceq.first, "Model");
                            if (wardrobe::morag_alt_model(cid, true, m)) m = "pc/pc110602";
                        }
                    } else if (o.source == wardrobe::Source::OrbEquip) {
                        if (itm_orb.count && o.item_id >= itm_orb.first && o.item_id - itm_orb.first < itm_orb.count)
                            m = itm_orb.text(o.item_id - itm_orb.first, "Model");
                    } else if (o.source == wardrobe::Source::HanaAssist) {
                        if (itm_hana.count && o.item_id >= itm_hana.first && o.item_id - itm_hana.first < itm_hana.count)
                            m = itm_hana.text(o.item_id - itm_hana.first, "Model");
                    }
                    if (!model_ok(m)) continue;
                    const bool dup = std::any_of(dst.begin(), dst.end(),
                                                 [&](const OutfitVariant &v) { return v.model == m; });
                    if (dup) continue;
                    const bool is_ns2 = (o.item_id == 17427u || o.item_id == 17428u);
                    Text oname{o.name_zh, o.name_en};
                    if (is_ns2) {
                        oname.cn += " (NS2)";
                        oname.en += " (NS2)";
                    }
                    dst.push_back({std::move(m), {}, std::move(oname), false, is_ns2, o.value});
                }
            };

            auto parse_voice_id_str = [](const std::string &s) -> uint16_t {
                if (s.empty()) return 0;
                uint32_t v = 0;
                for (char ch : s) {
                    if (ch < '0' || ch > '9') return 0;
                    v = v * 10u + static_cast<uint32_t>(ch - '0');
                }
                return (v > 0 && v < 1000u) ? static_cast<uint16_t>(v) : 0u;
            };
            auto fmt_menu_voice = [](const std::string &s) -> std::string {
                if (s.size() < 8) return {};
                for (char ch : s) {
                    if (ch < '0' || ch > '9') return {};
                }
                return "voice_" + s + "_Play";
            };

            // 1. Drivers (Main Story 8 + Torna 3 = 11 Drivers)
            static constexpr uint32_t kDriverOrder[] = {1, 2, 4, 6, 3, 5, 7, 8, 17, 18, 19};
            for (uint32_t did : kDriverOrder) {
                if (did < chr_dr.first || did - chr_dr.first >= chr_dr.count) continue;
                const uint32_t r = did - chr_dr.first;
                const std::string m1 = chr_dr.text(r, "Model");
                if (!model_ok(m1)) continue;
                DriverEntry d{};
                d.id = did;
                d.torna = (chr_dr.number(r, "IraParam") != 0u);
                d.name = ms_pair(dr_cn, dr_en, chr_dr.number(r, "Name"));
                if (d.name.cn.empty()) continue;
                d.outfits.push_back({m1, {}, {"经典造型", "Classic"}, true, false});
                append_wardrobe_outfits(wardrobe::Kind::Driver, did, d.outfits);
                d.base_motion = chr_dr.text(r, "Motion");
                if (!mot_ok(d.base_motion)) d.base_motion.clear();
                d.head_bone = "JU_head";
                d.center_bone = chr_dr.text(r, "CenterBone");
                if (d.center_bone.empty()) d.center_bone = "JU_spB";
                d.hp99  = chr_dr.number(r, "HpMaxLv99");
                d.str99 = chr_dr.number(r, "StrengthLv99");
                d.eth99 = chr_dr.number(r, "PowEtherLv99");
                d.dex99 = chr_dr.number(r, "DexLv99");
                d.agi99 = chr_dr.number(r, "AgilityLv99");
                d.lck99 = chr_dr.number(r, "LuckLv99");
                d.voice_id = parse_voice_id_str(chr_dr.text(r, "Voice"));

                const uint32_t db1 = chr_dr.number(r, "DefBlade1");
                uint32_t bwt = 0;
                uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(db1, bwt, rr, rl);
                d.def_blade_id = db1;
                d.wpn_type = static_cast<uint8_t>(bwt);
                d.def_wpn_r = rr;
                d.def_wpn_l = rl;
                uint32_t wt_mot = 0;
                d.wpn_type_name = wt_info(bwt, d.role, wt_mot);
                rsc_resolve(rr, d.wpn_r_model, d.wpn_r_motion);
                rsc_resolve(rl, d.wpn_l_model, d.wpn_l_motion);

                const std::string bmot = make_driver_battle_motion_stem(d.base_motion, wt_mot);
                d.battle_motion = mot_ok(bmot) ? bmot : d.base_motion;

                const uint32_t mrow = driver_mount_row_id(did);
                d.mount_r_out = mount_bone(mrow, bwt, false, true);
                d.mount_l_out = mount_bone(mrow, bwt, true, true);
                d.mount_r_in  = mount_bone(mrow, bwt, false, false);
                d.mount_l_in  = mount_bone(mrow, bwt, true, false);
                if (d.mount_r_out.empty()) d.mount_r_out = "EX_wp_R";
                if (d.mount_l_out.empty()) d.mount_l_out = "EX_wp_L";
                if (d.torna) {
                    for (uint32_t p = 0; p < party.count; ++p) {
                        for (const std::string team : {"1", "2", "3"}) {
                            if (party.number(p, ("driver" + team + "1").c_str()) != did) continue;
                            for (const char *slot : {"1", "2"}) {
                                const auto member = party.number(p, ("blade" + team + slot).c_str());
                                if (member >= chr_dr.first && member - chr_dr.first < chr_dr.count)
                                    d.linked_blades.insert(chr_dr.number(member - chr_dr.first, "DefBlade1"));
                            }
                        }
                    }
                } else {
                    for (const char *col : {"DefBlade1", "DefBlade2", "DefBlade3"})
                        d.linked_blades.insert(chr_dr.number(r, col));
                }
                d.linked_blades.erase(0);
                sc.drivers.push_back(std::move(d));
            }

            // 2. Blades (Story 12 + Rare 27 + Torna NG+ 7 + DLC 9 + Torna Vanguard 6 + Common 4 = 65 Blades)
            struct BladeSpec {
                uint32_t id;
                BladeGroup group;
                uint32_t torna_dr_id; // nonzero for Torna Vanguard Blades (CHR_Dr#20..25)
                const char *override_cn;
                const char *override_en;
            };
            std::vector<BladeSpec> bspecs;
            for (uint32_t id : {1001u, 1002u, 1003u, 1004u, 1005u, 1006u, 1007u, 1008u, 1009u, 1010u, 1011u, 1014u}) {
                bspecs.push_back({id, BladeGroup::Story, 0u,
                                  id == 1003u ? "灵" : nullptr,
                                  id == 1003u ? "Pneuma" : nullptr});
            }
            for (uint32_t id = 1015u; id <= 1041u; ++id)
                bspecs.push_back({id, BladeGroup::Rare, 0u, nullptr, nullptr});
            for (uint32_t id = 1042u; id <= 1048u; ++id)
                bspecs.push_back({id, BladeGroup::TornaNg, 0u, nullptr, nullptr});
            for (uint32_t id : {1104u, 1105u, 1106u, 1107u, 1108u, 1109u, 1111u, 1113u, 1114u})
                bspecs.push_back({id, BladeGroup::Dlc, 0u, nullptr, nullptr});
            for (uint32_t k = 0; k < 6u; ++k) {
                const uint32_t bid = 1127u + k;
                const uint32_t did = 20u + k;
                bspecs.push_back({bid, BladeGroup::TornaVanguard, did, nullptr, nullptr});
            }
            bspecs.push_back({1051u, BladeGroup::Common, 0u, "普通异刃 · 男性", "Common Blade · Male"});
            bspecs.push_back({1065u, BladeGroup::Common, 0u, "普通异刃 · 女性", "Common Blade · Female"});
            bspecs.push_back({1058u, BladeGroup::Common, 0u, "普通异刃 · 巨汉", "Common Blade · Brute"});
            bspecs.push_back({1072u, BladeGroup::Common, 0u, "普通异刃 · 兽型", "Common Blade · Beast"});

            std::unordered_map<uint32_t, Text> blade_names_by_id;
            for (const auto &sp : bspecs) {
                if (sp.id < chr_bl.first || sp.id - chr_bl.first >= chr_bl.count) continue;
                const uint32_t br = sp.id - chr_bl.first;
                const std::string m1 = chr_bl.text(br, "Model");
                if (!model_ok(m1)) continue;

                BladeEntry b{};
                b.id = sp.id;
                b.group = sp.group;
                b.torna = (sp.group == BladeGroup::TornaVanguard);
                b.element = static_cast<uint8_t>(chr_bl.number(br, "Atr"));
                if (sp.override_cn && sp.override_en) {
                    b.name = {sp.override_cn, sp.override_en};
                } else if (sp.torna_dr_id && sp.torna_dr_id >= chr_dr.first &&
                           sp.torna_dr_id - chr_dr.first < chr_dr.count) {
                    b.name = ms_pair(dr_cn, dr_en, chr_dr.number(sp.torna_dr_id - chr_dr.first, "Name"));
                    if (sp.id == 1129u || sp.id == 1131u || sp.id == 1132u) {
                        b.name.cn += "（伊拉）";
                        b.name.en += " (Torna)";
                    }
                } else {
                    b.name = ms_pair(bl_cn, bl_en, chr_bl.number(br, "Name"));
                }
                if (b.name.cn.empty()) continue;
                blade_names_by_id[b.id] = b.name;

                b.outfits.push_back({m1, {}, {"经典造型", "Classic"}, true, false});
                append_wardrobe_outfits(wardrobe::Kind::Blade, b.id, b.outfits);
                // Story/special alternate models present in bf2.arh (Pandoria glasses off, Herald unmasked, Corvin alt, Torna Mythra Massive Melee)
                if (b.id == 1010u && model_ok("bl/bl000902"))
                    b.outfits.push_back({"bl/bl000902", {}, {"摘下眼镜", "No Glasses"}, false, false});
                if (b.id == 1040u && model_ok("bl/bl900001"))
                    b.outfits.push_back({"bl/bl900001", {}, {"失控真身", "Berserk Form"}, false, false});
                if (b.id == 1108u && model_ok("bl/bl400202"))
                    b.outfits.push_back({"bl/bl400202", {}, {"剧情造型", "Story Variant"}, false, false});
                if (b.id == 1129u && model_ok("pc/pc710601"))
                    b.outfits.push_back({"pc/pc710601", {}, {"多人战斗专用服装", "Massive Melee"}, false, false});

                b.base_motion = chr_bl.text(br, "Motion");
                if (!mot_ok(b.base_motion)) b.base_motion.clear();
                const std::string vmot = make_vanguard_motion_stem(b.base_motion);
                b.drawn_motion = mot_ok(vmot) ? vmot : b.base_motion;

                b.head_bone = "JU_head";
                b.center_bone = chr_bl.text(br, "CenterBone");
                if (b.center_bone.empty()) b.center_bone = "JU_spB";

                uint32_t bwt = 0;
                uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(b.id, bwt, rr, rl);
                b.wpn_type = static_cast<uint8_t>(bwt);
                b.def_wpn_r = rr;
                b.def_wpn_l = rl;
                uint32_t wt_mot = 0;
                b.wpn_type_name = wt_info(bwt, b.role, wt_mot);
                rsc_resolve(rr, b.wpn_r_model, b.wpn_r_motion);
                rsc_resolve(rl, b.wpn_l_model, b.wpn_l_motion);

                b.mount_r_out = chr_bl.text(br, "WpnrOut");
                b.mount_l_out = chr_bl.text(br, "WpnlOut");
                if (sp.torna_dr_id) {
                    const uint32_t mrow = driver_mount_row_id(sp.torna_dr_id);
                    const std::string mr_out = mount_bone(mrow, bwt, false, true);
                    const std::string ml_out = mount_bone(mrow, bwt, true, true);
                    if (!mr_out.empty()) b.mount_r_out = mr_out;
                    if (!ml_out.empty()) b.mount_l_out = ml_out;
                    b.mount_r_in = mount_bone(mrow, bwt, false, false);
                    b.mount_l_in = mount_bone(mrow, bwt, true, false);
                }
                if (b.mount_r_out.empty()) b.mount_r_out = "EX_wp_R";
                if (b.mount_l_out.empty()) b.mount_l_out = "EX_wp_L";

                // Torna Vanguard rows in CHR_Bl carry placeholder Cast/Ilust on 1127/1128/1130; only show audited main Cast/Ilust
                if (sp.group != BladeGroup::Common &&
                    !(sp.group == BladeGroup::TornaVanguard && (sp.id == 1127u || sp.id == 1128u || sp.id == 1130u))) {
                    b.cast = ms_pair(cast_cn, cast_en, chr_bl.number(br, "MnuCastName"));
                    b.illustrator = ms_pair(ilust_cn, ilust_en, chr_bl.number(br, "MnuIlustName"));
                }
                b.orb_num = static_cast<uint8_t>(chr_bl.number(br, "OrbNum"));
                b.p_armor = signed_i8(chr_bl.number(br, "PArmor"));
                b.e_armor = signed_i8(chr_bl.number(br, "EArmor"));
                b.voice_id = parse_voice_id_str(chr_bl.text(br, "Voice"));
                if (b.voice_id == 0 && sp.torna_dr_id && sp.torna_dr_id >= chr_dr.first &&
                    sp.torna_dr_id - chr_dr.first < chr_dr.count) {
                    b.voice_id = parse_voice_id_str(chr_dr.text(sp.torna_dr_id - chr_dr.first, "Voice"));
                }
                b.menu_voices[0] = fmt_menu_voice(chr_bl.text(br, "MnuVoice1"));
                b.menu_voices[1] = fmt_menu_voice(chr_bl.text(br, "MnuVoice2"));
                b.menu_voices[2] = fmt_menu_voice(chr_bl.text(br, "MnuVoice3"));
                sc.blades.push_back(std::move(b));
            }

            // 2b. All F1-classified Common Blade templates (CHR_Bl) + Unique/Torna default weapon list (F1 parity).
            {
                std::set<uint32_t> seen_unique_def;
                auto record_unique_def = [&](uint32_t raw_bid, uint16_t rr, uint16_t rl) {
                    const uint32_t cid = weapon_transmog::canonical_blade_id(raw_bid);
                    if (cid < weapon_transmog::kBladeIdMin ||
                        (cid - weapon_transmog::kBladeIdMin) >= weapon_transmog::kBladeSlotCount)
                        return;
                    if ((rr == 0u && rl == 0u) || !seen_unique_def.insert(cid).second) return;
                    sc.unique_default_weapons.emplace_back(
                        cid, weapon_transmog::pack_slot(weapon_transmog::TransmogSlot{rr, rl}));
                };
                for (const auto &b : sc.blades) {
                    if (b.group != BladeGroup::Common) record_unique_def(b.id, b.def_wpn_r, b.def_wpn_l);
                }
                for (const auto &d : sc.drivers) {
                    if (d.torna && d.def_blade_id >= weapon_transmog::kBladeIdMin) {
                        record_unique_def(d.def_blade_id, d.def_wpn_r, d.def_wpn_l);
                    }
                }

                std::set<uint32_t> torna_blade_set;
                for (const auto &d : sc.drivers) {
                    if (d.torna && d.def_blade_id) torna_blade_set.insert(d.def_blade_id);
                }
                for (uint32_t bid = 1127u; bid <= 1132u; ++bid) torna_blade_set.insert(bid);

                auto common_body_label = [](const std::string &model) -> Text {
                    if (model.rfind("bl/bl2001", 0) == 0) return {"男性", "Male"};
                    if (model.rfind("bl/bl2002", 0) == 0) return {"女性", "Female"};
                    if (model.rfind("bl/bl2003", 0) == 0) return {"巨汉", "Brute"};
                    if (model.rfind("bl/bl2004", 0) == 0) return {"兽型", "Beast"};
                    return {"通用", "Common"};
                };

                for (uint32_t br = 0; br < chr_bl.count; ++br) {
                    const uint32_t bid = chr_bl.first + br;
                    if (bid < weapon_transmog::kBladeIdMin ||
                        (bid - weapon_transmog::kBladeIdMin) >= weapon_transmog::kBladeSlotCount)
                        continue;
                    if (weapon_transmog::canonical_blade_id(bid) != bid) continue;
                    if (torna_blade_set.contains(bid)) continue;
                    const uint32_t wt = chr_bl.number(br, "WeaponType");
                    if (!wt || wt > 255u) continue;
                    const uint32_t nm_id = chr_bl.number(br, "Name");
                    const uint32_t pr = chr_bl.number(br, "PrivateWpnR");
                    const uint32_t pl = chr_bl.number(br, "PrivateWpnL");
                    const uint32_t flag = chr_bl.number(br, "Flag");
                    const bool has_sort = (chr_bl.number(br, "sortCN") != 0u) || (chr_bl.number(br, "sortGB") != 0u);
                    const std::string raw_cn = (nm_id && bl_cn.count && nm_id >= bl_cn.first && nm_id - bl_cn.first < bl_cn.count)
                        ? bl_cn.text(nm_id - bl_cn.first, "name") : std::string{};
                    const std::string raw_en = (nm_id && bl_en.count && nm_id >= bl_en.first && nm_id - bl_en.first < bl_en.count)
                        ? bl_en.text(nm_id - bl_en.first, "name") : std::string{};
                    const bool has_ml = (raw_cn.find("[ML:") != std::string::npos) ||
                                        (raw_en.find("[ML:") != std::string::npos);
                    const auto cls = weapon_transmog::classify_blade_row(
                        has_sort, nm_id, has_ml, flag,
                        weapon_transmog::contains_japanese_kana(raw_cn),
                        weapon_transmog::contains_japanese_kana(raw_en),
                        pr != 0u || pl != 0u);
                    if (cls != weapon_transmog::BladeClass::Common) continue;

                    const std::string m1 = chr_bl.text(br, "Model");
                    if (!model_ok(m1)) continue;
                    BladeEntry cb{};
                    cb.id = bid;
                    cb.group = BladeGroup::Common;
                    cb.element = static_cast<uint8_t>(chr_bl.number(br, "Atr"));
                    uint32_t bwt = 0;
                    uint16_t rr = 0, rl = 0;
                    resolve_blade_wpns(bid, bwt, rr, rl);
                    cb.wpn_type = static_cast<uint8_t>(bwt);
                    cb.def_wpn_r = rr;
                    cb.def_wpn_l = rl;
                    uint32_t wt_mot = 0;
                    cb.wpn_type_name = wt_info(bwt, cb.role, wt_mot);
                    const Text body = common_body_label(m1);
                    const std::string wcn = cb.wpn_type_name.cn.empty() ? ("#" + std::to_string(bwt)) : cb.wpn_type_name.cn;
                    const std::string wen = cb.wpn_type_name.en.empty() ? ("#" + std::to_string(bwt)) : cb.wpn_type_name.en;
                    cb.name = {
                        "普通异刃 · " + body.cn + " [" + wcn + "] #" + std::to_string(bid),
                        "Common · " + body.en + " [" + wen + "] #" + std::to_string(bid),
                    };
                    cb.outfits.push_back({m1, {}, {"经典造型", "Classic"}, true, false});
                    cb.base_motion = chr_bl.text(br, "Motion");
                    if (!mot_ok(cb.base_motion)) cb.base_motion.clear();
                    const std::string vmot = make_vanguard_motion_stem(cb.base_motion);
                    cb.drawn_motion = mot_ok(vmot) ? vmot : cb.base_motion;
                    cb.head_bone = "JU_head";
                    cb.center_bone = chr_bl.text(br, "CenterBone");
                    if (cb.center_bone.empty()) cb.center_bone = "JU_spB";
                    rsc_resolve(rr, cb.wpn_r_model, cb.wpn_r_motion);
                    rsc_resolve(rl, cb.wpn_l_model, cb.wpn_l_motion);
                    cb.mount_r_out = chr_bl.text(br, "WpnrOut");
                    cb.mount_l_out = chr_bl.text(br, "WpnlOut");
                    if (cb.mount_r_out.empty()) cb.mount_r_out = "EX_wp_R";
                    if (cb.mount_l_out.empty()) cb.mount_l_out = "EX_wp_L";
                    sc.common_blades.push_back(std::move(cb));
                }
            }

            // 3. Weapons (All audited unique ITM_PcWpn + Core Chip + Exclusive Blade weapon appearances)
            std::unordered_map<uint32_t, std::vector<Text>> chip_sources_by_wpn;
            std::unordered_set<uint32_t> usable_wpn_ids;
            if (itm_chip.count) {
                for (uint32_t ci = 0; ci < itm_chip.count; ++ci) {
                    const Text cname = ms_pair(chip_cn, chip_en, itm_chip.number(ci, "Name"));
                    for (int k = 1; k <= 38; ++k) {
                        char col[24]{};
                        std::snprintf(col, sizeof col, "CreateWpn%d", k);
                        const uint32_t wid = itm_chip.number(ci, col);
                        if (!wid) continue;
                        usable_wpn_ids.insert(wid);
                        if (!cname.cn.empty()) chip_sources_by_wpn[wid].push_back(cname);
                    }
                }
            }
            for (const auto &sp : bspecs) {
                if (sp.id < chr_bl.first || sp.id - chr_bl.first >= chr_bl.count) continue;
                const uint32_t dw = chr_bl.number(sp.id - chr_bl.first, "DefWeapon");
                if (dw) usable_wpn_ids.insert(dw);
            }

            using WpnKey = std::tuple<uint8_t, uint16_t, uint16_t>;
            std::map<WpnKey, WeaponEntry> wpn_map;

            auto add_weapon_skin = [&](uint8_t wt, uint16_t rr, uint16_t rl, bool excl,
                                       uint32_t excl_owner_id, bool owner_is_driver, const Text &owner_nm,
                                       uint16_t dmg, uint16_t crit, uint16_t grd,
                                       const Text &name, const Text &src_tag) {
                std::string mr, motr, ml, motl;
                const bool ok_r = rsc_resolve(rr, mr, motr);
                const bool ok_l = rsc_resolve(rl, ml, motl);
                if (!ok_r && !ok_l) return;
                const WpnKey key{wt, ok_r ? rr : 0u, ok_l ? rl : 0u};
                auto it = wpn_map.find(key);
                if (it == wpn_map.end()) {
                    WeaponEntry we{};
                    we.wpn_type = wt;
                    uint32_t dummy_mot = 0;
                    we.wpn_type_name = wt_info(wt, we.role, dummy_mot);
                    we.rsc_r = ok_r ? rr : 0u;
                    we.rsc_l = ok_l ? rl : 0u;
                    we.is_exclusive = excl;
                    we.is_dual = ok_r && ok_l;
                    we.exclusive_owner_id = excl ? excl_owner_id : 0u;
                    we.owner_is_driver = excl && owner_is_driver;
                    if (excl) we.owner_name = owner_nm;
                    we.damage = dmg;
                    we.crit_rate = crit;
                    we.guard_rate = grd;
                    we.name = name;
                    we.source_tag = src_tag;
                    we.model_r = std::move(mr);
                    we.motion_r = std::move(motr);
                    we.model_l = std::move(ml);
                    we.motion_l = std::move(motl);
                    wpn_map.emplace(key, std::move(we));
                } else {
                    auto &ex = it->second;
                    if (excl) {
                        ex.is_exclusive = true;
                        if (!ex.exclusive_owner_id && excl_owner_id) {
                            ex.exclusive_owner_id = excl_owner_id;
                            ex.owner_is_driver = owner_is_driver;
                            ex.owner_name = owner_nm;
                        }
                    }
                    if (dmg > ex.damage) {
                        ex.damage = dmg;
                        ex.crit_rate = crit;
                        ex.guard_rate = grd;
                    }
                    if (ex.name.cn.empty() && !name.cn.empty()) ex.name = name;
                    if (ex.source_tag.cn.empty() && !src_tag.cn.empty()) ex.source_tag = src_tag;
                }
            };

            // Count how many named Blades/Torna Drivers share each default (WpnType, RscR, RscL)
            // so signature Story/DLC/Torna Blades with PrivateWpn==0 (Pyra/Mythra/Pneuma/Poppi/Brighid/etc.)
            // receive proper ownership tags just like PrivateWpn Rare Blades.
            std::map<WpnKey, int> def_wpn_key_owners;
            std::map<uint8_t, int> wt_named_owner_cnt;
            for (const auto &b : sc.blades) {
                if (b.group == BladeGroup::Common) continue;
                uint32_t bwt = 0; uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(b.id, bwt, rr, rl);
                if (!bwt || (!rr && !rl)) continue;
                ++wt_named_owner_cnt[static_cast<uint8_t>(bwt)];
                ++def_wpn_key_owners[{static_cast<uint8_t>(bwt), rr, rl}];
            }
            for (const auto &d : sc.drivers) {
                if (!d.torna && d.id != 7u) continue;
                if (d.id < chr_dr.first || d.id - chr_dr.first >= chr_dr.count) continue;
                const uint32_t db1 = chr_dr.number(d.id - chr_dr.first, "DefBlade1");
                uint32_t bwt = 0; uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(db1, bwt, rr, rl);
                if (!bwt || (!rr && !rl)) continue;
                ++wt_named_owner_cnt[static_cast<uint8_t>(bwt)];
                ++def_wpn_key_owners[{static_cast<uint8_t>(bwt), rr, rl}];
            }

            // 3a. Exclusive Blade & Torna Driver signature weapons first (guaranteed proper ownership tags)
            auto add_exclusive_from_blade = [&](uint32_t bl_id, uint32_t owner_id, bool is_driver,
                                                const Text &owner, bool is_rare_generic_dw) {
                if (bl_id < chr_bl.first || bl_id - chr_bl.first >= chr_bl.count) return;
                const uint32_t br = bl_id - chr_bl.first;
                const uint8_t wt = static_cast<uint8_t>(chr_bl.number(br, "WeaponType"));
                const uint16_t pr = static_cast<uint16_t>(chr_bl.number(br, "PrivateWpnR"));
                const uint16_t pl = static_cast<uint16_t>(chr_bl.number(br, "PrivateWpnL"));
                const uint32_t dw = chr_bl.number(br, "DefWeapon");
                uint16_t dmg = 0, crit = 0, grd = 0, wr = 0, wl = 0;
                Text dw_name{};
                if (dw && dw >= itm_wpn.first && dw - itm_wpn.first < itm_wpn.count) {
                    const uint32_t wrow = dw - itm_wpn.first;
                    dmg = static_cast<uint16_t>(itm_wpn.number(wrow, "Damage"));
                    crit = static_cast<uint16_t>(itm_wpn.number(wrow, "CriRate"));
                    grd = static_cast<uint16_t>(itm_wpn.number(wrow, "GuardRate"));
                    wr = static_cast<uint16_t>(itm_wpn.number(wrow, "RscR"));
                    wl = static_cast<uint16_t>(itm_wpn.number(wrow, "RscL"));
                    dw_name = ms_pair(wpn_cn, wpn_en, itm_wpn.number(wrow, "Name"));
                }
                const uint16_t rr = (pr || pl) ? pr : wr;
                const uint16_t rl = (pr || pl) ? pl : wl;
                if (!rr && !rl) return;
                Text wname = !dw_name.cn.empty() ? dw_name : owner;
                Text tag{owner.cn.empty() ? "专属武器" : ("专属 · " + owner.cn),
                         owner.en.empty() ? "Signature" : ("Signature · " + owner.en)};
                if (is_rare_generic_dw && !owner.cn.empty() && !dw_name.cn.empty()) {
                    wname = {owner.cn + "的专属武器", owner.en + "'s Signature"};
                }
                add_weapon_skin(wt, rr, rl, true, owner_id, is_driver, owner, dmg, crit, grd, wname, tag);
            };
            for (const auto &sp : bspecs) {
                if (sp.group == BladeGroup::Common || sp.id < chr_bl.first || sp.id - chr_bl.first >= chr_bl.count)
                    continue;
                const uint32_t br = sp.id - chr_bl.first;
                const bool has_priv = (chr_bl.number(br, "PrivateWpnR") != 0u || chr_bl.number(br, "PrivateWpnL") != 0u);
                uint32_t bwt = 0; uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(sp.id, bwt, rr, rl);
                const bool unique_def = !has_priv && bwt != 0u && (rr != 0u || rl != 0u) &&
                                        (wt_named_owner_cnt[static_cast<uint8_t>(bwt)] <= 1 ||
                                         def_wpn_key_owners[{static_cast<uint8_t>(bwt), rr, rl}] <= 1);
                if (!has_priv && !unique_def) continue;
                const auto bnit = blade_names_by_id.find(sp.id);
                const Text owner = (bnit != blade_names_by_id.end()) ? bnit->second : Text{};
                add_exclusive_from_blade(sp.id, sp.id, false, owner, has_priv && sp.id >= 1014u && sp.id <= 1041u);
            }
            // Torna Drivers (Lora/Addam/Hugo -> DefBlade1 1124..1126) & Story Jin (1013)
            for (const auto &d : sc.drivers) {
                if (!d.torna && d.id != 7u) continue;
                if (d.id < chr_dr.first || d.id - chr_dr.first >= chr_dr.count) continue;
                const uint32_t db1 = chr_dr.number(d.id - chr_dr.first, "DefBlade1");
                if (db1) add_exclusive_from_blade(db1, d.id, true, d.name, false);
            }
            // 3b. All Core Chip & Default Weapons from ITM_PcWpn
            for (uint32_t i = 0; i < itm_wpn.count; ++i) {
                const uint32_t wid = itm_wpn.first + i;
                if (!usable_wpn_ids.contains(wid)) continue;
                const uint8_t wt = static_cast<uint8_t>(itm_wpn.number(i, "WpnType"));
                const uint16_t rr = static_cast<uint16_t>(itm_wpn.number(i, "RscR"));
                const uint16_t rl = static_cast<uint16_t>(itm_wpn.number(i, "RscL"));
                if (!wt || (!rr && !rl)) continue;
                Text wname = ms_pair(wpn_cn, wpn_en, itm_wpn.number(i, "Name"));
                if (wname.cn.empty()) continue;
                Text src{};
                if (auto cit = chip_sources_by_wpn.find(wid); cit != chip_sources_by_wpn.end() && !cit->second.empty()) {
                    const size_t lim = std::min<size_t>(2u, cit->second.size());
                    for (size_t k = 0; k < lim; ++k) {
                        if (k) { src.cn += " / "; src.en += " / "; }
                        src.cn += cit->second[k].cn;
                        src.en += cit->second[k].en;
                    }
                    if (cit->second.size() > lim) {
                        src.cn += " 等";
                        src.en += " +";
                    }
                } else {
                    src = {"初始武器", "Default"};
                }
                add_weapon_skin(wt, rr, rl, false, 0u, false, Text{},
                                static_cast<uint16_t>(itm_wpn.number(i, "Damage")),
                                static_cast<uint16_t>(itm_wpn.number(i, "CriRate")),
                                static_cast<uint16_t>(itm_wpn.number(i, "GuardRate")),
                                wname, src);
            }

            // Disambiguate identical display names inside the same weapon type and collect active WeaponTypes
            std::map<std::pair<uint8_t, std::string>, int> wcn_cnt, wen_cnt;
            std::set<uint8_t> seen_wt;
            for (const auto &[k, we] : wpn_map) {
                seen_wt.insert(we.wpn_type);
                ++wcn_cnt[{we.wpn_type, we.name.cn}];
                ++wen_cnt[{we.wpn_type, we.name.en}];
            }
            sc.weapons.reserve(wpn_map.size());
            std::map<std::pair<uint8_t, std::string>, int> wcn_ord, wen_ord;
            for (auto &[k, we] : wpn_map) {
                const auto ckey = std::make_pair(we.wpn_type, we.name.cn);
                const auto ekey = std::make_pair(we.wpn_type, we.name.en);
                if (wcn_cnt[ckey] > 1)
                    we.name.cn += " · " + std::to_string(++wcn_ord[ckey]);
                if (wen_cnt[ekey] > 1)
                    we.name.en += " · " + std::to_string(++wen_ord[ekey]);
                sc.weapons.push_back(std::move(we));
            }
            std::stable_sort(sc.weapons.begin(), sc.weapons.end(), [](const WeaponEntry &a, const WeaponEntry &b) {
                if (a.wpn_type != b.wpn_type) return a.wpn_type < b.wpn_type;
                if (a.is_exclusive != b.is_exclusive) return a.is_exclusive > b.is_exclusive;
                if (a.rsc_r != b.rsc_r) return a.rsc_r < b.rsc_r;
                return a.rsc_l < b.rsc_l;
            });
            for (uint8_t wt : seen_wt) {
                uint8_t role = 0;
                uint32_t dummy_mot = 0;
                Text nm = wt_info(wt, role, dummy_mot);
                if (nm.cn.empty()) nm = {"类型 " + std::to_string(wt), "Type " + std::to_string(wt)};
                sc.weapon_types.push_back({wt, role, std::move(nm)});
            }

            // 3c. Build ordered WeaponOwnerRef list (matching weapon transmog: named Blades + Torna Drivers/Jin)
            auto push_owner_if_matched = [&](WeaponOwnerRef ref) {
                if (!ref.wpn_type || ref.name.cn.empty()) return;
                const bool any = std::any_of(sc.weapons.begin(), sc.weapons.end(),
                                             [&](const WeaponEntry &we) { return weapon_matches_owner(we, ref); });
                if (any) sc.weapon_owners.push_back(std::move(ref));
            };
            for (const auto &b : sc.blades) {
                if (b.group == BladeGroup::Common) continue;
                uint32_t bwt = 0; uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(b.id, bwt, rr, rl);
                WeaponOwnerRef ref{};
                ref.id = b.id;
                ref.is_driver = false;
                ref.wpn_type = static_cast<uint8_t>(bwt);
                ref.role = b.role;
                ref.element = b.element;
                ref.def_rsc_r = rr;
                ref.def_rsc_l = rl;
                ref.name = b.name;
                ref.wpn_type_name = b.wpn_type_name;
                push_owner_if_matched(std::move(ref));
            }
            for (const auto &d : sc.drivers) {
                if (!d.torna && d.id != 7u) continue;
                if (d.id < chr_dr.first || d.id - chr_dr.first >= chr_dr.count) continue;
                const uint32_t db1 = chr_dr.number(d.id - chr_dr.first, "DefBlade1");
                uint32_t bwt = 0; uint16_t rr = 0, rl = 0;
                resolve_blade_wpns(db1, bwt, rr, rl);
                WeaponOwnerRef ref{};
                ref.id = d.id;
                ref.is_driver = true;
                ref.wpn_type = static_cast<uint8_t>(bwt);
                ref.role = d.role;
                ref.def_rsc_r = rr;
                ref.def_rsc_l = rl;
                ref.name = d.name;
                ref.wpn_type_name = d.wpn_type_name;
                push_owner_if_matched(std::move(ref));
            }
        }
    }
    index.affinity.bind(index.entries, index.showcase.blades);
    load_talks(index, common, gmk, ms_cn, ms_gb, map_areas);
    load_shops(index, common, gmk, ms_cn, ms_gb, maps, map_areas, torna_maps, lookup_quest);
    load_quests(index, common, gmk, ms_cn, ms_gb, maps, map_areas, torna_maps);

    // Populate read-only combat status lookup tables (Core Chips/Weapons, Driver Arts, Blade Specials/Skills/Arts).
    {
        auto pair_msg = [](const Table &tcn, const Table &ten, uint32_t id) -> Text {
            Text t{};
            if (!id) return t;
            if (tcn.count && id >= tcn.first && id - tcn.first < tcn.count)
                t.cn = clean_msg_line(tcn.text(id - tcn.first, "name"));
            if (ten.count && id >= ten.first && id - ten.first < ten.count)
                t.en = clean_msg_line(ten.text(id - ten.first, "name"));
            if (t.cn.empty()) t.cn = t.en;
            if (t.en.empty()) t.en = t.cn;
            return t;
        };
        Table t_dr_arts, t_bl_arts, t_bl_sp, t_bl_skill, t_wpn, t_chip, t_wt, t_bl;
        Table m_dr_cn, m_dr_en, m_bl_cn, m_bl_en, m_sp_cn, m_sp_en, m_sk_cn, m_sk_en;
        Table m_wpn_cn, m_wpn_en, m_chip_cn, m_chip_en, m_wt_cn, m_wt_en;
        Table enhance, cap_cn, cap_en;
        enhance.load(common, "BTL_Enhance");
        cap_cn.load(ms_cn, "btl_enhance_cap");
        cap_en.load(ms_gb, "btl_enhance_cap");
        auto special_text = [&](uint32_t id, const Table &msg) -> std::string {
            if (!id || id < enhance.first || id - enhance.first >= enhance.count) return {};
            const auto row = id - enhance.first;
            const auto cap = enhance.number(row, "Caption");
            if (!cap || cap < msg.first || cap - msg.first >= msg.count) return {};
            return enhance_text(msg.text(cap - msg.first, "name"),
                                bdat_read_float(enhance, row, "Param1"), bdat_read_float(enhance, row, "Param2"));
        };
        // Walk base-game routes backwards. Unlinked stage 2/3 entries are not paths.
        Table combo;
        if (combo.load(common, "BTL_ElementalCombo")) {
            for (uint32_t i = 0; i < combo.count; ++i) {
                std::array<uint8_t, 3> path{};
                uint32_t id = combo.first + i;
                for (unsigned stage = 3; stage && id && id >= combo.first && id - combo.first < combo.count; --stage) {
                    const auto row = id - combo.first;
                    const auto element = combo.number(row, "Atr");
                    if (!combo.number(row, "Route") || combo.number(row, "ComboStage") != stage ||
                        !element || element > 8) break;
                    path[stage - 1] = uint8_t(element);
                    id = combo.number(row, "PreCombo");
                }
                auto &routes = index.blade_routes;
                if (path[0] && !id && std::find(routes.begin(), routes.end(), path) == routes.end())
                    routes.push_back(path);
            }
        }
        if (t_dr_arts.load(common, "BTL_Arts_Dr")) {
            Table art_cn, art_en;
            art_cn.load(ms_cn, "btl_arts_dr_cap");
            art_en.load(ms_gb, "btl_arts_dr_cap");
            m_dr_cn.load(ms_cn, "btl_arts_dr_ms");
            m_dr_en.load(ms_gb, "btl_arts_dr_ms");
            for (uint32_t i = 0; i < t_dr_arts.count; ++i) {
                const uint32_t mid = t_dr_arts.number(i, "Name");
                if (!mid) continue;
                const auto id = t_dr_arts.first + i;
                index.driver_arts[id] = pair_msg(m_dr_cn, m_dr_en, mid);
                const auto driver = t_dr_arts.number(i, "Driver"), wt = t_dr_arts.number(i, "WpnType");
                if (id > 770 || !driver || driver > 16 || !wt) continue;
                index.arts_by_weapon[{driver, wt}].push_back(id);
                auto &art = index.art_details[id];
                for (unsigned hit = 1; hit <= 16; ++hit) {
                    const auto stage = t_dr_arts.number(i, ("ReAct" + std::to_string(hit)).c_str());
                    if (stage >= 1 && stage <= 4) art.combo_mask |= uint8_t(1u << (stage - 1));
                }
                art.caption = pair_msg(art_cn, art_en, t_dr_arts.number(i, "Caption"));
                for (unsigned n = 1; n <= 5; ++n) {
                    auto field = [&](std::string key) { return t_dr_arts.number(i, (key + std::to_string(n)).c_str()); };
                    auto &r = art.ranks[n - 1];
                    r.power = field("DmgMgn");
                    r.recast = field("Recast");
                    r.cost = n > 1 ? field("NeedWP") : 0;
                    auto ref = field("Enhance");
                    r.effect = {special_text(ref, cap_cn), special_text(ref, cap_en)};
                    if (r.effect.cn.empty()) r.effect.cn = r.effect.en;
                    if (r.effect.en.empty()) r.effect.en = r.effect.cn;
                }
            }
        }
        // Driver Affinity Chart skills (Standard + NG+ Hidden Chart): BTL_Skill_Dr -> btl_skill_dr_name + BTL_Enhance.
        Table t_dr_skill, m_dsk_cn, m_dsk_en;
        if (t_dr_skill.load(common, "BTL_Skill_Dr")) {
            m_dsk_cn.load(ms_cn, "btl_skill_dr_name");
            m_dsk_en.load(ms_gb, "btl_skill_dr_name");
            for (uint32_t i = 0; i < t_dr_skill.count; ++i) {
                const uint32_t id = t_dr_skill.first + i;
                const uint32_t mid = t_dr_skill.number(i, "Name");
                const uint32_t enh = t_dr_skill.number(i, "Enhance");
                DriverSkillInfo info{};
                info.name = pair_msg(m_dsk_cn, m_dsk_en, mid);
                info.effect = {special_text(enh, cap_cn), special_text(enh, cap_en)};
                if (info.effect.cn.empty()) info.effect.cn = info.effect.en;
                if (info.effect.en.empty()) info.effect.en = info.effect.cn;
                if (!info.name.cn.empty() || !info.effect.cn.empty()) {
                    index.driver_skills.emplace(id, std::move(info));
                }
            }
        }
        if (t_wt.load(common, "ITM_PcWpnType")) {
            m_wt_cn.load(ms_cn, "itm_pcwpntype_ms");
            m_wt_en.load(ms_gb, "itm_pcwpntype_ms");
            for (uint32_t i = 0; i < t_wt.count; ++i) {
                const uint32_t mid = t_wt.number(i, "Name");
                index.weapon_roles[t_wt.first + i] = uint8_t(t_wt.number(i, "Role"));
                if (mid) index.wpn_type_names[t_wt.first + i] = pair_msg(m_wt_cn, m_wt_en, mid);
            }
        }
        Table roles, elements, classes, class_cn, class_en;
        if (roles.load(common, "ITM_HanaRole"))
            for (uint32_t i = 0; i < roles.count; ++i)
                index.hana_roles[roles.first+i] = uint8_t(roles.number(i, "Role"));
        if (elements.load(common, "ITM_HanaAtr"))
            for (uint32_t i = 0; i < elements.count; ++i)
                index.hana_elements[elements.first+i] = uint8_t(elements.number(i, "Atr"));
        if (classes.load(common, "BTL_Class")) {
            class_cn.load(ms_cn, "btl_class_ms");
            class_en.load(ms_gb, "btl_class_ms");
            for (uint32_t i = 0; i < classes.count; ++i) {
                std::array<uint8_t, 3> key{uint8_t(classes.number(i, "Role1")),
                                           uint8_t(classes.number(i, "Role2")),
                                           uint8_t(classes.number(i, "Role3"))};
                std::sort(key.begin(), key.end());
                index.driver_classes.emplace(key, pair_msg(class_cn, class_en, classes.number(i, "Name")));
            }
        }
        Table drivers;
        if (drivers.load(common, "CHR_Dr")) {
            for (uint32_t i = 0; i < drivers.count; ++i) {
                auto &p = index.driver_preferences[drivers.first + i];
                p.items = {uint16_t(drivers.number(i, "FavoriteItem1")), uint16_t(drivers.number(i, "FavoriteItem2"))};
                p.categories = {uint16_t(drivers.number(i, "FavoriteCategory1")), uint16_t(drivers.number(i, "FavoriteCategory2"))};
            }
        }
        if (t_wpn.load(common, "ITM_PcWpn")) {
            m_wpn_cn.load(ms_cn, "itm_pcwpn_ms");
            m_wpn_en.load(ms_gb, "itm_pcwpn_ms");
            std::unordered_map<uint32_t, std::pair<uint32_t, Text>> wpn_to_chip;
            if (t_chip.load(common, "ITM_PcWpnChip")) {
                m_chip_cn.load(ms_cn, "itm_pcwpnchip_ms");
                m_chip_en.load(ms_gb, "itm_pcwpnchip_ms");
                for (uint32_t i = 0; i < t_chip.count; ++i) {
                    const uint32_t cid = t_chip.first + i;
                    const Text cname = pair_msg(m_chip_cn, m_chip_en, t_chip.number(i, "Name"));
                    for (int k = 1; k <= 38; ++k) {
                        char col[24]{};
                        std::snprintf(col, sizeof col, "CreateWpn%d", k);
                        const uint32_t wid = t_chip.number(i, col);
                        if (wid) {
                            index.chip_weapons[cid][k - 1] = wid;
                            wpn_to_chip.try_emplace(wid, cid, cname);
                        }
                    }
                }
            }
            for (uint32_t i = 0; i < t_wpn.count; ++i) {
                const uint32_t wid = t_wpn.first + i;
                WeaponStatInfo info{};
                info.rsc_r = uint16_t(t_wpn.number(i, "RscR"));
                info.rsc_l = uint16_t(t_wpn.number(i, "RscL"));
                for (auto col : {"Enhance1", "Enhance2"}) {
                    const auto id = t_wpn.number(i, col);
                    if (!id) continue;
                    info.has_special = true;
                    auto cn_text = special_text(id, cap_cn), en_text = special_text(id, cap_en);
                    if (cn_text.empty()) cn_text = en_text;
                    if (en_text.empty()) en_text = cn_text;
                    if (cn_text.empty()) continue;
                    if (!info.special.cn.empty()) {
                        info.special.cn += " · ";
                        info.special.en += " · ";
                    }
                    info.special.cn += cn_text;
                    info.special.en += en_text;
                }
                info.name = pair_msg(m_wpn_cn, m_wpn_en, t_wpn.number(i, "Name"));
                info.wpn_type = static_cast<uint16_t>(t_wpn.number(i, "WpnType"));
                info.damage = static_cast<uint16_t>(t_wpn.number(i, "Damage"));
                info.crit_rate = static_cast<uint16_t>(t_wpn.number(i, "CriRate"));
                info.guard_rate = static_cast<uint16_t>(t_wpn.number(i, "GuardRate"));
                if (auto it = wpn_to_chip.find(wid); it != wpn_to_chip.end()) {
                    info.chip_id = it->second.first;
                    info.chip_name = it->second.second;
                }
                index.weapon_stats[wid] = std::move(info);
            }
        }
        if (t_bl.load(common, "CHR_Bl")) {
            Table names_cn, names_en;
            names_cn.load(ms_cn, "chr_bl_ms");
            names_en.load(ms_gb, "chr_bl_ms");
            for (uint32_t i = 0; i < t_bl.count; ++i)
                index.blade_names[t_bl.first+i] = pair_msg(names_cn, names_en, t_bl.number(i, "Name"));
            Table cnames_cn, cnames_en;
            cnames_cn.load(ms_cn, "bld_bladename");
            cnames_en.load(ms_gb, "bld_bladename");
            const uint32_t cmax = (std::max)(cnames_cn.count, cnames_en.count);
            const uint32_t cfirst = cnames_cn.count ? cnames_cn.first : cnames_en.first;
            for (uint32_t i = 0; i < cmax; ++i) {
                const uint32_t nid = cfirst + i;
                auto txt = pair_msg(cnames_cn, cnames_en, nid);
                if (!txt.cn.empty() || !txt.en.empty())
                    index.common_blade_names[nid] = std::move(txt);
            }
            t_bl_arts.load(common, "BTL_Arts_Bl");
            t_bl_sp.load(common, "BTL_Arts_BlSp");
            t_bl_skill.load(common, "BTL_Skill_Bl");
            m_bl_cn.load(ms_cn, "btl_arts_bl_ms");
            m_bl_en.load(ms_gb, "btl_arts_bl_ms");
            m_sp_cn.load(ms_cn, "btl_arts_blsp_ms");
            m_sp_en.load(ms_gb, "btl_arts_blsp_ms");
            m_sk_cn.load(ms_cn, "btl_skill_bl_name");
            m_sk_en.load(ms_gb, "btl_skill_bl_name");
            auto lookup_row_name = [&](const Table &tbl, const Table &mcn, const Table &men, uint32_t id) -> Text {
                if (!id || !tbl.count || id < tbl.first || id - tbl.first >= tbl.count) return {};
                return pair_msg(mcn, men, tbl.number(id - tbl.first, "Name"));
            };
            for (uint32_t i = 0; i < t_bl.count; ++i) {
                const uint32_t bid = t_bl.first + i;
                BladeCombatInfo ci{};
                const char *ba_cols[3] = {"BArts1", "BArts2", "BArts3"};
                const char *na_cols[3] = {"NArts1", "NArts2", "NArts3"};
                const char *sk_cols[3] = {"BSkill1", "BSkill2", "BSkill3"};
                for (int k = 0; k < 3; ++k) {
                    ci.specials[k] = lookup_row_name(t_bl_arts, m_bl_cn, m_bl_en, t_bl.number(i, ba_cols[k]));
                    ci.blade_arts[k] = lookup_row_name(t_bl_sp, m_sp_cn, m_sp_en, t_bl.number(i, na_cols[k]));
                    ci.battle_skills[k] = lookup_row_name(t_bl_skill, m_sk_cn, m_sk_en, t_bl.number(i, sk_cols[k]));
                }
                index.blade_combat[bid] = std::move(ci);
            }
        }
    }
    return index;
}
} // namespace xc2::guide::world
