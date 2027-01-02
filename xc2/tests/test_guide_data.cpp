// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic host tests, no game archive required.
#include "../src/ui/xc2_codex_progress.h"
#include "../src/ui/xc2_party_comparison.h"
#include "../src/ui/xc2_party_restore_scope.h"
#include <chrono>
#include "../src/saves/xc2_travel_sequence.h"
#include "../src/ui/xc2_fitting.h"
#include "../src/ui/xc2_world_codex.h"
#include "../src/voice/xc2_voice_curation.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <limits>

using namespace xc2::guide;

static void set(Bytes &b, size_t at, uint32_t value) {
    std::memcpy(b.data() + at, &value, 4);
}

static void test_travel_sequence() {
    using namespace xc2::saves::sequence;
    Bytes memory(0x5000);
    const uint64_t mgr = 0x100, menu = 0x3000, jump = 0x3100, mb = 0x100000;
    auto read = [&](uint64_t addr, auto& value) {
        if (addr > memory.size() - sizeof(value)) return false;
        std::memcpy(&value, memory.data() + addr, sizeof(value));
        return true;
    };
    // Five tasks inserted at the front. Unrelated work and stale slots must not qualify.
    set(memory, mgr + 0x20e4, 123);
    set(memory, mgr + 0x20e8, 5);
    memory[mgr + 0x2060 + 127] = 37;
    set(memory, mgr + 0x1850 + 16 * 37, menu);
    set(memory, menu + 12, 1);
    set(memory, menu + 16, 0x58);
    assert(!new_travel_task(read, mb, mgr, true, 0));
    set(memory, menu + 16, 0x59);
    assert(new_travel_task(read, mb, mgr, true, 0) == menu);
    assert(!new_travel_task(read, mb, mgr, true, 5));
    set(memory, mgr + 0x121c, 250);
    set(memory, mgr + 0x1220, 6);
    set(memory, mgr + 0x1018 + 2 * 253, 256);
    set(memory, mgr + 8 + 16 * 256, jump);
    assert(!new_travel_task(read, mb, mgr, false, 0));
    set(memory, jump, uint32_t(mb + 0xe2f898));
    assert(new_travel_task(read, mb, mgr, false, 0) == jump);
    set(memory, mgr + 0x1220, 2);
    set(memory, mgr + 0x14, 1);
    set(memory, mgr + 8 + 16, menu);
    set(memory, mgr + 0x14 + 16, 256);
    assert(!jump_retired(read, mgr, jump));
    set(memory, mgr + 0x14 + 16, 0);
    assert(!jump_retired(read, mgr, jump)); // truncated chain
    set(memory, mgr + 0x1220, 1);
    assert(jump_retired(read, mgr, jump));
    set(memory, mgr + 0x14, 257);
    assert(!jump_retired(read, mgr, jump));
}

static void test_talk_progress() {
    using namespace xc2::codex;
    Bytes base(kBaseOffNgPlus + 1);
    LiveProgressSnapshot p;
    assert(p.talk_state(2) == -1);
    base[0xfdbc4 + 3] = 1u << 6; // row 15
    base[0xfdbc4 + 4] = 2u | (3u << 2); // rows 16 and 17
    base[0xfdbc4 + 20] = 2u << 6;
    assert(parse_base_progress(base.data(), base.size(), p, ProgressSource::Live));
    assert(p.talk_state(0) == -1 && p.talk_state(2) == 0 && p.talk_state(15) == 1);
    assert(p.talk_state(16) == 2 && p.talk_state(17) == -1 && p.talk_state(83) == 2);
    assert(p.talk_state(101) == -1);
    const auto before = p;
    base[0xfdbc4 + 4] = 1;
    assert(parse_base_progress(base.data(), base.size(), p, ProgressSource::Live) && !(before == p));
    assert(parse_base_progress(base.data(), base.size(), p, ProgressSource::Live, true));
    assert(p.talk_state(16) == -1);
    world::Talk t{};
    t.checked = true;
    t.first.map = 1;
    t.final.map = 2;
    assert(t.step(0) == &t.final && t.step(1) == &t.final);
    t.staged = true;
    assert(t.step(0) == &t.first && t.step(1) == &t.final && !t.step(2) && !t.step(-1));
    t.first.map = 0;
    assert(!t.step(0));
    assert(world::inn_branches(Bytes(64)).empty());
    using xc2::nav::RouteKind;
    const std::vector<uint32_t> rows{0, 11, 12, 13};
    auto known = [](uint32_t row) { return row == 11 || row == 12; };
    std::vector<xc2::nav::LandmarkEstimate> routes{{3, RouteKind::Complete}, {2, RouteKind::Partial},
                                                  {1, RouteKind::Unknown}, {0, RouteKind::Unknown}};
    assert(world::talk_approach(routes, rows, known)->index == 2);
    routes.back().kind = RouteKind::Partial;
    assert(world::talk_approach(routes, rows, known)->index == 0);
    routes = {{-1, RouteKind::Complete}, {4, RouteKind::Partial}, {0, RouteKind::Unknown}};
    assert(!world::talk_approach(routes, rows, known));
}

static void test_affinity_progress() {
    using namespace xc2::codex;
    Bytes base(kBaseOffNgPlus + 1);
    const size_t blade = kBaseOffBladeTable;
    auto put = [&](size_t offset, uint16_t value) {
        std::memcpy(base.data() + blade + offset, &value, 2);
    };
    put(0, 1);
    put(6, 1001);
    put(0xc4, 60);
    const size_t p = 0xc8 + 4 * 28;
    put(p, 7100);
    set(base, blade + p + 4, 0x80000003u);
    set(base, blade + p + 8, 0xc0000007u);
    put(p + 12, 8);
    put(p + 16, 1);
    put(p + 20, 5);
    put(p + 22, 1001);
    put(p + 24, 78);
    put(0x5d4, 70);
    put(0x5d8 + 12, 13);
    put(0x5d8 + 18, 9);
    put(0x5d8 + 20, 1);
    put(0x5d8 + 22, 1001);
    put(0x5d8 + 24, 79);
    world::AffinityNode a{};
    a.blade = 1001; a.role = 1; a.level = 5; a.set_id = 60; a.quest = 7100; a.goal = 78;
    world::AffinityNode key{};
    key.blade = 1001; key.level = 1; key.set_id = 70; key.goal = 79;
    LiveProgressSnapshot snap;
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live));
    const auto *v = snap.affinity(a);
    assert(v && !v->unlocked && v->current == 3 && v->target == 7 && v->type == 1);
    assert(snap.affinity(key) && snap.affinity(key)->unlocked && !snap.affinity(key)->target);
    world::AffinityIndex index;
    index.add(a);
    index.add(key);
    const auto totals = snap.chart_totals(index, {{0, 1}, {0, 2}, {1, 3}, {size_t(-1), 1, true}});
    assert(totals.known == 2 && totals.counted == 1 && totals.unlocked == 1);
    auto old = snap;
    put(p + 12, 9);
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live));
    assert(old != snap && snap.affinity(a)->unlocked && snap.affinity(a)->current == 3);
    ++a.quest; assert(!snap.affinity(a)); --a.quest;
    ++a.set_id; assert(!snap.affinity(a)); --a.set_id;
    ++a.goal; assert(!snap.affinity(a)); --a.goal;
    put(p + 22, 1002);
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live));
    assert(!snap.affinity(a));
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live, true));
    assert(!snap.affinity(key));
    // Torna stores initialized charts even before recruitment. Only publish
    // acquired rows from the current story, including after a hot load.
    put(6, 1127);
    put(0x5d8 + 22, 1127);
    put(p + 22, 1127);
    put(p + 12, 0);
    key.blade = a.blade = 1127;
    put(0, 0);
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live, true));
    assert(snap.charts.empty());
    put(0, 1);
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live, true));
    assert(snap.affinity(key) && snap.affinity(key)->unlocked);
    assert(snap.affinity(a) && !snap.affinity(a)->unlocked && snap.affinity(a)->current == 3);
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live, false));
    assert(snap.charts.empty() && !snap.affinity(a));
    assert(!parse_base_progress(base.data(), 100, snap, ProgressSource::Live) && snap.charts.empty());
}

static void test_affinity_prerequisites() {
    using namespace world;
    AffinityIndex index;
    AffinityNode parent{};
    parent.blade = 1; parent.set_id = 22; parent.role = 3; parent.level = 4;
    parent.goal = 50;
    index.add(parent);
    AffinityNode child{};
    child.blade = 1; child.set_id = 23; child.role = 2; child.level = 5; child.config = 9;
    AffinityGate gate{9, 2, 4};
    gate.kind = Requirement::Chart;
    gate.set_id = 22;
    child.gates.push_back(gate);
    index.add(child);
    const auto *target = index.prerequisite(child, gate);
    assert(target && target->role == 3 && target->level == 4);
    child.blade = 2;
    assert(!index.prerequisite(child, gate));
    child.blade = 1;
    parent.role = 9; parent.set_id = gate.set_id = 55;
    index.field_requirements.push_back(parent);
    assert(index.prerequisite(child, gate)->role == 9);
    gate.minimum = 0;
    assert(!index.prerequisite(child, gate));
    std::vector<Entry> e(1);
    e[0].config = 9;
    std::vector<BladeEntry> b(1);
    b[0].id = 1;
    index.bind(e, b);
    auto visible = [](size_t) { return true; };
    auto verified = [](const auto &, const auto &) { return true; };
    assert(index.resolve(false, 9, visible).empty());
    assert(index.resolve(false, 9, visible, false, 0, verified).size() == 1);
    index.rows[1].gates.push_back({1, 2, 3001, 4001});
    assert(index.resolve(false, 9, visible, false, 3000, verified).empty());
    assert(index.resolve(true, 1, visible, false, 3001, verified).back().destination == 0);
    index.rows[1].gates.push_back({4, 87});
    assert(index.resolve(false, 9, visible, false, 3001, verified).empty());
}

static void test_affinity_links() {
    std::map<std::string, uint32_t> fields{{"TaskType1", 1}, {"TaskID1", 10}, {"TaskType3", 12},
        {"TaskID3", 40}, {"Branch3", 2}, {"TaskCondition4", 5}};
    std::vector<std::array<uint32_t, 6>> slots;
    world::visit_affinity_slots([&](const char *key) { return fields[key]; },
        [&](auto... values) { slots.push_back({values...}); });
    assert(slots.size() == 3 && slots[0][0] == 1 && slots[0][2] == 10);
    assert(slots[1][0] == 3 && slots[1][1] == 12 && slots[1][2] == 40 && slots[1][3] == 2);
    assert(slots[2][0] == 4 && slots[2][4] == 5);
    world::AffinityIndex a;
    a.add({3, 1, 5, 10, 1, 80, 7, 4, 9, 0, {}});
    a.add({4, 1, 5, 10, 1, 80, 7, 4, 9, 0, {}}); // variant outside gallery
    std::vector<world::Entry> monsters(3);
    monsters[0].book = 7;
    monsters[0].config = 8;
    monsters[1].config = monsters[2].config = 7;
    std::vector<world::BladeEntry> blades(1);
    blades[0].id = 3;
    a.bind(monsters, blades);
    auto all = [](size_t) { return true; };
    auto links = a.resolve(true, 3, all);
    assert(links.size() == 2 && links[0].destination == 1 && links[1].destination == 2);
    links = a.resolve(true, 3, [](size_t i) { return i == 2; });
    assert(links.size() == 1 && links.front().destination == 2);
    assert(a.rows[links.front().row].required == 4);
    links = a.resolve(false, 7, all);
    assert(links.size() == 1 && links.front().destination == 0);
    assert(a.resolve(false, 7, [](size_t) { return false; }).empty());
    assert(a.resolve(false, 8, all).empty());
    a.bind({}, {});
    links = a.resolve(true, 3, all);
    assert(links.size() == 1 && links.front().destination == world::AffinityLink::none);
    a.rows[0].gates = {{1, 3, 2001, 4002}, {1, 4, 3002, 5000}};
    a.bind(monsters, blades);
    assert(a.resolve(false, 7, all, false, 3001).empty());
    assert(a.resolve(false, 7, all, false, 3002).size() == 1);
    assert(a.resolve(false, 7, all, false, 4003).empty());
    assert(a.resolve(true, 3, all, false, 3001)[0].destination == world::AffinityLink::none);
    assert(a.resolve(true, 3, all, true).size() == 2);
    a.rows[0].gates.push_back({4, 999});
    assert(a.resolve(false, 7, all, false, 3002).empty());
    a.add({3, 1, 5, 10, 3, 0, 0, 0, 0, 0, {}});
    links = a.resolve(true, 3, all);
    assert(links.size() == 2 && a.rows[links[1].row].slot == 3);
    assert(!a.by_config.contains(0));
}

static void test_spawn_conditions() {
    using namespace world;
    EnvironmentIndex env;
    env.times[7] = {"night", "night"};
    auto &c = env.climates[6];
    c.weather[0] = {"rain", "rain"};
    c.weather[4] = {"clear", "clear"};
    c.ids = {3, 0, 0, 0, 21};
    c.tidal = true;
    env.conditions[9].tide = 1;
    env.conditions[8].party = env.conditions[8].exclusion = true;
    xc2::env_debug::FieldEnvironment live{6, 136, 1, 3, 1};
    auto show = [&](unsigned time, unsigned weather, unsigned condition = 0) {
        return spawn_note(env, 6, time, weather, condition, false, false, true, live);
    };
    auto note = show(128, 25, 9);
    assert(note.match == Match::Yes && note.text.find("night") != std::string::npos);
    assert(note.text.find("rain/clear") != std::string::npos && note.text.find("High tide") != std::string::npos);
    assert(show(256, 16).match == Match::No);
    assert(show(256, 255).match == Match::Unknown);
    assert(show(256, 255, 8).text.find("Party") != std::string::npos);
    assert(show(256, 255, 8).text.find("Exclusions") != std::string::npos);
    live.tide = 2;
    assert(show(128, 1, 9).match == Match::No);
    assert(show(128, 1).match == Match::Yes);
    live.weather_id = 4;
    assert(show(128, 1).match == Match::Unknown);
    live.weather_mask = 16;
    live.weather_id = 0;
    assert(show(256, 16).match == Match::Yes);
    live.weather_mask = 0;
    assert(show(256, 16).match == Match::Unknown);
    c.ids[1] = 12;
    c.weather[1] = c.weather[0];
    assert(show(256, 3).text.find("rain/rain") == std::string::npos);
    live.map = 7;
    assert(show(128, 1, 9).match == Match::Unknown);
    assert(show(256, 255).text.find("low tide") == std::string::npos);
    assert(show(0, 0).match == Match::Unknown);

    AffinityIndex a;
    AffinityNode n{};
    n.blade = 5;
    n.alternatives = {7, 8, 9};
    n.gates = {{1, 1, 1001, 4000}};
    n.gates[0].exclude_min = 2000;
    n.gates[0].exclude_max = 2100;
    a.add(n);
    std::vector<Entry> entries(2);
    entries[0].config = 7;
    entries[1].config = 8;
    std::vector<BladeEntry> blades(1);
    blades[0].id = 5;
    a.bind(entries, blades);
    auto all = [](size_t) { return true; };
    assert(a.resolve(true, 5, all, false, 1999).size() == 2);
    assert(a.resolve(true, 5, all, false, 2000).front().destination == AffinityLink::none);
    assert(a.resolve(false, 8, all, false, 2100).empty());
    assert(a.resolve(false, 8, all, false, 2101).size() == 1);
    assert(a.resolve(true, 5, [](size_t i) { return i == 1; }, true).size() == 1);
}

static void test_travel_evidence() {
    // Two formations share an INFO table with another object. Verify the
    // one-based formation id, INFO base, transform indirection and duplicate hash.
    Bytes b(32);
    std::memcpy(b.data(), "LVLB", 4);
    auto chunk = [&](const char *tag, uint32_t n, uint32_t stride, uint32_t first) {
        const size_t i = b.size();
        b.resize(i + 32 + n * stride);
        std::memcpy(b.data() + i, tag, 4);
        set(b, i + 4, 32 + n * stride);
        set(b, i + 12, n);
        set(b, i + 16, stride);
        set(b, i + 20, first);
        return i + 32;
    };
    const auto xf = chunk("XFRM", 3, 64, 0);
    const auto info = chunk("INFO", 3, 16, 0);
    const auto frm = chunk("FRPC", 2, 32, 1);
    set(b, info + 16 + 8, 2);
    set(b, info + 32 + 8, 99);
    const Point p{12, 23, 34};
    std::memcpy(b.data() + xf + 128, &p, sizeof p);
    std::memcpy(b.data() + frm, &p, sizeof p);
    set(b, xf + 128 + 48, 55);
    assert(world::formation_points(b).empty());
    set(b, frm + 24, 55);
    const auto v = world::formation_points(b);
    assert(v.size() == 1 && v.at(1).y == 23);
    set(b, frm, 123);
    assert(world::formation_points(b).empty());
    b.pop_back();
    assert(world::formation_points(b).empty());

    xc2::codex::LiveProgressSnapshot snapshot;
    snapshot.valid = snapshot.in_game = true;
    auto old = snapshot;
    snapshot.landmark_flags[1] = 1;
    assert(snapshot != old && snapshot.discovered(7));
    assert(!snapshot.discovered(6) && !snapshot.discovered(0) && !snapshot.discovered(4097));
    snapshot.in_game = false;
    assert(!snapshot.discovered(7));

    // 4A.2: 3-level Skip-Travel path formatting (CN/EN, omit missing or duplicate levels without guessing).
    world::Text wt{"世界树", "World Tree"};
    world::Landmark lm_full{{}, {"第七外围中央楼层", "7th Perimeter Center Floor"}, {"中层", "Mid Level"}, 2007, 193, 1, 44, 169, {}};
    assert(world::format_landmark_path(wt, lm_full, false) == "世界树 › 中层 › 第七外围中央楼层");
    assert(world::format_landmark_path(wt, lm_full, true)  == "World Tree › Mid Level › 7th Perimeter Center Floor");
    world::Landmark lm_no_sub{{}, {"云海之门", "Cloud Sea Gate"}, {"", ""}, 100, 10, 1, 0, 0, {}};
    assert(world::format_landmark_path(wt, lm_no_sub, false) == "世界树 › 云海之门");
    assert(world::format_landmark_path(wt, lm_no_sub, true)  == "World Tree › Cloud Sea Gate");
    world::Landmark lm_dup_sub{{}, {"阿伐利缇亚商会", "Argentum Trade Guild"}, {"世界树", "World Tree"}, 101, 11, 1, 1, 1, {}};
    assert(world::format_landmark_path(wt, lm_dup_sub, false) == "世界树 › 阿伐利缇亚商会");
    assert(world::format_landmark_path(wt, lm_dup_sub, true)  == "World Tree › Argentum Trade Guild");
    world::Landmark lm_dup_l3{{}, {"中层", "Mid Level"}, {"中层", "Mid Level"}, 102, 12, 1, 2, 2, {}};
    assert(world::format_landmark_path(wt, lm_dup_l3, false) == "世界树 › 中层");
    assert(world::format_landmark_path(wt, lm_dup_l3, true)  == "World Tree › Mid Level");
}

static void test_world() {
    Bytes b(32);
    std::memcpy(b.data(), "LVLB", 4);
    auto chunk = [&](const char *tag, uint32_t count, uint32_t stride, uint32_t first, uint32_t bytes) {
        const size_t at = b.size();
        b.resize(at + 32 + bytes);
        std::memcpy(b.data() + at, tag, 4);
        set(b, at + 4, 32 + bytes);
        set(b, at + 12, count);
        set(b, at + 16, stride);
        set(b, at + 20, first);
        return at + 32;
    };
    const Point start{1, 2, 3}, end{7, 8, 9};
    const auto xf = chunk("XFRM", 2, 64, 0, 128);
    std::memcpy(b.data() + xf, &start, sizeof start);
    const auto info = chunk("INFO", 4, 16, 0, 64);
    set(b, info, 3);
    set(b, info + 8, 1);
    set(b, info + 16, 1);
    const auto other = chunk("BTLC", 1, 2, 0, 2);
    const auto route = chunk("RENM", 1, 24, 1, 24);
    set(b, route + 4, 2);
    const auto pts = chunk("ENRP", 2, 48, 2, 96);
    std::memcpy(b.data() + pts, &start, sizeof start);
    std::memcpy(b.data() + pts + 48, &end, sizeof end);
    const auto strings = chunk("STRG", 3, 0, 0, 5);
    b[strings + 1] = 'r';
    b[strings + 3] = 'g';
    auto enemies = world::objects(b, false);
    assert(enemies.size() == 1 && enemies.at("r").route.size() == 2);
    assert(enemies.at("r").route[1].z == 9);
    assert(world::objects(b, true).empty());
    std::memcpy(b.data() + other - 32, "KZNT", 4);
    const auto talks = world::objects(b, false, nullptr, "KZNT");
    assert(talks.size() == 1 && talks.contains("g") && !talks.contains("r"));
    std::memcpy(b.data() + other - 32, "GRAV", 4);
    assert(world::objects(b, true).contains("g"));
    set(b, route + 4, 3);
    assert(world::objects(b, false).empty());
    set(b, route + 4, 2);
    set(b, info, 1);
    assert(world::objects(b, false).empty());
    set(b, info, 3);
    set(b, info + 24, 1);
    assert(world::objects(b, false).empty());
    set(b, info + 24, 0);
    set(b, route - 12, 0);
    assert(world::objects(b, false).empty());
    set(b, route - 12, 1);
    b.resize(strings - 32);
    assert(world::objects(b, false).empty());

    world::Entry unverified{};
    unverified.map = 6;
    unverified.resource = "ma05a";
    unverified.config = 707;
    unverified.pop = 5170;
    unverified.grave = 78;
    unverified.route.assign(13, start);
    unverified.tomb = end;
    for (auto type : {world::Target::Spawn, world::Target::Patrol, world::Target::Grave}) {
        assert(!world::destination(unverified, type, 6, false));
        assert(!world::destination(unverified, type, 7, false));
    }
    using namespace world;
    auto e = unverified;
    e.spawn = start;
    e.route.clear();
    record_links(e);
    assert(destination(e, Target::Spawn, 6, false));
    assert(destination(e, Target::Grave, 6, false));
    assert(!destination(e, Target::Spawn, 6, true));
    assert(!destination(e, Target::Patrol, 6, false, RoutePick{}));
    e.tomb->y += 1;
    assert(!destination(e, Target::Grave, 6, false));
    assert(destination(e, Target::Spawn, 6, false));
    e.pop++;
    assert(!destination(e, Target::Spawn, 6, false));

    e.patrol = true;
    e.torna = true;
    e.route = {start, {51,2,3}, {51,2,53}, {51,30,53}};
    record_links(e);
    auto picks = choices(e.route, {52,2,40});
    assert(!picks.empty() && picks.front().segment == 1);
    auto point = destination(e, Target::Patrol, 6, true, picks.front());
    assert(point && std::abs(point->z - 40) < .01f);
    assert(!destination(e, Target::Spawn, 6, true));
    assert(!destination(e, Target::Patrol, 6, false, picks.front()));
    assert(!destination(e, Target::Patrol, 6, true));
    assert(!destination(e, Target::Patrol, 6, true, RoutePick{3,0}));
    assert(!destination(e, Target::Patrol, 6, true, RoutePick{0,1.5f}));
    assert(!destination(e, Target::Patrol, 6, true, RoutePick{0,std::numeric_limits<float>::quiet_NaN()}));
    e.route[2].x = std::numeric_limits<float>::infinity();
    assert(!destination(e, Target::Patrol, 6, true, picks.front()));
    assert(choices(e.route, start).empty());
    assert(destination(e, Target::Grave, 6, true));

    // Phase 2: stats scaling, signed resistances, multi-site normal monster navigation & reverse drop index
    assert(signed_i8(0) == 0);
    assert(signed_i8(15) == 15);
    assert(signed_i8(246) == -10);
    assert(signed_i8(206) == -50);
    assert(scale_stat(241400, 2520, 5000) == 3041640u);
    assert(scale_stat(2500, 200, 1000) == 500u);
    assert(scale_stat(10250, 2320, 2500) == 59450u);

    world::Entry norm{};
    norm.isUnique = false;
    norm.map = 6;
    norm.torna = false;
    norm.resource = "ma05a";
    norm.config = 674;
    norm.level = 4;
    world::Site s0{};
    s0.pop = 5035;
    s0.spawn = Point{10, 20, 30};
    record_site_link(norm, s0);
    world::Site s1{};
    s1.pop = 5212;
    s1.patrol = true;
    s1.spawn = Point{100, 0, 0};
    s1.route = {Point{100, 0, 0}, Point{120, 0, 0}};
    record_site_link(norm, s1);
    norm.sites = {s0, s1};
    assert(site_destination(norm, 0, 6, false).has_value());
    assert(!site_destination(norm, 0, 6, true).has_value());
    assert(!site_destination(norm, 0, 7, false).has_value());
    assert(!site_destination(norm, 2, 6, false).has_value());
    auto p_pat = site_destination(norm, 1, 6, false, RoutePick{0, 0.5f});
    assert(p_pat && std::abs(p_pat->x - 110.f) < 0.01f);
    norm.sites[0].spawn->x += 1.f;
    assert(!site_destination(norm, 0, 6, false).has_value());

    world::Index idx{};
    world::Entry m0 = norm;
    m0.isUnique = false;
    m0.level = 10;
    m0.drops = {
        {10005, ItemKind::Chip, {"晶片A", "Chip A"}, 80, false, false, false},
        {10005, ItemKind::Chip, {"晶片A", "Chip A"}, 150, false, false, true},
    };
    world::Entry m1 = norm;
    m1.isUnique = true;
    m1.config = 705;
    m1.level = 12;
    m1.drops = {
        {10005, ItemKind::Chip, {"晶片A", "Chip A"}, 300, true, false, false},
        {15010, ItemKind::AuxCore, {"核心B", "Aux B"}, 200, false, false, false},
    };
    idx.entries = {m0, m1};
    build_drop_index(idx);
    assert(idx.drops.size() == 2);
    assert(idx.drops[0].itemId == 10005 && idx.drops[0].sources.size() == 2);
    // Highest prob source (m1 @ 300) first, merged m0 keeps max prob (150)
    assert(idx.drops[0].sources[0].entryIndex == 1 && idx.drops[0].sources[0].prob == 300 && idx.drops[0].sources[0].firstNamed);
    assert(idx.drops[0].sources[1].entryIndex == 0 && idx.drops[0].sources[1].prob == 150 && idx.drops[0].sources[1].isBonus);
    assert(idx.drops[1].itemId == 15010 && idx.drops[1].sources.size() == 1);

    // Phase 3: Drivers / Blades / Weapons pure helpers
    assert(make_vanguard_motion_stem("bl/bl000101") == "bl/bl000109");
    assert(make_vanguard_motion_stem("bl/bl302501") == "bl/bl302509");
    assert(make_vanguard_motion_stem("pc/pc700101").empty());
    assert(make_driver_battle_motion_stem("pc/pc000101", 1) == "pc/pc000101_01");
    assert(make_driver_battle_motion_stem("np/np100101", 18) == "np/np100101_18");
    assert(make_driver_battle_motion_stem("pc/pc000101", 0).empty());
    assert(driver_mount_row_id(1) == 1 && driver_mount_row_id(8) == 8);
    assert(driver_mount_row_id(17) == 14 && driver_mount_row_id(25) == 22);
    assert(driver_mount_row_id(15) == 0);
    assert(clean_msg_line("Skye Bennett\n  Shino Shimoji ") == "Skye Bennett Shino Shimoji");

    // 2B Weapon Owner / Signature matching helpers
    WeaponOwnerRef pyra_owner{};
    pyra_owner.id = 1001; pyra_owner.wpn_type = 1; pyra_owner.def_rsc_r = 1;
    WeaponOwnerRef perceval_owner{};
    perceval_owner.id = 1020; perceval_owner.wpn_type = 3; perceval_owner.def_rsc_r = 350;
    WeaponOwnerRef theory_owner{};
    theory_owner.id = 1025; theory_owner.wpn_type = 3; theory_owner.def_rsc_r = 355;

    WeaponEntry pyra_sig{};
    pyra_sig.wpn_type = 1; pyra_sig.rsc_r = 1; pyra_sig.is_exclusive = true; pyra_sig.exclusive_owner_id = 1001;
    WeaponEntry pyra_chip{};
    pyra_chip.wpn_type = 1; pyra_chip.rsc_r = 12; pyra_chip.is_exclusive = false;
    WeaponEntry perceval_sig{};
    perceval_sig.wpn_type = 3; perceval_sig.rsc_r = 350; perceval_sig.is_exclusive = true; perceval_sig.exclusive_owner_id = 1020;
    WeaponEntry katana_chip{};
    katana_chip.wpn_type = 3; katana_chip.rsc_r = 90; katana_chip.is_exclusive = false;

    assert(weapon_is_owner_signature(pyra_sig, pyra_owner));
    assert(weapon_matches_owner(pyra_sig, pyra_owner));
    assert(!weapon_is_owner_signature(pyra_chip, pyra_owner));
    assert(weapon_matches_owner(pyra_chip, pyra_owner));
    assert(!weapon_matches_owner(pyra_sig, perceval_owner));
    assert(weapon_is_owner_signature(perceval_sig, perceval_owner));
    assert(!weapon_matches_owner(perceval_sig, theory_owner));
    assert(weapon_matches_owner(katana_chip, perceval_owner));
    assert(weapon_matches_owner(katana_chip, theory_owner));
}

static void test_field_skills() {
    world::Index db;
    db.field_checks.push_back({1, {{{7,4},{8,3}}}});
    db.field_checks.push_back({2, {{{7,4},{0,0}}}});
    db.field_checks.push_back({3, {{{33,5},{0,0}}}});
    db.field_individual = {{7,4},{33,4}};
    xc2::codex::LiveProgressSnapshot live;
    live.valid = live.in_game = true;
    live.roster.members = {1,0,0,4};
    live.joined_drivers = {1,4};
    live.driver_status[1].blades[0] = 1001;
    live.roster.gear[1].blades[3] = 1002;
    live.driver_status[4].blades[0] = 1005;
    auto add = [&](uint16_t id, uint16_t skill, uint8_t level) -> auto& {
        auto &b = live.blade_status[id];
        b.state = 1;
        b.bonded_driver = 1;
        b.field_skills[0] = {skill,level};
        return b;
    };
    add(1001,7,2).field_skills[1] = {7,9}; // first occurrence only
    add(1005,7,2).state = 2; // direct slot, not supplemental
    add(1002,8,1);
    add(1111,8,1).bonded_driver = 0;
    add(1050,33,1);
    add(1012,7,9);
    add(1030,7,5).restricted = true;
    add(1031,7,5).state = 2;
    add(1032,7,5).owner_driver = 3;
    add(1033,7,5).duplicate = true;
    add(1034,7,5).bonded_driver = 0;
    const auto r = field::analyze(db, live);
    assert(r.uncertain && r.blades[0] == 2 && r.blades[1] == 1 && r.blades[2] == 2);
    assert(r.passed == 2 && !r.meets(db.field_checks[0]));
    const auto &skill = r.skills.at(7);
    assert(skill.sources.size() == 7 && skill.total == 4 && skill.best == 2 && skill.next_single == 4);
    assert(r.skills.at(33).total == 5 && r.skills.at(33).best == 1);
    assert(r.skills.at(8).next == 3 && r.skills.at(8).total == 2);
    live.blade_status[1111].field_skills[0].level = 2;
    assert(field::analyze(db, live).passed == 3);
    live.is_torna = true;
    assert(field::analyze(db, live).skills.empty());
}

static void test_party_synergy() {
    world::Index db;
    db.weapon_roles[1] = 2;
    db.hana_roles[10] = 1;
    db.hana_elements[11] = 6;
    db.arts_by_weapon[{1,1}] = {1,2,3,4};
    db.art_details[1].combo_mask = 1;
    db.art_details[2].combo_mask = 2;
    db.art_details[3].combo_mask = 0;
    db.art_details[4].combo_mask = 8;
    db.blade_routes = {{1,1,7}, {6,6,6}, {2,2,1}, {2,3,1}};
    xc2::codex::LiveProgressSnapshot live;
    live.valid = live.in_game = true;
    live.roster.members = {1,4,0,2};
    auto &rex = live.driver_status[1];
    rex.blades[0] = 1001;
    rex.arts[1] = {1,2,3};
    rex.art_levels[4] = 1;
    live.roster.gear[1].blades = {1001,0,0,1002,1003};
    live.driver_status[4].blades[0] = 1005;
    live.driver_status[2].blades[0] = 1004;
    auto add = [&](uint16_t id, uint16_t driver, uint8_t element) {
        auto &b = live.blade_status[id];
        b.owner_driver = driver;
        b.state = 1;
        b.weapon_type = 1;
        b.element = element;
    };
    add(1001,1,1);
    add(1002,1,7);
    add(1003,1,8);
    add(1004,2,2);
    add(1005,4,3);
    live.blade_status[1005].hana_role = 10;
    live.blade_status[1005].hana_element = 11;
    add(1197,0,5);
    live.blade_status[1197].bonded_driver = 1;
    live.blade_status[1197].weapon_type = 2;
    db.arts_by_weapon[{1,2}] = {5};
    db.art_details[5].combo_mask = 4;
    rex.arts[2] = {5,0,0};
    const auto r = synergy::analyze(db, live);
    assert(r.chain_depth == 2 && r.reserves[2].size() == 1 && r.reserves[2][0].blade == 1197);
    assert(!r.elements[5] && r.equipped[2].empty());
    assert(!r.incomplete && r.unknown_arts && r.slots.size() == 3);
    assert(r.roles[1] == 1 && r.roles[2] == 1 && r.elements[6] && r.elements[7]);
    assert(!r.elements[2] && !r.elements[3] && !r.elements[8]);
    assert(r.routes.size() == 2 && r.extra_routes[2] == 1 && !r.extra_routes[3]);
    assert(r.equipped[0].size() == 1 && r.equipped[1].size() == 1);
    assert(r.equipped[3].empty() && r.alternatives[3].size() == 1);
    rex.arts[1][0] = 4;
    live.blade_status[1002].duplicate = true;
    const auto changed = synergy::analyze(db, live);
    assert(changed.chain_depth == 0);
    assert(changed.incomplete && changed.routes.size() == 1 && changed.equipped[0].empty());
    assert(changed.equipped[3].size() == 1 && changed.alternatives[3].empty());
    live.is_torna = true;
    assert(synergy::analyze(db, live).slots.empty());
}

static void test_blade_roster() {
    using namespace blades;
    world::Index idx;
    idx.weapon_roles[1] = 2;
    idx.weapon_roles[16] = 3;
    idx.hana_roles[56031] = 1;
    idx.hana_elements[57006] = 6;
    idx.driver_classes[{0,2,3}] = {"", "Hybrid"};
    LiveProgressSnapshot live;
    live.valid = true;
    live.joined_drivers = {1,2,4};
    live.scenario_flag = 7060;
    auto &rex = live.driver_status[1];
    rex.blades = {1001,0,1197};
    live.driver_status[2] = {};
    live.driver_status[4].blades = {1005,0,0};
    auto add = [&](uint16_t id, uint16_t bond, uint16_t owner, uint8_t wt) -> BladeLiveStatus& {
        auto &b = live.blade_status[id];
        b.state = 1;
        b.bonded_driver = bond;
        b.owner_driver = owner;
        b.weapon_type = wt;
        return b;
    };
    add(1001,1,1,1);
    add(1002,1,1,1);
    add(1197,2,1,16);
    auto &poppi = add(1005,4,4,4);
    poppi.hana_role = 56031;
    poppi.hana_element = 57006;
    auto &b = add(1198,2,0,16);
    assert(driver_class(idx,live,rex)->en == "Hybrid");
    std::swap(rex.blades[0],rex.blades[2]);
    assert(driver_class(idx,live,rex)->en == "Hybrid");
    assert(classify(live,1,1198,b) == State::Cross);
    assert(classify(live,2,1198,b) == State::Candidate);
    assert(classify(live,4,1198,b) == State::Poppi);
    assert(classify(live,1,1002,live.blade_status.at(1002)) == State::Linked);
    assert(classify(live,2,1197,live.blade_status.at(1197)) == State::Busy);
    live.roster.members = {1,2,4};
    add(1012,1,0,17);
    auto rows = collect(idx,live,4);
    assert(rows.size() == 5);
    live.driver_status[2].blades[0] = 1012;
    assert(collect(idx,live,4).size() == 6);
    assert(rows.front().id == 1005 && rows.front().element == 6 && rows.front().role == 1);
    Filter filter{2,1,6,4};
    assert(filter.accepts(rows.front()));
    filter.scope = 1;
    assert(!filter.accepts(rows.front()));
    live.scenario_flag = 7059;
    assert(classify(live,1,1198,b) == State::RexStory);
    b.mercenary = true;
    assert(classify(live,2,1198,b) == State::Merc);
    b.mercenary = false;
    b.state = 2;
    assert(classify(live,2,1198,b) == State::Merc);
    BladeLiveStatus free{};
    free.state = 1;
    for (auto id : {1105,1106,1107,1111}) {
        assert(classify(live,2,id,free) == State::Candidate);
        assert(classify(live,4,id,free) == State::Poppi);
        free.bonded_driver = 1;
        assert(classify(live,2,id,free) == State::Candidate);
        free.owner_driver = 1;
        assert(classify(live,2,id,free) == State::Busy);
        free.owner_driver = free.bonded_driver = 0;
    }
    assert(classify(live,2,1104,free) == State::Unbound);
    live.blade_status.erase(1197);
    assert(!driver_class(idx,live,rex));
    live.is_torna = true;
    assert(collect(idx,live,1).empty());
}

static void test_party_forms() {
    using namespace xc2::formation;
    Roster r{};
    r.members = {1,2,3};
    r.leader_kind = r.secondary_kind = 3;
    r.leader_id = r.control[0] = 1;
    r.scenario = 7042;
    r.unlocked = 3;
    r.gear[1] = {2,{1039,0,1001,1002,1003},{1,0,1,1,1}};
    r.gear[2] = {0,{1004,1106},{2,2}};
    r.gear[3] = {0,{1010},{3}};
    r.records = {{1001,1,1,1,0},{1002,1,1,1,1},{1003,1,1,1,2},
                 {1004,1,2,2,3},{1106,1,2,2,112},{1010,1,3,3,9},{1039,1,1,1,45}};
    r.nia_driver_id = 2;
    r.nia_driver_state = 1;
    r.dormant_nia = {1011,0,1,0,10};
    {
        auto idle = r;
        idle.records.push_back({1015,1,2,0,21});
        idle.overdrives = 2;
        Plan transfer{1,idle,0,0,Change::Overdrive,3,1015};
        auto moved = idle;
        moved.records.back().bond = 3;
        assert(!transfer.matches(moved));
        --moved.overdrives;
        assert(transfer.matches(moved));
        transfer.driver = 2;
        assert(!transfer.valid());
        transfer.driver = 1;
        transfer.before.scenario = 7060;
        assert(transfer.check() == Block::MasterDriver);
        transfer.driver = 3;
        transfer.before.overdrives = 0;
        assert(transfer.check() == Block::NoProtocol);
        transfer.before.records.back().owner = 2;
        assert(transfer.check() == Block::Equipped);
        auto linked = idle;
        linked.linked_form = 0;
        linked.records.push_back({1113,1,2,0,119});
        linked.records.push_back({1114,1,2,0,120});
        Plan dual{1,linked,0,0,Change::Overdrive,3,1113};
        --linked.overdrives;
        linked.records.back().bond = 3;
        assert(!dual.matches(linked));
        linked.records[linked.records.size()-2].bond = 3;
        assert(dual.matches(linked));
        idle.records.push_back({1016,1,3,0,22});
        idle.teams = {1,2,3};
        Plan recall{1,idle,0,0,Change::Recall,1,1015};
        auto &sent = recall.before;
        sent.missions[1] = 17;
        sent.mercs[6] = 1016;
        sent.mercs[11] = 1015;
        for (auto &e : sent.records) if (sent.dispatched(e.id)) e.state = 2;
        assert(recall.matches(idle) && !recall.matches(sent));
        auto partial = idle;
        partial.records.back().state = 2;
        assert(!recall.matches(partial));
        sent.mercs[1] = 1016;
        assert(!recall.valid());
        sent.mercs[1] = 0;
        sent.missions[1] = 0;
        assert(!recall.valid());
    }
    Plan form{1,r,2,2,Change::Aegis,1};
    auto mythra = r;
    mythra.aegis_form = 1;
    mythra.gear[1].slot = 3;
    assert(form.matches(mythra) && !form.matches(r));
    form.before.scenario = 5000;
    assert(form.check() == Block::Story);
    form.native_relaxed = true;
    assert(form.valid());
    form.before = mythra;
    assert(form.matches(r));
    form.before.mercs[3] = 1002;
    assert(!form.valid());
    Plan lead{1,mythra,2,0,Change::LeadBlade,1};
    assert(lead.valid() && lead.blade_target().slot == 0);
    lead.before.gear[1].slot = 0;
    lead.from = 0;
    lead.to = 2;
    assert(lead.matches(mythra));
    Plan blade{1,r,0,0,Change::NiaBlade,2};
    assert(blade.valid());
    auto alt = r;
    alt.members = {1,3};
    alt.gear[2] = {};
    alt.nia_driver_state = 0;
    alt.dormant_nia = {};
    alt.records[3].owner = alt.records[4].owner = alt.records[4].bond = 0;
    alt.records.push_back({1011,1,1,0,10});
    assert(blade.matches(alt));
    blade.before.records.push_back(alt.records.back());
    assert(blade.check() == Block::DualNia);
    blade.before = r;
    blade.before.mercs[0] = 1004;
    assert(!blade.valid());
    Plan equip{1,alt,3,1,Change::Engage,1,1011};
    assert(equip.valid());
    alt.gear[1] = equip.blade_target();
    alt.records.back().owner = 1;
    assert(equip.matches(alt));
    Plan driver{1,alt,1,1,Change::NiaDriver,1};
    auto restored = r;
    restored.members = {1,3,2};
    restored.gear[2] = {0,{1004},{2}};
    restored.records[4].owner = restored.records[4].bond = 0;
    assert(driver.matches(restored));
    restored.records[3].owner = 0;
    assert(!driver.matches(restored));
    driver.before.gear[1].slot = 1;
    assert(!driver.valid());
    r.linked_form = 0;
    r.gear[1].blades[1] = 1113;
    r.gear[1].bonded[1] = 3;
    r.records.push_back({1113,1,3,1,119,1});
    r.records.push_back({1114,1,3,0,120});
    Plan pair{1,r,1,1,Change::Linked,1};
    auto changed = r;
    changed.gear[1].blades[1] = 1114;
    changed.linked_form = 1;
    changed.records[7].owner = changed.records[7].restore = 0;
    changed.records[8].owner = changed.records[8].restore = 1;
    assert(pair.matches(changed));
    pair.before = changed;
    assert(pair.matches(r));
    pair.before.records[7].bond = 2;
    assert(!pair.valid());
}

static void test_formation() {
    using namespace xc2::formation;
    Roster r{};
    r.members = {1,2,3,6,4};
    r.leader_kind = r.secondary_kind = 3;
    r.leader_id = r.control[0] = 1;
    r.scenario = 4000;
    r.gear[1] = {3, {1001,0,1011,1002,1003}};
    r.gear[2] = {0, {1004}};
    r.gear[3] = {2, {1105,0,1010}};
    r.gear[6] = {2, {1014,0,1009}};
    r.gear[4] = {2, {1006,1005,1007}};
    assert(r.editable());
    std::array<uint8_t, 0x240> req{};
    for (unsigned i = 0; i < 5; ++i) {
        auto *row = req.data()+20*i;
        auto id = r.members[i];
        row[0] = uint8_t(id);
        row[4] = uint8_t(r.gear[id].slot);
        std::memcpy(row+8, r.gear[id].blades.data(), 10);
        row[18] = uint8_t(id);
    }
    req[0x134] = 1;
    for (unsigned i = 0; i < 11; ++i) for (unsigned j = 0; j < 11; ++j) {
        Plan p{7,r,i,j};
        const bool swap_eligible = i < 5 && j < 5 && i != j;
        const bool reserve_drop = i < 3 && j == 5;
        const bool eligible = swap_eligible || reserve_drop;
        auto copy = req;
        assert(p.valid() == eligible && prepare(copy.data(), p) == eligible);
        if (!eligible) { assert(copy == req); continue; }
        if (reserve_drop) {
            auto after = r;
            after.members = p.target();
            after.leader_id = after.members[0];
            assert(p.matches(after) && !p.matches(r));
            assert(copy[0x108] == after.leader_id && copy[0x134] == 1);
            continue;
        }
        auto after = r;
        std::swap(after.members[i], after.members[j]);
        after.leader_id = after.members[0];
        assert(p.matches(after) && !p.matches(r));
        assert(copy[0x108] == after.leader_id && copy[0x134] == 1);
        assert(!std::memcmp(copy.data()+i*20, req.data()+j*20, 20));
        assert(!std::memcmp(copy.data()+j*20, req.data()+i*20, 20));
        after.gear[1].bonded[4] = 2;
        assert(!p.matches(after));
        after.gear = r.gear;
        after.gear[1].blades[4] = 0;
        assert(!p.matches(after));
    }
    auto blades = r;
    blades.unlocked = 3;
    blades.gear[3].bonded = {1,0,3};
    Plan swap{7,blades,0,2,Change::SwapBlades,3};
    auto copy = req;
    assert(prepare(copy.data(),swap));
    auto expected = blades;
    expected.gear[3] = {0,{1010,0,1105},{3,0,3}};
    assert(swap.matches(expected) && !swap.matches(blades));
    auto bytes = req;
    bytes[44] = 0;
    bytes[58] = 1;
    std::memcpy(bytes.data()+48,expected.gear[3].blades.data(),6);
    assert(copy == bytes);
    expected.gear[3].bonded = {1,0,3};
    assert(!swap.matches(expected));
    Plan lead{7,blades,2,0,Change::LeadBlade,4};
    expected = blades;
    expected.gear[4].slot = 0;
    assert(lead.matches(expected));
    copy = req;
    assert(prepare(copy.data(),lead));
    bytes = req;
    bytes[84] = 0;
    bytes[98] = 1;
    assert(copy == bytes);
    for (unsigned i = 0; i <= 5; ++i) for (unsigned j = 0; j <= 5; ++j) {
        Plan p{7,blades,i,j,Change::SwapBlades,4};
        assert(p.valid() == (i < 3 && j < 3 && i != j));
        if (p.valid()) {
            auto g = p.blade_target();
            assert(g.blades[g.slot] == 1007);
        }
        p.change = Change::LeadBlade;
        assert(p.valid() == (i == 2 && j < 2));
    }
    for (auto driver : {0u,1u,5u,7u,99u}) {
        auto bad = swap;
        bad.driver = driver;
        assert(!bad.valid());
    }
    auto bad = swap;
    bad.to = 1;
    assert(!bad.valid());
    bad = swap;
    bad.before.unlocked = 2;
    assert(!bad.valid());
    bad = swap;
    bad.before.restricted[3] = true;
    assert(!bad.valid());
    bad = swap;
    bad.before.gear[1].slot = 0;
    bad.driver = 1;
    assert(!bad.valid());
    // A lead change never detaches a free Blade or moves a hidden slot.
    blades.gear[1] = {0,{1001,1011,1039,1002,1003},{1,1,1,1,1}};
    blades.records = {{1039,1,1,1,45,1},{1015,1,1,0,21},{1111,1,0,0,117},
                      {1105,1,1,3,111},{1010,1,3,3,9},{1004,1,2,2,3},{1197,1,2,0,196}};
    Plan kos{7,blades,0,2,Change::LeadBlade,1};
    assert(kos.valid() && kos.blade_target().blades == blades.gear[1].blades);
    kos.before.aegis_form = 1;
    assert(!kos.valid());
    Plan red{7,blades,3,2,Change::EngageLead,1,1015};
    auto target = red.blade_target();
    copy = req;
    copy[4] = 0;
    std::memcpy(copy.data()+8, blades.gear[1].blades.data(), 10);
    assert(prepare(copy.data(), red) && copy[4] == 2 && copy[18] == 1);
    assert(!std::memcmp(copy.data()+8, target.blades.data(), 10));
    assert(!std::memcmp(copy.data()+20, req.data()+20, req.size()-20));
    assert(target.slot == 2 && target.blades[2] == 1015 && target.blades[3] == 1002 && target.blades[4] == 1003);
    expected = blades;
    expected.gear[1] = target;
    expected.records[0].owner = expected.records[0].restore = 0;
    expected.records[1].owner = 1;
    assert(red.matches(expected));
    expected.records[0].restore = 1;
    assert(!red.matches(expected));
    red.change = Change::Engage;
    assert(red.blade_target().slot == 0);
    for (auto i : {0,1,3,4}) { red.to = i; assert(!red.valid()); }
    red.to = 2;
    red.before.mercs[2] = 1015;
    assert(!red.valid());
    red.before.mercs = {};
    red.before.records[1].index++;
    assert(!red.valid());
    Plan fill{7,blades,3,1,Change::Engage,3,1111};
    assert(fill.valid() && fill.blade_target().slot == 2 && fill.blade_target().bonded[1] == 3);
    fill.before.records[2].owner = 2;
    assert(!fill.valid());
    fill.before = blades;
    fill.incoming = 1197;
    assert(fill.check() == Block::Bond);
    Plan remove{7,blades,2,2,Change::Remove,3};
    assert(remove.check() == Block::Story);
    remove.native_relaxed = true;
    assert(remove.valid() && remove.blade_target().slot == 0);
    remove.to = 0;
    expected = blades;
    expected.gear[3] = remove.blade_target();
    expected.records[3].owner = expected.records[3].bond = 0;
    assert(remove.matches(expected));
    expected.records[3].bond = 1;
    assert(!remove.matches(expected));
    Plan last{7,blades,0,0,Change::Remove,2};
    last.before.gear[2].bonded[0] = 2;
    last.before.relaxation_flags = 1;
    assert(last.check() == Block::Last);
    last.change = Change::Engage;
    last.incoming = 1197;
    assert(last.valid() && last.blade_target().slot == 0);
    last.incoming = 1111;
    assert(last.valid());
    last.before.relaxation_flags = 0;
    assert(last.check() == Block::Story);
    last.before.unlocked = 1;
    last.to = 1;
    assert(last.check() == Block::LockedSlot);
    // Transfer a free Blade, with both rows validated before changing either.
    Plan move{7,blades,3,1,Change::Engage,2,1105};
    assert(move.valid() && move.source() == 3 && move.source_slot() == 0);
    assert(move.source_target().blades[0] == 0 && move.source_target().slot == 2);
    assert(move.blade_target().bonded[1] == 2 && !move.borrowing());
    {
        xc2::codex::LiveProgressSnapshot live, preview;
        live.valid = live.in_game = true;
        live.roster = move.before;
        for (auto did : live.roster.members) {
            if (!did) continue;
            const auto &gear = live.roster.gear[did];
            auto &ds = live.driver_status[did];
            std::copy_n(gear.blades.begin(), 3, ds.blades.begin());
            ds.lead_blade = gear.blades[gear.slot];
            live.joined_drivers.insert(did);
            for (auto id : gear.blades) if (id) {
                auto &b = live.blade_status[id];
                b.state = 1;
                b.owner_driver = b.bonded_driver = did;
                b.element = uint8_t(did);
            }
        }
        live.blade_status[1105].field_skills[0] = {7,3};
        const auto untouched = live;
        assert(comparison::project(live, move, preview) && untouched == live);
        assert(preview.driver_status.at(2).blades[1] == 1105 && !preview.driver_status.at(3).blades[0]);
        assert(preview.blade_status.at(1105).owner_driver == 2 && preview.blade_status.at(1105).bonded_driver == 2);
        world::Index db;
        assert(field::analyze(db, preview).skills.at(7).total == 3);
        Plan swap_driver{7,live.roster,2,3};
        assert(comparison::project(live,swap_driver,preview) && preview.roster.members[2] == 6);
        assert(!synergy::analyze(db,preview).elements[3] && synergy::analyze(db,preview).elements[6]);
        assert(field::analyze(db,preview).skills.at(7).sources.front().origin == field::Origin::Reserve);
        assert(!comparison::project(live,move,live));
        for (auto kind : {Change::NiaBlade,Change::NiaDriver,Change::Overdrive,Change::Recall}) {
            auto unsupported = move;
            unsupported.change = kind;
            assert(!comparison::supported(unsupported));
        }
        ++live.roster.scenario;
        assert(!comparison::project(live,move,preview));
    }
    copy = req;
    copy[4] = 0;
    std::memcpy(copy.data()+8, blades.gear[1].blades.data(), 10);
    bytes = copy;
    copy[44] = 1;
    const auto stale = copy;
    assert(!prepare(copy.data(),move) && copy == stale);
    copy = bytes;
    assert(prepare(copy.data(),move));
    assert(copy[38] == 1 && copy[58] == 1 && copy[44] == 2);
    assert(!std::memcmp(copy.data()+28,move.blade_target().blades.data(),6));
    assert(!std::memcmp(copy.data()+48,move.source_target().blades.data(),6));
    expected = blades;
    expected.gear[2] = move.blade_target();
    expected.gear[3] = move.source_target();
    expected.records[3].bond = expected.records[3].owner = 2;
    assert(move.matches(expected));
    expected.gear[3] = blades.gear[3];
    assert(!move.matches(expected));
    move.before.gear[3].slot = 0;
    assert(move.check() == Block::SourceLead);
    move.before.gear[3].blades[2] = 0;
    assert(move.check() == Block::SourceLast);
    move.before = blades;
    move.before.restricted[3] = true;
    assert(!move.valid());

    // Borrow from a reserve Driver, preserve the bond, then reclaim into the vacant slot.
    blades.gear[6].bonded = {6,0,6};
    blades.records.push_back({1014,1,6,6,20});
    Plan loan{7,blades,3,2,Change::Engage,1,1014};
    loan.before.scenario = 7059;
    assert(loan.check() == Block::Awakening);
    loan.before.scenario = 7060;
    assert(loan.valid() && loan.borrowing() && loan.blade_target().bonded[2] == 6);
    expected = loan.before;
    expected.gear[1] = loan.blade_target();
    expected.gear[6] = loan.source_target();
    expected.records[0].owner = expected.records[0].restore = 0;
    expected.records.back().owner = 1;
    assert(!loan.matches(expected) && loan.matches(expected,true));
    expected.records.back().restore = 1;
    assert(loan.matches(expected));
    Plan reclaim{7,expected,3,0,Change::Engage,6,1014};
    assert(reclaim.valid() && reclaim.source() == 1);
    auto returned = expected;
    returned.gear[6] = reclaim.blade_target();
    returned.gear[1] = reclaim.source_target();
    returned.records.back().owner = 6;
    returned.records.back().restore = 0;
    assert(reclaim.matches(returned));
    reclaim.before.gear[1].slot = 2;
    assert(reclaim.check() == Block::SourceLead);
    Plan release{7,expected,2,2,Change::Remove,1};
    assert(release.valid() && release.returning(2));
    returned.gear[6] = expected.gear[6];
    returned.records.back().owner = 0;
    assert(release.matches(returned));
    loan.before = returned;
    assert(loan.valid() && !loan.source() && loan.borrowing());
    loan.before.scenario = 10049;
    assert(!loan.valid());
    Plan p{7,r,0,2};
    req[16] ^= 1;
    assert(!prepare(req.data(), p));
    for (auto scenario : {1000,1001,1031,1032}) {
        p.before.scenario = uint16_t(scenario);
        assert(p.valid() == (scenario == 1000 || scenario == 1032));
    }
    p.before.members[3] = 1;
    assert(!p.valid());
    p.before = r;
    p.before.leader_kind = 4;
    assert(!p.valid());
    p.before = r;
    p.before.members[1] = 0;
    assert(!p.valid());
    p.before = r;
    p.before.control[0] = 3;
    assert(!p.valid());
}

static void test_party_roster() {
    using namespace xc2::codex;
    Bytes base(kBaseOffNgPlus + 64, 0);
    auto put = [&](size_t off, uint16_t v) { std::memcpy(base.data() + off, &v, 2); };
    const auto p = kBaseOffPartyVanguard;
    put(p, 1);
    put(p + 2*kPartySlotStride, 2);
    put(p + 9*kPartySlotStride, 6);
    put(p + 0x3c, 4);
    put(p + 0x40, 1002);
    put(p + 0x44, 3);
    put(p + 0x48, 2);
    const auto d = kBaseOffDrivers;
    put(d + 12, 1);
    put(d + 14, 1);
    put(d + 16, 3);
    put(d + 18, 1001);
    put(d + 22, 1004);
    put(d + 24, 1002);
    put(d + 0x80, 42);
    for (int i = 0; i < 6; ++i) put(d + 0x82 + 2*i, 200+i);
    LiveProgressSnapshot live;
    assert(parse_base_progress(base.data(), base.size(), live, ProgressSource::Live));
    assert(live.roster.members[1] == 0 && live.roster.members[2] == 2 && live.roster.members[9] == 6);
    assert(live.active_party_drivers == std::vector<uint16_t>({1, 2}));
    assert(live.roster.leader_kind == 4 && live.roster.leader_id == 1002);
    const auto &ds = live.driver_status.at(1);
    assert(ds.level == 42 && ds.lead_blade == 1002 && ds.blades[1] == 0 && ds.blades[2] == 1004);
    for (int i = 0; i < 6; ++i) assert(ds.base_stats[i] == 200+i);
    auto other = live;
    other.roster.members[9] = 4;
    assert(other != live);
    other = live;
    other.roster.leader_id = 1001;
    assert(other != live);
    put(p + 0x3c, 3);
    put(p + 0x40, 2);
    put(p + 9*kPartySlotStride, 17);
    put(d + 16, 0xffff);
    put(d + 0x80, 100);
    assert(parse_base_progress(base.data(), base.size(), other, ProgressSource::TitleSave));
    assert(other.roster.leader_id == 2 && other.roster.members[9] == 0);
    assert(!other.driver_status.at(1).level && !other.driver_status.at(1).lead_blade);
    assert(parse_base_progress(base.data(), base.size(), other, ProgressSource::Live, true));
    assert(other.roster == PartyRoster{} && other.driver_status.empty());
}

static void test_codex_progress() {
    using namespace xc2::codex;
    using BG = xc2::guide::world::BladeGroup;

    // 1. Fresh/no-save state (valid == false): Chapter 1 safe defaults, spoilers locked, free_view unlocks all
    LiveProgressSnapshot empty{};
    assert(evaluate_driver_unlock(1, false, empty, false).unlocked);   // Rex Ch1
    assert(evaluate_driver_unlock(2, false, empty, false).unlocked);   // Nia Ch1
    assert(!evaluate_driver_unlock(5, false, empty, false).unlocked);  // Vandham Ch3
    assert(!evaluate_driver_unlock(6, false, empty, false).unlocked);  // Morag Ch4
    assert(!evaluate_driver_unlock(3, false, empty, false).unlocked);  // Zeke Ch5
    assert(!evaluate_driver_unlock(17, true, empty, false).unlocked);  // Lora (Torna/Ch7)
    assert(evaluate_driver_unlock(17, true, empty, true).unlocked);    // Free View unlocks all
    assert(!evaluate_driver_outfit_unlock(1, "pc/pc000102", empty, false).unlocked); // Master Driver Ch8
    assert(evaluate_driver_outfit_unlock(1, "pc/pc000102", empty, true).unlocked);
    assert(evaluate_driver_outfit_unlock(1, "pc/pc000101", empty, false).unlocked);

    assert(evaluate_blade_unlock(1001, BG::Story, empty, false).unlocked);   // Pyra
    assert(evaluate_blade_unlock(1051, BG::Common, empty, false).unlocked);  // Common
    assert(!evaluate_blade_unlock(1002, BG::Story, empty, false).unlocked);  // Mythra Ch3
    assert(!evaluate_blade_unlock(1011, BG::Story, empty, false).unlocked);  // Nia Blade Ch7
    assert(!evaluate_blade_unlock(1003, BG::Story, empty, false).unlocked);  // Pneuma Ch8
    assert(!evaluate_blade_unlock(1007, BG::Story, empty, false).unlocked);  // Poppi QTpi Ch8
    assert(!evaluate_blade_unlock(1020, BG::Rare, empty, false).unlocked);   // Rare unowned
    assert(!evaluate_blade_unlock(1042, BG::TornaNg, empty, false).unlocked);// Torna NG+
    assert(!evaluate_blade_unlock(1127, BG::TornaVanguard, empty, false).unlocked);

    // 2. Chapter 5 progress + owned Rare Blade #1020 + Mythra
    LiveProgressSnapshot ch5{};
    ch5.valid = true;
    ch5.in_game = true;
    ch5.scenario_flag = 5020;
    ch5.chapter = chapter_from_scenario(ch5.scenario_flag);
    assert(ch5.chapter == 5);
    ch5.owned_blades.insert(1020);
    assert(evaluate_driver_unlock(5, false, ch5, false).unlocked);
    assert(evaluate_driver_unlock(6, false, ch5, false).unlocked);
    assert(evaluate_driver_unlock(3, false, ch5, false).unlocked);
    assert(!evaluate_driver_unlock(17, true, ch5, false).unlocked);
    assert(evaluate_blade_unlock(1002, BG::Story, ch5, false).unlocked);
    assert(evaluate_blade_unlock(1008, BG::Story, ch5, false).unlocked);
    assert(evaluate_blade_unlock(1010, BG::Story, ch5, false).unlocked);
    assert(!evaluate_blade_unlock(1014, BG::Story, ch5, false).unlocked);   // Roc Ch6
    assert(!evaluate_blade_unlock(1011, BG::Story, ch5, false).unlocked);   // Nia Blade Ch7
    assert(!evaluate_blade_unlock(1003, BG::Story, ch5, false).unlocked);   // Pneuma Ch8
    assert(evaluate_blade_unlock(1020, BG::Rare, ch5, false).unlocked);    // Owned Rare
    assert(!evaluate_blade_unlock(1021, BG::Rare, ch5, false).unlocked);   // Unowned Rare
    assert(!evaluate_blade_outfit_unlock(1010, "bl/bl000902", ch5, false).unlocked); // Pandoria no glasses Ch8
    assert(!evaluate_blade_outfit_unlock(1040, "bl/bl900001", ch5, false).unlocked); // Herald berserk

    // 3. Chapter 8 + NG+ + Torna mode checks
    LiveProgressSnapshot ch8 = ch5;
    ch8.scenario_flag = 8010;
    ch8.chapter = 8;
    assert(evaluate_driver_outfit_unlock(1, "pc/pc000102", ch8, false).unlocked);
    assert(evaluate_blade_unlock(1011, BG::Story, ch8, false).unlocked);
    assert(evaluate_blade_unlock(1003, BG::Story, ch8, false).unlocked);
    assert(evaluate_blade_unlock(1007, BG::Story, ch8, false).unlocked);
    assert(evaluate_blade_outfit_unlock(1010, "bl/bl000902", ch8, false).unlocked);
    assert(!evaluate_blade_unlock(1042, BG::TornaNg, ch8, false).unlocked); // Still locked without NG+
    LiveProgressSnapshot ngp = ch8;
    ngp.ng_plus = true;
    assert(evaluate_blade_unlock(1042, BG::TornaNg, ngp, false).unlocked);
    assert(evaluate_blade_unlock(1021, BG::Rare, ngp, false).unlocked);
    assert(evaluate_blade_outfit_unlock(1040, "bl/bl900001", ngp, false).unlocked);
    LiveProgressSnapshot torna{};
    torna.valid = true;
    torna.is_torna = true;
    assert(evaluate_driver_unlock(17, true, torna, false).unlocked);
    assert(evaluate_blade_unlock(1127, BG::TornaVanguard, torna, false).unlocked);
    assert(evaluate_blade_unlock(1002, BG::Story, torna, false).unlocked);

    // 4. Weapon unlock inherits exclusive owner; Core Chip weapons always unlocked
    std::vector<world::BladeEntry> blades;
    world::BladeEntry b_pneuma{}; b_pneuma.id = 1003; b_pneuma.group = BG::Story;
    world::BladeEntry b_rare{};   b_rare.id = 1020;   b_rare.group = BG::Rare;
    blades.push_back(b_pneuma);
    blades.push_back(b_rare);
    world::WeaponEntry w_chip{};   w_chip.is_exclusive = false;
    world::WeaponEntry w_pneuma{}; w_pneuma.is_exclusive = true; w_pneuma.exclusive_owner_id = 1003;
    world::WeaponEntry w_rare{};   w_rare.is_exclusive = true;   w_rare.exclusive_owner_id = 1020;
    assert(evaluate_weapon_unlock(w_chip, blades, ch5, false).unlocked);
    assert(!evaluate_weapon_unlock(w_pneuma, blades, ch5, false).unlocked);
    assert(evaluate_weapon_unlock(w_pneuma, blades, ch8, false).unlocked);
    assert(evaluate_weapon_unlock(w_rare, blades, ch5, false).unlocked);

    // 5. Monster unlock + historical GfData fusion + Sidecar JSON round-trip & atomic write
    SidecarProgress sc{};
    sc.record_seen(705);
    sc.record_kill(705);
    sc.record_named_kill(705, 95);
    sc.record_named_kill(705, 62);
    sc.record_named_kill(705, 80); // slower than 62 -> keep 62
    assert(sc.best_clear_time_for(705) == 62);
    assert(format_clear_time(62) == "1:02");
    assert(format_clear_time(3665) == "1:01:05");
    sc.achievements.push_back("first_unique");
    sc.wardrobe_unlocks.push_back("rex_master");

    SidecarProgress legacy;
    assert(parse_sidecar_json(R"({"wardrobe_unlocks":["legacy"]})", legacy));
    assert(legacy.wardrobe_presets[0].empty() && legacy.wardrobe_unlocks.at(0) == "legacy");
    assert(!parse_sidecar_json(R"({"wardrobe_presets":[{"name":"A","name":"B"}]})", legacy));
    fitting::Options options{{"wardrobe_rex", {"game", "classic", "master_driver"}}};
    auto& look = sc.wardrobe_presets[7];
    look = {{"name", "A\"B\\C"}, {"wardrobe", "true"}, {"weapon_transmog", "false"},
            {"weapon_transmog_slots", "1001:2,3;1002:4,0"}, {"wardrobe_rex", "master_driver"}};
    auto weapons_ok = [](uint32_t id, auto slot) {
        return (id == 1001 && slot.r == 2 && slot.l == 3) || (id == 1002 && slot.r == 4 && !slot.l);
    };
    assert(fitting::validate(look, options, weapons_ok));
    assert(fitting::slot_for(1075) == fitting::slot_for(1001));
    auto bad = look;
    bad["unrelated_ini_key"] = "1";
    assert(!fitting::validate(bad, options, weapons_ok));
    bad = look;
    bad["weapon_transmog_slots"] += ";1009:65536,1";
    assert(!fitting::validate(bad, options, weapons_ok));
    bad["weapon_transmog_slots"] = "1002:2,3";
    assert(!fitting::validate(bad, options, weapons_ok));
    options.at("wardrobe_rex").erase("master_driver");
    assert(!fitting::validate(look, options, weapons_ok));
    sc.wardrobe_presets[0] = look;
    sc.wardrobe_presets[0]["name"] = "First";
    std::vector<world::OutfitVariant> outfits{{"a", {}, {}, true}, {"b", {}, {}},
                                              {"c", {}, {}, false, false, "master_driver"}};
    assert(fitting::find_pick(outfits, "master_driver") == 2);
    assert(fitting::find_pick(outfits, "classic") == 0);
    assert(fitting::find_pick(outfits, "") == -1);
    assert(fitting::find_pick(outfits, "missing") == -1);
    const std::string json = serialize_sidecar_json(sc);
    SidecarProgress parsed{};
    assert(parse_sidecar_json(json, parsed));
    assert(parsed.schema_version == 1);
    assert(parsed.monsters.size() == 1);
    assert(parsed.monsters.at(705).kills == 1);
    assert(parsed.monsters.at(705).named_kills == 3);
    assert(parsed.monsters.at(705).best_clear_time == 62);
    assert(parsed.achievements.size() == 1 && parsed.achievements[0] == "first_unique");
    assert(parsed.wardrobe_unlocks.size() == 1 && parsed.wardrobe_unlocks[0] == "rex_master");

    // Atomic file round-trip in temp directory + sibling path invariant
    const auto tmp_save = std::filesystem::temp_directory_path() / "xc2_test_save_301";
    const auto codex_p = codex_progress_path_for(tmp_save);
    assert(path_to_u8(codex_p).find("xc2_test_save_301_codex") != std::string::npos);
    assert(save_sidecar_atomic(codex_p, sc));
    SidecarProgress reloaded{};
    assert(load_sidecar_file(codex_p, reloaded));
    assert(reloaded.wardrobe_presets == sc.wardrobe_presets);
    assert(reloaded.monsters.at(705) == sc.monsters.at(705));
    std::error_code ec;
    std::filesystem::remove_all(codex_p.parent_path(), ec);

    // Historical GfData fusion & binary .sav read-only parser
    std::vector<uint8_t> fake_sav(kSaveFileHeaderBias + kBaseOffNgPlus + 64u, 0);
    std::memcpy(fake_sav.data(), &kBf2SaveMagic, 4);
    const uint16_t sf = 6015;
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffScenarioFlag, &sf, 2);
    fake_sav[kSaveFileHeaderBias + kBaseOffNgPlus] = 0;
    // Owned Blade 1025 in slot 3, unowned Blade 1026 in slot 4
    const uint16_t one16 = 1, b1025 = 1025, b1026 = 1026;
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffBladeTable + 3 * kBladeSlotStride + 0, &one16, 2);
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffBladeTable + 3 * kBladeSlotStride + 6, &b1025, 2);
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffBladeTable + 4 * kBladeSlotStride + 6, &b1026, 2);
    // BookID 10 -> 19 native kills; BookID 11 -> seen bit only
    const uint32_t k19 = 19;
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffBookKills + (10 + kBookKillIndexBias) * 4, &k19, 4);
    const uint32_t bit_idx = kBookSeenBitBase + 11;
    const uint32_t word_val = 1u << (bit_idx & 31u);
    std::memcpy(fake_sav.data() + kSaveFileHeaderBias + kBaseOffBookSeenBits + (bit_idx >> 5u) * 4, &word_val, 4);

    LiveProgressSnapshot from_sav{};
    assert(parse_bf2_save_codex_progress(fake_sav.data(), fake_sav.size(), from_sav));
    assert(from_sav.valid && !from_sav.in_game && from_sav.chapter == 6 && !from_sav.ng_plus);
    assert(from_sav.owns_blade(1025) && !from_sav.owns_blade(1026));
    assert(from_sav.native_kills_for(10) == 19 && from_sav.native_seen_for(11));

    // Fusion picks max(sidecar, native) and unlocks encountered/defeated late-story monsters
    assert(effective_monster_kills(705, 10, sc, from_sav) == 19); // native 19 > sidecar 3
    assert(effective_monster_kills(705, 99, sc, from_sav) == 3);  // sidecar 3 > native 0
    world::Entry late_mon{};
    late_mon.config = 999;
    late_mon.book = 50;
    late_mon.scenarioMin = 9001; // Ch9
    assert(!evaluate_monster_unlock(late_mon, sc, from_sav, false).unlocked);
    assert(evaluate_monster_unlock(late_mon, sc, from_sav, true).unlocked);
    late_mon.book = 11; // seen in native .sav -> unlocked even at Ch6!
    assert(evaluate_monster_unlock(late_mon, sc, from_sav, false).unlocked);
}

static void test_voice_curation() {
    using namespace xc2::voice;
    // 1. Wwise FNV-1 32-bit hashes verified against 3.0.1 jp.pck / en.pck
    assert(fnv1_32("Voice_voice") == 0x63d3a09au);
    assert(fnv1_32("VOICE_VOICE") == 0x63d3a09au);
    assert(fnv1_32("Voice_voice_ira") == 0xcb72c985u);

    // 2. Event name parsing (8-digit, 9-digit, suffixed takes, invalid names)
    uint16_t sp = 0, nn = 0;
    uint8_t kk = 0;
    assert(parse_voice_event_meta("voice_01440101_Play", sp, kk, nn) && sp == 1 && kk == 44 && nn == 1);
    assert(parse_voice_event_meta("voice_701440302_Play", sp, kk, nn) && sp == 701 && kk == 44 && nn == 3);
    assert(parse_voice_event_meta("voice_15530101a_Play", sp, kk, nn) && sp == 15 && kk == 53 && nn == 1);
    assert(parse_voice_event_meta("voice_504840103_Play", sp, kk, nn) && sp == 504 && kk == 84 && nn == 1);
    assert(!parse_voice_event_meta("mock_banter_1", sp, kk, nn));
    assert(!parse_voice_event_meta("blade_change_Play", sp, kk, nn));

    // 3. Curation, official MnuVoice pinning, grunt exclusion, (kk,nn) dedup, mood & pose hints
    std::unordered_map<std::string, CueEntry> cues;
    auto add = [&](const char *k, uint16_t sid, VoicePriority pr, float dur, const char *txt) {
        CueEntry c{};
        c.key = k;
        c.speaker_id = sid;
        c.priority = pr;
        c.duration_sec = dur;
        c.text_full = txt;
        cues[k] = std::move(c);
    };
    add("voice_11050401_Play", 11, VoicePriority::P1_Tactical, 2.2f, "Official battle showcase line.");
    add("voice_11840102_Play", 11, VoicePriority::P0_StoryAndBanter, 3.6f, "Official bond growth showcase line.");
    add("voice_11440101_Play", 11, VoicePriority::P0_StoryAndBanter, 5.1f, "Long post-battle banter take 1 with full personality.");
    add("voice_11440102_Play", 11, VoicePriority::P0_StoryAndBanter, 4.8f, "Long post-battle banter take 2 same nn group.");
    add("voice_11440201_Play", 11, VoicePriority::P0_StoryAndBanter, 4.9f, "Second distinct banter conversation.");
    add("voice_11880101_Play", 11, VoicePriority::P0_StoryAndBanter, 4.3f, "Favorite pouch item long dialogue line.");
    add("voice_11350101_Play", 11, VoicePriority::P1_Tactical, 2.6f, "Special attack declaration line!");
    add("voice_11390101_Play", 11, VoicePriority::P1_Tactical, 1.5f, "Signature battle art callout!");
    add("voice_11080101_Play", 11, VoicePriority::P1_Tactical, 1.9f, "Danger warning low HP line!");
    add("voice_11500101_Play", 11, VoicePriority::P3_Blacklist, 0.3f, "Hah!");
    add("voice_11460101_Play", 11, VoicePriority::P1_Tactical, 0.6f, "Rex!");
    add("voice_01440101_Play", 1,  VoicePriority::P0_StoryAndBanter, 5.0f, "Other speaker line ignored.");
    add("mock_banter_1",       11, VoicePriority::P0_StoryAndBanter, 3.0f, "Mock cue ignored.");

    const std::array<std::string, 3> menu_v = {"voice_11050401_Play", "voice_11840102_Play", ""};
    const auto cur = curate_speaker_voices(11, cues, menu_v, [](const std::string &) { return true; });
    assert(cur.all.size() == 11); // excludes speaker 1 & mock_banter_1
    assert(cur.all_idx.size() == 11);
    assert(cur.featured_idx.size() >= 6);
    // Official MnuVoice1 and MnuVoice2 must be pinned first
    assert(cur.all[cur.featured_idx[0]].event_name == "voice_11050401_Play" && cur.all[cur.featured_idx[0]].is_official_menu);
    assert(cur.all[cur.featured_idx[1]].event_name == "voice_11840102_Play" && cur.all[cur.featured_idx[1]].is_official_menu);
    // Grunts (KK=50, P3) and micro name call (KK=46, 0.6s) excluded from Featured, Daily, Combat
    for (size_t idx : cur.featured_idx) {
        assert(cur.all[idx].kk != 50 && cur.all[idx].kk != 46);
    }
    for (size_t idx : cur.daily_idx) {
        assert(cur.all[idx].kk != 50 && cur.all[idx].kk != 46);
    }
    for (size_t idx : cur.combat_idx) {
        assert(cur.all[idx].kk != 50 && cur.all[idx].kk != 46);
    }
    // Banter nn=1 should be deduplicated in Featured (take 1 picked, take 2 skipped)
    int banter_nn1 = 0;
    for (size_t idx : cur.featured_idx) {
        if (cur.all[idx].kk == 44 && cur.all[idx].nn == 1) ++banter_nn1;
    }
    assert(banter_nn1 == 1);
    // Mood & Pose hint checks
    assert(mood_for_kk(35) == VoiceMood::Shout && pose_hint_for_kk(35) == VoicePoseHint::Special);
    assert(mood_for_kk(39) == VoiceMood::Shout && pose_hint_for_kk(39) == VoicePoseHint::Art);
    assert(mood_for_kk(8)  == VoiceMood::Wince && pose_hint_for_kk(8)  == VoicePoseHint::Hit);
    assert(mood_for_kk(44) == VoiceMood::Warm  && pose_hint_for_kk(44) == VoicePoseHint::None);
    assert(mood_for_kk(5)  == VoiceMood::Fierce && pose_hint_for_kk(5) == VoicePoseHint::BattleIdle);

    // 4. Synthetic AKPK + BKHD v154 HIRC + WEM Opus 0x3041 binary parser tests
    Bytes akpk(0x1C + 4 + 24 + 24, 0);
    std::memcpy(akpk.data(), "AKPK", 4);
    set(akpk, 4, static_cast<uint32_t>(akpk.size() - 8));
    set(akpk, 8, 1);
    set(akpk, 12, 4);  // lang_sz
    set(akpk, 16, 24); // bnk_sz (cnt=1 + 20B)
    set(akpk, 20, 24); // stm_sz (cnt=1 + 20B)
    const size_t boff = 0x1C + 4;
    set(akpk, boff, 1);
    set(akpk, boff + 4, fnv1_32("Voice_voice"));
    set(akpk, boff + 8, 16);   // mult
    set(akpk, boff + 12, 128); // sz
    set(akpk, boff + 16, 10);  // off -> 160
    const size_t soff = boff + 24;
    set(akpk, soff, 1);
    set(akpk, soff + 4, 77777u);
    set(akpk, soff + 8, 4);    // mult
    set(akpk, soff + 12, 512); // sz
    set(akpk, soff + 16, 100); // off -> 400
    AkpkIndex aidx;
    assert(parse_akpk_header(akpk.data(), akpk.size(), aidx));
    assert(aidx.banks.at(fnv1_32("Voice_voice")).offset == 160 && aidx.banks.at(fnv1_32("Voice_voice")).size == 128);
    assert(aidx.wems.at(77777u).offset == 400 && aidx.wems.at(77777u).size == 512);
    AkpkIndex bad_idx;
    assert(!parse_akpk_header(akpk.data(), 12, bad_idx));

    // Synthetic BKHD v154 + HIRC (Event 4 -> Action 3 -> Sound 2 -> WEM 77777)
    Bytes bnk;
    auto push_u8 = [&](uint8_t v) { bnk.push_back(v); };
    auto push_u32 = [&](uint32_t v) {
        const size_t at = bnk.size();
        bnk.resize(at + 4);
        std::memcpy(bnk.data() + at, &v, 4);
    };
    auto push_tag = [&](const char *t) { for (int i = 0; i < 4; ++i) bnk.push_back(static_cast<uint8_t>(t[i])); };
    push_tag("BKHD"); push_u32(8); push_u32(154); push_u32(fnv1_32("Voice_voice"));
    // HIRC body: count=3, Event(oid=hash, body=[1, action_id=10]), Action(oid=10, body=[0,0, sound_id=20]), Sound(oid=20, body=[0,0,0,0, 1, wem=77777])
    const uint32_t ev_h = fnv1_32("voice_11050401_Play");
    const uint32_t hirc_sz = 4 + (5 + 4 + 5) + (5 + 4 + 6) + (5 + 4 + 9);
    push_tag("HIRC"); push_u32(hirc_sz); push_u32(3);
    push_u8(4); push_u32(4 + 5); push_u32(ev_h); push_u8(1); push_u32(10);
    push_u8(3); push_u32(4 + 6); push_u32(10); push_u8(0); push_u8(0); push_u32(20);
    push_u8(2); push_u32(4 + 9); push_u32(20); push_u32(0); push_u8(1); push_u32(77777u);
    std::unordered_map<uint32_t, AkpkEntry> ev_map;
    assert(parse_bnk_events(bnk.data(), bnk.size(), aidx.wems, ev_map) == 1);
    assert(ev_map.at(ev_h).offset == 400 && ev_map.at(ev_h).size == 512);

    // Synthetic WEM Opus (0x3041)
    Bytes wem;
    auto wpush_u16 = [&](uint16_t v) { wem.push_back(uint8_t(v & 0xFF)); wem.push_back(uint8_t(v >> 8)); };
    auto wpush_u32 = [&](uint32_t v) { const size_t at = wem.size(); wem.resize(at + 4); std::memcpy(wem.data() + at, &v, 4); };
    auto wpush_tag = [&](const char *t) { for (int i = 0; i < 4; ++i) wem.push_back(static_cast<uint8_t>(t[i])); };
    wpush_tag("RIFF"); wpush_u32(0); wpush_tag("WAVE");
    wpush_tag("fmt "); wpush_u32(34);
    wpush_u16(0x3041); wpush_u16(1); wpush_u32(48000); wpush_u32(0); wpush_u16(0); wpush_u16(0); wpush_u16(0);
    wpush_u16(960); wpush_u32(0); wpush_u32(96000); wpush_u32(0); wpush_u16(312);
    wpush_tag("seek"); wpush_u32(4); wpush_u16(12); wpush_u16(14);
    wpush_tag("data"); wpush_u32(26); wem.resize(wem.size() + 26, 0xAA);
    WemOpusInfo wi;
    assert(parse_wem_opus(wem.data(), wem.size(), wi));
    assert(wi.channels == 1 && wi.sample_rate == 48000 && wi.pre_skip == 312 && wi.total_samples == 96000);
    assert(wi.packet_sizes.size() == 2 && wi.packet_sizes[0] == 12 && wi.packet_sizes[1] == 14);
    assert(wi.duration_sec > 1.99f && wi.duration_sec < 2.01f);

    // 5. Neutral featured tag ("精选" / "Featured") + no-subtitle-pack graceful audio-only fallback
    assert(std::string(kk_tag_label(5, true, false)) == "精选");
    assert(std::string(kk_tag_label(5, true, true)) == "Featured");
    const std::unordered_set<std::string> fake_pck_events = {
        "voice_15120101_Play",
        "voice_15840101a_Play",
        "voice_15440101a_Play",
        "voice_15350101a_Play",
    };
    const std::array<std::string, 3> poppi_mv = {"voice_15120101_Play", "", ""};
    const auto fb = build_pack_only_voices(15, poppi_mv, false, [&](const std::string &ev) {
        return fake_pck_events.count(ev) != 0;
    });
    assert(fb.subtitle_pack_missing);
    assert(fb.all.size() == 4);
    assert(fb.featured_idx.size() == 4);
    assert(!fb.daily_idx.empty() && !fb.combat_idx.empty());
    assert(fb.all[fb.featured_idx[0]].event_name == "voice_15120101_Play" && fb.all[fb.featured_idx[0]].is_official_menu);
}

static void test_p3_team_draft_and_active_party() {
    using namespace xc2::codex;
    using namespace xc2::guide::fitting;

    // 1. Active party parsing from synthetic bf2savefile.sav (Base Game + Aegis Mythra rule)
    std::vector<uint8_t> sav(kSaveFileHeaderBias + kBaseOffNgPlus + 16u, 0u);
    std::memcpy(sav.data(), &kBf2SaveMagic, 4);
    uint8_t *base = sav.data() + kSaveFileHeaderBias;
    const uint16_t ch5 = 5010u;
    std::memcpy(base + kBaseOffScenarioFlag, &ch5, 2);
    // Party slots: Rex (1), Nia (2), Morag (6)
    const uint16_t party_ids[3] = {1u, 2u, 6u};
    for (size_t s = 0; s < 3u; ++s) {
        std::memcpy(base + kBaseOffPartyVanguard + s * kPartySlotStride, &party_ids[s], 2);
    }
    // Rex blades: Pyra (1001), Common Male Megalance (1052), Sever story row (1042 -> canon 1049)
    const uint16_t rex_bl[3] = {1001u, 1052u, 1042u};
    std::memcpy(base + kBaseOffDrivers + 0u * kDriverStride + kDriverOffBlades, rex_bl, 6);
    // Nia blades: Dromarch (1004)
    const uint16_t nia_bl[3] = {1004u, 0u, 0u};
    std::memcpy(base + kBaseOffDrivers + 1u * kDriverStride + kDriverOffBlades, nia_bl, 6);
    // Morag (did=6, index 5) equips a live Common Blade instance in GfDataBlade slot 205 (bid=1206 > 1200)
    const uint16_t morag_bl[3] = {1206u, 0u, 0u};
    std::memcpy(base + kBaseOffDrivers + 5u * kDriverStride + kDriverOffBlades, morag_bl, 6);
    {
        uint8_t *cb = base + kBaseOffBladeTable + 205u * kBladeSlotStride;
        const uint16_t acq = 1u, own = 6u, bid = 1206u;
        std::memcpy(cb + 0u, &acq, 2);
        std::memcpy(cb + 4u, &own, 2);
        std::memcpy(cb + 6u, &bid, 2);
        cb[0x821u] = 16u;  // Knuckle Claws
        cb[0x822u] = 3u;
        cb[0x823u] = 7u;
        cb[2] = 1;
        base[0x109940] = 1;
        std::memcpy(base+0x1098c8, &bid, 2);
        base[kBaseOffBookSeenBits+0x89ff/8] |= 0x80;
        std::memcpy(cb + 0x70cu, "bl/bl200101", 12);
        std::memcpy(cb + 0x734u, "bl/bl200101", 12);
        std::memcpy(cb + 0x858u, "TestCommon", 11);
    }

    LiveProgressSnapshot snap{};
    assert(parse_bf2_save_codex_progress(sav.data(), sav.size(), snap));
    assert(snap.in_active_party_blade(1206u));
    assert(snap.live_common_blades.size() == 1u);
    assert(snap.live_common_blades[0].element == 7 && snap.unlocked_slots == 2);
    const auto &common = snap.blade_status.at(1206);
    assert(common.element == 7 && common.owner_driver == 6 && common.bonded_driver == 1 && common.mercenary);
    assert(snap.live_common_blades[0].id == 1206u && snap.live_common_blades[0].wpn_type == 16u &&
           snap.live_common_blades[0].model == "bl/bl200101" && snap.live_common_blades[0].name == "TestCommon");
    static_assert(1206u - xc2::weapon_transmog::kBladeIdMin < xc2::weapon_transmog::kBladeSlotCount);
    assert(snap.source() == ProgressSource::TitleSave);
    LiveProgressSnapshot field;
    assert(parse_base_progress(base, sav.size() - kSaveFileHeaderBias, field, ProgressSource::Live));
    assert(field.source() == ProgressSource::Live);
    assert(field.paired(1, 1001) && field.paired(2, 1004));
    assert(!field.paired(1, 1002) && !field.paired(1, 1004) && !snap.paired(1, 1001));
    field.in_game = false;
    assert(field == snap);
    assert(parse_base_progress(base, sav.size() - kSaveFileHeaderBias, field, ProgressSource::Live, true));
    assert(field.is_torna && !field.has_active_party());
    assert(!parse_base_progress(base, 16, field, ProgressSource::Live));
    assert(field.source() == ProgressSource::Unknown);
    assert(snap.has_active_party());
    assert(snap.active_party_rank_driver(1u) == 0);
    assert(snap.active_party_rank_driver(2u) == 1);
    assert(snap.active_party_rank_driver(6u) == 2);
    assert(!snap.in_active_party_driver(4u));
    assert(snap.in_active_party_blade(1001u));
    assert(snap.in_active_party_blade(1002u));  // Mythra auto-included on Rex at Ch.5
    assert(snap.in_active_party_blade(1052u));  // Common Blade in active party
    assert(snap.in_active_party_blade(1042u));  // Sever canonical alias 1042 <-> 1049
    assert(snap.in_active_party_blade(1049u));
    assert(snap.in_active_party_blade(1004u));
    assert(!snap.in_active_party_blade(1009u));
    assert(torna_hero_to_blade_id(20u) == 1127u && torna_hero_to_blade_id(25u) == 1132u);
    assert(torna_hero_to_blade_id(17u) == 0u);

    // 2. TeamDraft 3-state separation (Applied vs Staged Draft vs Persistent Preset)
    TeamLook live{
        {"name", ""},
        {clothes_on, "false"},
        {weapon_on, "false"},
        {weapons, "1001:99,0"},  // dormant F1 weapon while switch OFF
        {"wardrobe_rex", "game"},
        {"wardrobe_nia", "fancy_sundress"},  // dormant F1 outfit while switch OFF
        {"wardrobe_pyra", "game"},
    };
    TeamDraft td{};
    td.reset_from_applied(live);
    assert(!td.dirty());
    assert(td.build_apply_changes().empty());
    assert(!td.outfit_is_applied("wardrobe_nia"));
    assert(!td.weapon_is_applied(1001u));

    // Old inactive F1 overrides may refer to missing mods or locked weapons.
    td.restore_character_stock("wardrobe_nia", 1001u);
    assert(td.desired == live);
    const auto visible = active_look(td.desired);
    assert(visible.at(weapons).empty() && visible.at("wardrobe_nia") == "game");
    td.desired[weapon_on] = "true";
    assert(td.build_apply_changes().size() == 1 && td.desired_weapon(1001u).r == 99);
    td.discard();

    // Stage Rex outfit from wardrobe=false -> dormant Nia cleared to "game", only Rex changes!
    td.set_outfit("wardrobe_rex", "prototype_suit");
    assert(td.dirty());
    assert(td.outfit_is_dirty("wardrobe_rex"));
    assert(!td.outfit_is_dirty("wardrobe_nia"));
    assert(td.desired_outfit("wardrobe_nia") == "game");
    assert(td.desired.at(clothes_on) == "true");
    // Reverting Rex back to "game" restores clean Applied state (zero reload!)
    td.set_outfit("wardrobe_rex", "game");
    assert(!td.dirty());
    assert(td.build_apply_changes().empty());

    // Multi-character staging: Rex + Pyra outfits + Pyra weapon + Lora (Torna Driver 1124) + Common 1052
    td.set_outfit("wardrobe_rex", "master_driver");
    td.set_outfit("wardrobe_pyra", "blue_sky");
    td.set_weapon(1001u, wt::TransmogSlot{110u, 0u});
    td.set_weapon(1124u, wt::TransmogSlot{386u, 0u});  // Torna Driver Lora DefBlade1
    td.set_weapon(1052u, wt::TransmogSlot{222u, 0u});  // Common Blade Male Megalance
    const auto sum = td.summary();
    assert(sum.outfit_changes == 2u && sum.weapon_changes == 3u && sum.total_items() == 5u);
    assert(td.outfit_is_dirty("wardrobe_rex") && td.outfit_is_dirty("wardrobe_pyra"));
    assert(td.weapon_is_dirty(1001u) && td.weapon_is_dirty(1124u) && td.weapon_is_dirty(1052u));
    const auto batch = td.build_apply_changes();
    assert(!batch.empty());

    // Lock all unique defaults (including canonical alias 1042 -> 1049 and Torna 1124)
    const std::vector<std::pair<uint32_t, uint32_t>> uniq_defs = {
        {1001u, wt::pack_slot({101u, 0u})},
        {1042u, wt::pack_slot({367u, 0u})},
        {1124u, wt::pack_slot({386u, 0u})},
    };
    assert(td.lock_all_unique_weapons(uniq_defs) == 3u);
    assert(td.desired_weapon(1001u).r == 101u);
    assert(td.desired_weapon(1049u).r == 367u);
    assert(td.desired_weapon(1124u).r == 386u);

    // Restore single character stock
    td.restore_character_stock("wardrobe_rex", 0u);
    assert(!td.outfit_is_dirty("wardrobe_rex"));
    assert(td.outfit_is_dirty("wardrobe_pyra"));

    // Load persistent preset into draft & discard cleanly back to Applied
    TeamLook preset = live;
    preset["name"] = "NIGHT";
    preset[clothes_on] = "true";
    preset["wardrobe_nia"] = "candy_stripe";
    preset[weapon_on] = "true";
    preset[weapons] = "1001:55,0;1124:386,0";
    const auto psum = summarize_team_look(preset);
    assert(!psum.empty && psum.clothes_enabled && psum.weapon_enabled);
    assert(psum.outfit_count == 1u && psum.weapon_count == 2u);

    td.load_preset(preset, 3);
    assert(td.loaded_preset_slot == 3);
    assert(td.desired_outfit("wardrobe_nia") == "candy_stripe");
    assert(td.desired_weapon(1001u).r == 55u);
    td.discard();
    assert(!td.dirty() && td.loaded_preset_slot == -1);

    // Restore all stock from an active Applied config
    TeamLook active_live = preset;
    td.reset_from_applied(active_live);
    assert(td.outfit_is_applied("wardrobe_nia"));
    assert(td.weapon_is_applied(1001u));
    td.load_preset(live, 4);
    assert(td.build_apply_changes().size() == 2);
    assert(td.desired.at(weapons) == preset.at(weapons));
    assert(td.desired.at("wardrobe_nia") == "candy_stripe");
    td.discard();
    td.restore_all_stock();
    assert(td.dirty());
    assert(td.desired.at(clothes_on) == "false");
    assert(td.desired.at(weapon_on) == "false");
    assert(td.desired.at(weapons).empty());
    assert(td.desired_outfit("wardrobe_nia") == "game");
    assert(td.desired_weapon(1001u).r == 0u);

    // Cross-type detection
    assert(!is_cross_type_weapon(1u, 1u));
    assert(is_cross_type_weapon(1u, 10u));
    assert(!is_cross_type_weapon(0u, 10u));
}

static void test_gathering_rank() {
    using namespace world;
    using K = xc2::nav::RouteKind;
    GatheringSite s{};
    s.time = 256;
    s.weather = 255;
    s.weight = 20;
    auto rank = [&](K kind, float distance, Match m = Match::Unknown, bool travel = false) {
        return gathering_rank(s, m, true, travel, kind, true, distance);
    };
    const auto local = rank(K::Complete, 25);
    assert(local < rank(K::Complete, 1, Match::Yes, true));
    assert(local < rank(K::Partial, 1));
    assert(rank(K::Partial, 30) == rank(K::Partial, 1));
    assert(rank(K::Partial, 30) < rank(K::Complete, 1, Match::No));
    assert(rank(K::Unknown, 0) < gathering_rank(s, Match::Yes, false, false, K::Complete, true, 1));
    s.weight = 60;
    assert(rank(K::Complete, 25) < local);
    assert(local < rank(K::Complete, 26));
    s.condition = 9;
    assert(local < rank(K::Complete, 1));
    s.condition = 0;
    s.weather = 4;
    assert(local < rank(K::Complete, 1));
    assert(rank(K::Complete, 1, Match::Yes) < local);

    Material m{};
    m.name = {"拼图木", "Puzzlewood"};
    assert(format_material_name(m, false) == "拼图木");
    m.tag = {"伊拉", "Torna"};
    assert(format_material_name(m, false) == "拼图木（伊拉）");
    assert(format_material_name(m, true) == "Puzzlewood (Torna)");

    GatheringSite g{};
    g.type = {"古老的矿床", "Ancient Ore"};
    g.skill = {"矿物学", "Mineralogy"};
    assert(format_site_type(g, false) == "古老的矿床（矿物学）");
    assert(format_site_type(g, true) == "Ancient Ore (Mineralogy)");
    g.type = g.skill;
    assert(format_site_type(g, false) == "矿物学");
    g.salvage = true;
    g.type = {"飞船坪", "Flight Deck"};
    assert(format_site_type(g, false) == "飞船坪");

    EnvironmentIndex env;
    env.times[6] = {"晚霞", "Evening"};
    env.climates[6].weather[0] = {"雨", "Rain"};
    env.climates[6].ids = {3, 0, 0, 0, 21};
    SpawnConditions sc{};
    sc.env_time = 64;
    sc.env_weather = 1;
    sc.env_tide = 2;
    sc.items.push_back({{"探测器·银", "Silver Detector"}, 1});
    sc.gimmicks.push_back({{"以太瘴气", "Ether Miasma"}, {"以太操作 Lv.2", "Ether Lv.2"}, true});
    sc.flag = true;
    env.conditions[50] = sc;
    assert(format_condition_env(env, 6, sc, false) == "晚霞 · 雨 · 退潮");
    const auto sn = spawn_note(env, 6, 256, 255, 50, false, false, false, {});
    assert(sn.text.find("机关") != std::string::npos && sn.text.find("道具") != std::string::npos &&
           sn.text.find("旗标") != std::string::npos && sn.text.find("其他条件") == std::string::npos);
}

static void test_shop_economy_progress() {
    using namespace xc2::codex;
    Bytes base(kBaseOffNgPlus + 1);
    // Merc Group Rank = 4 (4-bit flag id=2)
    {
        const size_t off = kBaseOffFlags4Bit + (2u >> 3u) * 4u;
        uint32_t w = 4u << ((2u & 7u) * 4u);
        std::memcpy(base.data() + off, &w, 4);
    }
    // Town 1 (Argentum) Dev Lv = 5, Town 2 (Gormott) Dev Lv = 3 (4-bit flags 0x27c, 0x27d)
    for (auto [town, lv] : std::array<std::pair<uint32_t, uint32_t>, 2>{{{1u, 5u}, {2u, 3u}}}) {
        const uint32_t fid = 0x27bu + town;
        const size_t off = kBaseOffFlags4Bit + (fid >> 3u) * 4u;
        uint32_t w = 0;
        std::memcpy(&w, base.data() + off, 4);
        w |= (lv & 0xFu) << ((fid & 7u) * 4u);
        std::memcpy(base.data() + off, &w, 4);
    }
    // Shop PrivilegeFlag 3 (32-bit flag bank): bought Def1..3 + Add1..2 (0x0c07)
    set(base, kBaseOffBookKills + 3u * 4u, 0x0c07u);
    // ItemBox slots: Chip #10015 x3 (cat 1, lid 15), Deed #25249 x1 (cat 6, lid 249), Pouch #40013 x7 (cat 10, lid 13)
    auto pack_slot = [](uint32_t cat, uint32_t lid, uint32_t cnt) -> uint32_t {
        return (lid & 0x1FFFu) | ((cat & 0x3Fu) << 13u) | ((cnt & 0x3FFu) << 19u);
    };
    set(base, kBaseOffItemBox + 0u * kItemSlotStride, pack_slot(1u, 15u, 3u));
    set(base, kBaseOffItemBox + 1u * kItemSlotStride, pack_slot(6u, 249u, 1u));
    set(base, kBaseOffItemBox + 2u * kItemSlotStride, pack_slot(10u, 13u, 7u));

    LiveProgressSnapshot p;
    assert(parse_base_progress(base.data(), base.size(), p, ProgressSource::Live, false));
    assert(p.merc_group_rank() == 4);
    assert(p.town_dev_level(1) == 5 && p.town_dev_level(2) == 3 && p.town_dev_level(3) == 0 && p.town_dev_level(8) == -1);
    assert(p.shop_bought_mask(3) == 0x0c07 && p.shop_bought_mask(0) == -1);
    assert(p.shop_slot_bought(3, 0) == 1 && p.shop_slot_bought(3, 3) == 0 && p.shop_slot_bought(3, 10) == 1);
    assert(p.precious_owned(25249) == 1 && p.precious_owned(25250) == 0);
    assert(p.pouch_owned_count(40013) == 7 && p.pouch_owned_count(40001) == 0);
    assert(p.chip_owned_count(10015) == 3 && p.chip_owned_count(10001) == 0);

    // Torna mode must never guess Main ItemBox/DevLv/Deed flags.
    LiveProgressSnapshot tp;
    assert(parse_base_progress(base.data(), base.size(), tp, ProgressSource::Live, true));
    assert(tp.merc_group_rank() == -1 && tp.town_dev_level(1) == -1);
    assert(tp.shop_bought_mask(3) == -1 && tp.precious_owned(25249) == -1);
    assert(tp.pouch_owned_count(40013) == -1 && tp.chip_owned_count(10015) == -1);

    // Native discount & deed helpers
    const std::array<uint8_t, 5> disc = {10, 20, 30, 40, 50};
    assert(world::shop_discounted_price(600, disc, 0) == 600);
    assert(world::shop_discounted_price(600, disc, 1) == 540);
    assert(world::shop_discounted_price(600, disc, 5) == 300);
    assert(world::shop_discounted_price(1, disc, 5) == 1);
    assert(world::shop_mask_popcount(0x0c07u) == 5u);
    assert(world::format_pouch_buff_line("武技填充回复\n每秒[ML:PouchParam ]", 0.3f) == "武技填充回复 每秒0.3");
    assert(world::format_pouch_buff_line("伤害障壁\n最大HP[ML:PouchParam ]%", 15.0f) == "伤害障壁 最大HP15%");
}

static void test_quests_and_community_progress() {
    using namespace xc2::codex;
    Bytes base(0x10B000u, 0u);
    auto set_2bit = [&](uint32_t id, uint32_t val) {
        const size_t off = 0xfdbc4u + static_cast<size_t>(id >> 4u) * 4u;
        uint32_t w = 0;
        std::memcpy(&w, base.data() + off, 4);
        const uint32_t sh = (id & 15u) * 2u;
        w = (w & ~(3u << sh)) | ((val & 3u) << sh);
        std::memcpy(base.data() + off, &w, 4);
    };
    auto set_1bit = [&](uint32_t id) {
        const size_t off = kBaseOffBookSeenBits + static_cast<size_t>(id >> 5u) * 4u;
        uint32_t w = 0;
        std::memcpy(&w, base.data() + off, 4);
        w |= (1u << (id & 31u));
        std::memcpy(base.data() + off, &w, 4);
    };
    auto set_4bit = [&](uint32_t id, uint32_t val) {
        const size_t off = kBaseOffFlags4Bit + static_cast<size_t>(id >> 3u) * 4u;
        uint32_t w = 0;
        std::memcpy(&w, base.data() + off, 4);
        const uint32_t sh = (id & 7u) * 4u;
        w = (w & ~(0xFu << sh)) | ((val & 0xFu) << sh);
        std::memcpy(base.data() + off, &w, 4);
    };

    // Merc flag 34768 -> completed (2), Normal FlagPRT 35839 -> route B (3), active FlagCLD 37693 -> 1.
    set_2bit(34768u, 2u);
    set_2bit(35839u, 3u);
    set_2bit(37693u, 1u);
    // Torna HitonowaFlag 60676 -> joined (1), 60677 -> lost (2), 60678 -> rejoined (3); NpcMeetFlag 54867 -> met (1);
    // Torna Community Level 4-bit flag 0x28c -> Lv.4.
    set_2bit(60676u, 1u);
    set_2bit(60677u, 2u);
    set_2bit(60678u, 3u);
    set_1bit(54867u);
    set_4bit(0x28cu, 4u);

    LiveProgressSnapshot main_p;
    assert(parse_base_progress(base.data(), base.size(), main_p, ProgressSource::Live, false));
    assert(main_p.quest_flag_state(34768u, true) == 2);
    assert(main_p.quest_flag_state(34769u, true) == 0);
    assert(main_p.quest_flag_state(35839u, false) == 3);
    assert(main_p.quest_flag_state(37693u, false) == 1);
    // Main campaign must not report Torna Hitonowa / Community Level.
    assert(main_p.hitonowa_state(60676u) == -1);
    assert(main_p.npc_met_state(54867u) == -1);
    assert(main_p.torna_community_level() == -1);

    LiveProgressSnapshot torna_p;
    assert(parse_base_progress(base.data(), base.size(), torna_p, ProgressSource::Live, true));
    assert(torna_p.quest_flag_state(34768u, true) == -1); // Merc is main-only.
    assert(torna_p.quest_flag_state(35839u, false) == 3); // Torna shares 2-bit quest bank.
    assert(torna_p.hitonowa_state(60676u) == 1);
    assert(torna_p.hitonowa_state(60677u) == 2);
    assert(torna_p.hitonowa_state(60678u) == 3);
    assert(torna_p.hitonowa_state(60679u) == 0);
    assert(torna_p.npc_met_state(54867u) == 1);
    assert(torna_p.npc_met_state(54866u) == 0);
    assert(torna_p.torna_community_level() == 4);

    // Community level threshold calculation (FLD_wildcardData 76..80,95 = 1,16,32,48,64,89).
    const std::array<uint32_t, 6> thresh{1u, 16u, 32u, 48u, 64u, 89u};
    assert(world::community_level_from_count(0u, thresh) == 0u);
    assert(world::community_level_from_count(1u, thresh) == 1u);
    assert(world::community_level_from_count(15u, thresh) == 1u);
    assert(world::community_level_from_count(16u, thresh) == 2u);
    assert(world::community_level_from_count(48u, thresh) == 4u);
    assert(world::community_level_from_count(89u, thresh) == 6u);

    // Kana placeholder filter & Main/Torna quest_uid isolation.
    assert(world::quest_has_kana("聞きこみ調査"));
    assert(world::quest_has_kana("ユニーク討伐コンプリート"));
    assert(!world::quest_has_kana("虎的秘密收藏品"));
    assert(!world::quest_has_kana("寻找科学·数学的老师"));
    assert(!world::quest_has_kana("M.O.M.O."));
    assert(world::quest_uid(2001u, false) != world::quest_uid(2001u, true));
}

static void test_fitting_status() {
    using namespace world;
    PouchPreferences pref{{40010, 40020}, {12, 23}};
    PouchItemEntry p{};
    using Match = PouchPreferences::Match;
    assert(pref.match(p) == Match::None);
    p.cat_idx = 1;
    assert(pref.match(p) == Match::Category);
    p.cat_idx = 12;
    assert(pref.match(p) == Match::Category);
    p.id = 40020;
    assert(pref.match(p) == Match::Item);
    p.cat_idx = 0;
    p.id = 40010;
    assert(pref.match(p) == Match::Item);
    p.id = 40030;
    assert(pref.match(p) == Match::None);
    assert(enhance_text("Plus [ML:Enhance kind=Param1 ]%\nfor [ML:Enhance kind=Param2 ]s", 12.5f, 3.f)
           == "Plus 12.5% for 3s");
    ShowcaseIndex sc;
    WeaponStatInfo w{};
    assert(!w.preview(sc));
    w.rsc_r = 1;
    w.rsc_l = 2;
    w.wpn_type = 7;
    WeaponEntry we{};
    we.rsc_r = 1;
    we.rsc_l = 2;
    we.model_r = "right";
    we.model_l = "left";
    sc.weapons.push_back(we);
    assert(!w.preview(sc)); // different type
    sc.weapons[0].wpn_type = 7;
    assert(w.preview(sc) == &sc.weapons[0]);
    sc.weapons[0].model_l.clear();
    assert(!w.preview(sc)); // no partial dual-wield preview
    w.rsc_l = 0;
    assert(!w.preview(sc));
    sc.weapons[0].rsc_l = 0;
    assert(w.preview(sc) == &sc.weapons[0]);
}

static void test_party_restore() {
    using namespace xc2::party_presets;
    using namespace xc2::formation;
    xc2::codex::LiveProgressSnapshot live;
    live.valid=live.in_game=true;
    auto &r=live.roster;
    r.members={1,2,3,4,6};
    r.leader_kind=3;
    r.leader_id=r.control[0]=1;
    r.scenario=8000;
    r.unlocked=3;
    r.gear[1]={0,{1001,0,0,1002,1003},{1,0,0,1,1}};
    r.gear[2]={0,{1004,1015},{2,2}};
    r.gear[3]={0,{1010},{3}};
    r.gear[4]={0,{1005,1006,1007},{4,4,4}};
    r.gear[6]={0,{1009},{6}};
    for (auto id:r.members) if (id) {
        live.driver_status[id]={};
        for (auto b:r.gear[id].blades) if (b) {
            live.blade_status[b].bonded_driver=id;
            r.records.push_back({b,1,id,id,uint16_t(b-(b>=1014 ? 994 : 1001))});
        }
    }
    const auto original=capture(live,{},"fixture").value();
    world::Index db;
    auto plan=[&](const Preset &p){ return plan_restore(p,live,db,7,true); };
    assert(!plan(original).ready() && plan(original).issue==Issue::None);
    auto p=original;
    {
        using K=alvis::loadout::SlotKind;
        auto snapshot=live;
        snapshot.equipment={{1,K::Accessory,0,31,1},{2,K::Accessory,0,32,2},
                            {3,K::Accessory,0,33,3},{1001,K::AuxCore,0,17001,4}};
        auto preset=original;
        preset.equipment={{1,K::Accessory,0,32,2},{2,K::Accessory,0,31,1},
                          {1001,K::AuxCore,0,17002,7}};
        auto run=[&] { return scoped_restore(preset,snapshot,db,7,true,{}); };
        const auto owner=preset.drivers.front().id;
        preset.drivers.front().id=1001;
        assert(run().issue==Issue::Data && consumables(preset,snapshot,db,7,true,false).issue==Issue::Data);
        preset.drivers.front().id=owner;
        auto gear=run();
        assert(gear.gear.size()==2 && gear.skipped.size()==1 && gear.matches(snapshot,0));
        assert(gear.loadout().unequip_steps.size()==2 && gear.loadout().equip_steps.size()==2);
        snapshot.spare_gear[17002]=1;
        gear=run();
        assert(gear.gear.size()==3 && gear.skipped.empty());
        snapshot.spare_gear.clear();
        assert(!gear.matches(snapshot,0));
        // A missing replacement keeps its existing copy, which also blocks the dependent slot.
        preset.equipment[1].item_id=33;
        gear=run();
        assert(gear.gear.empty() && gear.skipped.size()==3);
        snapshot.spare_gear[33]=1;
        gear=run();
        assert(gear.gear.size()==2 && gear.matches(snapshot,0));
        snapshot.equipment[1].serial++;
        assert(!gear.matches(snapshot,0));
        preset.equipment.push_back(preset.equipment.front());
        assert(run().gear.size()==1);
        preset=original;
        preset.aegis=1;
        preset.drivers[0].lead=3;
        auto forms=scoped_restore(preset,snapshot,db,7,true,{true,false,false,true});
        assert(forms.ready() && forms.edits.front().change==Change::Aegis && forms.target.gear[1].slot==3);
        assert(!run().skipped.empty());
        preset=original;
        preset.drivers[0].sets={{1,{4,2,3}}};
        preset.drivers[1].blades[1]=1201;
        preset.drivers[3].lead=2;
        std::swap(preset.members[1],preset.members[2]);
        auto partial=run();
        assert(partial.ready() && partial.skipped.size()>=2 && partial.target.members==preset.members);
        assert(partial.target.gear[4].slot==2 && partial.target.gear[2]==snapshot.roster.gear[2]);
        preset=original;
        snapshot.driver_status[1].pouch[0].unlocked=true;
        snapshot.driver_status[2].pouch[0].unlocked=true;
        snapshot.owned_pouch[40001]=1;
        preset.drivers[0].pouch[0]=preset.drivers[1].pouch[0]=40001;
        db.shops.pouch_items[40001]={};
        auto food=consumables(preset,snapshot,db,7,true,false);
        assert(food.uses.size()==1 && food.skipped.size()==1 && food.matches(snapshot,0));
        snapshot.owned_pouch[40001]=2;
        assert(!food.matches(snapshot,0));
        food=consumables(preset,snapshot,db,7,true,false);
        assert(food.uses.size()==2 && food.uses[1].count==1);
        snapshot.driver_status[1].pouch[0].item_id=40001;
        snapshot.owned_pouch[40001]=1;
        assert(food.matches(snapshot,1));
        snapshot.blade_status[1001].wpn_id=41;
        snapshot.blade_status[1001].weapon_type=1;
        preset.blades[0].weapon=42;
        db.weapon_stats[41]={}; db.weapon_stats[42]={};
        db.chip_weapons[10001][0]=42;
        db.shops.chips[10001]={};
        snapshot.owned_chips[10001]=1;
        auto chip=consumables(preset,snapshot,db,7,false,true);
        assert(chip.uses.size()==1 && chip.uses.front().item==10001 && chip.matches(snapshot,0));
        snapshot.owned_chips[10002]=1;
        db.chip_weapons[10002][0]=42;
        db.shops.chips[10002]={};
        assert(!consumables(preset,snapshot,db,7,false,true).ready());
    }
    unsigned permutations=0;
    do {
        p.leader_id=p.members[0];
        auto check=plan(p);
        assert(check.issue==Issue::None && check.target.members==p.members);
        auto projected=r;
        for (auto &step:check.edits) {
            assert(step.before==projected && step.valid() && step.change==Change::Members);
            projected=step.projected();
            assert(step.matches(projected));
        }
        ++permutations;
    } while (std::next_permutation(p.members.begin(),p.members.begin()+5));
    assert(permutations==120);
    p=original;
    auto &tora=p.drivers[3];
    do {
        for (uint16_t i=0;i<3;++i) {
            tora.lead=i;
            auto check=plan(p);
            assert(check.issue==Issue::None && check.target.gear[4].slot==i &&
                   check.target.gear[4].blades==tora.blades);
        }
    } while (std::next_permutation(tora.blades.begin(),tora.blades.begin()+3));
    p=original;
    p.drivers[0].blades[1]=1015;
    p.drivers[0].lead=1;
    p.drivers[1].blades[1]=0;
    auto loan=plan(p);
    assert(loan.ready() && loan.edits.size()==1 && loan.edits[0].borrowing());
    assert(loan.target.record(1015)->restore && loan.target.gear[1].slot==1);
    auto before=r;
    r=loan.target;
    auto back=plan(original);
    assert(back.ready() && back.target==before);
    r=before;
    r.mercs[0]=1015;
    assert(plan(p).issue==Issue::Blade && !plan(p).size());
    r=before;
    p=original;
    p.drivers[1].blades[2]=1015;
    assert(plan(p).issue==Issue::Blade);
    p.drivers[1].blades[1]=0;
    auto move=plan(p);
    assert(move.ready() && move.edits.size()==2 && move.target.gear[2].blades[2]==1015);
    p=original;
    p.nia_state=1;
    assert(plan(p).issue==Issue::Identity);
    p=original;
    p.aegis=1;
    assert(plan(p).issue==Issue::Form);
    p=original;
    p.members[3]=1;
    assert(plan(p).issue==Issue::Members);
    p=original;
    p.drivers[0].id=65535;
    assert(plan(p).issue==Issue::Members);
    p=original;
    p.drivers[0].lead=65535;
    assert(plan(p).issue==Issue::Form);
    p=original;
    auto &ds=live.driver_status[1];
    ds.arts[1]={1,2,3};
    ds.wp[1]=100;
    db.arts_by_weapon[{1,1}]={1,2,3,4};
    p.drivers[0].sets={{1,{4,2,3}}};
    assert(plan(p).issue==Issue::Arts);
    ds.art_levels.fill(1);
    auto a=plan(p);
    assert(a.assignments.size()==1 && !a.assignments.front().upgrade() && !a.assignments.front().cost);
    assert(a.matches(live,0));
    ds.wp[1]++;
    assert(!a.matches(live,0));
    ds.wp[1]--;
    ds.art_levels[4]=2;
    assert(!a.matches(live,0));
    ds.art_levels[4]=1;
    ds.arts[1]={3,2,1};
    assert(!a.matches(live,0));
    p.drivers[0].sets={{1,{4,4,3}}};
    assert(plan(p).issue==Issue::Arts);
    p.drivers[0].sets={{1,{5,2,3}}};
    assert(plan(p).issue==Issue::Arts);
}

static void test_party_presets() {
    using namespace xc2::party_presets;
    namespace fs = std::filesystem;
    xc2::codex::LiveProgressSnapshot live;
    live.valid = true;
    live.roster.members = {1,0,0,2};
    live.roster.gear[1].blades = {1200,0,0,1002};
    live.roster.gear[1].slot = 3;
    live.roster.aegis_form = 1;
    live.driver_status[1].arts[3] = {7,9,8};
    live.driver_status[2].pouch[0] = {40001,true,60};
    live.blade_status[1200].wpn_id = 501;
    live.live_common_blades.push_back({1200,3,4,1,"model","motion","common"});
    using K = alvis::loadout::SlotKind;
    live.equipment = {{1,K::Accessory,0,123,4},{1200,K::AuxCore,1,234,5},{3,K::Accessory,0,456,6}};
    assert(!capture(live, {}, "disk"));
    live.in_game = true;
    const auto p = capture(live, {{"name","old"},{"outfit","a\"b\\c"}}, "test");
    assert(p && p->equipment.size()==2 && p->look.size()==1 && p->drivers[1].pouch[0]==40001);
    assert(p->drivers[0].lead==3 && p->drivers[0].sets[0].slots[1]==9 && p->blades[0].weapon==501);
    assert(identifiable(live,p->blades[0]) && !identifiable(live,p->blades[1]));
    live.live_common_blades[0].model = "other";
    assert(!identifiable(live,p->blades[0]));
    live.driver_status[1].level = 98;
    live.driver_status[1].wp[3] = 999;
    live.live_common_blades[0].model = "model";
    assert(capture(live,p->look,p->name)==p);
    live.is_torna = true;
    assert(!capture(live,{},"torna"));
    auto root = fs::temp_directory_path() / ("xc2-party-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto file = xc2::codex::codex_root_for(root) / "alvis_party_presets.json";
    Library a, b;
    a.open(file);
    assert(a.ready && a.book.empty() && a.save(xc2::party_presets::Book(12,*p)));
    b.open(file);
    assert(b.ready && b.book == a.book && b.book.size()==12);
    auto next = a.book;
    next.erase(next.begin());
    next.front().name = "renamed";
    assert(a.save(next) && !b.save({}));
    b.open(file);
    assert(b.book == next && !decode(b.original+"?",next));
    assert(!decode(b.original.substr(0,b.original.size()/2),next));
    assert(xc2::codex::write_json_atomic(file,R"({"xc2Party":2,"presets":[]})"));
    a.open(file);
    assert(!a.ready && !a.save({}));
    a.open(xc2::codex::codex_root_for(root.string()+"-other") / file.filename());
    assert(a.ready && a.book.empty());
    assert(fs::remove(file));
    assert(fs::remove(file.parent_path()));
}

static void test_torna_alvis_pipeline() {
    using namespace xc2::codex;
    using namespace xc2::party_presets;
    using K = alvis::loadout::SlotKind;

    // Build synthetic base_sd + ira_sd matching retail 3.0.1 Torna offsets.
    std::vector<uint8_t> base(0x10b000u, 0);
    std::vector<uint8_t> ira(kIraSaveExtent, 0);
    auto put16 = [](std::vector<uint8_t>& buf, size_t off, uint16_t v) { std::memcpy(buf.data() + off, &v, 2); };
    auto put32 = [](std::vector<uint8_t>& buf, size_t off, uint32_t v) { std::memcpy(buf.data() + off, &v, 4); };

    // Scenario 11114, NG+ = 1
    put16(base, kBaseOffScenarioFlag, 11114u);
    base[kBaseOffNgPlus] = 1u;

    // Squads: [Addam(18), Mythra(22), Minoth(23)], [Lora(17), Jin(20), Haze(21)], [Hugo(19), Brighid(24), Aegaeon(25)]
    const uint16_t vangs[3] = {18, 17, 19};
    const uint16_t r1s[3]   = {22, 20, 24};
    const uint16_t r2s[3]   = {23, 21, 25};
    const uint16_t ctrls[3] = {1, 3, 5};
    for (size_t s = 0; s < 3; ++s) {
        put16(base, kBaseOffPartyVanguard + s * kPartySlotStride, vangs[s]);
        put16(base, kBaseOffPartyVanguard + s * kPartySlotStride + 2u, ctrls[s]);
        put16(ira, kIraOffPartyRear1 + s * kPartySlotStride, r1s[s]);
        put16(ira, kIraOffPartyRear2 + s * kPartySlotStride, r2s[s]);
    }
    put32(base, kBaseOffPartyVanguard + 0x3cu, 3u);  // leader_kind
    put32(base, kBaseOffPartyVanguard + 0x40u, 18u); // leader_id
    put32(base, kBaseOffPartyVanguard + 0x44u, 3u);  // secondary_kind
    put32(base, kBaseOffPartyVanguard + 0x48u, 0u);  // secondary_id

    // 9 Ira characters in ira_sd (stride 0x0dac)
    for (size_t ch = 0; ch < 9; ++ch) {
        const size_t o = ch * kIraDriverStride;
        const uint16_t did = static_cast<uint16_t>(17 + ch);
        put16(ira, o + 0x20u, 1u);
        put16(ira, o + 0x22u, did);
        put16(ira, o + 0x94u, 99u);
        put16(ira, o + 0x96u, 7000u);
        if (ch < 3) {
            ira[o + 0x573u] = 1u; // 2 acc slots unlocked
            put32(ira, o + 0x574u, (10u << 6) | 2u);
            put16(ira, o + 0x578u, 524u);
            put32(ira, o + 0x5a0u, (20u << 6) | 2u);
            put16(ira, o + 0x5a4u, static_cast<uint16_t>(605u + ch * 21u));
            ira[o + 0x584u + 6u] = 1u; // pouch 0 unlocked
        }
    }
    // Lora (17) wt=28 arts (587, 585, 586), level 5, WP 500
    const size_t lora_arts = xc2::arts::ira_table(17, 28);
    put32(ira, lora_arts + 0, 587u);
    put32(ira, lora_arts + 4, 585u);
    put32(ira, lora_arts + 8, 586u);
    put32(ira, lora_arts + 12, 500u);
    for (uint32_t aid : {585u, 586u, 587u, 588u}) ira[xc2::arts::ira_level(17, aid)] = 5u;

    // 6 Torna Blades (1127..1132) in base GfDataBlade table
    const uint8_t elems[6] = {6, 3, 7, 8, 1, 2};
    const uint8_t wtypes[6] = {18, 31, 1, 32, 7, 14};
    for (size_t i = 0; i < 6; ++i) {
        const size_t o = kBaseOffBladeTable + (133u + i) * kBladeSlotStride;
        put16(base, o + 0u, 1u);
        put16(base, o + 2u, static_cast<uint16_t>(20 + i));
        put16(base, o + 6u, static_cast<uint16_t>(1127 + i));
        base[o + 0x821u] = wtypes[i];
        base[o + 0x822u] = 2u;
        base[o + 0x823u] = elems[i];
        put16(base, o + 0x82cu, static_cast<uint16_t>(5060 + i));
        put16(base, o + 0xaeu, static_cast<uint16_t>(67 + i));
        base[o + 0xaeu + 3u] = 3u;
        put16(base, o + 0x678u, 17351u);
        put32(base, o + 0x680u, (30u << 6) | 3u);
    }

    // ItemBox: 2x acc 524, 1x acc 551, 2x charm 605, 1x charm 604, 2x aux 17351, 1x pouch 40330
    auto put_item = [&](size_t idx, uint32_t cat, uint32_t lid, uint32_t cnt, uint32_t serial) {
        const size_t o = kBaseOffItemBox + idx * kItemSlotStride;
        put32(base, o, (lid & 0x1FFFu) | ((cat & 0x3Fu) << 13u) | ((cnt & 0x3FFu) << 19u));
        put32(base, o + 4u, 100u + static_cast<uint32_t>(idx));
        put32(base, o + 8u, serial);
    };
    put_item(0, 2, 524, 1, 10);
    put_item(1, 2, 524, 1, 11);
    put_item(2, 2, 551, 1, 12);
    put_item(3, 2, 605, 1, 20);
    put_item(4, 2, 604, 1, 21);
    put_item(5, 3, 17351 - 17000, 1, 30);
    put_item(6, 10, 40330 - 40000, 5, 40);

    LiveProgressSnapshot snap{};
    assert(parse_base_progress(base.data(), base.size(), snap, ProgressSource::Live, true));
    parse_ira_progress(base.data(), base.size(), ira.data(), ira.size(), snap);
    assert(snap.valid && snap.in_game && snap.is_torna);
    assert(snap.active_party_drivers == std::vector<uint16_t>({18, 17, 19}));
    assert(snap.roster.members[0] == 18 && snap.roster.members[1] == 17 && snap.roster.members[2] == 19);
    assert(snap.driver_status.at(17).level == 99 && snap.driver_status.at(17).acc_unlocked == 2);
    assert((snap.driver_status.at(17).blades == std::array<uint16_t, 3>{1127, 1128, 0}));
    assert((snap.driver_status.at(18).blades == std::array<uint16_t, 3>{1129, 1130, 0}));
    assert(snap.driver_status.at(17).arts.at(28) == xc2::arts::Slots({587, 585, 586}));
    assert(snap.blade_status.at(1129).element == 7 && snap.blade_status.at(1129).owner_driver == 18);
    assert(snap.pouch_owned_count(40330) == 5);

    // Torna field skills & blade roster & synergy
    xc2::guide::world::Index db{};
    db.weapon_roles[1] = 1; db.weapon_roles[7] = 2; db.weapon_roles[14] = 2;
    db.weapon_roles[18] = 1; db.weapon_roles[31] = 3; db.weapon_roles[32] = 1;
    db.arts_by_weapon[{17, 28}] = {585, 586, 587, 588};
    db.art_details[587].combo_mask = 1u; // Break
    const auto f_rep = xc2::guide::field::analyze(db, snap);
    assert(f_rep.skills.at(67).total == 3 && f_rep.blades[0] == 6);
    const auto b_rows = xc2::guide::blades::collect(db, snap, 18);
    assert(b_rows.size() == 6);
    const auto s_rep = xc2::guide::synergy::analyze(db, snap);
    assert(s_rep.chain_depth == 1 && s_rep.elements[7] && s_rep.elements[8] && s_rep.slots.size() == 6);

    // Torna presets capture, JSON round-trip (with SlotKind::Charm = 4), and scoped restore
    const auto cap = capture(snap, {}, "torna-ng+");
    assert(cap.has_value());
    assert(cap->drivers.size() == 3 && cap->blades.size() == 6);
    bool has_charm = false;
    for (const auto& eq : cap->equipment) if (eq.kind == K::Charm && eq.owner_id == 17 && eq.item_id == 605) has_charm = true;
    assert(has_charm);
    auto target_p = *cap;
    for (auto& eq : target_p.equipment) {
        if (eq.kind == K::Accessory && eq.owner_id == 17 && eq.slot_index == 0) { eq.item_id = 551; eq.serial = 0; }
        if (eq.kind == K::Charm && eq.owner_id == 17) { eq.item_id = 604; eq.serial = 0; }
    }
    const auto plan = scoped_restore(target_p, snap, db, 1, false, Scope{true, true, false, false});
    assert(plan.issue == Issue::None && plan.is_torna && plan.gear.size() == 2 && plan.matches(snap, 0));
}

int main() {
    test_torna_alvis_pipeline();
    test_party_restore();
    test_party_presets();
    test_fitting_status();
    test_gathering_rank();
    test_shop_economy_progress();
    test_quests_and_community_progress();
    test_travel_sequence();
    test_talk_progress();
    test_affinity_progress();
    test_affinity_prerequisites();
    test_affinity_links();
    test_spawn_conditions();
    test_travel_evidence();
    test_world();
    test_field_skills();
    test_party_synergy();
    test_blade_roster();
    test_formation();
    test_party_forms();
    test_party_roster();
    test_codex_progress();
    test_voice_curation();
    test_p3_team_draft_and_active_party();
    assert(plain("[System:Color name=x ]Test[/System:Color]\r\n[ML:icon icon=ZR ]") == "Test\n[ZR]");
    assert(plain("[other] or [") == "[other] or [");
    assert(plain("激活\\[光天化日\\]") == "激活[光天化日]");
    assert(plain("受大家照顾了嗼[ML:Dash ]") == "受大家照顾了嗼—");
    Bytes b(164);
    std::memcpy(b.data(), "SB  ", 4);
    b[4] = 2;
    set(b, 8, 64);
    set(b, 12, 96);
    set(b, 16, 144);
    set(b, 72, 11);
    const uint8_t ops[] = {4, 1, 3, 0x4d, 1, 8, 1, 2, 3, 0x4d, 2};
    std::memcpy(b.data() + 76, ops, sizeof ops);
    set(b, 148, 2);
    set(b, 156, 501);
    assert((page_ids(b) == std::vector<uint32_t>{3, 501}));
    b[82] = 3;
    assert(page_ids(b).empty());
    b[82] = 1;
    set(b, 72, 1000);
    assert(page_ids(b).empty());
    for (size_t i = 0; i < 64; ++i)
        assert(page_ids(Bytes(i)).empty());

    Bytes lv(32 + 160 + 64 + 40);
    std::memcpy(lv.data(), "LVLB", 4);
    std::memcpy(lv.data() + 32, "XFRM", 4);
    set(lv, 36, 160);
    set(lv, 44, 2);
    const Point p{12, 34, 56};
    std::memcpy(lv.data() + 128, &p, 12);
    std::memcpy(lv.data() + 192, "INFO", 4);
    set(lv, 196, 64);
    set(lv, 204, 2);
    set(lv, 224, 1);
    set(lv, 232, 1);
    set(lv, 240, 3);
    set(lv, 248, 0);
    std::memcpy(lv.data() + 256, "STRG", 4);
    set(lv, 260, 40);
    lv[289] = 'a';
    lv[291] = 'b';
    auto points = anchors(lv);
    assert(points.size() == 2 && points.at("a").z == 56 && points.at("b").z == 0);
    set(lv, 240, 1);
    assert(anchors(lv).empty());
    set(lv, 240, 3);
    set(lv, 232, 2);
    assert(!anchors(lv).contains("a"));
    set(lv, 232, 1);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(lv.data() + 128, &nan, 4);
    assert(!anchors(lv).contains("a"));
    set(lv, 196, 0xffffffff);
    assert(anchors(lv).empty());
    std::puts("test_guide_data: ALL PASS");
}
