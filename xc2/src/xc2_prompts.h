// SPDX-License-Identifier: GPL-3.0-or-later
// Live in-place button prompt replacement for Xenoblade Chronicles 2 (Switch / Xbox / PlayStation).
// Zero copyrighted game assets are stored in the repository: atlas headers are read at run time from
// the player's own bf2.ard via xc2::nav::read_archive_file(), original Switch blocks are snapshotted
// for lossless restore and lossless Xbox A/B/X/Y permutation, and Xbox shoulder/menu plus PlayStation
// glyphs are rendered procedurally with 4x supersampled SDF shapes matching XC2's UI art style.
#pragma once

#include <cstdint>

namespace xc2::prompts {

// Provide the guest main module base address so battle state (GfGameBattle::isBattle) can be read safely.
void set_main_base(uint64_t main_base);

// Publish the active controller kind from LiveInput (matches nxrt::input::PadKind: 0=Other, 1=Xbox, 2=PlayStation, 3=Switch, -1=none).
void note_pad_kind(int pad_kind);

// True once tick() has run at least once (false in headless runs or before the first HUD frame).
bool is_active();

// True when Xbox/PlayStation South<->East confirm/cancel swap is active (outside the weapon-drawn battle stance);
// Switch is always false.
bool swap_confirm_active();

// True while the effective prompt style is keyboard/mouse (the style that draws key labels). The binding context is only driven from
// here, so a gamepad user never sees a different context than before.
bool keyboard_style_active();

// Active effective prompt style (0=Switch, 1=Xbox, 2=PlayStation, 3=Keyboard) for HUD / QuickHub / Alvis button hints.
int active_prompt_style();

// Which device the player used last, for [prompts] style = auto: 1 keyboard/mouse, 2 pad. The play layer tracks this itself, but only
// from its own frame hook, which this game does not have - so without this the style would stay "keyboard" for the whole session.
void note_last_device(int device);

// Called once per rendered frame from the HUD callback (low-cost: only scans periodically or when style/battle state changes).
void tick();

// Reset cached state on shutdown.
void shutdown();

}  // namespace xc2::prompts
