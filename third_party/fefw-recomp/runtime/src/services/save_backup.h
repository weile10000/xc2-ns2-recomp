// SPDX-License-Identifier: GPL-3.0-or-later
// Save backups: before a save commit changes the save, the save folder as it was (account and device saves, with their .meta files)
// is copied to <save folder>_backups\<YYYY-MM-DD_HH-MM-SS>\, laid out exactly like the save folder, so restoring is copying one
// dated folder's contents back. The name is when that save was made. Kept: the newest `keep_recent` folders, plus the newest folder
// of each of the last `keep_days` days that have one. The backups sit beside the save folder, not in it, so the save list never
// sees them. A backup that fails is logged and skipped; it never fails the save, and nothing is ever written inside the save.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace nxrt::services::fs::backup {

struct Policy {
    int keep_recent = 10;
    int keep_days = 7;
};

// [fs] save_backups (default on), save_backups_recent, save_backups_days. Read on every commit, so the F1 toggle applies live.
bool enabled();
Policy policy();

// "<save_root>_backups" beside the save folder.
std::filesystem::path backup_root_for(const std::filesystem::path& save_root);
// "YYYY-MM-DD_HH-MM-SS": a backup folder's name.
bool is_stamp(const std::string& name);
// Whether a path inside the save folder ('/'-separated) is player progress that is backed up: account and device saves.
bool backed_up(const std::string& rel);
// The stamps `policy` drops.
std::vector<std::string> stamps_to_prune(std::vector<std::string> stamps, const Policy& policy);

// Called by a save commit before anything is applied. `committed` / `work` are the committing save's folders, `changed` its work
// files and `deleted` its removed paths (relative, '/'-separated). Nothing is copied when no committed file changes.
// `stamp` empty: the time of the newest committed file.
void before_commit(const std::filesystem::path& committed, const std::filesystem::path& work, const std::vector<std::string>& changed,
                   const std::vector<std::string>& deleted, const std::filesystem::path& save_root,
                   const std::filesystem::path& backup_root, const std::string& stamp, const Policy& policy);

}  // namespace nxrt::services::fs::backup
