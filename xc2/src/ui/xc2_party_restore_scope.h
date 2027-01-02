// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_party_restore.h"

namespace xc2::party_presets {
struct Scope {
    bool party{true}, gear{true}, appearance{}, forms{};
};

// Validate the shape before the partial planner dereferences IDs or retries subsets.
// A V1 roster has ten positions, three ordinary Blade slots and two extra Aegis slots.
inline bool valid_shape(const Preset &p) {
    if (p.drivers.size()>p.members.size() || p.blades.size()>32 || p.equipment.size()>126) return false;
    std::set<unsigned> drivers, blades;
    for (const auto &d:p.drivers) {
        if (!d.id || d.id>16 || d.sets.size()>37 || !drivers.insert(d.id).second ||
            std::count(p.members.begin(),p.members.end(),d.id)!=1) return false;
    }
    for (auto id:p.members) if (id && !drivers.contains(id)) return false;
    for (const auto &b:p.blades)
        if (b.id<1001 || b.id>1422 || !blades.insert(b.id).second) return false;
    return true;
}

inline bool present(const Preset &p, const codex::LiveProgressSnapshot &live, unsigned id, Restore &out) {
    if (id>=1 && id<=6)
        return std::count(p.members.begin(),p.members.end(),id)==1 &&
            std::count(live.roster.members.begin(),live.roster.members.end(),id)==1 &&
            live.driver_status.contains(uint16_t(id)) && !live.roster.restricted[id];
    if (id<1001 || id>1422) return false;
    const auto *e=live.roster.record(id);
    if (!e || !e->canonical() || e->blocked || e->state!=1 || live.roster.dispatched(id)) return false;
    const Blade *saved=nullptr;
    for (auto &b : p.blades) if (b.id==id) {
        if (saved) return false;
        saved=&b;
    }
    if (!saved || !identifiable(live,*saved)) return false;
    if (std::none_of(out.identities.begin(),out.identities.end(),[&](auto &b){return b.id==id;}))
        out.identities.push_back(*saved);
    return true;
}

// Only exchange items inside the selected changes. Removing an unavailable target also
// removes its old slot from the pool, so repeat until every surviving change is funded.
inline void add_gear(Restore &out, const Preset &p, const codex::LiveProgressSnapshot &live) {
    using K=::alvis::loadout::SlotKind;
    for (auto &to : p.equipment) {
        auto *from=slot_at(live.equipment,to);
        if (from && from->item_id==to.item_id) continue;
        const bool accessory=to.kind==K::Accessory;
        const unsigned offset=accessory ? 0 : 17000;
        if (!from || to.slot_index>=3 || !slot_at(p.equipment,to) ||
            (accessory ? to.owner_id>6 : to.owner_id<1001 || to.kind!=K::AuxCore) ||
            (to.item_id && (to.item_id<=offset || to.item_id>offset+8191)) ||
            !present(p,live,to.owner_id,out)) {
            out.skipped.push_back({Issue::Gear,to.owner_id,to.item_id});
            continue;
        }
        out.gear.push_back({*from,to});
    }
    for (;;) {
        std::map<unsigned,int> delta;
        for (const auto &[from,to] : out.gear) {
            if (from.item_id) --delta[from.item_id];
            if (to.item_id) ++delta[to.item_id];
        }
        unsigned short_id=0;
        for (auto [id,need] : delta) {
            const unsigned spare=live.spare_gear.contains(id) ? live.spare_gear.at(id) : 0;
            if (need>0 && unsigned(need)>spare) { short_id=id; break; }
        }
        if (!short_id) {
            for (auto [id,need] : delta) if (need>0) out.required[id]=unsigned(need);
            break;
        }
        auto it=std::find_if(out.gear.rbegin(),out.gear.rend(),[&](auto &v){return v.after.item_id==short_id;});
        out.skipped.push_back({Issue::Missing,it->after.owner_id,short_id});
        out.gear.erase(std::prev(it.base()));
    }
}

inline Restore field_plan(const codex::LiveProgressSnapshot &live, uint64_t epoch) {
    Restore out;
    if (!epoch || !live.valid || !live.in_game || live.is_torna || !live.roster.editable())
        out.issue=Issue::Field;
    else { out.target=live.roster; out.epoch=epoch; }
    return out;
}

// Native form switches are opt-in. Identity tasks, mission cancellation and permanent
// bond transfers stay in their dedicated confirmation flows.
inline Restore scoped_restore(const Preset &p,const codex::LiveProgressSnapshot &live,
                              const guide::world::Index &db,uint64_t epoch,bool relaxed,Scope scope) {
    using C=formation::Change;
    auto out=field_plan(live,epoch);
    if (out.issue!=Issue::None) return out;
    if (!valid_shape(p)) { out.issue=Issue::Data; return out; }
    if (scope.party) {
        auto current=live;
        auto &r=current.roster;
        std::vector<formation::Plan> forms;
        auto toggle=[&](C kind,unsigned who,unsigned slot) {
            formation::Plan edit{epoch,r,0,slot,kind,who,0,relaxed};
            if (!edit.valid()) return;
            r=edit.projected();
            forms.push_back(std::move(edit));
        };
        if (scope.forms && p.aegis<=1 && p.aegis!=r.aegis_form &&
            std::find(p.members.begin(),p.members.end(),1)!=p.members.end())
            toggle(C::Aegis,1,r.pyra_slot());
        if (scope.forms && p.linked<=1 && r.linked_form<=1 && p.linked!=r.linked_form) {
            for (const auto &d : p.drivers) {
                if (!d.id || d.id>=r.gear.size()) continue;
                for (unsigned i=0;i<3 && p.linked!=r.linked_form;++i)
                    if (d.blades[i]==1113+p.linked && r.gear[d.id].blades[i]==1113+r.linked_form)
                        toggle(C::Linked,d.id,i);
            }
        }
        auto full=plan_restore(p,current,db,epoch,relaxed);
        if (full.issue==Issue::None) out=std::move(full);
        else {
            // Rebuild from live slots. Accept a subset only if the ordinary planner can
            // validate the whole retained configuration, including both ends of loans.
            auto base=capture(current,{},"partial");
            if (!base) { out.issue=Issue::Field; return out; }
            auto accepted=*base;
            for (auto &d:accepted.drivers) d.sets.clear();
            auto attempt=[&](Preset candidate) {
                auto test=plan_restore(candidate,current,db,epoch,relaxed);
                if (test.issue!=Issue::None) return false;
                accepted=std::move(candidate);
                out=std::move(test);
                return true;
            };
            std::vector<Skipped> skipped;
            if (p.nia_id!=r.nia_driver_id || p.nia_state!=r.nia_driver_state) skipped.push_back({Issue::Identity});
            if (p.linked!=r.linked_form || p.aegis!=r.aegis_form) skipped.push_back({Issue::Form});
            auto lineup=accepted;
            lineup.members=p.members;
            lineup.leader_id=p.members[0];
            if (!attempt(lineup)) skipped.push_back({Issue::Members});
            auto configure=[&](bool all,unsigned who) {
                auto candidate=accepted;
                candidate.blades.clear();
                for (auto &d:candidate.drivers) {
                    bool changed=false;
                    if (all || who==d.id) for (const auto &saved:p.drivers) if (saved.id==d.id) {
                        d.lead=saved.lead;
                        d.blades=saved.blades;
                        changed=true;
                        break;
                    }
                    for (auto id:d.blades) if (id) {
                        const auto &source=changed ? p.blades : accepted.blades;
                        auto it=std::find_if(source.begin(),source.end(),[&](auto &b){return b.id==id;});
                        if (it==source.end()) return false;
                        candidate.blades.push_back(*it);
                    }
                }
                return attempt(std::move(candidate));
            };
            const bool all=configure(true,0);
            for (const auto &saved:p.drivers) {
                auto find=[&](auto &q){return std::find_if(q.drivers.begin(),q.drivers.end(),
                    [&](auto &d){return d.id==saved.id;});};
                if (find(accepted)==accepted.drivers.end()) { skipped.push_back({Issue::Members,saved.id}); continue; }
                if (!all && !configure(false,saved.id)) {
                    bool reason=false;
                    for (auto id:saved.blades) if (id) {
                        const auto *e=r.record(id);
                        if (r.dispatched(id) || !e || e->state!=1 || e->blocked ||
                            std::none_of(p.blades.begin(),p.blades.end(),[&](auto &b){return b.id==id && identifiable(live,b);})) {
                            skipped.push_back({r.dispatched(id)?Issue::Dispatch:Issue::Blade,saved.id,id});
                            reason=true;
                        }
                    }
                    if (!reason) skipped.push_back({full.block==formation::Block::Bond ? Issue::Bond : Issue::Slots,saved.id});
                }
                for (auto &set:saved.sets) {
                    auto candidate=accepted;
                    find(candidate)->sets.push_back(set);
                    if (!attempt(std::move(candidate))) skipped.push_back({Issue::Arts,saved.id,set.weapon});
                }
            }
            out.skipped=std::move(skipped);
        }
        if (!forms.empty()) {
            out.edits.insert(out.edits.begin(),forms.begin(),forms.end());
            if (out.edits.size()==forms.size()) out.target=r;
        }
    }
    if (scope.gear) add_gear(out,p,live);
    return out;
}

// Consumables always have their own preview, explicit consent and disk backup.
inline Restore consumables(const Preset &p,const codex::LiveProgressSnapshot &live,
                           const guide::world::Index &db,uint64_t epoch,bool pouches,bool chips) {
    auto out=field_plan(live,epoch);
    if (out.issue!=Issue::None) return out;
    if (!valid_shape(p)) { out.issue=Issue::Data; return out; }
    auto pouch_stock=live.owned_pouch, chip_stock=live.owned_chips;
    if (pouches) for (const auto &d:p.drivers) {
        if (!present(p,live,d.id,out)) {
            out.skipped.push_back({Issue::Members,d.id});
            continue;
        }
        auto slots=live.driver_status.at(d.id).pouch;
        for (unsigned i=0;i<3;++i) {
            auto old=slots[i].item_id, id=d.pouch[i];
            if (old==id) continue;
            if (!id || !slots[i].unlocked || !db.shops.pouch_items.contains(id) ||
                (old && !db.shops.pouch_items.contains(old)) || !pouch_stock[id] ||
                std::any_of(slots.begin(),slots.end(),[&](auto &v){return v.item_id==id;})) {
                out.skipped.push_back({Issue::Pouch,d.id,id});
                continue;
            }
            out.uses.push_back({epoch,d.id,i,id,pouch_stock[id]--,old,id,0});
            slots[i].item_id=id;
        }
    }
    if (chips) for (const auto &b:p.blades) {
        auto it=live.blade_status.find(b.id);
        if (it!=live.blade_status.end() && it->second.wpn_id==b.weapon) continue;
        if (!present(p,live,b.id,out) || it==live.blade_status.end() || !b.weapon || !it->second.wpn_id ||
            !db.weapon_stats.contains(b.weapon) ||
            !db.weapon_stats.contains(it->second.wpn_id) || !it->second.weapon_type || it->second.weapon_type>38) {
            out.skipped.push_back({Issue::Chip,b.id,b.weapon});
            continue;
        }
        const auto &old=it->second;
        uint32_t item=0;
        for (auto &[id,weapons]:db.chip_weapons) {
            if (id<10001 || id>10100 || !chip_stock[id] || !db.shops.chips.contains(id) ||
                weapons[old.weapon_type-1]!=b.weapon) continue;
            if (item) { item=0; break; }
            item=id;
        }
        if (!item) out.skipped.push_back({Issue::Chip,b.id,b.weapon});
        else out.uses.push_back({epoch,b.id,0,item,chip_stock[item]--,old.wpn_id,b.weapon,old.weapon_type});
    }
    return out;
}
} // namespace xc2::party_presets
