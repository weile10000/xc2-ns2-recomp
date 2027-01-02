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
    return id == 1002 || id == 1003 || (id >= 1011 && id <= 1013) || id == 1022 || id == 1042 ||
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
    std::array<uint16_t, 10> torna_vanguards{}; // Torna slot vanguard hero IDs (17..25) matching req+200+6*i.
    bool is_torna{};
    uint32_t leader_kind{}, leader_id{}, secondary_kind{}, secondary_id{};
    std::array<Equipped, 7> gear{}; // Indexed by permanent Driver ID, independent of position.
    std::array<uint16_t, 3> control{};
    uint16_t scenario{};
    uint8_t unlocked{1};
    std::array<bool, 7> restricted{};
    bool irregular{};
    uint8_t aegis_form{}, relaxation_flags{}, linked_form{255};
    uint16_t nia_driver_state{}, nia_driver_id{}, mirror_bond{};
    Engagement dormant_nia{};
    bool nia_inactive_gear{};
    bool nia_present() const { return std::find(members.begin(),members.end(),2) != members.end(); }
    unsigned pyra_slot() const {
        const auto &a = gear[1].blades;
        return unsigned(std::find(a.begin(),a.begin()+3,1001)-a.begin());
    }
    unsigned normal_lead(unsigned driver) const {
        const auto slot = gear[driver].slot;
        return driver == 1 && slot == 3 && aegis_form == 1 ? pyra_slot() : slot;
    }
    bool dispatched(unsigned id) const { return std::find(mercs.begin(),mercs.end(),id) != mercs.end(); }
    bool linked_active(unsigned id) const {
        const auto *a = record(id);
        const auto *b = record(id == 1113 ? 1114 : 1113);
        return linked_form <= 1 && id == 1113u+linked_form && a && b && a->canonical() && b->canonical() &&
               a->state == 1 && b->state == 1 && a->bond && a->bond == b->bond && !b->owner &&
               !a->blocked && !b->blocked && !dispatched(id) && !dispatched(b->id);
    }
    std::array<uint16_t, 18> mercs{};
    std::array<uint32_t,3> teams{}, missions{};
    uint32_t overdrives{};
    bool protocol_target(unsigned id, unsigned driver) const {
        if (id <= 1014 || id == 1197 || free_engage(id) || driver == 4) return false;
        if (driver == 1 && scenario >= 7060 && scenario <= 10048) return false;
        return !special(id) || id == 1050 || linked_active(id);
    }
    unsigned squad(unsigned id) const {
        return unsigned(std::find(mercs.begin(),mercs.end(),id)-mercs.begin()) / 6;
    }
    std::vector<Engagement> records;
    const Engagement *record(unsigned id) const {
        for (const auto &e : records) if (e.id == id) return &e;
        return nullptr;
    }
    bool operator==(const Roster&) const = default;

    // Compares all semantic party/gear/blade/merc/form/scenario state while tolerating
    // XC2's native active-slot control-mode refresh on slots 1..2 when active party size changes
    // (editable() still enforces control[0] == 1 for the player leader).
    bool same_state(const Roster& o) const {
        if (control[0] != o.control[0]) return false;
        auto a = *this;
        auto b = o;
        a.control[1] = a.control[2] = 0;
        b.control[1] = b.control[2] = 0;
        if (a.is_torna && b.is_torna && !a.secondary_id && !b.secondary_id) {
            a.secondary_kind = b.secondary_kind = 0;
        }
        return a == b;
    }

    bool editable() const {
        if (irregular || !scenario || leader_kind != 3 || !members[0] ||
            (secondary_kind && secondary_kind != 3) || secondary_id || control[0] != 1) return false;
        if (is_torna) {
            if (leader_id && leader_id != members[0] && leader_id != torna_vanguards[0]) return false;
            unsigned seen = 0;
            for (unsigned i = 0; i < members.size(); ++i) {
                const auto id = members[i];
                if (!id) continue;
                if ((i && i != 3 && !members[i-1]) || id < 17 || id > 19 ||
                    (seen & (1u << (id - 17))) || !torna_vanguards[i]) return false;
                seen |= 1u << (id - 17);
            }
            return true;
        }
        if (leader_id && leader_id != members[0]) return false;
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

enum class Change { Members, SwapBlades, LeadBlade, Engage, EngageLead, Remove, Aegis, Linked, NiaBlade, NiaDriver, Recall, Overdrive };
enum class Block { None, Invalid, LockedSlot, Special, Story, Last, Bond, Unavailable, SourceLead, SourceLast, Awakening, DualNia, Dromarch, Leader, NoProtocol, Equipped, MasterDriver };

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

    bool identity() const { return change == Change::NiaBlade || change == Change::NiaDriver; }
    bool form() const { return change == Change::Aegis || change == Change::Linked; }
    bool relaxed_now() const { return native_relaxed || before.relaxation_flags != 0; }
    bool nia_blade() const {
        return driver == 1 && !before.nia_present() && before.nia_driver_state == 0 &&
               before.nia_driver_id == 2 && before.scenario >= 7042;
    }
    // Ordinary Blade-slot operations on Rex (swap, lead, remove, engage) only require
    // 1011 to be an acquired, unblocked Rex-bonded Blade record; Task 53 identity switches
    // remain strictly gated by check_identity() (including Block::DualNia).
    bool nia_blade_slot() const {
        const auto *nia = before.record(1011);
        return driver == 1 && nia && nia->canonical() && nia->state == 1 && !nia->blocked && nia->bond == 1;
    }
    bool protected_id(unsigned id) const {
        if (id == 1011 && nia_blade_slot()) return false;
        if (id == 1050) {
            const auto *e = before.record(id);
            return !e || e->bond != before.mirror_bond || before.record(1022);
        }
        return special(id) && !before.linked_active(id);
    }
    Block check_identity() const {
        using B = Block;
        const auto *nia = before.record(1011);
        if (before.nia_present() && nia) return B::DualNia;
        if (std::find(before.members.begin(),before.members.end(),1) == before.members.end()) return B::Unavailable;
        if (before.scenario < 7042) return B::Story;
        if (before.nia_driver_id != 2 || before.dispatched(1011) || before.dispatched(1004)) return B::Unavailable;
        const auto *white = before.record(1004);
        if (!white || !white->canonical() || white->state != 1 || white->blocked || white->bond != 2)
            return B::Dromarch;
        if (change == Change::NiaBlade) {
            if (driver != 2 || !before.nia_present() || before.nia_driver_state != 1) return B::Invalid;
            if (before.members[0] == 2) return B::Leader;
            const auto &n = before.dormant_nia;
            if (n.id != 1011 || n.state || n.owner || n.bond != 1 || n.blocked || n.restore) return B::Unavailable;
            if (white->owner && white->owner != 2) return B::Dromarch;
            unsigned count = 0;
            if (auto b = check_gear(2,count); b != B::None) return b;
            for (auto id : before.gear[2].blades) {
                if (!id) continue;
                const auto *e = before.record(id);
                if (!e || e->owner != 2 || e->restore || (e->bond != 2 && !free_engage(id))) return B::Unavailable;
            }
        } else {
            if (before.nia_inactive_gear || !nia_blade() || !nia || !nia->canonical() || nia->state != 1 || nia->blocked ||
                nia->bond != 1 || nia->owner > 1) return B::Unavailable;
            if (white->owner) return B::Dromarch;
            if (nia->owner) {
                unsigned count = 0;
                if (auto b = check_gear(1,count); b != B::None) return b;
                if (count <= 1) return B::Last;
                if (before.gear[1].blades[before.gear[1].slot] == 1011) return B::SourceLead;
            }
        }
        return B::None;
    }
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
        if (before.normal_lead(who) >= 3) return B::Special;
        if (who == 1) {
            const bool pyra = std::find(g.blades.begin(), g.blades.begin()+3, 1001) != g.blades.begin()+3;
            if ((before.aegis_form && g.blades[g.slot] == 1001) || before.aegis_form > 1 || (g.slot == 3 && g.blades[3] != 1002) ||
                (!pyra && (g.blades[3] || g.blades[4])) ||
                (g.blades[3] && g.blades[3] != 1002) || (g.blades[4] && g.blades[4] != 1003))
                return B::Special;
        }
        count = 0;
        for (unsigned i = 0; i < 3; ++i) {
            auto id = g.blades[i];
            if (!id) continue;
            if (i >= before.unlocked || (special(id) && id != 1011 && id != 1050 && !before.linked_active(id)) ||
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
        if (protected_id(incoming) || (incoming >= 1005 && incoming <= 1007))
            return Block::Special;
        if (incoming == 1001) {
            if (driver != 1) return Block::Special;
            if (!relaxed_now()) return Block::Story;
            for (unsigned extra_id : {1002u, 1003u}) {
                if (before.dispatched(extra_id)) return Block::Unavailable;
                if (const auto *ex = before.record(extra_id)) {
                    if (!ex->canonical() || ex->state != 1 || ex->blocked || ex->owner)
                        return Block::Unavailable;
                }
            }
        }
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

    bool direct() const { return change == Change::Recall || change == Change::Overdrive; }
    Block check_direct() const {
        const auto *e = before.record(incoming);
        if (!e || !e->canonical()) return Block::Unavailable;
        if (change == Change::Recall) {
            const auto i = before.squad(incoming);
            if (i >= 3 || !before.teams[i] || !before.missions[i] ||
                std::count(before.teams.begin(),before.teams.end(),before.teams[i]) != 1 ||
                std::count(before.missions.begin(),before.missions.end(),before.missions[i]) != 1)
                return Block::Unavailable;
            for (unsigned j = 6*i; j < 6*i+6; ++j) {
                const auto id = before.mercs[j];
                if (!id) continue;
                const auto *member = before.record(id);
                if (!member || !member->canonical() || member->state != 2 || member->owner ||
                    std::count(before.mercs.begin(),before.mercs.end(),id) != 1) return Block::Unavailable;
            }
            return Block::None;
        }
        auto present = [&](unsigned d) {
            return (d == 1 || d == 2 || d == 3 || d == 6) &&
                   std::find(before.members.begin(),before.members.end(),d) != before.members.end();
        };
        if (driver == 1 && before.scenario >= 7060 && before.scenario <= 10048) return Block::MasterDriver;
        if (!before.protocol_target(incoming,driver) || protected_id(incoming)) return Block::Special;
        if ((incoming == 1113 || incoming == 1114) && before.record(2227-incoming)->restore)
            return Block::Unavailable;
        if (!present(driver) || !present(e->bond) || driver == e->bond) return Block::Bond;
        if (e->owner) return Block::Equipped;
        if (e->state != 1 || e->blocked || e->restore || before.dispatched(incoming)) return Block::Unavailable;
        for (const auto &g : before.gear)
            if (std::find(g.blades.begin(),g.blades.end(),incoming) != g.blades.end()) return Block::Unavailable;
        return before.overdrives ? Block::None : Block::NoProtocol;
    }
    bool locked() const {
        if (change != Change::Members || before.is_torna) return false;
        const bool touches_leader = (!from || !to);
        return touches_leader && before.scenario >= 1001 && before.scenario <= 1031;
    }
    unsigned active_count() const {
        unsigned n = 0;
        for (unsigned i = 0; i < 3; ++i) if (before.members[i]) ++n;
        return n;
    }
    unsigned reserve_count() const {
        unsigned n = 0;
        for (unsigned i = 3; i < before.members.size(); ++i) if (before.members[i]) ++n;
        return n;
    }
    Block check() const {
        using B = Block;
        const auto &ids = before.members;
        if (!epoch || !before.editable() || locked()) return B::Invalid;
        if (change == Change::Members) {
            if (from == to || from >= ids.size() || to >= ids.size() || !ids[from]) return B::Invalid;
            if (ids[to]) {
                // Ordinary swap between any two occupied slots (active<->active, active<->reserve, reserve<->reserve).
                return B::None;
            }
            // Join active: reserve member (from >= 3) moves into the first free active slot (to == active_count < 3).
            const unsigned act = active_count();
            if (from >= 3 && to < 3) {
                return (act < 3 && to == act) ? B::None : B::Invalid;
            }
            // Move to reserve: active member (from < 3) moves to the end of reserve (to == 3 + reserve_count);
            // forbidden when only 1 active member remains (the lone active Driver must stay active and leader).
            const unsigned res = reserve_count();
            if (from < 3 && to >= 3) {
                return (act > 1 && to == 3 + res && to < ids.size()) ? B::None : B::Invalid;
            }
            return B::Invalid;
        }
        if (before.is_torna) return B::Invalid;
        if (direct()) return check_direct();
        if (identity()) return check_identity();
        if (!driver || driver >= before.gear.size() || to >= 3 ||
            std::find(ids.begin(), ids.end(), driver) == ids.end()) return B::Invalid;
        if (to >= before.unlocked) return B::LockedSlot;
        unsigned count = 0;
        if (const auto block = check_gear(driver,count); block != B::None) return block;
        const auto &g = before.gear[driver];
        const auto out = g.blades[to];
        if (change == Change::Aegis) {
            if (driver != 1 || out != 1001 || g.blades[3] != 1002 || g.bonded[to] != 1 ||
                g.bonded[3] != 1 || before.dispatched(1001) || before.dispatched(1002)) return B::Special;
            if (before.scenario <= 5000 && !native_relaxed && !before.relaxation_flags) return B::Story;
            return B::None;
        }
        if (change == Change::Linked)
            return before.linked_active(out) && before.record(out)->owner == driver ? B::None : B::Special;
        if (!replacing()) {
            if (from >= 3 || from == to || !g.blades[from] || !out ||
                (change != Change::SwapBlades && change != Change::LeadBlade) ||
                (change == Change::LeadBlade && from != before.normal_lead(driver))) return B::Invalid;
            if (protected_id(g.blades[from]) || protected_id(out)) return B::Special;
            return B::None;
        }
        if (driver == 4 || protected_id(out) || (out == 1001 && driver != 1)) return B::Special;
        if (binding()) {
            if (const auto block = check_input(); block != B::None) return block;
        } else if (!out || incoming) return B::Invalid;
        if (!out) return B::None;
        if (out == 1001 && (before.dispatched(1002) || before.dispatched(1003))) return B::Unavailable;
        const auto *e = before.record(out);
        if (!e || !e->canonical() || e->state != 1 || e->owner != driver ||
            e->bond != g.bonded[to] || e->blocked || (e->restore && driver != 1)) return B::Unavailable;
        if (!free_engage(out) && e->bond != driver && !returning(to)) return B::Bond;
        const bool relaxed = relaxed_now();
        if (!relaxed && out <= 1013 && out != 1008 && out != 1011 && e->bond == driver) return B::Story;
        if (count == 1 && !permits_last(relaxed,
                before.scenario >= 7060 && before.scenario <= 10048)) return B::Last;
        const unsigned lead = before.normal_lead(driver);
        if (change == Change::Remove && to == lead && protected_id(g.blades[next_slot(g, lead)])) return B::Special;
        return B::None;
    }
    bool valid() const { return check() == Block::None; }
    static uint16_t next_slot(const Equipped &g, unsigned cur) {
        for (unsigned n = 1; n < 3; ++n)
            if (g.blades[(cur+n)%3]) return uint16_t((cur+n)%3);
        return uint16_t(cur < 3 ? cur : 0);
    }
    static uint16_t next_slot(const Equipped &g) { return next_slot(g, g.slot); }
    auto target() const {
        auto ids = before.members;
        if (change == Change::Members && valid()) {
            if (ids[to]) {
                std::swap(ids[from], ids[to]);
            } else if (from >= 3 && to < 3) {
                // Join active: place ids[from] into empty active slot `to`, compact reserve [3..9] left.
                const uint16_t moved = ids[from];
                for (unsigned i = from; i + 1 < ids.size(); ++i) ids[i] = ids[i + 1];
                ids[ids.size() - 1] = 0;
                ids[to] = moved;
            } else if (from < 3 && to >= 3) {
                // Move to reserve: append ids[from] at reserve tail `to`, compact active [0..2] left.
                const uint16_t moved = ids[from];
                for (unsigned i = from; i + 1 < 3; ++i) ids[i] = ids[i + 1];
                ids[2] = 0;
                ids[to] = moved;
            }
        }
        return ids;
    }
    auto target_vanguards() const {
        auto ids = before.torna_vanguards;
        if (change == Change::Members && before.is_torna && valid()) {
            if (before.members[to]) {
                std::swap(ids[from], ids[to]);
            } else if (from >= 3 && to < 3) {
                const uint16_t moved = ids[from];
                for (unsigned i = from; i + 1 < ids.size(); ++i) ids[i] = ids[i + 1];
                ids[ids.size() - 1] = 0;
                ids[to] = moved;
            } else if (from < 3 && to >= 3) {
                const uint16_t moved = ids[from];
                for (unsigned i = from; i + 1 < 3; ++i) ids[i] = ids[i + 1];
                ids[2] = 0;
                ids[to] = moved;
            }
        }
        return ids;
    }
    Equipped blade_target() const {
        if (change == Change::Members || !valid()) return {};
        auto g = before.gear[driver];
        if (identity()) return g;
        if (change == Change::Aegis) {
            if (g.slot == 3 || g.slot == to) g.slot = uint16_t(before.aegis_form ? to : 3);
            return g;
        }
        if (change == Change::Linked) {
            g.blades[to] = uint16_t(before.linked_form ? 1113 : 1114);
            return g;
        }
        if (replacing()) {
            const unsigned lead = before.normal_lead(driver);
            if (change == Change::Remove && to == lead) g.slot = next_slot(g, lead);
            else if (change == Change::Engage && driver == 1 && g.slot == 3 && to == lead) g.slot = uint16_t(to);
            g.blades[to] = incoming;
            g.bonded[to] = borrowing() ? input()->bond : incoming ? uint16_t(driver) : 0;
            if (change == Change::EngageLead) g.slot = uint16_t(to);
            // Mirror retail 0x64C670: when Pyra (1001) leaves Rex's 3 normal slots, clear extra slots
            // 1002/1003; when Pyra re-engages, restore owned 1002/1003 into slots 3..4.
            if (driver == 1) {
                const bool has_pyra = std::find(g.blades.begin(), g.blades.begin()+3, 1001) != g.blades.begin()+3;
                if (!has_pyra) {
                    g.blades[3] = g.blades[4] = g.bonded[3] = g.bonded[4] = 0;
                } else if (binding() && incoming == 1001) {
                    if (const auto *m = before.record(1002); m && m->canonical() && m->state == 1 && !m->blocked) {
                        g.blades[3] = 1002;
                        g.bonded[3] = 1;
                    }
                    if (const auto *p = before.record(1003); p && p->canonical() && p->state == 1 && !p->blocked) {
                        g.blades[4] = 1003;
                        g.bonded[4] = 1;
                    }
                }
            }
            if (driver == 1 && before.aegis_form && g.slot < 3 && g.blades[g.slot] == 1001 && g.blades[3] == 1002)
                g.slot = 3;
            return g;
        }
        if (change == Change::SwapBlades) {
            std::swap(g.blades[from], g.blades[to]);
            std::swap(g.bonded[from], g.bonded[to]);
            for (auto i : {from,to})
                if (free_engage(g.blades[i])) g.bonded[i] = uint16_t(driver);
        }
        if (change == Change::LeadBlade) g.slot = uint16_t(to);
        else if (g.slot == from) g.slot = uint16_t(to);
        else if (g.slot == to) g.slot = uint16_t(from);
        if (driver == 1 && before.aegis_form && g.blades[g.slot] == 1001) g.slot = 3;
        return g;
    }
    // Task 53 rebuilds the party rather than preserving physical party indices.
    bool identity_matches(const Roster &after) const {
        const bool blade = change == Change::NiaBlade;
        if (!after.editable() || after.nia_present() == blade || after.nia_driver_state != unsigned(!blade) ||
            after.nia_driver_id != 2 || after.scenario != before.scenario || after.mercs != before.mercs ||
            after.aegis_form != before.aegis_form || after.linked_form != before.linked_form ||
            after.members[0] != before.members[0] || after.unlocked != before.unlocked ||
            after.relaxation_flags != before.relaxation_flags) return false;
        const auto *n = after.record(1011);
        if (blade) {
            if (after.nia_inactive_gear || !n || n->state != 1 || n->bond != 1 || n->owner || !n->canonical()) return false;
        } else {
            const auto *white = after.record(1004);
            if (n || !white || white->owner != 2 || white->bond != 2 || after.dormant_nia.owner) return false;
        }
        auto others = [](const Roster &r) {
            std::vector<uint16_t> ids;
            for (auto id : r.members) if (id && id != 2) ids.push_back(id);
            return ids;
        };
        if (others(before) != others(after)) return false;
        for (auto id : before.members) {
            if (!id || id == 2) continue;
            auto expected = before.gear[id];
            if (!blade && id == 1)
                for (unsigned i = 0; i < 3; ++i)
                    if (expected.blades[i] == 1011) expected.blades[i] = expected.bonded[i] = 0;
            if (after.gear[id] != expected) return false;
        }
        if (after.records.size() + unsigned(!blade) != before.records.size() + unsigned(blade)) return false;
        for (auto e : before.records) {
            if (e.id == 1011) continue;
            const auto *now = after.record(e.id);
            if (blade && e.owner == 2) {
                e.owner = 0;
                if (free_engage(e.id)) e.bond = 0;
            }
            if (!blade && e.id == 1004) e.owner = 2;
            if (!now || *now != e) return false;
        }
        return true;
    }
    // Predict only validated ordinary edits. Shared by the preset planner and native readback.
    Roster projected(bool before_loan_marker = false) const {
        if (!valid() || direct() || identity()) return {};
        auto expected = before;
        if (change == Change::Members) {
            expected.members = target();
            if (before.is_torna) {
                expected.torna_vanguards = target_vanguards();
                expected.leader_id = expected.torna_vanguards[0] ? expected.torna_vanguards[0] : expected.members[0];
                expected.secondary_kind = 3;
            } else {
                expected.leader_id = expected.members[0];
            }
            return expected;
        }
        expected.gear[driver] = blade_target();
        if (source()) expected.gear[source()] = source_target();
        auto &g = expected.gear[driver];
        if (change == Change::Aegis) expected.aegis_form ^= 1;
        if (change == Change::Linked) {
            expected.linked_form ^= 1;
            const auto old = before.gear[driver].blades[to];
            for (auto &e : expected.records) {
                if (e.id == old) {
                    e.owner = 0;
                    if (driver == 1) e.restore = 0;
                }
                if (e.id == g.blades[to]) {
                    e.owner = uint16_t(driver);
                    e.restore = before.record(old)->restore;
                }
            }
        }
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
        if (driver == 1) {
            for (unsigned extra : {3u, 4u}) {
                const uint16_t old_ex = before.gear[1].blades[extra];
                const uint16_t new_ex = g.blades[extra];
                if (old_ex == new_ex) continue;
                for (auto &e : expected.records) {
                    if (old_ex && e.id == old_ex) e.owner = e.restore = 0;
                    if (new_ex && e.id == new_ex) { e.owner = 1; e.restore = 0; }
                }
            }
        }
        return expected;
    }
    bool matches(const Roster &after, bool before_loan_marker = false) const {
        if (change != Change::Members) {
            if (!valid()) return false;
            if (identity()) return identity_matches(after);
            if (change == Change::Overdrive) {
                auto expected = before;
                --expected.overdrives;
                if (incoming == 1050) expected.mirror_bond = uint16_t(driver);
                for (auto &e : expected.records)
                    if (e.id == incoming || ((incoming == 1113 || incoming == 1114) && e.id == 2227-incoming))
                        e.bond = uint16_t(driver);
                return expected == after;
            }
            if (change == Change::Recall) {
                auto expected = before;
                const auto team = before.squad(incoming);
                expected.missions[team] = 0;
                std::fill_n(expected.mercs.begin()+6*team,6,0);
                for (auto &e : expected.records) {
                    const bool pair = (e.id == 1113 || e.id == 1114) && before.squad(2227-e.id) == team;
                    const bool aegis = e.id >= 1001 && e.id <= 1003 &&
                                       (before.squad(1001) == team || before.squad(1002) == team);
                    if (before.squad(e.id) != team && !((pair || aegis) && e.state == 2)) continue;
                    e.state = 1;
                    e.blocked = 0;
                }
                return expected == after;
            }
            return after == projected(before_loan_marker);
        }
        const auto ids = target();
        if (before.is_torna) {
            const auto vgs = target_vanguards();
            return valid() && after.is_torna && after.editable() && after.members == ids &&
                   after.torna_vanguards == vgs &&
                   (after.leader_id == vgs[0] || after.leader_id == ids[0]) &&
                   after.scenario == before.scenario;
        }
        return valid() && !after.is_torna && after.editable() && after.members == ids && after.leader_id == ids[0] &&
               after.gear == before.gear && after.scenario == before.scenario;
    }
};

// Reorder whole native records in a private scratch request. Never patch live party memory.
inline bool prepare(uint8_t *req, const Plan &p) {
    if (!req || !p.valid()) return false;
    if (p.before.is_torna) {
        if (p.change != Change::Members) return false;
        // Retail Torna f_7100319500 / f_710031a200 stores 10 squad tuples of 6 bytes ({V, R1, R2}) at req + 200.
        constexpr unsigned base_off = 200;
        constexpr unsigned stride = 6;
        for (unsigned i = 0; i < p.before.members.size(); ++i) {
            uint16_t v = 0;
            std::memcpy(&v, req + base_off + i * stride, 2);
            if (v != p.before.torna_vanguards[i]) return false;
        }
        uint8_t *slots = req + base_off;
        if (p.before.members[p.to]) {
            std::swap_ranges(slots + p.from * stride, slots + (p.from + 1) * stride, slots + p.to * stride);
        } else if (p.from >= 3 && p.to < 3) {
            uint8_t moved[stride];
            std::memcpy(moved, slots + p.from * stride, stride);
            for (unsigned i = p.from; i + 1 < p.before.members.size(); ++i) {
                std::memcpy(slots + i * stride, slots + (i + 1) * stride, stride);
            }
            std::memset(slots + (p.before.members.size() - 1) * stride, 0, stride);
            std::memcpy(slots + p.to * stride, moved, stride);
        } else if (p.from < 3 && p.to >= 3) {
            uint8_t moved[stride];
            std::memcpy(moved, slots + p.from * stride, stride);
            for (unsigned i = p.from; i + 1 < 3; ++i) {
                std::memcpy(slots + i * stride, slots + (i + 1) * stride, stride);
            }
            std::memset(slots + 2 * stride, 0, stride);
            std::memcpy(slots + p.to * stride, moved, stride);
        }
        uint16_t new_leader = 0;
        std::memcpy(&new_leader, slots, 2);
        const uint32_t leaders[] = {3, new_leader, 0, 0};
        std::memcpy(req + 0x104, leaders, sizeof leaders);
        req[0x114] = 0;
        return new_leader != 0;
    }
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
    if (p.direct()) return false;
    if (p.identity()) return true; // Task 53 owns its own request.
    if (p.change != Change::Members) {
        // Retail 0x64c488: mark one changed entry and resolve its lead to a physical slot.
        const auto &ids = p.before.members;
        auto write_gear = [&](unsigned driver, const Equipped &g) {
            auto *entry = req + stride*(std::find(ids.begin(), ids.end(), driver)-ids.begin());
            const uint32_t slot = g.slot;
            std::memcpy(entry+4, &slot, 4);
            std::memcpy(entry+8, g.blades.data(), driver == 1 ? 10 : 6);
            entry[0x12] = 1;
        };
        // 0x31a600 releases changed slots across the entire party before attaching any.
        if (p.source()) write_gear(p.source(), p.source_target());
        write_gear(p.driver, p.blade_target());
        return true;
    }
    if (p.before.members[p.to]) {
        auto *first = req + p.from*stride;
        std::swap_ranges(first, first+stride, req + p.to*stride);
    } else if (p.from >= 3 && p.to < 3) {
        // Join active: copy 20-byte reserve entry into empty active slot `to`, shift remaining reserve entries left.
        uint8_t moved[stride];
        std::memcpy(moved, req + p.from*stride, stride);
        for (unsigned i = p.from; i + 1 < p.before.members.size(); ++i) {
            std::memcpy(req + i*stride, req + (i + 1)*stride, stride);
        }
        std::memset(req + (p.before.members.size() - 1)*stride, 0, stride);
        std::memcpy(req + p.to*stride, moved, stride);
    } else if (p.from < 3 && p.to >= 3) {
        // Move to reserve: copy 20-byte active entry into empty reserve tail `to`, shift remaining active entries left.
        uint8_t moved[stride];
        std::memcpy(moved, req + p.from*stride, stride);
        for (unsigned i = p.from; i + 1 < 3; ++i) {
            std::memcpy(req + i*stride, req + (i + 1)*stride, stride);
        }
        std::memset(req + 2*stride, 0, stride);
        std::memcpy(req + p.to*stride, moved, stride);
    }
    // Retail menu 0x63d660 sets only the primary pair. Clear the secondary override.
    const uint32_t leaders[] = {3, p.target()[0], 0, 0};
    std::memcpy(req+0x104, leaders, sizeof leaders);
    req[0x114] = 0;
    return true;
}

enum class Result { Idle, Review, Pending, Refused, NoBackup, Applied, Mismatch, Busy, Locked, NoPosition, MenuOpen, PositionUnverified };
} // namespace xc2::formation
