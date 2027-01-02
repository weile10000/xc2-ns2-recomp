// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable logic & filesystem engine for the Modern Multi-Slot Save Manager.
// Zero Guest dependencies; zero .sav byte mutations; verified against retail 3.0.1 bf2savefile.sav.
#pragma once

#ifndef _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace xc2::saves::logic {

namespace stdfs = std::filesystem;

constexpr uint32_t kThumbW = 320u;
constexpr uint32_t kThumbH = 180u;
constexpr int kMaxManualSlots = 32;
constexpr int kMaxAutoSlots = 5;
constexpr int kMaxAutoBackups = 15;
constexpr int kMinNativeBackupReserve = 5;
constexpr int kMaxAlvisBackups = 10;
constexpr int kMaxPreRestoreBackups = kMaxAutoBackups;  // legacy alias for tests/callers

inline std::string path_to_u8(const stdfs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline stdfs::path u8_to_path(const std::string& s) {
    return stdfs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

inline stdfs::path slots_root_for(const stdfs::path& save_root) {
    stdfs::path p = save_root;
    if (!p.has_filename()) p = p.parent_path();
    return p.parent_path() / u8_to_path(path_to_u8(p.filename()) + "_slots");
}

inline stdfs::path backups_root_for(const stdfs::path& save_root) {
    stdfs::path p = save_root;
    if (!p.has_filename()) p = p.parent_path();
    return p.parent_path() / u8_to_path(path_to_u8(p.filename()) + "_backups");
}

inline bool is_app_prefix(const std::string& comp) {
    if (comp.size() != 19 || comp.compare(0, 3, "app") != 0) return false;
    return std::all_of(comp.begin() + 3, comp.end(),
                       [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; });
}

inline bool is_transient_name(const std::string& name) {
    auto ends_with = [&](const char* suf) {
        const size_t n = std::strlen(suf);
        return name.size() >= n && name.compare(name.size() - n, n, suf) == 0;
    };
    return name.find(".work.") != std::string::npos ||
           name.find(".journal.") != std::string::npos ||
           ends_with(".commit") ||
           ends_with(".partial") ||
           ends_with(".restore_tmp") ||
           ends_with(".tmp") ||
           name == "thumb.png" ||
           name == "backup_meta.json";
}

// Mirrors nxrt::services::fs::backup::backed_up: only player progress (account / device / device.meta).
inline bool is_backed_up_rel(const std::string& rel) {
    std::string r = rel;
    std::replace(r.begin(), r.end(), '\\', '/');
    const size_t slash = r.find('/');
    if (slash != std::string::npos && is_app_prefix(r.substr(0, slash))) {
        r = r.substr(slash + 1);
    }
    const std::string first = r.substr(0, r.find('/'));
    return first == "account" || first == "device" || first == "device.meta";
}

inline bool is_valid_slot_id(const std::string& id) {
    if (id.empty() || id.size() > 32) return false;
    if (id == "." || id == ".." || id.find("..") != std::string::npos) return false;
    for (unsigned char c : id) {
        if (!(std::isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

inline bool is_stamp_19(const std::string& s) {
    if (s.size() != 19) return false;
    for (size_t i = 0; i < 19; ++i) {
        const char c = s[i];
        if (i == 10) {
            if (c != '_') return false;
        } else if (i == 4 || i == 7 || i == 13 || i == 16) {
            if (c != '-') return false;
        } else if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

inline bool is_backup_folder_name(const std::string& name) {
    if (is_stamp_19(name)) return true;
    if (name.size() > 19 && is_stamp_19(name.substr(0, 19)) && name[19] == '_') {
        return name.find(".partial") == std::string::npos;
    }
    return false;
}

inline bool is_manual_backup_name(const std::string& name) {
    return is_backup_folder_name(name) && name.find("_manual") != std::string::npos;
}

inline bool is_alvis_backup_name(const std::string& name) {
    return is_backup_folder_name(name) && name.find("_alvis") != std::string::npos;
}

inline bool is_pre_restore_backup_name(const std::string& name) {
    return is_backup_folder_name(name) && name.find("_pre_restore") != std::string::npos;
}

inline bool is_native_backup_name(const std::string& name) {
    return is_stamp_19(name);
}

// Unified automatic-backup rotation (Plan A):
// - Keeps total non-manual, non-Alvis backups (native rolling + *_pre_restore) <= max_total (default 15).
// - Reserves up to `min_native_reserve` (default 5) newest native backups so rapid consecutive hot-loads
//   never wipe out cross-day native safety snapshots.
// - Never touches *_manual backups created explicitly by the player or *_alvis rolling backups.
inline std::vector<std::string> auto_backups_to_prune(std::vector<std::string> names,
                                                      int max_total = kMaxAutoBackups,
                                                      int min_native_reserve = kMinNativeBackupReserve) {
    std::vector<std::string> autos;
    for (auto& n : names) {
        if (is_backup_folder_name(n) && !is_manual_backup_name(n) && !is_alvis_backup_name(n)) {
            autos.push_back(std::move(n));
        }
    }
    std::sort(autos.begin(), autos.end(), std::greater<>());
    autos.erase(std::unique(autos.begin(), autos.end()), autos.end());

    const size_t limit = (max_total > 0) ? static_cast<size_t>(max_total) : 0u;
    if (autos.size() <= limit) return {};

    const size_t native_reserve =
        (min_native_reserve > 0) ? (std::min)(static_cast<size_t>(min_native_reserve), limit) : 0u;
    std::vector<bool> keep(autos.size(), false);
    size_t kept = 0;

    // Pass 1: reserve up to `native_reserve` newest native timestamp backups.
    for (size_t i = 0; i < autos.size() && kept < native_reserve; ++i) {
        if (is_native_backup_name(autos[i])) {
            keep[i] = true;
            ++kept;
        }
    }
    // Pass 2: fill remaining quota with newest automatic backups regardless of kind.
    for (size_t i = 0; i < autos.size() && kept < limit; ++i) {
        if (!keep[i]) {
            keep[i] = true;
            ++kept;
        }
    }

    std::vector<std::string> drop;
    for (size_t i = 0; i < autos.size(); ++i) {
        if (!keep[i]) drop.push_back(std::move(autos[i]));
    }
    return drop;
}

inline int prune_auto_backups(const stdfs::path& backup_root,
                              int max_total = kMaxAutoBackups,
                              int min_native_reserve = kMinNativeBackupReserve) {
    std::error_code ec;
    if (!stdfs::is_directory(backup_root, ec)) return 0;
    std::vector<std::string> names;
    for (const auto& ent : stdfs::directory_iterator(backup_root, ec)) {
        std::error_code e2;
        if (!ent.is_directory(e2)) continue;
        names.push_back(path_to_u8(ent.path().filename()));
    }
    int removed = 0;
    for (const auto& old_name : auto_backups_to_prune(std::move(names), max_total, min_native_reserve)) {
        std::error_code e2;
        stdfs::remove_all(backup_root / u8_to_path(old_name), e2);
        if (!e2) ++removed;
    }
    return removed;
}

// Legacy helper kept for backward-compatible unit tests.
inline std::vector<std::string> pre_restore_backups_to_prune(std::vector<std::string> names,
                                                             int max_keep = kMaxPreRestoreBackups) {
    std::vector<std::string> pre;
    for (auto& n : names) {
        if (is_pre_restore_backup_name(n)) pre.push_back(std::move(n));
    }
    std::sort(pre.begin(), pre.end(), std::greater<>());
    pre.erase(std::unique(pre.begin(), pre.end()), pre.end());
    std::vector<std::string> drop;
    const size_t keep = (max_keep > 0) ? static_cast<size_t>(max_keep) : 0u;
    for (size_t i = keep; i < pre.size(); ++i) {
        drop.push_back(std::move(pre[i]));
    }
    return drop;
}

inline int prune_pre_restore_backups(const stdfs::path& backup_root, int max_keep = kMaxPreRestoreBackups) {
    return prune_auto_backups(backup_root, max_keep, kMinNativeBackupReserve);
}

// Dedicated rolling rotation for *_alvis backups: keeps newest `max_keep` (default 10)
// and never touches *_manual, *_pre_restore, or native timestamp backups.
inline std::vector<std::string> alvis_backups_to_prune(std::vector<std::string> names,
                                                       int max_keep = kMaxAlvisBackups) {
    std::vector<std::string> alvis;
    for (auto& n : names) {
        if (is_alvis_backup_name(n)) alvis.push_back(std::move(n));
    }
    std::sort(alvis.begin(), alvis.end(), std::greater<>());
    alvis.erase(std::unique(alvis.begin(), alvis.end()), alvis.end());
    std::vector<std::string> drop;
    const size_t keep = (max_keep > 0) ? static_cast<size_t>(max_keep) : 0u;
    for (size_t i = keep; i < alvis.size(); ++i) {
        drop.push_back(std::move(alvis[i]));
    }
    return drop;
}

inline int prune_alvis_backups(const stdfs::path& backup_root, int max_keep = kMaxAlvisBackups) {
    std::error_code ec;
    if (!stdfs::is_directory(backup_root, ec)) return 0;
    std::vector<std::string> names;
    for (const auto& ent : stdfs::directory_iterator(backup_root, ec)) {
        std::error_code e2;
        if (!ent.is_directory(e2)) continue;
        names.push_back(path_to_u8(ent.path().filename()));
    }
    int removed = 0;
    for (const auto& old_name : alvis_backups_to_prune(std::move(names), max_keep)) {
        std::error_code e2;
        stdfs::remove_all(backup_root / u8_to_path(old_name), e2);
        if (!e2) ++removed;
    }
    return removed;
}

inline stdfs::path find_newest_alvis_backup(const stdfs::path& backup_root) {
    std::error_code ec;
    if (!stdfs::is_directory(backup_root, ec)) return {};
    std::string best;
    for (const auto& ent : stdfs::directory_iterator(backup_root, ec)) {
        std::error_code e2;
        if (!ent.is_directory(e2)) continue;
        const std::string name = path_to_u8(ent.path().filename());
        if (is_alvis_backup_name(name) && name > best) best = name;
    }
    return best.empty() ? stdfs::path{} : (backup_root / u8_to_path(best));
}

inline bool paths_overlap(const stdfs::path& a_in, const stdfs::path& b_in) {
    std::error_code ec1, ec2;
    const stdfs::path a = stdfs::weakly_canonical(a_in, ec1);
    const stdfs::path b = stdfs::weakly_canonical(b_in, ec2);
    if (ec1 || ec2 || a.empty() || b.empty()) return true;  // fail closed
    const auto [ai, bi] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    return ai == a.end() || bi == b.end();
}

// Verified 3.0.1 bf2savefile.sav read-only offsets (file = 16 B header + save_data @ +0x10).
constexpr uint32_t kBf2SaveMagic = 0x0003a15bu;
constexpr size_t kBf2OffGold = 0x000010u;
constexpr size_t kBf2OffMapJumpId = 0x000014u;
constexpr size_t kBf2OffLandmarkId = 0x000038u;
constexpr size_t kBf2OffDriver0Blades = 0x000062u;  // 3x u16 engaged Blade IDs per Driver (0x50 + 0x12)
constexpr size_t kBf2OffDriver0Level = 0x0000d0u;
constexpr size_t kBf2DriverStride = 0x0005a0u;
constexpr size_t kBf2OffPartySlots = 0x0e9894u;
constexpr size_t kBf2PartySlotStride = 6u;
constexpr size_t kBf2OffScenarioFlag = 0x104bd6u;  // u16 scenario flag (base_save_data + 0x104bc6, f_71003504e0)
constexpr size_t kBf2OffPlayTimeSec = 0x1067e4u;
constexpr size_t kBf2OffNgPlus = 0x10ae91u;

// Exact retail 3.0.1 f_71003504e0 formula: chapter = (scenario == 0) ? 1 : (scenario / 1000).
// Base Game uses 1001..10048 (Chapters 1..10); Torna DLC uses 11001..11130 (11 = single episode).
inline uint32_t chapter_from_scenario_flag(uint16_t scenario_flag) {
    if (scenario_flag == 0u) return 1u;
    const uint32_t ch = static_cast<uint32_t>(scenario_flag) / 1000u;
    return (ch >= 1u && ch <= 20u) ? ch : 0u;
}

// Verified CHR_Dr -> /menu/image/face.wilay (8x26, 256x256 BC3) cell index.
inline int driver_face_cell_for(uint16_t driver_id) {
    switch (driver_id) {
        case 1:
        case 11: return 8;   // Rex
        case 2:  return 9;   // Nia
        case 3:
        case 10: return 10;  // Zeke
        case 4:  return 11;  // Tora
        case 5:  return 13;  // Vandham
        case 6:  return 12;  // Morag
        case 7:
        case 9:
        case 12: return 14;  // Jin
        case 8:  return 15;  // Malos
        default: return -1;
    }
}

// Verified Torna CHR_Dr (17..25, IraParam 1..9) -> /menu/image/dlc3_btl_face.wilay (8x2, 256x256 BC3) cell index:
// 17=Lora(0), 18=Addam(1), 19=Hugo(2), 20=Jin(3), 21=Haze(4), 22=Mythra(5), 23=Minoth(6), 24=Brighid(7), 25=Aegaeon(8).
inline int torna_face_cell_for(uint16_t char_id) {
    if (char_id >= 17u && char_id <= 25u) {
        return static_cast<int>(char_id - 17u);
    }
    return -1;
}

struct PartyGroup {
    uint16_t driver_id = 0;               // Base: CHR_Dr 1..16; Torna: Vanguard CHR_Dr 17..25
    std::array<uint16_t, 3> blades = {0, 0, 0};  // Base: up to 3 CHR_Bl; Torna: up to 2 Rear Guards (17..25)
};

struct SavePreview {
    bool has_base = false;
    bool has_torna = false;
    bool base_header_valid = false;
    int64_t base_mtime = 0;
    int64_t torna_mtime = 0;
    uint32_t gold = 0;
    uint32_t map_id = 0;
    uint32_t landmark_id = 0;
    uint32_t chapter = 0;
    uint32_t playtime_sec = 0;
    uint16_t lead_level = 0;
    bool ng_plus = false;
    std::array<uint16_t, 3> party_drivers = {0, 0, 0};
    std::array<uint16_t, 3> party_levels = {0, 0, 0};
    std::array<PartyGroup, 3> party_groups{};
    uint64_t total_bytes = 0;
};

// Resolves whether a backup folder represents a Torna DLC or Base Game save, handling dual-save directories
// deterministically: explicit sidecar metadata wins when valid; otherwise newer mtime breaks ties between both files.
inline bool infer_backup_is_torna(const SavePreview& p, bool has_meta, bool meta_is_torna) {
    if (has_meta) {
        if (meta_is_torna && p.has_torna) return true;
        if (!meta_is_torna && p.has_base) return false;
    }
    if (p.has_torna && !p.has_base) return true;
    if (p.has_base && !p.has_torna) return false;
    if (p.has_base && p.has_torna) return p.torna_mtime > p.base_mtime;
    return false;
}

inline bool parse_bf2_save_header(const uint8_t* data, size_t size, uint32_t* out_gold, uint32_t* out_map_id) {
    if (!data || size < 0x40u) return false;
    uint32_t magic = 0;
    std::memcpy(&magic, data + 0x00, 4);
    if (magic != kBf2SaveMagic) return false;
    uint32_t gold = 0, map_id = 0;
    std::memcpy(&gold, data + kBf2OffGold, 4);
    std::memcpy(&map_id, data + kBf2OffMapJumpId, 4);
    if (gold > 999999999u) return false;
    if (out_gold) *out_gold = gold;
    if (out_map_id) *out_map_id = map_id;
    return true;
}

// Parses full verified metadata from a bf2savefile.sav buffer (handles both 64-byte header-only and full 1.2 MB files).
inline bool parse_bf2_save_full(const uint8_t* data, size_t size, SavePreview* out) {
    if (!out) return false;
    if (!parse_bf2_save_header(data, size, &out->gold, &out->map_id)) return false;
    out->base_header_valid = true;

    if (size >= kBf2OffLandmarkId + 4u) {
        std::memcpy(&out->landmark_id, data + kBf2OffLandmarkId, 4);
    }
    if (size >= kBf2OffScenarioFlag + 2u) {
        uint16_t sc = 0;
        std::memcpy(&sc, data + kBf2OffScenarioFlag, 2);
        out->chapter = chapter_from_scenario_flag(sc);
    }

    auto read_driver_level = [&](uint16_t did) -> uint16_t {
        if (did == 0u || did > 16u) return 0u;
        const size_t off = kBf2OffDriver0Level + static_cast<size_t>(did - 1u) * kBf2DriverStride;
        if (off + 2u > size) return 0u;
        uint16_t lv = 0;
        std::memcpy(&lv, data + off, 2);
        return (lv <= 99u) ? lv : 0u;
    };

    if (size >= kBf2OffPartySlots + 3u * kBf2PartySlotStride) {
        for (size_t s = 0; s < 3u; ++s) {
            uint16_t did = 0;
            std::memcpy(&did, data + kBf2OffPartySlots + s * kBf2PartySlotStride, 2);
            if (did >= 1u && did <= 16u) {
                out->party_drivers[s] = did;
                out->party_levels[s] = read_driver_level(did);
                out->party_groups[s].driver_id = did;
                const size_t boff = kBf2OffDriver0Blades + static_cast<size_t>(did - 1u) * kBf2DriverStride;
                if (boff + 6u <= size) {
                    for (size_t b = 0; b < 3u; ++b) {
                        uint16_t bid = 0;
                        std::memcpy(&bid, data + boff + b * 2u, 2);
                        if (bid >= 1001u && bid <= 1200u) out->party_groups[s].blades[b] = bid;
                    }
                }
            }
        }
    }
    if (out->party_levels[0] > 0u) {
        out->lead_level = out->party_levels[0];
    } else {
        out->lead_level = read_driver_level(1u);  // fallback: Rex
    }

    if (size >= kBf2OffPlayTimeSec + 4u) {
        uint32_t pt = 0;
        std::memcpy(&pt, data + kBf2OffPlayTimeSec, 4);
        if (pt <= 36000000u) out->playtime_sec = pt;
    }
    if (size >= kBf2OffNgPlus + 1u) {
        out->ng_plus = (data[kBf2OffNgPlus] != 0u);
    }
    return true;
}

// Read-only stream inspector for bf2savefile.sav without allocating a full 1.2 MB heap buffer.
inline bool inspect_bf2_save_file(const stdfs::path& file_path, SavePreview* out) {
    if (!out) return false;
    std::ifstream in(file_path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff fsize = in.tellg();
    if (fsize < 0x40) return false;

    auto read_at = [&](size_t off, void* dst, size_t n) -> bool {
        if (off + n > static_cast<size_t>(fsize)) return false;
        in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
        return static_cast<bool>(in.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(n)));
    };

    uint8_t head[0x50] = {};
    if (!read_at(0, head, sizeof head)) return false;
    if (!parse_bf2_save_header(head, sizeof head, &out->gold, &out->map_id)) return false;
    out->base_header_valid = true;

    std::memcpy(&out->landmark_id, head + kBf2OffLandmarkId, 4);
    uint16_t sc = 0;
    if (read_at(kBf2OffScenarioFlag, &sc, 2)) {
        out->chapter = chapter_from_scenario_flag(sc);
    }

    auto read_driver_level = [&](uint16_t did) -> uint16_t {
        if (did == 0u || did > 16u) return 0u;
        uint16_t lv = 0;
        const size_t off = kBf2OffDriver0Level + static_cast<size_t>(did - 1u) * kBf2DriverStride;
        if (!read_at(off, &lv, 2)) return 0u;
        return (lv <= 99u) ? lv : 0u;
    };

    uint8_t pbuf[3 * kBf2PartySlotStride] = {};
    if (read_at(kBf2OffPartySlots, pbuf, sizeof pbuf)) {
        for (size_t s = 0; s < 3u; ++s) {
            uint16_t did = 0;
            std::memcpy(&did, pbuf + s * kBf2PartySlotStride, 2);
            if (did >= 1u && did <= 16u) {
                out->party_drivers[s] = did;
                out->party_levels[s] = read_driver_level(did);
                out->party_groups[s].driver_id = did;
                uint16_t bbuf[3] = {0, 0, 0};
                const size_t boff = kBf2OffDriver0Blades + static_cast<size_t>(did - 1u) * kBf2DriverStride;
                if (read_at(boff, bbuf, sizeof bbuf)) {
                    for (size_t b = 0; b < 3u; ++b) {
                        if (bbuf[b] >= 1001u && bbuf[b] <= 1200u) out->party_groups[s].blades[b] = bbuf[b];
                    }
                }
            }
        }
    }
    out->lead_level = (out->party_levels[0] > 0u) ? out->party_levels[0] : read_driver_level(1u);

    uint32_t pt = 0;
    if (read_at(kBf2OffPlayTimeSec, &pt, 4) && pt <= 36000000u) out->playtime_sec = pt;
    uint8_t ng = 0;
    if (read_at(kBf2OffNgPlus, &ng, 1)) out->ng_plus = (ng != 0u);
    return true;
}

inline SavePreview inspect_save_tree(const stdfs::path& tree_root) {
    SavePreview p{};
    std::error_code ec;
    if (!stdfs::is_directory(tree_root, ec)) return p;
    for (stdfs::recursive_directory_iterator it(tree_root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        const std::string name = path_to_u8(it->path().filename());
        if (is_transient_name(name)) {
            if (it->is_directory(e2)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(e2)) continue;
        std::string rel = path_to_u8(stdfs::relative(it->path(), tree_root, e2));
        if (e2 || !is_backed_up_rel(rel)) continue;

        const uint64_t fsz = it->file_size(e2);
        if (!e2) p.total_bytes += fsz;
        auto file_mtime_ticks = [&]() -> int64_t {
            std::error_code e3;
            const auto ft = stdfs::last_write_time(it->path(), e3);
            return e3 ? 0 : static_cast<int64_t>(ft.time_since_epoch().count());
        };
        if (name == "bf2savefile.sav") {
            p.has_base = true;
            p.base_mtime = file_mtime_ticks();
            inspect_bf2_save_file(it->path(), &p);
        } else if (name == "irasavefile.sav") {
            p.has_torna = true;
            p.torna_mtime = file_mtime_ticks();
        }
    }
    return p;
}

// Center-crops ultrawide/tall captures to 16:9 and box-filters cleanly into dst_w x dst_h RGBA8.
inline bool downsample_rgba8_16x9(const uint8_t* src, uint32_t sw, uint32_t sh,
                                  uint32_t dw, uint32_t dh, std::vector<uint8_t>* out_rgba) {
    if (!src || !out_rgba || sw == 0 || sh == 0 || dw == 0 || dh == 0) return false;

    // Compute centered crop matching dst aspect ratio.
    const double src_aspect = static_cast<double>(sw) / static_cast<double>(sh);
    const double dst_aspect = static_cast<double>(dw) / static_cast<double>(dh);
    uint32_t crop_x = 0, crop_y = 0, crop_w = sw, crop_h = sh;
    if (src_aspect > dst_aspect + 0.01) {
        crop_w = (std::max)(1u, static_cast<uint32_t>(std::lround(static_cast<double>(sh) * dst_aspect)));
        crop_w = (std::min)(crop_w, sw);
        crop_x = (sw - crop_w) / 2u;
    } else if (src_aspect < dst_aspect - 0.01) {
        crop_h = (std::max)(1u, static_cast<uint32_t>(std::lround(static_cast<double>(sw) / dst_aspect)));
        crop_h = (std::min)(crop_h, sh);
        crop_y = (sh - crop_h) / 2u;
    }

    out_rgba->assign(static_cast<size_t>(dw) * dh * 4u, 255u);
    uint8_t* dst = out_rgba->data();

    for (uint32_t y = 0; y < dh; ++y) {
        const uint32_t sy0 = crop_y + static_cast<uint32_t>((static_cast<uint64_t>(y) * crop_h) / dh);
        const uint32_t sy1 = (std::min)(crop_y + crop_h,
                                        (std::max)(sy0 + 1u, crop_y + static_cast<uint32_t>((static_cast<uint64_t>(y + 1u) * crop_h) / dh)));
        for (uint32_t x = 0; x < dw; ++x) {
            const uint32_t sx0 = crop_x + static_cast<uint32_t>((static_cast<uint64_t>(x) * crop_w) / dw);
            const uint32_t sx1 = (std::min)(crop_x + crop_w,
                                            (std::max)(sx0 + 1u, crop_x + static_cast<uint32_t>((static_cast<uint64_t>(x + 1u) * crop_w) / dw)));
            uint64_t r = 0, g = 0, b = 0, cnt = 0;
            for (uint32_t sy = sy0; sy < sy1; ++sy) {
                const uint8_t* row = src + static_cast<size_t>(sy) * sw * 4u;
                for (uint32_t sx = sx0; sx < sx1; ++sx) {
                    const uint8_t* p = row + static_cast<size_t>(sx) * 4u;
                    r += p[0];
                    g += p[1];
                    b += p[2];
                    ++cnt;
                }
            }
            uint8_t* o = dst + (static_cast<size_t>(y) * dw + x) * 4u;
            if (cnt > 0) {
                o[0] = static_cast<uint8_t>(r / cnt);
                o[1] = static_cast<uint8_t>(g / cnt);
                o[2] = static_cast<uint8_t>(b / cnt);
            }
            o[3] = 255u;
        }
    }
    return true;
}

struct RestoreEnv {
    bool field_ready = false;       // field_state().block == None (in-game free exploration)
    bool has_map = false;           // live_map_id != 0
    bool in_battle = false;
    bool in_event = false;
    bool merc_assault = false;
    bool has_commit_or_journal = false;
    bool has_dirty_work_files = false;
    bool on_title_screen = false;
    bool save_task_busy = false;
};

struct RestoreGateResult {
    bool allowed = false;
    bool immediate_load = false;
    const char* reason = "";
};

inline RestoreGateResult evaluate_restore_gate(const RestoreEnv& env) {
    if (env.save_task_busy) return {false, false, "正在执行后台保存任务，请稍候"};
    if (env.has_commit_or_journal) return {false, false, "检测到存档正在提交，请稍候再试"};
    if (env.has_dirty_work_files) return {false, false, "检测到未提交的存档写入缓存，请等待保存完成"};
    // Main Title Screen runs a live scripted background diorama where GfGameEvent::isEvent() is true;
    // permit read-only load whenever the title main menu is ready and disk save state is quiescent.
    if (env.on_title_screen) {
        return {true, true, "标题画面（仅读档模式）：双击或按 [A/Enter] 直接载入存档"};
    }
    if (env.in_battle) return {false, false, "战斗中禁止读取/保存存档"};
    if (env.in_event) return {false, false, "剧情或过场演出中禁止读取/保存存档"};
    if (env.merc_assault) return {false, false, "佣兵团演出中禁止读取/保存存档"};
    if (!env.field_ready || !env.has_map) {
        return {false, false, "当前界面不支持读档（请在主标题画面或自由探索时操作）"};
    }
    return {true, false, "支持新建/覆盖保存、双击无缝载入与一键返回标题"};
}

// Pure gate for triggering a native Guest background save (f_710063cbc0(0x16)).
struct NativeSaveEnv {
    bool field_ready = false;       // field_state().block == None (active, not paused/event/merc, party mgr unlocked)
    bool has_map = false;           // live_map_id != 0
    bool in_battle = false;
    bool in_event = false;
    bool on_title_screen = false;
    bool save_task_busy = false;
};

struct NativeSaveGateResult {
    bool allowed = false;
    const char* reason = "";
};

inline NativeSaveGateResult evaluate_native_save_gate(const NativeSaveEnv& env) {
    if (env.on_title_screen) return {false, "标题画面仅支持读档与管理槽位（无法新建或覆盖存盘）"};
    if (env.save_task_busy) return {false, "后台保存任务进行中，请稍候"};
    if (env.in_battle) return {false, "战斗中无法保存"};
    if (env.in_event) return {false, "剧情/过场中无法保存"};
    if (!env.field_ready || !env.has_map) {
        return {false, "当前场景状态不允许保存（请在自由探索时保存）"};
    }
    return {true, "可直接触发游戏原生保存并写入槽位"};
}

struct ReturnTitleGateResult {
    bool allowed = false;
    const char* reason = "";
};

inline ReturnTitleGateResult evaluate_return_title_gate(const RestoreEnv& env) {
    if (env.on_title_screen) return {false, "当前已在主标题画面"};
    if (env.save_task_busy || env.has_commit_or_journal || env.has_dirty_work_files) {
        return {false, "存档正在写入，请稍候再返回标题"};
    }
    if (env.in_battle) return {false, "战斗中无法返回标题画面"};
    if (env.in_event) return {false, "剧情或过场演出中无法返回标题画面"};
    if (env.merc_assault) return {false, "佣兵团演出中无法返回标题画面"};
    if (!env.field_ready || !env.has_map) {
        return {false, "当前场景状态不允许返回标题画面"};
    }
    return {true, "可安全返回主标题画面"};
}

// Pure Auto-Save configuration & scheduler state machine (Post-Battle / Map-Change / Periodic).
struct AutoSaveConfig {
    bool enabled = true;
    bool on_post_battle = true;
    bool on_map_change = true;
    int periodic_min = 5;  // 0 = disabled, else minutes (1..120)
};

inline int next_autosave_interval_min(int cur_min) {
    if (cur_min <= 0) return 3;
    if (cur_min < 5) return 5;
    if (cur_min < 10) return 10;
    if (cur_min < 15) return 15;
    if (cur_min < 30) return 30;
    return 0;
}

enum class AutoSaveReason : uint8_t {
    None = 0,
    PostBattle = 1,
    MapChange = 2,
    Periodic = 3,
};

inline const char* autosave_reason_label(AutoSaveReason r) {
    switch (r) {
        case AutoSaveReason::PostBattle: return "自动 · 脱战";
        case AutoSaveReason::MapChange:  return "自动 · 切图";
        case AutoSaveReason::Periodic:   return "自动 · 定时";
        default:                         return "自动保存";
    }
}

struct AutoSaveScheduler {
    static constexpr float kMinCooldownSec = 20.0f;
    static constexpr float kPostBattleDelay = 2.0f;
    static constexpr float kMapChangeDelay = 3.0f;
    static constexpr float kRetryBackoffSec = 4.0f;

    AutoSaveConfig cfg{};
    bool initialized = false;
    bool prev_battle = false;
    uint32_t prev_map_id = 0;

    AutoSaveReason pending_reason = AutoSaveReason::None;
    float pending_delay = 0.f;
    float cooldown_remaining = 0.f;   // 0 initially so the first post-battle / map-change saves promptly
    float since_last_save = 0.f;      // active gameplay seconds for periodic interval

    void apply_config(const AutoSaveConfig& c) {
        cfg = c;
        if (cfg.periodic_min < 0) cfg.periodic_min = 0;
        if (cfg.periodic_min > 120) cfg.periodic_min = 120;
        if (!cfg.enabled) {
            pending_reason = AutoSaveReason::None;
            pending_delay = 0.f;
        } else if (pending_reason == AutoSaveReason::PostBattle && !cfg.on_post_battle) {
            pending_reason = AutoSaveReason::None;
            pending_delay = 0.f;
        } else if (pending_reason == AutoSaveReason::MapChange && !cfg.on_map_change) {
            pending_reason = AutoSaveReason::None;
            pending_delay = 0.f;
        }
    }

    void notify_saved() {
        since_last_save = 0.f;
        cooldown_remaining = kMinCooldownSec;
        pending_reason = AutoSaveReason::None;
        pending_delay = 0.f;
    }

    // Re-queues a transiently rejected auto-save trigger with a short backoff instead of silently dropping it.
    void notify_failed(AutoSaveReason reason) {
        if (!cfg.enabled || reason == AutoSaveReason::None) return;
        if (reason == AutoSaveReason::PostBattle && cfg.on_post_battle) {
            pending_reason = AutoSaveReason::PostBattle;
            pending_delay = kRetryBackoffSec;
            cooldown_remaining = 0.f;
        } else if (reason == AutoSaveReason::MapChange && cfg.on_map_change) {
            pending_reason = AutoSaveReason::MapChange;
            pending_delay = kRetryBackoffSec;
            cooldown_remaining = 0.f;
        } else if (reason == AutoSaveReason::Periodic && cfg.periodic_min > 0) {
            const float target = static_cast<float>(cfg.periodic_min) * 60.0f;
            since_last_save = (std::max)(0.f, target - kRetryBackoffSec);
            cooldown_remaining = 0.f;
        }
    }

    // Resets gameplay anchor (called on Title Screen, Hot-Load completion, and Return-to-Title)
    // so landing on a new map is never misclassified as an in-session MapChange.
    void reset_anchor() {
        initialized = false;
        prev_battle = false;
        prev_map_id = 0;
        pending_reason = AutoSaveReason::None;
        pending_delay = 0.f;
        cooldown_remaining = 0.f;
        since_last_save = 0.f;
    }

    // Remaining seconds until the next Periodic auto-save (-1 if disabled, full interval if not yet in-game).
    float periodic_remaining_sec() const {
        if (!cfg.enabled || cfg.periodic_min <= 0) return -1.f;
        const float target = static_cast<float>(cfg.periodic_min) * 60.0f;
        if (!initialized) return target;
        return (std::max)(0.f, target - since_last_save);
    }

    // `on_title_screen`: resets anchor cleanly ONLY when truly back on the Title Screen.
    // Transient map_id == 0 during in-game fast-travel/area loading pauses timers WITHOUT wiping `prev_map_id`,
    // so MapChange is reliably detected once the destination map loads.
    // `allow_dispatch`: false while Quick Hub overlay is open so timers keep advancing with the live game world
    // without snapping a thumbnail of the Hub UI; due saves fire immediately once Hub closes.
    AutoSaveReason update(bool safe_now, bool in_battle, bool on_title_screen, uint32_t map_id, float dt_sec,
                          bool allow_dispatch = true) {
        if (!cfg.enabled) return AutoSaveReason::None;
        if (on_title_screen) {
            reset_anchor();
            return AutoSaveReason::None;
        }
        const float dt = std::clamp(dt_sec, 0.f, 1.0f);

        if (!initialized) {
            if (safe_now && map_id != 0u) {
                initialized = true;
                prev_battle = in_battle;
                prev_map_id = map_id;
            }
            return AutoSaveReason::None;
        }

        if (safe_now || in_battle) {
            since_last_save += dt;
            if (cooldown_remaining > 0.f) {
                cooldown_remaining = (std::max)(0.f, cooldown_remaining - dt);
            }
        }

        // Detect combat exit.
        if (prev_battle && !in_battle && cfg.on_post_battle) {
            pending_reason = AutoSaveReason::PostBattle;
            pending_delay = kPostBattleDelay;
        }
        prev_battle = in_battle;

        // Detect map change (teleport / area transition, even across transient map_id == 0 loading screens).
        if (map_id != 0u && prev_map_id != 0u && map_id != prev_map_id && cfg.on_map_change) {
            pending_reason = AutoSaveReason::MapChange;
            pending_delay = kMapChangeDelay;
        }
        if (map_id != 0u) prev_map_id = map_id;

        if (!safe_now || map_id == 0u || !allow_dispatch) return AutoSaveReason::None;

        if (pending_reason != AutoSaveReason::None) {
            if (pending_delay > 0.f) {
                pending_delay -= dt;
                return AutoSaveReason::None;
            }
            if (cooldown_remaining <= 0.f) {
                const AutoSaveReason r = pending_reason;
                notify_saved();
                return r;
            }
            // Keep high-priority event pending until cooldown expires (cancelled automatically if user saves manually).
            return AutoSaveReason::None;
        }

        if (cfg.periodic_min > 0 && since_last_save >= static_cast<float>(cfg.periodic_min) * 60.0f) {
            notify_saved();
            return AutoSaveReason::Periodic;
        }
        return AutoSaveReason::None;
    }
};

// Pure mouse-wheel list scrolling helper (positive wheel_dy = scroll up toward row 0, negative = scroll down).
// Accumulates fractional precision-touchpad deltas in `*io_accum` and moves 1 row per integer notch.
inline int apply_wheel_scroll(int current_top, float wheel_dy, int visible_rows, int total_rows,
                              float* io_accum = nullptr) {
    if (total_rows <= 0 || visible_rows <= 0 || total_rows <= visible_rows) {
        if (io_accum) *io_accum = 0.f;
        return 0;
    }
    const int max_top = total_rows - visible_rows;
    int top = std::clamp(current_top, 0, max_top);
    float acc = (io_accum ? *io_accum : 0.f) + wheel_dy;
    const int steps = static_cast<int>(std::trunc(acc));
    if (steps != 0) {
        acc -= static_cast<float>(steps);
        top = std::clamp(top - steps, 0, max_top);
        if ((top == 0 && acc > 0.f) || (top == max_top && acc < 0.f)) acc = 0.f;
    }
    if (io_accum) *io_accum = acc;
    return top;
}

// Pure scrollbar rail click/drag mapping: maps pointer Y inside [rail_y, rail_y + rail_h] to scroll_top.
inline int scroll_top_from_rail_y(float mouse_y, float rail_y, float rail_h, int visible_rows, int total_rows) {
    if (total_rows <= 0 || visible_rows <= 0 || total_rows <= visible_rows || rail_h <= 1.f) return 0;
    const int max_top = total_rows - visible_rows;
    const float frac = static_cast<float>(visible_rows) / static_cast<float>(total_rows);
    const float thumb_h = (std::min)(rail_h * 0.9f, (std::max)(26.f, rail_h * frac));
    const float travel = (std::max)(1.f, rail_h - thumb_h);
    const float t = std::clamp((mouse_y - rail_y - thumb_h * 0.5f) / travel, 0.f, 1.f);
    return std::clamp(static_cast<int>(std::lround(t * static_cast<float>(max_top))), 0, max_top);
}

// Fast exact file equality check (used to verify whether an archived irasavefile.sav matches the active disk save).
inline bool files_byte_equal(const stdfs::path& a, const stdfs::path& b) {
    std::error_code ec1, ec2;
    if (!stdfs::is_regular_file(a, ec1) || !stdfs::is_regular_file(b, ec2)) return false;
    const uint64_t sa = stdfs::file_size(a, ec1);
    const uint64_t sb = stdfs::file_size(b, ec2);
    if (ec1 || ec2 || sa == 0 || sa != sb || sa > 4ull * 1024ull * 1024ull) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    if (!fa || !fb) return false;
    char ba[4096], bb[4096];
    while (fa && fb) {
        fa.read(ba, sizeof ba);
        fb.read(bb, sizeof bb);
        const std::streamsize ra = fa.gcount();
        const std::streamsize rb = fb.gcount();
        if (ra != rb) return false;
        if (ra > 0 && std::memcmp(ba, bb, static_cast<size_t>(ra)) != 0) return false;
    }
    return true;
}

// Finds the first file named `target_filename` inside a save tree (excluding transient paths).
inline stdfs::path find_save_file_in_tree(const stdfs::path& tree_root, const std::string& target_filename) {
    std::error_code ec;
    if (!stdfs::is_directory(tree_root, ec)) return {};
    for (stdfs::recursive_directory_iterator it(tree_root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        const std::string name = path_to_u8(it->path().filename());
        if (is_transient_name(name)) {
            if (it->is_directory(e2)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(e2) && name == target_filename) {
            const std::string rel = path_to_u8(stdfs::relative(it->path(), tree_root, e2));
            if (!e2 && is_backed_up_rel(rel)) return it->path();
        }
    }
    return {};
}

// Pure double-click detector for modern save-card list interaction.
struct DoubleClickTracker {
    static constexpr float kWindowSec = 0.42f;
    int last_row = -1;
    float last_time = -10.f;

    bool register_click(int row, float now_sec) {
        const bool is_double = (row >= 0 && row == last_row && (now_sec - last_time) <= kWindowSec);
        if (is_double) {
            last_row = -1;
            last_time = -10.f;
            return true;
        }
        last_row = row;
        last_time = now_sec;
        return false;
    }

    void reset() {
        last_row = -1;
        last_time = -10.f;
    }
};

inline void probe_save_dir_activity(const stdfs::path& save_root, bool* out_commit_or_journal,
                                    bool* out_dirty_work_files) {
    bool commit_or_journal = false;
    bool dirty_work = false;
    std::error_code ec;
    if (stdfs::is_directory(save_root, ec)) {
        for (stdfs::recursive_directory_iterator it(save_root, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            const std::string name = path_to_u8(it->path().filename());
            if (name.find(".journal.") != std::string::npos ||
                (name.size() >= 7 && name.compare(name.size() - 7, 7, ".commit") == 0)) {
                commit_or_journal = true;
            } else if (it->is_directory(e2) && name.find(".work.") != std::string::npos) {
                std::error_code e3;
                for (stdfs::recursive_directory_iterator wit(it->path(), e3), wend; !e3 && wit != wend; wit.increment(e3)) {
                    std::error_code e4;
                    if (wit->is_regular_file(e4)) {
                        dirty_work = true;
                        break;
                    }
                }
                it.disable_recursion_pending();
            }
        }
    }
    if (out_commit_or_journal) *out_commit_or_journal = commit_or_journal;
    if (out_dirty_work_files) *out_dirty_work_files = dirty_work;
}

struct SlotEntry {
    std::string id;             // "slot_01".."slot_32", "autosave_01".."autosave_05", or backup stamp
    std::string label;          // display title
    std::string area_name;      // localized scene/Titan name (e.g. "古拉")
    std::string trigger_reason; // e.g. "自动 · 脱战"
    std::string updated_at;     // "YYYY-MM-DD HH:MM:SS"
    bool occupied = false;
    bool locked = false;        // prevents accidental overwrite/delete
    bool is_autosave = false;
    bool is_torna = false;      // true if saved while in Torna: The Golden Country (isIra() == 1)
    bool is_backup = false;
    bool has_thumb = false;
    SavePreview preview{};
};

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

inline std::string serialize_slots_index_json(const std::vector<SlotEntry>& slots) {
    std::ostringstream oss;
    oss << "{\n  \"version\": 2,\n  \"slots\": [\n";
    bool first = true;
    for (const auto& s : slots) {
        if (!s.occupied || s.is_backup) continue;
        if (!first) oss << ",\n";
        first = false;
        oss << "    {"
            << "\"id\":\"" << json_escape(s.id) << "\","
            << "\"label\":\"" << json_escape(s.label) << "\","
            << "\"area_name\":\"" << json_escape(s.area_name) << "\","
            << "\"trigger_reason\":\"" << json_escape(s.trigger_reason) << "\","
            << "\"updated_at\":\"" << json_escape(s.updated_at) << "\","
            << "\"locked\":" << (s.locked ? "true" : "false") << ","
            << "\"is_autosave\":" << (s.is_autosave ? "true" : "false") << ","
            << "\"is_torna\":" << (s.is_torna ? "true" : "false") << ","
            << "\"chapter\":" << s.preview.chapter << ","
            << "\"playtime_sec\":" << s.preview.playtime_sec << ","
            << "\"lead_level\":" << s.preview.lead_level << ","
            << "\"ng_plus\":" << (s.preview.ng_plus ? "true" : "false") << ","
            << "\"gold\":" << s.preview.gold << ","
            << "\"map_id\":" << s.preview.map_id << ","
            << "\"party\":[";
        bool first_grp = true;
        for (const auto& grp : s.preview.party_groups) {
            if (grp.driver_id == 0u) continue;
            if (!first_grp) oss << ",";
            first_grp = false;
            oss << "[" << grp.driver_id << "," << grp.blades[0] << "," << grp.blades[1] << "," << grp.blades[2] << "]";
        }
        oss << "]}";
    }
    oss << "\n  ]\n}\n";
    return oss.str();
}

struct ParsedSlotMeta {
    std::string id;
    std::string label;
    std::string area_name;
    std::string trigger_reason;
    std::string updated_at;
    bool locked = false;
    bool is_autosave = false;
    bool is_torna = false;
    uint32_t chapter = 0;
    uint32_t playtime_sec = 0;
    uint16_t lead_level = 0;
    bool ng_plus = false;
    uint32_t gold = 0;
    uint32_t map_id = 0;
    bool has_party = false;
    std::array<PartyGroup, 3> party_groups{};
};

inline std::vector<ParsedSlotMeta> parse_slots_index_json(const std::string& json) {
    std::vector<ParsedSlotMeta> out;
    size_t pos = json.find("\"slots\"");
    if (pos == std::string::npos) return out;
    pos = json.find('[', pos);
    if (pos == std::string::npos) return out;
    ++pos;

    auto skip_ws = [&]() {
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    };
    auto read_string = [&](std::string* dst) -> bool {
        skip_ws();
        if (pos >= json.size() || json[pos] != '"') return false;
        ++pos;
        std::string r;
        while (pos < json.size()) {
            const char c = json[pos++];
            if (c == '"') {
                if (dst) *dst = std::move(r);
                return true;
            }
            if (c == '\\' && pos < json.size()) {
                const char e = json[pos++];
                switch (e) {
                    case '"': r.push_back('"'); break;
                    case '\\': r.push_back('\\'); break;
                    case 'n': r.push_back('\n'); break;
                    case 'r': r.push_back('\r'); break;
                    case 't': r.push_back('\t'); break;
                    default: r.push_back(e); break;
                }
            } else {
                r.push_back(c);
            }
        }
        return false;
    };
    auto read_bool = [&](bool* dst) -> bool {
        skip_ws();
        if (json.compare(pos, 4, "true") == 0) {
            pos += 4;
            if (dst) *dst = true;
            return true;
        }
        if (json.compare(pos, 5, "false") == 0) {
            pos += 5;
            if (dst) *dst = false;
            return true;
        }
        return false;
    };
    auto read_uint = [&](uint32_t* dst) -> bool {
        skip_ws();
        if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) return false;
        uint64_t v = 0;
        while (pos < json.size() && std::isdigit(static_cast<unsigned char>(json[pos]))) {
            v = v * 10ull + static_cast<uint64_t>(json[pos++] - '0');
            if (v > 0xFFFFFFFFull) v = 0xFFFFFFFFull;
        }
        if (dst) *dst = static_cast<uint32_t>(v);
        return true;
    };
    auto read_party = [&](std::array<PartyGroup, 3>* dst, bool* has_any) -> bool {
        skip_ws();
        if (pos >= json.size() || json[pos] != '[') return false;
        ++pos;
        size_t gi = 0;
        while (pos < json.size()) {
            skip_ws();
            if (pos >= json.size() || json[pos] == ']') {
                if (pos < json.size()) ++pos;
                break;
            }
            if (json[pos] == ',') {
                ++pos;
                continue;
            }
            if (json[pos] != '[') return false;
            ++pos;
            uint32_t vals[4] = {0, 0, 0, 0};
            size_t vi = 0;
            while (pos < json.size()) {
                skip_ws();
                if (pos >= json.size() || json[pos] == ']') {
                    if (pos < json.size()) ++pos;
                    break;
                }
                if (json[pos] == ',') {
                    ++pos;
                    continue;
                }
                uint32_t v = 0;
                if (!read_uint(&v)) return false;
                if (vi < 4u) vals[vi++] = v;
            }
            if (gi < 3u && vals[0] > 0u) {
                (*dst)[gi].driver_id = static_cast<uint16_t>(vals[0]);
                (*dst)[gi].blades[0] = static_cast<uint16_t>(vals[1]);
                (*dst)[gi].blades[1] = static_cast<uint16_t>(vals[2]);
                (*dst)[gi].blades[2] = static_cast<uint16_t>(vals[3]);
                ++gi;
                if (has_any) *has_any = true;
            }
        }
        return true;
    };
    auto skip_value = [&]() {
        skip_ws();
        if (pos >= json.size()) return;
        if (json[pos] == '"') {
            read_string(nullptr);
            return;
        }
        int depth = 0;
        while (pos < json.size()) {
            const char c = json[pos];
            if (c == '"') {
                read_string(nullptr);
                continue;
            }
            if (c == '{' || c == '[') {
                ++depth;
                ++pos;
            } else if (c == '}' || c == ']') {
                if (depth == 0) break;
                --depth;
                ++pos;
            } else if (c == ',' && depth == 0) {
                break;
            } else {
                ++pos;
            }
        }
    };

    while (pos < json.size()) {
        skip_ws();
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] == ',') {
            ++pos;
            continue;
        }
        if (json[pos] != '{') break;
        ++pos;
        ParsedSlotMeta m{};
        while (pos < json.size()) {
            skip_ws();
            if (pos >= json.size() || json[pos] == '}') {
                if (pos < json.size()) ++pos;
                break;
            }
            if (json[pos] == ',') {
                ++pos;
                continue;
            }
            std::string key;
            if (!read_string(&key)) break;
            skip_ws();
            if (pos >= json.size() || json[pos] != ':') break;
            ++pos;
            if (key == "id") read_string(&m.id);
            else if (key == "label") read_string(&m.label);
            else if (key == "area_name") read_string(&m.area_name);
            else if (key == "trigger_reason") read_string(&m.trigger_reason);
            else if (key == "updated_at") read_string(&m.updated_at);
            else if (key == "locked") { if (!read_bool(&m.locked)) skip_value(); }
            else if (key == "is_autosave") { if (!read_bool(&m.is_autosave)) skip_value(); }
            else if (key == "is_torna") { if (!read_bool(&m.is_torna)) skip_value(); }
            else if (key == "chapter") { if (!read_uint(&m.chapter)) skip_value(); }
            else if (key == "playtime_sec") { if (!read_uint(&m.playtime_sec)) skip_value(); }
            else if (key == "lead_level") { uint32_t lv = 0; if (read_uint(&lv)) m.lead_level = static_cast<uint16_t>(lv); else skip_value(); }
            else if (key == "ng_plus") { if (!read_bool(&m.ng_plus)) skip_value(); }
            else if (key == "gold") { if (!read_uint(&m.gold)) skip_value(); }
            else if (key == "map_id") { if (!read_uint(&m.map_id)) skip_value(); }
            else if (key == "party") { if (!read_party(&m.party_groups, &m.has_party)) skip_value(); }
            else skip_value();
        }
        if (is_valid_slot_id(m.id)) out.push_back(std::move(m));
    }
    return out;
}

// Sidecar metadata for backup folders (`backup_meta.json`, ignored during restore via is_transient_name).
// Reuses ParsedSlotMeta format inside a single-element `"slots": [ ... ]` wrapper for zero parser duplication.
inline bool write_backup_meta_file(const stdfs::path& backup_dir, const SlotEntry& meta) {
    SlotEntry tmp_entry = meta;
    if (tmp_entry.id.empty() || !is_valid_slot_id(tmp_entry.id)) tmp_entry.id = "backup_meta";
    tmp_entry.occupied = true;
    tmp_entry.is_backup = false;
    const std::string body = serialize_slots_index_json({tmp_entry});
    std::ofstream out(backup_dir / "backup_meta.json", std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    return static_cast<bool>(out);
}

inline bool read_backup_meta_file(const stdfs::path& backup_dir, ParsedSlotMeta* out_meta) {
    if (!out_meta) return false;
    std::ifstream in(backup_dir / "backup_meta.json", std::ios::binary);
    if (!in) return false;
    std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = parse_slots_index_json(json);
    if (parsed.empty()) return false;
    *out_meta = std::move(parsed[0]);
    return true;
}

inline bool copy_filtered_save_tree(const stdfs::path& src_tree, const stdfs::path& dst_tree,
                                    std::string* out_err = nullptr) {
    std::error_code ec;
    if (!stdfs::is_directory(src_tree, ec)) {
        if (out_err) *out_err = "源存档目录不存在";
        return false;
    }
    int copied_files = 0;
    for (stdfs::recursive_directory_iterator it(src_tree, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        std::string rel = path_to_u8(stdfs::relative(it->path(), src_tree, e2));
        if (e2) {
            if (out_err) *out_err = e2.message();
            return false;
        }
        std::replace(rel.begin(), rel.end(), '\\', '/');
        const bool is_dir = it->is_directory(e2);
        const std::string name = path_to_u8(it->path().filename());
        const bool app_dir = is_dir && it.depth() == 0 && is_app_prefix(name);
        if (is_transient_name(name) || (!app_dir && !is_backed_up_rel(rel))) {
            if (is_dir) it.disable_recursion_pending();
            continue;
        }
        const stdfs::path out_path = dst_tree / u8_to_path(rel);
        if (is_dir) {
            stdfs::create_directories(out_path, ec);
        } else if (it->is_regular_file(e2)) {
            stdfs::create_directories(out_path.parent_path(), ec);
            if (!ec) stdfs::copy_file(it->path(), out_path, stdfs::copy_options::overwrite_existing, ec);
            if (!ec) ++copied_files;
        }
        if (ec) {
            if (out_err) *out_err = ec.message();
            return false;
        }
    }
    if (copied_files == 0) {
        if (out_err) *out_err = "未找到可备份的玩家存档文件";
        return false;
    }
    return true;
}

inline bool save_tree_matches(const stdfs::path& a_root, const stdfs::path& b_root) {
    auto collect = [](const stdfs::path& root, std::vector<std::pair<std::string, uintmax_t>>& out) -> bool {
        out.clear();
        std::error_code ec;
        if (!stdfs::is_directory(root, ec)) return false;
        for (stdfs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            std::string rel = path_to_u8(stdfs::relative(it->path(), root, e2));
            if (e2) return false;
            std::replace(rel.begin(), rel.end(), '\\', '/');
            const bool is_dir = it->is_directory(e2);
            const std::string name = path_to_u8(it->path().filename());
            const bool app_dir = is_dir && it.depth() == 0 && is_app_prefix(name);
            if (is_transient_name(name) || (!app_dir && !is_backed_up_rel(rel))) {
                if (is_dir) it.disable_recursion_pending();
                continue;
            }
            if (!is_dir && it->is_regular_file(e2)) {
                const auto sz = it->file_size(e2);
                if (e2) return false;
                out.emplace_back(std::move(rel), sz);
            }
        }
        if (ec || out.empty()) return false;
        std::sort(out.begin(), out.end());
        return true;
    };
    std::vector<std::pair<std::string, uintmax_t>> fa, fb;
    if (!collect(a_root, fa) || !collect(b_root, fb) || fa != fb) return false;
    std::vector<char> ba(65536), bb(65536);
    for (const auto& [rel, sz] : fa) {
        std::ifstream ia(a_root / u8_to_path(rel), std::ios::binary);
        std::ifstream ib(b_root / u8_to_path(rel), std::ios::binary);
        if (!ia || !ib) return false;
        uintmax_t rem = sz;
        while (rem > 0) {
            const auto chunk = static_cast<std::streamsize>((std::min<uintmax_t>)(rem, ba.size()));
            ia.read(ba.data(), chunk);
            ib.read(bb.data(), chunk);
            if (ia.gcount() != chunk || ib.gcount() != chunk) return false;
            if (std::memcmp(ba.data(), bb.data(), static_cast<size_t>(chunk)) != 0) return false;
            rem -= static_cast<uintmax_t>(chunk);
        }
    }
    return true;
}

inline bool snapshot_save_tree_atomic(const stdfs::path& src_save_root, const stdfs::path& dst_final_dir,
                                      std::string* out_err = nullptr) {
    if (paths_overlap(src_save_root, dst_final_dir)) {
        if (out_err) *out_err = "目标目录与存档目录重叠，已拒绝操作";
        return false;
    }
    std::error_code ec;
    stdfs::create_directories(dst_final_dir.parent_path(), ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        return false;
    }
    const stdfs::path partial = u8_to_path(path_to_u8(dst_final_dir) + ".partial");
    const stdfs::path old_bak = u8_to_path(path_to_u8(dst_final_dir) + ".old_tmp");
    stdfs::remove_all(partial, ec);
    stdfs::remove_all(old_bak, ec);
    ec.clear();
    stdfs::create_directories(partial, ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        return false;
    }
    if (!copy_filtered_save_tree(src_save_root, partial, out_err)) {
        stdfs::remove_all(partial, ec);
        return false;
    }
    const bool had_existing = stdfs::exists(dst_final_dir, ec);
    if (had_existing) {
        stdfs::rename(dst_final_dir, old_bak, ec);
        if (ec) {
            if (out_err) *out_err = ec.message();
            stdfs::remove_all(partial, ec);
            return false;
        }
    }
    stdfs::rename(partial, dst_final_dir, ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        std::error_code e2;
        if (had_existing) stdfs::rename(old_bak, dst_final_dir, e2);
        stdfs::remove_all(partial, e2);
        return false;
    }
    if (had_existing) {
        stdfs::remove_all(old_bak, ec);
    }
    return true;
}

inline bool atomic_replace_file(const stdfs::path& src_file, const stdfs::path& dst_file,
                                std::string* out_err = nullptr) {
    std::error_code ec;
    stdfs::create_directories(dst_file.parent_path(), ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        return false;
    }
    const stdfs::path tmp = u8_to_path(path_to_u8(dst_file) + ".restore_tmp");
    stdfs::copy_file(src_file, tmp, stdfs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        return false;
    }
#ifdef _WIN32
    if (!::MoveFileExW(tmp.c_str(), dst_file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = ::GetLastError();
        std::error_code e2;
        stdfs::remove(tmp, e2);
        if (out_err) *out_err = "MoveFileExW failed (" + std::to_string(err) + ")";
        return false;
    }
#else
    stdfs::rename(tmp, dst_file, ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        std::error_code e2;
        stdfs::remove(tmp, e2);
        return false;
    }
#endif
    return true;
}

inline bool restore_save_tree_safe(const stdfs::path& src_slot_dir, const stdfs::path& active_save_root,
                                   const stdfs::path& backup_root, const std::string& safety_stamp,
                                   std::string* out_safety_name = nullptr, std::string* out_err = nullptr,
                                   const SlotEntry* opt_safety_meta = nullptr) {
    if (paths_overlap(src_slot_dir, active_save_root) || paths_overlap(backup_root, active_save_root)) {
        if (out_err) *out_err = "目录路径重叠，已拒绝恢复";
        return false;
    }
    std::error_code ec;
    if (!stdfs::is_directory(src_slot_dir, ec)) {
        if (out_err) *out_err = "源槽位目录不存在";
        return false;
    }
    bool commit_busy = false, dirty_work = false;
    probe_save_dir_activity(active_save_root, &commit_busy, &dirty_work);
    if (commit_busy || dirty_work) {
        if (out_err) *out_err = commit_busy ? "游戏正在提交存档，请稍候再试" : "检测到未提交的写入缓存，已拒绝恢复";
        return false;
    }

    const SavePreview active_prev = inspect_save_tree(active_save_root);
    if (active_prev.total_bytes > 0) {
        std::string safety_name = safety_stamp + "_pre_restore";
        stdfs::path safety_dir = backup_root / u8_to_path(safety_name);
        int suffix = 1;
        while (stdfs::exists(safety_dir, ec) && suffix < 100) {
            safety_name = safety_stamp + "_pre_restore_" + std::to_string(suffix++);
            safety_dir = backup_root / u8_to_path(safety_name);
        }
        std::string bak_err;
        if (!snapshot_save_tree_atomic(active_save_root, safety_dir, &bak_err)) {
            if (out_err) *out_err = "恢复前安全备份失败，已中止恢复: " + bak_err;
            return false;
        }
        if (opt_safety_meta) {
            write_backup_meta_file(safety_dir, *opt_safety_meta);
        }
        prune_auto_backups(backup_root, kMaxAutoBackups, kMinNativeBackupReserve);
        if (out_safety_name) *out_safety_name = safety_name;
    }

    int restored_files = 0;
    for (stdfs::recursive_directory_iterator it(src_slot_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        std::string rel = path_to_u8(stdfs::relative(it->path(), src_slot_dir, e2));
        if (e2) {
            if (out_err) *out_err = e2.message();
            return false;
        }
        std::replace(rel.begin(), rel.end(), '\\', '/');
        const bool is_dir = it->is_directory(e2);
        const std::string name = path_to_u8(it->path().filename());
        const bool app_dir = is_dir && it.depth() == 0 && is_app_prefix(name);
        if (is_transient_name(name) || (!app_dir && !is_backed_up_rel(rel))) {
            if (is_dir) it.disable_recursion_pending();
            continue;
        }
        const stdfs::path dst = active_save_root / u8_to_path(rel);
        if (is_dir) {
            stdfs::create_directories(dst, ec);
            if (ec) {
                if (out_err) *out_err = ec.message();
                return false;
            }
        } else if (it->is_regular_file(e2)) {
            if (!atomic_replace_file(it->path(), dst, out_err)) {
                return false;
            }
            ++restored_files;
        }
    }
    if (restored_files == 0) {
        if (out_err) *out_err = "源槽位中未找到可恢复的存档文件";
        return false;
    }
    return true;
}

inline std::string format_playtime_hm(uint32_t seconds) {
    const uint32_t hrs = seconds / 3600u;
    const uint32_t mins = (seconds % 3600u) / 60u;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%u:%02u", hrs, mins);
    return buf;
}

// Official CN chapter titles verified from bf2.arh /bdat/cn/common_ms.bdat (menu_ev_theater_ms[518..527, 540]).
// Torna DLC (黄金之国伊拉) uses scenario flags 11001..11130 as a single continuous story with no numbered chapters.
inline std::string format_chapter_zh(uint32_t chapter, bool ng_plus, bool torna_only) {
    if (torna_only) {
        return ng_plus ? "黄金之国伊拉 · 二周目" : "黄金之国伊拉";
    }
    static constexpr const char* kChapterNames[11] = {
        nullptr,
        "第 1 章 · 相遇",
        "第 2 章 · 机械人偶",
        "第 3 章 · 战争",
        "第 4 章 · 天之圣杯",
        "第 5 章 · 枷锁",
        "第 6 章 · 伤痕",
        "第 7 章 · 崭新的利剑",
        "第 8 章 · 世界树",
        "第 9 章 · 雨",
        "最终章 · 于是少年遇到了少女",
    };
    std::string out;
    if (chapter >= 1u && chapter <= 10u) {
        out = kChapterNames[chapter];
    } else if (chapter > 10u) {
        out = "通关后";
    } else {
        out = "本篇";
    }
    if (ng_plus) out += " · 二周目";
    return out;
}

inline std::string format_bytes_short(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ull * 1024ull) {
        std::snprintf(buf, sizeof buf, "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::snprintf(buf, sizeof buf, "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

inline std::string format_stamp_pretty(const std::string& stamp) {
    if (stamp.size() < 19 || !is_stamp_19(stamp.substr(0, 19))) return stamp;
    std::string pretty = stamp.substr(0, 10) + " " + stamp.substr(11, 8);
    pretty[13] = ':';
    pretty[16] = ':';
    if (stamp.find("_pre_restore") != std::string::npos) {
        pretty += " [载入前备份]";
    } else if (stamp.find("_alvis") != std::string::npos) {
        pretty += " [Alvis 备份]";
    } else if (stamp.find("_manual") != std::string::npos) {
        pretty += " [手动备份]";
    } else if (stamp.size() == 19) {
        pretty += " [原生备份]";
    }
    return pretty;
}

}  // namespace xc2::saves::logic
