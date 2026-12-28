// SPDX-License-Identifier: GPL-3.0-or-later
// Apart from lowlat.h (which needs the Vulkan headers) so that tests/gfx/test_lowlat_interval.cpp can build alone.
#pragma once
#include <cstdint>

namespace nxrt::extras {

// The minimum interval of the Reflex sleep mode for a cap and a floor, in microseconds: the cap's period, never under the floor; 0 = no cap.
inline uint32_t lowlat_min_interval_us(double cap_fps, double floor_ms) {
    if (!(cap_fps > 0)) return 0;
    uint32_t us = static_cast<uint32_t>(1e6 / cap_fps);
    const double floor_us = floor_ms > 0 ? floor_ms * 1000.0 : 0.0;
    if (floor_us > static_cast<double>(us)) us = static_cast<uint32_t>(floor_us) + (floor_us > static_cast<double>(static_cast<uint32_t>(floor_us)) ? 1u : 0u);
    return us;
}

}  // namespace nxrt::extras
