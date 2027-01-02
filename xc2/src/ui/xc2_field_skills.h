// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_blade_roster.h"

namespace xc2::guide::field {
enum class Origin { Active, Reserve, Other, Away, Restricted, Absent, Unbound, Duplicate };
struct Source {
    uint16_t blade{}, driver{};
    unsigned level{}, individual{};
    Origin origin{};
};
struct Skill {
    unsigned total{}, best{}, next{}, next_single{};
    std::vector<Source> sources;
    std::vector<unsigned> thresholds, singles;
    bool gap() const { return next || next_single; }
};
struct Report {
    std::map<uint32_t, Skill> skills;
    std::array<unsigned, 3> blades{};
    unsigned passed{}, positive{};
    bool uncertain{};
    bool meets(const world::FieldCheck &check) const {
        for (auto need : check.needs) {
            if (!need.skill) continue;
            const auto it = skills.find(need.skill);
            if (it == skills.end() || it->second.total < need.level) return false;
        }
        return true;
    }
};

inline Report analyze(const world::Index &db, const codex::LiveProgressSnapshot &live) {
    Report r;
    if (!live.valid || !live.in_game) return r;
    const auto &roster = live.roster;
    std::unordered_set<uint16_t> seen;
    auto include = [&](uint16_t id, uint16_t driver, Origin origin) {
        if (!id || blades::placeholder(id) ||
            (!live.is_torna && (id >= 1124 && id <= 1132)) ||
            (live.is_torna && (id < 1127 || id > 1132)) ||
            id < 1001 || id > 1422 || !seen.insert(id).second) return;
        const auto it = live.blade_status.find(id);
        if (it == live.blade_status.end()) { r.uncertain = true; return; }
        const auto &b = it->second;
        if (b.duplicate) { origin = Origin::Duplicate; r.uncertain = true; }
        else if (b.restricted) origin = Origin::Restricted;
        else if (origin == Origin::Other) {
            // Supplemental list only. Directly slotted Blades use a different state check.
            driver = b.owner_driver ? b.owner_driver : b.bonded_driver;
            if (b.state == 2 || !b.state) origin = Origin::Away;
            else if (driver && !live.driver_joined(driver)) {
                const auto nia = live.blade_status.find(1011);
                if (driver != 2 || b.owner_driver || nia == live.blade_status.end() ||
                    nia->second.state != 2 || !nia->second.owner_driver) origin = Origin::Absent;
                if (driver == 2) r.uncertain = true;
            } else if (!driver && !formation::free_engage(id)) origin = Origin::Unbound;
        }
        const bool eligible = origin <= Origin::Other;
        if (eligible) ++r.blades[size_t(origin)];
        if (eligible && (b.mercenary || b.state == 2)) r.uncertain = true;
        auto contribute = [&](unsigned skill, unsigned level, unsigned single) {
            auto &s = r.skills[skill];
            s.sources.push_back({id, driver, level, single, origin});
            if (eligible) {
                s.total += level;
                s.best = std::max(s.best, single);
            }
        };
        bool special = id == 1050;
        for (size_t i = 0; i < b.field_skills.size(); ++i) {
            const auto [skill, level] = b.field_skills[i];
            if (!skill) continue;
            // Native scan stops at the first match on each Blade.
            if ((i && b.field_skills[0].id == skill) || (i == 2 && b.field_skills[1].id == skill)) continue;
            if (special && skill == 33) { contribute(skill, 5, level); special = false; }
            else contribute(skill, level, level);
        }
        if (special) contribute(33, 5, 0);
    };
    if (live.is_torna) {
        for (size_t pos = 0; pos < roster.members.size(); ++pos) {
            const uint16_t did = roster.members[pos];
            if (did < 17u || did > 19u) continue;
            const auto d = live.driver_status.find(did);
            if (d == live.driver_status.end()) { r.uncertain = true; continue; }
            const auto origin = pos < 3u ? Origin::Active : Origin::Reserve;
            for (uint16_t bid : d->second.blades) include(bid, did, origin);
        }
    } else {
        for (size_t pos = 0; pos < 8; ++pos) {
            const auto did = roster.members[pos];
            if (!did) continue;
            const auto d = live.driver_status.find(did);
            if (d == live.driver_status.end()) { r.uncertain = true; continue; }
            const auto origin = pos < 3 ? Origin::Active : Origin::Reserve;
            for (auto id : d->second.blades) {
                include(id, did, origin);
                if (id == 1113 || id == 1114) {
                    const auto peer = uint16_t(id == 1113 ? 1114 : 1113);
                    if (live.blade_status.contains(peer)) include(peer, did, origin);
                    r.uncertain = true;
                }
            }
            if (did == 1) for (int i : {3, 4}) include(roster.gear[1].blades[i], did, origin);
        }
    }
    for (const auto &[id, b] : live.blade_status) include(id, 0, Origin::Other);
    if (live.is_torna && r.skills.empty()) return r;
    for (const auto &check : db.field_checks) {
        if (live.is_torna) {
            bool any_relevant = false;
            for (auto need : check.needs)
                if (need.skill && r.skills.contains(need.skill)) any_relevant = true;
            if (!any_relevant) continue;
        }
        for (auto need : check.needs)
            if (need.skill) r.skills[need.skill].thresholds.push_back(need.level);
        if (r.meets(check)) ++r.passed;
    }
    for (auto need : db.field_individual) {
        if (live.is_torna && !r.skills.contains(need.skill)) continue;
        r.skills[need.skill].singles.push_back(need.level);
    }
    auto next = [](auto &levels, unsigned current) {
        std::sort(levels.begin(), levels.end());
        levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
        const auto it = std::upper_bound(levels.begin(), levels.end(), current);
        return it == levels.end() ? 0u : *it;
    };
    for (auto &[id, s] : r.skills) {
        if (s.total) ++r.positive;
        s.next = next(s.thresholds, s.total);
        s.next_single = next(s.singles, s.best);
        std::sort(s.sources.begin(), s.sources.end(), [](const auto &a, const auto &b) {
            return std::tie(a.origin, a.blade) < std::tie(b.origin, b.blade);
        });
    }
    return r;
}
inline std::string levels(const Report &report, unsigned id, bool en) {
    if (report.skills.empty()) return {};
    const auto it = report.skills.find(id);
    const auto total = it == report.skills.end() ? 0 : it->second.total;
    const auto best = it == report.skills.end() ? 0 : it->second.best;
    return std::string(en ? "  Sum " : "  累计 ") + std::to_string(total) +
        (en ? " / Best " : " / 单体最高 ") + std::to_string(best) + (report.uncertain ? " ?" : "");
}
} // namespace xc2::guide::field
