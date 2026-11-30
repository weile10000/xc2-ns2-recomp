// SPDX-License-Identifier: GPL-3.0-or-later
// On-the-fly party Driver/Blade leader switching (field + live mid-battle with Special & Blade HUD sync) for XC2 3.0.1.
#pragma once

#include <cstdint>

#include "xc2_party_logic.h"

namespace xc2::party {

// Registers the 3.0.1 runtime hooks (GameApplet::update, TargetManager::onReset, Special HUD, Blade HUD binders).
void arm_301(uint64_t main_base);

// Live master switch for the whole feature ([xc2] party_switch, default off). On enables LB+face chords,
// keyboard cycles, and the diamond HUD; off keeps stock input so cheats that use those buttons are not masked.
bool enabled();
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
