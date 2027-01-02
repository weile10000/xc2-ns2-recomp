// SPDX-License-Identifier: GPL-3.0-or-later
// Internal shared types and declarations for the F2 Field Guide & World Codex units.
// Shared store, 3D StudioViewport controller, Voice drawer, and FittingSession live in
// xc2_codex_shared.h, xc2_studio_viewport.h, and xc2_fitting_room.h.
#pragma once

#include "ui/xc2_codex_shared.h"
#include "ui/xc2_fitting_room.h"
#include "ui/xc2_guide_data.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"
#include "ui/xc2_studio_viewport.h"
#include "ui/xc2_studio_viewport_logic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace xc2::guide::detail {

using Rect = nxrt::gfx::RectF;
using Canvas = nxrt::gfx::CanvasBuildCtx;
using Event = ui::HubInputEvent;
using ui::tr;
using world::Target;

inline constexpr uint32_t kGold  = ui::sdf::kGold;
inline constexpr uint32_t kCyan  = ui::sdf::kCyan;
inline constexpr uint32_t kWhite = ui::sdf::kWhite;
inline constexpr uint32_t kDim   = ui::sdf::kDim;
inline constexpr uint32_t kAmber = ui::sdf::kAmber;
inline constexpr uint32_t kMint  = ui::sdf::kMint;
inline constexpr uint32_t kCoral = ui::sdf::kCoral;

inline float distance(Point a, Point b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

std::string language();

struct Layout {
    Rect list, detail, prev, next, action, clear, travel;
    float pitch;
    int visible;

    Layout(Rect r, float s) {
        // Cap left column width so Expanded Fullscreen mode gives all extra width to the right detail / 3D pane.
        float w = std::min(r.w * .345f, 380.f * s), x = r.x + w + 16 * s, dw = r.w - w - 16 * s, y = r.y + r.h - 46 * s;
        list = {r.x, r.y + 42 * s, w, r.h - 42 * s};
        detail = {x, r.y, dw, r.h};
        pitch = 40 * s;
        visible = std::max(1, static_cast<int>(list.h / pitch));
        prev = {x + 18 * s, y, 74 * s, 32 * s};
        next = {x + 100 * s, y, 74 * s, 32 * s};
        action = {x + dw - 188 * s, y, 170 * s, 32 * s};
        travel = {action.x - 160*s, y, 152*s, 32*s};
        clear = {x + dw - 155 * s, r.y + 14 * s, 137 * s, 31 * s};
    }

    Rect row(int index) const { return {list.x, list.y + pitch * index, list.w, pitch * .9f}; }
};

// Battle lessons have their own spoiler prompt and language archive.
struct FieldGuidePanel {
    std::mutex mu;
    bool active = false, reveal = false, ready = false;
    std::string key, pending;
    using Editions = std::map<std::string, Book>;
    std::future<Editions> job;
    Editions editions;
    std::string edition;
    Book book;
    int selected = 0, page = 0;

    int count() const { return static_cast<int>(book.lessons.size()); }
    int pages() const { return static_cast<int>(book.lessons[selected].pages.size()); }
    int first(const Layout &l) const {
        return std::clamp(selected - l.visible / 2, 0, std::max(0, count() - l.visible));
    }

    void opened(bool value);
    void tick(float dt_sec = 0.f);
    bool input(const Event &e, Rect r, float s);
    void draw(const Canvas &c, Rect r, float alpha) const;
};

struct WorldLayout {
    // 3 + 7 grouped Codex tabs: [Blades, Drivers, Weapons] | [Monsters, Drops, Gather, Shops, Quests, Lessons, Talks]
    Rect blades, drivers, weapons, tab_divider, monsters, drops, gathering, shops, quests, lessons, talks;
    Rect body, clear, free_view_btn, affinity;
    std::array<Rect, 3> scope;
    std::array<Rect, 3> roster;     // All / Unique / Normal (or All / Main / Torna)
    std::array<Rect, 4> role_btns;  // Blades: All / ATK / TNK / HLR; Weapons: Type / Blade / Sign / Chip
    Rect cat_prev, cat_box, cat_next;
    Rect monster_prog_bar, mon_list, monster_list, drop_list;
    Rect locked_free_btn;
    std::array<Rect, 3> subtab;     // Nav / Stats / Drops
    std::array<Rect, 2> target;     // Unique: Natural / Grave
    Rect site_prev, site_next;
    Rect lm_box, lm_prev, lm_next;  // 4A.2: 3-level landmark candidate selector
    Rect view;
    std::array<Rect, 3> stance_btns;  // Drawn / Sheathed / Unarmed
    Rect outfit_prev, outfit_box, outfit_next;
    Rect drop_inspect, drop_pin;
    float monster_pitch = 52.f;
    int mon_visible = 7;
    int monster_visible = 8;
    float drop_row_pitch = 44.f;
    int drop_visible = 9;
    float source_pitch = 48.f;
    int source_visible = 7;

    WorldLayout(Rect r, float s) {
        auto tab = [&](float x, float w) { return Rect{r.x + x * s, r.y, w * s, 34 * s}; };
        // Group 1 (3D Showcase): Blades -> Drivers -> Weapons
        blades      = tab(0, 48);
        drivers     = tab(51, 54);
        weapons     = tab(108, 56);
        tab_divider = {r.x + 167*s, r.y + 6*s, 1.5f*s, 22*s};
        monsters    = tab(171, 54);
        drops       = tab(228, 44);
        gathering   = tab(275, 48);
        shops       = tab(326, 46);
        quests      = tab(375, 48);
        lessons     = tab(426, 50);
        talks       = tab(479, 44);

        scope = {tab(527, 42), tab(572, 42), tab(617, 42)};
        affinity = tab(663, 50);
        free_view_btn = {r.x + r.w - 148 * s, r.y, 148 * s, 34 * s};
        clear = {free_view_btn.x - 92 * s, r.y, 88 * s, 34 * s};

        body = {r.x, r.y + 44 * s, r.w, r.h - 44 * s};
        Layout l(body, s);

        const float lw = l.list.w;
        const float rw0 = (lw - 10 * s) / 3.f;
        for (int i = 0; i < 3; ++i)
            roster[i] = {l.list.x + i * (rw0 + 5 * s), body.y, rw0, 27 * s};
        const float rw4 = (lw - 12 * s) / 4.f;
        for (int i = 0; i < 4; ++i)
            role_btns[i] = {l.list.x + i * (rw4 + 4 * s), body.y, rw4, 27 * s};

        const float cy = body.y + 32 * s;
        cat_prev = {l.list.x, cy, 30 * s, 27 * s};
        cat_next = {l.list.x + lw - 30 * s, cy, 30 * s, 27 * s};
        cat_box  = {l.list.x + 34 * s, cy, lw - 68 * s, 27 * s};

        monster_prog_bar = {l.list.x, body.y + 63 * s, lw, 20 * s};
        mon_list = {l.list.x, body.y + 87 * s, lw, std::max(52 * s, body.h - 87 * s)};
        monster_list = {l.list.x, body.y + 65 * s, lw, body.h - 65 * s};
        monster_pitch = 52 * s;
        mon_visible = std::max(1, static_cast<int>(mon_list.h / monster_pitch));
        monster_visible = std::max(1, static_cast<int>(monster_list.h / monster_pitch));

        const float lbw = std::min(256 * s, l.detail.w - 48 * s);
        locked_free_btn = {l.detail.x + (l.detail.w - lbw) * 0.5f,
                           l.detail.y + l.detail.h * 0.5f + 56 * s, lbw, 38 * s};

        drop_list = {l.list.x, body.y + 65 * s, lw, body.h - 65 * s};
        drop_row_pitch = 44 * s;
        drop_visible = std::max(1, static_cast<int>(drop_list.h / drop_row_pitch));

        view = {l.detail.x + 6 * s, l.detail.y + 6 * s, l.detail.w - 12 * s, l.detail.h * 0.56f};

        const float sy = l.detail.y + l.detail.h - 34 * s;
        const float sbw = 92 * s;
        for (int i = 0; i < 3; ++i)
            stance_btns[i] = {l.detail.x + 10 * s + i * (sbw + 5 * s), sy, sbw, 28 * s};
        const float ox = stance_btns[2].x + stance_btns[2].w + 10 * s;
        const float ow = std::max(120 * s, (l.detail.x + l.detail.w - 10 * s) - ox);
        outfit_prev = {ox, sy, 26 * s, 28 * s};
        outfit_next = {ox + ow - 26 * s, sy, 26 * s, 28 * s};
        outfit_box  = {ox + 29 * s, sy, std::max(40 * s, ow - 58 * s), 28 * s};

        const float sub_y = view.y + view.h + 6 * s;
        const float sw = (l.detail.w - 24 * s) / 3.f;
        for (int i = 0; i < 3; ++i)
            subtab[i] = {l.detail.x + 6 * s + i * (sw + 6 * s), sub_y, sw, 26 * s};

        const float info_y = sub_y + 32 * s;
        const float tw = (l.detail.w - 20 * s) / 2.f;
        for (int i = 0; i < 2; ++i)
            target[i] = {l.detail.x + 6 * s + i * (tw + 8 * s), info_y, tw, 26 * s};
        site_prev = {l.detail.x + 6 * s, info_y, 92 * s, 26 * s};
        site_next = {l.detail.x + l.detail.w - 98 * s, info_y, 92 * s, 26 * s};

        const float lm_y = info_y + 30 * s;
        lm_next = {l.detail.x + l.detail.w - 30 * s, lm_y, 24 * s, 22 * s};
        lm_prev = {lm_next.x - 28 * s, lm_y, 24 * s, 22 * s};
        lm_box  = {l.detail.x + 6 * s, lm_y, std::max(80 * s, lm_prev.x - (l.detail.x + 12 * s)), 22 * s};

        source_pitch = 48 * s;
        source_visible = std::max(1, static_cast<int>((l.detail.h - 118 * s) / source_pitch));
        const float act_y = l.detail.y + l.detail.h - 42 * s;
        drop_inspect = {l.detail.x + 16 * s, act_y, 176 * s, 32 * s};
        drop_pin     = {l.detail.x + l.detail.w - 192 * s, act_y, 176 * s, 32 * s};
    }

    Rect mon_row(int index) const {
        return {mon_list.x, mon_list.y + monster_pitch * index, mon_list.w, monster_pitch * 0.90f};
    }
    Rect monster_row(int index) const {
        return {monster_list.x, monster_list.y + monster_pitch * index, monster_list.w, monster_pitch * 0.90f};
    }
    Rect drop_item_row(int index) const {
        return {drop_list.x, drop_list.y + drop_row_pitch * index, drop_list.w, drop_row_pitch * 0.88f};
    }
    Rect drop_source_row(const Layout &l, int index, float s) const {
        return {l.detail.x + 16 * s, l.detail.y + 62 * s + source_pitch * index, l.detail.w - 32 * s,
                source_pitch * 0.88f};
    }
    Rect monster_drop_row(const Layout &l, int index, float s) const {
        const float y0 = subtab[0].y + 32 * s;
        return {l.detail.x + 6 * s, y0 + 26 * s * index, l.detail.w - 12 * s, 23 * s};
    }
    Rect showcase_view(const Layout &l, float s) const {
        return {l.detail.x + 6 * s, l.detail.y + 6 * s, l.detail.w - 12 * s, l.detail.h - 102 * s};
    }
};

std::string node_label(const world::AffinityNode &a);
struct WorldPanel {
    std::mutex mu;
    FieldGuidePanel lessons;

    // Single shared CodexStore (zero duplicate world::Index, progress snapshots, or free_view state)
    CodexStore &store = shared_codex_store();
    world::Index &index = store.index;
    bool &loaded = store.loaded;
    bool &failed = store.failed;
    bool &free_view = store.free_view;
    codex::LiveProgressSnapshot &live_prog = store.live_prog;
    codex::SidecarProgress &sidecar_prog = store.sidecar_prog;
    uint64_t seen_data_rev = ~0ull;
    uint64_t seen_state_rev = ~0ull;

    bool active = false, located = false;
    int mode = ui::studio_logic::kCodexDefaultMode;  // Default first open: Blades (4); remembered within session
    int roster_filter = 0; // 0 = All, 1 = Unique, 2 = Normal
    int cat_filter = -1;   // -1 = All 9 categories, 0..8 = menu_enemy_category
    int detail_tab = 0;    // 0 = Nav, 1 = Stats, 2 = Drops
    int monster_drop_sel = 0;
    bool restore_site = false;
    int site_idx = 0;      // active spawn site index for Normal monsters (into ordered_sites)
    std::vector<size_t> ordered_sites;

    // Reverse Drop Lookup state (mode == 1)
    int drop_kind_filter = -1; // -1 = All, 0..5 = ItemKind
    std::vector<size_t> visible_drops;
    int drop_selected = 0;
    std::vector<size_t> visible_sources;
    int source_selected = 0;

    // Showcase state (mode == 3 Drivers, 4 Blades, 5 Weapons)
    int driver_scope = 0;    // 0=All, 1=Main, 2=Torna
    std::vector<size_t> visible_drivers;
    int driver_selected = 0;
    int driver_outfit = 0;
    studio::WeaponStance driver_stance = studio::WeaponStance::Drawn;

    int blade_role_filter = 0;   // 0=All, 1=ATK(2), 2=TNK(1), 3=HLR(3)
    int blade_group_filter = -1; // -1=All, 0..5=BladeGroup
    std::vector<size_t> visible_blades;
    int blade_selected = 0;
    int blade_outfit = 0;
    studio::WeaponStance blade_stance = studio::WeaponStance::Drawn;

    int weapon_browse_mode = 0;  // 0=By Weapon Type, 1=By Owner Blade
    int weapon_kind_filter = 0;  // 0=All, 1=Exclusive, 2=Core Chip
    int weapon_type_filter = -1; // -1=All, 0..N-1 index into index.showcase.weapon_types
    int weapon_owner_filter = -1;// -1=All, 0..M-1 index into index.showcase.weapon_owners
    std::vector<size_t> visible_weapons;
    int weapon_selected = 0;

    // Shared Quick Fitting session (shares identical try-on/preset logic with Standalone Fitting Room)
    bool fit_open = false;
    FittingSession fit_session{};

    uint32_t map = 0;
    Point player{};
    int scope = 0, selected = 0;
    Target target = Target::Spawn;
    saves::CodexField field{};
    int segment = 0;  // 0 = automatic, 1..N = manual segment midpoint.
    struct Patrol {
        Point origin{};
        uint64_t ticket{};
        std::vector<world::RoutePick> choices;
        bool pending{}, connected{};
        std::optional<world::RoutePick> pick;
        std::optional<Point> observation;
    } patrol;

    struct TravelCandidate {
        size_t landmark_idx = 0;
        bool discovered = false;
        bool has_landing = false;
        nav::RouteKind route = nav::RouteKind::Unknown;
        float walk_len = 0.f;
        float direct_dist = 0.f;
    };
    struct TravelHint {
        size_t entry = size_t(-1), site{};
        Target target{};
        int segment{};
        bool free_view{};
        uint64_t prog_rev{};
        float delay{};
        uint64_t ticket{};
        bool evaluated{};
        bool manual_pick{};
        std::vector<size_t> submitted;
        std::vector<TravelCandidate> candidates;
        int picked = 0;
        bool matches(size_t i, size_t s, Target t, int seg, bool fv, uint64_t rev) const {
            return entry == i && site == s && target == t && segment == seg && free_view == fv && prog_rev == rev;
        }
    } hint;
    uint32_t restore_landmark = 0;
    struct Journey {
        uint64_t reservation{}, session{}, visit{}, arrival{}, ticket{}, serial{};
        uint32_t map{}, config{}, pop{}, talk{}, material{}, shop{}, quest_uid{}, community_flag{};
        bool salvage{};
        int talk_state{};
        bool torna{};
        Target target{};
        int segment{};
        float age{}, stable{};
        std::optional<Point> last;
        std::vector<world::RoutePick> choices;
    } journey;
    uint64_t travel_serial_seq = 0;
    void update_hint(float dt);
    const TravelCandidate *active_travel_candidate() const;
    const world::Landmark *selected_landmark() const;
    const world::Landmark *recommended() const;
    void step_travel_candidate(int dir);
    void start_travel();
    void resume_travel(saves::CodexField live, float dt);

    std::vector<size_t> visible;
    std::string tracking;

    // Lists are centered on selection. Store stable index identities, not pointers
    // into filtered lists or a copy of the model / async patrol session.
    struct TalkPage {
        uint32_t person{}, id{};
        int cursor{};
    } talk_page;
    uint64_t talk_session{};
    uint32_t talk_session_id{};
    struct TalkRoute {
        uint64_t visit{}, ticket{}, revision{};
        uint32_t id{}, landing{};
        bool walk{};
        std::vector<uint32_t> approaches;
        int state{};
        std::optional<Point> origin;
        std::vector<uint32_t> rows;
        nav::Stage stage{};
        std::string action;
        bool matches(uint64_t token, uint32_t talk, int phase, uint64_t rev) const {
            return id == talk && state == phase && visit == token && revision == rev;
        }
    } talk_route;
    void update_talk_route();
    const world::Landmark *talk_landing(const world::TalkSite &site) const;
    struct MaterialPage {
        uint32_t id{};
        size_t site = size_t(-1);
        int cursor{}, filter{};
        size_t focus = size_t(-1);
    } material_page;
    struct Approach {
        uint32_t landing{};
        nav::RouteKind kind = nav::RouteKind::Unknown;
        float length{};
        bool checked{};
        std::string action;
    };
    struct MaterialRoutes {
        uint64_t visit{}, revision{}, ticket{};
        uint32_t item{};
        size_t pending{};
        std::optional<Point> origin;
        std::vector<uint32_t> starts;
        std::vector<Approach> approaches;
        std::vector<size_t> order;
        size_t next{};
    } material_routes;
    uint64_t material_session{};
    uint32_t material_session_id{};
    struct ShopPage {
        uint32_t shop_id{}, pouch_id{}, chip_id{};
        int filter{}, cursor{};
        size_t npc_idx{};
        bool npc_manual{};
    } shop_page;
    struct ShopRoute {
        uint64_t visit{}, revision{}, ticket{};
        uint32_t shop_id{}, pop_row{}, landing{};
        bool walk{}, checked{};
        nav::RouteKind kind = nav::RouteKind::Unknown;
        float length{};
        std::optional<Point> origin;
        std::vector<uint32_t> starts;
        std::string action;
    } shop_route;
    uint64_t shop_session{};
    uint32_t shop_session_id{};
    struct QuestPage {
        uint32_t quest_uid{}, community_flag{};
        int filter{}, cursor{};
        size_t anchor_idx{};
        bool anchor_manual{};
    } quest_page;
    struct QuestRoute {
        uint64_t visit{}, revision{}, ticket{};
        uint32_t quest_uid{}, community_flag{}, pop_row{}, landing{};
        bool walk{}, checked{};
        nav::RouteKind kind = nav::RouteKind::Unknown;
        float length{};
        std::optional<Point> origin;
        std::vector<uint32_t> starts;
        std::string action;
    } quest_route;
    uint64_t quest_session{};
    uint32_t quest_session_uid{}, quest_session_comm{};
    enum class TalkAction { Info, Open, Route, Blade, Driver, Node, Material, Site, Monster, Pin,
                            Shop, Pouch, Chip, ShopPin, ShopNpcCycle,
                            Quest, Community, QuestPin, QuestAnchorCycle };
    struct TalkLine {
        std::string text;
        TalkAction action{};
        size_t key{};
        uint32_t color = kWhite;
    };
    struct MaterialDirectory {
        uint64_t visit{}, revision{}, data{};
        int filter = -1;
        bool english{}, free{};
        std::vector<TalkLine> rows;
    };
    mutable MaterialDirectory directory;
    mutable MaterialDirectory shop_directory;
    mutable MaterialDirectory quest_directory;
    int quest_live_state(const world::QuestEntry &q) const;
    bool quest_anchor_visible(const world::QuestAnchor &a) const;
    const world::QuestAnchor *active_quest_anchor() const;
    bool quest_visible(const world::QuestEntry &q) const;
    bool community_visible(const world::CommunityMember &m) const;
    std::string quest_cond_summary(const world::ShopCondition &c, bool en) const;
    uint32_t linked_quest() const;
    void open_quest(uint32_t uid);
    void open_community(uint32_t hflag);
    void update_quest_route();
    void route_quest();
    std::vector<TalkLine> quest_lines() const;
    bool input_quests(const Event &e, Rect r, float s);
    void draw_quests(const Canvas &c, Rect r, float alpha) const;
    bool shop_npc_visible(const world::ShopNpc &n) const;
    bool shop_source_visible(const world::ShopEntry &sh, bool is_add, uint32_t cond_id) const;
    std::string shop_cond_brief(const world::ShopCondition &c, bool en) const;
    const world::ShopNpc *active_shop_npc(const world::ShopEntry &sh) const;
    bool shop_visible(const world::ShopEntry &sh) const;
    bool pouch_visible(const world::PouchItemEntry &p) const;
    bool chip_visible(const world::ChipItemEntry &c) const;
    uint32_t linked_pouch() const;
    void open_shop(uint32_t id);
    void open_pouch(uint32_t id);
    void open_chip(uint32_t id);
    void update_shop_route();
    void route_shop();
    std::vector<TalkLine> shop_lines() const;
    bool input_shops(const Event &e, Rect r, float s);
    void draw_shops(const Canvas &c, Rect r, float alpha) const;
    int material_cursor(const std::vector<TalkLine> &lines) const;
    bool drop_visible(const world::DropSource &source) const;
    bool site_visible(const world::GatheringSite &site) const;
    bool material_visible(const world::Material &item) const;
    void update_material_routes();
    void open_material(uint32_t id);
    uint32_t linked_material() const;
    std::vector<TalkLine> material_lines() const;
    void route_material();
    int talk_gate(const world::TalkGate &g) const;
    bool talk_visible(const world::Talk &t) const;
    uint32_t linked_talk() const;
    void open_talk(uint32_t id, uint32_t person = 0);
    std::vector<TalkLine> talk_lines() const;
    bool input_talks(const Event &e, Rect r, float s);
    void draw_talks(const Canvas &c, Rect r, float alpha) const;
    void route_talk(const world::Talk &t);
    struct Page {
        int mode, affinity_cursor;
        int role, group, outfit;
        studio::WeaponStance stance;
        size_t blade, monster, site;
        int scope, roster, category, tab, drop_row, segment;
        Target target;
        int kind, item, source;
        uint32_t manual_landmark;
        int driver_scope, driver_outfit;
        size_t driver;
        studio::WeaponStance driver_stance;
        TalkPage talk;
        bool detail;
        MaterialPage material;
        ShopPage shop;
        QuestPage quest;
    };
    std::vector<Page> history;
    int affinity_cursor = -1;
    bool affinity_detail = false;
    std::vector<world::AffinityLink> links;
    void save_page();
    void restore_page();
    void reset_pages();
    void build_links();
    bool input_links(const Event &e, Rect r, float s);
    void draw_links(const Canvas &c, Rect r, float alpha) const;

    // Inline accessors
    int count() const { return static_cast<int>(visible.size()); }
    const world::Entry &entry(int i) const { return index.entries[visible[i]]; }
    int first(int vis) const {
        return std::clamp(selected - vis / 2, 0, std::max(0, count() - vis));
    }
    int drop_first(int vis) const {
        return std::clamp(drop_selected - vis / 2, 0, std::max(0, static_cast<int>(visible_drops.size()) - vis));
    }
    int source_first(int vis) const {
        return std::clamp(source_selected - vis / 2, 0, std::max(0, static_cast<int>(visible_sources.size()) - vis));
    }
    int list_first(int sel, int total, int vis) const {
        return std::clamp(sel - vis / 2, 0, std::max(0, total - vis));
    }
    bool local(const world::Entry &e) const { return map && e.map == map && e.torna == field.torna(); }

    // Hub orchestrator, progress & unlock evaluation (xc2_guide.cpp)
    void set_free_view(bool enabled, bool notify = true);
    void refresh_from_store(bool force_progress = false);
    codex::UnlockResult driver_unlock(const world::DriverEntry &d) const { return store.driver_unlock(d); }
    codex::UnlockResult driver_outfit_unlock(const world::DriverEntry &d, int oi) const { return store.driver_outfit_unlock(d, oi); }
    codex::UnlockResult blade_unlock(const world::BladeEntry &b) const { return store.blade_unlock(b); }
    codex::UnlockResult blade_outfit_unlock(const world::BladeEntry &b, int oi) const { return store.blade_outfit_unlock(b, oi); }
    codex::UnlockResult weapon_unlock(const world::WeaponEntry &we) const { return store.weapon_unlock(we); }
    codex::UnlockResult monster_unlock(const world::Entry &e) const { return store.monster_unlock(e); }
    uint32_t monster_kills(const world::Entry &e) const { return store.monster_kills(e); }
    bool monster_seen(const world::Entry &e) const { return store.monster_seen(e); }
    uint32_t monster_best_time(const world::Entry &e) const { return store.monster_best_time(e); }
    bool selected_entry_unlocked() const;
    void sync_studio_selection();
    void opened(bool value);
    void tick(float dt_sec);
    bool input(const Event &e, Rect r, float s);
    void draw(const Canvas &c, Rect r, float alpha) const;

    enum class ExternalJumpKind : uint8_t { None, Monster, Material, Pouch, Talk, Quest, BladeAffinity };
    struct ExternalJump {
        ExternalJumpKind kind = ExternalJumpKind::None;
        size_t index = 0;
        uint32_t id = 0;
        bool auto_travel = false;
    } pending_jump;
    void queue_external_jump(ExternalJump j);
    void consume_external_jump();

    // Monster Codex, Drop Reverse Lookup & Navigation (xc2_guide_monsters.cpp)
    void rebuild_ordered_sites();
    const world::Site *active_site() const;
    size_t active_site_raw_index() const;
    const std::vector<Point> &active_route() const;
    void choose(int i);
    void update_patrol();
    std::optional<world::RoutePick> route_pick() const;
    std::optional<Point> current() const;
    const world::Landmark *nearby(const world::Entry &e, std::optional<Point> pos,
                                  const std::vector<Point> *route_override = nullptr) const;
    bool entry_visible_in_scope(const world::Entry &e) const;
    void filter_drops(uint32_t prefer_item_id = 0);
    void rebuild_drop_sources();
    void filter(int next, uint32_t prefer_config = 0);
    void jump_to_drop_item(uint32_t item_id);
    void jump_to_monster_entry(size_t entry_idx);
    void pin_direct_entry(const world::Entry &e);
    void pin();
    void tick_monsters_and_drops();
    bool input_monsters_and_drops(const Event &e, const WorldLayout &w, const Layout &l, float s);
    void draw_drops(const Canvas &c, const WorldLayout &w, const Layout &l, float s, float alpha) const;
    void draw_monsters(const Canvas &c, const WorldLayout &w, const Layout &l, float s, float alpha) const;

    // Drivers, Blades & Weapons Showcase (xc2_guide_showcase.cpp)
    void clamp_driver_outfit_unlocked();
    void clamp_blade_outfit_unlocked();
    int count_unlocked_driver_outfits(const world::DriverEntry &d) const;
    int count_unlocked_blade_outfits(const world::BladeEntry &b) const;
    bool step_driver_outfit(const world::DriverEntry &d, int dir);
    bool step_blade_outfit(const world::BladeEntry &b, int dir);
    void filter_drivers();
    void filter_blades();
    void filter_weapons();
    const world::WeaponOwnerRef *resolve_weapon_jump_owner(const world::WeaponEntry &we) const;
    void jump_to_owner_showcase(const world::WeaponOwnerRef &owner);
    void tick_showcase_portraits();
    void input_showcase(const Event &e, const WorldLayout &w, const Layout &l, float s);
    void draw_showcase(const Canvas &c, Rect r, const WorldLayout &w, const Layout &l, float s, float alpha) const;

    // Thin bridge to shared StudioViewportController & FittingSession (xc2_guide_viewport.cpp)
    ui::StudioVoiceMeta current_voice_meta() const;
    ui::StudioViewportViewConfig current_view_config(const std::string &header_top,
                                                     const std::string &header_title) const;
    std::string current_screenshot_tag() const;
    void open_fit();
    void close_fit();
    bool input_studio_viewport(const Event &e, Rect r, const WorldLayout &w, const Layout &l,
                               float s, bool studio_visible, bool &out_handled_cancel);
    void draw_studio_viewport(const Canvas &c, Rect vr, const WorldLayout &w, float s, float alpha,
                              const std::string &header_top, const std::string &header_title) const;
    void draw_pure_view(const Canvas &c, Rect r, const WorldLayout &w, float s, float alpha) const;
    void draw_portrait_badge(const Canvas &c, Rect cell, studio::PortraitTex tex, float s, float alpha,
                             bool is_unique = false) const;
    void draw_locked_badge(const Canvas &c, Rect cell, float s, float alpha) const;
    void draw_locked_detail(const Canvas &c, const Layout &l, const WorldLayout &w, float s, float alpha,
                            const codex::UnlockResult &ur, const std::string &kind_label) const;
    void draw_free_view_toggle(const Canvas &c, const WorldLayout &w, float s, float alpha) const;
};

}  // namespace xc2::guide::detail
