// SPDX-License-Identifier: GPL-3.0-or-later
// Battle LB-hold Driver-switch diamond overlay (replaces bottom-right Arts palette while LB is held in battle).
#pragma once

#include "nxrt/overlay.h"

namespace xc2::party {

// Draws the 4-diamond battle Driver-switch palette (East = next Driver portrait, West = prev Driver portrait,
// North & South = empty diamonds) while LB is held in combat.
void draw_overlay(const nxrt::gfx::HudCanvas& c);

}  // namespace xc2::party
