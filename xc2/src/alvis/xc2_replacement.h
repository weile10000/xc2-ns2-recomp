// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace xc2::inventory {
// Immutable preview. The game thread verifies every field again before consuming one item.
struct Replacement {
    uint64_t epoch{};
    uint32_t owner{}, slot{}, item{}, count{}, before{}, after{}, weapon_type{};
    bool operator==(const Replacement &) const = default;
};
} // namespace xc2::inventory
