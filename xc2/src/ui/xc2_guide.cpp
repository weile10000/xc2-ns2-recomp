// SPDX-License-Identifier: GPL-3.0-or-later
// F2 World Codex & Battle Lessons Hub registration, top-level orchestrator,
// 3+3 grouped tab routing, and shared CodexStore synchronization.
#include "ui/xc2_guide.h"
#include "ui/xc2_guide_internal.h"
#include "ui/xc2_ui_sfx.h"
#include "xc2_nav_overlay.h"
#include "nxrt/log.h"

#include <algorithm>
#include <memory>

namespace xc2::guide::detail {

void WorldPanel::set_free_view(bool enabled, bool notify) {
    reset_pages();
    hint = {};
    if (journey.reservation) {
        nav::cancel_world_reservation(journey.reservation);
        journey = {};
    }
    store.set_free_view(enabled, notify);
    seen_state_rev = store.state_rev;
    if (!free_view) {
        clamp_driver_outfit_unlocked();
        clamp_blade_outfit_unlocked();
    }
    if (loaded) {
        filter(scope);
        sync_studio_selection();
    }
}

void WorldPanel::refresh_from_store(bool force_progress) {
    const uint64_t prev_live_rev = store.live_prog_rev;
    store.poll_and_refresh(force_progress);
    const bool data_changed = (seen_data_rev != store.data_rev);
    const bool state_changed = (seen_state_rev != store.state_rev);
    if (!data_changed && !state_changed) return;

    if (fit_open && store.live_prog_rev != prev_live_rev) {
        close_fit();
    }
    seen_data_rev = store.data_rev;
    seen_state_rev = store.state_rev;

    hint = {};
    if (data_changed) reset_pages();
    if (data_changed && loaded) {
        filter_drivers();
        filter_blades();
        filter_weapons();
        filter(scope);
        sync_studio_selection();
    } else if (state_changed && loaded) {
        if (!free_view) {
            clamp_driver_outfit_unlocked();
            clamp_blade_outfit_unlocked();
        }
        if (mode == 0 && scope == 0) {
            filter(scope);
        } else {
            sync_studio_selection();
        }
    }
    if (affinity_cursor >= 0) build_links();
}

bool WorldPanel::selected_entry_unlocked() const {
    if (!loaded) return false;
    if (mode == 3) {
        if (visible_drivers.empty()) return false;
        const auto &d = index.showcase.drivers[visible_drivers[std::clamp(driver_selected, 0, static_cast<int>(visible_drivers.size()) - 1)]];
        return driver_unlock(d).unlocked;
    }
    if (mode == 4) {
        if (visible_blades.empty()) return false;
        const auto &b = index.showcase.blades[visible_blades[std::clamp(blade_selected, 0, static_cast<int>(visible_blades.size()) - 1)]];
        return blade_unlock(b).unlocked;
    }
    if (mode == 5) {
        if (visible_weapons.empty()) return false;
        const auto &we = index.showcase.weapons[visible_weapons[std::clamp(weapon_selected, 0, static_cast<int>(visible_weapons.size()) - 1)]];
        return weapon_unlock(we).unlocked;
    }
    if (mode == 0) {
        if (!count()) return false;
        return monster_unlock(entry(selected)).unlocked;
    }
    return true;
}

void WorldPanel::sync_studio_selection() {
    auto &vp = ui::shared_studio_viewport();
    vp.sync_voice(current_voice_meta(), active);
    if (!active || affinity_cursor >= 0 || mode == 1 || mode == 2 || mode == 6 || mode == 7 || mode == 8 || mode == 9) {
        vp.set_pure_view(false);
        studio::set_active(false);
        return;
    }
    if (fit_open && (mode == 3 || mode == 4)) {
        const auto req = fit_session.build_request(store);
        if (req.model_path.empty()) { studio::set_active(false); return; }
        studio::set_active(true);
        studio::request_model(req);
        return;
    }
    if (mode == 3) {
        if (!loaded || visible_drivers.empty()) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        const auto &d = index.showcase.drivers[visible_drivers[std::clamp(driver_selected, 0, static_cast<int>(visible_drivers.size()) - 1)]];
        if (!driver_unlock(d).unlocked) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        clamp_driver_outfit_unlocked();
        auto req = build_driver_request(d, driver_outfit, driver_stance);
        if (req.model_path.empty()) { studio::set_active(false); return; }
        studio::set_active(true);
        studio::request_model(req);
        return;
    }
    if (mode == 4) {
        if (!loaded || visible_blades.empty()) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        const auto &b = index.showcase.blades[visible_blades[std::clamp(blade_selected, 0, static_cast<int>(visible_blades.size()) - 1)]];
        if (!blade_unlock(b).unlocked) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        clamp_blade_outfit_unlocked();
        auto req = build_blade_request(b, blade_outfit, blade_stance);
        if (req.model_path.empty()) { studio::set_active(false); return; }
        studio::set_active(true);
        studio::request_model(req);
        return;
    }
    if (mode == 5) {
        if (!loaded || visible_weapons.empty()) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        const auto &we = index.showcase.weapons[visible_weapons[std::clamp(weapon_selected, 0, static_cast<int>(visible_weapons.size()) - 1)]];
        if (!weapon_unlock(we).unlocked) {
            vp.set_pure_view(false);
            studio::set_active(false);
            return;
        }
        auto req = build_weapon_request(we);
        if (req.model_path.empty()) { studio::set_active(false); return; }
        studio::set_active(true);
        studio::request_model(req);
        return;
    }
    if (!loaded || !count()) {
        vp.set_pure_view(false);
        studio::set_active(false);
        return;
    }
    const auto &e = entry(selected);
    if (!monster_unlock(e).unlocked || e.model.empty()) {
        vp.set_pure_view(false);
        studio::set_active(false);
        return;
    }
    studio::ModelRequest req{};
    req.model_path = e.model;
    req.motion_path = e.motion;
    req.clip_suffix = "idle";
    req.head_bone = e.headBone.empty() ? "JU_head" : e.headBone;
    req.center_bone = e.centerBone;
    req.key = studio::make_key(req.model_path);
    studio::set_active(true);
    studio::request_model(req);
}

void WorldPanel::opened(bool value) {
    std::lock_guard guard(mu);
    auto &vp = ui::shared_studio_viewport();
    if (fit_open) close_fit();
    active = value;
    if (!value) {
        // Pinning closes the hub. Keep the trail for the same field session.
        if (!history.empty()) save_page();
        if (mode == 6) lessons.opened(false);
        vp.release(ui::studio_logic::ViewportOwner::WorldCodex);
        return;
    }
    // Claim exclusive StudioViewport ownership with .mot bar expanded by default in World Codex.
    vp.acquire(ui::studio_logic::ViewportOwner::WorldCodex, /*default_anim_bar_expanded=*/true);
    detail_tab = 0;
    const auto live = saves::codex_field();
    if (live.token != field.token) {
        const auto kept_talk = talk_page;
        const auto kept_talk_sess = talk_session;
        const auto kept_talk_id = talk_session_id;
        const auto kept_material = material_page;
        const auto kept_mat_sess = material_session;
        const auto kept_mat_id = material_session_id;
        const auto kept_shop = shop_page;
        const auto kept_shop_sess = shop_session;
        const auto kept_shop_id = shop_session_id;
        const auto kept_quest = quest_page;
        const auto kept_quest_sess = quest_session;
        const auto kept_quest_uid = quest_session_uid;
        const auto kept_quest_comm = quest_session_comm;
        const auto cur_sess = saves::travel_session();
        reset_pages();
        if (mode == 7 && kept_talk.id && kept_talk_sess && kept_talk_sess == cur_sess &&
            kept_talk.id == kept_talk_id) {
            talk_page = kept_talk;
            talk_session = kept_talk_sess;
            talk_session_id = kept_talk_id;
        }
        if (mode == 2 && kept_material.id && kept_mat_sess && kept_mat_sess == cur_sess &&
            kept_material.id == kept_mat_id) {
            material_page = kept_material;
            material_session = kept_mat_sess;
            material_session_id = kept_mat_id;
        }
        if (mode == 8 && kept_shop.shop_id && kept_shop_sess && kept_shop_sess == cur_sess &&
            kept_shop.shop_id == kept_shop_id) {
            shop_page = kept_shop;
            shop_session = kept_shop_sess;
            shop_session_id = kept_shop_id;
        }
        if (mode == 9 && (kept_quest.quest_uid || kept_quest.community_flag) &&
            kept_quest_sess && kept_quest_sess == cur_sess &&
            kept_quest.quest_uid == kept_quest_uid && kept_quest.community_flag == kept_quest_comm) {
            quest_page = kept_quest;
            quest_session = kept_quest_sess;
            quest_session_uid = kept_quest_uid;
            quest_session_comm = kept_quest_comm;
        }
        scope = 0;
    }
    field = live;
    map = live.map();
    located = false;
    tracking.clear();
    store.ensure_loading();
    refresh_from_store(true);
    if (loaded) {
        if (visible_drivers.empty()) filter_drivers();
        if (visible_blades.empty()) filter_blades();
        if (visible_weapons.empty()) filter_weapons();
        filter(scope);
    }
    if (mode == 6) lessons.opened(true);
    if (mode == 1 && loaded) filter_drops();
    if (loaded && !history.empty()) restore_page();
    else sync_studio_selection();
    consume_external_jump();
}

void WorldPanel::queue_external_jump(ExternalJump j) {
    std::lock_guard guard(mu);
    pending_jump = j;
}

void WorldPanel::consume_external_jump() {
    if (pending_jump.kind == ExternalJumpKind::None || !loaded) return;
    const auto j = pending_jump;
    pending_jump = {};
    if (j.kind == ExternalJumpKind::Monster) {
        if (j.index < index.entries.size()) {
            jump_to_monster_entry(j.index);
            if (j.auto_travel && count() && selected_entry_unlocked()) {
                update_hint(0.f);
                start_travel();
            }
        }
    } else if (j.kind == ExternalJumpKind::Material && j.id) {
        open_material(j.id);
        if (j.index != size_t(-1) && mode == 2 && material_page.id == j.id && index.materials.contains(j.id)) {
            const auto &sites = index.materials.at(j.id).sites;
            if (j.index < sites.size() && site_visible(sites[j.index])) material_page.site = j.index;
        }
    } else if (j.kind == ExternalJumpKind::Pouch && j.id) {
        open_pouch(j.id);
    } else if (j.kind == ExternalJumpKind::Talk && j.id) {
        open_talk(j.id);
    } else if (j.kind == ExternalJumpKind::Quest && j.id) {
        open_quest(j.id);
    } else if (j.kind == ExternalJumpKind::BladeAffinity && j.id) {
        reset_pages();
        mode = 4;
        blade_role_filter = 0;
        blade_group_filter = -1;
        filter_blades();
        for (size_t i = 0; i < visible_blades.size(); ++i) {
            if (index.showcase.blades[visible_blades[i]].id == j.id) {
                blade_selected = static_cast<int>(i);
                affinity_cursor = 0;
                build_links();
                sync_studio_selection();
                break;
            }
        }
    }
}

void WorldPanel::tick(float dt_sec) {
    std::lock_guard guard(mu);
    const auto live = saves::codex_field();
    nav::expire_world_pin(live.token);
    if (journey.reservation) resume_travel(live, dt_sec);
    if (!active) return;

    ui::shared_studio_viewport().tick(ui::studio_logic::ViewportOwner::WorldCodex, dt_sec, current_voice_meta());
    refresh_from_store(false);
    if (pending_jump.kind != ExternalJumpKind::None && loaded) consume_external_jump();

    if (field.token != live.token) {
        reset_pages();
        hint = {};
        field = live;
        map = live.map();
        located = false;
        visible.clear();
        if (loaded) filter(0);
    }
    if (mode == 7) {
        update_talk_route();
        return;
    }
    if (affinity_cursor >= 0) return;
    if (mode == 9) {
        update_quest_route();
        return;
    }
    if (mode == 8) {
        update_shop_route();
        return;
    }
    if (mode == 2) {
        update_material_routes();
        return;
    }
    if (mode == 6) {
        lessons.tick(dt_sec);
        return;
    }
    if (mode >= 3) {
        tick_showcase_portraits();
        return;
    }
    tick_monsters_and_drops();
    if (mode == 0 && count() && detail_tab == 0 && selected_entry_unlocked()) update_hint(dt_sec);
    else hint = {};
}

bool WorldPanel::input(const Event &e, Rect r, float s) {
    std::lock_guard guard(mu);
    if (!active) return false;
    auto &vp = ui::shared_studio_viewport();
    WorldLayout w(r, s);
    Layout l(w.body, s);
    auto clicked = [&](Rect a) {
        return e.mouse_click && e.mouse_in_safe && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, a);
    };

    if (affinity_cursor >= 0) {
        if (saves::codex_field().token != field.token) return e.cancel;
        return input_links(e, r, s);
    }

    auto switch_mode = [&](int next_mode) {
        if (next_mode == mode) return;
        reset_pages();
        if (fit_open) close_fit();
        vp.reset_pointer_drag();
        vp.close_drawers();
        vp.set_pure_view(false);
        if (mode == 6) lessons.opened(false);
        mode = next_mode;
        if (mode == 6) lessons.opened(true);
        if (mode == 1) filter_drops();
        if (mode == 9 && field.torna()) quest_page.filter = 4; // Default to Community when entering Quests in Torna.
        sync_studio_selection();
    };

    const bool studio_visible =
        ((mode == 3 && loaded && !visible_drivers.empty()) ||
         (mode == 4 && loaded && !visible_blades.empty()) ||
         (mode == 5 && loaded && !visible_weapons.empty()) ||
         (mode == 0 && loaded && count() > 0)) &&
        selected_entry_unlocked();
    if (!studio_visible) vp.set_pure_view(false);

    if (fit_open) {
        const Rect vr = w.showcase_view(l, s);
        const Rect dbox = vp.quick_fit_drawer_rect(vr, s);
        const Rect fbtn = vp.quick_fit_button_rect(vr, s);
        bool need_sync = false;
        const bool want_close = fit_session.input_quick_drawer(store, e, dbox, fbtn, s, need_sync);
        if (want_close) {
            close_fit();
            return true;
        }
        if (need_sync) sync_studio_selection();
        // Keep orbit/zoom live outside the quick-fit drawer
        const bool outside = e.mouse_in_safe && e.mouse_x < dbox.x && ui::sdf::rect_contains(e.mouse_x, e.mouse_y, vr);
        if (e.stick_rx || e.stick_ry) studio::orbit(-e.stick_rx * e.dt_sec * 2.f, e.stick_ry * e.dt_sec * 2.f);
        if (e.zoom_in != e.zoom_out) studio::zoom((e.zoom_in ? 1.f : -1.f) * e.dt_sec * 5.f);
        if (outside && std::fabs(e.mouse_wheel_y) > 0.001f) studio::zoom(e.mouse_wheel_y > 0.f ? 1.f : -1.f);
        return false;
    }

    if (!vp.pure_view()) {
        if (e.tab_prev) {
            ui::sfx::play(ui::sfx::Cue::Tab);
            switch_mode(ui::studio_logic::next_codex_mode(mode, -1));
            return false;
        }
        if (e.tab_next || e.action_l) {
            ui::sfx::play(ui::sfx::Cue::Tab);
            switch_mode(ui::studio_logic::next_codex_mode(mode, 1));
            return false;
        }
        if (mode != 6 && clicked(w.free_view_btn)) {
            ui::sfx::play(ui::sfx::Cue::Confirm);
            set_free_view(!free_view);
            return false;
        }
        if (clicked(w.blades))    { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(4); return false; }
        if (clicked(w.drivers))   { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(3); return false; }
        if (clicked(w.weapons))   { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(5); return false; }
        if (clicked(w.monsters))  { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(0); return false; }
        if (clicked(w.drops))     { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(1); return false; }
        if (clicked(w.gathering)) { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(2); return false; }
        if (clicked(w.shops))     { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(8); return false; }
        if (clicked(w.quests))    { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(9); return false; }
        if (clicked(w.talks))     { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(7); return false; }
        if (clicked(w.lessons))   { ui::sfx::play(ui::sfx::Cue::Tab); switch_mode(6); return false; }
    }

    if (e.up || e.down || e.left || e.right || std::fabs(e.mouse_wheel_y) > 0.001f) {
        ui::sfx::play(ui::sfx::Cue::Cursor);
    } else if (e.confirm || e.mouse_click) {
        ui::sfx::play(ui::sfx::Cue::Confirm);
    } else if (e.cancel) {
        ui::sfx::play(ui::sfx::Cue::Cancel);
    }

    if (mode == 9) {
        if (saves::codex_field().token != field.token) return false;
        return input_quests(e, w.body, s);
    }
    if (mode == 8) {
        if (saves::codex_field().token != field.token) return false;
        return input_shops(e, w.body, s);
    }
    if (mode == 2) {
        if (saves::codex_field().token != field.token) return false;
        return input_talks(e, w.body, s);
    }
    if (mode == 7) {
        if (saves::codex_field().token != field.token) return e.cancel;
        return input_talks(e, w.body, s);
    }
    if (mode == 6) {
        return lessons.input(e, w.body, s);
    }

    if (!vp.pure_view() && vp.active_drawer() == ui::studio_logic::OverlayDrawer::None &&
        (mode == 0 || mode == 3 || mode == 4) && studio_visible &&
        (clicked(w.affinity) || (e.zoom_out && e.confirm) || e.toggle_hud_hide)) {
        if (saves::codex_field().token != field.token) return false;
        vp.reset_pointer_drag();
        save_page();
        affinity_cursor = 0;
        build_links();
        if (mode == 4 && affinity_cursor >= 0) {
            const auto totals = live_prog.chart_totals(index.affinity, links);
            NXLOG_I("guide", "affinity: live=%d torna=%d matched=%u unlocked=%u counted=%u",
                    int(live_prog.valid && live_prog.in_game), int(live_prog.is_torna),
                    totals.known, totals.unlocked, totals.counted);
        }
        sync_studio_selection();
        return false;
    }

    bool handled_cancel = false;
    if (input_studio_viewport(e, r, w, l, s, studio_visible, handled_cancel)) {
        return handled_cancel;
    }
    if (e.cancel && !history.empty()) {
        if (saves::codex_field().token == field.token) restore_page();
        return true;
    }

    if (mode >= 3) {
        input_showcase(e, w, l, s);
        return false;
    }

    return input_monsters_and_drops(e, w, l, s);
}

void WorldPanel::draw(const Canvas &c, Rect r, float alpha) const {
    if (!active) return;
    const auto s = c.scale;
    const auto &vp = ui::shared_studio_viewport();
    WorldLayout w(r, s);
    Layout l(w.body, s);

    if (affinity_cursor >= 0) {
        draw_links(c, r, alpha);
        return;
    }
    const bool pure_ok = vp.pure_view() && selected_entry_unlocked() &&
                         ((mode == 3 && loaded && !visible_drivers.empty()) ||
                          (mode == 4 && loaded && !visible_blades.empty()) ||
                          (mode == 5 && loaded && !visible_weapons.empty()) ||
                          (mode == 0 && loaded && count() > 0));
    if (pure_ok) {
        draw_pure_view(c, r, w, s, alpha);
        return;
    }

    // 3 + 7 grouped Codex tabs: [Blades, Drivers, Weapons] | [Monsters, Drops, Gather, Shops, Quests, Lessons, Talks]
    ui::sdf::button(c, w.blades,    tr("异刃",   "Blades"),   mode == 4, alpha, 12.5f);
    ui::sdf::button(c, w.drivers,   tr("御刃者", "Drivers"),  mode == 3, alpha, 12.5f);
    ui::sdf::button(c, w.weapons,   tr("武器",   "Weapons"),  mode == 5, alpha, 12.5f);
    ui::sdf::fill_bar(c, w.tab_divider.x, w.tab_divider.y, w.tab_divider.w, w.tab_divider.h, 0x5C8DA488u, alpha);
    ui::sdf::button(c, w.monsters,  tr("怪物",   "Monsters"), mode == 0, alpha, 12.5f);
    ui::sdf::button(c, w.drops,     tr("掉落",   "Drops"),    mode == 1, alpha, 12.5f);
    ui::sdf::button(c, w.gathering, tr("采集",   "Gather"),   mode == 2, alpha, 12.5f);
    ui::sdf::button(c, w.shops,     tr("商铺",   "Shops"),    mode == 8, alpha, 12.5f);
    ui::sdf::button(c, w.quests,    tr("任务",   "Quests"),   mode == 9, alpha, 12.5f);
    ui::sdf::button(c, w.lessons,   tr("教学",   "Lessons"),  mode == 6, alpha, 12.5f);

    if ((mode == 3 || mode == 4 || mode == 0) && !fit_open && vp.active_drawer() == ui::studio_logic::OverlayDrawer::None && selected_entry_unlocked())
        ui::sdf::button(c, w.affinity, tr("牵绊", "Links"), false, alpha, 12.f);

    ui::sdf::button(c, w.talks, tr("对话", "Talks"), mode == 7, alpha, 12.f);
    if (mode == 9) {
        draw_free_view_toggle(c, w, s, alpha);
        draw_quests(c, w.body, alpha);
        return;
    }
    if (mode == 8) {
        draw_free_view_toggle(c, w, s, alpha);
        draw_shops(c, w.body, alpha);
        return;
    }
    if (mode == 7) {
        draw_free_view_toggle(c, w, s, alpha);
        draw_talks(c, w.body, alpha);
        return;
    }
    if (mode == 6) {
        lessons.draw(c, w.body, alpha);
        return;
    }
    if (mode == 2) {
        draw_free_view_toggle(c, w, s, alpha);
        draw_talks(c, w.body, alpha);
        return;
    }

    if (mode >= 3) {
        draw_showcase(c, r, w, l, s, alpha);
        return;
    }

    // Scope buttons + Free View toggle + optional Clear Pin (Mode 0 Monsters & Mode 1 Drop Lookup)
    ui::sdf::button(c, w.scope[0], tr("本区", "Area"),  scope == 0, alpha, 12.5f);
    ui::sdf::button(c, w.scope[1], tr("本篇", "Main"),  scope == 1, alpha, 12.5f);
    ui::sdf::button(c, w.scope[2], tr("伊拉", "Torna"), scope == 2, alpha, 12.5f);
    draw_free_view_toggle(c, w, s, alpha);
    if (!tracking.empty())
        ui::sdf::button(c, w.clear, tr("取消追踪", "Clear pin"), false, alpha, 12.f);

    if (!loaded) {
        ui::sdf::box(c, w.body, false, alpha);
        std::string title, hint;
        if (failed) {
            title = tr("未能读取怪物图鉴数据", "Codex data unavailable");
            hint = tr("请检查本机游戏资源，重新打开图鉴。", "Check local game files and reopen the codex.");
        } else {
            title = tr("正在整理世界图鉴（异刃 / 御刃者 / 怪物 / 掉落表）…", "Loading World Codex (Blades, Drivers, Monsters & Drops)…");
            hint = tr("稍候片刻即可浏览全部 3D 展柜与图鉴。", "All 3D showcases and codex entries will appear shortly.");
        }
        ui::sdf::label(c, r.x + 32 * s, w.body.y + 56 * s, 23, kGold, title, r.w - 64 * s);
        ui::sdf::label(c, r.x + 32 * s, w.body.y + 108 * s, 16, kWhite, hint, r.w - 64 * s);
        return;
    }

    if (mode == 1) {
        draw_drops(c, w, l, s, alpha);
        return;
    }

    draw_monsters(c, w, l, s, alpha);
}

namespace {
std::weak_ptr<detail::WorldPanel> g_world_panel;
template <class P> void bind_panel(ui::HubModuleDesc d, std::shared_ptr<P> p) {
    d.on_open = [p] { p->opened(true); };
    d.on_close = [p] { p->opened(false); };
    d.on_tick = [p](float dt, bool) { p->tick(dt); };
    d.on_input = [p](const Event &e, Rect r, float s) { return p->input(e, r, s); };
    d.on_draw = [p](const Canvas &c, Rect r, float a) {
        std::lock_guard guard(p->mu);
        p->draw(c, r, a);
    };
    ui::register_hub_module(std::move(d));
}
}  // namespace

}  // namespace xc2::guide::detail

namespace xc2::guide {

namespace {
bool dispatch_jump(detail::WorldPanel::ExternalJump j) {
    auto p = detail::g_world_panel.lock();
    if (!p) return false;
    p->queue_external_jump(j);
    return ui::switch_hub_module("world_codex");
}
} // namespace

std::vector<FieldLink> visible_field_links(uint32_t skill) {
    std::vector<FieldLink> links;
    const auto p = detail::g_world_panel.lock();
    if (!skill || !p || !p->loaded) return links;
    for (const auto &[uid, q] : p->index.quests.quests) {
        if (!q.torna && std::find(q.field_skill_ids.begin(), q.field_skill_ids.end(), skill) != q.field_skill_ids.end()
            && p->quest_visible(q)) links.push_back({FieldLinkKind::Quest, uid});
    }
    for (const auto &[id, item] : p->index.materials) {
        if (item.key && !p->free_view) continue;
        for (size_t i = 0; i < item.sites.size(); ++i) {
            const auto &site = item.sites[i];
            if (site.skill_id != skill || site.torna || !p->site_visible(site)) continue;
            links.push_back({FieldLinkKind::Material, id, i});
            break;
        }
    }
    return links;
}

bool jump_to_monster(size_t entry_idx, bool auto_travel) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::Monster, entry_idx, 0u, auto_travel});
}
bool jump_to_material(uint32_t item_id, size_t site) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::Material, site, item_id, false});
}
bool jump_to_pouch(uint32_t item_id) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::Pouch, 0u, item_id, false});
}
bool jump_to_talk(uint32_t talk_id) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::Talk, 0u, talk_id, false});
}
bool jump_to_quest(uint32_t quest_id) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::Quest, 0u, quest_id, false});
}
bool jump_to_blade_affinity(uint32_t blade_id) {
    return dispatch_jump({detail::WorldPanel::ExternalJumpKind::BladeAffinity, 0u, blade_id, false});
}

void init() {
    // F2 Top Bar order: Save Manager (10) -> World Codex (20, includes Battle Lessons) -> Fitting Room (30)
    {
        ui::HubModuleDesc d{};
        d.id = "world_codex";
        d.title = "世界图鉴";
        d.subtitle = "异刃 / 御刃者 / 武器 3D 展柜 · 怪物、掉落、采集、商铺与战斗教学";
        d.footer_hint = "[-/L] 分类  [ZL+A/U] 牵绊  [B] 返回  [左键/右摇杆] 旋转  [右中键/L3+左摇杆] 平移  [滚轮/ZL·ZR] 缩放  [R/RS] 复位  [V] 语音  [H] 纯享  [P] 无UI截图";
        d.title_en = "World Codex";
        d.subtitle_en = "Blades / Drivers / Weapons 3D Studio · Monsters, Drops, Gather, Shops & Lessons";
        d.footer_en =
            "[-/L] Mode  [ZL+A/U] Links  [B] Back  [LMB/R-Stick] Orbit  [RMB/L3+L-Stick] Pan  [Wheel/ZL·ZR] Zoom  [R/RS] Reset  [V] Voice  [H] Pure  [P] Clean PNG";
        d.order = 20;
        auto panel = std::make_shared<detail::WorldPanel>();
        detail::g_world_panel = panel;
        detail::bind_panel(d, std::move(panel));
    }

    // Peer Standalone Fitting Room (order = 30) sharing CodexStore, StudioViewportController, and FittingSession
    register_fitting_room_module();
}

}  // namespace xc2::guide
