// SPDX-License-Identifier: GPL-3.0-or-later
// Save backups (save_backup.h): folder names, the keep policy, dated folders that mirror the save folder, and that a journalled
// commit stores exactly the same bytes with backups on, off, or failing.
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>

#include "../src/services/fs_volume.h"
#include "../src/services/save_backup.h"
#include "nxrt/config.h"
#include "test_framework.h"

NXTEST_GROUP(svc_save_backup)

namespace stdfs = std::filesystem;
using namespace nxrt::services::fs;

namespace {

constexpr const char* kUid = "account/0100000000000000635232534e324358";

struct TempDir {
    stdfs::path p;
    explicit TempDir(const char* tag) {
        p = stdfs::temp_directory_path() / (std::string("nxrt_sbk_") + tag + "_" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        stdfs::remove_all(p, ec);
        stdfs::create_directories(p, ec);
    }
    ~TempDir() {
        std::error_code ec;
        stdfs::remove_all(p, ec);
    }
    std::string s(const char* leaf) const { return (p / leaf).string(); }
};

struct ConfigReset {
    ConfigReset() { nxrt::config_clear(); }
    ~ConfigReset() { nxrt::config_clear(); }
};

using Tree = std::map<std::string, std::string>;

std::string blob(size_t n, unsigned seed) {
    std::mt19937 r(seed);
    std::string s(n, '\0');
    for (char& c : s) c = static_cast<char>(r() & 0xff);
    return s;
}

std::string file_bytes(const stdfs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void write_file(const stdfs::path& p, const std::string& data) {
    std::error_code ec;
    stdfs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << data;
}

bool put(Volume& v, const std::string& path, const std::string& data) {
    uint32_t type = 0;
    if (v.entry_type(path, &type) != 0 && v.create_file(path, 0) != 0) return false;
    std::shared_ptr<VFile> f;
    if (v.open_file(path, kModeWrite | kModeAppend, &f)) return false;
    return f->set_size(0) == 0 && f->write(0, data.data(), data.size()) == 0 && f->set_size(static_cast<int64_t>(data.size())) == 0;
}

// Every file under `root` (relative path -> bytes).
Tree tree(const stdfs::path& root) {
    Tree out;
    std::error_code ec;
    for (stdfs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        out[stdfs::relative(it->path(), root).generic_string()] = file_bytes(it->path());
    }
    return out;
}

// The save folder as a backup should hold it: account and device saves with their .meta, no work folders or journals.
Tree progress(const stdfs::path& save_root) {
    Tree out;
    for (auto& [k, v] : tree(save_root))
        if (backup::backed_up(k) && k.find(".work.") == std::string::npos) out[k] = v;
    return out;
}

// The dated folders under `dir` (name -> its files), oldest first.
std::map<std::string, Tree> dated(const stdfs::path& dir) {
    std::map<std::string, Tree> out;
    std::error_code ec;
    for (stdfs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory()) out[it->path().filename().string()] = tree(it->path());
    return out;
}

void sleep_past_second() { Sleep(1100); }   // folder names have one-second resolution

}  // namespace

NXTEST(backup_names_and_scope) {
    using namespace backup;
    CHECK(is_stamp("2026-12-01_21-05-33"));
    CHECK(!is_stamp("2026-12-01_21-05-33.partial"));
    CHECK(!is_stamp("2026-12-01 21-05-33"));
    CHECK(!is_stamp("2026-12-01_21-05-3x"));
    CHECK(!is_stamp("HOW TO RESTORE.txt"));
    CHECK(!is_stamp(""));
    CHECK(backed_up("account/0100000000000000635232534e324358/bf2savefile.sav"));
    CHECK(backed_up("account/0100000000000000635232534e324358.meta"));
    CHECK(backed_up("device"));
    CHECK(backed_up("device.meta"));
    CHECK(backed_up("app0100000000001234/account/01/x.sav"));
    CHECK(!backed_up("cache/0/x"));
    CHECK(!backed_up("system/8000000000000010"));
    CHECK(!backed_up("temporary/0"));
    CHECK(!backed_up("accountx/1"));
    CHECK(backup_root_for(stdfs::path("F:/game/save")) == stdfs::path("F:/game/save_backups"));
    CHECK(backup_root_for(stdfs::path("F:/game/save/")) == stdfs::path("F:/game/save_backups"));
}

NXTEST(backup_keep_policy_recent_and_daily) {
    using namespace backup;
    std::vector<std::string> stamps;
    for (int d = 1; d <= 9; ++d)          // one save on each of nine days
        stamps.push_back("2026-11-0" + std::to_string(d) + "_10-00-00");
    for (int i = 10; i < 22; ++i)         // twelve saves on the tenth day
        stamps.push_back("2026-11-10_12-00-" + std::to_string(i));
    const auto drop = stamps_to_prune(stamps, Policy{10, 7});
    std::vector<std::string> kept;
    for (const auto& s : stamps)
        if (std::find(drop.begin(), drop.end(), s) == drop.end()) kept.push_back(s);
    // the 10 newest (all on the 10th), plus the newest of the six days before it that have backups (04..09)
    CHECK_EQ(kept.size(), 16u);
    CHECK(std::find(kept.begin(), kept.end(), "2026-11-10_12-00-21") != kept.end());
    CHECK(std::find(kept.begin(), kept.end(), "2026-11-10_12-00-12") != kept.end());
    CHECK(std::find(kept.begin(), kept.end(), "2026-11-10_12-00-11") == kept.end());
    CHECK(std::find(kept.begin(), kept.end(), "2026-11-04_10-00-00") != kept.end());
    CHECK(std::find(kept.begin(), kept.end(), "2026-11-03_10-00-00") == kept.end());
    CHECK(stamps_to_prune({}, Policy{}).empty());
}

// Each dated folder holds the save folder's tree as it was before a save that changed it (copy its contents into the save
// folder to restore), and the save itself is byte-for-byte what a volume without backups stores.
NXTEST(backup_folders_mirror_the_save_folder_and_the_save_is_unchanged) {
    ConfigReset cfg;
    TempDir t("same");
    const std::string a1 = blob(1207696, 1), a2 = blob(1207696, 2), a3 = blob(1207696, 3), opt = blob(136, 4), ira = blob(57833, 5);
    const stdfs::path with_root = t.p / "with" / "save", without_root = t.p / "without" / "save";
    write_file(with_root / (std::string(kUid) + ".meta"), "size=1\n");
    write_file(without_root / (std::string(kUid) + ".meta"), "size=1\n");
    write_file(with_root / "cache" / "0" / "c.bin", "cache");   // not player progress: not backed up
    Volume with((with_root / kUid).string(), true, false, 0), without((without_root / kUid).string(), true, false, 0);
    REQUIRE(with.ok());
    REQUIRE(without.ok());
    with.set_backup(with_root.string());
    std::vector<Tree> states;
    for (Volume* v : {&with, &without}) {
        put(*v, "/bf2savefile.sav", a1);
        put(*v, "/bf2option.sav", opt);
        put(*v, "/irasavefile.sav", ira);
        CHECK_EQ(v->commit(), 0u);   // first save: nothing to keep yet
    }
    states.push_back(progress(with_root));
    sleep_past_second();
    for (Volume* v : {&with, &without}) {
        put(*v, "/bf2savefile.sav", a2);
        CHECK_EQ(v->commit(), 0u);
    }
    states.push_back(progress(with_root));
    sleep_past_second();
    for (Volume* v : {&with, &without}) {
        put(*v, "/bf2savefile.sav", a2);   // same bytes: no backup
        put(*v, "/bf2option.sav", opt);
        CHECK_EQ(v->commit(), 0u);
        put(*v, "/bf2savefile.sav", a3);
        CHECK_EQ(v->commit(), 0u);
    }
    CHECK(tree(with_root / kUid) == tree(without_root / kUid));
    CHECK_EQ(file_bytes(with_root / kUid / "bf2savefile.sav"), a3);

    const stdfs::path bk = t.p / "with" / "save_backups";
    const auto b = dated(bk);
    REQUIRE(b.size() == 2u);
    auto it = b.begin();
    CHECK(backup::is_stamp(it->first));
    CHECK(it->second == states[0]);   // account/<uid>/ with all three files, and account/<uid>.meta
    CHECK(it->second.count(std::string(kUid) + "/bf2savefile.sav") == 1u);
    CHECK(it->second.count(std::string(kUid) + ".meta") == 1u);
    ++it;
    CHECK(it->second == states[1]);
    CHECK(stdfs::exists(bk / "HOW TO RESTORE.txt"));
    CHECK(!stdfs::exists(with_root / "backups"));             // nothing new inside the save folder
    CHECK(!stdfs::exists(t.p / "without" / "save_backups"));
}

// Restoring = copying a dated folder's contents over the save folder; a fresh volume then reads the old save.
NXTEST(backup_restore_by_copying_a_folder_works) {
    ConfigReset cfg;
    TempDir t("restore");
    const stdfs::path root = t.p / "save";
    const std::string old_bytes = blob(4096, 1), new_bytes = blob(4096, 2);
    {
        Volume v((root / kUid).string(), true, false, 0);
        REQUIRE(v.ok());
        v.set_backup(root.string());
        put(v, "/bf2savefile.sav", old_bytes);
        CHECK_EQ(v.commit(), 0u);
        sleep_past_second();
        put(v, "/bf2savefile.sav", new_bytes);
        CHECK_EQ(v.commit(), 0u);
    }
    const auto b = dated(t.p / "save_backups");
    REQUIRE(b.size() == 1u);
    std::error_code ec;
    stdfs::copy(t.p / "save_backups" / b.begin()->first, root, stdfs::copy_options::recursive | stdfs::copy_options::overwrite_existing, ec);
    REQUIRE(!ec);
    Volume again((root / kUid).string(), true, false, 0);
    REQUIRE(again.ok());
    std::shared_ptr<VFile> f;
    REQUIRE(again.open_file("/bf2savefile.sav", kModeRead, &f) == 0);
    std::string got(old_bytes.size(), '\0');
    uint64_t n = 0;
    f->read(0, got.data(), got.size(), &n);
    CHECK_EQ(got, old_bytes);
}

NXTEST(backup_off_writes_nothing) {
    ConfigReset cfg;
    nxrt::config_set("fs", "save_backups", "false");
    TempDir t("off");
    const stdfs::path root = t.p / "save";
    Volume v((root / kUid).string(), true, false, 0);
    REQUIRE(v.ok());
    v.set_backup(root.string());
    put(v, "/bf2savefile.sav", blob(4096, 1));
    CHECK_EQ(v.commit(), 0u);
    put(v, "/bf2savefile.sav", blob(4096, 2));
    CHECK_EQ(v.commit(), 0u);
    CHECK(!stdfs::exists(t.p / "save_backups"));
    CHECK_EQ(file_bytes(root / kUid / "bf2savefile.sav"), blob(4096, 2));
}

NXTEST(backup_failure_never_stops_the_save) {
    ConfigReset cfg;
    TempDir t("fail");
    const stdfs::path root = t.p / "save";
    write_file(t.p / "save_backups", "a file where the folder should be");
    Volume v((root / kUid).string(), true, false, 0);
    REQUIRE(v.ok());
    v.set_backup(root.string());
    CHECK(put(v, "/bf2savefile.sav", "one"));
    CHECK_EQ(v.commit(), 0u);
    CHECK(put(v, "/bf2savefile.sav", "two"));
    CHECK_EQ(v.commit(), 0u);
    CHECK_EQ(file_bytes(root / kUid / "bf2savefile.sav"), std::string("two"));
    CHECK_EQ(file_bytes(t.p / "save_backups"), std::string("a file where the folder should be"));
}

NXTEST(backup_folder_inside_the_save_is_refused) {
    ConfigReset cfg;
    TempDir t("inside");
    const stdfs::path root = t.p / "save", committed = root / kUid, work = t.p / "work";
    write_file(committed / "bf2savefile.sav", "old");
    write_file(work / "bf2savefile.sav", "new");
    backup::before_commit(committed, work, {"bf2savefile.sav"}, {}, root, root / "bk", "2026-11-01_10-00-00", backup::Policy{});
    backup::before_commit(committed, work, {"bf2savefile.sav"}, {}, root, committed / "bk", "2026-11-01_10-00-00", backup::Policy{});
    backup::before_commit(committed, work, {"bf2savefile.sav"}, {}, root, t.p, "2026-11-01_10-00-00", backup::Policy{});
    const Tree want{{std::string(kUid) + "/bf2savefile.sav", "old"}};
    CHECK(tree(root) == want);   // the save folder holds only its own file
    CHECK(!stdfs::exists(t.p / "2026-11-01_10-00-00"));
}

NXTEST(backup_kept_before_deletions) {
    ConfigReset cfg;
    TempDir t("del");
    const stdfs::path root = t.p / "save";
    Volume v((root / kUid).string(), true, false, 0);
    REQUIRE(v.ok());
    v.set_backup(root.string());
    CHECK_EQ(v.create_dir("/d"), 0u);
    CHECK(put(v, "/d/x.sav", "X"));
    CHECK(put(v, "/top.sav", "T"));
    CHECK_EQ(v.commit(), 0u);
    const Tree before = progress(root);
    CHECK_EQ(v.delete_file("/top.sav"), 0u);
    CHECK_EQ(v.delete_dir_recursive("/d"), 0u);
    CHECK_EQ(v.commit(), 0u);
    CHECK(tree(root / kUid).empty());
    const auto b = dated(t.p / "save_backups");
    REQUIRE(b.size() == 1u);
    CHECK(b.begin()->second == before);
}

// A leftover half-copied folder (the game was killed mid-copy) is never taken for a backup and is replaced next time.
NXTEST(backup_partial_folder_is_not_a_backup) {
    ConfigReset cfg;
    TempDir t("partial");
    const stdfs::path root = t.p / "save", committed = root / kUid, work = t.p / "work", bk = t.p / "save_backups";
    write_file(committed / "bf2savefile.sav", "old");
    write_file(work / "bf2savefile.sav", "new");
    write_file(bk / "2026-11-01_10-00-00.partial" / "junk", "j");
    backup::before_commit(committed, work, {"bf2savefile.sav"}, {}, root, bk, "2026-11-01_10-00-00", backup::Policy{});
    const auto b = dated(bk);
    REQUIRE(b.size() == 1u);
    CHECK_EQ(b.begin()->first, std::string("2026-11-01_10-00-00"));
    const Tree want{{std::string(kUid) + "/bf2savefile.sav", "old"}};
    CHECK(b.begin()->second == want);
}

NXTEST(backup_leaves_the_save_untouched_and_prunes) {
    ConfigReset cfg;
    TempDir t("prune");
    const stdfs::path root = t.p / "save", committed = root / kUid, work = t.p / "work", bk = t.p / "save_backups";
    write_file(committed / "bf2savefile.sav", blob(65536, 7));
    write_file(bk / "not a backup" / "keep.txt", "k");   // anything else in the folder is left alone
    std::error_code ec;
    const auto before_time = stdfs::last_write_time(committed / "bf2savefile.sav", ec);
    for (int i = 0; i < 25; ++i) {
        write_file(work / "bf2savefile.sav", blob(65536, 100 + i));
        char stamp[32];
        std::snprintf(stamp, sizeof stamp, "2026-11-%02d_10-00-00", 1 + i);
        backup::before_commit(committed, work, {"bf2savefile.sav"}, {}, root, bk, stamp, backup::Policy{10, 7});
    }
    CHECK_EQ(file_bytes(committed / "bf2savefile.sav"), blob(65536, 7));
    CHECK(stdfs::last_write_time(committed / "bf2savefile.sav", ec) == before_time);
    CHECK_EQ(tree(root).size(), 1u);
    const auto b = dated(bk);
    CHECK_EQ(b.size(), 11u);   // 10 dated folders (one per day: the 10 newest cover the 7 newest days) + "not a backup"
    CHECK(b.count("not a backup") == 1u);
    CHECK(b.count("2026-11-25_10-00-00") == 1u);
    CHECK(b.count("2026-11-15_10-00-00") == 0u);
}

// NXRT_TEST_REAL_SAVE = a save folder (the one holding account\) to try this on. Only read: the test works on a copy.
NXTEST(backup_on_a_copy_of_a_real_save) {
    const char* src = std::getenv("NXRT_TEST_REAL_SAVE");
    if (!src || !*src) {
        nxtest::skip("NXRT_TEST_REAL_SAVE not set");
        return;
    }
    ConfigReset cfg;
    TempDir t("real");
    const Tree original = tree(stdfs::u8path(src));
    REQUIRE(!original.empty());
    const stdfs::path root = t.p / "save";
    std::error_code ec;
    stdfs::copy(stdfs::u8path(src), root, stdfs::copy_options::recursive, ec);
    REQUIRE(!ec);
    const Tree before = progress(root);
    std::string key;
    for (const auto& [k, v] : before)
        if (k.size() > 16 && k.compare(k.size() - 16, 16, "/bf2savefile.sav") == 0) key = k.substr(0, k.size() - 16);
    REQUIRE(!key.empty());
    Volume v((root / stdfs::u8path(key)).string(), true, false, 0);
    REQUIRE(v.ok());
    v.set_backup(root.string());
    std::string bytes = before.at(key + "/bf2savefile.sav");
    bytes[bytes.size() / 2] ^= 0x5a;
    CHECK(put(v, "/bf2savefile.sav", bytes));
    CHECK_EQ(v.commit(), 0u);
    CHECK_EQ(file_bytes(root / stdfs::u8path(key) / "bf2savefile.sav"), bytes);
    const auto b = dated(t.p / "save_backups");
    REQUIRE(b.size() == 1u);
    CHECK(b.begin()->second == before);
    CHECK(tree(stdfs::u8path(src)) == original);   // the source folder is unchanged
}
