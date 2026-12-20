// SPDX-License-Identifier: GPL-3.0-or-later
// Stage 3 Dual Aegis field companion (Pyra & Mythra on screen together) for XC2 3.0.1, zero re-lift.
// Controlled live by [xc2] dual_aegis (F1 > Gameplay, default OFF) or XC2_DUAL_AEGIS_PROBE=1.
#pragma once

#include <cstdint>

namespace xc2::aegis {

void arm_301(uint64_t main_base);

bool enabled();

}  // namespace xc2::aegis
