// SPDX-License-Identifier: GPL-3.0-or-later
// Title-agnostic equipment loadout snapshot, diff preview, and persistence model shared across XC1/XC2/XC3.
#pragma once
#include "inventory.h"
#include <algorithm>
#include <cstdint>
#include <istream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace alvis::loadout {

enum class SlotKind : uint8_t { Accessory = 2, AuxCore = 3 };

struct EquippedSlot {
    uint32_t owner_id{};
    SlotKind kind{SlotKind::Accessory};
    uint8_t slot_index{};
    uint32_t item_id{};
    uint32_t serial{};
    bool operator==(const EquippedSlot &) const = default;
};

struct Preset {
    std::string name;
    Title title{Title::XC2};
    std::vector<EquippedSlot> slots;
    bool operator==(const Preset &) const = default;
};

enum class DiffKind : uint8_t { Unchanged, Equip, Unequip, Replace, Missing };

struct DiffEntry {
    uint32_t owner_id{};
    SlotKind kind{SlotKind::Accessory};
    uint8_t slot_index{};
    DiffKind diff{DiffKind::Unchanged};
    uint32_t current_item_id{};
    uint32_t target_item_id{};
    uint32_t conflict_owner_id{};
};

struct DiffSummary {
    std::vector<DiffEntry> changes;
    size_t equip_count{};
    size_t unequip_count{};
    size_t replace_count{};
    size_t missing_count{};
    size_t conflict_count{};
};

inline std::tuple<uint32_t, uint8_t, uint8_t> slot_key(const EquippedSlot &s) {
    return {s.owner_id, static_cast<uint8_t>(s.kind), s.slot_index};
}

inline DiffSummary diff_preset(const Preset &preset, const std::vector<EquippedSlot> &current,
                               const bag::Holdings &stock) {
    DiffSummary out;
    std::map<std::tuple<uint32_t, uint8_t, uint8_t>, EquippedSlot> cur_map;
    std::map<std::tuple<uint32_t, uint8_t, uint8_t>, EquippedSlot> tgt_map;
    for (const auto &s : current)
        cur_map[slot_key(s)] = s;
    for (const auto &s : preset.slots)
        tgt_map[slot_key(s)] = s;

    // Track current wearers per item_id (excluding slots that will be unequipped/replaced to a different item).
    std::map<uint32_t, std::vector<uint32_t>> active_wearers;
    for (const auto &[k, cur] : cur_map) {
        if (!cur.item_id)
            continue;
        auto it = tgt_map.find(k);
        const uint32_t target_id = it == tgt_map.end() ? cur.item_id : it->second.item_id;
        if (target_id == cur.item_id)
            active_wearers[cur.item_id].push_back(cur.owner_id);
    }

    // Track how many total copies of each item_id the preset requires.
    std::map<uint32_t, uint32_t> required_used;
    for (const auto &[k, cur] : cur_map) {
        auto it = tgt_map.find(k);
        if (it != tgt_map.end() && cur.item_id && cur.item_id == it->second.item_id)
            ++required_used[cur.item_id];
    }

    for (const auto &tgt : preset.slots) {
        const auto k = slot_key(tgt);
        const auto cit = cur_map.find(k);
        const uint32_t cur_id = cit == cur_map.end() ? 0u : cit->second.item_id;
        if (cur_id == tgt.item_id)
            continue;

        DiffEntry e{};
        e.owner_id = tgt.owner_id;
        e.kind = tgt.kind;
        e.slot_index = tgt.slot_index;
        e.current_item_id = cur_id;
        e.target_item_id = tgt.item_id;

        if (!tgt.item_id) {
            e.diff = DiffKind::Unequip;
            ++out.unequip_count;
            out.changes.push_back(e);
            continue;
        }

        const auto &st = bag::lookup(stock, tgt.item_id);
        const uint32_t owned_copies = st.copies ? st.copies : st.count;
        uint32_t &used = required_used[tgt.item_id];
        if (used >= owned_copies) {
            e.diff = DiffKind::Missing;
            ++out.missing_count;
            out.changes.push_back(e);
            continue;
        }
        ++used;

        // Detect if all spare copies are exhausted and one must be moved from another current wearer.
        const auto &wearers = active_wearers[tgt.item_id];
        if (st.equipped >= owned_copies && !st.owners.empty()) {
            for (auto owner : st.owners) {
                if (owner != tgt.owner_id &&
                    std::find(wearers.begin(), wearers.end(), owner) == wearers.end()) {
                    e.conflict_owner_id = owner;
                    break;
                }
            }
            if (!e.conflict_owner_id) {
                for (auto owner : st.owners) {
                    if (owner != tgt.owner_id) {
                        e.conflict_owner_id = owner;
                        break;
                    }
                }
            }
            if (e.conflict_owner_id)
                ++out.conflict_count;
        }

        if (!cur_id) {
            e.diff = DiffKind::Equip;
            ++out.equip_count;
        } else {
            e.diff = DiffKind::Replace;
            ++out.replace_count;
        }
        out.changes.push_back(e);
    }
    return out;
}

inline const char *title_tag(Title t) {
    switch (t) {
    case Title::XC1: return "XC1";
    case Title::XC2: return "XC2";
    case Title::XC3: return "XC3";
    }
    return "XC2";
}

inline bool parse_title_tag(const std::string &s, Title &out) {
    if (s == "XC1") {
        out = Title::XC1;
        return true;
    }
    if (s == "XC2") {
        out = Title::XC2;
        return true;
    }
    if (s == "XC3") {
        out = Title::XC3;
        return true;
    }
    return false;
}

inline std::string serialize_presets(const std::vector<Preset> &presets) {
    std::ostringstream os;
    os << "# ALVIS_LOADOUTS v1\n";
    for (const auto &p : presets) {
        std::string safe_name = p.name;
        for (char &c : safe_name)
            if (c == '\n' || c == '\r')
                c = ' ';
        os << "PRESET " << title_tag(p.title) << ' ' << safe_name << '\n';
        for (const auto &s : p.slots) {
            os << "SLOT " << s.owner_id << ' ' << int(s.kind) << ' ' << int(s.slot_index) << ' ' << s.item_id << ' '
               << s.serial << '\n';
        }
        os << "END\n";
    }
    return os.str();
}

inline std::vector<Preset> parse_presets(std::istream &in) {
    std::vector<Preset> out;
    std::string line;
    Preset cur;
    bool in_preset = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        if (line.rfind("PRESET ", 0) == 0) {
            std::istringstream ls(line.substr(7));
            std::string tag;
            Title t{};
            if (!(ls >> tag) || !parse_title_tag(tag, t)) {
                in_preset = false;
                continue;
            }
            std::string name;
            std::getline(ls, name);
            if (!name.empty() && name[0] == ' ')
                name.erase(name.begin());
            cur = Preset{name.empty() ? "Loadout" : name, t, {}};
            in_preset = true;
        } else if (line == "END") {
            if (in_preset)
                out.push_back(std::move(cur));
            in_preset = false;
        } else if (in_preset && line.rfind("SLOT ", 0) == 0) {
            std::istringstream ls(line.substr(5));
            uint32_t owner = 0, item = 0, serial = 0;
            int kind = 0, slot_idx = 0;
            if ((ls >> owner >> kind >> slot_idx >> item >> serial) &&
                (kind == int(SlotKind::Accessory) || kind == int(SlotKind::AuxCore)) &&
                slot_idx >= 0 && slot_idx < 8) {
                cur.slots.push_back({owner, static_cast<SlotKind>(kind), static_cast<uint8_t>(slot_idx), item, serial});
            }
        }
    }
    return out;
}

} // namespace alvis::loadout
