// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xc2::formation {
struct Equipped {
    uint16_t slot{};
    std::array<uint16_t, 5> blades{};
    std::array<uint16_t, 5> bonded{}; // May differ from the currently equipped Driver.
    bool operator==(const Equipped&) const = default;
};

// Retail CHR_Bl.Flag & 8. Cross-check against 0x2831f0 on the game thread.
inline bool free_engage(unsigned id) {
    return id == 1105 || id == 1106 || id == 1107 || id == 1111;
}

inline bool special(unsigned id) {
    return id == 1002 || id == 1003 || (id >= 1011 && id <= 1013) || id == 1042 ||
           id == 1050 || id == 1073 || id == 1110 || id == 1113 || id == 1114 ||
           (id >= 1124 && id <= 1132) || (id > 1189 && id < 1197);
}

struct Engagement {
    uint16_t id{}, state{}, bond{}, owner{}, index{};
    uint8_t restore{}, blocked{}, weapon{};
    bool operator==(const Engagement&) const = default;
    bool canonical() const {
        return id >= 1001 && id <= 1422 && (id <= 1189 || id >= 1197) &&
               index == id - (id >= 1014 && id <= 1189 ? 994 : 1001);
    }
};

struct Roster {
    std::array<uint16_t, 10> members{};
    uint32_t leader_kind{}, leader_id{}, secondary_kind{}, secondary_id{};
    std::array<Equipped, 7> gear{}; // Indexed by permanent Driver ID, independent of position.
    std::array<uint16_t, 3> control{};
    uint16_t scenario{};
    uint8_t unlocked{1};
    std::array<bool, 7> restricted{};
    bool irregular{};
    uint8_t aegis_form{}, relaxation_flags{};
    std::array<uint16_t, 18> mercs{};
    std::vector<Engagement> records;
    const Engagement *record(unsigned id) const {
        for (const auto &e : records) if (e.id == id) return &e;
        return nullptr;
    }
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

enum class Change { Members, SwapBlades, LeadBlade, Engage, EngageLead, Remove };
enum class Block { None, Invalid, LockedSlot, Special, Story, Last, Bond, Unavailable, SourceLead, SourceLast, Awakening };

struct Plan {
    uint64_t epoch{};
    Roster before{};
    unsigned from{}, to{};
    Change change{};
    unsigned driver{};
    uint16_t incoming{};
    bool native_relaxed{}; // 0x308480 may consult an additional context.
    bool binding() const { return change == Change::Engage || change == Change::EngageLead; }
    bool replacing() const { return binding() || change == Change::Remove; }

    const Engagement *input() const { return binding() ? before.record(incoming) : nullptr; }
    unsigned source() const {
        const auto *e = input();
        return e ? e->owner : 0;
    }
    unsigned source_slot() const {
        const auto id = source();
        if (!id || id >= before.gear.size()) return 3;
        const auto &slots = before.gear[id].blades;
        return unsigned(std::find(slots.begin(), slots.begin()+3, incoming)-slots.begin());
    }
    bool borrowing() const {
        const auto *e = input();
        return e && driver == 1 && e->bond != 1 && !free_engage(incoming);
    }
    bool returning(unsigned slot) const {
        if (driver != 1 || slot >= 3) return false;
        const auto *e = before.record(before.gear[1].blades[slot]);
        return e && e->owner == 1 && e->restore == 1 && !free_engage(e->id) &&
               (e->bond == 2 || e->bond == 3 || e->bond == 6);
    }
    Equipped source_target() const {
        const auto slot = source_slot();
        if (slot >= 3) return {};
        auto g = before.gear[source()];
        g.blades[slot] = g.bonded[slot] = 0;
        return g;
    }
    // Same physical slot and form invariants for both sides of a transfer.
    Block check_gear(unsigned who, unsigned &count) const {
        using B = Block;
        if (who >= before.gear.size()) return B::Invalid;
        if (before.restricted[who]) return B::Unavailable;
        const auto &g = before.gear[who];
        if (g.slot >= 3) return B::Special;
        if (who == 1) {
            const bool pyra = std::find(g.blades.begin(), g.blades.begin()+3, 1001) != g.blades.begin()+3;
            if ((!pyra && (g.blades[3] || g.blades[4])) ||
                (g.blades[3] && g.blades[3] != 1002) || (g.blades[4] && g.blades[4] != 1003))
                return B::Special;
        }
        count = 0;
        for (unsigned i = 0; i < 3; ++i) {
            auto id = g.blades[i];
            if (!id) continue;
            if (i >= before.unlocked || (special(id) && id != 1011 && id != 1050) ||
                (who != 1 && id == 1001) ||
                ((who == 4) != (id >= 1005 && id <= 1007))) return B::Special;
            ++count;
        }
        return B::None;
    }
    Block check_input() const {
        const auto *e = input();
        if (!e || !e->canonical() || e->state != 1 || e->blocked ||
            std::find(before.mercs.begin(), before.mercs.end(), incoming) != before.mercs.end())
            return Block::Unavailable;
        if (special(incoming) || incoming == 1001 || (incoming >= 1005 && incoming <= 1007))
            return Block::Special;
        const auto member = [&](unsigned id) {
            return (id == 1 || id == 2 || id == 3 || id == 6) &&
                   std::find(before.members.begin(),before.members.end(),id) != before.members.end();
        };
        const auto src = e->owner;
        if (src && (!member(src) || src == driver)) return Block::Unavailable;
        if (!free_engage(incoming)) {
            if (borrowing()) {
                if (!member(e->bond) || (src && src != e->bond)) return Block::Bond;
                if (before.scenario < 7060 || before.scenario > 10048) return Block::Awakening;
            } else if (e->bond != driver || (src && (src != 1 || e->restore != 1))) return Block::Bond;
        }
        if (e->restore && (src != 1 || free_engage(incoming) || e->restore != 1)) return Block::Unavailable;
        for (unsigned i = 1; i < before.gear.size(); ++i)
            if (i != src && std::find(before.gear[i].blades.begin(), before.gear[i].blades.end(), incoming) !=
                            before.gear[i].blades.end()) return Block::Unavailable;
        if (!src) return Block::None;
        const auto &g = before.gear[src];
        const auto slot = source_slot();
        if (slot >= 3 || g.bonded[slot] != e->bond) return Block::Unavailable;
        unsigned count = 0;
        if (const auto block = check_gear(src,count); block != Block::None) return block;
        if (src == 1 && before.aegis_form) return Block::Special;
        if (count <= 1) return Block::SourceLast;
        if (g.slot == slot) return Block::SourceLead;
        return Block::None;
    }

    // Retail 0x427950: code 3 blocks removal, but permits certain direct replacements.
    bool permits_last(bool relaxed, bool awakened) const {
        const auto *e = before.record(incoming);
        return binding() && e && driver < before.gear.size() && to < 3 &&
               (free_engage(incoming) || (driver == 1 && awakened && relaxed) ||
                before.gear[driver].bonded[to] == e->bond);
    }

    bool locked() const {
        if (change != Change::Members) return false;
        return (!from || !to) && before.scenario >= 1001 && before.scenario <= 1031;
    }
    Block check() const {
        using B = Block;
        const auto &ids = before.members;
        if (!epoch || !before.editable() || locked()) return B::Invalid;
        if (change == Change::Members)
            return from != to && from < ids.size() && to < ids.size() && ids[from] && ids[to] &&
                   (from < 3 || to < 3) ? B::None : B::Invalid;
        if (!driver || driver >= before.gear.size() || to >= 3 ||
            std::find(ids.begin(), ids.end(), driver) == ids.end()) return B::Invalid;
        if (to >= before.unlocked) return B::LockedSlot;
        unsigned count = 0;
        if (const auto block = check_gear(driver,count); block != B::None) return block;
        const auto &g = before.gear[driver];
        const auto out = g.blades[to];
        if (!replacing()) {
            if (from >= 3 || from == to || !g.blades[from] || !out ||
                (change != Change::SwapBlades && change != Change::LeadBlade) ||
                (change == Change::LeadBlade && from != g.slot)) return B::Invalid;
            if (special(g.blades[from]) || special(out) ||
                ((g.blades[from] == 1001 || out == 1001) && (driver != 1 || before.aegis_form)))
                return B::Special;
            return B::None;
        }
        if (driver == 1 && before.aegis_form) return B::Special;
        if (driver == 4 || special(out) || out == 1001) return B::Special;
        if (binding()) {
            if (const auto block = check_input(); block != B::None) return block;
        } else if (!out || incoming) return B::Invalid;
        if (!out) return B::None;
        const auto *e = before.record(out);
        if (!e || !e->canonical() || e->state != 1 || e->owner != driver ||
            e->bond != g.bonded[to] || e->blocked || (e->restore && driver != 1)) return B::Unavailable;
        if (!free_engage(out) && e->bond != driver && !returning(to)) return B::Bond;
        const bool relaxed = native_relaxed || before.relaxation_flags;
        if (!relaxed && out <= 1013 && out != 1008 && e->bond == driver) return B::Story;
        if (count == 1 && !permits_last(relaxed,
                before.scenario >= 7060 && before.scenario <= 10048)) return B::Last;
        if (change == Change::Remove && to == g.slot && special(g.blades[next_slot(g)])) return B::Special;
        return B::None;
    }
    bool valid() const { return check() == Block::None; }
    static uint16_t next_slot(const Equipped &g) {
        for (unsigned n = 1; n < 3; ++n)
            if (g.blades[(g.slot+n)%3]) return uint16_t((g.slot+n)%3);
        return g.slot;
    }
    auto target() const {
        auto ids = before.members;
        if (change == Change::Members && valid()) std::swap(ids[from], ids[to]);
        return ids;
    }
    Equipped blade_target() const {
        if (change == Change::Members || !valid()) return {};
        auto g = before.gear[driver];
        if (replacing()) {
            if (change == Change::Remove && to == g.slot) g.slot = next_slot(g);
            g.blades[to] = incoming;
            g.bonded[to] = borrowing() ? input()->bond : incoming ? uint16_t(driver) : 0;
            if (change == Change::EngageLead) g.slot = uint16_t(to);
            return g;
        }
        if (change == Change::SwapBlades) {
            std::swap(g.blades[from], g.blades[to]);
            std::swap(g.bonded[from], g.bonded[to]);
            for (auto i : {from,to})
                if (free_engage(g.blades[i])) g.bonded[i] = uint16_t(driver);
        }
        if (g.slot == from) g.slot = uint16_t(to);
        else if (g.slot == to) g.slot = uint16_t(from);
        return g;
    }
    bool matches(const Roster &after, bool before_loan_marker = false) const {
        if (change != Change::Members) {
            if (!valid()) return false;
            auto expected = before;
            expected.gear[driver] = blade_target();
            if (source()) expected.gear[source()] = source_target();
            auto &g = expected.gear[driver];
            // 0x31a600 detaches changed slots before re-equipping them. Free
            // Blades acquire the new bond even on a physical swap (not a lead edit).
            for (auto &e : expected.records) {
                if (replacing() && e.id == before.gear[driver].blades[to]) {
                    e.owner = e.restore = 0;
                    if (free_engage(e.id)) e.bond = 0;
                }
                if (binding() && e.id == incoming) {
                    e.owner = uint16_t(driver);
                    if (free_engage(incoming)) e.bond = uint16_t(driver);
                    e.restore = uint8_t(borrowing() && !before_loan_marker);
                }
                if (change == Change::SwapBlades && free_engage(e.id))
                    for (auto i : {from,to})
                        if (g.blades[i] == e.id) e.bond = uint16_t(driver);
            }
            return after == expected;
        }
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
    if (p.change != Change::Members) {
        // Retail 0x64c488: mark one changed entry and resolve its lead to a physical slot.
        const auto &ids = p.before.members;
        auto write_gear = [&](unsigned driver, const Equipped &g) {
            auto *entry = req + stride*(std::find(ids.begin(), ids.end(), driver)-ids.begin());
            const uint32_t slot = g.slot;
            std::memcpy(entry+4, &slot, 4);
            std::memcpy(entry+8, g.blades.data(), 6);
            entry[0x12] = 1;
        };
        // 0x31a600 releases changed slots across the entire party before attaching any.
        if (p.source()) write_gear(p.source(), p.source_target());
        write_gear(p.driver, p.blade_target());
        return true;
    }
    auto *first = req + p.from*stride;
    std::swap_ranges(first, first+stride, req + p.to*stride);
    // Retail menu 0x63d660 sets only the primary pair. Clear the secondary override.
    const uint32_t leaders[] = {3, p.target()[0], 0, 0};
    std::memcpy(req+0x104, leaders, sizeof leaders);
    req[0x114] = 0;
    return true;
}

enum class Result { Idle, Review, Pending, Refused, NoBackup, Applied, Mismatch, Busy, Locked, NoPosition, MenuOpen, PositionUnverified };
} // namespace xc2::formation
