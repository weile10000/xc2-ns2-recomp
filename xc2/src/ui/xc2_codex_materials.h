// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace xc2::guide::world {
// Only a complete path has a comparable total distance. Keep known mismatches
// behind viable candidates and distinguish unevaluated from unreachable routes.
using GatheringRank = std::tuple<int, int, int, float, int, uint32_t>;
inline GatheringRank gathering_rank(const GatheringSite &s, Match match, bool campaign, bool travel,
                                     nav::RouteKind kind, bool checked, float length) {
    const bool conditional = s.condition || (match == Match::Unknown &&
        ((s.time && s.time != 256) || (s.weather && s.weather != 255)));
    const int gate = match == Match::No ? 2 : conditional ? 1 : 0;
    const int path = !campaign ? 5 : match == Match::No ? 4 : kind == nav::RouteKind::Complete ? 0 :
                     kind == nav::RouteKind::Partial ? 1 : checked ? 3 : 2;
    return {path, gate, int(travel), path == 0 ? length : 0.f, -int(s.weight), s.row};
}

inline std::string format_material_name(const Material &m, bool en) {
    const auto &name = m.name.get(en);
    const auto &tag = m.tag.get(en);
    if (tag.empty()) return name;
    return en ? name + " (" + tag + ")" : name + "（" + tag + "）";
}

inline std::string format_site_type(const GatheringSite &s, bool en) {
    const auto &type = s.type.get(en);
    const auto &skill = s.skill.get(en);
    if (s.salvage || skill.empty() || skill == type) return type;
    if (type.empty()) return skill;
    return en ? type + " (" + skill + ")" : type + "（" + skill + "）";
}

inline std::string format_condition_env(const EnvironmentIndex &env, uint32_t map, const SpawnConditions &g, bool en) {
    std::string out;
    auto add = [&](const std::string &part) {
        if (part.empty()) return;
        if (!out.empty()) out += " · ";
        out += part;
    };
    const auto climate = env.climates.find(map);
    const auto *area = climate == env.climates.end() ? nullptr : &climate->second;
    auto mask_names = [&](const auto &labels, uint32_t mask, bool slots) {
        std::string result;
        for (size_t i = 0; i < labels.size(); ++i) {
            if (!(mask & (1u << i))) continue;
            if (slots && area && !area->ids[i]) continue;
            const auto &name = labels[i].get(en);
            if (name.empty()) return std::string{};
            bool dup = false;
            for (size_t j = 0; j < i; ++j)
                if ((mask & (1u << j)) && labels[j].get(en) == name) dup = true;
            if (dup) continue;
            if (!result.empty()) result += "/";
            result += name;
        }
        return result;
    };
    if (g.env_time) {
        const auto label = g.env_time <= 255 ? mask_names(env.times, g.env_time, false) : std::string{};
        add(label.empty() ? (en ? "Specific time" : "特定时段") : label);
    }
    if (g.env_weather) {
        const auto label = area && g.env_weather <= 31 ? mask_names(area->weather, g.env_weather, true) : std::string{};
        add(label.empty() ? (en ? "Specific weather" : "特定天气") : label);
    }
    if (g.env_tide && !g.tide)
        add(g.env_tide == 1 ? (en ? "High tide" : "涨潮") : (en ? "Low tide" : "退潮"));
    return out;
}

// The common archive and bilingual message banks already belong to load_index.
// Keep placement masks on the pop even when several pops use one yield table.
inline void load_materials(Index &index, const Bytes &common, const Bytes &gmk, const Bytes &cn, const Bytes &en,
                           const Table &collection, const Table &enemies, const Table &quest_drops,
                           const std::map<uint32_t, Text> &areas, const std::set<uint32_t> &torna,
                           const auto &resolve, const auto &condition) {
    Table indirect, skill, skills_cn, skills_en, types_cn, types_en;
    indirect.load(common, "FLD_CollectionTable");
    skill.load(common, "FLD_FieldSkillList");
    skills_cn.load(cn, "fld_fieldskilltxt");
    skills_en.load(en, "fld_fieldskilltxt");
    types_cn.load(cn, "fld_gmkname");
    types_en.load(en, "fld_gmkname");
    auto label = [](const Table &t, uint32_t msg) {
        return msg && msg >= t.first && msg - t.first < t.count ? plain(t.text(msg - t.first, "name")) : std::string{};
    };
    auto &items = index.materials;
    Bytes blob;
    for (const auto &[map, area] : areas) {
        const auto &res = index.resources.at(map);
        Table pop;
        if (!pop.load(gmk, res + "_FLD_CollectionPopList") ||
            !nav::read_archive_file("/gmk/" + res + "_collection.lvb", blob)) continue;
        const auto points = anchors(blob);
        for (uint32_t i = 0; i < pop.count; ++i) {
            const auto point = points.find(pop.text(i, "name"));
            if (point == points.end() || !valid(point->second)) continue;
            const auto ref = pop.number(i, "CollectionTable");
            if (ref && (ref < indirect.first || ref - indirect.first >= indirect.count)) continue;
            const auto &table = ref ? indirect : pop;
            const auto row = ref ? ref - indirect.first : i;
            GatheringSite site{};
            site.map = map;
            site.area = area;
            site.torna = torna.contains(map);
            site.row = pop.first + i;
            site.point = point->second;
            site.condition = pop.number(i, "Condition");
            condition(site.condition);
            site.time = pop.number(i, "POP_TIME");
            site.weather = pop.number(i, "popWeather");
            site.minimum = table.number(row, "randitmPopMin");
            site.maximum = table.number(row, "randitmPopMax");
            const auto category = table.number(row, "categoryName");
            const auto fs = table.number(row, "FSID");
            if (fs >= skill.first && fs - skill.first < skill.count) {
                const auto msg = skill.number(fs - skill.first, "Name");
                site.skill_id = fs;
                site.skill = {label(skills_cn, msg), label(skills_en, msg)};
            }
            if (category)
                site.type = {label(types_cn, category), label(types_en, category)};
            else if (!site.skill.cn.empty() || !site.skill.en.empty())
                site.type = site.skill;
            // The four native weights do not always total 100. Do not normalize
            // or present them as success rates, even on a single-item point.
            std::map<uint32_t, uint32_t> weights;
            for (int slot = 1; slot <= 4; ++slot) {
                auto key = "itm" + std::to_string(slot);
                const auto id = table.number(row, (key + "ID").c_str());
                const auto weight = table.number(row, (key + "Per").c_str());
                if (id && weight) weights[id] += weight;
            }
            for (const auto &[id, weight] : weights) {
                if (!items.contains(id)) {
                    ItemKind kind{};
                    Text name;
                    if (!resolve(id, kind, name)) continue;
                    auto &item = items[id];
                    item.name = std::move(name);
                    item.key = kind == ItemKind::KeyItem;
                }
                site.weight = weight;
                items[id].sites.push_back(site);
            }
        }
    }
    for (size_t i = 0; i < index.drops.size(); ++i) {
        const auto &d = index.drops[i];
        if (d.kind != ItemKind::Collectible && d.kind != ItemKind::KeyItem) continue;
        auto &item = items[d.itemId];
        item.name = d.name;
        item.key = d.kind == ItemKind::KeyItem;
        item.drop = i;
    }
    // Salvaging is a separate source. Union only positive collection branches,
    // never the chest/enemy branches or the materials consumed by exchanges.
    Table salvage, lottery, yields, point_cn, point_en;
    if (salvage.load(gmk, "FLD_SalvagePointList") && lottery.load(common, "FLD_SalvageTable") &&
        yields.load(common, "FLD_SalvageItemSet") && point_cn.load(cn, "fld_salvagepoint") &&
        point_en.load(en, "fld_salvagepoint")) {
        auto get = [](const Table &t, uint32_t id, const std::string &column) {
            return id && id >= t.first && id - t.first < t.count ? t.number(id - t.first, column.c_str()) : 0u;
        };
        for (const auto &[map, area] : areas) {
            if (!nav::read_archive_file("/gmk/" + index.resources.at(map) + "_salvage.lvb", blob)) continue;
            const auto points = anchors(blob);
            for (uint32_t i = 0; i < salvage.count; ++i) {
                const auto msg = salvage.number(i, "SalvagePointName");
                const auto it = points.find(salvage.text(i, "name"));
                if (!msg || it == points.end() || !valid(it->second)) continue;
                GatheringSite site{};
                site.row = salvage.first + i;
                site.map = map;
                site.area = area;
                site.torna = torna.contains(map);
                site.salvage = true;
                site.point = it->second;
                site.type = {label(point_cn, msg), label(point_en, msg)};
                site.condition = salvage.number(i, "Condition");
                condition(site.condition);
                std::set<uint32_t> ids;
                for (int b = 1; b <= 5; ++b) {
                    auto lot = salvage.number(i, ("SalvageTable" + std::to_string(b)).c_str());
                    for (int j = 1; lot && j <= 3; ++j) {
                        if (!get(lottery, lot, "ColleTablePercent" + std::to_string(j))) continue;
                        auto set = get(lottery, lot, "ColleTable" + std::to_string(j));
                        for (int k = 1; set && k <= 8; ++k) {
                            const auto col = "itm" + std::to_string(k);
                            const auto id = get(yields, set, col + "ID");
                            if (id && (get(yields, set, col + "Per") || get(yields, set, col + "Num")))
                                ids.insert(id);
                        }
                    }
                }
                for (const auto id : ids) {
                    ItemKind kind{};
                    Text name;
                    if (!resolve(id, kind, name) || kind != ItemKind::Collectible) continue;
                    auto &item = items[id];
                    item.name = std::move(name);
                    item.sites.push_back(site);
                }
            }
        }
    }
    Table cat_cn, cat_en;
    cat_cn.load(cn, "menu_collectionitemtype");
    cat_en.load(en, "menu_collectionitemtype");
    for (uint32_t i = 0; i < collection.count; ++i) {
        const auto id = collection.first + i;
        auto it = items.find(id);
        if (it == items.end()) {
            ItemKind kind{};
            Text name;
            if (!resolve(id, kind, name) || kind != ItemKind::Collectible || text_has_kana(name.cn)) continue;
            it = items.try_emplace(id).first;
            it->second.name = std::move(name);
        }
        const auto category = collection.number(i, "Category");
        if (category >= 4 && category <= 11)
            it->second.category = {label(cat_cn, category - 3), label(cat_en, category - 3)};
    }
    // Keep evidence of a quest drop even if the matching enemy has no field
    // placement. Never attach another version of that enemy by display name.
    for (uint32_t i = 0; i < enemies.count; ++i) {
        const auto id = enemies.number(i, "DropTableID2");
        if (!id || id < quest_drops.first || id - quest_drops.first >= quest_drops.count) continue;
        for (int j = 1; j <= 4; ++j) {
            const auto row = id - quest_drops.first;
            const auto key = std::to_string(j);
            auto it = items.find(quest_drops.number(row, ("ItemID" + key).c_str()));
            if (it != items.end() && quest_drops.number(row, ("DropProb" + key).c_str()))
                it->second.quest_drop = true;
        }
    }
    // Only named regular and mercenary missions. One reward may be listed
    // in both branches. References do not establish current quest availability.
    Table rewards;
    if (rewards.load(common, "FLD_QuestReward")) {
        auto read_rewards = [&](const char *list, const char *bank) {
            Table quests, qcn, qen;
            if (!quests.load(common, list) || !qcn.load(cn, bank) || !qen.load(en, bank)) return;
            for (uint32_t i = 0; i < quests.count; ++i) {
                const auto title = quests.number(i, "QuestTitle");
                if (!title) continue;
                std::set<uint32_t> seen;
                for (auto col : {"RewardSetA", "RewardSetB"}) {
                    const auto ref = quests.number(i, col);
                    if (!ref || ref < rewards.first || ref - rewards.first >= rewards.count) continue;
                    for (int j = 1; j <= 4; ++j) {
                        const auto key = std::to_string(j);
                        const auto row = ref - rewards.first;
                        const auto id = rewards.number(row, ("ItemID" + key).c_str());
                        if (!items.contains(id) || !rewards.number(row, ("ItemNumber" + key).c_str()) ||
                            !seen.insert(id).second) continue;
                        Text name{label(qcn, title), label(qen, title)};
                        if (!name.cn.empty() && !name.en.empty()) items.at(id).rewards.push_back(std::move(name));
                    }
                }
            }
        };
        read_rewards("FLD_QuestListNormal", "fld_quest_normal");
        read_rewards("FLD_QuestListNormalIra", "fld_quest_normal");
        read_rewards("FLD_QuestListMercenaries", "fld_quest_mercenaries");
    }
    Table shops, stock;
    if (shops.load(common, "MNU_ShopList") && stock.load(common, "MNU_ShopNormal")) {
        for (uint32_t i = 0; i < shops.count; ++i) {
            const auto id = shops.number(i, "TableID");
            if (shops.number(i, "ShopType") != 0 || id < stock.first || id - stock.first >= stock.count) continue;
            for (int j = 1; j <= 15; ++j) {
                auto col = j <= 10 ? "DefItem" + std::to_string(j) : "Addtem" + std::to_string(j - 10);
                auto it = items.find(stock.number(id - stock.first, col.c_str()));
                if (it != items.end()) (j <= 10 ? it->second.shop : it->second.extra) = true;
            }
        }
    }
    // Disambiguate same-named materials by campaign/placement instead of raw #ID.
    std::map<std::string, int> cn_counts, en_counts;
    for (const auto &[id, item] : items) {
        if (!item.name.cn.empty()) ++cn_counts[item.name.cn];
        if (!item.name.en.empty()) ++en_counts[item.name.en];
    }
    for (auto &[id, item] : items) {
        const bool dup = (!item.name.cn.empty() && cn_counts[item.name.cn] > 1) ||
                         (!item.name.en.empty() && en_counts[item.name.en] > 1);
        if (!dup) continue;
        bool has_main = false, has_torna = false;
        for (const auto &s : item.sites) (s.torna ? has_torna : has_main) = true;
        if (item.drop < index.drops.size())
            for (const auto &src : index.drops[item.drop].sources)
                (index.entries[src.entryIndex].torna ? has_torna : has_main) = true;
        if (has_torna && !has_main) item.tag = {"伊拉", "Torna"};
        else if (has_main && !has_torna) item.tag = {"本篇", "Main"};
        else if (!has_main && !has_torna) item.tag = {"未放置", "Unused"};
    }
}
} // namespace xc2::guide::world
