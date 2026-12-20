// SPDX-License-Identifier: GPL-3.0-or-later
// Stage 3 Guest XPBD Skeleton Physics Solver (XC2 Retail 3.0.1, zero re-lift).
// Controlled live by [xc2] xpbd_physics (F1 > Gameplay, default OFF) or XC2_BONE_PROBE=1.
#pragma once

#include <cstdint>

namespace xc2::physics {

void arm_301(uint64_t main_base);

bool enabled();

}  // namespace xc2::physics
