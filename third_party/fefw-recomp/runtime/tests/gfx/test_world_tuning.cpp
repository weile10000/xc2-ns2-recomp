// SPDX-License-Identifier: GPL-3.0-or-later
// The World settings ([pbr] grass_distance / shadow_distance / shadow_quality, nxrt/extras.h): non-finite values fall back to the
// defaults per field, valid ones are clamped to the shared ranges, and set_world_tuning applies the same rule.
#include "test_framework.h"

#include "nxrt/extras.h"

#include <limits>

NXTEST_GROUP(world_tuning)

using namespace nxrt::extras;

namespace {

constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
const WorldTuning kDefaults{};

}  // namespace

NXTEST(non_finite_values_fall_back_to_defaults) {
    for (float bad : {kNan, kInf, -kInf}) {
        CHECK_EQ(clamp_grass_scale(bad), kDefaults.grass);
        CHECK_EQ(clamp_shadow_dist(bad), kDefaults.shadow);
        CHECK_EQ(clamp_shadow_res(bad), kDefaults.shadow_res);
    }
}

NXTEST(endpoints_are_kept_and_out_of_range_is_clamped) {
    CHECK_EQ(clamp_grass_scale(kGrassScaleMin), kGrassScaleMin);
    CHECK_EQ(clamp_grass_scale(kGrassScaleMax), kGrassScaleMax);
    CHECK_EQ(clamp_shadow_dist(kShadowDistMin), kShadowDistMin);
    CHECK_EQ(clamp_shadow_dist(kShadowDistMax), kShadowDistMax);
    CHECK_EQ(clamp_shadow_res(kShadowResMin), kShadowResMin);
    CHECK_EQ(clamp_shadow_res(kShadowResMax), kShadowResMax);
    CHECK_EQ(clamp_grass_scale(9.0f), kGrassScaleMax);
    CHECK_EQ(clamp_shadow_dist(0.1f), kShadowDistMin);
    CHECK_EQ(clamp_shadow_res(0.0f), kShadowResMin);
}

// The live values take the same path; the save itself may fail here (no ini in use), which does not matter for this check.
NXTEST(set_world_tuning_replaces_non_finite_fields_only) {
    set_world_tuning(WorldTuning{kNan, kInf, -kInf});
    WorldTuning t = world_tuning();
    CHECK_EQ(t.grass, kDefaults.grass);
    CHECK_EQ(t.shadow, kDefaults.shadow);
    CHECK_EQ(t.shadow_res, kDefaults.shadow_res);

    set_world_tuning(WorldTuning{kGrassScaleMax, kNan, kShadowResMin});
    t = world_tuning();
    CHECK_EQ(t.grass, kGrassScaleMax);
    CHECK_EQ(t.shadow, kDefaults.shadow);
    CHECK_EQ(t.shadow_res, kShadowResMin);
    CHECK_EQ(world_override_live().shadow_dist_scale, kDefaults.shadow);

    set_world_tuning(kDefaults);
}
