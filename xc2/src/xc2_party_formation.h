// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace xc2::formation {
struct Equipped {
    uint16_t slot{};
    std::array<uint16_t, 5> blades{};
    std::array<uint16_t, 5> bonded{}; // May differ from the currently equipped Driver.
    bool operator==(const Equipped&) const = default;
};

struct Roster {
    std::array<uint16_t, 10> members{};
    uint32_t leader_kind{}, leader_id{}, secondary_kind{}, secondary_id{};
    std::array<Equipped, 7> gear{}; // Indexed by permanent Driver ID, independent of position.
    std::array<uint16_t, 3> control{};
    uint16_t scenario{};
    bool irregular{};
    bool operator==(const Roster&) const = default;

    bool editable() const {
        if (irregular || !scenario || leader_kind != 3 || !members[0] ||
            (leader_id && leader_id != members[0]) || (secondary_kind && secondary_kind != 3) ||
            secondary_id || control[0] != 1) return false;
        unsigned seen = 0;
        std::array<bool, 422> equipped{};
        for (unsigned i = 0; i < members.size(); ++i) {
            const auto id = members[i];
            if (!id) continue;
            if ((i && i != 3 && !members[i-1]) || id > 6 || id == 5 || (seen & (1u << id))) return false;
            seen |= 1u << id;
            const auto &g = gear[id];
            if (g.slot >= (id == 1 ? 5 : 3) || !g.blades[g.slot]) return false;
            for (auto blade : g.blades) {
                if (!blade) continue;
                if (blade < 1001 || blade > 1422 || equipped[blade-1001]) return false;
                equipped[blade-1001] = true;
            }
        }
        return true;
    }
};

struct Plan {
    uint64_t epoch{};
    Roster before{};
    unsigned from{}, to{};
    bool locked() const {
        return (!from || !to) && before.scenario >= 1001 && before.scenario <= 1031;
    }
    bool valid() const {
        const auto &ids = before.members;
        return epoch && before.editable() && !locked() && from != to &&
               from < ids.size() && to < ids.size() && ids[from] && ids[to] && (from < 3 || to < 3);
    }
    auto target() const {
        auto ids = before.members;
        if (valid()) std::swap(ids[from], ids[to]);
        return ids;
    }
    bool matches(const Roster &after) const {
        const auto ids = target();
        return valid() && after.editable() && after.members == ids && after.leader_id == ids[0] &&
               after.gear == before.gear && after.scenario == before.scenario;
    }
};

// Reorder whole native records in a private scratch request. Never patch live party memory.
inline bool prepare(uint8_t *req, const Plan &p) {
    if (!req || !p.valid()) return false;
    constexpr unsigned stride = 20;
    for (unsigned i = 0; i < p.before.members.size(); ++i) {
        const auto *entry = req + i*stride;
        uint32_t id, slot;
        std::memcpy(&id, entry, 4);
        if (id != p.before.members[i]) return false;
        if (!id) continue;
        std::memcpy(&slot, entry+4, 4);
        const auto &g = p.before.gear[id];
        if (slot != g.slot || std::memcmp(entry+8, g.blades.data(), id == 1 ? 10 : 6)) return false;
    }
    auto *first = req + p.from*stride;
    std::swap_ranges(first, first+stride, req + p.to*stride);
    // Retail menu 0x63d660 sets only the primary pair. Clear the secondary override.
    const uint32_t leaders[] = {3, p.target()[0], 0, 0};
    std::memcpy(req+0x104, leaders, sizeof leaders);
    req[0x114] = 0;
    return true;
}

enum class Result { Idle, Review, Pending, Refused, NoBackup, Applied, Mismatch, Busy, Locked, NoPosition };
} // namespace xc2::formation
