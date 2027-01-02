// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xc2_codex_progress.h"
#include <charconv>
#include <optional>
#include <set>
#include <type_traits>

namespace xc2::party_presets {
using Slot = ::alvis::loadout::EquippedSlot;
struct ArtSet {
    uint8_t weapon{};
    arts::Slots slots{};
    bool operator==(const ArtSet &) const = default;
};
struct Driver {
    uint16_t id{}, lead{};
    std::array<uint16_t,5> blades{};
    std::array<uint16_t,3> pouch{};
    std::vector<ArtSet> sets;
    bool operator==(const Driver &) const = default;
};
struct Blade {
    uint16_t id{}, bond{}, weapon{};
    uint8_t type{}, element{};
    std::string model, name;
    bool operator==(const Blade &) const = default;
};
struct Preset {
    std::string name;
    std::array<uint16_t,10> members{};
    uint32_t leader_kind{}, leader_id{}, secondary_kind{}, secondary_id{};
    uint8_t aegis{}, linked{};
    uint16_t nia_state{}, nia_id{};
    std::vector<Driver> drivers;
    std::vector<Blade> blades;
    std::vector<Slot> equipment;
    codex::TeamLook look;
    bool operator==(const Preset &) const = default;
};
using Book = std::vector<Preset>;

inline const codex::LiveCommonBlade *common(const codex::LiveProgressSnapshot &live, unsigned id) {
    for (const auto &b : live.live_common_blades) if (b.id == id) return &b;
    return nullptr;
}
inline bool identifiable(const codex::LiveProgressSnapshot &live, const Blade &b) {
    if (!live.valid || !live.in_game) return false;
    if (live.is_torna) {
        if (b.id < 1127u || b.id > 1132u) return false;
        auto it = live.blade_status.find(b.id);
        return it != live.blade_status.end() && !it->second.duplicate;
    }
    auto it = live.blade_status.find(b.id);
    if (it == live.blade_status.end() || it->second.duplicate) return false;
    if (b.id < 1197) return true;
    const auto *c = common(live, b.id);
    return c && !b.model.empty() && c->model == b.model && c->name == b.name &&
           c->wpn_type == b.type && c->element == b.element;
}

// A target configuration, never a copy of progression, inventory counts or temporary permissions.
inline std::optional<Preset> capture(const codex::LiveProgressSnapshot &live, codex::TeamLook look,
                                     std::string name) {
    const auto &r = live.roster;
    if (!live.valid || !live.in_game || !r.members[0] || name.empty()) return {};
    if (live.is_torna ? (r.members[0] < 17u || r.members[0] > 19u) : (r.members[0] > 16u)) return {};
    Preset p;
    p.name = std::move(name);
    p.members = r.members;
    p.leader_kind = r.leader_kind;
    p.leader_id = r.leader_id;
    p.secondary_kind = r.secondary_kind;
    p.secondary_id = r.secondary_id;
    p.aegis = r.aegis_form;
    p.linked = r.linked_form;
    p.nia_state = r.nia_driver_state;
    p.nia_id = r.nia_driver_id;
    look.erase("name");
    p.look = std::move(look);
    std::set<uint16_t> owners;
    for (auto id : r.members) {
        if (!id) continue;
        auto it = live.driver_status.find(id);
        if (it == live.driver_status.end() || !owners.insert(id).second) return {};
        const auto &ds = it->second;
        Driver d;
        d.id = id;
        if (!live.is_torna && id < r.gear.size()) {
            d.lead = r.gear[id].slot;
            d.blades = r.gear[id].blades;
        } else {
            std::copy(ds.blades.begin(), ds.blades.end(), d.blades.begin());
            auto pos = std::find(ds.blades.begin(), ds.blades.end(), ds.lead_blade);
            d.lead = pos != ds.blades.end() ? uint16_t(pos - ds.blades.begin()) : 0u;
        }
        for (size_t i = 0; i < ds.pouch.size(); ++i)
            if (ds.pouch[i].unlocked) d.pouch[i] = ds.pouch[i].item_id;
        for (auto &[type, slots] : ds.arts) d.sets.push_back({type, slots});
        for (auto bid : d.blades) {
            if (!bid || !owners.insert(bid).second) continue;
            Blade b;
            b.id = bid;
            if (auto s = live.blade_status.find(bid); s != live.blade_status.end()) {
                b.bond = s->second.bonded_driver;
                b.weapon = s->second.wpn_id;
                b.type = s->second.weapon_type;
                b.element = s->second.element;
            }
            if (auto c = common(live, bid)) {
                b.model = c->model;
                b.name = c->name;
                b.type = c->wpn_type;
                b.element = c->element;
            }
            p.blades.push_back(std::move(b));
        }
        p.drivers.push_back(std::move(d));
    }
    for (auto slot : live.equipment)
        if (slot.owner_id <= 1422 && owners.contains(uint16_t(slot.owner_id))) p.equipment.push_back(slot);
    return p;
}

namespace detail {
// V1 has a fixed field order. One schema for reading and writing. Reject unfamiliar files
// instead of discarding unknown data on the next edit.
struct Writer {
    std::string text;
    bool token(char c) { text += c; return true; }
    bool string(const std::string &s) { text += '"' + codex::json_escape(s) + '"'; return true; }
    bool number(unsigned n) { text += std::to_string(n); return true; }
};
struct Reader {
    codex::detail::JsonCursor cur;
    bool token(char c) { return cur.consume(c); }
    bool string(std::string &s) {
        cur.skip_ws();
        auto start = cur.pos;
        return cur.parse_string(s) && s.size() <= 65536 &&
               cur.s.compare(start, cur.pos-start, '"' + codex::json_escape(s) + '"') == 0;
    }
    template<class T> bool number(T &n) {
        cur.skip_ws();
        const auto *base = cur.s.data();
        const auto *start = base + cur.pos;
        auto [end, ec] = std::from_chars(start, base + cur.s.size(), n);
        if (ec != std::errc{} || (end-start > 1 && *start == '0')) return false;
        cur.pos = size_t(end - base);
        return true;
    }
};
template<class A, class T> bool value(A &a, T &v);
template<class A, class... Ts> bool row(A &a, Ts &...items) {
    int i = 0;
    return a.token('[') && (((!i++ || a.token(',')) && value(a, items)) && ...) && a.token(']');
}
template<class A, class T> bool value(A &a, T &v) {
    constexpr bool reading = std::is_same_v<A, Reader>;
    using U = std::remove_const_t<T>;
    if constexpr (std::is_integral_v<U>) return a.number(v);
    else if constexpr (std::is_same_v<U, std::string>) return a.string(v);
    else if constexpr (std::is_same_v<U, Slot>) {
        auto kind = uint8_t(v.kind);
        if (!row(a, v.owner_id, kind, v.slot_index, v.item_id, v.serial) ||
            (kind != 2 && kind != 3 && kind != 4) || v.slot_index >= 3) return false;
        if constexpr (reading) v.kind = ::alvis::loadout::SlotKind(kind);
        return true;
    } else if constexpr (std::is_same_v<U, ArtSet>) return row(a, v.weapon, v.slots);
    else if constexpr (std::is_same_v<U, Driver>) return row(a, v.id, v.lead, v.blades, v.pouch, v.sets);
    else if constexpr (std::is_same_v<U, Blade>) return row(a, v.id, v.bond, v.weapon, v.type, v.element, v.model, v.name);
    else if constexpr (std::is_same_v<U, Preset>) {
        int i = 0;
        auto field = [&](const char *key, auto &data) {
            std::string k(key);
            return (!i++ || a.token(',')) && a.string(k) && k == key && a.token(':') && value(a,data);
        };
        return a.token('{') && field("name",v.name) && !v.name.empty() &&
            field("members",v.members) && v.members[0] && field("leaderKind",v.leader_kind) &&
            field("leader",v.leader_id) && field("secondaryKind",v.secondary_kind) &&
            field("secondary",v.secondary_id) && field("aegis",v.aegis) && field("linked",v.linked) &&
            field("niaState",v.nia_state) && field("niaId",v.nia_id) && field("drivers",v.drivers) &&
            !v.drivers.empty() && field("blades",v.blades) && field("equipment",v.equipment) &&
            field("look",v.look) && a.token('}');
    } else {
        if (!a.token('[')) return false;
        if constexpr (reading && requires { v.clear(); }) {
            if (a.token(']')) return true;
            do {
                if (v.size() >= 65536) return false;
                if constexpr (std::is_same_v<U,codex::TeamLook>) {
                    std::string k, s;
                    if (!row(a,k,s) || !v.emplace(k,s).second) return false;
                } else if (!value(a,v.emplace_back())) return false;
            } while (a.token(','));
        } else {
            size_t i = 0;
            for (auto &item : v) {
                if (i++ && !a.token(',')) return false;
                if constexpr (std::is_same_v<U,codex::TeamLook>) {
                    if (!row(a,item.first,item.second)) return false;
                } else if (!value(a,item)) return false;
            }
        }
        return a.token(']');
    }
}
} // namespace detail

inline bool decode(const std::string &text, Book &out) {
    detail::Reader r{{text}};
    Book next;
    std::string key;
    unsigned version{};
    if (!r.token('{') || !r.string(key) || key != "xc2Party" || !r.token(':') ||
        !r.number(version) || version != 1 || !r.token(',') || !r.string(key) ||
        key != "presets" || !r.token(':') || !detail::value(r,next) || !r.token('}')) return false;
    r.cur.skip_ws();
    if (r.cur.pos != text.size()) return false;
    out = std::move(next);
    return true;
}
struct Library {
    std::filesystem::path path;
    Book book;
    std::string original;
    bool ready{};
    static bool read(const std::filesystem::path &file, std::string &s) {
        std::error_code ec;
        if (!std::filesystem::exists(file,ec)) return !ec;
        auto n = std::filesystem::file_size(file,ec);
        if (ec || !n || n > 16*1024*1024) return false;
        std::ifstream in(file,std::ios::binary);
        s.resize(size_t(n));
        return in.read(s.data(),s.size()) && in.peek() == EOF;
    }
    void open(const std::filesystem::path &file) {
        *this = {};
        path = file;
        ready = !file.empty() && read(file,original) && (original.empty() || decode(original,book));
    }
    bool save(Book next) {
        std::string current;
        if (!ready || !read(path,current) || original != current) return ready = false;
        detail::Writer w{R"({"xc2Party":1,"presets":)"};
        if (!detail::value(w,next)) return false;
        w.text += "}\n";
        Book check;
        if (w.text.size() > 16*1024*1024 || !decode(w.text,check) || check != next ||
            !codex::write_json_atomic(path,w.text)) return false;
        original = std::move(w.text);
        book = std::move(next);
        return true;
    }
};
} // namespace xc2::party_presets
