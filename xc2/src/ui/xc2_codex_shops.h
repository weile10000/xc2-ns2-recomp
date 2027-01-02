// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

namespace xc2::guide::world {

inline const char *shop_item_kind_label(ShopItemKind k, bool en) {
    switch (k) {
    case ShopItemKind::Pouch:     return en ? "Pouch"      : "收纳包";
    case ShopItemKind::Chip:      return en ? "Core Chip"  : "晶片";
    case ShopItemKind::Accessory: return en ? "Accessory"  : "饰品";
    case ShopItemKind::Cylinder:  return en ? "Cylinder"   : "气瓶";
    case ShopItemKind::Info:      return en ? "Info"       : "情报";
    case ShopItemKind::Treasure:  return en ? "Treasure"   : "宝物";
    case ShopItemKind::KeyItem:   return en ? "Key Item"   : "贵重品";
    case ShopItemKind::Crystal:   return en ? "Crystal"    : "核心水晶";
    case ShopItemKind::AuxCore:   return en ? "Aux Core"   : "辅助核心";
    default:                      return en ? "Item"       : "道具";
    }
}

// Native 0x35ed90: buy price = max(1, floor(base * (1 - discount[dev_lv - 1] * 0.01))).
// Development level discounts buy price only; never unlocks stock.
inline uint32_t shop_discounted_price(uint32_t base_price, const std::array<uint8_t, 5> &discounts, int dev_level) {
    if (!base_price || dev_level < 1 || dev_level > 5) return base_price;
    const uint8_t pct = discounts[static_cast<size_t>(dev_level - 1)];
    if (!pct) return base_price;
    const float base_f = static_cast<float>(base_price);
    const float adj = base_f + (base_f * static_cast<float>(pct)) * (-0.01f);
    const uint32_t res = adj > 1.f ? static_cast<uint32_t>(adj) : 1u;
    return res;
}

inline unsigned shop_mask_popcount(uint32_t mask) {
    unsigned n = 0;
    for (unsigned i = 0; i < 15u; ++i)
        if ((mask >> i) & 1u) ++n;
    return n;
}

inline bool shop_has_discount(const std::array<uint8_t, 5> &discounts) {
    for (auto d : discounts)
        if (d) return true;
    return false;
}

inline std::string format_shop_float(float v) {
    if (std::fabs(v - std::round(v)) < 0.005f) {
        char buf[32]{};
        std::snprintf(buf, sizeof buf, "%d", static_cast<int>(std::round(v)));
        return buf;
    }
    char buf[32]{};
    std::snprintf(buf, sizeof buf, "%.2f", v);
    std::string s(buf);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// Read BDAT v2 float column (type 8) directly from an already-decrypted ArchiveTable.
inline float bdat_read_float(const Table &t, uint32_t row, const char *col_name) {
    if (row >= t.count || t.bytes.size() < 0x20 || std::memcmp(t.bytes.data(), "BDAT", 4) != 0) return 0.f;
    const auto rd16 = [&](size_t off) -> uint16_t {
        uint16_t v = 0;
        std::memcpy(&v, t.bytes.data() + off, 2);
        return v;
    };
    const uint16_t stride = rd16(0x08);
    const uint16_t b_off  = rd16(0x0A);
    const uint16_t b_cnt  = rd16(0x0C);
    const uint16_t r_off  = rd16(0x0E);
    if (!stride || !b_cnt || b_cnt > 256u || static_cast<size_t>(b_off) + b_cnt * 2u > t.bytes.size()) return 0.f;
    const size_t col_len = std::strlen(col_name);
    for (uint16_t b = 0; b < b_cnt; ++b) {
        uint16_t e = rd16(b_off + b * 2u);
        for (int guard = 0; guard < 64 && e != 0 && static_cast<size_t>(e) + 6u <= t.bytes.size(); ++guard) {
            const uint16_t desc = rd16(e);
            const uint16_t nxt  = rd16(e + 2u);
            const uint16_t noff = rd16(e + 4u);
            if (noff < t.bytes.size() && static_cast<size_t>(desc) + 4u <= t.bytes.size()) {
                size_t nul = noff;
                while (nul < t.bytes.size() && t.bytes[nul] != 0) ++nul;
                if (nul - noff == col_len && std::memcmp(t.bytes.data() + noff, col_name, col_len) == 0) {
                    const uint8_t typ = t.bytes[desc + 1u];
                    const uint16_t voff = rd16(desc + 2u);
                    const size_t pos = static_cast<size_t>(r_off) + static_cast<size_t>(row) * stride + voff;
                    if (typ == 8u && pos + 4u <= t.bytes.size()) {
                        float v = 0.f;
                        std::memcpy(&v, t.bytes.data() + pos, 4);
                        return std::isfinite(v) ? v : 0.f;
                    }
                    return 0.f;
                }
            }
            e = nxt;
        }
    }
    return 0.f;
}

inline std::string format_pouch_buff_line(std::string tmpl, float param) {
    const std::string val = format_shop_float(param);
    constexpr std::string_view tag = "[ML:PouchParam ]";
    for (auto p = tmpl.find(tag); p != std::string::npos; p = tmpl.find(tag, p + val.size()))
        tmpl.replace(p, tag.size(), val);
    tmpl = clean_msg_line(std::move(tmpl));
    return tmpl;
}

inline bool shop_is_placeholder_text(const std::string &s) {
    return s.empty() || s.find("【ショップ名") != std::string::npos ||
           s.find("■削除予定") != std::string::npos || text_has_kana(s);
}

inline void load_shops(Index &index, const Bytes &common, const Bytes &gmk, const Bytes &cn, const Bytes &en,
                       const Table &maps_tbl, const std::map<uint32_t, Text> &areas, const std::set<uint32_t> &torna,
                       const auto &lookup_quest) {
    auto &cat = index.shops;
    cat = {};

    Table shop_list, shop_normal, shop_change, shop_task, shop_cat_tbl, special_shop;
    if (!shop_list.load(common, "MNU_ShopList") || !shop_normal.load(common, "MNU_ShopNormal")) return;
    shop_change.load(common, "MNU_ShopChange");
    shop_task.load(common, "MNU_ShopChangeTask");
    shop_cat_tbl.load(common, "MNU_ShopCategoryName");
    special_shop.load(common, "MNU_SpecialShop");

    Table fav_tbl, chip_tbl, equip_tbl, salv_tbl, info_tbl, tres_tbl, prec_tbl, prec_ira_tbl, crys_tbl, orb_tbl, orb_eq_tbl;
    fav_tbl.load(common, "ITM_FavoriteList");
    chip_tbl.load(common, "ITM_PcWpnChip");
    equip_tbl.load(common, "ITM_PcEquip");
    salv_tbl.load(common, "ITM_SalvageList");
    info_tbl.load(common, "ITM_InfoList");
    tres_tbl.load(common, "ITM_TresureList");
    prec_tbl.load(common, "ITM_PreciousList");
    prec_ira_tbl.load(common, "ITM_PreciousListIra");
    crys_tbl.load(common, "ITM_CrystalList");
    orb_tbl.load(common, "ITM_Orb");
    orb_eq_tbl.load(common, "ITM_OrbEquip");

    Table pbs_tbl, pb_tbl, npc_rsc, cond_list, c_scen, c_quest, c_env, c_flag, c_item, c_pt, c_ach;
    Table q_rew, q_merc, q_norm, q_norm_ira, q_blade, chr_dr, chr_bl;
    pbs_tbl.load(common, "BTL_PouchBuffSet");
    pb_tbl.load(common, "BTL_PouchBuff");
    npc_rsc.load(common, "RSC_NpcList");
    cond_list.load(common, "FLD_ConditionList");
    c_scen.load(common, "FLD_ConditionScenario");
    c_quest.load(common, "FLD_ConditionQuest");
    c_env.load(common, "FLD_ConditionEnv");
    c_flag.load(common, "FLD_ConditionFlag");
    c_item.load(common, "FLD_ConditionItem");
    c_pt.load(common, "FLD_ConditionPT");
    c_ach.load(common, "FLD_ConditionAchievement");
    q_rew.load(common, "FLD_QuestReward");
    q_merc.load(common, "FLD_QuestListMercenaries");
    q_norm.load(common, "FLD_QuestListNormal");
    q_norm_ira.load(common, "FLD_QuestListNormalIra");
    q_blade.load(common, "FLD_QuestListBlade");
    chr_dr.load(common, "CHR_Dr");
    chr_bl.load(common, "CHR_Bl");

    Table ms_shop[2], ms_scat[2], ms_dev[2], ms_npc[2], ms_fav[2], ms_favcat[2], ms_pb[2];
    Table ms_chip[2], ms_eq[2], ms_salv[2], ms_info[2], ms_tres[2], ms_prec[2], ms_crys[2], ms_orb[2];
    Table ms_merc[2], ms_qn[2], ms_qb[2], ms_dr[2], ms_bl[2], ms_area[2];
    auto load_pair = [&](Table (&pair)[2], const char *name) {
        pair[0].load(cn, name);
        pair[1].load(en, name);
    };
    load_pair(ms_shop, "fld_shopname");
    load_pair(ms_scat, "menu_shop_category");
    load_pair(ms_dev, "fld_developmentname");
    load_pair(ms_npc, "fld_npcname");
    load_pair(ms_fav, "itm_favorite");
    load_pair(ms_favcat, "menu_favorite_category");
    load_pair(ms_pb, "btl_pouchbuff_ms");
    load_pair(ms_chip, "itm_pcwpnchip_ms");
    load_pair(ms_eq, "itm_pcequip");
    load_pair(ms_salv, "itm_salvage");
    load_pair(ms_info, "itm_info");
    load_pair(ms_tres, "itm_tresure");
    load_pair(ms_prec, "itm_precious");
    load_pair(ms_crys, "itm_crystal");
    load_pair(ms_orb, "itm_orb");
    load_pair(ms_merc, "fld_quest_mercenaries");
    load_pair(ms_qn, "fld_quest_normal");
    load_pair(ms_qb, "fld_quest_blade");
    load_pair(ms_dr, "chr_dr_ms");
    load_pair(ms_bl, "chr_bl_ms");
    load_pair(ms_area, "fld_mapinfo");

    auto has = [](const Table &t, uint32_t id) { return id && t.count && id >= t.first && id - t.first < t.count; };
    auto num = [&](const Table &t, uint32_t id, const char *col) { return has(t, id) ? t.number(id - t.first, col) : 0u; };
    auto msg_text = [&](const Table (&pair)[2], uint32_t id) -> Text {
        auto get = [&](const Table &t) { return has(t, id) ? clean_msg_line(t.text(id - t.first, "name")) : std::string{}; };
        Text out{get(pair[0]), get(pair[1])};
        if (out.cn.empty()) out.cn = out.en;
        if (out.en.empty()) out.en = out.cn;
        return out;
    };
    auto msg_raw = [&](const Table (&pair)[2], uint32_t id) -> Text {
        auto get = [&](const Table &t) { return has(t, id) ? t.text(id - t.first, "name") : std::string{}; };
        Text out{get(pair[0]), get(pair[1])};
        if (out.cn.empty()) out.cn = out.en;
        if (out.en.empty()) out.en = out.cn;
        return out;
    };
    auto push_unique_text = [](std::vector<Text> &dst, Text t) {
        if (t.cn.empty() && t.en.empty()) return;
        for (const auto &v : dst)
            if (v.cn == t.cn && v.en == t.en) return;
        dst.push_back(std::move(t));
    };

    // Map -> development town (1..7) & area name lookup (including ma49c Challenge if present in FLD_maplist).
    std::map<uint32_t, uint8_t> map_dev_town;
    std::map<std::string, uint32_t> res_to_map;
    std::map<uint32_t, Text> all_areas = areas;
    std::set<uint32_t> all_torna = torna;
    for (const auto &[mid, res] : index.resources) res_to_map.emplace(res, mid);
    for (uint32_t i = 0; i < maps_tbl.count; ++i) {
        const uint32_t mid = maps_tbl.first + i;
        const auto res = maps_tbl.text(i, "resource");
        const auto zone = maps_tbl.number(i, "zone");
        if (zone >= 1u && zone <= 7u) map_dev_town[mid] = static_cast<uint8_t>(zone);
        if (!res.empty() && !res_to_map.contains(res)) {
            const auto name_id = maps_tbl.number(i, "nameID");
            const auto t = msg_text(ms_area, name_id);
            if (!t.cn.empty()) {
                res_to_map.emplace(res, mid);
                if (!all_areas.contains(mid)) all_areas.emplace(mid, t);
                if (res.starts_with("ma40") || res.starts_with("ma41")) all_torna.insert(mid);
            }
        }
    }

    // Shop icon -> category name.
    std::map<uint32_t, Text> icon_cats;
    for (uint32_t i = 0; i < shop_cat_tbl.count; ++i) {
        const auto icon = shop_cat_tbl.number(i, "icon_id");
        const auto nm = msg_text(ms_scat, shop_cat_tbl.number(i, "name"));
        if (icon && !nm.cn.empty()) icon_cats[icon] = nm;
    }

    // Special shops set (e.g. Ch.1 story tutorial shop 11).
    std::set<uint32_t> special_shop_ids;
    for (uint32_t i = 0; i < special_shop.count; ++i) {
        const auto sid = special_shop.number(i, "shop_id");
        if (sid) special_shop_ids.insert(sid);
    }

    // Item -> Mercenary Mission & Quest rewards (used to trace Contract sources + pouch/chip rewards).
    std::map<uint32_t, std::vector<Text>> item_merc_rewards, item_quest_rewards;
    auto index_rewards = [&](const Table &qtbl, const Table (&bank)[2], bool is_merc) {
        for (uint32_t i = 0; i < qtbl.count; ++i) {
            const auto title_id = qtbl.number(i, "QuestTitle");
            if (!title_id) continue;
            const auto title = msg_text(bank, title_id);
            if (shop_is_placeholder_text(title.cn)) continue;
            std::set<uint32_t> seen;
            for (const char *col : {"RewardSetA", "RewardSetB"}) {
                const auto rid = qtbl.number(i, col);
                if (!has(q_rew, rid)) continue;
                const uint32_t rrow = rid - q_rew.first;
                for (int j = 1; j <= 4; ++j) {
                    const auto key = std::to_string(j);
                    const auto iid = q_rew.number(rrow, ("ItemID" + key).c_str());
                    if (!iid || !q_rew.number(rrow, ("ItemNumber" + key).c_str()) || !seen.insert(iid).second) continue;
                    push_unique_text(is_merc ? item_merc_rewards[iid] : item_quest_rewards[iid], title);
                }
            }
        }
    };
    index_rewards(q_merc, ms_merc, true);
    index_rewards(q_norm, ms_qn, false);
    index_rewards(q_norm_ira, ms_qn, false);
    index_rewards(q_blade, ms_qb, false);

    // Unified item resolver for shop slots & conditions.
    auto resolve_shop_item = [&](uint32_t iid, bool is_torna_shop, ShopItemKind &kind, Text &name, uint32_t &price) -> bool {
        kind = ShopItemKind::Unknown;
        name = {};
        price = 0;
        if (!iid) return false;
        auto check = [&](const Table &t, const Table (&ms)[2], ShopItemKind k, bool chip_ira = false) -> bool {
            if (!has(t, iid)) return false;
            const uint32_t row = iid - t.first;
            kind = k;
            name = msg_text(ms, t.number(row, "Name"));
            price = t.number(row, "Price");
            if (chip_ira && is_torna_shop) {
                const auto pira = t.number(row, "PriceIra");
                if (pira) price = pira;
            }
            return !name.cn.empty() && !shop_is_placeholder_text(name.cn);
        };
        if (check(fav_tbl, ms_fav, ShopItemKind::Pouch)) return true;
        if (check(chip_tbl, ms_chip, ShopItemKind::Chip, true)) return true;
        if (check(equip_tbl, ms_eq, ShopItemKind::Accessory)) return true;
        if (check(salv_tbl, ms_salv, ShopItemKind::Cylinder)) return true;
        if (check(info_tbl, ms_info, ShopItemKind::Info)) return true;
        if (check(tres_tbl, ms_tres, ShopItemKind::Treasure)) return true;
        if (check(prec_tbl, ms_prec, ShopItemKind::KeyItem)) return true;
        if (check(prec_ira_tbl, ms_prec, ShopItemKind::KeyItem)) return true;
        if (check(crys_tbl, ms_crys, ShopItemKind::Crystal)) return true;
        if (check(orb_tbl, ms_orb, ShopItemKind::AuxCore)) return true;
        if (check(orb_eq_tbl, ms_orb, ShopItemKind::AuxCore)) return true;
        return false;
    };

    // Heart-to-Heart title map for FlagType 2 conditions.
    std::map<uint32_t, Text> talk_titles;
    for (const auto &t : index.talks) talk_titles[t.id] = t.name;

    // ShopCondition parser (cached by FLD_ConditionList ID).
    auto parse_shop_cond = [&](uint32_t cid, bool torna_ctx) {
        if (!cid || cat.conditions.contains(cid) || !has(cond_list, cid)) return;
        ShopCondition out{};
        out.any_of = num(cond_list, cid, "Premise") == 1u;
        for (int j = 1; j <= 8; ++j) {
            const auto suf = std::to_string(j);
            const auto ct = num(cond_list, cid, ("ConditionType" + suf).c_str());
            const auto cv = num(cond_list, cid, ("Condition" + suf).c_str());
            if (!ct && !cv) continue;
            if (ct == 1u && has(c_scen, cv)) {
                out.scen_min = num(c_scen, cv, "ScenarioMin");
                out.scen_max = num(c_scen, cv, "ScenarioMax");
                out.not_scen_min = num(c_scen, cv, "NotScenarioMin");
                out.not_scen_max = num(c_scen, cv, "NotScenarioMax");
            } else if (ct == 2u && has(c_quest, cv)) {
                for (int qk = 1; qk <= 2; ++qk) {
                    const auto qid = num(c_quest, cv, ("QuestFlag" + std::to_string(qk)).c_str());
                    if (!qid) continue;
                    ShopCondQuest sq{};
                    sq.quest_id = qid;
                    sq.min_stage = num(c_quest, cv, ("QuestFlagMin" + std::to_string(qk)).c_str());
                    sq.max_stage = num(c_quest, cv, ("QuestFlagMax" + std::to_string(qk)).c_str());
                    sq.is_torna = torna_ctx;
                    sq.is_blade = (!torna_ctx && has(q_blade, qid));
                    sq.is_mini = (qid >= 1001u && qid <= 1999u);
                    sq.title = lookup_quest(qid, torna_ctx);
                    if (shop_is_placeholder_text(sq.title.cn)) sq.title = {};
                    out.quests.push_back(std::move(sq));
                }
                if (num(c_quest, cv, "NotQuestFlag1") || num(c_quest, cv, "NotQuestFlag2")) out.has_other = true;
            } else if (ct == 3u && has(c_env, cv)) {
                out.env_time |= num(c_env, cv, "TimeRange");
                out.env_weather |= num(c_env, cv, "Weather");
                if (auto ch = num(c_env, cv, "CloudHeight")) out.env_tide = ch;
            } else if (ct == 4u && has(c_flag, cv)) {
                const auto ft = num(c_flag, cv, "FlagType");
                const auto fid = num(c_flag, cv, "FlagID");
                const auto fmin = num(c_flag, cv, "FlagMin");
                const auto fmax = num(c_flag, cv, "FlagMax");
                if (ft == 4u && fid == 2u) {
                    // Proved from 0x29e880: FlagType 4, FlagID 2 is Merc Group Rank (1..5).
                    out.merc_rank_min = fmin;
                    out.merc_rank_max = fmax;
                } else if (ft == 2u && fid > 0u && fid <= 100u && fmin == 2u && fmax == 2u) {
                    out.talk_id = fid;
                    if (auto tit = talk_titles.find(fid); tit != talk_titles.end()) out.talk_name = tit->second;
                } else {
                    out.has_flag = true;
                }
            } else if (ct == 5u && has(c_item, cv)) {
                const auto iid = num(c_item, cv, "ItemID");
                const auto cnt = num(c_item, cv, "Number");
                ShopItemKind ik{};
                Text iname;
                uint32_t iprice = 0;
                if (resolve_shop_item(iid, torna_ctx, ik, iname, iprice)) {
                    ShopCondItem ci{};
                    ci.item_id = iid;
                    ci.count = cnt;
                    ci.name = std::move(iname);
                    if (auto mit = item_merc_rewards.find(iid); mit != item_merc_rewards.end())
                        ci.merc_missions = mit->second;
                    if (auto qit = item_quest_rewards.find(iid); qit != item_quest_rewards.end())
                        ci.quests = qit->second;
                    ci.is_contract = !ci.merc_missions.empty() ||
                                     ci.name.cn.find("契约书") != std::string::npos ||
                                     ci.name.en.find("Contract") != std::string::npos;
                    out.items.push_back(std::move(ci));
                } else {
                    out.has_other = true;
                }
            } else if (ct == 6u && has(c_pt, cv)) {
                out.has_party = true;
                for (int pk = 1; pk <= 3; ++pk) {
                    const auto pc = num(c_pt, cv, ("PCID" + std::to_string(pk)).c_str());
                    if (!pc) continue;
                    Text pn;
                    if (has(chr_dr, pc)) pn = msg_text(ms_dr, num(chr_dr, pc, "Name"));
                    else if (has(chr_bl, pc)) pn = msg_text(ms_bl, num(chr_bl, pc, "Name"));
                    if (!pn.cn.empty()) push_unique_text(out.party_names, std::move(pn));
                }
            } else if (ct == 9u && has(c_ach, cv)) {
                out.ach_set = num(c_ach, cv, "AchievementSetID");
                out.ach_val = num(c_ach, cv, "Value");
            } else {
                out.has_other = true;
            }
        }
        cat.conditions.emplace(cid, std::move(out));
    };

    // Collect shopkeeper placements from *_FLD_NpcPop + /gmk/*_npc.lvb across all mapped resources.
    std::map<uint32_t, std::vector<ShopNpc>> npcs_by_shop;
    Bytes blob;
    for (const auto &[res, mid] : res_to_map) {
        Table npc_pop;
        if (!npc_pop.load(gmk, res + "_FLD_NpcPop")) continue;
        Objects anchors_map;
        bool anchors_loaded = false;
        const Text area = all_areas.contains(mid) ? all_areas.at(mid) : Text{};
        const bool is_torna_map = all_torna.contains(mid);
        const uint8_t map_dev = (!is_torna_map && map_dev_town.contains(mid)) ? map_dev_town.at(mid) : 0u;
        for (uint32_t i = 0; i < npc_pop.count; ++i) {
            const auto sid = npc_pop.number(i, "ShopID");
            if (!sid) continue;
            if (!anchors_loaded) {
                anchors_loaded = true;
                if (nav::read_archive_file("/gmk/" + res + "_npc.lvb", blob))
                    anchors_map = objects(blob, false, nullptr, std::string_view("NPC\0", 4));
            }
            ShopNpc sn{};
            sn.map = mid;
            sn.pop_row = npc_pop.first + i;
            sn.area = area;
            sn.torna = is_torna_map;
            sn.dev_town = map_dev;
            sn.scen_min = npc_pop.number(i, "ScenarioFlagMin");
            sn.scen_max = npc_pop.number(i, "ScenarioFlagMax");
            sn.quest_flag = npc_pop.number(i, "QuestFlag");
            sn.condition = npc_pop.number(i, "Condition");
            const auto nid = npc_pop.number(i, "NpcID");
            if (has(npc_rsc, nid)) sn.npc_name = msg_text(ms_npc, num(npc_rsc, nid, "Name"));
            const auto aname = npc_pop.text(i, "name");
            if (auto ait = anchors_map.find(aname); ait != anchors_map.end() && valid(ait->second.origin)) {
                sn.has_point = true;
                sn.point = ait->second.origin;
            }
            // Deduplicate identical clerk placements on the same map, preferring unconditional/widest row.
            auto &vec = npcs_by_shop[sid];
            bool merged = false;
            for (auto &ex : vec) {
                if (ex.map != sn.map || ex.npc_name.cn != sn.npc_name.cn) continue;
                const bool close = (!ex.has_point && !sn.has_point) ||
                                   (ex.has_point && sn.has_point &&
                                    std::hypot(ex.point.x - sn.point.x, ex.point.y - sn.point.y, ex.point.z - sn.point.z) < 4.f);
                if (!close) continue;
                const bool sn_simpler = (!sn.quest_flag && !sn.condition && (ex.quest_flag || ex.condition)) ||
                                        (sn.has_point && !ex.has_point);
                if (sn_simpler) ex = sn;
                else {
                    if (ex.scen_min && (!sn.scen_min || sn.scen_min < ex.scen_min)) ex.scen_min = sn.scen_min;
                    if (ex.scen_max && sn.scen_max > ex.scen_max) ex.scen_max = sn.scen_max;
                }
                merged = true;
                break;
            }
            if (!merged) vec.push_back(std::move(sn));
        }
    }

    // Load ShopType == 0 (regular shops) and ShopType == 1 (craft/exchange shops yielding Pouch/Chip items).
    for (uint32_t i = 0; i < shop_list.count; ++i) {
        const uint32_t sid = shop_list.first + i;
        const uint32_t stype = shop_list.number(i, "ShopType");
        const uint32_t tid = shop_list.number(i, "TableID");
        const Text sname = msg_text(ms_shop, shop_list.number(i, "Name"));
        if (shop_is_placeholder_text(sname.cn)) continue;

        ShopEntry sh{};
        sh.id = sid;
        sh.shop_type = static_cast<uint8_t>(stype);
        sh.icon_id = shop_list.number(i, "ShopIcon");
        sh.name = sname;
        sh.is_special = special_shop_ids.contains(sid);
        if (auto cit = icon_cats.find(sh.icon_id); cit != icon_cats.end()) {
            sh.category = cit->second;
        } else if (stype == 1u) {
            sh.category = {"手艺 / 交换", "Craft / Exchange"};
        } else {
            sh.category = {"杂货商铺", "Specialty Shop"};
        }
        for (int dk = 0; dk < 5; ++dk)
            sh.discounts[dk] = static_cast<uint8_t>(shop_list.number(i, ("Discount" + std::to_string(dk + 1)).c_str()));

        if (auto nit = npcs_by_shop.find(sid); nit != npcs_by_shop.end()) {
            sh.npcs = nit->second;
            // Prefer an anchored NPC as primary map/area.
            const ShopNpc *primary = &sh.npcs.front();
            for (const auto &n : sh.npcs)
                if (n.has_point) { primary = &n; break; }
            sh.map = primary->map;
            sh.area = primary->area;
            sh.torna = primary->torna;
            sh.dev_town = primary->dev_town;
            if (sh.dev_town >= 1u && sh.dev_town <= 7u)
                sh.dev_town_name = msg_text(ms_dev, sh.dev_town);
        }

        if (stype == 0u && has(shop_normal, tid)) {
            const uint32_t nrow = tid - shop_normal.first;
            uint32_t req_mask = 0;
            for (int k = 0; k < 10; ++k) {
                const auto iid = shop_normal.number(nrow, ("DefItem" + std::to_string(k + 1)).c_str());
                if (!iid) continue;
                req_mask |= (1u << k);
                ShopStockSlot slot{};
                slot.item_id = iid;
                slot.slot_bit = static_cast<uint8_t>(k);
                slot.is_add = false;
                if (resolve_shop_item(iid, sh.torna, slot.kind, slot.name, slot.price))
                    sh.stock.push_back(std::move(slot));
            }
            for (int k = 0; k < 5; ++k) {
                const auto ks = std::to_string(k + 1);
                const auto iid = shop_normal.number(nrow, ("Addtem" + ks).c_str());
                if (!iid) continue;
                const bool excluded = shop_normal.number(nrow, ("PrivilegeCheck" + ks).c_str()) != 0u;
                // Native 0x2a1e70: only Addtem slots with PrivilegeCheck == 0 belong to the deed mask.
                if (!excluded) req_mask |= (1u << (10 + k));
                const auto cid = shop_normal.number(nrow, ("AddCondition" + ks).c_str());
                parse_shop_cond(cid, sh.torna);
                ShopStockSlot slot{};
                slot.item_id = iid;
                slot.slot_bit = static_cast<uint8_t>(10 + k);
                slot.is_add = true;
                slot.deed_excluded = excluded;
                slot.condition_id = cid;
                if (resolve_shop_item(iid, sh.torna, slot.kind, slot.name, slot.price))
                    sh.stock.push_back(std::move(slot));
            }
            if (sh.stock.empty()) continue;

            const auto deed_id = shop_normal.number(nrow, "PrivilegeItem");
            const auto priv_flag = shop_normal.number(nrow, "PrivilegeFlag");
            if (deed_id && has(prec_tbl, deed_id)) {
                const uint32_t drow = deed_id - prec_tbl.first;
                sh.deed.item_id = deed_id;
                sh.deed.priv_flag = priv_flag;
                sh.deed.required_mask = req_mask;
                sh.deed.price = prec_tbl.number(drow, "Price");
                sh.deed.name = msg_text(ms_prec, prec_tbl.number(drow, "Name"));
                sh.deed.effect = msg_text(ms_prec, prec_tbl.number(drow, "Caption"));
            }
            cat.shops.emplace(sid, std::move(sh));
        } else if (stype == 1u && has(shop_change, tid)) {
            const uint32_t crow = tid - shop_change.first;
            auto add_task = [&](uint32_t task_id, bool is_add, uint32_t cid) {
                if (!has(shop_task, task_id)) return;
                const auto rew_id = num(shop_task, task_id, "Reward");
                if (!has(q_rew, rew_id)) return;
                const uint32_t rrow = rew_id - q_rew.first;
                const bool ira_craft = num(shop_task, task_id, "IraCraftIndex") != 0u;
                if (ira_craft) sh.torna = true;
                for (int j = 1; j <= 4; ++j) {
                    const auto iid = q_rew.number(rrow, ("ItemID" + std::to_string(j)).c_str());
                    if (!((iid >= 40001u && iid <= 40428u) || (iid >= 10001u && iid <= 10060u))) continue;
                    ShopCraftOutput out{};
                    out.item_id = iid;
                    out.is_add = is_add;
                    out.condition_id = cid;
                    uint32_t dummy_p = 0;
                    if (!resolve_shop_item(iid, sh.torna, out.kind, out.name, dummy_p)) continue;
                    if (cid) parse_shop_cond(cid, sh.torna);
                    bool dup = false;
                    for (const auto &ex : sh.crafts)
                        if (ex.item_id == out.item_id) { dup = true; break; }
                    if (!dup) sh.crafts.push_back(std::move(out));
                }
            };
            for (int k = 1; k <= 8; ++k)
                add_task(shop_change.number(crow, ("DefTaskSet" + std::to_string(k)).c_str()), false, 0);
            for (int k = 1; k <= 8; ++k) {
                const auto ks = std::to_string(k);
                add_task(shop_change.number(crow, ("AddTaskSet" + ks).c_str()), true,
                         shop_change.number(crow, ("AddCondition" + ks).c_str()));
            }
            if (!sh.crafts.empty()) {
                if (sh.torna && sh.area.cn.empty()) sh.area = {"伊拉营地", "Torna Camp"};
                cat.shops.emplace(sid, std::move(sh));
            }
        }
    }

    // Build Pouch Item index (ITM_FavoriteList).
    for (uint32_t i = 0; i < fav_tbl.count; ++i) {
        const uint32_t fid = fav_tbl.first + i;
        const Text nm = msg_text(ms_fav, fav_tbl.number(i, "Name"));
        if (nm.cn.empty() || shop_is_placeholder_text(nm.cn) || text_has_kana(nm.cn)) continue;
        PouchItemEntry p{};
        p.id = fid;
        p.name = nm;
        const auto c = fav_tbl.number(i, "Category");
        if (c >= 12u && c <= 23u) {
            p.cat_idx = static_cast<uint8_t>(c - 11u);
            p.category = msg_text(ms_favcat, p.cat_idx);
            cat.pouch_categories.try_emplace(c, p.category);
        }
        p.price = fav_tbl.number(i, "Price");
        p.duration_min = fav_tbl.number(i, "Time");
        p.max_hold = fav_tbl.number(i, "ValueMax");
        p.trust = fav_tbl.number(i, "TrustPoint");
        const auto type_id = fav_tbl.number(i, "Type");
        if (has(pbs_tbl, type_id)) {
            const uint32_t prow = type_id - pbs_tbl.first;
            for (int b = 1; b <= 3; ++b) {
                const auto bs = std::to_string(b);
                const auto bid = pbs_tbl.number(prow, ("PBuff" + bs).c_str());
                if (!has(pb_tbl, bid)) continue;
                const float param = bdat_read_float(pbs_tbl, prow, ("PBuffParam" + bs).c_str());
                const auto raw_tmpl = msg_raw(ms_pb, num(pb_tbl, bid, "Name"));
                const auto fcn = format_pouch_buff_line(raw_tmpl.cn, param);
                const auto fen = format_pouch_buff_line(raw_tmpl.en, param);
                if (!fcn.empty()) {
                    if (!p.effects.cn.empty()) p.effects.cn += " · ";
                    p.effects.cn += fcn;
                }
                if (!fen.empty()) {
                    if (!p.effects.en.empty()) p.effects.en += " · ";
                    p.effects.en += fen;
                }
            }
        }
        if (auto rit = item_quest_rewards.find(fid); rit != item_quest_rewards.end()) p.rewards = rit->second;
        if (auto mit = item_merc_rewards.find(fid); mit != item_merc_rewards.end())
            for (const auto &t : mit->second) push_unique_text(p.rewards, t);
        cat.pouch_items.emplace(fid, std::move(p));
    }

    // Build Core Chip index (ITM_PcWpnChip).
    std::map<uint32_t, size_t> drop_by_item;
    for (size_t i = 0; i < index.drops.size(); ++i)
        if (index.drops[i].kind == ItemKind::Chip) drop_by_item[index.drops[i].itemId] = i;

    for (uint32_t i = 0; i < chip_tbl.count; ++i) {
        const uint32_t cid = chip_tbl.first + i;
        const Text nm = msg_text(ms_chip, chip_tbl.number(i, "Name"));
        if (nm.cn.empty()) continue;
        ChipItemEntry ch{};
        ch.id = cid;
        ch.name = nm;
        ch.rank = static_cast<uint8_t>(chip_tbl.number(i, "Rank"));
        ch.price = chip_tbl.number(i, "Price");
        ch.price_ira = chip_tbl.number(i, "PriceIra");
        if (auto dit = drop_by_item.find(cid); dit != drop_by_item.end()) ch.drop_idx = dit->second;
        if (auto rit = item_quest_rewards.find(cid); rit != item_quest_rewards.end()) ch.rewards = rit->second;
        if (auto mit = item_merc_rewards.find(cid); mit != item_merc_rewards.end())
            for (const auto &t : mit->second) push_unique_text(ch.rewards, t);
        cat.chips.emplace(cid, std::move(ch));
    }

    // Reverse-link shops into pouch_items & chips.
    for (const auto &[sid, sh] : cat.shops) {
        for (size_t idx = 0; idx < sh.stock.size(); ++idx) {
            const auto &sl = sh.stock[idx];
            if (sl.kind == ShopItemKind::Pouch) {
                if (auto pit = cat.pouch_items.find(sl.item_id); pit != cat.pouch_items.end())
                    pit->second.sources.push_back({sid, sl.condition_id, idx, sl.is_add, false});
            } else if (sl.kind == ShopItemKind::Chip) {
                if (auto cit = cat.chips.find(sl.item_id); cit != cat.chips.end())
                    cit->second.shops.push_back({sid, sl.condition_id, idx, sl.is_add});
            }
        }
        for (size_t idx = 0; idx < sh.crafts.size(); ++idx) {
            const auto &cr = sh.crafts[idx];
            if (cr.kind == ShopItemKind::Pouch) {
                if (auto pit = cat.pouch_items.find(cr.item_id); pit != cat.pouch_items.end())
                    pit->second.sources.push_back({sid, cr.condition_id, idx, cr.is_add, true});
            }
        }
    }
}

} // namespace xc2::guide::world
