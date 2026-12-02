// SPDX-License-Identifier: GPL-3.0-or-later
// Save backups; see save_backup.h.
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include "save_backup.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>

#include "nxrt/config.h"
#include "nxrt/log.h"

namespace stdfs = std::filesystem;

namespace nxrt::services::fs::backup {

namespace {

constexpr const char* kPartial = ".partial";
constexpr const char* kReadme = "HOW TO RESTORE.txt";

std::string to_u8(const stdfs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool same_bytes(const stdfs::path& a, const stdfs::path& b) {
    std::error_code ec;
    const auto sa = stdfs::file_size(a, ec);
    if (ec) return false;
    const auto sb = stdfs::file_size(b, ec);
    if (ec || sa != sb) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    if (!fa || !fb) return false;
    std::vector<char> x(1 << 16), y(1 << 16);
    for (;;) {
        fa.read(x.data(), static_cast<std::streamsize>(x.size()));
        fb.read(y.data(), static_cast<std::streamsize>(y.size()));
        const auto n = fa.gcount();
        if (n != fb.gcount()) return false;
        if (n == 0) return true;
        if (std::memcmp(x.data(), y.data(), static_cast<size_t>(n)) != 0) return false;
    }
}

// True when the commit changes or removes a committed file.
bool save_changes(const stdfs::path& committed, const stdfs::path& work, const std::vector<std::string>& changed,
                  const std::vector<std::string>& deleted) {
    std::error_code ec;
    for (const std::string& rel : deleted)
        if (stdfs::exists(committed / stdfs::u8path(rel), ec)) return true;
    for (const std::string& rel : changed) {
        const stdfs::path old = committed / stdfs::u8path(rel);
        if (stdfs::is_regular_file(old, ec) && !same_bytes(old, work / stdfs::u8path(rel))) return true;
    }
    return false;
}

std::string stamp_of(const SYSTEMTIME& t) {
    char b[32];
    std::snprintf(b, sizeof b, "%04u-%02u-%02u_%02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}

// Local time of the newest committed file: when this save was made. Now when that cannot be read.
std::string save_stamp(const stdfs::path& committed) {
    std::error_code ec;
    FILETIME newest{};
    for (stdfs::recursive_directory_iterator it(committed, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&a.ftLastWriteTime, &newest) > 0)
            newest = a.ftLastWriteTime;
    }
    SYSTEMTIME utc{}, local{};
    if ((newest.dwLowDateTime || newest.dwHighDateTime) && FileTimeToSystemTime(&newest, &utc) &&
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        return stamp_of(local);
    GetLocalTime(&local);
    return stamp_of(local);
}

void write_readme(const stdfs::path& backup_root, const stdfs::path& save_root) {
    std::error_code ec;
    const stdfs::path p = backup_root / kReadme;
    if (stdfs::exists(p, ec)) return;
    std::ofstream f(p, std::ios::binary);
    f << "Each folder here is one complete copy of your save folder, named by the date and time that save was made.\r\n"
         "The newest save is not here: it is the one the game uses now.\r\n\r\n"
         "To go back to one of them:\r\n"
         "  1. Close the game.\r\n"
         "  2. Open the folder with the date and time you want.\r\n"
         "  3. Copy EVERYTHING inside it into the save folder below, and replace the files when asked:\r\n"
         "     "
      << to_u8(save_root)
      << "\r\n"
         "Copy the contents of one dated folder only. Do not mix files from different folders.\r\n";
}

bool transient(const std::string& name) {
    return name.find(".work.") != std::string::npos || name.find(".journal.") != std::string::npos ||
           (name.size() >= 7 && name.compare(name.size() - 7, 7, ".commit") == 0);
}

bool is_app_prefix(const std::string& comp) {
    if (comp.size() != 19 || comp.compare(0, 3, "app") != 0) return false;
    return std::all_of(comp.begin() + 3, comp.end(), [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; });
}

// Copies the backed-up part of the save folder into `dst`.
bool copy_save_tree(const stdfs::path& save_root, const stdfs::path& dst, std::error_code& ec) {
    stdfs::recursive_directory_iterator it(save_root, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        std::string rel = to_u8(stdfs::relative(it->path(), save_root, e2));
        if (e2) {
            ec = e2;
            return false;
        }
        std::replace(rel.begin(), rel.end(), '\\', '/');
        const bool dir = it->is_directory(e2);
        const std::string name = to_u8(it->path().filename());
        const bool app_dir = dir && it.depth() == 0 && is_app_prefix(name);
        if (transient(name) || (!app_dir && !backed_up(rel))) {
            if (dir) it.disable_recursion_pending();
            continue;
        }
        const stdfs::path out = dst / stdfs::u8path(rel);
        if (dir) {
            stdfs::create_directories(out, ec);
        } else if (it->is_regular_file(e2)) {
            stdfs::create_directories(out.parent_path(), ec);
            if (!ec) stdfs::copy_file(it->path(), out, stdfs::copy_options::none, ec);
        }
        if (ec) return false;
    }
    return !ec;
}

void prune(const stdfs::path& backup_dir, const Policy& policy) {
    std::error_code ec;
    std::vector<std::string> stamps;
    for (stdfs::directory_iterator it(backup_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        const std::string name = to_u8(it->path().filename());
        if (is_stamp(name)) stamps.push_back(name);
    }
    for (const std::string& s : stamps_to_prune(stamps, policy)) {
        std::error_code e2;
        stdfs::remove_all(backup_dir / stdfs::u8path(s), e2);
    }
}

}  // namespace

stdfs::path backup_root_for(const stdfs::path& save_root) {
    stdfs::path p = save_root;
    if (!p.has_filename()) p = p.parent_path();
    return p.parent_path() / stdfs::u8path(to_u8(p.filename()) + "_backups");
}

bool backed_up(const std::string& rel) {
    std::string r = rel;
    const size_t slash = r.find('/');
    if (slash != std::string::npos && is_app_prefix(r.substr(0, slash))) r = r.substr(slash + 1);
    const std::string first = r.substr(0, r.find('/'));
    return first == "account" || first == "device" || first == "device.meta";
}

bool enabled() { return config_get_bool("fs", "save_backups", true); }

Policy policy() {
    Policy p;
    p.keep_recent = static_cast<int>(std::clamp<int64_t>(config_get_int("fs", "save_backups_recent", 10), 1, 1000));
    p.keep_days = static_cast<int>(std::clamp<int64_t>(config_get_int("fs", "save_backups_days", 7), 0, 1000));
    return p;
}

bool is_stamp(const std::string& s) {
    if (s.size() != 19) return false;
    for (size_t i = 0; i < s.size(); ++i) {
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

std::vector<std::string> stamps_to_prune(std::vector<std::string> stamps, const Policy& policy) {
    std::sort(stamps.begin(), stamps.end(), std::greater<>());
    stamps.erase(std::unique(stamps.begin(), stamps.end()), stamps.end());
    std::vector<std::string> drop;
    std::set<std::string> days;
    for (size_t i = 0; i < stamps.size(); ++i) {
        const std::string day = stamps[i].substr(0, 10);
        bool keep = static_cast<int>(i) < policy.keep_recent;
        if (!days.count(day) && static_cast<int>(days.size()) < policy.keep_days) {
            days.insert(day);   // newest folder of this day
            keep = true;
        }
        if (!keep) drop.push_back(stamps[i]);
    }
    return drop;
}

void before_commit(const stdfs::path& committed, const stdfs::path& work, const std::vector<std::string>& changed,
                   const std::vector<std::string>& deleted, const stdfs::path& save_root, const stdfs::path& backup_root,
                   const std::string& stamp, const Policy& policy) {
    // Never write inside the save folder, whatever the configured paths are.
    std::error_code ec_b;
    const stdfs::path b = stdfs::weakly_canonical(backup_root, ec_b);
    if (ec_b || b.empty()) return;
    for (const stdfs::path& guard : {save_root, committed}) {
        std::error_code ec_g;
        const stdfs::path g = stdfs::weakly_canonical(guard, ec_g);
        if (ec_g || g.empty()) return;
        const auto [gi, bi] = std::mismatch(g.begin(), g.end(), b.begin(), b.end());
        if (gi == g.end() || bi == b.end()) {
            NXLOG_W("fs", "save backup skipped: backup folder %s overlaps the save folder", to_u8(b).c_str());
            return;
        }
    }
    if (!save_changes(committed, work, changed, deleted)) return;

    std::error_code ec;
    const std::string name = stamp.empty() ? save_stamp(committed) : stamp;
    const stdfs::path final_dir = backup_root / stdfs::u8path(name);
    if (stdfs::exists(final_dir, ec)) return;   // this save is already backed up
    const stdfs::path tmp = backup_root / stdfs::u8path(name + kPartial);
    stdfs::remove_all(tmp, ec);
    stdfs::create_directories(tmp, ec);
    if (ec) {
        NXLOG_W("fs", "save backup failed: cannot create %s: %s", to_u8(tmp).c_str(), ec.message().c_str());
        return;
    }
    // Copied under a temporary name, then renamed: a folder with a date name is always complete.
    if (copy_save_tree(save_root, tmp, ec)) stdfs::rename(tmp, final_dir, ec);
    if (ec) {
        NXLOG_W("fs", "save backup failed: %s", ec.message().c_str());
        std::error_code e2;
        stdfs::remove_all(tmp, e2);
        return;
    }
    NXLOG_I("fs", "save backup: %s", to_u8(final_dir).c_str());
    write_readme(backup_root, save_root);
    prune(backup_root, policy);
}

}  // namespace nxrt::services::fs::backup
