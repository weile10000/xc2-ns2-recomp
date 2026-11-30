// SPDX-License-Identifier: GPL-3.0-or-later
// LB-hold leader-switch diamond overlay (in battle it replaces the bottom-right Arts palette while LB is held).
#pragma once

#include "nxrt/overlay.h"

namespace xc2::party {

// Draws the 4-diamond switch palette while LB is held: East / West = next / prev Driver portrait; North / South =
// next / prev Blade on the field, empty diamonds in battle.
void draw_overlay(const nxrt::gfx::HudCanvas& c);

}  // namespace xc2::party
