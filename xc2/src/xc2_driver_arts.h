// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace xc2::arts {
using Slots = std::array<uint32_t, 3>;
constexpr uint32_t MaxWP = 9999999;
constexpr size_t Extra = 0x11768c, ExtraStride = 0x324, Extent = Extra + 16 * ExtraStride;
constexpr size_t IraDriverStride = 0x0dac, IraExtra = 0xdac4, IraExtent = 0x10d80;
constexpr bool is_ira_driver(uint32_t driver) { return driver >= 17 && driver <= 25; }
constexpr bool weapon(uint32_t wt) { return (wt >= 1 && wt <= 26) || (wt >= 33 && wt <= 37); }
constexpr bool ira_weapon(uint32_t wt) { return wt >= 1 && wt <= 37; }
// Retail 0x296480 and 0x290db0 have independent extension thresholds. Never
// continue the base table through the NG+ accessory or other driver fields.
constexpr size_t table(uint32_t driver, uint32_t wt) {
    if (!driver || driver > 16 || !weapon(wt)) return 0;
    return wt <= 26 ? 0x40 + (driver - 1)*0x5a0 + 0xc0 + (wt - 1)*20
                    : Extra + (driver - 1)*ExtraStride + (wt - 28)*20;
}
constexpr size_t level(uint32_t driver, uint32_t art) {
    if (!driver || driver > 16 || !art || art > 770) return 0;
    return art < 640 ? 0x40 + (driver - 1)*0x5a0 + 0x2dc + art
                     : Extra + (driver - 1)*ExtraStride + 480 + (art - 640);
}
// Retail 0x296480 (slot_type=0) & 0x290db0 offsets inside ira_save_data (GfData + 0x126e28).
constexpr size_t ira_table(uint32_t driver, uint32_t wt) {
    if (!is_ira_driver(driver) || !ira_weapon(wt)) return 0;
    return wt < 28 ? (driver - 17) * IraDriverStride + 192 + wt * 20
                   : IraExtra + (driver - 17) * ExtraStride + (wt - 28) * 20;
}
constexpr size_t ira_level(uint32_t driver, uint32_t art) {
    if (!is_ira_driver(driver) || !art || art > 770) return 0;
    return art < 640 ? (driver - 17) * IraDriverStride + 752 + art
                     : IraExtra + (driver - 17) * ExtraStride + 480 + (art - 640);
}
inline Slots assign(Slots slots, unsigned target, unsigned id) {
    if (target >= slots.size() || !id) return slots;
    auto pos = std::find(slots.begin(), slots.end(), id);
    if (pos != slots.end()) std::swap(*pos, slots[target]);
    else slots[target] = id;
    return slots;
}
struct Plan {
    uint64_t epoch{};
    uint32_t owner{}, weapon_type{}, art{}, rank{}, wp{}, cost{};
    Slots before{};
    unsigned target{}; // 0..2 assigns/swaps, 3 advances exactly one rank
    bool operator==(const Plan &) const = default;
    bool upgrade() const { return target == 3; }
    Slots after() const { return assign(before, target, art); }
    bool valid() const {
        const bool ira = is_ira_driver(owner);
        const size_t t_off = ira ? ira_table(owner, weapon_type) : table(owner, weapon_type);
        const size_t l_off = ira ? ira_level(owner, art) : level(owner, art);
        if (!epoch || !t_off || !l_off || !rank || rank > 5 || target > 3)
            return false;
        for (auto id : before) {
            const size_t lo = ira ? ira_level(owner, id) : level(owner, id);
            if (!lo || std::count(before.begin(), before.end(), id) != 1) return false;
        }
        if (!upgrade()) return !cost && before[target] != art;
        // The retail debit clamps the result, including on externally modified saves.
        return rank < 5 && cost && wp >= cost && wp <= MaxWP;
    }
};
} // namespace xc2::arts
