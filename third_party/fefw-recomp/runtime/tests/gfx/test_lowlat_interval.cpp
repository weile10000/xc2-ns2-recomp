// SPDX-License-Identifier: GPL-3.0-or-later
// While Reflex paces the frames the frame limiter does not wait, so the limiter's refresh floor is handed to Reflex as
// part of its minimum interval.
#include "test_framework.h"

#include <cstdint>
#include <cstdio>

#include "nxrt/lowlat_interval.h"

NXTEST_GROUP(gfx_lowlat_interval)

NXTEST(reflex_interval_is_never_under_the_refresh_floor) {
    using nxrt::extras::lowlat_min_interval_us;
    const double floor120 = 1000.0 / 120.0;
    std::printf("    116/120 Hz: %u us; vsync cap: %u us; 144 on 120 Hz: %u us\n", lowlat_min_interval_us(116.0, floor120), lowlat_min_interval_us(120.0 * 0.9995, floor120),
                lowlat_min_interval_us(144.0, floor120));
    CHECK_EQ(lowlat_min_interval_us(0.0, floor120), 0u);              // no cap: Reflex does not pace (paces_frames is false)
    CHECK_EQ(lowlat_min_interval_us(116.0, 0.0), 8620u);              // no floor: the cap's period, as before
    CHECK_EQ(lowlat_min_interval_us(116.0, floor120), 8620u);         // a cap under the refresh rate is above the floor already
    CHECK_EQ(lowlat_min_interval_us(120.0 * 0.9995, floor120), 8337u);
    CHECK_EQ(lowlat_min_interval_us(144.0, floor120), 8334u);         // a cap above the refresh rate: the floor, rounded up
    CHECK_EQ(lowlat_min_interval_us(144.0, 0.0), 6944u);
    CHECK_EQ(lowlat_min_interval_us(100.0, 10.0), 10000u);            // a whole number of microseconds is not rounded up
}
