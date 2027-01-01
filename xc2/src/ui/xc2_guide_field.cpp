// SPDX-License-Identifier: GPL-3.0-or-later
// Battle lessons and the shared World Codex material browser.
#include "ui/xc2_guide_internal.h"
#include "ui/xc2_field_skills.h"
#include "xc2_nav_overlay.h"
#include "nxrt/log.h"
#include "nxrt/services.h"

#include <chrono>
#include <cstdio>

namespace xc2::guide::detail {

std::string language() {
    const auto choice = ui::hub_language.load();
    if (choice == ui::HubLanguage::English)
        return "gb";
    if (choice == ui::HubLanguage::Chinese)
        return "cn";
    using L = nxrt::services::Language;
    switch (nxrt::services::profile().language) {
    case L::Japanese:
        return "jp";
    case L::SimplifiedChinese:
        return "cn";
    case L::TraditionalChinese:
    case L::Chinese:
    case L::Taiwanese:
        return "tw";
    case L::Korean:
        return "kr";
    case L::French:
    case L::CanadianFrench:
        return "fr";
    case L::German:
        return "ge";
    case L::Italian:
        return "it";
    case L::Spanish:
    case L::LatinAmericanSpanish:
        return "sp";
    default:
        return "gb";
    }
}

void FieldGuidePanel::opened(bool value) {
    std::lock_guard guard(mu);
    active = value;
    if (!count())
        key.clear();
    reveal = ready = false;
    selected = page = 0;
}

void FieldGuidePanel::tick(float) {
    std::lock_guard guard(mu);
    if (!active)
        return;
    ready = false;
    const auto lang = language();
    const std::string wanted = "lessons";
    if (job.valid()) {
        if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        Editions result;
        try {
            result = job.get();
        } catch (const std::exception &error) {
            NXLOG_W("guide", "archive task failed: %s", error.what());
        }
        if (pending == wanted) {
            editions = std::move(result);
            edition.clear();
            book = {};
            key = pending;
            selected = page = 0;
        }
    }
    if (key != wanted) {
        pending = wanted;
        try {
            job = std::async(std::launch::async, [lang] {
                Editions result;
                for (const auto &code : {lang, std::string("cn"), std::string("gb")})
                    if (!result.contains(code))
                        result.emplace(code, load_lessons(code));
                return result;
            });
        } catch (const std::exception &error) {
            NXLOG_W("guide", "cannot start worker: %s", error.what());
            book = {};
            editions.clear();
            edition.clear();
            key = wanted;
        }
        return;
    }
    if (edition != lang) {
        if (!edition.empty())
            editions[edition] = std::move(book);
        book = std::move(editions[lang]);
        edition = lang;
        selected = std::clamp(selected, 0, std::max(0, count() - 1));
        page = count() ? std::clamp(page, 0, pages() - 1) : 0;
        NXLOG_I("guide", "show %s/%s (%d entries)", lang.c_str(), key.c_str(), count());
    }
    ready = true;
}

bool FieldGuidePanel::input(const Event &e, Rect r, float s) {
    std::lock_guard guard(mu);
    if (!active)
        return false;
    Layout l(r, s);
    auto clicked = [&](Rect a) {
        return e.mouse_click && e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, a);
    };
    if (!ready || !count())
        return false;
    if (!reveal) {
        if (e.confirm || clicked(l.action))
            reveal = true;
        return false;
    }
    if (e.cancel) {
        reveal = false;
        return true;
    }
    int choice = selected;
    const bool detail_wheel = e.mouse_in_safe && e.mouse_x >= l.detail.x;
    const int wheel = (e.mouse_wheel_y < 0) - (e.mouse_wheel_y > 0);
    choice += int(e.down) - int(e.up) + (detail_wheel ? 0 : wheel);
    for (int j = 0; j < l.visible && first(l) + j < count(); ++j)
        if (clicked(l.row(j)))
            choice = first(l) + j;
    choice = std::clamp(choice, 0, count() - 1);
    if (choice != selected) {
        selected = choice;
        page = 0;
    }
    const int delta =
        int(e.right || clicked(l.next)) - int(e.left || clicked(l.prev)) + (detail_wheel ? wheel : 0);
    page = std::clamp(page + delta, 0, pages() - 1);
    if (e.confirm || clicked(l.action)) {
        page = (page + 1) % pages();
    }
    return false;
}

void FieldGuidePanel::draw(const Canvas &c, Rect r, float alpha) const {
    if (!active)
        return;
    const float s = c.scale;
    Layout l(r, s);
    auto button = [&](Rect a, const std::string &text, bool focus = false) {
        ui::sdf::box(c, a, focus, alpha);
        ui::sdf::label(c, a.x + 12 * s, a.y + 7 * s, 15, focus ? kGold : kCyan, text, a.w - 20 * s);
    };
    auto message = [&](const std::string &title, const std::string &hint) {
        ui::sdf::box(c, r, false, alpha);
        ui::sdf::label(c, r.x + 32 * s, r.y + 58 * s, 24, kGold, title, r.w - 64 * s);
        ui::sdf::label(c, r.x + 32 * s, r.y + 110 * s, 17, kWhite, hint, r.w - 64 * s);
    };
    if (!ready || !count() || !reveal) {
        if (!ready)
            message(xc2::ui::tr("正在整理资料…", "Loading…"),
                    xc2::ui::tr("从本机游戏资源读取，请稍候。", "Reading local game data."));
        else if (!count())
            message(xc2::ui::tr("未找到本篇教学", "No battle lessons found"),
                    xc2::ui::tr("请检查游戏数据或切换区域后重试。",
                                "Check your game files or try a different area."));
        else {
            message(xc2::ui::tr("本篇战斗教学回顾", "Battle lessons"),
                    xc2::ui::tr("包含后期战斗机制和剧情提示。尚未按存档筛选，展开将显示全部课程。",
                                "All lessons will be shown, including spoilers for later chapters."));
            button(l.action, xc2::ui::tr("查看全部课程  ›", "All lessons  ›"), true);
        }
        return;
    }
    const float x = l.detail.x + 24 * s, y = r.y, w = l.detail.w - 48 * s;
    ui::sdf::box(c, l.detail, false, alpha);
    ui::sdf::label(c, r.x, y + 6 * s, 17, kCyan,
                   (xc2::ui::tr("战斗教学   ", "Lessons   ")) +
                       std::to_string(selected + 1) + " / " + std::to_string(count()),
                   l.list.w);
    for (int j = 0; j < l.visible && first(l) + j < count(); ++j) {
        const int i = first(l) + j;
        const auto a = l.row(j);
        ui::sdf::box(c, a, i == selected, alpha);
        ui::sdf::label(c, a.x + 14 * s, a.y + 8 * s, 16, i == selected ? kGold : kWhite,
                       book.lessons[i].title, a.w - 28 * s);
    }
    const auto counter = std::to_string(page + 1) + " / " + std::to_string(pages());
    {
        const auto &lesson = book.lessons[selected];
        ui::sdf::label(c, x, y + 22 * s, 16, kCyan,
                       xc2::ui::tr("本篇战斗教学     /     第 ", "Battle lessons     /     Page ") + counter +
                           xc2::ui::tr(" 页", ""),
                       w);
        ui::sdf::label(c, x, y + 64 * s, 23, kGold, lesson.title, w);
        ui::sdf::prose(c, {x, y + 116 * s, w, r.h - 188 * s}, lesson.pages[page], ui::hub_english());
        button(l.action,
               page + 1 == pages() ? xc2::ui::tr("从头回顾", "Start over")
                                   : xc2::ui::tr("下一页  ›", "Next page  ›"),
               true);
    }
    button(l.prev, xc2::ui::tr("‹  上一", "‹ Prev"));
    button(l.next, xc2::ui::tr("下一  ›", "Next ›"));
}

bool WorldPanel::site_visible(const world::GatheringSite &site) const {
    if (free_view) return true;
    if (!map || site.torna != field.torna() || site.condition) return false;
    if (map == site.map) return true;
    auto it = index.landmarks.find(site.map);
    return live_prog.in_game && it != index.landmarks.end() &&
        std::any_of(it->second.begin(), it->second.end(), [&](const auto &lm) {
            return live_prog.discovered(lm.row);
        });
}

bool WorldPanel::drop_visible(const world::DropSource &source) const {
    const auto &e = index.entries[source.entryIndex];
    return free_view || (e.torna == field.torna() && !source.isQuest && monster_unlock(e).unlocked);
}

bool WorldPanel::material_visible(const world::Material &item) const {
    if (free_view) return true;
    if (item.key) return false;
    for (const auto &s : item.sites)
        if (site_visible(s)) return true;
    if (item.drop < index.drops.size())
        for (const auto &source : index.drops[item.drop].sources)
            if (drop_visible(source)) return true;
    return false;
}

uint32_t WorldPanel::linked_material() const {
    if (mode != 4 || affinity_cursor < 0 || size_t(affinity_cursor) >= links.size()) return 0;
    const auto &link = links[affinity_cursor];
    if (link.partner || link.row >= index.affinity.rows.size()) return 0;
    const auto &node = index.affinity.rows[link.row];
    if (!node.material || !index.materials.contains(node.material)) return 0;
    if (!node.can_route(free_view, live_prog.in_game ? live_prog.scenario_flag : 0, [&](auto &n, auto &g) {
        const auto *need = index.affinity.prerequisite(n, g);
        const auto *state = need ? live_prog.affinity(*need) : nullptr;
        return live_prog.in_game && state && state->unlocked;
    })) return 0;
    return material_visible(index.materials.at(node.material)) ? node.material : 0;
}

void WorldPanel::open_material(uint32_t id) {
    if (!index.materials.contains(id) || !material_visible(index.materials.at(id))) return;
    save_page();
    mode = 2;
    material_page = {id};
    material_routes = {};
    sync_studio_selection();
}

static world::SpawnNote gathering_note(const world::Index &index, const world::GatheringSite &site,
                                       uint32_t map, bool en, const env_debug::FieldEnvironment &now) {
    // The native collection predicate skips a zero mask (unlike an empty allowed set).
    return world::spawn_note(index.environment, site.map, site.time ? site.time : 256,
        site.weather ? site.weather : 255, site.condition, false, false, en,
        map == site.map ? now : env_debug::FieldEnvironment{});
}

void WorldPanel::update_material_routes() {
    auto &r = material_routes;
    const auto id = material_page.id;
    if (!loaded || !id || !index.materials.contains(id)) {
        r = {};
        return;
    }
    const auto &item = index.materials.at(id);
    Point p{};
    const bool here = map && nav::field_position(map, p.x, p.y, p.z) && world::valid(p);
    if (r.visit != field.token || r.revision != seen_state_rev || r.item != id ||
        (here && (!r.origin || distance(p, *r.origin) > 4.f))) {
        r = {};
        r.visit = field.token;
        r.revision = seen_state_rev;
        r.item = id;
        if (here) r.origin = p;
        r.approaches.resize(item.sites.size());
        if (!material_visible(item)) return;
        for (size_t i = 0; i < item.sites.size(); ++i)
            if (site_visible(item.sites[i])) r.order.push_back(i);
        // Group by map to keep the navigation worker on the same mesh.
        std::stable_partition(r.order.begin(), r.order.end(), [&](size_t i) { return item.sites[i].map == map; });
    }
    if (!map || !live_prog.in_game) return;
    if (r.ticket) {
        std::vector<nav::LandmarkEstimate> choices;
        bool stale = false;
        if (!nav::poll_landmarks(r.ticket, choices, &stale)) return;
        r.ticket = 0;
        if (!stale) {
            auto &a = r.approaches[r.pending];
            a.checked = true;
            if (auto pick = world::talk_approach(choices, r.starts, [&](auto row) { return live_prog.discovered(row); })) {
                a.landing = r.starts[pick->index];
                a.kind = pick->kind;
                a.length = pick->walk_len;
                a.action = pick->action_key;
            }
        }
    }
    // One outstanding job. Give the opened site priority and pause the scan on its detail page.
    auto i = material_page.site;
    if (i == size_t(-1)) {
        while (r.next < r.order.size() && r.approaches[r.order[r.next]].checked) ++r.next;
        if (r.next == r.order.size()) return;
        i = r.order[r.next];
    }
    if (i >= item.sites.size() || r.approaches[i].checked) return;
    const auto &site = item.sites[i];
    if (!site_visible(site) || site.torna != field.torna()) {
        r.approaches[i].checked = true;
        return;
    }
    std::vector<Point> starts;
    r.starts.clear();
    if (site.map == map && r.origin) {
        r.starts.push_back(0);
        starts.push_back(*r.origin);
    }
    if (auto it = index.landmarks.find(site.map); it != index.landmarks.end())
        for (const auto &lm : it->second)
            if (lm.row && lm.jump && lm.landing && live_prog.discovered(lm.row)) {
                r.starts.push_back(lm.row);
                starts.push_back(*lm.landing);
            }
    r.pending = i;
    if (!starts.empty())
        r.ticket = nav::request_landmark(index.resources.at(site.map), std::move(starts), {site.point}, false, site.map);
    if (!r.ticket) r.approaches[i].checked = true;
}

std::vector<WorldPanel::TalkLine> WorldPanel::material_lines() const {
    const bool en = ui::hub_english();
    using A = TalkAction;
    std::vector<TalkLine> lines;
    auto add = [&](std::string text, A action = A::Info, size_t key = 0, uint32_t color = kWhite) {
        lines.push_back({std::move(text), action, key, color});
    };
    if (!loaded) {
        add(failed ? tr("读取失败", "Load failed") : tr("加载中…", "Loading…"));
        return lines;
    }
    const auto id = material_page.id;
    if (!id) {
        if (directory.visit == field.token && directory.revision == seen_state_rev &&
            directory.data == seen_data_rev && directory.filter == material_page.filter &&
            directory.english == en && directory.free == free_view)
            return directory.rows;
        for (const auto &[key, item] : index.materials) {
            if (!material_visible(item)) continue;
            int count = 0, local = 0, drops = 0, salvage = 0;
            for (const auto &site : item.sites) {
                if (!site_visible(site)) continue;
                if (site.salvage) ++salvage; else ++count;
                if (site.map == map) ++local;
            }
            if (item.drop < index.drops.size())
                for (const auto &src : index.drops[item.drop].sources)
                    if (drop_visible(src)) ++drops;
            if ((material_page.filter == 1 && !local) || (material_page.filter == 2 && !drops) ||
                (material_page.filter == 3 && !salvage)) continue;
            std::string text = world::format_material_name(item, en);
            if (!item.category.get(en).empty()) text += "   ·   " + item.category.get(en);
            if (salvage) text += tr("     打捞 ", "     Salvage ") + std::to_string(salvage);
            if (local) text += tr("     本区 ", "     Here ") + std::to_string(local);
            if (count) text += tr("     采集点 ", "     Sites ") + std::to_string(count);
            if (drops) text += tr("     掉落 ", "     Drops ") + std::to_string(drops);
            if (item.key) text += tr("     贵重物品", "     Key item");
            if (free_view && !item.rewards.empty()) text += tr("     任务奖励", "     Quest reward");
            else if (free_view && item.quest_drop) text += tr("     任务掉落", "     Quest drop");
            else if (!count && !salvage && !drops) text += tr("     来源待确认", "     Source unknown");
            add(text, A::Material, key, local ? kMint : kWhite);
        }
        if (lines.empty()) add(tr("暂无可见来源，可切换筛选或自由鉴赏", "No visible sources. Change filter or viewing mode."));
        directory = {field.token, seen_state_rev, seen_data_rev, material_page.filter, en, free_view, lines};
        return lines;
    }
    const auto it = index.materials.find(id);
    if (it == index.materials.end() || !material_visible(it->second)) {
        add(tr("防剧透已隐藏此页", "Hidden by spoiler protection"));
        return lines;
    }
    const auto &item = it->second;
    const auto &r = material_routes;
    const bool ready = r.item == id && r.visit == field.token && r.revision == seen_state_rev;
    const auto now = env_debug::field_environment();
    auto approach = [&](size_t i) { return ready && i < r.approaches.size() ? r.approaches[i] : Approach{}; };
    auto route = [&](size_t i) -> std::string {
        const auto a = approach(i);
        if (item.sites[i].torna != field.torna()) return tr("请先切换篇章", "Switch campaign");
        if (!map || !live_prog.in_game) return tr("请先进入地图", "Enter a field first");
        if (!a.checked) return tr("正在核对路线", "Checking route");
        if (a.kind == nav::RouteKind::Unknown) return tr("通路未确认", "Route unknown");
        std::string s = a.landing ? tr("旅行后", "After travel · ") : tr("当前位置 · ", "From here · ");
        if (a.kind == nav::RouteKind::Partial) return s + tr("分段通行", "Staged route");
        return s + tr("步行 ", "Walk ") + std::to_string(int(a.length + .5f)) + " m";
    };
    auto site_landmark = [&](const world::GatheringSite &s, const Approach &a) -> const world::Landmark * {
        const world::Landmark *lm = nullptr;
        if (auto group = index.landmarks.find(s.map); group != index.landmarks.end())
            for (const auto &v : group->second) {
                if (a.landing && v.row == a.landing) return &v;
                if (!a.landing && (free_view || live_prog.discovered(v.row)) &&
                    (!lm || distance(v.pos, s.point) < distance(lm->pos, s.point))) lm = &v;
            }
        return lm;
    };
    const auto k = material_page.site;
    if (k < item.sites.size()) {
        const auto &s = item.sites[k];
        if (!site_visible(s)) {
            add(tr("地点已隐藏", "Site hidden"));
            return lines;
        }
        const auto a = approach(k);
        const bool can_pin = map && live_prog.in_game && s.torna == field.torna() && a.checked &&
            (a.landing || map == s.map);
        add(route(k), can_pin ? A::Pin : A::Info, k, can_pin ? kCyan : kAmber);
        const world::Landmark *lm = site_landmark(s, a);
        add(lm ? (a.landing ? tr("出发  ", "Start  ") : tr("附近  ", "Near  ")) +
            world::format_landmark_path(s.area, *lm, en) : s.area.get(en), A::Info, 0, kGold);
        if (!a.action.empty() && index.talk_actions.contains(a.action))
            add(tr("途经  ·  ", "Via  ·  ") + index.talk_actions.at(a.action).get(en), A::Info, 0, kGold);
        if (s.salvage)
            add(tr("打捞点  ·  ", "Salvage point  ·  ") + s.type.get(en));
        else {
            add(tr("采集点  ·  ", "Gathering site  ·  ") + world::format_site_type(s, en) +
                tr("    物品权重 ", "    Item weight ") + std::to_string(s.weight) +
                tr("    点位总抽取配置 ", "    Site draw range ") +
                std::to_string(s.minimum) + "–" + std::to_string(s.maximum));
            if (!s.skill.get(en).empty()) {
                const auto stats = field::levels(field::analyze(index, live_prog), s.skill_id, en);
                add(tr("关联技能  ·  ", "Field skill  ·  ") + s.skill.get(en) + stats, A::Info, 0, kMint);
                add(tr("可触发追加产出，采集本身无等级门槛", "Bonus yield, no level gate"), A::Info, 0, kDim);
            }
        }
        const auto note = gathering_note(index, s, map, en, now);
        add(note.text.empty() ? tr("未见额外环境限制", "No listed environmental restriction") : note.text,
            A::Info, 0, note.match == world::Match::No ? kAmber : kWhite);
        if (s.condition) {
            if (auto cit = index.environment.conditions.find(s.condition); cit != index.environment.conditions.end()) {
                const auto &g = cit->second;
                for (const auto &gmk : g.gimmicks) {
                    std::string line = tr("机关条件  ·  ", "Gimmick  ·  ");
                    line += gmk.cleared ? tr("清除", "Clear ") : tr("未清除", "Before clearing ");
                    if (!gmk.target.get(en).empty()) line += gmk.target.get(en);
                    if (!gmk.skills.get(en).empty())
                        line += en ? " (" + gmk.skills.get(en) + ")" : "（" + gmk.skills.get(en) + "）";
                    add(std::move(line), A::Info, 0, kGold);
                }
                for (const auto &fs : g.field_skills)
                    add(tr("技能条件  ·  ", "Skill  ·  ") + fs.get(en), A::Info, 0, kGold);
                for (const auto &ci : g.items) {
                    std::string line = tr("道具条件  ·  ", "Item  ·  ");
                    line += ci.count == 0 ? tr("未持有 ", "Do not hold ") : tr("持有 ", "Hold ");
                    line += ci.name.get(en);
                    if (ci.count > 1) line += " × " + std::to_string(ci.count);
                    add(std::move(line), A::Info, 0, kGold);
                }
                const auto &qs = s.torna ? g.quests_torna : g.quests_main;
                if (!qs.empty()) {
                    std::string names;
                    for (const auto &q : qs) {
                        if (!names.empty()) names += " / ";
                        names += q.get(en);
                    }
                    add(tr("任务条件  ·  ", "Quest  ·  ") + names, A::Info, 0, kGold);
                } else if (g.quest) {
                    add(tr("任务条件  ·  指定任务阶段", "Quest  ·  Specific quest stage"), A::Info, 0, kGold);
                }
                if (g.story) add(tr("主线条件  ·  指定主线进度区间", "Story  ·  Specific story progress"), A::Info, 0, kGold);
                if (g.party) add(tr("队伍条件  ·  指定队员在队", "Party  ·  Specific party members"), A::Info, 0, kGold);
                if (auto env_text = world::format_condition_env(index.environment, s.map, g, en); !env_text.empty())
                    add(tr("附加环境条件  ·  ", "Condition environment  ·  ") + env_text, A::Info, 0, kGold);
                if (g.flag) add(tr("进度条件  ·  特定事件或进度旗标", "Progress  ·  Specific event flag"), A::Info, 0, kGold);
                if (g.exclusion) add(tr("排除条件  ·  存在互斥主线或任务状态", "Exclusions  ·  Mutually exclusive story/quest state"), A::Info, 0, kGold);
                if (g.other) add(tr("其他出现条件  ·  尚待进一步核实", "Other condition  ·  Unverified"), A::Info, 0, kGold);
                add(g.any_of ? tr("满足以上任一出现条件即可，当前是否满足待确认。",
                                  "Any one appearance condition above applies; live state is unverified.")
                             : tr("以上出现条件当前是否满足待确认。",
                                  "Whether these appearance conditions are met is unverified."),
                    A::Info, 0, kAmber);
            } else {
                add(tr("另有出现条件，当前是否满足待确认", "Additional appearance conditions are unverified."), A::Info, 0, kAmber);
            }
        }
        if (s.salvage)
            add(tr("部分打捞分支可能产出，气瓶与挑战条件待确认。", "Possible in some branches. Cylinder and challenge requirements unknown."), A::Info, 0, kDim);
        else add(tr("权重不是掉率，点位抽取次数包含其他物品。", "Weights are not rates. Draws include other items."), A::Info, 0, kDim);
        if (a.checked && a.kind == nav::RouteKind::Unknown)
            add(s.map == map ? tr("仅提供目标方向，未确认可步行抵达", "Direction only. No verified walk.") :
                tr("未找到已发现且有通路的落点", "No verified approach from a discovered landmark."), A::Info, 0, kAmber);
        return lines;
    }
    struct Choice {
        size_t site;
        world::GatheringRank rank;
        world::Match match;
    };
    std::vector<Choice> choices;
    for (size_t i = 0; i < item.sites.size(); ++i) {
        const auto &s = item.sites[i];
        if (!site_visible(s)) continue;
        const auto a = approach(i);
        const auto match = gathering_note(index, s, map, en, now).match;
        choices.push_back({i, world::gathering_rank(s, match, s.torna == field.torna(), s.map != map || a.landing,
                                                     a.kind, a.checked, a.length), match});
    }
    std::stable_sort(choices.begin(), choices.end(), [](const Choice &a, const Choice &b) { return a.rank < b.rank; });
    std::vector<std::string> base_labels;
    base_labels.reserve(choices.size());
    std::map<std::string, int> label_totals, label_seen;
    for (const auto &c : choices) {
        const auto &s = item.sites[c.site];
        const auto a = approach(c.site);
        const auto *lm = site_landmark(s, a);
        const std::string kind = world::format_site_type(s, en);
        std::string base = (s.salvage ? tr("打捞  ", "Salvage  ") : "") + s.area.get(en);
        if (lm && !lm->name.get(en).empty() && lm->name.get(en) != kind && lm->name.get(en) != s.area.get(en))
            base += " · " + lm->name.get(en);
        if (!kind.empty()) base += " · " + kind;
        ++label_totals[base];
        base_labels.push_back(std::move(base));
    }
    for (size_t idx = 0; idx < choices.size(); ++idx) {
        const auto &c = choices[idx];
        const auto &s = item.sites[c.site];
        const auto a = approach(c.site);
        std::string text = base_labels[idx];
        if (label_totals[base_labels[idx]] > 1) {
            const int seq = ++label_seen[base_labels[idx]];
            text += " (" + std::to_string(seq) + ")";
        }
        bool tagged_action = false;
        if (c.match == world::Match::No) text += tr("   环境不符", "   Mismatch");
        else if (s.condition) {
            if (auto cit = index.environment.conditions.find(s.condition); cit != index.environment.conditions.end()) {
                const auto &g = cit->second;
                if (!g.gimmicks.empty()) { text += tr("   需机关", "   Gimmick"); tagged_action = true; }
                else if (!g.items.empty()) text += tr("   需道具", "   Item");
                else if (!g.field_skills.empty()) text += tr("   需技能", "   Skill");
                else if (g.quest) text += tr("   需任务", "   Quest");
                else if (g.story) text += tr("   主线条件", "   Story");
                else text += tr("   有条件", "   Conditional");
            } else {
                text += tr("   有条件", "   Conditional");
            }
        } else if (std::get<1>(c.rank)) {
            text += tr("   有条件", "   Conditional");
        }
        if (!tagged_action && !a.action.empty() && index.talk_actions.contains(a.action))
            text += tr("   途经机关", "   Via action");
        text += "    " + route(c.site);
        if (!s.salvage) text += tr("    权重 ", "    Weight ") + std::to_string(s.weight);
        const bool best = lines.empty() && std::get<0>(c.rank) < 2 && !std::get<1>(c.rank);
        add(best ? tr("推荐  ", "Suggested  ") + text : text, A::Site, c.site, best ? kMint : kWhite);
    }
    int reward_links = 0;
    if (auto qit = index.quests.item_to_quests.find(id); qit != index.quests.item_to_quests.end()) {
        for (uint32_t uid : qit->second) {
            const auto *qe = index.quests.find_uid(uid);
            if (!qe || !quest_visible(*qe)) continue;
            add(tr("任务报酬  ›  ", "Quest reward  ›  ") + qe->title.get(en), A::Quest, uid, kGold);
            ++reward_links;
        }
    }
    if (free_view) {
        if (!reward_links) {
            for (const auto &name : item.rewards)
                add(tr("任务奖励配置  ·  ", "Listed quest reward  ·  ") + name.get(en), A::Info, 0, kGold);
        }
        if (item.quest_drop && item.drop >= index.drops.size())
            add(tr("任务掉落  ·  暂无可定位怪物", "Quest drop  ·  No mapped enemy"), A::Info, 0, kAmber);
    }
    if (choices.empty()) add(tr("采集  ·  暂无可见点位", "Gather  ·  No visible sites"), A::Info, 0, kDim);
    int drops = 0;
    if (item.drop < index.drops.size())
        for (const auto &src : index.drops[item.drop].sources) {
            if (!drop_visible(src)) continue;
            const auto &m = index.entries[src.entryIndex];
            add((src.isQuest ? tr("任务掉落  ›  ", "Quest drop  ›  ") : tr("掉落  ›  ", "Drop  ›  ")) +
                m.name.get(en) + "    " + m.area.get(en), A::Monster, src.entryIndex, kCyan);
            ++drops;
        }
    if (!drops) add(tr("掉落  ·  暂无可见来源", "Drops  ·  No visible sources"), A::Info, 0, kDim);
    int shop_links = 0;
    for (const auto &[sid, sh] : index.shops.shops) {
        for (const auto &sl : sh.stock) {
            if (sl.item_id != id) continue;
            if (!shop_source_visible(sh, sl.is_add, sl.condition_id)) continue;
            std::string srow = tr("商铺购买  ›  ", "Buy at shop  ›  ") + sh.name.get(en);
            const auto *snpc = active_shop_npc(sh);
            const world::Text &sarea = (snpc && !snpc->area.cn.empty()) ? snpc->area : sh.area;
            if ((snpc || free_view || sh.npcs.empty()) && !sarea.get(en).empty()) srow += "  ·  " + sarea.get(en);
            srow += sl.is_add ? tr("  ·  追加库存", "  ·  Additional") : tr("  ·  常规库存", "  ·  Regular");
            add(std::move(srow), A::Shop, sid, kCyan);
            ++shop_links;
            break;
        }
    }
    if (!shop_links) {
        add(item.shop ? tr("购买  ·  常规库存", "Buy  ·  Regular stock") : item.extra ?
            tr("购买  ·  追加库存，条件待确认", "Buy  ·  Additional stock, conditions unknown") :
            tr("购买  ·  普通商店库存未查到", "Buy  ·  No regular shop listing found"), A::Info, 0, kDim);
    }
    if (item.key) add(tr("贵重物品  ·  任务专用性待确认", "Key item  ·  Quest exclusivity unknown"), A::Info, 0, kAmber);
    return lines;
}

int WorldPanel::material_cursor(const std::vector<TalkLine> &lines) const {
    if (material_page.site == size_t(-1) && material_page.focus != size_t(-1))
        for (size_t i = 0; i < lines.size(); ++i)
            if (lines[i].action == TalkAction::Site && lines[i].key == material_page.focus) return int(i);
    return material_page.cursor;
}

void WorldPanel::route_material() {
    auto &r = material_routes;
    const auto id = material_page.id;
    const auto k = material_page.site;
    const auto session = saves::travel_session();
    if (!session || !map || r.visit != field.token || r.revision != seen_state_rev ||
        r.item != id || !index.materials.contains(id) || k >= r.approaches.size() ||
        !r.approaches[k].checked || saves::codex_field().token != field.token) return;
    const auto &item = index.materials.at(id);
    if (k >= item.sites.size() || !material_visible(item)) return;
    const auto &s = item.sites[k];
    if (!site_visible(s) || s.torna != field.torna()) return;
    const auto a = r.approaches[k];
    if (!a.landing) {
        if (map != s.map || !nav::pin_world(field.token, index.resources.at(map), s.point.x, s.point.y,
                                             s.point.z, item.name.cn, item.name.en)) {
            ui::push_toast(tr("暂时无法钉选", "Cannot pin this site"), "");
            return;
        }
        if (journey.reservation) nav::cancel_world_reservation(journey.reservation);
        journey = {};
        ui::push_toast(tr("已钉选采集点", "Gathering site pinned"), item.name.get(ui::hub_english()));
        ui::close_quick_hub();
        return;
    }
    const auto latest = saves::codex_progress_snapshot();
    if (!latest.in_game || !latest.discovered(a.landing) || !index.landmarks.contains(s.map)) return;
    for (const auto &lm : index.landmarks.at(s.map)) {
        if (lm.row != a.landing || !lm.jump || !lm.landing) continue;
        if (journey.reservation) nav::cancel_world_reservation(journey.reservation);
        journey = {};
        journey.serial = ++travel_serial_seq;
        journey.session = session;
        journey.visit = field.token;
        journey.map = s.map;
        journey.torna = s.torna;
        journey.material = id;
        journey.salvage = s.salvage;
        journey.pop = s.row;
        journey.reservation = nav::reserve_world_pin("待抵达 · " + item.name.cn, "Pending · " + item.name.en);
        saves::TravelRequest req{};
        req.visit = field.token;
        req.serial = journey.serial;
        req.target_map = s.map;
        req.landmark_row = lm.row;
        req.menu_group = lm.menuGroup;
        req.jump_id = lm.jump;
        req.msg_id = lm.msgId;
        req.auto_confirm = true;
        ui::push_toast(tr("请在原生地图确认旅行", "Confirm travel on the game map"), lm.name.get(ui::hub_english()));
        ui::close_quick_hub();
        if (!saves::request_travel_target(req)) {
            nav::cancel_world_reservation(journey.reservation);
            journey = {};
        } else {
            material_session = session;
            material_session_id = id;
            talk_session = 0; talk_session_id = 0;
            shop_session = 0; shop_session_id = 0;
            quest_session = 0; quest_session_uid = 0; quest_session_comm = 0;
        }
        return;
    }
}
}  // namespace xc2::guide::detail
