// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_codex_progress.h"

namespace xc2::guide::blades {
using codex::LiveProgressSnapshot;
using codex::BladeLiveStatus;

// A preliminary roster screen, not authorization to submit a native engagement.
// 0x3454a0 checks ownership. 0x427950 also checks both ends of a specific swap.
enum class State { Equipped, Linked, Candidate, Cross, Transfer, Reclaim, Busy, Merc, Away, Poppi, Bond,
                   RexStory, Nia, Special, Unbound, Unknown };
struct Row {
    uint16_t id{}, bonded{}, equipped{};
    uint8_t weapon{}, element{}, role{};
    State state{};
    bool candidate() const {
        return state == State::Candidate || state == State::Cross ||
               state == State::Transfer || state == State::Reclaim;
    }
};

inline uint8_t value(const std::unordered_map<uint32_t, uint8_t> &table, uint32_t id) {
    const auto it = table.find(id);
    return it == table.end() ? 0 : it->second;
}

inline bool placeholder(uint16_t id) {
    return id == 1012 || id == 1013 || id == 1073 || id == 1110;
}

inline bool poppi(uint16_t id) { return id >= 1005 && id <= 1007; }

inline uint8_t role(const world::Index &idx, uint16_t id, const BladeLiveStatus &b) {
    return poppi(id) ? value(idx.hana_roles, b.hana_role)
                     : value(idx.weapon_roles, b.weapon_type ? b.weapon_type : 1);
}

inline const world::Text *driver_class(const world::Index &idx, const LiveProgressSnapshot &live,
                                       const codex::DriverLiveStatus &driver) {
    // 0x2936c0 counts only the three normal slots. Never silently drop a missing record.
    std::array<uint8_t, 3> key{};
    for (size_t i = 0; i < key.size(); ++i) {
        const auto id = driver.blades[i];
        if (!id) continue;
        const auto it = live.blade_status.find(id);
        if (it == live.blade_status.end() || it->second.duplicate) return nullptr;
        key[i] = role(idx, id, it->second);
        if (!key[i] || key[i] > 3) return nullptr;
    }
    std::sort(key.begin(), key.end());
    const auto it = idx.driver_classes.find(key);
    return it == idx.driver_classes.end() ? nullptr : &it->second;
}

inline State classify(const LiveProgressSnapshot &live, uint16_t driver, uint16_t id,
                      const BladeLiveStatus &b) {
    const auto it = live.driver_status.find(driver);
    if (b.duplicate || it == live.driver_status.end()) return State::Unknown;
    if (live.is_torna) {
        if (id >= 1127u && id <= 1132u) {
            return b.owner_driver == driver ? State::Equipped : State::Special;
        }
        return State::Special;
    }
    const auto &slots = it->second.blades;
    if (std::find(slots.begin(), slots.end(), id) != slots.end())
        return b.owner_driver == driver ? State::Equipped : State::Unknown;
    if (id == 1002 || id == 1003) return State::Linked;
    if (placeholder(id) ||
        (id >= 1124 && id <= 1132) || ((id == 1113 || id == 1114) && !live.roster.linked_active(id))) return State::Special;
    if (b.mercenary || b.state == 2) return State::Merc;
    if (b.state != 1 || b.restricted) return State::Away;
    if (id == 1011 && (driver != 1 || b.bonded_driver != 1)) return State::Nia;
    if (id == 1022) return State::Special;
    if (poppi(id) != (driver == 4)) return State::Poppi;
    if (b.owner_driver && (!live.driver_joined(b.owner_driver) || b.owner_driver == driver))
        return State::Unknown;
    if (id == 1008 && b.owner_driver == 5) return State::Special;
    if (id == 1042 || (id == 1001 && (driver != 1 || !live.roster.relaxation_flags)) ||
        (id > 1189 && id < 1197)) return State::Special;
    if (b.owner_driver) {
        const auto *e = live.roster.record(id);
        if (!e || e->owner != b.owner_driver || e->blocked) return State::Busy;
        if (formation::free_engage(id)) return State::Transfer;
        if (e->owner == 1 && e->restore == 1 && driver == e->bond) return State::Reclaim;
        if (driver != 1 || e->owner != e->bond) return State::Busy;
    }
    if (formation::free_engage(id) && (driver == 1 || driver == 2 || driver == 3 || driver == 6))
        return State::Candidate;
    if (!b.bonded_driver) return State::Unbound;
    if (b.bonded_driver != driver && !poppi(id)) {
        if (driver != 1 && driver != 11) return State::Bond;
        if (b.bonded_driver && (live.scenario_flag < 7060 || live.scenario_flag > 10048))
            return State::RexStory;
    }
    return b.bonded_driver && b.bonded_driver != driver ? State::Cross : State::Candidate;
}

struct Filter {
    uint8_t scope{}, role{}, element{}, weapon{};
    bool accepts(const Row &r) const {
        if ((role && role != r.role) || (element && element != r.element) ||
            (weapon && weapon != r.weapon)) return false;
        switch (scope) {
        case 1: return r.candidate();
        case 2: return r.equipped != 0;
        case 3: return !r.equipped;
        default: return true;
        }
    }
};

inline std::vector<Row> collect(const world::Index &idx, const LiveProgressSnapshot &live, uint16_t driver) {
    std::vector<Row> rows;
    if (!live.valid || !driver || !live.driver_status.contains(driver)) return rows;
    rows.reserve(live.blade_status.size());
    for (const auto &[id, b] : live.blade_status) {
        if (id < 1001 || id > 1422 || !b.state) continue;
        if (live.is_torna && (id < 1127u || id > 1132u)) continue;
        if (!live.is_torna && placeholder(id)) {
            bool slotted = false;
            for (auto did : live.roster.members) {
                auto it = live.driver_status.find(did);
                if (it == live.driver_status.end()) continue;
                const auto &slots = it->second.blades;
                if (std::find(slots.begin(), slots.end(), id) != slots.end()) { slotted = true; break; }
            }
            if (!slotted) continue;
        }
        rows.push_back({id, b.bonded_driver, b.owner_driver, b.weapon_type,
                        poppi(id) ? value(idx.hana_elements, b.hana_element) : b.element,
                        role(idx, id, b), classify(live, driver, id, b)});
    }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        return std::tie(a.state, a.id) < std::tie(b.state, b.id);
    });
    return rows;
}
} // namespace xc2::guide::blades
