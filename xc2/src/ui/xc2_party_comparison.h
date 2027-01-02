// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_party_synergy.h"
#include "xc2_field_skills.h"

namespace xc2::guide::comparison {
inline bool supported(const formation::Plan &p) {
    return !p.identity() && p.change != formation::Change::Recall && p.change != formation::Change::Overdrive;
}

// An analysis input only. Never use the projection as an inventory or native task request.
inline bool project(const codex::LiveProgressSnapshot &live, const formation::Plan &p,
                    codex::LiveProgressSnapshot &out) {
    if (&out == &live || !live.valid || !live.in_game || !supported(p) ||
        p.before != live.roster || !p.valid()) return false;
    if (live.is_torna && p.change != formation::Change::Members) return false;
    out = live;
    auto &party = out.roster;
    using formation::Change;
    if (p.change == Change::Members) {
        party = p.projected();
        if (live.is_torna) {
            out.active_party_drivers.clear();
            out.active_party_blades.clear();
            for (size_t s = 0; s < 3u; ++s) {
                const uint16_t did = party.members[s];
                auto &team = out.torna_teams[s];
                team = {};
                if (!did) continue;
                team.driver = did;
                team.vanguard = party.torna_vanguards[s];
                out.active_party_drivers.push_back(did);
                if (auto dit = out.driver_status.find(did); dit != out.driver_status.end()) {
                    team.blades = {dit->second.blades[0], dit->second.blades[1]};
                    for (uint16_t bid : team.blades) {
                        if (bid) out.active_party_blades.push_back(bid);
                    }
                }
            }
        }
        return true;
    }
    if (p.change == Change::Aegis) party.aegis_form ^= 1;
    if (p.change == Change::Linked) party.linked_form ^= 1;
    auto apply = [&](unsigned driver, const formation::Equipped &gear) {
        auto d = out.driver_status.find(uint16_t(driver));
        if (d == out.driver_status.end() || gear.slot >= gear.blades.size()) return false;
        auto &ds = d->second;
        for (auto id : ds.blades) {
            if (!id || std::find(gear.blades.begin(), gear.blades.begin()+3, id) != gear.blades.begin()+3) continue;
            auto it = out.blade_status.find(id);
            if (it == out.blade_status.end()) return false;
            it->second.owner_driver = 0;
            if (formation::free_engage(id)) it->second.bonded_driver = 0;
        }
        party.gear[driver] = gear;
        ds.lead_blade = gear.blades[gear.slot];
        std::copy_n(gear.blades.begin(), 3, ds.blades.begin());
        for (auto id : ds.blades) {
            if (!id) continue;
            auto it = out.blade_status.find(id);
            if (it == out.blade_status.end()) return false;
            it->second.owner_driver = uint16_t(driver);
            if (formation::free_engage(id)) it->second.bonded_driver = uint16_t(driver);
        }
        return true;
    };
    if (p.source() && !apply(p.source(), p.source_target())) return false;
    return apply(p.driver, p.blade_target());
}
} // namespace xc2::guide::comparison
