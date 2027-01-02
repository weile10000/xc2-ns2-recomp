// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_party_presets.h"
#include "../alvis/xc2_replacement.h"

namespace xc2::party_presets {
enum class Issue { None, Field, Members, Identity, Form, Blade, Slots, Arts, Leader,
                   Gear, Missing, Pouch, Chip, Look, Dispatch, Bond, Data };
struct Skipped {
    Issue why{};
    unsigned owner{}, item{};
};
struct GearChange {
    Slot before, after;
};
inline const Slot *slot_at(const std::vector<Slot> &slots, const Slot &key) {
    const Slot *out = nullptr;
    for (const auto &s : slots) if (slot_key(s)==slot_key(key)) {
        if (out) return nullptr;
        out=&s;
    }
    return out;
}
using WeaponKey = std::pair<uint32_t,uint32_t>;
struct Restore {
    uint64_t epoch{};
    bool is_torna{};
    Issue issue{};
    unsigned subject{};
    formation::Block block{};
    std::vector<formation::Plan> edits;
    std::vector<arts::Plan> assignments;
    formation::Roster target;
    std::vector<Blade> identities;
    std::map<WeaponKey,arts::Slots> expected_arts;
    std::vector<Skipped> skipped;
    std::vector<GearChange> gear;
    std::vector<inventory::Replacement> uses;
    std::map<uint32_t,unsigned> required;
    size_t gear_index() const { return edits.size()+assignments.size(); }
    size_t size() const { return gear_index()+!gear.empty()+uses.size(); }
    ::alvis::loadout::ApplyPlan loadout() const {
        ::alvis::loadout::ApplyPlan batch{::alvis::Title::XC2,epoch,{}, {},0};
        for (auto &[from,to] : gear) {
            if (from.item_id) batch.unequip_steps.push_back({from.owner_id,from.kind,from.slot_index,0,0});
            if (to.item_id) batch.equip_steps.push_back({to.owner_id,to.kind,to.slot_index,to.item_id,to.serial});
        }
        return batch;
    }
    bool ready() const { return epoch && issue == Issue::None && size(); }
    bool changes_free_bond() const {
        using namespace formation;
        for (const auto &step : edits) {
            if (step.change == Change::Members || step.change == Change::LeadBlade) continue;
            const auto &slots = step.before.gear[step.driver].blades;
            if (free_engage(step.incoming) || free_engage(slots[step.to]) ||
                (step.change == Change::SwapBlades && free_engage(slots[step.from]))) return true;
        }
        return false;
    }

    // Recheck the complete party and every saved weapon group before each write, including
    // groups that required no action during planning. The native setters check rank and WP.
    bool matches(const codex::LiveProgressSnapshot &live, size_t completed) const {
        if (!live.valid || !live.in_game || live.is_torna != is_torna || completed > size()) return false;
        const auto &expected = completed < edits.size() ? edits[completed].before : target;
        if (!live.roster.same_state(expected)) return false;
        for (const auto &b : identities) if (!identifiable(live,b)) return false;
        for (const auto &[from,to] : gear) {
            const auto *slot=slot_at(live.equipment,from);
            if (!slot || (completed<=gear_index() ? *slot!=from : slot->item_id!=to.item_id)) return false;
        }
        if (completed<=gear_index()) for (auto [id,count] : required) {
            auto it=live.spare_gear.find(id);
            if (it==live.spare_gear.end() || it->second<count) return false;
        }
        for (size_t i=0;i<uses.size();++i) {
            const auto &a=uses[i];
            const auto wanted=i<completed ? a.after : a.before;
            if (a.weapon_type) {
                auto it=live.blade_status.find(uint16_t(a.owner));
                if (it==live.blade_status.end() || it->second.wpn_id!=wanted ||
                    it->second.weapon_type!=a.weapon_type) return false;
            } else {
                auto it=live.driver_status.find(uint16_t(a.owner));
                if (it==live.driver_status.end() || a.slot>=3 || !it->second.pouch[a.slot].unlocked ||
                    it->second.pouch[a.slot].item_id!=wanted) return false;
            }
        }
        if (!uses.empty()) {
            std::map<uint32_t,unsigned> counts;
            for (size_t i=0;i<uses.size();++i) {
                const auto &a=uses[i];
                auto &left=counts.try_emplace(a.item,a.count).first->second;
                if (i<completed && left) --left;
            }
            for (auto [id,count] : counts)
                if (unsigned(id>=40001 ? live.pouch_owned_count(id) : live.chip_owned_count(id))!=count) return false;
        }
        for (const auto &a : assignments) {
            auto d = live.driver_status.find(uint16_t(a.owner));
            if (d == live.driver_status.end() || !a.valid() || d->second.art_levels[a.art] != a.rank) return false;
            auto wp = d->second.wp.find(uint8_t(a.weapon_type));
            if (wp == d->second.wp.end() || wp->second != a.wp) return false;
        }
        for (const auto &[key,slots] : expected_arts) {
            auto d = live.driver_status.find(uint16_t(key.first));
            if (d == live.driver_status.end()) return false;
            auto group = d->second.arts.find(uint8_t(key.second));
            if (group == d->second.arts.end() || group->second != slots) return false;
        }
        return true;
    }
};

inline Restore plan_restore(const Preset &p, const codex::LiveProgressSnapshot &live,
                            const guide::world::Index &db, uint64_t epoch, bool relaxed) {
    using namespace formation;
    Restore result;
    auto reject = [](Issue why, unsigned id=0, Block block=Block::None) {
        Restore failed;
        failed.issue=why;
        failed.subject=id;
        failed.block=block;
        return failed;
    };
    auto r = live.roster;
    if (!epoch || !live.valid || !live.in_game || live.is_torna || !r.editable()) return reject(Issue::Field);
    if (p.nia_id != r.nia_driver_id || p.nia_state != r.nia_driver_state) return reject(Issue::Identity);
    if (p.aegis != r.aegis_form || p.linked != r.linked_form) return reject(Issue::Form);
    if (p.leader_kind != 3 || (p.leader_id && p.leader_id != p.members[0]) || p.secondary_id ||
        (p.secondary_kind && p.secondary_kind != 3)) return reject(Issue::Leader);

    // A preset file is untrusted. Only accept the same set of present Drivers (regardless of
    // active party size 1..3), with valid compacted active/reserve layout and one definition per
    // Driver and per Blade. Never substitute a recycled Common Blade ID.
    std::set<uint16_t> ids, live_ids, blades;
    unsigned p_act = 0, p_res = 0;
    for (size_t i=0;i<p.members.size();++i) {
        const auto id = p.members[i];
        if (r.members[i]) live_ids.insert(r.members[i]);
        if (!id) continue;
        if ((i && i != 3 && !p.members[i-1]) || id > 6 || id == 5 || !ids.insert(id).second)
            return reject(Issue::Members,id);
        if (i < 3) ++p_act;
        else ++p_res;
    }
    if (!p_act || ids != live_ids) return reject(Issue::Members);
    for (const auto &d : p.drivers) {
        if (!ids.erase(d.id) || !live.driver_status.contains(d.id)) return reject(Issue::Members,d.id);
        const auto &g = r.gear[d.id];
        if (d.blades[3]!=g.blades[3] || d.blades[4]!=g.blades[4] ||
            d.lead>=d.blades.size() || !d.blades[d.lead] || (d.lead>=3 && d.lead!=g.slot &&
            !(d.id==1 && d.lead==3 && r.aegis_form==1))) return reject(Issue::Form,d.id);
        for (auto bid : d.blades)
            if (bid && (bid<1001 || bid>1422 || !blades.insert(bid).second)) return reject(Issue::Blade,bid);
    }
    if (!ids.empty()) return reject(Issue::Members);
    for (auto &b : p.blades) {
        if (!blades.erase(b.id) || !identifiable(live,b)) return reject(Issue::Blade,b.id);
        const auto *e = r.record(b.id);
        if (!e || e->state!=1 || r.dispatched(b.id)) return reject(Issue::Blade,b.id,Block::Unavailable);
        if (!free_engage(b.id) && e->bond!=b.bond) return reject(Issue::Blade,b.id,Block::Bond);
    }
    if (!blades.empty()) return reject(Issue::Blade,*blades.begin());
    result.epoch=epoch;
    result.identities=p.blades;
    auto append = [&](Plan step) {
        if (!step.valid()) return false;
        r=step.projected();
        result.edits.push_back(std::move(step));
        return true;
    };
    auto swap = [&](unsigned a, unsigned b) { return append({epoch,r,a,b}); };
    auto count_act = [&]() {
        unsigned n = 0;
        for (unsigned i = 0; i < 3; ++i) if (r.members[i]) ++n;
        return n;
    };
    auto count_res = [&]() {
        unsigned n = 0;
        for (unsigned i = 3; i < r.members.size(); ++i) if (r.members[i]) ++n;
        return n;
    };
    auto in_target_active = [&](uint16_t id) {
        for (unsigned i = 0; i < p_act; ++i) if (p.members[i] == id) return true;
        return false;
    };
    // Phase A: Adjust active party size (1..3) cleanly via Join Active / Move to Reserve.
    while (count_act() < p_act) {
        const unsigned act = count_act();
        const unsigned res = count_res();
        unsigned src = 3;
        for (unsigned j = 3; j < 3 + res; ++j) {
            if (in_target_active(r.members[j])) { src = j; break; }
        }
        if (!swap(src, act)) return reject(Issue::Members);
    }
    while (count_act() > p_act) {
        const unsigned act = count_act();
        const unsigned res = count_res();
        unsigned src = act - 1;
        for (int i = int(act) - 1; i >= 0; --i) {
            if (!in_target_active(r.members[unsigned(i)])) { src = unsigned(i); break; }
        }
        if (!swap(src, 3 + res)) return reject(Issue::Leader);
    }
    // Phase B: Match exact active slots 0..p_act-1.
    for (unsigned i = 0; i < p_act; ++i) {
        if (r.members[i] == p.members[i]) continue;
        unsigned j = unsigned(std::find(r.members.begin(), r.members.end(), p.members[i]) - r.members.begin());
        if (!swap(i, j)) return reject(Issue::Leader);
    }
    // Phase C: Match exact reserve slots 3..3+p_res-1 via direct reserve swap (zero active-slot churn).
    for (unsigned i = 3; i < 3 + p_res; ++i) {
        if (r.members[i] == p.members[i]) continue;
        unsigned j = unsigned(std::find(r.members.begin() + i, r.members.end(), p.members[i]) - r.members.begin());
        if (j >= r.members.size() || !swap(i, j)) return reject(Issue::Members);
    }

    // Each pass fixes a slot or a lead, or frees a misplaced Blade for an empty slot.
    // Never recruit a temporary Blade, change identity, recall a Merc team or use a Protocol.
    auto next = [&]() -> bool {
        for (const auto &d : p.drivers) {
            const auto &g = r.gear[d.id];
            for (unsigned i=0;i<3;++i) {
                if (!d.blades[i] || !g.blades[i] || g.blades[i]==d.blades[i]) continue;
                for (unsigned j=0;j<3;++j)
                    if (g.blades[j]==d.blades[i] && append({epoch,r,j,i,Change::SwapBlades,d.id})) return true;
            }
            const auto lead = d.lead==3 ? r.pyra_slot() : unsigned(d.lead);
            if (lead<3 && d.lead!=g.slot && g.blades[lead]==d.blades[lead] &&
                r.normal_lead(d.id)!=lead && append({epoch,r,r.normal_lead(d.id),lead,Change::LeadBlade,d.id}))
                return true;
        }
        // Try a two-ended transfer before detaching its source in a separate operation.
        for (bool transfer : {true,false}) for (const auto &d : p.drivers) {
            const auto &g = r.gear[d.id];
            for (unsigned i=0;i<3;++i) {
                const auto id = d.blades[i];
                if (!id || id==g.blades[i]) continue;
                const auto *e = r.record(id);
                if (!e || e->owner==d.id || bool(e->owner)!=transfer) continue;
                Plan edit{epoch,r,0,i,d.lead==i ? Change::EngageLead : Change::Engage,d.id,id,relaxed};
                if (append(edit)) return true;
                result.block=edit.check();
                result.subject=d.id;
            }
        }
        for (const auto &d : p.drivers) {
            const auto &g = r.gear[d.id];
            for (unsigned i=0;i<3;++i) {
                auto id=g.blades[i];
                if (!id || id==d.blades[i]) continue;
                auto at=std::find(d.blades.begin(),d.blades.begin()+3,id);
                if (d.blades[i] && (at==d.blades.begin()+3 || g.blades[at-d.blades.begin()])) continue;
                Plan edit{epoch,r,0,i,Change::Remove,d.id,0,relaxed};
                if (append(edit)) return true;
                result.block=edit.check();
                result.subject=d.id;
            }
        }
        return false;
    };
    while (result.edits.size()<64 && next()) {}
    for (const auto &d : p.drivers) {
        const auto &g = r.gear[d.id];
        if (g.blades!=d.blades || g.slot!=d.lead || !r.editable())
            return reject(Issue::Slots,d.id,result.subject==d.id ? result.block : Block::None);
    }
    result.block=Block::None;
    result.subject=0;
    result.target=std::move(r);
    for (const auto &d : p.drivers) {
        const auto &ds=live.driver_status.at(d.id);
        for (const auto &set : d.sets) {
            const auto wt=set.weapon;
            const WeaponKey key{d.id,wt};
            if (!arts::table(d.id,wt) || !ds.arts.contains(wt) ||
                !result.expected_arts.emplace(key,ds.arts.at(wt)).second) return reject(Issue::Arts,d.id);
            auto slots=ds.arts.at(wt);
            if (slots==set.slots) continue;
            auto it=db.arts_by_weapon.find(key);
            if (it==db.arts_by_weapon.end() || !ds.wp.contains(wt)) return reject(Issue::Arts,d.id);
            const auto &group=it->second;
            auto learned = [&](uint32_t id) {
                return arts::level(d.id,id) && ds.art_levels[id]>=1 && ds.art_levels[id]<=5 &&
                       std::find(group.begin(),group.end(),id)!=group.end();
            };
            for (unsigned i=0;i<3;++i) {
                auto id=set.slots[i];
                if (!learned(id) || !learned(ds.arts.at(wt)[i]) ||
                    std::count(set.slots.begin(),set.slots.end(),id)!=1) return reject(Issue::Arts,d.id);
                if (slots[i]==id) continue;
                arts::Plan edit{epoch,d.id,wt,id,ds.art_levels[id],ds.wp.at(wt),0,slots,i};
                if (!edit.valid()) return reject(Issue::Arts,d.id);
                result.assignments.push_back(edit);
                slots=edit.after();
            }
            if (slots!=set.slots) return reject(Issue::Arts,d.id);
        }
    }
    return result;
}
} // namespace xc2::party_presets
