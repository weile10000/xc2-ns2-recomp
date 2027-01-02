// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable World Codex spoiler-protection, read-only save progress snapshot,
// and independent sidecar kill-counter JSON persistence (<save_root>_codex/progress.json).
// Zero Guest dependencies; never mutates any .sav file.
#pragma once

#ifndef _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max

#include "xc2_world_codex.h"
#include "../xc2_driver_arts.h"
#include "../alvis/loadout.h"
#include "../xc2_party_formation.h"

namespace xc2::codex {

namespace stdfs = std::filesystem;

// Verified Retail 3.0.1 read-only offsets inside GfData.base_save_data (file offset = base + 0x10).
constexpr uint32_t kBf2SaveMagic        = 0x0003a15bu;
constexpr size_t   kSaveFileHeaderBias  = 0x000010u;
constexpr size_t   kBaseOffDrivers      = 0x000040u;  // 16 drivers, stride 0x5a0 (+0x0C is_joined, +0x0E driver_id, +0x12 3x u16 blades)
constexpr size_t   kDriverStride        = 0x0005a0u;
constexpr size_t   kDriverOffBlades     = 0x000012u;
constexpr size_t   kDriverCount         = 16u;
constexpr size_t   kBaseOffBladeTable   = 0x005a2cu;  // 422 slots, stride 0x8a4 (+0 u16 acquired, +6 u16 blade_id)
constexpr size_t   kBladeSlotStride     = 0x0008a4u;
constexpr size_t   kBladeSlotCount      = 422u;
constexpr size_t   kBaseOffPartyVanguard = 0x0e9884u; // 3 active party slots, stride 6 (u16 driver_id / Torna vanguard)
constexpr size_t   kPartySlotStride     = 6u;
constexpr size_t   kBaseOffItemBox      = 0x0e98d8u; // Main ItemBox (0x122ec bytes, 12-byte slots up to +0x122a4)
constexpr size_t   kItemBoxSlotsBytes   = 0x122a4u;
constexpr size_t   kItemSlotStride      = 12u;
constexpr size_t   kBaseOffBookSeenBits = 0x0fbbc4u;  // 1-bit flag at bit index (0xbdce + book_id)
constexpr uint32_t kBookSeenBitBase     = 0x00bdceu;
constexpr size_t   kBaseOffFlags4Bit    = 0x101bc4u;  // 4-bit flag bank (0x2a5a10 type 4: id=2 MercRank, 0x27b+t DevLv)
constexpr size_t   kBaseOffScenarioFlag = 0x104bc6u;  // u16 ScenarioFlag
constexpr size_t   kBaseOffBookKills    = 0x1063c4u;  // 32-bit flag bank (0x2a5a10 type 0x20: shop PrivilegeFlag & kills)
constexpr uint32_t kBookKillIndexBias   = 322u;
constexpr size_t   kBaseOffNgPlus       = 0x10ae81u;  // u8 NG+ flag (!= 0)
constexpr size_t   kIraDriverStride     = 0x000dacu;  // 9 Torna characters (CHR_Dr 17..25) inside ira_save_data
constexpr size_t   kIraDriverCount      = 9u;
constexpr size_t   kIraOffPartyRear1    = 0x010d04u;  // Torna Rear Guard 1 (3 active slots, stride 6)
constexpr size_t   kIraOffPartyRear2    = 0x010d40u;  // Torna Rear Guard 2 (3 active slots, stride 6)
constexpr size_t   kIraSaveExtent       = 0x010d80u;
constexpr uint32_t kMaxBookId           = 1000u;

inline std::string path_to_u8(const stdfs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline stdfs::path u8_to_path(const std::string& s) {
    return stdfs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// Sibling directory `<save_root>_codex/progress.json` — strictly outside `<save_root>`, never touches `.sav`.
inline stdfs::path codex_root_for(const stdfs::path& save_root) {
    stdfs::path p = save_root;
    if (!p.has_filename()) p = p.parent_path();
    return p.parent_path() / u8_to_path(path_to_u8(p.filename()) + "_codex");
}

inline stdfs::path codex_progress_path_for(const stdfs::path& save_root) {
    return codex_root_for(save_root) / u8_to_path("progress.json");
}

inline uint32_t chapter_from_scenario(uint16_t scenario_flag) {
    if (scenario_flag == 0u) return 1u;
    const uint32_t ch = static_cast<uint32_t>(scenario_flag) / 1000u;
    return (ch >= 1u && ch <= 20u) ? ch : 1u;
}

enum class ProgressSource { Unknown, Live, TitleSave };

// Retail 3.0.1: 0x29a360 indexes 0x90-byte sets and 0x1c-byte nodes.
// 0x363a40 sets bit 0 independently of the two 30-bit counters (0x37424c).
inline constexpr bool torna_chart(uint32_t blade) {
    return blade >= 1127 && blade <= 1132;
}

struct AffinityProgress {
    uint32_t goal{}, current{}, target{};
    uint16_t set_id{}, quest{}, type{};
    bool unlocked{};
    bool operator==(const AffinityProgress &) const = default;
};
// Roles 7..9 are field skill dependencies. Keep them out of the chart total.
using AffinityChart = std::array<AffinityProgress, 50>;

inline AffinityChart read_affinity_chart(const uint8_t *blade, uint16_t id) {
    constexpr size_t first = 0xc4, stride = 0x90, node_size = 0x1c;
    static_assert(first + 10 * stride <= kBladeSlotStride);
    const auto word = [](const uint8_t *p) {
        uint16_t v;
        std::memcpy(&v, p, sizeof(v));
        return v;
    };
    const auto dword = [](const uint8_t *p) {
        uint32_t v;
        std::memcpy(&v, p, sizeof(v));
        return v;
    };
    AffinityChart chart{};
    for (unsigned role = 0; role < 10; ++role) {
        const unsigned group = role ? role - 1 : 9;
        const auto *set = blade + first + group * stride;
        const auto set_id = word(set);
        if (!set_id) continue;
        for (unsigned k = 0; k < 5; ++k) {
            const auto *p = set + 4 + k * node_size;
            if (word(p + 18) != group || word(p + 20) != k + 1 || word(p + 22) != id) continue;
            chart[role * 5 + k] = {dword(p + 24), dword(p + 4) & 0x3fffffffu,
                dword(p + 8) & 0x3fffffffu, set_id, word(p), word(p + 16), (word(p + 12) & 1) != 0};
        }
    }
    return chart;
}

struct LiveCommonBlade {
    uint16_t id = 0;           // GfDataBlade blade_id (1197..1422)
    uint8_t wpn_type = 0;      // +0x821 BTL_WpnType
    uint8_t element = 0;       // +0x823 attribute
    uint16_t owner_driver = 0; // +0x004 owner driver_id
    std::string model;         // +0x70c e.g. "bl/bl200101"
    std::string motion;        // +0x734 e.g. "bl/bl200101"
    std::string name;          // +0x858 live UTF-8 name (often JP template name)
    uint16_t name_id = 0;      // +0x834 bld_bladename localized name ID (1..325)

    bool operator==(const LiveCommonBlade& o) const {
        return id == o.id && wpn_type == o.wpn_type && element == o.element &&
               owner_driver == o.owner_driver && name_id == o.name_id &&
               model == o.model && motion == o.motion && name == o.name;
    }
};

struct DriverPouchSlot {
    uint16_t item_id = 0;      // ITM_FavoriteList ID (40001..40428) or 0 if empty
    bool unlocked = false;
    float remaining_sec = 0.f;
    bool operator==(const DriverPouchSlot& o) const {
        return item_id == o.item_id && unlocked == o.unlocked &&
               static_cast<int>(remaining_sec) == static_cast<int>(o.remaining_sec);
    }
};

// Native positions are meaningful even when earlier positions are empty.
using PartyRoster = formation::Roster;

// Requires the same mapped base span as parse_base_progress. Preserve malformed
// slots as a read-only view and never turn them into writable empty positions.
inline uint8_t party_slots(const uint8_t *base) {
    // Retail 0x52bbd0 reads two bits from the one-bit flag bank.
    auto flag = [&](unsigned id) { return base[kBaseOffBookSeenBits + id/8] & (1u << (id%8)); };
    return flag(0x8a00) ? 3 : flag(0x89ff) ? 2 : 1;
}

inline std::array<uint16_t, 18> party_mercs(const uint8_t *base) {
    std::array<uint16_t, 18> mercs{};
    uint32_t teams = 0;
    std::memcpy(&teams, base+0x109940, 4);
    for (uint32_t i = 0; i < teams && i < 3; ++i)
        std::memcpy(mercs.data()+6*i, base+0x1098c8+i*0x28, 12);
    return mercs;
}

constexpr size_t kFormationExtent = 0x10ae84;
inline PartyRoster read_party(const uint8_t *base, size_t size = kFormationExtent) {
    PartyRoster out;
    out.unlocked = party_slots(base);
    const auto mercs = party_mercs(base);
    out.mercs = mercs;
    uint64_t team_count{};
    std::memcpy(&team_count,base+0x109940,8);
    if (team_count > 3) out.irregular = true;
    for (unsigned i = 0; i < 3; ++i) {
        out.teams[i] = UINT32_MAX-i;
        if (i >= team_count) continue;
        const auto *row = base+0x1098c8+i*0x28;
        std::memcpy(&out.teams[i],row+16,4);
        std::memcpy(&out.missions[i],row+20,4);
    }
    if (size >= kBaseOffItemBox + kItemBoxSlotsBytes)
        for (size_t off = 0; off+kItemSlotStride <= kItemBoxSlotsBytes; off += kItemSlotStride) {
            uint32_t w{};
            std::memcpy(&w,base+kBaseOffItemBox+off,4);
            if ((w & 0x7ffffu) == ((6u << 13) | 408u)) out.overdrives += (w >> 19) & 1023u;
        }
    out.aegis_form = base[0x10ae7d];
    for (unsigned bit : {0xbdcd, 0xd880})
        if (base[kBaseOffBookSeenBits + bit/8] & (1u << (bit%8)))
            out.relaxation_flags |= bit == 0xbdcd ? 1 : 2;
    auto word = [](const uint8_t *p) {
        uint16_t v;
        std::memcpy(&v, p, 2);
        return v;
    };
    if (size >= kFormationExtent) out.linked_form = base[0x10ae83];
    const auto *nia = base + kBaseOffDrivers + kDriverStride;
    out.nia_driver_state = word(nia+12);
    out.nia_driver_id = word(nia+14);
    out.mirror_bond = word(base + 0x14c1e); // 1050 mirrors 1022's bond.
    out.scenario = word(base + kBaseOffScenarioFlag);
    const auto *party = base + kBaseOffPartyVanguard;
    for (size_t i = 0; i < out.members.size(); ++i) {
        const auto *row = party + i*kPartySlotStride;
        const auto id = word(row);
        if (i < 3) out.control[i] = word(row+2);
        if (!id) continue;
        if (id <= kDriverCount) out.members[i] = id;
        if (id >= out.gear.size()) { out.irregular = true; continue; }
        const auto *d = base + kBaseOffDrivers + (id-1)*kDriverStride;
        if (word(d+12) != 1 || word(d+14) != id) out.irregular = true;
        out.gear[id].slot = word(d+16);
        std::memcpy(out.gear[id].blades.data(), d+kDriverOffBlades, id == 1 ? 10 : 6);
    }
    // Verify both sides of each engagement, including Rex's two extra slots.
    // The bonded Driver (+2) need not be the equipped Driver (+4).
    // An idle record can still be referenced by a temporarily absent Driver.
    std::array<bool, kBladeSlotCount> absent{};
    for (unsigned id = 1; id <= kDriverCount; ++id) {
        if (std::find(out.members.begin(), out.members.end(), id) != out.members.end()) continue;
        const auto *slots = base + kBaseOffDrivers + (id-1)*kDriverStride + kDriverOffBlades;
        for (unsigned i = 0; i < (id == 1 ? 5u : 3u); ++i) {
            auto blade = word(slots+2*i);
            if (id == 2 && blade) out.nia_inactive_gear = true;
            if (blade >= 1001 && blade <= 1422) absent[blade-1001] = true;
        }
    }
    std::array<const uint8_t *, kBladeSlotCount> records{};
    for (size_t i = 0; i < kBladeSlotCount; ++i) {
        const auto *b = base + kBaseOffBladeTable + i*kBladeSlotStride;
        const auto id = word(b+6);
        if (i == 10 && !word(b))
            out.dormant_nia = {id,0,word(b+2),word(b+4),10,b[0x89e],b[0x8a0],b[0x821]};
        if (!word(b) || id < 1001 || id > 1422) continue;
        if (records[id-1001]) out.irregular = true;
        records[id-1001] = b;
        out.records.push_back({id, word(b), word(b+2), word(b+4), uint16_t(i),
                               b[0x89e], uint8_t(b[0x8a0] || absent[id-1001]), b[0x821]});
    }
    for (const auto &e : out.records) {
        if (!e.owner || e.owner >= out.gear.size() ||
            std::find(out.members.begin(), out.members.end(), e.owner) == out.members.end()) continue;
        const auto &slots = out.gear[e.owner].blades;
        if (!e.canonical() || std::find(slots.begin(), slots.end(), e.id) == slots.end())
            out.restricted[e.owner] = true;
    }
    for (size_t id = 1; id < out.gear.size(); ++id) {
        auto &g = out.gear[id];
        for (size_t i = 0; i < g.blades.size(); ++i) {
            const auto bid = g.blades[i];
            if (!bid) continue;
            const auto *b = bid >= 1001 && bid <= 1422 ? records[bid-1001] : nullptr;
            if (!b || word(b) != 1 || word(b+4) != id) out.irregular = true;
            else {
                g.bonded[i] = word(b+2);
                if (absent[bid-1001] || b[0x8a0] || std::find(mercs.begin(), mercs.end(), bid) != mercs.end())
                    out.restricted[id] = true;
            }
        }
    }
    std::memcpy(&out.leader_kind, party+0x3c, 4);
    std::memcpy(&out.leader_id, party+0x40, 4);
    std::memcpy(&out.secondary_kind, party+0x44, 4);
    std::memcpy(&out.secondary_id, party+0x48, 4);
    return out;
}

struct DriverSkillBranch {
    std::array<uint16_t, 3> skills{};
    uint8_t unlocked = 0;  // 0..3 sequentially unlocked tiers along this branch
    bool operator==(const DriverSkillBranch&) const = default;
};

struct DriverLiveStatus {
    uint16_t level = 0;
    std::array<uint16_t, 6> base_stats{}; // HP, Strength, Ether, Dexterity, Agility, Luck
    uint16_t lead_blade = 0;
    std::array<uint16_t, 3> blades{};                // +0x12 engaged blade IDs
    std::array<DriverSkillBranch, 10> skill_branches{}; // +0x1c..+0x7f: [0..4] Standard Chart, [5..9] NG+ Hidden Chart
    uint8_t acc_unlocked = 0;                        // +0x55f unlocked accessory slots (0..3)
    std::array<DriverPouchSlot, 3> pouch{};          // +0x570..+0x587 (stride 8: f32 sec, u16 id, u8 unlocked, padding)
    std::map<uint8_t, xc2::arts::Slots> arts;
    std::map<uint8_t, uint32_t> wp;
    std::array<uint8_t, 771> art_levels{};
    bool operator==(const DriverLiveStatus&) const = default;
};

struct BladeLiveStatus {
    struct FieldSkill {
        uint16_t id{};
        uint8_t level{};
        bool operator==(const FieldSkill&) const = default;
    };
    std::array<FieldSkill, 3> field_skills{};
    uint16_t state{}, bonded_driver{}, hana_role{}, hana_element{};
    uint8_t element{};
    bool mercenary{}, restricted{}, duplicate{};
    uint16_t owner_driver = 0; // +0x004 owner driver_id
    uint16_t wpn_id = 0;       // +0x82c ITM_PcWpn ID (verified retail 3.0.1 c_0036.cpp)
    uint8_t weapon_type = 0;  // Retail chip selector, independent of weapon appearance.
    guide::world::PouchPreferences preferences;
    bool operator==(const BladeLiveStatus&) const = default;
};

// Both readers check the table extent before collecting equipment.
inline uint8_t decode_acc_slot_count(uint8_t raw, bool default_two = false) {
    // Retail f_710028d0e0 writes a bitmask at +0x55f (base) / +0x573 (Ira):
    // bit 0 = slot 1 unlocked (2 slots), bit 1 = slot 2 unlocked (3 slots).
    if (raw & 2u) return 3u;
    if (raw & 1u) return 2u;
    return default_two ? 2u : 1u;
}

inline void read_ira_equipment(const uint8_t *base, const uint8_t *ira, size_t ira_sz,
                               std::vector<alvis::loadout::EquippedSlot> &slots_out,
                               std::unordered_map<uint32_t, uint32_t> *owners = nullptr) {
    if (!base || !ira || ira_sz < kIraSaveExtent) return;
    auto get_b = [&](size_t off) { uint32_t v; std::memcpy(&v, base + off, 4); return v; };
    auto get16_b = [&](size_t off) { uint16_t v; std::memcpy(&v, base + off, 2); return v; };
    auto get_i = [&](size_t off) { uint32_t v; std::memcpy(&v, ira + off, 4); return v; };
    auto get16_i = [&](size_t off) { uint16_t v; std::memcpy(&v, ira + off, 2); return v; };
    // Retail 3.0.1 f_7100293ca0 / f_7100293e90 (ira_sd + (did-17)*0xdac):
    // Slot 0: handle +0x574, item_id +0x578; Slot 1: handle +0x57c, item_id +0x580;
    // Slot 2 (NG+): handle +0x2ec, item_id +0x2e8; unlock mask u8 at +0x573.
    // Vanguard Weapon Attachment / Charm (f_71002939d0 / f_7100293a20): handle +0x5a0, item_id +0x5a4.
    constexpr std::pair<size_t, size_t> kIraAccSlots[3] = {{0x574, 0x578}, {0x57c, 0x580}, {0x2ec, 0x2e8}};
    for (unsigned i = 0; i < 3u; ++i) {
        const size_t off = kIraDriverStride * i;
        const uint16_t joined = get16_i(off + 0x20u);
        const uint32_t did = get16_i(off + 0x22u);
        if (!joined || did < 17u || did > 19u) continue;
        const uint32_t unlocked = decode_acc_slot_count(ira[off + 0x573u], false);
        for (uint8_t s = 0; s < 3u; ++s) {
            const uint32_t handle = get_i(off + kIraAccSlots[s].first);
            const uint32_t item_id = get16_i(off + kIraAccSlots[s].second);
            if (handle && owners) (*owners)[handle] = did;
            if (s < unlocked || handle || item_id) {
                slots_out.push_back({did, alvis::loadout::SlotKind::Accessory, s,
                                     (handle || item_id) ? item_id : 0u, handle ? (handle >> 6) : 0u});
            }
        }
        const uint32_t ch_handle = get_i(off + 0x5a0u);
        const uint32_t ch_id = get16_i(off + 0x5a4u);
        if (ch_handle && owners) (*owners)[ch_handle] = did;
        slots_out.push_back({did, alvis::loadout::SlotKind::Charm, 0u,
                             (ch_handle || ch_id) ? ch_id : 0u, ch_handle ? (ch_handle >> 6) : 0u});
    }
    // Torna Blades (1127..1132) live in the same base GfDataBlade table (+0x5a2c).
    for (unsigned i = 0; i < kBladeSlotCount; ++i) {
        const size_t off = kBaseOffBladeTable + kBladeSlotStride * i;
        if (!(get_b(off) & 65535u)) continue;
        const uint32_t bid = get_b(off + 4u) >> 16;
        if (bid < 1127u || bid > 1132u) continue;
        const uint32_t unlocked = (std::min<uint32_t>)(3u, base[off + 0x822u]);
        for (uint8_t s = 0; s < 3u; ++s) {
            const uint32_t handle = get_b(off + 0x680u + s * 4u);
            const uint32_t item_id = get16_b(off + 0x678u + s * 2u);
            if (handle && owners) (*owners)[handle] = bid;
            if (s < unlocked || handle || item_id) {
                slots_out.push_back({bid, alvis::loadout::SlotKind::AuxCore, s,
                                     (handle || item_id) ? item_id : 0u, handle ? (handle >> 6) : 0u});
            }
        }
    }
}

inline void read_equipment(const uint8_t *bytes, std::vector<alvis::loadout::EquippedSlot> &slots_out,
                           std::unordered_map<uint32_t, uint32_t> *owners = nullptr) {
    auto get = [&](size_t off) { uint32_t v; std::memcpy(&v, bytes + off, 4); return v; };
    auto get16 = [&](size_t off) { uint16_t v; std::memcpy(&v, bytes + off, 2); return v; };
    // Verified retail 3.0.1 Driver accessory slots (c_0036.cpp):
    // Slot 0: handle +0x560, item_id +0x564; Slot 1: handle +0x568, item_id +0x56c;
    // Slot 2 (NG+): handle +0x2d8, item_id +0x2d4; unlocked count u8 at +0x55f.
    constexpr std::pair<size_t, size_t> kDriverAccSlots[3] = {{0x560, 0x564}, {0x568, 0x56c}, {0x2d8, 0x2d4}};
    for (unsigned i = 0; i < 16; i++) {
        const auto off = kBaseOffDrivers + kDriverStride * i;
        uint32_t did = get(off + 12) >> 16;
        if (did && did <= 16 && (get(off + 12) & 65535)) {
            const uint32_t unlocked = (std::min<uint32_t>)(3u, bytes[off + 0x55f]);
            for (uint8_t s = 0; s < 3; ++s) {
                const uint32_t handle = get(off + kDriverAccSlots[s].first);
                const uint32_t item_id = get16(off + kDriverAccSlots[s].second);
                if (handle && owners)
                    (*owners)[handle] = did;
                if (s < unlocked || handle) {
                    slots_out.push_back({did, alvis::loadout::SlotKind::Accessory, s,
                                         handle ? item_id : 0u, handle ? (handle >> 6) : 0u});
                }
            }
        }
    }
    // Verified retail 3.0.1 Blade aux core slots (c_0036.cpp / c_0033.cpp):
    // Handles u32 at +0x680 + s*4, item_ids u16 at +0x678 + s*2, unlocked count u8 at +0x822.
    for (unsigned i = 0; i < kBladeSlotCount; i++) {
        auto off = kBaseOffBladeTable + kBladeSlotStride * i;
        if (get(off) & 65535) {
            const uint32_t bid = get(off + 4) >> 16;
            const uint32_t unlocked = (std::min<uint32_t>)(3u, bytes[off + 0x822]);
            for (uint8_t s = 0; s < 3; ++s) {
                const uint32_t handle = get(off + 0x680 + s * 4u);
                const uint32_t item_id = get16(off + 0x678 + s * 2u);
                if (handle && owners)
                    (*owners)[handle] = bid;
                if (bid && (s < unlocked || handle)) {
                    slots_out.push_back({bid, alvis::loadout::SlotKind::AuxCore, s,
                                         handle ? item_id : 0u, handle ? (handle >> 6) : 0u});
                }
            }
        }
    }
}

struct LiveProgressSnapshot {
    std::vector<alvis::loadout::EquippedSlot> equipment;
    bool valid = false;
    bool in_game = false;
    bool is_torna = false;
    bool ira_box_parsed = false;
    // Native type-2 flag bank, indexed by FLD_KizunaTalk row (including holes).
    std::array<uint32_t, 7> talk_flags{};
    std::array<uint32_t, 8> quest_words{};
    std::array<uint16_t, 60> talk_owners{}, talk_bonds{}, talk_acquired{};
    int talk_state(uint32_t id) const {
        if (!valid || is_torna || !id || id > 100) return -1;
        const int value = (talk_flags[id / 16] >> (2 * (id % 16))) & 3;
        return value == 3 ? -1 : value;
    }
    uint16_t scenario_flag = 0;
    uint32_t chapter = 1;
    bool ng_plus = false;
    std::unordered_set<uint16_t> joined_drivers;
    std::unordered_set<uint16_t> owned_blades;
    std::unordered_map<uint32_t, AffinityChart> charts;

    const AffinityProgress *affinity(const guide::world::AffinityNode &node) const {
        if (!valid || torna_chart(node.blade) != is_torna || !node.goal ||
            node.role >= 10 || !node.level || node.level > 5) return nullptr;
        const auto it = charts.find(node.blade);
        if (it == charts.end()) return nullptr;
        const auto &p = it->second[node.role * 5 + node.level - 1];
        return p.goal == node.goal && p.set_id == node.set_id && p.quest == node.quest ? &p : nullptr;
    }

    struct ChartTotals {
        unsigned known{}, unlocked{}, counted{};
    };
    ChartTotals chart_totals(const guide::world::AffinityIndex &index,
                             const std::vector<guide::world::AffinityLink> &links) const {
        ChartTotals total;
        std::array<bool, 35> seen{};
        for (const auto &link : links) {
            if (link.partner || link.row >= index.rows.size()) continue;
            const auto &node = index.rows[link.row];
            if (node.role >= 7) continue;
            const auto *p = affinity(node);
            if (!p) continue;
            auto &used = seen[node.role * 5 + node.level - 1];
            if (used) continue; // Multiple maps or task slots still represent one node.
            used = true;
            ++total.known;
            total.unlocked += p->unlocked;
            total.counted += p->target != 0;
        }
        return total;
    }

    PartyRoster roster;
    struct TornaTeam {
        uint16_t vanguard = 0;   // active fighter CHR_Dr ID (17..25)
        uint16_t rear1 = 0;      // rear guard 1 CHR_Dr ID (17..25)
        uint16_t rear2 = 0;      // rear guard 2 CHR_Dr ID (17..25)
        uint16_t driver = 0;     // team's human driver CHR_Dr ID (17=Lora, 18=Addam, 19=Hugo)
        std::array<uint16_t, 2> blades{};  // team's two Torna Blade CHR_Bl IDs (1127..1132)
        bool operator==(const TornaTeam&) const = default;
    };
    std::array<TornaTeam, 3> torna_teams{};
    std::vector<uint16_t> active_party_drivers;  // ordered active party drivers (Base 1..16, Torna 17..19)
    std::vector<uint16_t> active_party_blades;   // ordered engaged blades (Base CHR_Bl + Common 1197..1422, Torna 1127..1132)
    std::vector<LiveCommonBlade> live_common_blades;
    std::unordered_map<uint16_t, DriverLiveStatus> driver_status;
    std::unordered_map<uint16_t, BladeLiveStatus> blade_status;
    uint8_t unlocked_slots = 1;
    // Keep exact slot assignments separate from gallery aliases (e.g. the Aegis).
    std::array<std::array<uint16_t, 3>, 20> party_slots{};
    bool paired(uint32_t driver, uint32_t blade) const {
        if (!valid || !in_game || !driver || driver >= party_slots.size() || !blade) return false;
        for (auto id : party_slots[driver]) if (id == blade) return true;
        return false;
    }
    std::unordered_map<uint32_t, uint32_t> native_book_kills;
    std::unordered_set<uint32_t> native_book_seen;
    // Native travel menu checks flag type 1, index 0xc7d9 + LandmarkPop row.
    // This is discovery evidence only. The menu still owns travel permission.
    std::array<uint32_t, 129> landmark_flags{};
    // Verified main-campaign read-only shop/economy state (0x299ad0, 0x29e880, 0x2a20f0, 0x35d8a0).
    // Torna uses separate economy/bag layouts and leaves these unknown (-1).
    std::array<uint8_t, 8> dev_levels{};
    uint8_t merc_rank = 0;
    std::array<uint32_t, 64> shop_purchase_masks{};
    std::unordered_set<uint32_t> owned_precious;
    std::unordered_map<uint32_t, uint16_t> owned_pouch;
    std::unordered_map<uint32_t, uint16_t> owned_chips;
    std::map<uint32_t, unsigned> spare_gear; // Only unassigned physical copies.

    int town_dev_level(uint32_t town) const {
        if (!valid || is_torna || town < 1u || town > 7u) return -1;
        return static_cast<int>(dev_levels[town]);
    }
    int merc_group_rank() const {
        if (!valid || is_torna) return -1;
        return static_cast<int>(merc_rank);
    }
    int shop_bought_mask(uint32_t priv_flag) const {
        if (!valid || is_torna || !priv_flag || priv_flag >= shop_purchase_masks.size()) return -1;
        return static_cast<int>(shop_purchase_masks[priv_flag] & 0x7FFFu);
    }
    int shop_slot_bought(uint32_t priv_flag, uint8_t bit) const {
        const int mask = shop_bought_mask(priv_flag);
        if (mask < 0 || bit >= 15u) return -1;
        return (mask >> bit) & 1;
    }
    int precious_owned(uint32_t item_id) const {
        if (!valid || (is_torna && !ira_box_parsed) || item_id < 25001u || item_id > 25543u) return -1;
        return owned_precious.contains(item_id) ? 1 : 0;
    }
    int pouch_owned_count(uint32_t item_id) const {
        if (!valid || (is_torna && !ira_box_parsed) || item_id < 40001u || item_id > 40500u) return -1;
        const auto it = owned_pouch.find(item_id);
        return it == owned_pouch.end() ? 0 : static_cast<int>(it->second);
    }
    int chip_owned_count(uint32_t item_id) const {
        if (!valid || (is_torna && !ira_box_parsed) || item_id < 10001u || item_id > 10100u) return -1;
        const auto it = owned_chips.find(item_id);
        return it == owned_chips.end() ? 0 : static_cast<int>(it->second);
    }

    // Native 2-bit flag bank (0xfdbc4): Mercenaries [34768..35567], Quests [35760..37711],
    // Torna Community HitonowaFlag [60672..60895]; 1-bit bank (0xfbbc4): NpcMeetFlag [54848..55071];
    // 4-bit bank (0x101bc4): Torna Community Level flag 0x28c (0x29b6b0 / 0x29b8a0 / 0x2a4b40).
    static constexpr uint32_t kMercFlagBase = 34768u;
    static constexpr uint32_t kQuestFlagBase = 35760u;
    static constexpr uint32_t kHitoFlagBase = 60672u;
    static constexpr uint32_t kNpcMeetBase = 54848u;
    std::array<uint32_t, 50> merc_flag_words{};
    std::array<uint32_t, 122> quest_flag_words{};
    std::array<uint32_t, 14> hitonowa_words{};
    std::array<uint32_t, 7> npc_meet_words{};
    uint8_t community_level = 0;

    int quest_flag_state(uint32_t flag_id, bool is_merc = false) const {
        if (!valid || !flag_id) return -1;
        if (is_merc) {
            if (is_torna || flag_id < kMercFlagBase) return -1;
            const uint32_t off = flag_id - kMercFlagBase;
            if (off >= merc_flag_words.size() * 16u) return -1;
            return static_cast<int>((merc_flag_words[off / 16u] >> (2u * (off % 16u))) & 3u);
        }
        if (flag_id < kQuestFlagBase) return -1;
        const uint32_t off = flag_id - kQuestFlagBase;
        if (off >= quest_flag_words.size() * 16u) return -1;
        return static_cast<int>((quest_flag_words[off / 16u] >> (2u * (off % 16u))) & 3u);
    }
    int hitonowa_state(uint32_t flag_id) const {
        if (!valid || !is_torna || flag_id < kHitoFlagBase) return -1;
        const uint32_t off = flag_id - kHitoFlagBase;
        if (off >= hitonowa_words.size() * 16u) return -1;
        return static_cast<int>((hitonowa_words[off / 16u] >> (2u * (off % 16u))) & 3u);
    }
    int npc_met_state(uint32_t flag_id) const {
        if (!valid || !is_torna || flag_id < kNpcMeetBase) return -1;
        const uint32_t off = flag_id - kNpcMeetBase;
        if (off >= npc_meet_words.size() * 32u) return -1;
        return static_cast<int>((npc_meet_words[off / 32u] >> (off % 32u)) & 1u);
    }
    int torna_community_level() const {
        if (!valid || !is_torna) return -1;
        return static_cast<int>(community_level);
    }

    bool discovered(uint32_t row) const {
        if (!valid || !in_game || !row || row > 4096) return false;
        const auto bit = (0xc7d9u & 31u) + row;
        return (landmark_flags[bit / 32] >> (bit % 32)) & 1u;
    }

    ProgressSource source() const {
        return !valid ? ProgressSource::Unknown : in_game ? ProgressSource::Live : ProgressSource::TitleSave;
    }

    uint32_t native_kills_for(uint32_t book_id) const {
        if (!valid || !book_id) return 0u;
        auto it = native_book_kills.find(book_id);
        return (it != native_book_kills.end()) ? it->second : 0u;
    }

    bool native_seen_for(uint32_t book_id) const {
        return valid && book_id != 0u && native_book_seen.contains(book_id);
    }

    bool owns_blade(uint32_t blade_id) const {
        if (!valid || blade_id > 0xFFFFu) return false;
        if (owned_blades.contains(static_cast<uint16_t>(blade_id))) return true;
        const uint32_t canon = weapon_transmog::canonical_blade_id(blade_id);
        return canon != blade_id && canon <= 0xFFFFu && owned_blades.contains(static_cast<uint16_t>(canon));
    }

    bool driver_joined(uint32_t driver_id) const {
        return valid && driver_id <= 0xFFFFu && joined_drivers.contains(static_cast<uint16_t>(driver_id));
    }

    bool has_active_party() const {
        return valid && (!active_party_drivers.empty() || !active_party_blades.empty());
    }

    int active_party_rank_driver(uint32_t driver_id) const {
        if (!valid || driver_id > 0xFFFFu) return -1;
        for (size_t i = 0; i < active_party_drivers.size(); ++i) {
            if (active_party_drivers[i] == static_cast<uint16_t>(driver_id)) return static_cast<int>(i);
        }
        return -1;
    }

    int active_party_rank_blade(uint32_t blade_id) const {
        if (!valid || blade_id > 0xFFFFu) return -1;
        const uint16_t raw = static_cast<uint16_t>(blade_id);
        const uint16_t canon = static_cast<uint16_t>(weapon_transmog::canonical_blade_id(blade_id));
        for (size_t i = 0; i < active_party_blades.size(); ++i) {
            if (active_party_blades[i] == raw || active_party_blades[i] == canon) return static_cast<int>(i);
        }
        return -1;
    }

    bool in_active_party_driver(uint32_t driver_id) const { return active_party_rank_driver(driver_id) >= 0; }
    bool in_active_party_blade(uint32_t blade_id) const { return active_party_rank_blade(blade_id) >= 0; }

    bool operator==(const LiveProgressSnapshot& o) const {
        return valid == o.valid &&
               in_game == o.in_game &&
               is_torna == o.is_torna &&
               ira_box_parsed == o.ira_box_parsed &&
               scenario_flag == o.scenario_flag &&
               chapter == o.chapter &&
               ng_plus == o.ng_plus &&
               joined_drivers == o.joined_drivers &&
               owned_blades == o.owned_blades && charts == o.charts &&
               active_party_drivers == o.active_party_drivers &&
               equipment == o.equipment && roster == o.roster && torna_teams == o.torna_teams && party_slots == o.party_slots &&
               active_party_blades == o.active_party_blades &&
               live_common_blades == o.live_common_blades &&
               driver_status == o.driver_status &&
               blade_status == o.blade_status && unlocked_slots == o.unlocked_slots &&
               native_book_kills == o.native_book_kills &&
               native_book_seen == o.native_book_seen &&
               landmark_flags == o.landmark_flags && talk_flags == o.talk_flags &&
               quest_words == o.quest_words && talk_owners == o.talk_owners && talk_bonds == o.talk_bonds && talk_acquired == o.talk_acquired &&
               dev_levels == o.dev_levels && merc_rank == o.merc_rank &&
               shop_purchase_masks == o.shop_purchase_masks &&
               owned_precious == o.owned_precious && owned_pouch == o.owned_pouch &&
               owned_chips == o.owned_chips && spare_gear == o.spare_gear &&
               merc_flag_words == o.merc_flag_words && quest_flag_words == o.quest_flag_words &&
               hitonowa_words == o.hitonowa_words && npc_meet_words == o.npc_meet_words &&
               community_level == o.community_level;
    }
    bool operator!=(const LiveProgressSnapshot& o) const { return !(*this == o); }
};

inline void push_unique_u16(std::vector<uint16_t>& vec, uint16_t id) {
    if (!id) return;
    if (std::find(vec.begin(), vec.end(), id) == vec.end()) vec.push_back(id);
}

inline uint16_t torna_hero_to_blade_id(uint16_t hero_id) {
    return (hero_id >= 20u && hero_id <= 25u) ? static_cast<uint16_t>(1127u + (hero_id - 20u)) : 0u;
}

inline uint16_t torna_blade_to_hero_id(uint16_t blade_id) {
    return (blade_id >= 1127u && blade_id <= 1132u) ? static_cast<uint16_t>(20u + (blade_id - 1127u)) : 0u;
}

inline uint16_t torna_team_driver_for_blade(uint16_t blade_id) {
    switch (blade_id) {
        case 1127u: case 1128u: return 17u;  // Lora: Jin, Haze
        case 1129u: case 1130u: return 18u;  // Addam: Mythra, Minoth
        case 1131u: case 1132u: return 19u;  // Hugo: Brighid, Aegaeon
        default: return 0u;
    }
}

inline std::array<uint16_t, 2> torna_team_blades_for_driver(uint16_t driver_id) {
    switch (driver_id) {
        case 17u: return {1127u, 1128u};
        case 18u: return {1129u, 1130u};
        case 19u: return {1131u, 1132u};
        default:  return {0u, 0u};
    }
}

inline PartyRoster read_party_ira(const uint8_t* base, const uint8_t* ira, size_t ira_sz = kIraSaveExtent) {
    PartyRoster out;
    out.is_torna = true;
    out.unlocked = 2u;
    if (!base || !ira || ira_sz < kIraSaveExtent) {
        out.irregular = true;
        return out;
    }
    auto word = [](const uint8_t* p) {
        uint16_t v = 0;
        std::memcpy(&v, p, 2);
        return v;
    };
    out.scenario = word(base + kBaseOffScenarioFlag);
    const auto* party = base + kBaseOffPartyVanguard;
    for (size_t s = 0; s < out.members.size(); ++s) {
        const auto* row = party + s * kPartySlotStride;
        const uint16_t v = word(row);
        const uint16_t r1 = word(ira + kIraOffPartyRear1 + s * kPartySlotStride);
        const uint16_t r2 = word(ira + kIraOffPartyRear2 + s * kPartySlotStride);
        if (s < 3u) out.control[s] = word(row + 2u);
        uint16_t drv = 0;
        for (uint16_t h : {v, r1, r2}) {
            if (h >= 17u && h <= 19u) {
                drv = h;
                break;
            }
        }
        if (drv) {
            out.members[s] = drv;
            out.torna_vanguards[s] = v;
        } else if (v || r1 || r2) {
            out.irregular = true;
        }
    }
    std::memcpy(&out.leader_kind, party + 0x3c, 4);
    std::memcpy(&out.leader_id, party + 0x40, 4);
    std::memcpy(&out.secondary_kind, party + 0x44, 4);
    std::memcpy(&out.secondary_id, party + 0x48, 4);
    return out;
}

inline void parse_ira_progress(const uint8_t* base, size_t base_sz, const uint8_t* ira, size_t ira_sz,
                               LiveProgressSnapshot& out) {
    if (!base || !ira || base_sz < kBaseOffItemBox + kItemBoxSlotsBytes || ira_sz < kIraSaveExtent) return;
    out.is_torna = true;
    out.ira_box_parsed = true;
    out.unlocked_slots = 2u;

    // 1. Shared ItemBox at base + 0xe98d8 (exact same layout as base game).
    out.owned_precious.clear();
    out.owned_pouch.clear();
    out.owned_chips.clear();
    out.spare_gear.clear();
    for (size_t off = 0; off + kItemSlotStride <= kItemBoxSlotsBytes; off += kItemSlotStride) {
        uint32_t w = 0;
        std::memcpy(&w, base + kBaseOffItemBox + off, 4);
        const uint32_t lid = w & 0x1FFFu;
        const uint32_t cat = (w >> 13u) & 0x3Fu;
        const uint32_t cnt = (w >> 19u) & 0x3FFu;
        if (!lid || !cnt) continue;
        if ((cat == 2u || cat == 3u) && !(w & (1u << 30))) {
            ++out.spare_gear[(cat == 3u ? 17000u : 0u) + lid];
        } else if (cat == 1u && lid <= 100u) {
            const uint32_t id = 10000u + lid;
            out.owned_chips[id] = static_cast<uint16_t>((std::min)(999u, out.owned_chips[id] + cnt));
        } else if (cat == 6u && lid <= 600u) {
            out.owned_precious.insert(25000u + lid);
        } else if (cat == 10u && lid <= 500u) {
            const uint32_t id = 40000u + lid;
            out.owned_pouch[id] = static_cast<uint16_t>((std::min)(999u, out.owned_pouch[id] + cnt));
        }
    }

    // 2. All 9 Torna characters (CHR_Dr 17..25) in ira_save_data (stride 0x0dac).
    out.joined_drivers.clear();
    out.driver_status.clear();
    for (size_t ch = 0; ch < kIraDriverCount; ++ch) {
        const size_t off = ch * kIraDriverStride;
        uint16_t joined = 0, did = 0;
        std::memcpy(&joined, ira + off + 0x20u, 2);
        std::memcpy(&did, ira + off + 0x22u, 2);
        if (!joined || did < 17u || did > 25u) continue;
        out.joined_drivers.insert(did);

        DriverLiveStatus ds{};
        uint16_t lv = 0;
        std::memcpy(&lv, ira + off + 0x94u, 2);
        if (lv >= 1u && lv <= 99u) {
            ds.level = lv;
            std::memcpy(ds.base_stats.data(), ira + off + 0x96u, 12);
        }
        for (size_t br = 0; br < 10u; ++br) {
            const size_t boff = off + 0x30u + br * 10u;
            uint16_t raw_unl = 0;
            std::memcpy(ds.skill_branches[br].skills.data(), ira + boff, 6);
            std::memcpy(&raw_unl, ira + boff + 8u, 2);
            ds.skill_branches[br].unlocked = static_cast<uint8_t>((std::min<uint16_t>)(3u, raw_unl));
        }
        ds.acc_unlocked = (did <= 19u) ? decode_acc_slot_count(ira[off + 0x573u], false) : 0u;
        for (size_t s = 0; s < 3u; ++s) {
            const size_t poff = off + 0x584u + s * 8u;
            float rem = 0.f;
            uint16_t pid = 0;
            std::memcpy(&rem, ira + poff, 4);
            std::memcpy(&pid, ira + poff + 4u, 2);
            ds.pouch[s].unlocked = ira[poff + 6u] != 0;
            if (pid >= 40001u && pid <= 40500u) {
                ds.pouch[s].item_id = pid;
                ds.pouch[s].remaining_sec = (std::isfinite(rem) && rem > 0.f && rem < 100000.f) ? rem : 0.f;
            }
        }
        // Arts & WP (verified retail f_7100296480 / f_7100290db0).
        for (uint8_t wt = 1; wt <= 37; ++wt) {
            const size_t pos = arts::ira_table(did, wt);
            if (!pos || pos + 20u > ira_sz) continue;
            arts::Slots slots{};
            std::memcpy(slots.data(), ira + pos, sizeof slots);
            if (slots == arts::Slots{} || std::any_of(slots.begin(), slots.end(),
                    [](auto id) { return id > 770u; })) continue;
            ds.arts[wt] = slots;
            std::memcpy(&ds.wp[wt], ira + pos + 12u, 4);
        }
        for (uint32_t aid = 1u; aid <= 770u; ++aid) {
            const size_t lpos = arts::ira_level(did, aid);
            if (lpos && lpos < ira_sz) ds.art_levels[aid] = ira[lpos];
        }
        if (did <= 19u) {
            const auto tb = torna_team_blades_for_driver(did);
            ds.blades = {tb[0], tb[1], 0u};
            ds.lead_blade = tb[0];
        }
        out.driver_status[did] = std::move(ds);
    }

    // 3. Torna Blades (1127..1132) in base GfDataBlade table (+0x5a2c).
    out.blade_status.clear();
    for (size_t slot = 0; slot < kBladeSlotCount; ++slot) {
        const size_t off = kBaseOffBladeTable + slot * kBladeSlotStride;
        if (off + kBladeSlotStride > base_sz) break;
        uint16_t acq = 0, bid = 0;
        std::memcpy(&acq, base + off + 0u, 2);
        std::memcpy(&bid, base + off + 6u, 2);
        if (!acq || bid < 1127u || bid > 1132u) continue;
        BladeLiveStatus bs{};
        bs.state = acq;
        bs.duplicate = out.blade_status.contains(bid);
        bs.restricted = base[off + 0x8a0u] != 0;
        bs.element = base[off + 0x823u];
        for (size_t k = 0; k < bs.field_skills.size(); ++k) {
            const auto* skill = base + off + 0xaeu + k * 6u;
            std::memcpy(&bs.field_skills[k].id, skill, 2);
            bs.field_skills[k].level = skill[3];
        }
        std::memcpy(&bs.bonded_driver, base + off + 2u, 2);
        bs.owner_driver = torna_team_driver_for_blade(bid);
        std::memcpy(&bs.wpn_id, base + off + 0x82cu, 2);
        bs.weapon_type = base[off + 0x821u];
        for (size_t i = 0; i < 2u; ++i) {
            const auto* pair = base + off + 0x666u + i * 8u;
            std::memcpy(&bs.preferences.categories[i], pair, 2);
            std::memcpy(&bs.preferences.items[i], pair + 2u, 2);
        }
        out.blade_status[bid] = bs;
    }

    // 4. Equipment (Ira Accessories + Charms for 17..19, Aux Cores for 1127..1132).
    out.equipment.clear();
    if (base_sz >= kBaseOffBladeTable + kBladeSlotCount * kBladeSlotStride) {
        read_ira_equipment(base, ira, ira_sz, out.equipment);
    }
    // Reconcile spare_gear when an equipped copy in a save-edited file lacks ItemBox bit 30.
    std::unordered_map<uint32_t, unsigned> eq_counts;
    for (const auto& es : out.equipment) {
        if (es.item_id) ++eq_counts[es.item_id];
    }
    for (const auto& [iid, cnt] : eq_counts) {
        // Count total copies in ItemBox to ensure spare_gear never exceeds (total - equipped).
        unsigned total = 0;
        for (size_t off = 0; off + kItemSlotStride <= kItemBoxSlotsBytes; off += kItemSlotStride) {
            uint32_t w = 0;
            std::memcpy(&w, base + kBaseOffItemBox + off, 4);
            const uint32_t lid = w & 0x1FFFu, cat = (w >> 13u) & 0x3Fu, q = (w >> 19u) & 0x3FFu;
            if (!lid || !q || (cat != 2u && cat != 3u)) continue;
            const uint32_t id = (cat == 3u ? 17000u : 0u) + lid;
            if (id == iid) ++total;
        }
        const unsigned max_spare = total > cnt ? (total - cnt) : 0u;
        if (auto it = out.spare_gear.find(iid); it != out.spare_gear.end() && it->second > max_spare) {
            it->second = max_spare;
        }
    }

    // 5. Torna 10-slot squad formation (active 0..2 + reserve 3..9: Vanguard @ base+0xe9884, Rear1 @ ira+0x10d04, Rear2 @ ira+0x10d40).
    out.active_party_drivers.clear();
    out.active_party_blades.clear();
    out.party_slots = {};
    out.torna_teams = {};
    out.roster = read_party_ira(base, ira, ira_sz);
    for (size_t s = 0; s < out.roster.members.size(); ++s) {
        uint16_t v = 0, r1 = 0, r2 = 0;
        std::memcpy(&v, base + kBaseOffPartyVanguard + s * kPartySlotStride, 2);
        std::memcpy(&r1, ira + kIraOffPartyRear1 + s * kPartySlotStride, 2);
        std::memcpy(&r2, ira + kIraOffPartyRear2 + s * kPartySlotStride, 2);
        uint16_t drv = 0;
        std::array<uint16_t, 2> squad_blades{};
        size_t bi = 0;
        for (uint16_t h : {v, r1, r2}) {
            if (h >= 17u && h <= 19u) {
                drv = h;
            } else if (const uint16_t bid = torna_hero_to_blade_id(h); bid != 0u) {
                if (bi < 2u) squad_blades[bi++] = bid;
                if (s < 3u) push_unique_u16(out.active_party_blades, bid);
            }
        }
        if (s < 3u) {
            auto& team = out.torna_teams[s];
            team.vanguard = v;
            team.rear1 = r1;
            team.rear2 = r2;
            team.driver = drv;
            team.blades = squad_blades;
            if (drv >= 17u && drv <= 19u) {
                push_unique_u16(out.active_party_drivers, drv);
            }
        }
        if (drv >= 17u && drv <= 19u) {
            out.party_slots[drv] = {squad_blades[0], squad_blades[1], 0u};
            if (auto dit = out.driver_status.find(drv); dit != out.driver_status.end()) {
                dit->second.blades = {squad_blades[0], squad_blades[1], 0u};
                const uint16_t v_bid = torna_hero_to_blade_id(v);
                dit->second.lead_blade = v_bid ? v_bid : squad_blades[0];
            }
        }
    }
}

// Shared layout of mapped GfData and the payload after the disk header.
inline bool parse_base_progress(const uint8_t* base, size_t base_sz, LiveProgressSnapshot& out,
                                ProgressSource source, bool torna = false) {
    out = {};
    if (!base || base_sz <= kBaseOffNgPlus || source == ProgressSource::Unknown) return false;
    uint16_t sc = 0;
    std::memcpy(&sc, base + kBaseOffScenarioFlag, 2);
    out.scenario_flag = sc;
    out.chapter = chapter_from_scenario(sc);
    out.ng_plus = (base[kBaseOffNgPlus] != 0u);
    out.is_torna = torna;
    const auto mercs = torna ? std::array<uint16_t, 18>{} : party_mercs(base);
    if (!torna) out.unlocked_slots = party_slots(base);
    auto flag4 = [&](uint32_t id) -> uint8_t {
        const size_t off = kBaseOffFlags4Bit + static_cast<size_t>(id >> 3u) * 4u;
        if (off + 4u > base_sz) return 0u;
        uint32_t w = 0;
        std::memcpy(&w, base + off, 4);
        return static_cast<uint8_t>((w >> ((id & 7u) * 4u)) & 0xFu);
    };
    {
        constexpr size_t q_off = 0xfdbc4u + (LiveProgressSnapshot::kQuestFlagBase / 16u) * 4u;
        if (q_off + sizeof(out.quest_flag_words) <= base_sz) {
            std::memcpy(out.quest_flag_words.data(), base + q_off, sizeof(out.quest_flag_words));
        }
    }
    if (torna) {
        constexpr size_t h_off = 0xfdbc4u + (LiveProgressSnapshot::kHitoFlagBase / 16u) * 4u;
        constexpr size_t m_off = kBaseOffBookSeenBits + (LiveProgressSnapshot::kNpcMeetBase / 32u) * 4u;
        if (h_off + sizeof(out.hitonowa_words) <= base_sz) {
            std::memcpy(out.hitonowa_words.data(), base + h_off, sizeof(out.hitonowa_words));
        }
        if (m_off + sizeof(out.npc_meet_words) <= base_sz) {
            std::memcpy(out.npc_meet_words.data(), base + m_off, sizeof(out.npc_meet_words));
        }
        out.community_level = flag4(0x28cu);
    }
    if (!torna) {
        constexpr size_t merc_off = 0xfdbc4u + (LiveProgressSnapshot::kMercFlagBase / 16u) * 4u;
        if (merc_off + sizeof(out.merc_flag_words) <= base_sz) {
            std::memcpy(out.merc_flag_words.data(), base + merc_off, sizeof(out.merc_flag_words));
        }
        std::memcpy(out.talk_flags.data(), base + 0xfdbc4u, sizeof(out.talk_flags));
        std::memcpy(out.quest_words.data(), base + 0xfdbc4u + 35840/4, sizeof(out.quest_words));
        for (size_t i=0; i<out.talk_owners.size(); ++i) {
            const auto p=base+kBaseOffBladeTable+i*kBladeSlotStride;
            std::memcpy(&out.talk_acquired[i],p,2);
            std::memcpy(&out.talk_bonds[i],p+2,2);
            std::memcpy(&out.talk_owners[i],p+4,2);
        }
        out.merc_rank = flag4(2u);
        for (uint32_t t = 1u; t <= 7u; ++t) out.dev_levels[t] = flag4(0x27bu + t);
        if (kBaseOffBookKills + out.shop_purchase_masks.size() * 4u <= base_sz) {
            std::memcpy(out.shop_purchase_masks.data(), base + kBaseOffBookKills,
                        out.shop_purchase_masks.size() * 4u);
        }
        if (kBaseOffItemBox + kItemBoxSlotsBytes <= base_sz) {
            for (size_t off = 0; off + kItemSlotStride <= kItemBoxSlotsBytes; off += kItemSlotStride) {
                uint32_t w = 0;
                std::memcpy(&w, base + kBaseOffItemBox + off, 4);
                const uint32_t lid = w & 0x1FFFu;
                const uint32_t cat = (w >> 13u) & 0x3Fu;
                const uint32_t cnt = (w >> 19u) & 0x3FFu;
                if (!lid || !cnt) continue;
                if ((cat == 2 || cat == 3) && !(w & (1u << 30))) {
                    ++out.spare_gear[(cat == 3 ? 17000 : 0) + lid];
                } else if (cat == 1u && lid <= 100u) {
                    const uint32_t id = 10000u + lid;
                    out.owned_chips[id] = static_cast<uint16_t>((std::min)(999u, out.owned_chips[id] + cnt));
                } else if (cat == 6u && lid <= 600u) {
                    out.owned_precious.insert(25000u + lid);
                } else if (cat == 10u && lid <= 500u) {
                    const uint32_t id = 40000u + lid;
                    out.owned_pouch[id] = static_cast<uint16_t>((std::min)(999u, out.owned_pouch[id] + cnt));
                }
            }
        }
    }
    out.in_game = source == ProgressSource::Live;

    for (size_t d = 0; d < kDriverCount; ++d) {
        const size_t off = kBaseOffDrivers + d * kDriverStride;
        if (off + 0x10u > base_sz) break;
        uint16_t joined = 0, did = 0;
        std::memcpy(&joined, base + off + 0x0Cu, 2);
        std::memcpy(&did, base + off + 0x0Eu, 2);
        if (joined != 0u && did >= 1u && did <= 32u) {
            out.joined_drivers.insert(did);
            if (!torna && off + kDriverStride <= base_sz) {
                DriverLiveStatus ds{};
                for (size_t b = 0; b < 3u; ++b) {
                    std::memcpy(&ds.blades[b], base + off + kDriverOffBlades + b * 2u, 2);
                }
                for (size_t br = 0; br < 10u; ++br) {
                    const size_t boff = off + 0x1Cu + br * 10u;
                    uint16_t raw_unl = 0;
                    std::memcpy(ds.skill_branches[br].skills.data(), base + boff, 6);
                    std::memcpy(&raw_unl, base + boff + 8u, 2);
                    ds.skill_branches[br].unlocked = static_cast<uint8_t>((std::min<uint16_t>)(3u, raw_unl));
                }
                ds.acc_unlocked = static_cast<uint8_t>((std::min<uint8_t>)(3u, base[off + 0x55Fu]));
                for (size_t s = 0; s < 3u; ++s) {
                    const size_t poff = off + 0x570u + s * 8u;
                    float rem = 0.f;
                    uint16_t pid = 0;
                    std::memcpy(&rem, base + poff, 4);
                    std::memcpy(&pid, base + poff + 4u, 2);
                    ds.pouch[s].unlocked = base[poff + 6u] != 0;
                    if (pid >= 40001u && pid <= 40500u) {
                        ds.pouch[s].item_id = pid;
                        ds.pouch[s].remaining_sec = (std::isfinite(rem) && rem > 0.f && rem < 100000.f) ? rem : 0.f;
                    }
                }
                if (did == d + 1) {
                    // CHR_Dr growth values, before equipment and combat modifiers.
                    uint16_t level = 0, slot = 0;
                    std::memcpy(&level, base + off + 0x80, 2);
                    if (level && level <= 99) {
                        ds.level = level;
                        std::memcpy(ds.base_stats.data(), base + off + 0x82, 12);
                    }
                    std::memcpy(&slot, base + off + 0x10, 2);
                    if (slot < (did == 1 ? 5 : 3))
                        std::memcpy(&ds.lead_blade, base + off + kDriverOffBlades + 2 * slot, 2);
                    for (uint8_t wt = 1; wt <= 37; ++wt) {
                        const auto pos = arts::table(did, wt);
                        if (!pos || pos + 20 > base_sz) continue;
                        arts::Slots slots{};
                        std::memcpy(slots.data(), base + pos, sizeof slots);
                        if (slots == arts::Slots{} || std::any_of(slots.begin(), slots.end(),
                                [](auto id) { return id > 770; })) continue;
                        ds.arts[wt] = slots;
                        std::memcpy(&ds.wp[wt], base + pos + 12, 4);
                    }
                    std::memcpy(ds.art_levels.data() + 1, base + arts::level(did, 1), 639);
                    const auto extra = arts::level(did, 640);
                    if (extra + 131 <= base_sz)
                        std::memcpy(ds.art_levels.data() + 640, base + extra, 131);
                }
                out.driver_status[did] = std::move(ds);
            }
        }
    }

    for (size_t slot = 0; slot < kBladeSlotCount; ++slot) {
        const size_t off = kBaseOffBladeTable + slot * kBladeSlotStride;
        if (off + 8u > base_sz) break;
        uint16_t acq = 0, bid = 0;
        std::memcpy(&acq, base + off + 0u, 2);
        std::memcpy(&bid, base + off + 6u, 2);
        if (acq != 0u && bid != 0u) {
            out.owned_blades.insert(bid);
            if (!torna && off + kBladeSlotStride <= base_sz) {
                BladeLiveStatus bs{};
                bs.state = acq;
                bs.duplicate = out.blade_status.contains(bid);
                bs.mercenary = std::find(mercs.begin(), mercs.end(), bid) != mercs.end();
                bs.restricted = base[off+0x8a0] != 0;
                bs.element = base[off+0x823];
                for (size_t k = 0; k < bs.field_skills.size(); ++k) {
                    const auto *skill = base + off + 0xae + k * 6;
                    std::memcpy(&bs.field_skills[k].id, skill, 2);
                    bs.field_skills[k].level = skill[3];
                }
                std::memcpy(&bs.bonded_driver, base+off+2, 2);
                if (bid >= 1005 && bid <= 1007) {
                    std::memcpy(&bs.hana_role, base+off+0x68c, 2);
                    std::memcpy(&bs.hana_element, base+off+0x68e, 2);
                }
                std::memcpy(&bs.owner_driver, base + off + 4u, 2);
                std::memcpy(&bs.wpn_id, base + off + 0x82cu, 2);
                bs.weapon_type = base[off + 0x821u];
                // The native discovery routine compares these two pairs, including instance-specific tastes.
                // The following two words in each record are discovery flags, not more IDs.
                for (size_t i = 0; i < 2; ++i) {
                    const auto *pair = base + off + 0x666u + i * 8u;
                    std::memcpy(&bs.preferences.categories[i], pair, 2);
                    std::memcpy(&bs.preferences.items[i], pair + 2, 2);
                }
                out.blade_status[bid] = bs;
            }
            // Common Blade instances live in GfDataBlade slots 196..421 (bid 1197..1422).
            if (!torna && bid >= 1197u && bid <= 1422u && off + kBladeSlotStride <= base_sz) {
                auto read_cstr = [](const uint8_t* p, size_t max_len) -> std::string {
                    size_t n = 0;
                    while (n < max_len && p[n] != 0u) ++n;
                    return std::string(reinterpret_cast<const char*>(p), n);
                };
                std::string m = read_cstr(base + off + 0x70cu, 32u);
                if (m.size() >= 5u && m.rfind("bl/", 0) == 0) {
                    LiveCommonBlade lcb{};
                    lcb.id = bid;
                    std::memcpy(&lcb.owner_driver, base + off + 4u, 2);
                    std::memcpy(&lcb.name_id, base + off + 0x834u, 2);
                    lcb.wpn_type = base[off + 0x821u];
                    lcb.element = base[off + 0x823u];
                    lcb.model = std::move(m);
                    lcb.motion = read_cstr(base + off + 0x734u, 32u);
                    lcb.name = read_cstr(base + off + 0x858u, 64u);
                    out.live_common_blades.push_back(std::move(lcb));
                }
            }
            // Torna uses the same base slots. Unacquired DLC members have
            // prefilled charts too, so keep the acquisition check above.
            if (torna_chart(bid) == torna && off + kBladeSlotStride <= base_sz) {
                const auto chart = read_affinity_chart(base + off, bid);
                if (std::any_of(chart.begin(), chart.end(), [](const auto &p) { return p.goal != 0; })) {
                    auto [it, unique] = out.charts.try_emplace(bid, chart);
                    if (!unique) it->second = {}; // Duplicate identities are ambiguous.
                }
            }
        }
    }

    if (!torna && base_sz >= kBaseOffBladeTable + kBladeSlotCount * kBladeSlotStride)
        read_equipment(base, out.equipment);
    if (!torna) out.roster = read_party(base,base_sz);

    if (!torna && kBaseOffPartyVanguard + 3u * kPartySlotStride <= base_sz) {
        for (size_t s = 0; s < 3u; ++s) {
            uint16_t did = 0;
            std::memcpy(&did, base + kBaseOffPartyVanguard + s * kPartySlotStride, 2);
            if (did < 1u || did > 16u) continue;
            push_unique_u16(out.active_party_drivers, did);
            const size_t boff = kBaseOffDrivers + static_cast<size_t>(did - 1u) * kDriverStride + kDriverOffBlades;
            if (boff + 6u <= base_sz) {
                for (size_t b = 0; b < 3u; ++b) {
                    uint16_t bid = 0;
                    std::memcpy(&bid, base + boff + b * 2u, 2);
                    if (bid < 1001u || bid > 1422u) continue;
                    out.party_slots[did][b] = bid;
                    push_unique_u16(out.active_party_blades, static_cast<uint16_t>(weapon_transmog::canonical_blade_id(bid)));
                    if (did == 1u && bid == 1001u &&
                        (out.chapter >= 3u || out.ng_plus || out.owned_blades.contains(1002u))) {
                        push_unique_u16(out.active_party_blades, 1002u);
                    }
                }
            }
        }
    }

    const size_t kills_end = kBaseOffBookKills + (static_cast<size_t>(kMaxBookId) + kBookKillIndexBias + 1u) * 4u;
    if (kills_end <= base_sz) {
        for (uint32_t bid = 1u; bid <= kMaxBookId; ++bid) {
            uint32_t k = 0;
            std::memcpy(&k, base + kBaseOffBookKills + (static_cast<size_t>(bid) + kBookKillIndexBias) * 4u, 4);
            if (k > 0u && k < 10000000u) {
                out.native_book_kills.emplace(bid, k);
            }
        }
    }

    const uint32_t max_word = (kBookSeenBitBase + kMaxBookId) >> 5u;
    if (kBaseOffBookSeenBits + (static_cast<size_t>(max_word) + 1u) * 4u <= base_sz) {
        for (uint32_t bid = 1u; bid <= kMaxBookId; ++bid) {
            const uint32_t idx = kBookSeenBitBase + bid;
            uint32_t word = 0;
            std::memcpy(&word, base + kBaseOffBookSeenBits + static_cast<size_t>(idx >> 5u) * 4u, 4);
            if ((word >> (idx & 31u)) & 1u) {
                out.native_book_seen.insert(bid);
            }
        }
    }

    out.valid = true;
    return true;
}

// Pure read-only parser for a bf2savefile.sav memory buffer (header + base_save_data @ +0x10).
inline bool parse_bf2_save_codex_progress(const uint8_t* data, size_t size, LiveProgressSnapshot& out) {
    out = {};
    if (!data || size < kSaveFileHeaderBias + kBaseOffNgPlus + 1u) return false;
    uint32_t magic = 0;
    std::memcpy(&magic, data, 4);
    if (magic != kBf2SaveMagic) return false;

    return parse_base_progress(data + kSaveFileHeaderBias, size - kSaveFileHeaderBias,
                               out, ProgressSource::TitleSave);
}

// Read-only stream inspector for a bf2savefile.sav on disk (fallback when on Title Screen).
inline bool inspect_bf2_save_codex_progress(const stdfs::path& file_path, LiveProgressSnapshot& out) {
    out = {};
    std::ifstream in(file_path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff fsize = in.tellg();
    const size_t need = kSaveFileHeaderBias + kBaseOffNgPlus + 1u;
    if (fsize < static_cast<std::streamoff>(need) || fsize > 8 * 1024 * 1024) return false;
    std::vector<uint8_t> buf(static_cast<size_t>(fsize));
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(buf.data()), fsize)) return false;
    return parse_bf2_save_codex_progress(buf.data(), buf.size(), out);
}

// ---- Sidecar Progress File (<save_root>_codex/progress.json) ----

struct MonsterRecord {
    uint32_t kills = 0;
    uint32_t named_kills = 0;
    uint32_t seen = 0;
    uint32_t best_clear_time = 0;  // best Unique Monster clear time from ev+32 (0 = none)

    bool operator==(const MonsterRecord& o) const {
        return kills == o.kills && named_kills == o.named_kills &&
               seen == o.seen && best_clear_time == o.best_clear_time;
    }
};

using TeamLook = std::map<std::string, std::string>;
using LookBook = std::array<TeamLook, 8>;

struct SidecarProgress {
    uint32_t schema_version = 1;
    std::map<uint32_t, MonsterRecord> monsters;  // keyed by CHR_EnArrange config (enemy_id)
    std::vector<std::string> achievements;       // reserved for future achievement system
    std::vector<std::string> wardrobe_unlocks;   // naturally available F1 key=value pairs
    LookBook wardrobe_presets{};

    uint32_t kills_for(uint32_t config_id) const {
        auto it = monsters.find(config_id);
        if (it == monsters.end()) return 0u;
        return (std::max)(it->second.kills, it->second.named_kills);
    }

    bool seen_for(uint32_t config_id) const {
        auto it = monsters.find(config_id);
        if (it == monsters.end()) return false;
        return it->second.seen > 0u || it->second.kills > 0u || it->second.named_kills > 0u;
    }

    uint32_t best_clear_time_for(uint32_t config_id) const {
        auto it = monsters.find(config_id);
        return (it != monsters.end()) ? it->second.best_clear_time : 0u;
    }

    void record_seen(uint32_t enemy_id) {
        if (!enemy_id) return;
        auto& r = monsters[enemy_id];
        if (r.seen == 0u) r.seen = 1u;
    }

    void record_kill(uint32_t enemy_id) {
        if (!enemy_id) return;
        auto& r = monsters[enemy_id];
        ++r.kills;
        if (r.seen == 0u) r.seen = 1u;
    }

    void record_named_kill(uint32_t enemy_id, uint32_t clear_time) {
        if (!enemy_id) return;
        auto& r = monsters[enemy_id];
        ++r.named_kills;
        if (r.seen == 0u) r.seen = 1u;
        if (clear_time > 0u && (r.best_clear_time == 0u || clear_time < r.best_clear_time)) {
            r.best_clear_time = clear_time;
        }
    }
};

// Merges live/sidecar per-config kill counts with historical GfData BookID counts so existing
// long-play saves light up immediately without ever writing back to `.sav`.
inline uint32_t effective_monster_kills(uint32_t config_id, uint32_t book_id,
                                        const SidecarProgress& sidecar,
                                        const LiveProgressSnapshot& prog) {
    const uint32_t sk = sidecar.kills_for(config_id);
    const uint32_t nk = prog.native_kills_for(book_id);
    return (std::max)(sk, nk);
}

inline bool effective_monster_seen(uint32_t config_id, uint32_t book_id,
                                   const SidecarProgress& sidecar,
                                   const LiveProgressSnapshot& prog) {
    return sidecar.seen_for(config_id) || prog.native_seen_for(book_id) ||
           effective_monster_kills(config_id, book_id, sidecar, prog) > 0u;
}

inline std::string format_clear_time(uint32_t raw_sec) {
    if (raw_sec == 0u) return {};
    char buf[48]{};
    const uint32_t h = raw_sec / 3600u;
    const uint32_t m = (raw_sec % 3600u) / 60u;
    const uint32_t s = raw_sec % 60u;
    if (h > 0u) {
        std::snprintf(buf, sizeof buf, "%u:%02u:%02u", h, m, s);
    } else {
        std::snprintf(buf, sizeof buf, "%u:%02u", m, s);
    }
    return buf;
}

// ---- Minimal Self-Contained JSON Serializer & Parser for SidecarProgress ----

inline std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 4);
    for (unsigned char c : in) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c >= 0x20u) out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

inline std::string serialize_sidecar_json(const SidecarProgress& p) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"schema_version\": " << p.schema_version << ",\n";
    os << "  \"monsters\": {\n";
    size_t mi = 0;
    for (const auto& [id, rec] : p.monsters) {
        os << "    \"" << id << "\": {"
           << "\"kills\": " << rec.kills
           << ", \"named_kills\": " << rec.named_kills
           << ", \"seen\": " << rec.seen
           << ", \"best_clear_time\": " << rec.best_clear_time << "}";
        if (++mi < p.monsters.size()) os << ",";
        os << "\n";
    }
    os << "  },\n";

    os << "  \"achievements\": [";
    for (size_t i = 0; i < p.achievements.size(); ++i) {
        if (i) os << ", ";
        os << "\"" << json_escape(p.achievements[i]) << "\"";
    }
    os << "],\n";

    os << "  \"wardrobe_unlocks\": [";
    for (size_t i = 0; i < p.wardrobe_unlocks.size(); ++i) {
        if (i) os << ", ";
        os << "\"" << json_escape(p.wardrobe_unlocks[i]) << "\"";
    }
    os << "],\n  \"wardrobe_presets\": [";
    bool first = true;
    for (const auto& slot : p.wardrobe_presets) {
        if (!first) os << ",";
        first = false;
        os << "\n    {";
        bool sep = false;
        for (const auto& [key, value] : slot) {
            if (sep) os << ", ";
            sep = true;
            os << "\"" << json_escape(key) << "\": \"" << json_escape(value) << "\"";
        }
        os << "}";
    }
    os << "\n  ]\n";
    os << "}\n";
    return os.str();
}

namespace detail {
struct JsonCursor {
    const std::string& s;
    size_t pos = 0;

    void skip_ws() {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    }
    bool consume(char ch) {
        skip_ws();
        if (pos < s.size() && s[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }
    bool parse_string(std::string& out) {
        skip_ws();
        if (pos >= s.size() || s[pos] != '\"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '\"') return true;
            if (c == '\\' && pos < s.size()) {
                char e = s[pos++];
                switch (e) {
                    case '\"': out.push_back('\"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/');  break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    default:   out.push_back(e);    break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parse_u32(uint32_t& out) {
        skip_ws();
        if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) return false;
        uint64_t val = 0;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
            val = val * 10u + static_cast<uint64_t>(s[pos++] - '0');
            if (val > 0xFFFFFFFFull) val = 0xFFFFFFFFull;
        }
        out = static_cast<uint32_t>(val);
        return true;
    }
    bool skip_value() {
        skip_ws();
        if (pos >= s.size()) return false;
        const char c = s[pos];
        if (c == '\"') {
            std::string dummy;
            return parse_string(dummy);
        }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            for (;;) {
                std::string k;
                if (!parse_string(k) || !consume(':') || !skip_value()) return false;
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            for (;;) {
                if (!skip_value()) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        while (pos < s.size() && !std::isspace(static_cast<unsigned char>(s[pos])) &&
               s[pos] != ',' && s[pos] != '}' && s[pos] != ']') {
            ++pos;
        }
        return true;
    }
    bool parse_string_array(std::vector<std::string>& out) {
        out.clear();
        if (!consume('[')) return false;
        if (consume(']')) return true;
        for (;;) {
            std::string v;
            if (!parse_string(v)) return false;
            out.push_back(std::move(v));
            if (consume(']')) return true;
            if (!consume(',')) return false;
        }
    }
    bool parse_monster_record(MonsterRecord& rec) {
        rec = {};
        if (!consume('{')) return false;
        if (consume('}')) return true;
        for (;;) {
            std::string k;
            if (!parse_string(k) || !consume(':')) return false;
            if (k == "kills") {
                if (!parse_u32(rec.kills)) return false;
            } else if (k == "named_kills") {
                if (!parse_u32(rec.named_kills)) return false;
            } else if (k == "seen") {
                if (!parse_u32(rec.seen)) return false;
            } else if (k == "best_clear_time") {
                if (!parse_u32(rec.best_clear_time)) return false;
            } else {
                if (!skip_value()) return false;
            }
            if (consume('}')) return true;
            if (!consume(',')) return false;
        }
    }
};
}  // namespace detail

inline bool parse_sidecar_json(const std::string& text, SidecarProgress& out) {
    out = {};
    detail::JsonCursor cur{text, 0};
    if (!cur.consume('{')) return false;
    if (cur.consume('}')) return true;
    for (;;) {
        std::string key;
        if (!cur.parse_string(key) || !cur.consume(':')) return false;
        if (key == "schema_version") {
            if (!cur.parse_u32(out.schema_version)) return false;
        } else if (key == "monsters") {
            if (!cur.consume('{')) return false;
            if (!cur.consume('}')) {
                for (;;) {
                    std::string id_str;
                    if (!cur.parse_string(id_str) || !cur.consume(':')) return false;
                    MonsterRecord rec{};
                    if (!cur.parse_monster_record(rec)) return false;
                    uint32_t id = 0;
                    bool ok_id = !id_str.empty();
                    for (unsigned char ch : id_str) {
                        if (!std::isdigit(ch)) { ok_id = false; break; }
                        id = id * 10u + static_cast<uint32_t>(ch - '0');
                    }
                    if (ok_id && id > 0u) out.monsters[id] = rec;
                    if (cur.consume('}')) break;
                    if (!cur.consume(',')) return false;
                }
            }
        } else if (key == "achievements") {
            if (!cur.parse_string_array(out.achievements)) return false;
        } else if (key == "wardrobe_unlocks") {
            if (!cur.parse_string_array(out.wardrobe_unlocks)) return false;
        } else if (key == "wardrobe_presets") {
            if (!cur.consume('[')) return false;
            size_t i = 0;
            if (!cur.consume(']')) for (;;) {
                if (i >= out.wardrobe_presets.size() || !cur.consume('{')) return false;
                auto& slot = out.wardrobe_presets[i++];
                if (!cur.consume('}')) for (;;) {
                    std::string k, v;
                    if (!cur.parse_string(k) || !cur.consume(':') || !cur.parse_string(v) ||
                        !slot.emplace(k, v).second) return false;
                    if (cur.consume('}')) break;
                    if (!cur.consume(',')) return false;
                }
                if (cur.consume(']')) break;
                if (!cur.consume(',')) return false;
            }
        } else {
            if (!cur.skip_value()) return false;
        }
        if (cur.consume('}')) return true;
        if (!cur.consume(',')) return false;
    }
}

inline bool load_sidecar_file(const stdfs::path& path, SidecarProgress& out) {
    out = {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse_sidecar_json(ss.str(), out);
}

inline bool write_json_atomic(const stdfs::path& path, const std::string& body) {
    std::error_code ec;
    if (path.has_parent_path()) {
        stdfs::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }
    const stdfs::path tmp = u8_to_path(path_to_u8(path) + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        out.close();
        if (!out) return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        stdfs::remove(tmp, ec);
        return false;
    }
    return true;
#else
    stdfs::rename(tmp, path, ec);
    if (ec) {
        stdfs::remove(tmp, ec);
        return false;
    }
    return true;
#endif
}

inline bool save_sidecar_atomic(const stdfs::path& path, const SidecarProgress& p) {
    return write_json_atomic(path, serialize_sidecar_json(p));
}

// ---- Spoiler-Protection Evaluation Rules (§1182) ----

struct UnlockResult {
    bool unlocked = true;
    std::string reason_cn;
    std::string reason_en;

    const std::string& reason(bool english) const { return english ? reason_en : reason_cn; }
};

inline UnlockResult evaluate_driver_unlock(uint32_t driver_id, bool is_torna_driver,
                                           const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view) return {true, {}, {}};
    if (is_torna_driver || (driver_id >= 17u && driver_id <= 19u)) {
        if (prog.is_torna || (prog.valid && (prog.chapter >= 7u || prog.ng_plus))) {
            return {true, {}, {}};
        }
        return {false,
                "进入《黄金之国伊拉》或本篇推进至第 7 章后解锁",
                "Unlocks in Torna DLC or Chapter 7 of the main story"};
    }
    switch (driver_id) {
        case 1: case 2: case 4: case 7: case 8:
            return {true, {}, {}};
        case 5:  // Vandham
            if (prog.valid && (prog.chapter >= 3u || prog.ng_plus || prog.driver_joined(5u)))
                return {true, {}, {}};
            return {false, "本篇推进至第 3 章后解锁", "Unlocks in Chapter 3"};
        case 6:  // Morag
            if (prog.valid && (prog.chapter >= 4u || prog.ng_plus || prog.driver_joined(6u)))
                return {true, {}, {}};
            return {false, "本篇推进至第 4 章后解锁", "Unlocks in Chapter 4"};
        case 3:  // Zeke
            if (prog.valid && (prog.chapter >= 5u || prog.ng_plus || prog.driver_joined(3u)))
                return {true, {}, {}};
            return {false, "本篇推进至第 5 章后解锁", "Unlocks in Chapter 5"};
        default:
            return {true, {}, {}};
    }
}

inline UnlockResult evaluate_driver_outfit_unlock(uint32_t driver_id, const std::string& model_path,
                                                  const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view) return {true, {}, {}};
    if (driver_id == 1u && model_path == "pc/pc000102") {
        if (prog.valid && (prog.chapter >= 8u || prog.ng_plus)) return {true, {}, {}};
        return {false,
                "本篇推进至第 8 章或二周目后解锁（莱克斯觉醒造型）",
                "Unlocks in Chapter 8 or New Game+ (Master Driver)"};
    }
    return {true, {}, {}};
}

inline UnlockResult evaluate_blade_unlock(uint32_t blade_id, guide::world::BladeGroup group,
                                          const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view) return {true, {}, {}};
    using BG = guide::world::BladeGroup;
    if (group == BG::Common || blade_id == 1001u || blade_id == 1004u || blade_id == 1005u) {
        return {true, {}, {}};
    }
    const bool owned = prog.owns_blade(blade_id);
    if (owned) return {true, {}, {}};

    if (blade_id == 1002u) {  // Mythra
        if (prog.is_torna || (prog.valid && (prog.chapter >= 3u || prog.ng_plus)))
            return {true, {}, {}};
        return {false, "推进至第 3 章、进入伊拉篇或持有该异刃后解锁", "Unlocks in Chapter 3, Torna, or once owned"};
    }
    if (blade_id == 1006u || blade_id == 1008u || blade_id == 1009u) {  // Poppi QT / Brighid / Aegaeon
        if (prog.valid && (prog.chapter >= 4u || prog.ng_plus))
            return {true, {}, {}};
        return {false, "本篇推进至第 4 章或持有该异刃后解锁", "Unlocks in Chapter 4 or once owned"};
    }
    if (blade_id == 1010u) {  // Pandoria
        if (prog.valid && (prog.chapter >= 5u || prog.ng_plus))
            return {true, {}, {}};
        return {false, "本篇推进至第 5 章或持有该异刃后解锁", "Unlocks in Chapter 5 or once owned"};
    }
    if (blade_id == 1014u) {  // Roc
        if (prog.valid && (prog.chapter >= 6u || prog.ng_plus))
            return {true, {}, {}};
        return {false, "本篇推进至第 6 章或持有该异刃后解锁", "Unlocks in Chapter 6 or once owned"};
    }
    if (blade_id == 1011u) {  // Nia (Blade)
        if (prog.valid && (prog.chapter >= 7u || prog.ng_plus))
            return {true, {}, {}};
        return {false, "本篇推进至第 7 章或二周目后解锁", "Unlocks in Chapter 7 or New Game+"};
    }
    if (blade_id == 1003u || blade_id == 1007u) {  // Pneuma / Poppi QTpi
        if (prog.valid && (prog.chapter >= 8u || prog.ng_plus))
            return {true, {}, {}};
        return {false, "本篇推进至第 8 章或二周目后解锁", "Unlocks in Chapter 8 or New Game+"};
    }
    if (group == BG::TornaNg || (blade_id >= 1042u && blade_id <= 1048u)) {
        if (prog.valid && prog.ng_plus) return {true, {}, {}};
        return {false, "二周目（NG+）或同调持有该异刃后解锁", "Unlocks in New Game+ or upon resonating"};
    }
    if (group == BG::TornaVanguard || (blade_id >= 1127u && blade_id <= 1132u)) {
        if (prog.is_torna || (prog.valid && (prog.chapter >= 7u || prog.ng_plus)))
            return {true, {}, {}};
        return {false, "进入《黄金之国伊拉》或本篇推进至第 7 章后解锁", "Unlocks in Torna DLC or Chapter 7"};
    }
    if (group == BG::Rare || group == BG::Dlc) {
        if (prog.valid && prog.ng_plus) return {true, {}, {}};
        return {false, "同调/获得该异刃或进入二周目后解锁", "Unlocks upon resonating or in New Game+"};
    }
    return {true, {}, {}};
}

inline UnlockResult evaluate_blade_outfit_unlock(uint32_t blade_id, const std::string& model_path,
                                                 const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view) return {true, {}, {}};
    if (model_path == "bl/bl000902") {  // Pandoria without glasses
        if (prog.valid && (prog.chapter >= 8u || prog.ng_plus)) return {true, {}, {}};
        return {false, "本篇推进至第 8 章或二周目后解锁（彩歌摘镜造型）", "Unlocks in Chapter 8 or New Game+ (No Glasses)"};
    }
    if (model_path == "bl/bl900001") {  // Herald berserk form
        if (prog.owns_blade(1040u) || (prog.valid && prog.ng_plus)) return {true, {}, {}};
        return {false, "获得异刃「产土」或二周目后解锁（失控真身）", "Unlocks after obtaining Herald or in New Game+"};
    }
    if (model_path == "bl/bl400202") {  // Corvin story variant
        if (prog.owns_blade(1108u) || (prog.valid && prog.ng_plus)) return {true, {}, {}};
        return {false, "获得异刃「十字」或二周目后解锁（剧情造型）", "Unlocks after obtaining Corvin or in New Game+"};
    }
    (void)blade_id;
    return {true, {}, {}};
}

inline UnlockResult evaluate_weapon_unlock(const guide::world::WeaponEntry& we,
                                           const std::vector<guide::world::BladeEntry>& blades,
                                           const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view || !we.is_exclusive || we.exclusive_owner_id == 0u) {
        return {true, {}, {}};
    }
    if (we.owner_is_driver) {
        const bool is_torna = (we.exclusive_owner_id >= 17u && we.exclusive_owner_id <= 19u);
        return evaluate_driver_unlock(we.exclusive_owner_id, is_torna, prog, false);
    }
    guide::world::BladeGroup grp = guide::world::BladeGroup::Story;
    bool found = false;
    for (const auto& b : blades) {
        if (b.id == we.exclusive_owner_id) {
            grp = b.group;
            found = true;
            break;
        }
    }
    if (!found) {
        if (we.exclusive_owner_id >= 1015u && we.exclusive_owner_id <= 1041u) grp = guide::world::BladeGroup::Rare;
        else if (we.exclusive_owner_id >= 1042u && we.exclusive_owner_id <= 1048u) grp = guide::world::BladeGroup::TornaNg;
        else if (we.exclusive_owner_id >= 1127u && we.exclusive_owner_id <= 1132u) grp = guide::world::BladeGroup::TornaVanguard;
        else if (we.exclusive_owner_id >= 1104u && we.exclusive_owner_id <= 1120u) grp = guide::world::BladeGroup::Dlc;
    }
    return evaluate_blade_unlock(we.exclusive_owner_id, grp, prog, false);
}

inline UnlockResult evaluate_monster_unlock(const guide::world::Entry& e,
                                            const SidecarProgress& sidecar,
                                            const LiveProgressSnapshot& prog, bool free_view) {
    if (free_view) return {true, {}, {}};
    if (effective_monster_seen(e.config, e.book, sidecar, prog)) {
        return {true, {}, {}};
    }
    if (prog.valid && prog.ng_plus) {
        return {true, {}, {}};
    }
    if (e.scenarioMin > 0u) {
        const uint32_t req_ch = chapter_from_scenario(static_cast<uint16_t>((std::min)(e.scenarioMin, 65535u)));
        if (!e.torna) {
            const uint32_t cur_sc = (prog.valid && !prog.is_torna) ? static_cast<uint32_t>(prog.scenario_flag) : 0u;
            if (prog.valid && !prog.is_torna) {
                if (e.scenarioMin > cur_sc) {
                    return {false,
                            "推进至第 " + std::to_string(req_ch) + " 章或遭遇/讨伐该怪物后解锁",
                            "Unlocks in Chapter " + std::to_string(req_ch) + " or upon encounter/defeat"};
                }
            } else if (!prog.valid && req_ch > 1u) {
                return {false,
                        "推进至第 " + std::to_string(req_ch) + " 章或遭遇/讨伐该怪物后解锁",
                        "Unlocks in Chapter " + std::to_string(req_ch) + " or upon encounter/defeat"};
            }
        } else if (prog.valid && prog.is_torna && e.scenarioMin > prog.scenario_flag) {
            return {false,
                    "推进《黄金之国伊拉》剧情或遭遇/讨伐该怪物后解锁",
                    "Unlocks further in Torna DLC or upon encounter/defeat"};
        }
    }
    return {true, {}, {}};
}

}  // namespace xc2::codex

#pragma pop_macro("max")
#pragma pop_macro("min")
