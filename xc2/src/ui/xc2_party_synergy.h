// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_blade_roster.h"

namespace xc2::guide::synergy {
struct Source {
    uint16_t driver, blade;
    uint32_t art;
};
struct Loadout {
    uint16_t driver, blade;
    uint8_t weapon, element, role;
};
struct Report {
    std::vector<Loadout> slots;
    std::array<unsigned, 4> roles{};
    std::array<bool, 9> elements{};
    std::array<std::vector<Source>, 4> equipped, alternatives, reserves;
    unsigned chain_depth{};
    std::vector<std::array<uint8_t, 3>> routes;
    std::array<unsigned, 9> extra_routes{};
    bool incomplete{}, unknown_arts{};
};

inline Report analyze(const world::Index &db, const codex::LiveProgressSnapshot &live) {
    Report r;
    if (!live.valid || !live.in_game) return r;
    if (live.is_torna) {
        auto scan_fighter_arts = [&](uint16_t fighter_did, uint16_t team_driver, uint16_t blade_id) {
            const auto dit = live.driver_status.find(fighter_did);
            if (dit == live.driver_status.end()) { r.incomplete = true; return; }
            const auto &ds = dit->second;
            for (const auto &[wt, ids] : ds.arts) {
                const auto pool = db.arts_by_weapon.find({fighter_did, wt});
                if (pool == db.arts_by_weapon.end()) { r.unknown_arts = true; continue; }
                for (auto aid : pool->second) {
                    const auto detail = db.art_details.find(aid);
                    if (detail == db.art_details.end()) continue;
                    const bool used = std::find(ids.begin(), ids.end(), aid) != ids.end();
                    if (!used && (aid >= ds.art_levels.size() || !ds.art_levels[aid])) continue;
                    auto &out = used ? r.equipped : r.alternatives;
                    for (unsigned k = 0; k < 4; ++k) {
                        if (detail->second.combo_mask & (1u << k))
                            out[k].push_back({team_driver, blade_id, aid});
                    }
                }
            }
        };
        for (size_t pos = 0; pos < 3u; ++pos) {
            const uint16_t drv = live.roster.members[pos];
            if (drv < 17u || drv > 19u) continue;
            scan_fighter_arts(drv, drv, 0u);
            const auto dit = live.driver_status.find(drv);
            if (dit == live.driver_status.end()) { r.incomplete = true; continue; }
            for (uint16_t bid : dit->second.blades) {
                if (!bid) continue;
                const auto it = live.blade_status.find(bid);
                if (it == live.blade_status.end()) { r.incomplete = true; continue; }
                const auto &b = it->second;
                const auto element = b.element;
                const auto role = blades::role(db, bid, b);
                r.slots.push_back({drv, bid, b.weapon_type, element, role});
                if (element && element <= 8) r.elements[element] = true;
                else r.incomplete = true;
                if (role && role <= 3) ++r.roles[role];
                const uint16_t hero_did = codex::torna_blade_to_hero_id(bid);
                if (hero_did) scan_fighter_arts(hero_did, drv, bid);
            }
        }
        while (r.chain_depth < 4 && !r.equipped[r.chain_depth].empty()) ++r.chain_depth;
        for (const auto &path : db.blade_routes) {
            unsigned missing = 0;
            for (auto e : path) {
                if (!e || e > 8) { missing = 9; break; }
                if (r.elements[e]) continue;
                if (missing && missing != e) { missing = 9; break; }
                missing = e;
            }
            if (!missing) r.routes.push_back(path);
            else if (missing <= 8) ++r.extra_routes[missing];
        }
        return r;
    }
    for (size_t pos = 0; pos < 3; ++pos) {
        const auto did = live.roster.members[pos];
        if (!did) continue;
        const auto driver = live.driver_status.find(did);
        if (driver == live.driver_status.end()) { r.incomplete = true; continue; }
        const auto &ds = driver->second;
        std::array<bool, 256> seen{};
        auto include = [&](uint16_t id, bool alternate) {
            if (!id) return;
            const auto it = live.blade_status.find(id);
            if (it == live.blade_status.end() || it->second.duplicate || it->second.owner_driver != did ||
                it->second.state != 1 || it->second.mercenary || it->second.restricted) {
                r.incomplete = true;
                return;
            }
            const auto &b = it->second;
            const auto element = blades::poppi(id) ? blades::value(db.hana_elements, b.hana_element) : b.element;
            const auto role = blades::role(db, id, b);
            const auto wt = b.weapon_type;
            r.slots.push_back({did, id, wt, element, role});
            if (element && element <= 8) r.elements[element] = true;
            else r.incomplete = true;
            if (!alternate) {
                if (role && role <= 3) ++r.roles[role];
                else r.incomplete = true;
            }
            if (seen[wt]) return;
            seen[wt] = true;
            const auto equipped = ds.arts.find(wt);
            const auto pool = db.arts_by_weapon.find({did, wt});
            if (equipped == ds.arts.end() || pool == db.arts_by_weapon.end()) {
                r.unknown_arts = true;
                return;
            }
            const auto &ids = equipped->second;
            for (auto aid : ids)
                if (!aid || std::find(pool->second.begin(), pool->second.end(), aid) == pool->second.end())
                    r.unknown_arts = true;
            for (auto aid : pool->second) {
                const auto detail = db.art_details.find(aid);
                if (detail == db.art_details.end()) { r.unknown_arts = true; continue; }
                const bool used = std::find(ids.begin(), ids.end(), aid) != ids.end();
                if (!used && (aid >= ds.art_levels.size() || !ds.art_levels[aid])) continue;
                auto &out = used ? r.equipped : r.alternatives;
                for (unsigned k = 0; k < 4; ++k)
                    if (detail->second.combo_mask & (1u << k)) out[k].push_back({did, id, aid});
            }
        };
        for (auto id : ds.blades) include(id, false);
        // Mythra shares the normal Aegis slot. Exclude the temporary third form.
        if (did == 1 && live.roster.pyra_slot() < 3 && live.roster.gear[1].blades[3] == 1002)
            include(1002, true);
    }
    while (r.chain_depth < 4 && !r.equipped[r.chain_depth].empty()) ++r.chain_depth;
    // Show at most one idle candidate per Driver and missing stage. Keep the
    // current weapon preset and never assume a transfer or a valid swap.
    if (r.chain_depth < 4 && !r.slots.empty()) {
        for (size_t pos = 0; pos < 3; ++pos) {
            const auto did = live.roster.members[pos];
            auto driver = live.driver_status.find(did);
            if (!did || driver == live.driver_status.end()) continue;
            std::array<bool, 4> suggested{};
            for (const auto &row : blades::collect(db, live, did)) {
                if (row.state != blades::State::Candidate || row.equipped) continue;
                const auto preset = driver->second.arts.find(row.weapon);
                const auto pool = db.arts_by_weapon.find({did, row.weapon});
                if (preset == driver->second.arts.end() || pool == db.arts_by_weapon.end()) continue;
                for (auto aid : preset->second) {
                    const auto art = db.art_details.find(aid);
                    if (!aid || art == db.art_details.end() ||
                        std::find(pool->second.begin(), pool->second.end(), aid) == pool->second.end()) continue;
                    for (unsigned k = 0; k < 4; ++k) {
                        if (!r.equipped[k].empty() || suggested[k] || !(art->second.combo_mask & (1u << k))) continue;
                        r.reserves[k].push_back({did, row.id, aid});
                        suggested[k] = true;
                    }
                }
            }
        }
    }
    for (const auto &path : db.blade_routes) {
        unsigned missing = 0;
        for (auto e : path) {
            if (!e || e > 8) { missing = 9; break; }
            if (r.elements[e]) continue;
            if (missing && missing != e) { missing = 9; break; }
            missing = e;
        }
        if (!missing) r.routes.push_back(path);
        else if (missing <= 8) ++r.extra_routes[missing];
    }
    return r;
}
} // namespace xc2::guide::synergy
