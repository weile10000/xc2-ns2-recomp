// SPDX-License-Identifier: GPL-3.0-or-later
// F2 World Codex P4E: Main/Mini/Blade/Torna Quests, Mercenary Missions, and Torna Community (Hitonowa).
#pragma once

#include <deque>
#include <set>

namespace xc2::guide::world {

// Filter cut/untranslated JP debug quests (Hiragana U+3041..3096, Katakana letters U+30A1..30FA;
// intentionally excludes middle dot U+30FB and prolonged sound mark U+30FC).
inline bool quest_has_kana(const std::string &s) {
    return text_has_kana(s);
}

inline bool quest_is_placeholder(const std::string &s) {
    return s.empty() || shop_is_placeholder_text(s) || quest_has_kana(s);
}

inline const char *quest_kind_label(QuestKind k, bool en) {
    switch (k) {
    case QuestKind::Side:  return en ? "Side Quest"  : "本篇支线";
    case QuestKind::Blade: return en ? "Blade Quest" : "异刃任务";
    case QuestKind::Merc:  return en ? "Merc Mission": "佣兵团任务";
    case QuestKind::Torna: return en ? "Torna Quest" : "伊拉支线";
    }
    return en ? "Quest" : "任务";
}

inline Text community_area_text(uint8_t area_num) {
    switch (area_num) {
    case 1: return {"古拉（伊拉）", "Gormott (Torna)"};
    case 2: return {"伊拉王国", "Kingdom of Torna"};
    case 3: return {"王都阿莱塔", "Auresco"};
    default: return {};
    }
}

inline Text quest_element_text(uint32_t atr) {
    static constexpr std::array<std::pair<const char *, const char *>, 9> kElm{{
        {"", ""}, {"火", "Fire"}, {"水", "Water"}, {"风", "Wind"}, {"土", "Earth"},
        {"雷", "Electric"}, {"冰", "Ice"}, {"光", "Light"}, {"暗", "Dark"},
    }};
    if (atr >= 1u && atr < kElm.size()) return {kElm[atr].first, kElm[atr].second};
    return {};
}

// Compute Community Level (0..6) from registered member count & FLD_wildcardData thresholds (0x29b8a0).
inline uint32_t community_level_from_count(uint32_t count, const std::array<uint32_t, 6> &thresholds) {
    uint32_t lv = 0;
    for (size_t i = 0; i < thresholds.size(); ++i) {
        if (count >= thresholds[i]) lv = static_cast<uint32_t>(i + 1u);
    }
    return lv;
}

inline void load_quests(Index &index, const Bytes &common, const Bytes &gmk, const Bytes &cn, const Bytes &en,
                        const Table &maps_tbl, const std::map<uint32_t, Text> &areas,
                        const std::set<uint32_t> &torna) {
    auto &cat = index.quests;
    cat = {};

    Table q_norm, q_mini, q_blade, q_ira, q_merc, merc_m, hints_tbl, rew_tbl, wildcard_tbl;
    q_norm.load(common, "FLD_QuestListNormal");
    q_mini.load(common, "FLD_QuestListMini");
    q_blade.load(common, "FLD_QuestListBlade");
    q_ira.load(common, "FLD_QuestListNormalIra");
    q_merc.load(common, "FLD_QuestListMercenaries");
    merc_m.load(common, "FLD_MercenariesMission");
    hints_tbl.load(common, "FLD_QuestHints");
    rew_tbl.load(common, "FLD_QuestReward");
    wildcard_tbl.load(common, "FLD_wildcardData");

    Table qt_norm, qt_mini, qt_blade, qt_ira, qt_merc;
    qt_norm.load(common, "FLD_QuestTaskNormal");
    qt_mini.load(common, "FLD_QuestTaskMini");
    qt_blade.load(common, "FLD_QuestTaskBlade");
    qt_ira.load(common, "FLD_QuestTaskNormalIra");
    qt_merc.load(common, "FLD_QuestTaskMercenaries");

    Table qb_tbl, qc_tbl, qr_tbl, qtk_tbl, qg_tbl, qcd_tbl, req_bl, fs_tbl, wpn_type_tbl;
    qb_tbl.load(common, "FLD_QuestBattle");
    qc_tbl.load(common, "FLD_QuestCollect");
    qr_tbl.load(common, "FLD_QuestReach");
    qtk_tbl.load(common, "FLD_QuestTalk");
    qg_tbl.load(common, "FLD_QuestGimmick");
    qcd_tbl.load(common, "FLD_QuestCondition");
    req_bl.load(common, "FLD_RequestBlade");
    fs_tbl.load(common, "FLD_FieldSkillList");
    wpn_type_tbl.load(common, "ITM_PcWpnType");

    Table npc_rsc, cond_list, c_scen, c_quest, c_env, c_flag, c_item, c_pt, c_ach;
    Table chr_dr, chr_bl;
    npc_rsc.load(common, "RSC_NpcList");
    cond_list.load(common, "FLD_ConditionList");
    c_scen.load(common, "FLD_ConditionScenario");
    c_quest.load(common, "FLD_ConditionQuest");
    c_env.load(common, "FLD_ConditionEnv");
    c_flag.load(common, "FLD_ConditionFlag");
    c_item.load(common, "FLD_ConditionItem");
    c_pt.load(common, "FLD_ConditionPT");
    c_ach.load(common, "FLD_ConditionAchievement");
    chr_dr.load(common, "CHR_Dr");
    chr_bl.load(common, "CHR_Bl");

    Table fav_tbl, chip_tbl, equip_tbl, salv_tbl, info_tbl, tres_tbl, prec_tbl, prec_ira_tbl, crys_tbl, orb_tbl, orb_eq_tbl, coll_tbl;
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
    coll_tbl.load(common, "ITM_CollectionList");

    Table ms_qn[2], ms_qm[2], ms_qb[2], ms_qmc[2], ms_npc[2], ms_job[2], ms_res[2], ms_lm[2];
    Table ms_fs[2], ms_wt[2], ms_dr[2], ms_bl[2], ms_area[2];
    Table ms_fav[2], ms_chip[2], ms_eq[2], ms_salv[2], ms_info[2], ms_tres[2], ms_prec[2], ms_crys[2], ms_orb[2], ms_coll[2];
    auto load_pair = [&](Table (&pair)[2], const char *name) {
        pair[0].load(cn, name);
        pair[1].load(en, name);
    };
    load_pair(ms_qn, "fld_quest_normal");
    load_pair(ms_qm, "fld_quest_mini");
    load_pair(ms_qb, "fld_quest_blade");
    load_pair(ms_qmc, "fld_quest_mercenaries");
    load_pair(ms_npc, "fld_npcname");
    load_pair(ms_job, "fld_npcjobname");
    load_pair(ms_res, "fld_npcresult");
    load_pair(ms_lm, "fld_landmark");
    load_pair(ms_fs, "fld_fieldskilltxt");
    load_pair(ms_wt, "itm_pcwpntype");
    load_pair(ms_dr, "chr_dr_ms");
    load_pair(ms_bl, "chr_bl_ms");
    load_pair(ms_area, "fld_mapinfo");
    load_pair(ms_fav, "itm_favorite");
    load_pair(ms_chip, "itm_pcwpnchip_ms");
    load_pair(ms_eq, "itm_pcequip");
    load_pair(ms_salv, "itm_salvage");
    load_pair(ms_info, "itm_info");
    load_pair(ms_tres, "itm_tresure");
    load_pair(ms_prec, "itm_precious");
    load_pair(ms_crys, "itm_crystal");
    load_pair(ms_orb, "itm_orb");
    load_pair(ms_coll, "itm_collection");

    auto has = [](const Table &t, uint32_t id) { return id && t.count && id >= t.first && id - t.first < t.count; };
    auto num = [&](const Table &t, uint32_t id, const char *col) { return has(t, id) ? t.number(id - t.first, col) : 0u; };
    auto msg_text = [&](const Table (&pair)[2], uint32_t id) -> Text {
        auto get = [&](const Table &t) { return has(t, id) ? clean_msg_line(t.text(id - t.first, "name")) : std::string{}; };
        Text out{get(pair[0]), get(pair[1])};
        if (out.cn.empty()) out.cn = out.en;
        if (out.en.empty()) out.en = out.cn;
        return out;
    };
    auto push_unique_u32 = [](std::vector<uint32_t> &dst, uint32_t v) {
        if (!v) return;
        if (std::find(dst.begin(), dst.end(), v) == dst.end()) dst.push_back(v);
    };

    // Community level thresholds from FLD_wildcardData.valueU2 rows 76..80, 95 (verified 0x29b8a0).
    constexpr std::array<uint32_t, 6> kThreshRows{76u, 77u, 78u, 79u, 80u, 95u};
    for (size_t i = 0; i < kThreshRows.size(); ++i) {
        if (auto v = num(wildcard_tbl, kThreshRows[i], "valueU2"); v > 0u && v <= 100u)
            cat.community_thresholds[i] = v;
    }

    // Build map resource / area lookup (including all FLD_maplist rows).
    std::map<std::string, uint32_t> res_to_map;
    std::map<uint32_t, Text> all_areas = areas;
    std::set<uint32_t> all_torna = torna;
    for (const auto &[mid, res] : index.resources) res_to_map.emplace(res, mid);
    for (uint32_t i = 0; i < maps_tbl.count; ++i) {
        const uint32_t mid = maps_tbl.first + i;
        const auto res = maps_tbl.text(i, "resource");
        if (!res.empty() && !res_to_map.contains(res)) res_to_map.emplace(res, mid);
        if (!all_areas.contains(mid)) {
            const auto t = msg_text(ms_area, maps_tbl.number(i, "nameID"));
            if (!t.cn.empty()) all_areas.emplace(mid, t);
        }
        if (res.starts_with("ma40") || res.starts_with("ma41")) all_torna.insert(mid);
    }

    // Resolve item name + kind flags for reward display & cross-links.
    auto resolve_item = [&](uint32_t iid, QuestRewardItem &out) -> bool {
        out = {};
        out.item_id = iid;
        if (!iid) return false;
        auto chk = [&](const Table &t, const Table (&ms)[2]) -> bool {
            if (!has(t, iid)) return false;
            out.name = msg_text(ms, t.number(iid - t.first, "Name"));
            return !out.name.cn.empty();
        };
        if (chk(fav_tbl, ms_fav)) { out.is_pouch = true; return true; }
        if (chk(chip_tbl, ms_chip)) { out.is_chip = true; return true; }
        if (chk(coll_tbl, ms_coll)) { out.is_material = true; return true; }
        if (chk(equip_tbl, ms_eq)) return true;
        if (chk(salv_tbl, ms_salv)) return true;
        if (chk(info_tbl, ms_info)) return true;
        if (chk(tres_tbl, ms_tres)) return true;
        if (chk(prec_tbl, ms_prec) || chk(prec_ira_tbl, ms_prec)) {
            out.is_contract = out.name.cn.find("契约书") != std::string::npos ||
                              out.name.en.find("Contract") != std::string::npos;
            return true;
        }
        if (chk(crys_tbl, ms_crys)) return true;
        if (chk(orb_tbl, ms_orb) || chk(orb_eq_tbl, ms_orb)) return true;
        return false;
    };

    // Quick quest title lookup across all 5 tables (including Torna separation).
    auto lookup_q_title = [&](uint32_t qid, bool torna_ctx) -> Text {
        if (!qid) return {};
        auto from_tbl = [&](const Table &qt, const Table (&ms)[2]) -> Text {
            if (!has(qt, qid)) return {};
            const auto tid = num(qt, qid, "QuestTitle");
            if (tid) return msg_text(ms, tid);
            const auto prt = num(qt, qid, "PRTQuestID");
            if (prt && has(qt, prt)) return msg_text(ms, num(qt, prt, "QuestTitle"));
            return {};
        };
        if (torna_ctx) return from_tbl(q_ira, ms_qn);
        if (auto t = from_tbl(q_blade, ms_qb); !t.cn.empty()) return t;
        if (auto t = from_tbl(q_merc, ms_qmc); !t.cn.empty()) return t;
        if (auto t = from_tbl(q_mini, ms_qm); !t.cn.empty()) return t;
        return from_tbl(q_norm, ms_qn);
    };

    // Heart-to-Heart title map.
    std::map<uint32_t, Text> talk_titles;
    for (const auto &t : index.talks) talk_titles[t.id] = t.name;

    // Shared condition parser (mirrors 4D.2 ShopCondition + adds Torna Community Level flag 0x28c).
    auto parse_cond = [&](uint32_t cid, bool torna_ctx) {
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
                    sq.is_mini = (!torna_ctx && qid >= 1001u && qid <= 1999u);
                    sq.title = lookup_q_title(qid, torna_ctx);
                    if (quest_is_placeholder(sq.title.cn)) sq.title = {};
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
                    out.merc_rank_min = fmin;
                    out.merc_rank_max = fmax;
                } else if (ft == 4u && fid == 0x28cu) {
                    // Proved from 0x29b6b0 / 0x29b8a0: FlagType 4, FlagID 0x28c (652) is Torna Community Level.
                    out.community_lv_min = fmin;
                    out.community_lv_max = fmax;
                } else if (ft == 2u && fid > 0u && fid <= 100u && fmin == 2u && fmax == 2u) {
                    out.talk_id = fid;
                    if (auto tit = talk_titles.find(fid); tit != talk_titles.end()) out.talk_name = tit->second;
                } else {
                    out.has_flag = true;
                }
            } else if (ct == 5u && has(c_item, cv)) {
                const auto iid = num(c_item, cv, "ItemID");
                const auto cnt = num(c_item, cv, "Number");
                QuestRewardItem qi{};
                if (resolve_item(iid, qi)) {
                    ShopCondItem ci{};
                    ci.item_id = iid;
                    ci.count = cnt;
                    ci.name = std::move(qi.name);
                    ci.is_contract = qi.is_contract;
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
                    if (!pn.cn.empty()) {
                        bool dup = false;
                        for (const auto &v : out.party_names) if (v.cn == pn.cn) dup = true;
                        if (!dup) out.party_names.push_back(std::move(pn));
                    }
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

    // Index all *_FLD_NpcPop placements with verified /gmk/*_npc.lvb anchors.
    std::map<uint32_t, std::vector<QuestAnchor>> anchors_by_quest_main, anchors_by_quest_torna;
    std::map<uint32_t, std::vector<QuestAnchor>> anchors_by_npc;
    std::map<uint32_t, std::set<uint32_t>> torna_npc_pop_quests;
    Bytes blob;
    for (const auto &[res, mid] : res_to_map) {
        if (res.starts_with("ma90")) continue;
        Table npc_pop;
        if (!npc_pop.load(gmk, res + "_FLD_NpcPop")) continue;
        Objects anchors_map;
        bool anchors_loaded = false;
        const Text area = all_areas.contains(mid) ? all_areas.at(mid) : Text{};
        const bool is_torna_map = all_torna.contains(mid);
        for (uint32_t i = 0; i < npc_pop.count; ++i) {
            const auto nid = npc_pop.number(i, "NpcID");
            const auto qid = npc_pop.number(i, "QuestID");
            const bool is_hito = nid && has(npc_rsc, nid) && num(npc_rsc, nid, "HitonowaFlag") != 0u;
            if (!qid && !nid) continue;
            // Load LVB lazily only for maps that actually contain quest/NPC placements.
            if (!anchors_loaded) {
                anchors_loaded = true;
                if (nav::read_archive_file("/gmk/" + res + "_npc.lvb", blob))
                    anchors_map = objects(blob, false, nullptr, std::string_view("NPC\0", 4));
            }
            QuestAnchor a{};
            a.map = mid;
            a.pop_row = npc_pop.first + i;
            a.npc_id = nid;
            a.torna = is_torna_map;
            a.area = area;
            a.scen_min = npc_pop.number(i, "ScenarioFlagMin");
            a.scen_max = npc_pop.number(i, "ScenarioFlagMax");
            a.time_mask = npc_pop.number(i, "TimeRange");
            a.quest_flag = npc_pop.number(i, "QuestFlag");
            a.condition = npc_pop.number(i, "Condition");
            if (nid && has(npc_rsc, nid)) {
                a.npc_name = msg_text(ms_npc, num(npc_rsc, nid, "Name"));
                if (quest_is_placeholder(a.npc_name.cn)) a.npc_name = {};
            }
            const auto aname = npc_pop.text(i, "name");
            if (!aname.empty()) {
                if (auto oit = anchors_map.find(aname); oit != anchors_map.end() && valid(oit->second.origin)) {
                    a.has_point = true;
                    a.point = oit->second.origin;
                }
            }
            if (qid) {
                auto &dst = is_torna_map ? anchors_by_quest_torna[qid] : anchors_by_quest_main[qid];
                if (dst.size() < 8u) dst.push_back(a);
                if (is_torna_map && is_hito) torna_npc_pop_quests[nid].insert(qid);
            }
            if (nid && (is_hito || a.has_point)) {
                auto &ndst = anchors_by_npc[nid];
                // Keep distinct map/point anchors compactly (prefer anchored placements).
                bool near_dup = false;
                for (const auto &ex : ndst) {
                    if (ex.map == a.map && ex.has_point == a.has_point &&
                        (!a.has_point || (std::fabs(ex.point.x - a.point.x) < 1.f &&
                                          std::fabs(ex.point.z - a.point.z) < 1.f)) &&
                        ex.scen_min == a.scen_min && ex.scen_max == a.scen_max &&
                        ex.time_mask == a.time_mask && ex.condition == a.condition) {
                        near_dup = true;
                        break;
                    }
                }
                if (!near_dup && ndst.size() < 12u) ndst.push_back(a);
            }
        }
    }

    // Index FLD_MercenariesMission by QuestID.
    struct MercMeta { uint32_t merc_id{}, duration{}, category{}, unlock_cond{}; bool repeatable{}; };
    std::map<uint32_t, MercMeta> merc_by_quest;
    for (uint32_t i = 0; i < merc_m.count; ++i) {
        const auto qid = merc_m.number(i, "QuestID");
        if (!qid) continue;
        merc_by_quest[qid] = {
            merc_m.first + i,
            merc_m.number(i, "RequestPerformance"),
            merc_m.number(i, "Category"),
            merc_m.number(i, "AutoStart"),
            merc_m.number(i, "Repeatable") != 0u
        };
    }

    // Known monster CHR_EnArrange config IDs for stage battle cross-linking.
    std::set<uint32_t> valid_enemy_configs;
    for (const auto &e : index.entries) valid_enemy_configs.insert(e.config);

    // Format a FLD_RequestBlade row into clean bilingual requirement text.
    auto format_merc_req = [&](uint32_t rbid) -> Text {
        if (!has(req_bl, rbid)) return {};
        const uint32_t r = rbid - req_bl.first;
        const auto cnt = req_bl.number(r, "RequestNumber");
        if (!cnt) return {};
        std::string cns, ens;
        auto add = [&](const std::string &c, const std::string &e) {
            if (c.empty() && e.empty()) return;
            if (!cns.empty()) cns += " ";
            if (!ens.empty()) ens += " ";
            cns += c;
            ens += e;
        };
        const auto race = req_bl.number(r, "RequestRace");
        if (race == 1u) add("人型", "Humanoid");
        else if (race == 2u) add("动物型", "Animal");
        const auto gender = req_bl.number(r, "RequestGender");
        if (gender == 1u) add("男性型", "Male");
        else if (gender == 2u) add("女性型", "Female");
        const auto atr = req_bl.number(r, "RequestAtr");
        if (atr) {
            const auto et = quest_element_text(atr);
            if (!et.cn.empty()) add(et.cn + "属性", et.en);
        }
        const auto wcat = req_bl.number(r, "RequestCategory");
        if (wcat && has(wpn_type_tbl, wcat)) {
            const auto wn = msg_text(ms_wt, num(wpn_type_tbl, wcat, "Name"));
            if (!wn.cn.empty()) add(wn.cn, wn.en);
        }
        const auto fsid = req_bl.number(r, "RequestFSkill");
        const auto fslv = req_bl.number(r, "RequestFSLevel");
        if (fsid && has(fs_tbl, fsid)) {
            const auto fn = msg_text(ms_fs, num(fs_tbl, fsid, "Name"));
            if (!fn.cn.empty()) {
                const std::string lv = fslv ? (" Lv." + std::to_string(fslv)) : "";
                add(fn.cn + lv, fn.en + lv);
            }
        }
        if (cns.empty()) { cns = "任意异刃"; ens = "Any Blade"; }
        cns += " ×" + std::to_string(cnt);
        ens += " x" + std::to_string(cnt);
        return {std::move(cns), std::move(ens)};
    };

    // Generic loader for a FLD_QuestList* table + its matching FLD_QuestTask* table.
    auto load_quest_table = [&](const Table &qtbl, const Table &ttbl, const Table (&ms)[2],
                                QuestKind kind, bool is_torna, bool is_mini) {
        if (!qtbl.count) return;
        // Group children by PRTQuestID.
        std::map<uint32_t, std::vector<uint32_t>> children_by_root;
        for (uint32_t i = 0; i < qtbl.count; ++i) {
            const auto prt = qtbl.number(i, "PRTQuestID");
            if (prt) children_by_root[prt].push_back(qtbl.first + i);
        }
        for (uint32_t i = 0; i < qtbl.count; ++i) {
            const uint32_t id = qtbl.first + i;
            if (qtbl.number(i, "PRTQuestID") != 0u) continue;
            if (qtbl.number(i, "Visible") == 0u) continue;
            const auto title_id = qtbl.number(i, "QuestTitle");
            if (!title_id) continue;
            const Text title = msg_text(ms, title_id);
            if (quest_is_placeholder(title.cn)) continue;

            QuestEntry q{};
            q.uid = quest_uid(id, is_torna);
            q.id = id;
            q.kind = kind;
            q.torna = is_torna;
            q.is_mini = is_mini;
            q.is_story_sub = (qtbl.number(i, "QuestCategory") == 1u);
            q.flag_prt = qtbl.number(i, "FlagPRT");
            q.title = title;
            q.summary = msg_text(ms, qtbl.number(i, "Summary"));
            if (quest_has_kana(q.summary.cn)) continue;
            q.result_a = msg_text(ms, qtbl.number(i, "ResultA"));
            q.result_b = msg_text(ms, qtbl.number(i, "ResultB"));
            if (quest_has_kana(q.result_a.cn)) q.result_a = {};
            if (quest_has_kana(q.result_b.cn)) q.result_b = {};

            // Hints metadata (zone, client NPC, featured blades, recommended field skills).
            const auto hid = qtbl.number(i, "HintsID");
            if (has(hints_tbl, hid)) {
                const uint32_t hr = hid - hints_tbl.first;
                q.zone_map = hints_tbl.number(hr, "ZoneID");
                if (q.zone_map && all_areas.contains(q.zone_map)) q.zone_name = all_areas.at(q.zone_map);
                q.client_npc = hints_tbl.number(hr, "ClientNpc");
                for (int mc = 1; mc <= 4; ++mc) {
                    const auto cid = hints_tbl.number(hr, ("MainChar" + std::to_string(mc)).c_str());
                    if (cid && has(chr_bl, cid)) push_unique_u32(q.blade_ids, cid);
                }
                for (int fs = 1; fs <= 3; ++fs) {
                    const auto fsid = hints_tbl.number(hr, ("FSkillID" + std::to_string(fs)).c_str());
                    if (fsid && has(fs_tbl, fsid)) {
                        const auto fn = msg_text(ms_fs, num(fs_tbl, fsid, "Name"));
                        if (!fn.cn.empty()) {
                            q.field_skill_names.push_back(fn);
                            q.field_skill_ids.push_back(fsid);
                        }
                    }
                }
            }
            if (const auto tk = qtbl.number(i, "Talker"); tk && !q.client_npc) q.client_npc = tk;
            if (q.client_npc && has(npc_rsc, q.client_npc)) {
                q.client_name = msg_text(ms_npc, num(npc_rsc, q.client_npc, "Name"));
                if (quest_is_placeholder(q.client_name.cn)) q.client_name = {};
            }

            // Rewards (RewardSetA primary, append any unique items from RewardSetB).
            std::set<uint32_t> seen_rew_items;
            for (int rs = 0; rs < 2; ++rs) {
                const auto rid = qtbl.number(i, rs == 0 ? "RewardSetA" : "RewardSetB");
                if (!has(rew_tbl, rid)) continue;
                const uint32_t rr = rid - rew_tbl.first;
                if (rs == 0) {
                    q.reward_exp = rew_tbl.number(rr, "EXP");
                    q.reward_gold = rew_tbl.number(rr, "Gold");
                    q.reward_sp = rew_tbl.number(rr, "Sp");
                    q.reward_trust = rew_tbl.number(rr, "TrustPoint");
                    q.reward_dev = rew_tbl.number(rr, "DevelopPoint");
                }
                for (int j = 1; j <= 4; ++j) {
                    const auto js = std::to_string(j);
                    const auto iid = rew_tbl.number(rr, ("ItemID" + js).c_str());
                    const auto cnt = rew_tbl.number(rr, ("ItemNumber" + js).c_str());
                    if (!iid || !cnt || !seen_rew_items.insert(iid).second) continue;
                    QuestRewardItem ri{};
                    if (resolve_item(iid, ri)) {
                        ri.count = cnt;
                        cat.item_to_quests[iid].push_back(q.uid);
                        q.reward_items.push_back(std::move(ri));
                    }
                }
            }

            // Client / quest-giver anchors from *_FLD_NpcPop.
            const auto &q_anc_map = is_torna ? anchors_by_quest_torna : anchors_by_quest_main;
            if (auto ait = q_anc_map.find(id); ait != q_anc_map.end()) {
                q.anchors = ait->second;
            } else if (q.client_npc) {
                if (auto nit = anchors_by_npc.find(q.client_npc); nit != anchors_by_npc.end()) {
                    for (const auto &a : nit->second)
                        if (a.torna == is_torna) q.anchors.push_back(a);
                }
            }
            if (!q.anchors.empty()) {
                const auto &first_a = q.anchors.front();
                q.accept_cond = first_a.condition;
                q.accept_scen_min = first_a.scen_min;
                q.accept_scen_max = first_a.scen_max;
                q.accept_time = first_a.time_mask;
                if (q.accept_cond) parse_cond(q.accept_cond, is_torna);
                if (q.zone_name.cn.empty() && !first_a.area.cn.empty()) {
                    q.zone_map = first_a.map;
                    q.zone_name = first_a.area;
                }
                if (q.client_name.cn.empty() && !first_a.npc_name.cn.empty()) {
                    q.client_npc = first_a.npc_id;
                    q.client_name = first_a.npc_name;
                }
            }

            // Mercenary mission extras.
            if (kind == QuestKind::Merc) {
                if (auto mit = merc_by_quest.find(id); mit != merc_by_quest.end()) {
                    q.merc_id = mit->second.merc_id;
                    q.duration_min = mit->second.duration;
                    q.merc_category = mit->second.category;
                    q.repeatable = mit->second.repeatable;
                    q.unlock_cond = mit->second.unlock_cond;
                    if (q.unlock_cond) parse_cond(q.unlock_cond, false);
                }
                if (auto cit = children_by_root.find(id); cit != children_by_root.end()) {
                    for (uint32_t cid : cit->second) {
                        const auto pid = num(qtbl, cid, "PurposeID");
                        if (!has(ttbl, pid)) continue;
                        for (int s = 1; s <= 4; ++s) {
                            const auto ss = std::to_string(s);
                            if (num(ttbl, pid, ("TaskType" + ss).c_str()) != 9u) continue;
                            const auto rbid = num(ttbl, pid, ("TaskID" + ss).c_str());
                            if (auto rt = format_merc_req(rbid); !rt.cn.empty())
                                q.merc_reqs.push_back(std::move(rt));
                        }
                    }
                }
            } else {
                // Order child stages via BFS along NextQuestA/B from root, then append remaining children.
                std::vector<uint32_t> ordered;
                std::set<uint32_t> visited;
                std::deque<uint32_t> bfs;
                auto enqueue = [&](uint32_t cid) {
                    if (cid && cid < 30000u && has(qtbl, cid) && num(qtbl, cid, "PRTQuestID") == id &&
                        visited.insert(cid).second) {
                        bfs.push_back(cid);
                    }
                };
                enqueue(qtbl.number(i, "NextQuestA"));
                enqueue(qtbl.number(i, "NextQuestB"));
                while (!bfs.empty()) {
                    const uint32_t cid = bfs.front();
                    bfs.pop_front();
                    ordered.push_back(cid);
                    enqueue(num(qtbl, cid, "NextQuestA"));
                    enqueue(num(qtbl, cid, "NextQuestB"));
                }
                if (auto cit = children_by_root.find(id); cit != children_by_root.end()) {
                    for (uint32_t cid : cit->second)
                        if (visited.insert(cid).second) ordered.push_back(cid);
                }
                for (uint32_t cid : ordered) {
                    QuestStage st{};
                    st.id = cid;
                    st.flag_cld = num(qtbl, cid, "FlagCLD");
                    st.next_a = num(qtbl, cid, "NextQuestA");
                    st.next_b = num(qtbl, cid, "NextQuestB");
                    const auto pid = num(qtbl, cid, "PurposeID");
                    if (has(ttbl, pid)) {
                        for (int s = 1; s <= 4; ++s) {
                            const auto ss = std::to_string(s);
                            const auto log_id = num(ttbl, pid, ("TaskLog" + ss).c_str());
                            if (log_id) {
                                const auto lt = msg_text(ms, log_id);
                                if (!lt.cn.empty() && !quest_has_kana(lt.cn)) {
                                    bool dup = false;
                                    for (const auto &ex : st.logs) if (ex.cn == lt.cn) dup = true;
                                    if (!dup) st.logs.push_back(lt);
                                }
                            }
                            const auto tt = num(ttbl, pid, ("TaskType" + ss).c_str());
                            const auto tid = num(ttbl, pid, ("TaskID" + ss).c_str());
                            if (!tt || !tid) continue;
                            if (tt == 1u && has(qb_tbl, tid)) {
                                const auto eid = num(qb_tbl, tid, "EnemyID");
                                if (eid && valid_enemy_configs.contains(eid)) push_unique_u32(st.enemy_configs, eid);
                            } else if (tt == 3u && has(qc_tbl, tid)) {
                                const auto iid = num(qc_tbl, tid, "ItemID");
                                if (iid && index.materials.contains(iid)) push_unique_u32(st.material_ids, iid);
                                if (auto nid = num(qc_tbl, tid, "NpcID")) push_unique_u32(st.npc_ids, nid);
                                if (!st.map_id) st.map_id = num(qc_tbl, tid, "MapID");
                            } else if (tt == 5u && has(qr_tbl, tid)) {
                                if (!st.map_id) st.map_id = num(qr_tbl, tid, "MapID");
                            } else if (tt == 6u && has(qtk_tbl, tid)) {
                                if (auto nid = num(qtk_tbl, tid, "NpcID")) push_unique_u32(st.npc_ids, nid);
                                if (!st.map_id) st.map_id = num(qtk_tbl, tid, "MapID");
                            } else if (tt == 8u && has(qg_tbl, tid)) {
                                if (!st.map_id) st.map_id = num(qg_tbl, tid, "MapID");
                            } else if (tt == 10u && has(qcd_tbl, tid)) {
                                if (auto nid = num(qcd_tbl, tid, "NpcID")) push_unique_u32(st.npc_ids, nid);
                                if (!st.map_id) st.map_id = num(qcd_tbl, tid, "MapID");
                            }
                        }
                    }
                    // Resolve first verified stage NPC anchor matching campaign & map.
                    for (uint32_t nid : st.npc_ids) {
                        auto nit = anchors_by_npc.find(nid);
                        if (nit == anchors_by_npc.end()) continue;
                        for (const auto &a : nit->second) {
                            if (a.torna == is_torna && a.has_point && (!st.map_id || a.map == st.map_id)) {
                                st.anchor = a;
                                break;
                            }
                        }
                        if (st.anchor) break;
                    }
                    if (!st.logs.empty() || st.flag_cld || !st.enemy_configs.empty() ||
                        !st.material_ids.empty() || !st.npc_ids.empty()) {
                        q.stages.push_back(std::move(st));
                    }
                }
            }
            const uint32_t q_uid = q.uid;
            if (auto cit = children_by_root.find(id); cit != children_by_root.end()) {
                for (uint32_t cid : cit->second) {
                    cat.child_to_parent[quest_uid(cid, is_torna)] = q_uid;
                }
            }
            cat.quests.emplace(q_uid, std::move(q));
        }
    };

    load_quest_table(q_norm, qt_norm, ms_qn, QuestKind::Side, false, false);
    load_quest_table(q_mini, qt_mini, ms_qm, QuestKind::Side, false, true);
    load_quest_table(q_blade, qt_blade, ms_qb, QuestKind::Blade, false, false);
    load_quest_table(q_merc, qt_merc, ms_qmc, QuestKind::Merc, false, false);
    load_quest_table(q_ira, qt_ira, ms_qn, QuestKind::Torna, true, false);

    // Load Torna Community (Hitonowa): 89 unique HitonowaFlag members from RSC_NpcList.
    std::map<uint32_t, uint32_t> npc_to_hito;
    for (uint32_t i = 0; i < npc_rsc.count; ++i) {
        const uint32_t nid = npc_rsc.first + i;
        const uint32_t hf = npc_rsc.number(i, "HitonowaFlag");
        if (!hf) continue;
        npc_to_hito[nid] = hf;
        auto &m = cat.community[hf];
        if (!m.hitonowa_flag) {
            m.hitonowa_flag = hf;
            m.meet_flag = npc_rsc.number(i, "NpcMeetFlag");
            m.primary_npc = nid;
            m.name = msg_text(ms_npc, npc_rsc.number(i, "Name"));
            m.job = msg_text(ms_job, npc_rsc.number(i, "Job"));
            m.quote = msg_text(ms_res, npc_rsc.number(i, "result"));
            const uint32_t c1 = npc_rsc.number(i, "Condition1");
            const uint32_t c2 = npc_rsc.number(i, "Condition2");
            if (c1) parse_cond(c1, true);
            if (c2) parse_cond(c2, true);
            const std::array<uint32_t, 3> areas_n{
                npc_rsc.number(i, "AreaNumber1"),
                npc_rsc.number(i, "AreaNumber2"),
                npc_rsc.number(i, "AreaNumber3")
            };
            const std::array<uint32_t, 3> msgs{
                npc_rsc.number(i, "MSGID"),
                npc_rsc.number(i, "MSGID2"),
                npc_rsc.number(i, "MSGID3")
            };
            const std::array<uint32_t, 3> conds{0u, c1, c2};
            for (size_t s = 0; s < 3; ++s) {
                if (!areas_n[s] && !msgs[s]) continue;
                CommunityLocation loc{};
                loc.area_num = static_cast<uint8_t>(areas_n[s]);
                loc.area_name = community_area_text(loc.area_num);
                if (msgs[s]) loc.landmark_name = msg_text(ms_lm, msgs[s]);
                loc.cond_id = conds[s];
                m.locations.push_back(std::move(loc));
            }
        }
        push_unique_u32(m.npc_ids, nid);
        if (auto ait = anchors_by_npc.find(nid); ait != anchors_by_npc.end()) {
            for (const auto &a : ait->second) {
                if (!a.torna) continue;
                bool dup = false;
                for (const auto &ex : m.anchors) {
                    if (ex.map == a.map && ex.has_point == a.has_point &&
                        (!a.has_point || (std::fabs(ex.point.x - a.point.x) < 1.f &&
                                          std::fabs(ex.point.z - a.point.z) < 1.f)) &&
                        ex.scen_min == a.scen_min && ex.scen_max == a.scen_max) {
                        dup = true;
                        break;
                    }
                }
                if (!dup && m.anchors.size() < 12u) m.anchors.push_back(a);
            }
        }
    }

    // Bidirectional cross-link: Torna Community <-> Torna Quests.
    auto link_comm_quest = [&](uint32_t hf, uint32_t qid) {
        const uint32_t uid = quest_uid(qid, true);
        auto qit = cat.quests.find(uid);
        auto mit = cat.community.find(hf);
        if (qit == cat.quests.end() || mit == cat.community.end()) return;
        push_unique_u32(mit->second.quest_uids, uid);
        push_unique_u32(qit->second.community_flags, hf);
    };
    for (const auto &[uid, q] : cat.quests) {
        if (!q.torna) continue;
        if (q.client_npc)
            if (auto it = npc_to_hito.find(q.client_npc); it != npc_to_hito.end())
                link_comm_quest(it->second, q.id);
        for (const auto &st : q.stages)
            for (uint32_t nid : st.npc_ids)
                if (auto it = npc_to_hito.find(nid); it != npc_to_hito.end())
                    link_comm_quest(it->second, q.id);
    }
    for (const auto &[nid, qids] : torna_npc_pop_quests) {
        if (auto it = npc_to_hito.find(nid); it != npc_to_hito.end())
            for (uint32_t qid : qids) link_comm_quest(it->second, qid);
    }
    for (const auto &[hf, m] : cat.community) {
        for (const auto &loc : m.locations) {
            if (!loc.cond_id) continue;
            if (auto cit = cat.conditions.find(loc.cond_id); cit != cat.conditions.end())
                for (const auto &sq : cit->second.quests) link_comm_quest(hf, sq.quest_id);
        }
    }

    // Bidirectional cross-link: 4B Blade Affinity Chart <-> Quests.
    std::map<uint32_t, Text> blade_names;
    for (const auto &b : index.showcase.blades) blade_names[b.id] = b.name;
    for (size_t row_idx = 0; row_idx < index.affinity.rows.size(); ++row_idx) {
        const auto &node = index.affinity.rows[row_idx];
        const bool is_torna_blade = (node.blade >= 1127u && node.blade <= 1132u);
        for (const auto &g : node.gates) {
            if (!g.quest_id) continue;
            const auto *found_q = cat.find(g.quest_id, is_torna_blade);
            if (!found_q) continue;
            auto qit = cat.quests.find(found_q->uid);
            if (qit == cat.quests.end()) continue;
            push_unique_u32(qit->second.blade_ids, node.blade);
            const auto bn = blade_names.contains(node.blade) ? blade_names.at(node.blade) : Text{};
            if (!bn.cn.empty()) {
                Text desc{bn.cn + " · " + (!node.ability.cn.empty() ? node.ability.cn : "关键牵绊") + " Lv." + std::to_string(node.level),
                          bn.en + " · " + (!node.ability.en.empty() ? node.ability.en : "Key Affinity") + " Lv." + std::to_string(node.level)};
                bool dup = false;
                for (const auto &ex : qit->second.affinity_blades)
                    if (ex.blade_id == node.blade && ex.desc.cn == desc.cn) dup = true;
                if (!dup) qit->second.affinity_blades.push_back({node.blade, row_idx, std::move(desc)});
            }
        }
    }

    // Bidirectional cross-link: 4D.2 Shops (AddCondition contracts & quests) <-> Quests / Merc Missions.
    for (auto &[cid, sc] : index.shops.conditions) {
        for (auto &ci : sc.items) {
            if (auto it = cat.item_to_quests.find(ci.item_id); it != cat.item_to_quests.end()) {
                for (uint32_t uid : it->second) push_unique_u32(ci.quest_uids, uid);
            }
        }
    }
    for (const auto &[sid, sh] : index.shops.shops) {
        auto link_cond_shops = [&](uint32_t cond_id) {
            if (!cond_id) return;
            auto cit = index.shops.conditions.find(cond_id);
            if (cit == index.shops.conditions.end()) return;
            for (const auto &ci : cit->second.items)
                for (uint32_t uid : ci.quest_uids)
                    if (auto qit = cat.quests.find(uid); qit != cat.quests.end())
                        push_unique_u32(qit->second.unlocked_shops, sid);
            for (const auto &sq : cit->second.quests) {
                uint32_t rid = sq.quest_id;
                if (!cat.find(rid, sq.is_torna)) {
                    if (sq.is_torna && has(q_ira, rid)) { if (auto p = num(q_ira, rid, "PRTQuestID")) rid = p; }
                    else if (has(q_blade, rid)) { if (auto p = num(q_blade, rid, "PRTQuestID")) rid = p; }
                    else if (has(q_norm, rid)) { if (auto p = num(q_norm, rid, "PRTQuestID")) rid = p; }
                    else if (has(q_mini, rid)) { if (auto p = num(q_mini, rid, "PRTQuestID")) rid = p; }
                    else if (has(q_merc, rid)) { if (auto p = num(q_merc, rid, "PRTQuestID")) rid = p; }
                }
                if (auto qit = cat.quests.find(quest_uid(rid, sq.is_torna)); qit != cat.quests.end())
                    push_unique_u32(qit->second.unlocked_shops, sid);
            }
        };
        for (const auto &sl : sh.stock) link_cond_shops(sl.condition_id);
        for (const auto &cr : sh.crafts) link_cond_shops(cr.condition_id);
    }
}

} // namespace xc2::guide::world
