// SPDX-License-Identifier: GPL-3.0-or-later
// On-the-fly party Driver/Blade leader switching (field + live mid-battle with Special & Blade HUD sync) for XC2 3.0.1.
#pragma once

#include <cstdint>

#include "xc2_party_logic.h"
#include "xc2_party_formation.h"

struct Ctx;

namespace xc2::party {

// Called only on the game thread after checking the live save and field gates.
formation::Result enqueue_formation(::Ctx *ctx, uint64_t mb, const formation::Plan &plan, uint64_t &ticket,
                                    std::array<float,3> &position);
bool identity_pending(::Ctx *ctx, uint64_t mb, uint64_t ticket);
bool formation_menu_open(::Ctx *ctx, uint64_t mb);
bool formation_position(::Ctx *ctx, uint64_t mb, std::array<float,3> &pos);

// Registers the 3.0.1 runtime hooks (GameApplet::update, TargetManager::onReset, Special HUD, Blade HUD binders).
void arm_301(uint64_t main_base);

// Live master switch for the whole feature ([xc2] party_switch, default off). On enables LB+face chords,
// keyboard cycles, and the diamond HUD; off keeps stock input so cheats that use those buttons are not masked.
bool enabled();

// True while the game's own main menu (+ menu) is up. Updated once per GameApplet tick, but only while something asks for it:
// [xc2] party_switch, or the keyboard/mouse prompt style (which uses it to pick the binding context).
bool main_menu_open();
void sync_enabled();  // re-read [xc2] party_switch (F1 writes it live)

// Queues a leader-cycle request from the input thread to execute safely on the next GameApplet::update tick.
void request_cycle(CycleMode mode);

// True while the feature is on, in-game state is active, unlocked, and not in a cutscene (controls LB+ABXY chord masking).
bool is_chord_ready();

// Publishes live LB/RB shoulder button state from the input thread for the battle LB-hold palette UI.
void set_pad_modifiers(bool lb_held, bool rb_held);

// Lock-free snapshot read by the HUD overlay to draw the 4-diamond switch palette while LB is held.
SwitchHudPreview switch_hud_preview();

}  // namespace xc2::party
