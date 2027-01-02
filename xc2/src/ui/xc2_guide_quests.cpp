// SPDX-License-Identifier: GPL-3.0-or-later
// F2 World Codex P4E: Side/Mini Quests, Blade Quests, Mercenary Missions, Torna Quests & Torna Community (Hitonowa).
#include "ui/xc2_guide_internal.h"
#include "ui/xc2_field_skills.h"
#include "xc2_nav_overlay.h"

namespace xc2::guide::detail {
namespace {

struct QuestLayout {
    Rect back, filter, clear, body;
    int capacity;
    float pitch;
    QuestLayout(Rect r, float s)
        : back{r.x, r.y, 100 * s, 34 * s},
          filter{r.x, r.y, 128 * s, 34 * s},
          clear{r.x + r.w - 128 * s, r.y, 128 * s, 34 * s},
          body{r.x, r.y + 42 * s, r.w, r.h - 78 * s},
          pitch(42 * s) {
        capacity = std::max(1, int(body.h / pitch));
    }
    Rect row(int i) const { return {body.x, body.y + i * pitch, body.w, pitch * .93f}; }
};

bool map_discovered_any(const world::Index &index, const codex::LiveProgressSnapshot &prog, uint32_t m) {
    if (!prog.in_game || !m) return false;
    const auto it = index.landmarks.find(m);
    if (it == index.landmarks.end()) return false;
    return std::any_of(it->second.begin(), it->second.end(),
                       [&](const auto &lm) { return prog.discovered(lm.row); });
}

int eval_qcond_story(const world::ShopCondition &c, const codex::LiveProgressSnapshot &prog) {
    if (!c.scen_min && !c.scen_max) return -1;
    if (!prog.valid || !prog.scenario_flag) return -1;
    const uint32_t sc = prog.scenario_flag;
    if ((sc >= 11000u) != (c.scen_min >= 11000u)) return -1;
    if (c.scen_min && sc < c.scen_min) return 0;
    if (c.scen_max && sc > c.scen_max) return 0;
    if (c.not_scen_min && sc >= c.not_scen_min && sc <= c.not_scen_max) return 0;
    return 1;
}

int eval_qcond_merc(const world::ShopCondition &c, const codex::LiveProgressSnapshot &prog) {
    if (!c.merc_rank_min && !c.merc_rank_max) return -1;
    const int r = prog.merc_group_rank();
    if (r < 0) return -1;
    if (c.merc_rank_min && uint32_t(r) < c.merc_rank_min) return 0;
    if (c.merc_rank_max && uint32_t(r) > c.merc_rank_max) return 0;
    return 1;
}

int eval_qcond_comm(const world::ShopCondition &c, const codex::LiveProgressSnapshot &prog) {
    if (!c.community_lv_min && !c.community_lv_max) return -1;
    const int lv = prog.torna_community_level();
    if (lv < 0) return -1;
    if (c.community_lv_min && uint32_t(lv) < c.community_lv_min) return 0;
    if (c.community_lv_max && uint32_t(lv) > c.community_lv_max) return 0;
    return 1;
}

int eval_qcond_quest(const world::ShopCondQuest &sq, const world::QuestCatalog &qc,
                     const codex::LiveProgressSnapshot &prog) {
    const auto *qe = qc.find(sq.quest_id, sq.is_torna);
    if (!qe || !qe->flag_prt) return -1;
    if (!prog.valid || prog.is_torna != qe->torna) return -1;
    const int st = prog.quest_flag_state(qe->flag_prt, qe->kind == world::QuestKind::Merc);
    if (st < 0) return -1;
    const uint32_t lo = sq.min_stage;
    const uint32_t hi = sq.max_stage ? sq.max_stage : 3u;
    return (uint32_t(st) >= lo && uint32_t(st) <= hi) ? 1 : 0;
}

int eval_qcond(const world::ShopCondition &c, const world::QuestCatalog &qc,
               const codex::LiveProgressSnapshot &prog) {
    std::vector<int> states;
    if (c.scen_min || c.scen_max) states.push_back(eval_qcond_story(c, prog));
    if (c.merc_rank_min || c.merc_rank_max) states.push_back(eval_qcond_merc(c, prog));
    if (c.community_lv_min || c.community_lv_max) states.push_back(eval_qcond_comm(c, prog));
    if (c.talk_id) {
        const int st = prog.talk_state(c.talk_id);
        states.push_back(st < 0 ? -1 : (st == 2 ? 1 : 0));
    }
    for (const auto &ci : c.items) {
        const int own = prog.precious_owned(ci.item_id);
        states.push_back(own < 0 ? -1 : (ci.count == 0u ? (own == 0 ? 1 : 0) : (own >= 1 ? 1 : 0)));
    }
    for (const auto &sq : c.quests) states.push_back(eval_qcond_quest(sq, qc, prog));
    if (c.has_party) states.push_back(-1);
    if (c.ach_set) states.push_back(-1);
    if (c.env_time || c.env_weather || c.env_tide) states.push_back(-1);
    if (c.has_flag || c.has_other) states.push_back(-1);
    if (states.empty()) return -1;
    if (c.any_of) {
        bool all_no = true;
        for (int v : states) {
            if (v == 1) return 1;
            if (v != 0) all_no = false;
        }
        return all_no ? 0 : -1;
    }
    bool all_yes = true;
    for (int v : states) {
        if (v == 0) return 0;
        if (v != 1) all_yes = false;
    }
    return all_yes ? 1 : -1;
}

const char *qstatus_tag(int v, bool en) {
    if (v == 1) return en ? "Met" : "已满足";
    if (v == 0) return en ? "Unmet" : "未满足";
    return en ? "Unverified" : "待确认";
}

std::string quest_state_text(int st, bool is_merc, bool en) {
    if (st < 0) return en ? "Unverified" : "待确认";
    if (st == 0) return is_merc ? (en ? "Not done" : "未完成") : (en ? "Not started" : "未接取");
    if (st == 1) return is_merc ? (en ? "Dispatched" : "派遣中") : (en ? "Active" : "进行中");
    if (st == 2) return en ? "Completed" : "已完成";
    return en ? "Completed (Route B)" : "已完成（分支 B）";
}

uint32_t quest_state_color(int st) {
    if (st == 1) return kCyan;
    if (st == 2 || st == 3) return kMint;
    if (st == 0) return kWhite;
    return kDim;
}

std::string format_time_mask(const world::EnvironmentIndex &env, uint32_t mask, bool en) {
    if (!mask || mask >= 255u) return {};
    std::string out;
    for (size_t i = 0; i < env.times.size(); ++i) {
        if (!(mask & (1u << i))) continue;
        const auto &nm = env.times[i].get(en);
        if (nm.empty()) continue;
        if (!out.empty()) out += "/";
        out += nm;
    }
    return out;
}

} // namespace

std::string WorldPanel::quest_cond_summary(const world::ShopCondition &c, bool en) const {
    const bool merc_open =
        free_view || (live_prog.valid && !live_prog.is_torna &&
                      (live_prog.chapter >= 4u || live_prog.merc_group_rank() >= 1));
    std::string out;
    auto add = [&](const std::string &s) {
        if (s.empty()) return;
        if (!out.empty()) out += c.any_of ? " / " : " · ";
        out += s;
    };
    if (c.community_lv_min)
        add((en ? "Community Lv." : "人和之力 Lv.") + std::to_string(c.community_lv_min) + (en ? "+" : " 起"));
    if (c.merc_rank_min)
        add((en ? "Merc Lv." : "佣兵团 Lv.") + std::to_string(c.merc_rank_min) + (en ? "+" : " 起"));
    if (c.scen_min) {
        if (c.scen_min >= 11000u) add(en ? "Torna story" : "伊拉主线进度");
        else add((en ? "Ch." : "第 ") + std::to_string(std::max(1u, c.scen_min / 1000u)) + (en ? "+" : " 章起"));
    }
    for (const auto &sq : c.quests) {
        const auto *qe = index.quests.find(sq.quest_id, sq.is_torna);
        const bool vis = free_view || (qe && quest_visible(*qe));
        add(vis && !sq.title.get(en).empty() ? sq.title.get(en) : (en ? "Locked quest" : "未解锁任务"));
    }
    for (const auto &ci : c.items) {
        const bool held = live_prog.precious_owned(ci.item_id) == 1 || live_prog.pouch_owned_count(ci.item_id) > 0;
        if (!free_view && ci.is_contract && !held && !merc_open) {
            add(en ? "Shop contract" : "商铺契约书");
        } else {
            add((ci.count == 0u ? (en ? "Without " : "未持有") : "") + ci.name.get(en));
        }
    }
    if (c.talk_id) {
        bool vis = free_view;
        if (!vis) {
            for (const auto &t : index.talks)
                if (t.id == c.talk_id && talk_visible(t)) { vis = true; break; }
        }
        add(vis && !c.talk_name.get(en).empty() ? c.talk_name.get(en) : (en ? "Locked Heart-to-Heart" : "未解锁牵绊对话"));
    }
    if (c.has_party) add(en ? "Party" : "队伍编成");
    if (c.ach_set) add(en ? "Affinity" : "牵绊环");
    if (c.env_time || c.env_weather || c.env_tide) add(en ? "Time/Env" : "环境时段");
    if (c.has_flag || c.has_other) add(en ? "Progress" : "进度条件");
    return out;
}

bool WorldPanel::quest_anchor_visible(const world::QuestAnchor &a) const {
    if (free_view) return true;
    if (!a.map) return false;
    if (live_prog.valid && live_prog.in_game) {
        if (a.torna != field.torna()) return false;
    } else if (live_prog.valid) {
        if (a.torna != live_prog.is_torna) return false;
    } else {
        return false;
    }
    const uint32_t sc = live_prog.scenario_flag;
    if (a.scen_min && sc && (sc >= 11000u) == a.torna && sc < a.scen_min) return false;
    return (map && a.map == map) || map_discovered_any(index, live_prog, a.map);
}

int WorldPanel::quest_live_state(const world::QuestEntry &q) const {
    if (!live_prog.valid || !q.flag_prt) return -1;
    if (live_prog.is_torna != q.torna) return -1;
    return live_prog.quest_flag_state(q.flag_prt, q.kind == world::QuestKind::Merc);
}

const world::QuestAnchor *WorldPanel::active_quest_anchor() const {
    if (quest_page.community_flag) {
        const auto *m = index.quests.find_community(quest_page.community_flag);
        if (!m || m->anchors.empty()) return nullptr;
        if (quest_page.anchor_manual && quest_page.anchor_idx < m->anchors.size() &&
            quest_anchor_visible(m->anchors[quest_page.anchor_idx]))
            return &m->anchors[quest_page.anchor_idx];
        const uint32_t sc = live_prog.valid ? live_prog.scenario_flag : 0u;
        const world::QuestAnchor *best = nullptr;
        int best_score = -1000;
        for (const auto &a : m->anchors) {
            if (!quest_anchor_visible(a)) continue;
            int score = 0;
            if (a.has_point) score += 30;
            if (map && a.map == map) score += 15;
            if (sc && sc >= 11000u) {
                const bool ok_min = !a.scen_min || sc >= a.scen_min;
                const bool ok_max = !a.scen_max || sc <= a.scen_max;
                score += (ok_min && ok_max) ? 25 : -25;
            }
            if (!best || score > best_score) { best = &a; best_score = score; }
        }
        return best;
    }
    if (!quest_page.quest_uid) return nullptr;
    const auto *q = index.quests.find_uid(quest_page.quest_uid);
    if (!q) return nullptr;
    const int st = quest_live_state(*q);
    // When quest is active and player hasn't manually cycled anchors, prefer current active stage's verified NPC anchor.
    if (st == 1 && !quest_page.anchor_manual) {
        for (const auto &stage : q->stages) {
            if (stage.flag_cld && live_prog.quest_flag_state(stage.flag_cld, false) == 1 &&
                stage.anchor && stage.anchor->has_point && quest_anchor_visible(*stage.anchor)) {
                return &*stage.anchor;
            }
        }
    }
    if (q->anchors.empty()) return nullptr;
    if (quest_page.anchor_manual && quest_page.anchor_idx < q->anchors.size() &&
        quest_anchor_visible(q->anchors[quest_page.anchor_idx]))
        return &q->anchors[quest_page.anchor_idx];
    const uint32_t sc = live_prog.valid ? live_prog.scenario_flag : 0u;
    const world::QuestAnchor *best = nullptr;
    int best_score = -1000;
    for (const auto &a : q->anchors) {
        if (!quest_anchor_visible(a)) continue;
        int score = 0;
        if (a.has_point) score += 30;
        if (map && a.map == map) score += 15;
        if (sc && (sc >= 11000u) == a.torna) {
            const bool ok_min = !a.scen_min || sc >= a.scen_min;
            const bool ok_max = !a.scen_max || sc <= a.scen_max;
            score += (ok_min && ok_max) ? 25 : -25;
        }
        if (!best || score > best_score) { best = &a; best_score = score; }
    }
    return best;
}

bool WorldPanel::quest_visible(const world::QuestEntry &q) const {
    if (free_view) return true;
    if (live_prog.valid && live_prog.in_game) {
        if (q.torna != field.torna()) return false;
    } else if (live_prog.valid) {
        if (q.torna != live_prog.is_torna) return false;
    } else {
        return false;
    }
    const int st = quest_live_state(q);
    if (st >= 1) return true; // Active or completed quests are always visible.
    const uint32_t sc = live_prog.scenario_flag;
    if (q.kind == world::QuestKind::Blade) {
        for (uint32_t bid : q.blade_ids)
            if (live_prog.owns_blade(bid)) return true;
        return false;
    }
    if (q.kind == world::QuestKind::Merc) {
        if (live_prog.chapter < 4u && live_prog.merc_group_rank() < 1) return false;
        if (q.unlock_cond) {
            if (auto cit = index.quests.conditions.find(q.unlock_cond); cit != index.quests.conditions.end()) {
                if (eval_qcond(cit->second, index.quests, live_prog) == 0) return false;
            }
        }
        return true;
    }
    // Side & Torna quests: check story min and area discovery.
    if (q.accept_scen_min && sc && (sc >= 11000u) == q.torna && sc < q.accept_scen_min) return false;
    if (q.zone_map && (q.zone_map == map || map_discovered_any(index, live_prog, q.zone_map))) return true;
    for (const auto &a : q.anchors) {
        if (a.map && (a.map == map || map_discovered_any(index, live_prog, a.map))) return true;
    }
    return false;
}

bool WorldPanel::community_visible(const world::CommunityMember &m) const {
    if (free_view) return true;
    if (!live_prog.valid || !live_prog.is_torna) return false;
    const int hs = live_prog.hitonowa_state(m.hitonowa_flag);
    if (hs == 1 || hs == 2 || hs == 3) return true;
    if (live_prog.npc_met_state(m.meet_flag) == 1) return true;
    // Allow Torna players to discover recruitable NPCs in already-reached areas (ma40a/ma41a).
    for (const auto &a : m.anchors) {
        if (a.map && (a.map == map || map_discovered_any(index, live_prog, a.map))) return true;
    }
    return false;
}

uint32_t WorldPanel::linked_quest() const {
    if (mode != 4 || affinity_cursor < 0 || size_t(affinity_cursor) >= links.size()) return 0;
    const auto &link = links[affinity_cursor];
    if (link.partner || link.row >= index.affinity.rows.size()) return 0;
    const auto &node = index.affinity.rows[link.row];
    const bool is_torna_bl = (node.blade >= 1127u && node.blade <= 1132u);
    for (const auto &g : node.gates) {
        if (!g.quest_id) continue;
        if (const auto *q = index.quests.find(g.quest_id, is_torna_bl)) {
            if (quest_visible(*q)) return q->uid;
        }
        // Fallback: check quests reverse-linked to this blade matching BladeQuest kind.
        if (g.kind == world::Requirement::BladeQuest) {
            for (const auto &[uid, q] : index.quests.quests) {
                if (q.kind == world::QuestKind::Blade &&
                    std::find(q.blade_ids.begin(), q.blade_ids.end(), node.blade) != q.blade_ids.end() &&
                    quest_visible(q)) {
                    return uid;
                }
            }
        }
    }
    return 0;
}

void WorldPanel::open_quest(uint32_t uid) {
    const auto *q = index.quests.find_uid(uid);
    if (!q || !quest_visible(*q)) return;
    save_page();
    mode = 9;
    const int flt = q->kind == world::QuestKind::Blade ? 1
                  : q->kind == world::QuestKind::Merc  ? 2
                  : q->kind == world::QuestKind::Torna ? 3 : 0;
    quest_page = {uid, 0, flt, 0, 0, false};
    quest_route = {};
    sync_studio_selection();
}

void WorldPanel::open_community(uint32_t hflag) {
    const auto *m = index.quests.find_community(hflag);
    if (!m || !community_visible(*m)) return;
    save_page();
    mode = 9;
    quest_page = {0, hflag, 4, 0, 0, false};
    quest_route = {};
    sync_studio_selection();
}

void WorldPanel::update_quest_route() {
    auto &r = quest_route;
    if (!loaded || (!quest_page.quest_uid && !quest_page.community_flag)) {
        r = {};
        return;
    }
    const auto *anc = active_quest_anchor();
    if (!anc || !anc->has_point || !anc->map || !index.resources.contains(anc->map) ||
        anc->torna != field.torna() || !map || !live_prog.in_game) {
        r = {};
        return;
    }
    Point p{};
    const bool here = map == anc->map && nav::field_position(map, p.x, p.y, p.z) && world::valid(p);
    if (r.visit != field.token || r.revision != seen_state_rev ||
        r.quest_uid != quest_page.quest_uid || r.community_flag != quest_page.community_flag ||
        r.pop_row != anc->pop_row || (here && (!r.origin || distance(p, *r.origin) > 4.f))) {
        r = {};
        r.visit = field.token;
        r.revision = seen_state_rev;
        r.quest_uid = quest_page.quest_uid;
        r.community_flag = quest_page.community_flag;
        r.pop_row = anc->pop_row;
        if (here) r.origin = p;
        std::vector<Point> starts;
        if (here) {
            r.starts.push_back(0);
            starts.push_back(p);
        }
        if (auto lit = index.landmarks.find(anc->map); lit != index.landmarks.end()) {
            for (const auto &lm : lit->second) {
                if (lm.row && lm.jump && lm.landing && live_prog.discovered(lm.row)) {
                    r.starts.push_back(lm.row);
                    starts.push_back(*lm.landing);
                }
            }
        }
        if (!starts.empty()) {
            r.ticket = nav::request_landmark(index.resources.at(anc->map), std::move(starts),
                                             {anc->point}, false, anc->map);
        }
        if (!r.ticket) r.checked = true;
    }
    if (!r.ticket) return;
    std::vector<nav::LandmarkEstimate> choices;
    bool stale = false;
    if (!nav::poll_landmarks(r.ticket, choices, &stale)) return;
    r.ticket = 0;
    if (stale) {
        r = {};
        return;
    }
    r.checked = true;
    if (auto pick = world::talk_approach(choices, r.starts, [&](auto row) { return live_prog.discovered(row); })) {
        r.landing = r.starts[pick->index];
        r.kind = pick->kind;
        r.length = pick->walk_len;
        r.action = pick->action_key;
        r.walk = !r.landing;
    }
}

void WorldPanel::route_quest() {
    const auto &r = quest_route;
    const auto session = saves::travel_session();
    if (!session || !map || (!quest_page.quest_uid && !quest_page.community_flag) ||
        saves::codex_field().token != field.token) return;
    const auto *anc = active_quest_anchor();
    std::string label_cn, label_en;
    if (quest_page.community_flag) {
        const auto *m = index.quests.find_community(quest_page.community_flag);
        if (!m || !community_visible(*m)) return;
        label_cn = m->name.cn;
        label_en = m->name.en;
    } else {
        const auto *q = index.quests.find_uid(quest_page.quest_uid);
        if (!q || !quest_visible(*q)) return;
        label_cn = q->title.cn;
        label_en = q->title.en;
    }
    if (!anc || !anc->has_point || !anc->map || anc->torna != field.torna() ||
        !index.resources.contains(anc->map)) {
        ui::push_toast(tr("目标坐标未定位", "Target location unverified"),
                       anc ? anc->area.get(ui::hub_english()) : "");
        return;
    }
    if (r.visit != field.token || r.revision != seen_state_rev ||
        r.quest_uid != quest_page.quest_uid || r.community_flag != quest_page.community_flag ||
        r.pop_row != anc->pop_row || !r.checked) {
        ui::push_toast(tr("正在核对路线，请稍候", "Checking route. Try again shortly."), "");
        return;
    }
    if (!r.landing) {
        if (map != anc->map || !nav::pin_world(field.token, index.resources.at(map),
                                               anc->point.x, anc->point.y, anc->point.z,
                                               label_cn, label_en)) {
            ui::push_toast(tr("暂时无法钉选该目标", "Cannot pin this target"), "");
            return;
        }
        if (journey.reservation) nav::cancel_world_reservation(journey.reservation);
        journey = {};
        ui::push_toast(quest_page.community_flag ? tr("已钉选人和之力 NPC", "Community NPC pinned")
                                                 : tr("已钉选任务目标位置", "Quest target pinned"),
                       ui::hub_english() ? label_en : label_cn);
        ui::close_quick_hub();
        return;
    }
    const auto latest = saves::codex_progress_snapshot();
    if (!latest.in_game || !latest.discovered(r.landing) || !index.landmarks.contains(anc->map)) return;
    for (const auto &lm : index.landmarks.at(anc->map)) {
        if (lm.row != r.landing || !lm.jump || !lm.landing) continue;
        if (journey.reservation) nav::cancel_world_reservation(journey.reservation);
        journey = {};
        journey.serial = ++travel_serial_seq;
        journey.session = session;
        journey.visit = field.token;
        journey.map = anc->map;
        journey.torna = anc->torna;
        journey.quest_uid = quest_page.quest_uid;
        journey.community_flag = quest_page.community_flag;
        journey.pop = anc->pop_row;
        journey.reservation = nav::reserve_world_pin("待抵达 · " + label_cn, "Pending · " + label_en);
        saves::TravelRequest req{};
        req.visit = field.token;
        req.serial = journey.serial;
        req.target_map = anc->map;
        req.landmark_row = lm.row;
        req.menu_group = lm.menuGroup;
        req.jump_id = lm.jump;
        req.msg_id = lm.msgId;
        req.auto_confirm = true;
        ui::push_toast(tr("请在原生地图确认旅行", "Confirm travel on the game map"),
                       lm.name.get(ui::hub_english()));
        ui::close_quick_hub();
        if (!saves::request_travel_target(req)) {
            nav::cancel_world_reservation(journey.reservation);
            journey = {};
        } else {
            quest_session = session;
            quest_session_uid = quest_page.quest_uid;
            quest_session_comm = quest_page.community_flag;
            talk_session = 0; talk_session_id = 0;
            material_session = 0; material_session_id = 0;
            shop_session = 0; shop_session_id = 0;
        }
        return;
    }
}

std::vector<WorldPanel::TalkLine> WorldPanel::quest_lines() const {
    const bool en = ui::hub_english();
    using A = TalkAction;
    std::vector<TalkLine> lines;
    auto add = [&](std::string text, A action = A::Info, size_t key = 0, uint32_t color = kWhite) {
        lines.push_back({std::move(text), action, key, color});
    };
    if (!loaded) {
        add(tr("正在整理任务与人和之力图鉴…", "Loading Quests & Community…"), A::Info, 0, kDim);
        return lines;
    }

    // Helper: route summary text for current active anchor.
    auto append_anchor_nav = [&](const world::QuestAnchor *anc, size_t anchor_count, bool is_comm) {
        if (anc && anc->has_point) {
            std::string dst;
            if (!anc->npc_name.get(en).empty()) dst = anc->npc_name.get(en) + " · ";
            if (!anc->area.get(en).empty()) dst += anc->area.get(en);
            if (auto tm = format_time_mask(index.environment, anc->time_mask, en); !tm.empty())
                dst += " · " + tm;
            std::string route_txt = dst;
            const auto &r = quest_route;
            const bool valid_r = r.visit == field.token && r.revision == seen_state_rev &&
                                 r.quest_uid == quest_page.quest_uid &&
                                 r.community_flag == quest_page.community_flag &&
                                 r.pop_row == anc->pop_row;
            bool can_pin = false;
            uint32_t rcol = kDim;
            if (!live_prog.in_game || !map) {
                route_txt += tr("（进入游戏后可导航）", " (available in-game)");
            } else if (anc->torna != field.torna()) {
                route_txt += tr("（当前篇章不同）", " (different campaign)");
                rcol = kAmber;
            } else if (valid_r && r.checked) {
                if (r.walk) {
                    route_txt += tr(" · 本图直达", " · Walk on current map");
                    if (r.length > 0.f) route_txt += " " + std::to_string(int(std::round(r.length))) + "m";
                    can_pin = true;
                    rcol = kCyan;
                } else if (r.landing && index.landmarks.contains(anc->map)) {
                    for (const auto &lm : index.landmarks.at(anc->map)) {
                        if (lm.row == r.landing) {
                            route_txt += tr(" · 传送至 ", " · Travel to ") + lm.name.get(en);
                            if (r.length > 0.f) route_txt += " " + std::to_string(int(std::round(r.length))) + "m";
                            break;
                        }
                    }
                    can_pin = true;
                    rcol = kCyan;
                } else {
                    route_txt += tr(" · 需在目标区域发现地标", " · Discover a landmark in target area");
                    rcol = kAmber;
                }
            } else {
                route_txt += tr(" · 核对路线中…", " · Checking route…");
            }
            add(std::move(route_txt), can_pin ? A::QuestPin : A::Info, 0, rcol);
            if (anchor_count > 1) {
                add(tr("切换位置点位（共 ", "Cycle placement (") + std::to_string(anchor_count) +
                        tr(" 处）", " locations)"),
                    A::QuestAnchorCycle, 0, kDim);
            }
        } else {
            add(is_comm ? tr("位置  ·  未找到该 NPC 坐标锚点", "Location  ·  No NPC anchor found")
                        : tr("位置  ·  无固定接取 NPC 坐标（见区域或菜单）",
                             "Location  ·  No fixed NPC anchor (check area or menu)"),
                A::Info, 0, kDim);
        }
    };

    // ---- 1. Torna Community Member Detail ----
    if (quest_page.community_flag) {
        const auto *m = index.quests.find_community(quest_page.community_flag);
        if (!m || !community_visible(*m)) {
            add(tr("当前进度下该人和之力成员不可见（开启自由鉴赏可查看）",
                   "This Community member is hidden by spoiler protection (toggle Free View)."),
                A::Info, 0, kDim);
            return lines;
        }
        const int hs = live_prog.hitonowa_state(m->hitonowa_flag);
        const int met = live_prog.npc_met_state(m->meet_flag);
        std::string status = tr("人和状态  ·  ", "Status  ·  ");
        uint32_t scol = kDim;
        if (hs == 1 || hs == 3) { status += tr("已加入人和之力", "Joined Community"); scol = kMint; }
        else if (hs == 2) { status += tr("暂时离开（人和之力 LOST）", "Temporarily left (Community LOST)"); scol = kAmber; }
        else if (hs == 0 && met == 1) { status += tr("已相遇 · 尚未结缘加入", "Met · Not yet joined"); scol = kCyan; }
        else if (hs == 0) { status += tr("未相遇", "Not yet met"); scol = kWhite; }
        else { status += tr("待确认（仅伊拉实机/存档可读）", "Unverified (Torna live/save only)"); }
        if (!m->job.get(en).empty()) status += "    ·    " + m->job.get(en);
        add(std::move(status), A::Info, 0, scol);

        size_t vis_anchors = 0;
        for (const auto &a : m->anchors)
            if (quest_anchor_visible(a)) ++vis_anchors;
        append_anchor_nav(active_quest_anchor(), vis_anchors, true);

        // Location progression (AreaNumber1..3 + MSGID1..3 + Condition1/2).
        bool hid_future_move = false;
        for (size_t i = 0; i < m->locations.size(); ++i) {
            const auto &loc = m->locations[i];
            int ok = -1;
            const world::ShopCondition *cond_ptr = nullptr;
            if (loc.cond_id) {
                if (auto cit = index.quests.conditions.find(loc.cond_id); cit != index.quests.conditions.end()) {
                    cond_ptr = &cit->second;
                    ok = eval_qcond(*cond_ptr, index.quests, live_prog);
                }
            }
            if (!free_view && i > 0 && ok != 1) {
                if (!hid_future_move) {
                    hid_future_move = true;
                    add(tr("阶段迁移  ·  后续剧情或支线推进后可能迁移（开启自由鉴赏可预览）",
                           "Moves to  ·  May relocate as story/quests progress (toggle Free View to preview)"),
                        A::Info, 0, kDim);
                }
                continue;
            }
            std::string row = (i == 0 ? tr("常驻地点  ·  ", "Primary location  ·  ")
                                      : tr("阶段迁移  ·  ", "Moves to  ·  ")) +
                              loc.area_name.get(en);
            if (!loc.landmark_name.get(en).empty()) row += " › " + loc.landmark_name.get(en);
            if (cond_ptr) {
                const auto brief = quest_cond_summary(*cond_ptr, en);
                if (!brief.empty()) row += " (" + brief + ")";
                row += " · " + std::string(qstatus_tag(ok, en));
            }
            add(std::move(row), A::Info, 0, kWhite);
        }

        // Linked Torna Quests (clickable!).
        if (!m->quest_uids.empty()) {
            add(tr("── 关联伊拉支线（按 A 查看任务详情） ──", "── Linked Torna Quests (A to inspect) ──"),
                A::Info, 0, kCyan);
            for (uint32_t quid : m->quest_uids) {
                const auto *q = index.quests.find_uid(quid);
                if (!q || !quest_visible(*q)) continue;
                const int qst = quest_live_state(*q);
                std::string row = tr("任务  ›  ", "Quest  ›  ") + q->title.get(en) +
                                  "    " + quest_state_text(qst, false, en);
                add(std::move(row), A::Quest, quid, quest_state_color(qst));
            }
        } else {
            add(tr("结缘方式  ·  无绑定支线记录（通常需满足进度/时段后直接对话结缘）",
                   "Recruitment  ·  No bound side quest (usually joins via direct talk/story progress)"),
                A::Info, 0, kDim);
        }

        if ((hs == 1 || hs == 3 || free_view) && !m->quote.get(en).empty()) {
            add(tr("结缘感言  ·  ", "Community note  ·  ") + m->quote.get(en), A::Info, 0, kGold);
        } else if (!m->quote.get(en).empty()) {
            add(tr("结缘感言  ·  加入人和之力后解锁", "Community note  ·  Unlocks upon joining"),
                A::Info, 0, kDim);
        }
        return lines;
    }

    // ---- 2. Quest / Merc Mission Detail ----
    if (quest_page.quest_uid) {
        const auto *q = index.quests.find_uid(quest_page.quest_uid);
        if (!q || !quest_visible(*q)) {
            add(tr("当前进度下该任务不可见（开启自由鉴赏可查看）",
                   "This quest is hidden by spoiler protection (toggle Free View)."),
                A::Info, 0, kDim);
            return lines;
        }
        const int st = quest_live_state(*q);
        const bool is_merc = (q->kind == world::QuestKind::Merc);
        std::string hdr = std::string(world::quest_kind_label(q->kind, en));
        if (q->is_story_sub) hdr += tr(" · 主线相关", " · Story");
        if (is_merc) hdr += q->repeatable ? tr(" · 可重复", " · Repeatable") : tr(" · 一次性", " · One-time");
        if (!q->zone_name.get(en).empty()) hdr += "  ·  " + q->zone_name.get(en);
        if (!q->client_name.get(en).empty()) hdr += tr("  ·  委托人 ", "  ·  Client ") + q->client_name.get(en);
        hdr += "    " + quest_state_text(st, is_merc, en);
        add(std::move(hdr), A::Info, 0, quest_state_color(st));

        // Navigation / Anchor for non-Merc quests (Merc missions are dispatched via Merc Menu).
        if (!is_merc) {
            size_t vis_anchors = 0;
            for (const auto &a : q->anchors)
                if (quest_anchor_visible(a)) ++vis_anchors;
            append_anchor_nav(active_quest_anchor(), vis_anchors, false);
        } else {
            std::string mmeta = tr("派遣方式  ·  佣兵团菜单派遣", "Dispatch  ·  Via Merc Group menu");
            if (q->duration_min) mmeta += tr("  ·  基础耗时 ", "  ·  Base time ") + std::to_string(q->duration_min) + tr(" 分钟", " min");
            add(std::move(mmeta), A::Info, 0, kCyan);
            if (q->unlock_cond) {
                if (auto cit = index.quests.conditions.find(q->unlock_cond); cit != index.quests.conditions.end()) {
                    const int ok = eval_qcond(cit->second, index.quests, live_prog);
                    const auto brief = quest_cond_summary(cit->second, en);
                    if (!brief.empty()) {
                        add(tr("解锁条件  ·  ", "Unlock  ·  ") + brief + "    " + qstatus_tag(ok, en),
                            A::Info, 0, ok == 1 ? kMint : ok == 0 ? kAmber : kDim);
                    }
                }
            }
            if (!q->merc_reqs.empty()) {
                std::string rtxt = tr("派遣编队要求  ·  ", "Blade requirements  ·  ");
                for (size_t i = 0; i < q->merc_reqs.size(); ++i) {
                    if (i) rtxt += "  /  ";
                    rtxt += q->merc_reqs[i].get(en);
                }
                add(std::move(rtxt), A::Info, 0, kWhite);
            }
        }

        // Accept conditions (when present on quest-giver NpcPop).
        if (!is_merc && (q->accept_cond || q->accept_scen_min || (q->accept_time && q->accept_time < 255u))) {
            std::string ac = tr("接取条件  ·  ", "Accept  ·  ");
            bool any = false;
            if (q->accept_scen_min) {
                ac += q->torna ? tr("伊拉主线进度", "Torna story")
                               : (tr("主线第 ", "Main Ch.") + std::to_string(std::max(1u, q->accept_scen_min / 1000u)) + tr(" 章起", "+"));
                any = true;
            }
            if (auto tm = format_time_mask(index.environment, q->accept_time, en); !tm.empty()) {
                if (any) ac += " · ";
                ac += tm;
                any = true;
            }
            if (q->accept_cond) {
                if (auto cit = index.quests.conditions.find(q->accept_cond); cit != index.quests.conditions.end()) {
                    const auto brief = quest_cond_summary(cit->second, en);
                    if (!brief.empty()) {
                        if (any) ac += " · ";
                        ac += brief + " (" + qstatus_tag(eval_qcond(cit->second, index.quests, live_prog), en) + ")";
                        any = true;
                    }
                }
            }
            if (any) add(std::move(ac), A::Info, 0, kDim);
        }

        if (!q->field_skill_names.empty()) {
            const auto report = field::analyze(index, live_prog);
            for (size_t i = 0; i < q->field_skill_names.size(); ++i) {
                std::string fs = tr("推荐技能  ·  ", "Suggested  ·  ") + q->field_skill_names[i].get(en);
                if (i < q->field_skill_ids.size()) fs += field::levels(report, q->field_skill_ids[i], en);
                add(std::move(fs), A::Info, 0, kDim);
            }
        }

        if (!q->summary.get(en).empty()) {
            add(tr("委托简介  ·  ", "Summary  ·  ") + q->summary.get(en), A::Info, 0, kWhite);
        }

        // Stages (strict spoiler protection: hide unreached stages unless free_view).
        if (!q->stages.empty()) {
            add(tr("── 任务阶段 ──", "── Quest Stages ──"), A::Info, 0, kCyan);
            int shown_stages = 0;
            for (size_t i = 0; i < q->stages.size(); ++i) {
                const auto &stage = q->stages[i];
                const int cst = (stage.flag_cld && live_prog.valid && live_prog.is_torna == q->torna)
                                    ? live_prog.quest_flag_state(stage.flag_cld, false) : -1;
                if (!free_view) {
                    if (st <= 0) continue;  // Not started or unverified: don't leak stage logs.
                    if (cst <= 0) continue; // Unreached, untaken branch, or unverified stage: hide.
                }
                ++shown_stages;
                std::string prefix = tr("阶段 ", "Step ") + std::to_string(i + 1);
                if (cst == 1) prefix += tr(" [当前]", " [Active]");
                else if (cst == 2 || cst == 3) prefix += tr(" [已完成]", " [Done]");
                std::string body;
                for (size_t li = 0; li < stage.logs.size(); ++li) {
                    if (li) body += " / ";
                    body += stage.logs[li].get(en);
                }
                if (body.empty()) body = tr("推进事件 / 条件判定", "Advance event / condition");
                add(prefix + "  ·  " + body, A::Info, 0, cst == 1 ? kCyan : (cst >= 2 ? kMint : kWhite));

                // Stage battle & collect cross-links.
                for (uint32_t cfg : stage.enemy_configs) {
                    for (size_t ei = 0; ei < index.entries.size(); ++ei) {
                        const auto &me = index.entries[ei];
                        if (me.config == cfg && me.torna == q->torna && monster_unlock(me).unlocked) {
                            add(tr("   ↳ 讨伐目标  ›  ", "   ↳ Battle target  ›  ") + me.name.get(en) +
                                    "  ·  " + me.area.get(en),
                                A::Monster, ei, kCyan);
                            break;
                        }
                    }
                }
                for (uint32_t mid : stage.material_ids) {
                    if (auto mit = index.materials.find(mid);
                        mit != index.materials.end() && material_visible(mit->second)) {
                        add(tr("   ↳ 收集素材  ›  ", "   ↳ Collect item  ›  ") + mit->second.name.get(en),
                            A::Material, mid, kCyan);
                    }
                }
            }
            if (!shown_stages) {
                add(st == 0 ? tr("未接取前已隐藏后续阶段内容（开启自由鉴赏可预览）",
                                 "Stages hidden until accepted (toggle Free View to preview)")
                            : tr("阶段进度待确认（开启自由鉴赏可查看全阶段）",
                                 "Stage progress unverified (toggle Free View for full list)"),
                    A::Info, 0, kDim);
            }
        }

        // Rewards & Reverse Links.
        if (q->reward_exp || q->reward_gold || q->reward_sp || q->reward_trust || q->reward_dev ||
            !q->reward_items.empty()) {
            add(tr("── 报酬与解锁 ──", "── Rewards & Unlocks ──"), A::Info, 0, kCyan);
            std::string nums;
            auto addn = [&](const std::string &s) { if (!nums.empty()) nums += "  ·  "; nums += s; };
            if (q->reward_gold) addn(std::to_string(q->reward_gold) + " G");
            if (q->reward_exp) addn("EXP " + std::to_string(q->reward_exp));
            if (q->reward_sp) addn("SP " + std::to_string(q->reward_sp));
            if (q->reward_trust) addn(tr("信赖度 ", "Trust ") + std::to_string(q->reward_trust));
            if (q->reward_dev) addn(tr("发展度 ", "Dev ") + std::to_string(q->reward_dev));
            if (!nums.empty()) add(std::move(nums), A::Info, 0, kGold);
            for (const auto &ri : q->reward_items) {
                std::string rrow = tr("道具奖励  ·  ", "Item  ·  ") + ri.name.get(en);
                if (ri.count > 1) rrow += " ×" + std::to_string(ri.count);
                A act = A::Info;
                size_t key = 0;
                if (ri.is_pouch && index.shops.pouch_items.contains(ri.item_id) &&
                    pouch_visible(index.shops.pouch_items.at(ri.item_id))) {
                    act = A::Pouch; key = ri.item_id;
                } else if (ri.is_chip && index.shops.chips.contains(ri.item_id) &&
                           chip_visible(index.shops.chips.at(ri.item_id))) {
                    act = A::Chip; key = ri.item_id;
                } else if (ri.is_material && index.materials.contains(ri.item_id) &&
                           material_visible(index.materials.at(ri.item_id))) {
                    act = A::Material; key = ri.item_id;
                }
                add(std::move(rrow), act, key, act != A::Info ? kCyan : kWhite);
            }
        }

        // Unlocked Shops (reverse link to 4D.2!).
        for (uint32_t sid : q->unlocked_shops) {
            auto sit = index.shops.shops.find(sid);
            if (sit == index.shops.shops.end() || !shop_visible(sit->second)) continue;
            add(tr("解锁商铺库存  ›  ", "Unlocks shop stock  ›  ") + sit->second.name.get(en) +
                    (!sit->second.area.get(en).empty() ? ("  ·  " + sit->second.area.get(en)) : ""),
                A::Shop, sid, kMint);
        }

        // Linked Blades & 4B Affinity Nodes.
        for (uint32_t bid : q->blade_ids) {
            for (size_t bi = 0; bi < index.showcase.blades.size(); ++bi) {
                const auto &b = index.showcase.blades[bi];
                if (b.id == bid && blade_unlock(b).unlocked) {
                    add(tr("关联异刃  ›  ", "Linked Blade  ›  ") + b.name.get(en), A::Blade, bid, kCyan);
                    break;
                }
            }
        }
        for (const auto &aref : q->affinity_blades) {
            bool vis = free_view;
            if (!vis) {
                for (const auto &b : index.showcase.blades)
                    if (b.id == aref.blade_id && blade_unlock(b).unlocked) vis = true;
            }
            if (vis) add(tr("牵绊环节点  ›  ", "Affinity node  ›  ") + aref.desc.get(en), A::Node, aref.row, kCyan);
        }

        // Linked Torna Community members.
        for (uint32_t hf : q->community_flags) {
            const auto *m = index.quests.find_community(hf);
            if (!m || !community_visible(*m)) continue;
            const int hs = live_prog.hitonowa_state(hf);
            std::string row = tr("人和之力成员  ›  ", "Community  ›  ") + m->name.get(en);
            if (!m->job.get(en).empty()) row += " · " + m->job.get(en);
            if (hs == 1 || hs == 3) row += tr("  [已加入]", "  [Joined]");
            else if (hs == 0) row += tr("  [未加入]", "  [Pending]");
            add(std::move(row), A::Community, hf, (hs == 1 || hs == 3) ? kMint : kCyan);
        }

        // Completion ending note (only when completed or free_view).
        if ((st == 2 || free_view) && !q->result_a.get(en).empty())
            add(tr("完成记录  ·  ", "Outcome  ·  ") + q->result_a.get(en), A::Info, 0, kDim);
        if ((st == 3 || free_view) && !q->result_b.get(en).empty() && q->result_b.cn != q->result_a.cn)
            add(tr("分支 B 记录  ·  ", "Route B  ·  ") + q->result_b.get(en), A::Info, 0, kDim);
        return lines;
    }

    // ---- 3. Top-level Directory (cached) ----
    if (quest_directory.visit == field.token && quest_directory.revision == seen_state_rev &&
        quest_directory.data == seen_data_rev && quest_directory.filter == quest_page.filter &&
        quest_directory.english == en && quest_directory.free == free_view) {
        return quest_directory.rows;
    }

    if (quest_page.filter == 4) {
        // Torna Community (Hitonowa) Directory — sorted so actionable recruits appear first!
        uint32_t joined_cnt = 0, met_cnt = 0;
        const bool can_read_hito = live_prog.valid && live_prog.is_torna;
        struct Item { int tier; uint32_t hf; const world::CommunityMember *m; int hs; int met; };
        std::vector<Item> items;
        for (const auto &[hf, m] : index.quests.community) {
            const int hs = live_prog.hitonowa_state(hf);
            const int met = live_prog.npc_met_state(m.meet_flag);
            if (hs == 1 || hs == 3) ++joined_cnt;
            else if (hs == 0 && met == 1) ++met_cnt;
            if (!community_visible(m)) continue;
            // Tier: 0=met not joined, 1=not met, 2=lost, 3=joined, 4=unverified
            int tier = 4;
            if (hs == 0 && met == 1) tier = 0;
            else if (hs == 0) tier = 1;
            else if (hs == 2) tier = 2;
            else if (hs == 1 || hs == 3) tier = 3;
            items.push_back({tier, hf, &m, hs, met});
        }
        const uint32_t total = static_cast<uint32_t>(index.quests.community.size());
        if (can_read_hito) {
            const int raw_lv = live_prog.torna_community_level();
            const uint32_t calc_lv = world::community_level_from_count(joined_cnt, index.quests.community_thresholds);
            const uint32_t lv = raw_lv >= 0 ? static_cast<uint32_t>(raw_lv) : calc_lv;
            std::string bar = tr("伊拉人和之力  ·  Lv.", "Torna Community  ·  Lv.") + std::to_string(lv) +
                              tr("  ·  已加入 ", "  ·  Joined ") + std::to_string(joined_cnt) + " / " + std::to_string(total);
            if (lv < 6u) {
                const uint32_t next_need = index.quests.community_thresholds[lv];
                if (next_need > joined_cnt) {
                    bar += tr("  ·  距 Lv.", "  ·  Need ") + std::to_string(lv + 1u) +
                           (en ? (" +" + std::to_string(next_need - joined_cnt)) : (" 还差 " + std::to_string(next_need - joined_cnt) + " 人"));
                }
            } else {
                bar += tr("  ·  已满级", "  ·  MAX");
            }
            if (met_cnt) bar += tr("  ·  已相遇待结缘 ", "  ·  Met pending ") + std::to_string(met_cnt);
            add(std::move(bar), A::Info, 0, kGold);
        } else {
            add(tr("伊拉人和之力（共 ", "Torna Community (") + std::to_string(total) +
                    tr(" 人 · 门槛 Lv.1–6：1/16/32/48/64/89 · 当前进度待确认）",
                       " members · Lv.1-6: 1/16/32/48/64/89 · Status unverified)"),
                A::Info, 0, kGold);
        }
        std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
            if (a.tier != b.tier) return a.tier < b.tier;
            return a.hf < b.hf;
        });
        for (const auto &it : items) {
            const auto &m = *it.m;
            std::string row = m.name.get(en);
            if (!m.job.get(en).empty()) row += "  ·  " + m.job.get(en);
            if (!m.locations.empty()) {
                row += "  ·  " + m.locations.front().area_name.get(en);
                if (!m.locations.front().landmark_name.get(en).empty())
                    row += " › " + m.locations.front().landmark_name.get(en);
            }
            if (!m.quest_uids.empty())
                row += tr("  ·  支线 ", "  ·  Quests ") + std::to_string(m.quest_uids.size());
            if (it.hs == 1 || it.hs == 3) row += tr("    已加入", "    Joined");
            else if (it.hs == 2) row += tr("    暂时离开", "    Lost");
            else if (it.hs == 0 && it.met == 1) row += tr("    已相遇·待结缘", "    Met · Pending");
            else if (it.hs == 0) row += tr("    未相遇", "    Unmet");
            else row += tr("    待确认", "    Unverified");
            const uint32_t col = (it.hs == 1 || it.hs == 3) ? kMint
                               : (it.hs == 0 && it.met == 1) ? kCyan
                               : it.hs == 2 ? kAmber
                               : it.hs == 0 ? kWhite : kDim;
            add(std::move(row), A::Community, it.hf, col);
        }
    } else {
        const world::QuestKind want = quest_page.filter == 1 ? world::QuestKind::Blade
                                    : quest_page.filter == 2 ? world::QuestKind::Merc
                                    : quest_page.filter == 3 ? world::QuestKind::Torna
                                                             : world::QuestKind::Side;
        struct QRow { int tier; uint32_t uid; const world::QuestEntry *q; int st; };
        std::vector<QRow> rows;
        for (const auto &[uid, q] : index.quests.quests) {
            if (q.kind != want || !quest_visible(q)) continue;
            const int st = quest_live_state(q);
            // Order: Active (0) -> Not started (1) -> Completed (2) -> Unverified (3)
            const int tier = st == 1 ? 0 : st == 0 ? 1 : (st == 2 || st == 3) ? 2 : 3;
            rows.push_back({tier, uid, &q, st});
        }
        std::stable_sort(rows.begin(), rows.end(), [](const QRow &a, const QRow &b) {
            if (a.tier != b.tier) return a.tier < b.tier;
            return a.q->id < b.q->id;
        });
        for (const auto &r : rows) {
            const auto &q = *r.q;
            std::string row = q.title.get(en);
            if (!q.zone_name.get(en).empty()) row += "  ·  " + q.zone_name.get(en);
            if (want == world::QuestKind::Blade && !q.blade_ids.empty()) {
                for (uint32_t bid : q.blade_ids) {
                    if (!free_view && !live_prog.owns_blade(bid)) continue;
                    bool matched = false;
                    for (const auto &b : index.showcase.blades) {
                        if (b.id == bid && (free_view || blade_unlock(b).unlocked)) {
                            row += "  ·  " + b.name.get(en);
                            matched = true;
                            break;
                        }
                    }
                    if (matched) break;
                }
            } else if (want == world::QuestKind::Merc) {
                if (q.duration_min) row += "  ·  " + std::to_string(q.duration_min) + tr("分", "m");
                if (!q.repeatable) row += tr("  [一次]", "  [Once]");
                if (!q.unlocked_shops.empty()) row += tr("  ·  解锁商铺", "  ·  Shop");
            } else if (want == world::QuestKind::Torna && !q.community_flags.empty()) {
                row += tr("  ·  人和 ", "  ·  Comm ") + std::to_string(q.community_flags.size());
            } else if (!q.client_name.get(en).empty()) {
                row += "  ·  " + q.client_name.get(en);
            }
            if (r.st >= 0) row += "    " + quest_state_text(r.st, want == world::QuestKind::Merc, en);
            add(std::move(row), A::Quest, r.uid, quest_state_color(r.st));
        }
    }

    if (lines.empty())
        add(tr("暂无可见任务或成员，可按 Y 切换分类或切换自由鉴赏",
               "No visible entries. Press Y to switch category or toggle Free View."));
    quest_directory = {field.token, seen_state_rev, seen_data_rev, quest_page.filter, en, free_view, lines};
    return lines;
}

bool WorldPanel::input_quests(const Event &e, Rect r, float s) {
    QuestLayout l(r, s);
    auto click = [&](Rect a) {
        return e.mouse_click && e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, a);
    };
    const bool in_detail = quest_page.quest_uid || quest_page.community_flag;
    if (e.cancel || (in_detail && click(l.back))) {
        if (!history.empty()) {
            restore_page();
            return true;
        }
        if (in_detail) {
            quest_page = {0, 0, quest_page.filter, 0, 0, false};
            quest_route = {};
            return true;
        }
        return false;
    }
    if (e.action_x || click(l.clear)) {
        if (nav::clear_collection_pin())
            ui::push_toast(tr("已取消导航", "Pin cleared"), "");
        return false;
    }
    if (!in_detail && (e.action_y || click(l.filter))) {
        quest_page.filter = (quest_page.filter + 1) % 5;
        quest_page.cursor = 0;
        return false;
    }
    const auto lines = quest_lines();
    const int n = int(lines.size());
    if (!n) return false;
    const int first = list_first(quest_page.cursor, n, l.capacity);
    quest_page.cursor = std::clamp(
        quest_page.cursor + int(e.down) - int(e.up) + (e.mouse_wheel_y < 0) - (e.mouse_wheel_y > 0) +
            (int(e.right) - int(e.left)) * l.capacity,
        0, n - 1);
    bool open = e.confirm;
    for (int i = 0; i < l.capacity && first + i < n; ++i) {
        if (click(l.row(i))) {
            quest_page.cursor = first + i;
            open = true;
        }
    }
    if (!open) return false;
    const auto &line = lines[quest_page.cursor];
    using A = TalkAction;
    if (line.action == A::Quest) open_quest(uint32_t(line.key));
    else if (line.action == A::Community) open_community(uint32_t(line.key));
    else if (line.action == A::Shop) open_shop(uint32_t(line.key));
    else if (line.action == A::Pouch) open_pouch(uint32_t(line.key));
    else if (line.action == A::Chip) open_chip(uint32_t(line.key));
    else if (line.action == A::Material) open_material(uint32_t(line.key));
    else if (line.action == A::Monster) jump_to_monster_entry(line.key);
    else if (line.action == A::Blade) {
        const uint32_t bid = uint32_t(line.key);
        for (size_t bi = 0; bi < index.showcase.blades.size(); ++bi) {
            if (index.showcase.blades[bi].id == bid && blade_unlock(index.showcase.blades[bi]).unlocked) {
                save_page();
                mode = 4;
                blade_role_filter = 0;
                blade_group_filter = -1;
                filter_blades();
                const auto vit = std::find(visible_blades.begin(), visible_blades.end(), bi);
                if (vit != visible_blades.end()) blade_selected = int(vit - visible_blades.begin());
                sync_studio_selection();
                break;
            }
        }
    } else if (line.action == A::Node) {
        if (line.key < index.affinity.rows.size()) {
            const uint32_t bid = index.affinity.rows[line.key].blade;
            const uint32_t canon = weapon_transmog::canonical_blade_id(bid);
            for (size_t bi = 0; bi < index.showcase.blades.size(); ++bi) {
                const auto &b = index.showcase.blades[bi];
                if ((b.id == bid || b.id == canon) && (free_view || blade_unlock(b).unlocked)) {
                    save_page();
                    mode = 4;
                    blade_role_filter = 0;
                    blade_group_filter = -1;
                    filter_blades();
                    const auto vit = std::find(visible_blades.begin(), visible_blades.end(), bi);
                    if (vit != visible_blades.end()) {
                        blade_selected = int(vit - visible_blades.begin());
                        affinity_cursor = 0;
                        build_links();
                        auto lit = std::find_if(links.begin(), links.end(),
                                                [&](const auto &lk) { return !lk.partner && lk.row == line.key; });
                        if (lit != links.end()) {
                            affinity_cursor = int(lit - links.begin());
                        } else {
                            affinity_cursor = -1;
                            links.clear();
                        }
                    }
                    sync_studio_selection();
                    break;
                }
            }
        }
    } else if (line.action == A::QuestPin) {
        route_quest();
    } else if (line.action == A::QuestAnchorCycle) {
        const std::vector<world::QuestAnchor> *ancs = nullptr;
        if (quest_page.community_flag) {
            if (auto *m = index.quests.find_community(quest_page.community_flag)) ancs = &m->anchors;
        } else if (quest_page.quest_uid) {
            if (auto *q = index.quests.find_uid(quest_page.quest_uid)) ancs = &q->anchors;
        }
        if (ancs && ancs->size() > 1) {
            size_t base_idx = quest_page.anchor_idx;
            if (!quest_page.anchor_manual) {
                if (const auto *cur = active_quest_anchor()) {
                    for (size_t i = 0; i < ancs->size(); ++i)
                        if (&(*ancs)[i] == cur) { base_idx = i; break; }
                }
            }
            for (size_t step = 1; step <= ancs->size(); ++step) {
                const size_t cand = (base_idx + step) % ancs->size();
                if (quest_anchor_visible((*ancs)[cand])) {
                    quest_page.anchor_idx = cand;
                    quest_page.anchor_manual = true;
                    quest_route = {};
                    break;
                }
            }
        }
    }
    return false;
}

void WorldPanel::draw_quests(const Canvas &c, Rect r, float alpha) const {
    const float s = c.scale;
    const bool en = ui::hub_english();
    QuestLayout l(r, s);
    const auto lines = quest_lines();
    const int n = int(lines.size());
    const int cursor = std::clamp(quest_page.cursor, 0, std::max(0, n - 1));
    const bool in_detail = quest_page.quest_uid || quest_page.community_flag;

    std::string heading = tr("任务与人和之力", "Quests & Community");
    if (quest_page.community_flag) {
        if (const auto *m = index.quests.find_community(quest_page.community_flag); m && community_visible(*m))
            heading = tr("人和之力  /  ", "Community  /  ") + m->name.get(en);
    } else if (quest_page.quest_uid) {
        if (const auto *q = index.quests.find_uid(quest_page.quest_uid); q && quest_visible(*q))
            heading = std::string(world::quest_kind_label(q->kind, en)) + "  /  " + q->title.get(en);
    }

    if (in_detail || !history.empty()) {
        ui::sdf::button(c, l.back, tr("返回  B", "Back  B"), false, alpha, 14);
    } else {
        const char *flabel = quest_page.filter == 1 ? tr("异刃任务  Y", "Blade  Y")
                           : quest_page.filter == 2 ? tr("佣兵团  Y", "Merc  Y")
                           : quest_page.filter == 3 ? tr("伊拉支线  Y", "Torna  Y")
                           : quest_page.filter == 4 ? tr("人和之力  Y", "Community  Y")
                                                    : tr("本篇支线  Y", "Side  Y");
        ui::sdf::button(c, l.filter, flabel, false, alpha, 14);
    }
    ui::sdf::button(c, l.clear, tr("取消导航  X", "Clear pin  X"), false, alpha, 13);
    ui::sdf::label(c, r.x + 134 * s, r.y + 5 * s, 18, kGold, heading, r.w - 272 * s);

    const int first = list_first(cursor, n, l.capacity);
    for (int j = 0; j < l.capacity && first + j < n; ++j) {
        const auto &line = lines[first + j];
        const auto box = l.row(j);
        const bool focus = first + j == cursor;
        if (line.action == TalkAction::QuestPin) {
            const float width = std::min(box.w, (en ? 228.f : 168.f) * s);
            const std::string label = quest_page.community_flag ? tr("导航至 NPC", "Navigate to NPC")
                                                                : tr("导航至目标", "Navigate to target");
            ui::sdf::button(c, {box.x, box.y, width, box.h}, focus ? "A   " + label : label, focus, alpha, 15);
            if (box.w > width + 24 * s)
                ui::sdf::label(c, box.x + width + 12 * s, box.y + 8 * s, 15, kCyan, line.text,
                               box.w - width - 18 * s);
            continue;
        }
        ui::sdf::box(c, box, focus, alpha);
        const bool linked = line.action != TalkAction::Info;
        ui::sdf::label(c, box.x + 14 * s, box.y + 8 * s, 15, focus ? kGold : line.color, line.text, box.w - 66 * s);
        if (linked)
            ui::sdf::label(c, box.x + box.w - 40 * s, box.y + 8 * s, 15, kCyan, focus ? "A" : "›", 36 * s);
    }

    const std::string footer =
        std::to_string(n ? cursor + 1 : 0) + " / " + std::to_string(n) +
        tr("    ↑↓ 选择    ←→ 翻页", "    Up/Down Select    Left/Right Page") +
        (!in_detail ? tr("    Y 切支线/异刃/佣兵团/伊拉/人和    A 查看", "    Y Filter    A Open")
         : n && lines[cursor].action == TalkAction::QuestPin ? tr("    A 导航至目标", "    A Navigate")
                                                             : tr("    A 查看关联    B 返回", "    A Open link    B Back"));
    ui::sdf::label(c, r.x, r.y + r.h - 26 * s, 14, kDim, footer, r.w);
}

} // namespace xc2::guide::detail
