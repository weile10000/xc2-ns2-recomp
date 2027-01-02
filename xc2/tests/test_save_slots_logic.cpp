// SPDX-License-Identifier: GPL-3.0-or-later
// Host unit tests for xc2/src/saves/xc2_save_slots_logic.h (Phase 2 modern save system).

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../src/saves/xc2_save_slots_logic.h"

namespace {

using namespace xc2::saves::logic;
namespace stdfs = std::filesystem;

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                                \
    do {                                                                                                 \
        if (!(cond)) {                                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

#define EXPECT_EQ(actual, expected)                                                                      \
    do {                                                                                                 \
        const auto _a = (actual);                                                                        \
        const auto _e = (expected);                                                                      \
        if (!(_a == _e)) {                                                                               \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s (%lld vs %lld)\n", __FILE__, __LINE__, #actual,   \
                         #expected, static_cast<long long>(_a), static_cast<long long>(_e));             \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

void write_bytes(const stdfs::path& p, const std::vector<uint8_t>& data) {
    stdfs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

std::vector<uint8_t> make_fake_bf2_save(uint32_t gold, uint32_t map_id, uint16_t scenario_flag = 0,
                                        uint32_t playtime_sec = 0, bool ng_plus = false,
                                        bool full_size = false) {
    const size_t sz = full_size ? 0x126d90u : 0x80u;
    std::vector<uint8_t> d(sz, 0u);
    const uint32_t magic = kBf2SaveMagic;
    std::memcpy(d.data() + 0x00, &magic, 4);
    std::memcpy(d.data() + kBf2OffGold, &gold, 4);
    std::memcpy(d.data() + kBf2OffMapJumpId, &map_id, 4);
    if (full_size) {
        const uint32_t lm = 1042u;
        std::memcpy(d.data() + kBf2OffLandmarkId, &lm, 4);
        std::memcpy(d.data() + kBf2OffScenarioFlag, &scenario_flag, 2);
        // Active party: Rex(1) Lv.99 [Pyra 1001, Nia 1011, KOS-MOS 1039],
        //               Nia(2) Lv.98 [Dromarch 1004, Shulk 1106, Fiora 1107],
        //               Morag(6) Lv.97 [Brighid 1009, Aegaeon 1014, 0]
        const uint16_t party[3] = {1u, 2u, 6u};
        const uint16_t lvs[3] = {99u, 98u, 97u};
        const uint16_t blades[3][3] = {
            {1001u, 1011u, 1039u},
            {1004u, 1106u, 1107u},
            {1009u, 1014u, 0u},
        };
        for (size_t i = 0; i < 3; ++i) {
            std::memcpy(d.data() + kBf2OffPartySlots + i * kBf2PartySlotStride, &party[i], 2);
            const size_t loff = kBf2OffDriver0Level + static_cast<size_t>(party[i] - 1u) * kBf2DriverStride;
            std::memcpy(d.data() + loff, &lvs[i], 2);
            const size_t boff = kBf2OffDriver0Blades + static_cast<size_t>(party[i] - 1u) * kBf2DriverStride;
            std::memcpy(d.data() + boff, blades[i], 6);
        }
        std::memcpy(d.data() + kBf2OffPlayTimeSec, &playtime_sec, 4);
        d[kBf2OffNgPlus] = ng_plus ? 1u : 0u;
    }
    return d;
}

void test_path_and_id_rules() {
    EXPECT_TRUE(is_valid_slot_id("slot_01"));
    EXPECT_TRUE(is_valid_slot_id("autosave_05"));
    EXPECT_TRUE(is_valid_slot_id("boss-pre-ch7"));
    EXPECT_TRUE(!is_valid_slot_id(""));
    EXPECT_TRUE(!is_valid_slot_id(".."));
    EXPECT_TRUE(!is_valid_slot_id("a/../b"));
    EXPECT_TRUE(!is_valid_slot_id("slot/1"));

    EXPECT_TRUE(is_backup_folder_name("2026-12-21_18-48-38"));
    EXPECT_TRUE(is_backup_folder_name("2026-12-21_18-48-38_pre_restore"));
    EXPECT_TRUE(!is_backup_folder_name("2026-12-21_18-48-38.partial"));
    EXPECT_TRUE(!is_backup_folder_name("HOW TO RESTORE.txt"));

    EXPECT_TRUE(is_backed_up_rel("account/0100/bf2savefile.sav"));
    EXPECT_TRUE(is_backed_up_rel("app0100c9f009f7a000/account/0100.meta"));
    EXPECT_TRUE(is_backed_up_rel("device/data.bin"));
    EXPECT_TRUE(!is_backed_up_rel("cache/0/tmp.bin"));
    EXPECT_TRUE(!is_backed_up_rel("system/0000/sys.bin"));

    EXPECT_TRUE(is_transient_name("0100.work.1234"));
    EXPECT_TRUE(is_transient_name("0100.journal.1234"));
    EXPECT_TRUE(is_transient_name("0100.commit"));
    EXPECT_TRUE(is_transient_name("thumb.png"));
    EXPECT_TRUE(is_transient_name("backup_meta.json"));
    EXPECT_TRUE(!is_transient_name("bf2savefile.sav"));

    // Unified automatic-backup rotation (Plan A):
    // 15 native + 15 pre_restore + 2 manual -> keeps 5 newest native + 10 newest pre_restore (=15 auto) + both manual!
    std::vector<std::string> mixed;
    for (int i = 1; i <= 15; ++i) {
        char nb[48];
        std::snprintf(nb, sizeof nb, "2026-12-%02d_08-00-00", i);
        mixed.push_back(nb);
    }
    for (int i = 1; i <= 15; ++i) {
        char pb[48];
        std::snprintf(pb, sizeof pb, "2026-12-%02d_20-00-00_pre_restore", i + 10);
        mixed.push_back(pb);
    }
    mixed.push_back("2026-12-01_00-00-01_manual");
    mixed.push_back("2026-12-02_00-00-01_manual");
    const auto dropped_mixed = auto_backups_to_prune(mixed, 15, 5);
    EXPECT_EQ(dropped_mixed.size(), 15u);
    int dropped_native = 0, dropped_pre = 0, dropped_manual = 0;
    for (const auto& d : dropped_mixed) {
        if (is_native_backup_name(d)) ++dropped_native;
        else if (is_pre_restore_backup_name(d)) ++dropped_pre;
        else if (is_manual_backup_name(d)) ++dropped_manual;
    }
    EXPECT_EQ(dropped_native, 10);  // 15 - 5 reserved native
    EXPECT_EQ(dropped_pre, 5);      // 15 - 10 remaining slots
    EXPECT_EQ(dropped_manual, 0);   // manual backups are never pruned

    // Pre-restore legacy helper still works as expected.
    std::vector<std::string> names;
    for (int i = 1; i <= 20; ++i) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "2026-12-%02d_12-00-00_pre_restore", i);
        names.push_back(buf);
    }
    names.push_back("2026-12-01_00-00-00");
    names.push_back("2026-12-01_00-00-01_manual");
    const auto dropped = pre_restore_backups_to_prune(names, 15);
    EXPECT_EQ(dropped.size(), 5u);
    EXPECT_TRUE(dropped[0] == "2026-12-05_12-00-00_pre_restore");
    EXPECT_TRUE(dropped[4] == "2026-12-01_12-00-00_pre_restore");
    EXPECT_TRUE(format_stamp_pretty("2026-12-23_09-00-00_manual") == "2026-12-23 09:00:00 [手动备份]");
    EXPECT_TRUE(format_stamp_pretty("2026-12-23_09-00-00_alvis") == "2026-12-23 09:00:00 [Alvis 备份]");
    EXPECT_TRUE(format_stamp_pretty("2026-12-23_09-00-00") == "2026-12-23 09:00:00 [原生备份]");

    // Alvis rolling backups have their own quota and never touch manual/native/pre_restore.
    std::vector<std::string> alvis_mix = mixed;
    for (int i = 1; i <= 14; ++i) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "2026-12-%02d_15-00-00_alvis", i);
        alvis_mix.emplace_back(buf);
    }
    const auto dropped_auto_with_alvis = auto_backups_to_prune(alvis_mix, 15, 5);
    for (const auto& d : dropped_auto_with_alvis) {
        EXPECT_TRUE(!is_alvis_backup_name(d));
        EXPECT_TRUE(!is_manual_backup_name(d));
    }
    const auto dropped_alvis = alvis_backups_to_prune(alvis_mix, 10);
    EXPECT_EQ(dropped_alvis.size(), 4u);
    for (const auto& d : dropped_alvis) EXPECT_TRUE(is_alvis_backup_name(d));
    EXPECT_TRUE(dropped_alvis[0] == "2026-12-04_15-00-00_alvis");
    EXPECT_TRUE(dropped_alvis[3] == "2026-12-01_15-00-00_alvis");

    // Dual-save backup mode inference: explicit metadata wins, otherwise newer mtime breaks ties.
    SavePreview dual{};
    dual.has_base = true;
    dual.has_torna = true;
    dual.base_mtime = 100;
    dual.torna_mtime = 200;
    EXPECT_TRUE(infer_backup_is_torna(dual, false, false));
    EXPECT_TRUE(!infer_backup_is_torna(dual, true, false));
    EXPECT_TRUE(infer_backup_is_torna(dual, true, true));
    dual.base_mtime = 300;
    EXPECT_TRUE(!infer_backup_is_torna(dual, false, false));
}

void test_full_bf2_parser_and_json_v2() {
    // 10032 = Chapter 10 (Final Chapter), 1006 = Chapter 1 (Prologue/Argentum), 11003 = Torna DLC (11).
    const auto d = make_fake_bf2_save(123456u, 46u, 10032u, 1086868u, true, true);
    SavePreview p{};
    EXPECT_TRUE(parse_bf2_save_full(d.data(), d.size(), &p));
    EXPECT_TRUE(p.base_header_valid);
    EXPECT_EQ(p.gold, 123456u);
    EXPECT_EQ(p.map_id, 46u);
    EXPECT_EQ(p.landmark_id, 1042u);
    EXPECT_EQ(p.chapter, 10u);
    EXPECT_EQ(chapter_from_scenario_flag(0u), 1u);
    EXPECT_EQ(chapter_from_scenario_flag(1006u), 1u);
    EXPECT_EQ(chapter_from_scenario_flag(10032u), 10u);
    EXPECT_EQ(chapter_from_scenario_flag(11003u), 11u);
    EXPECT_EQ(p.playtime_sec, 1086868u);
    EXPECT_TRUE(p.ng_plus);
    EXPECT_EQ(p.lead_level, 99u);
    EXPECT_EQ(p.party_drivers[0], 1u);
    EXPECT_EQ(p.party_drivers[1], 2u);
    EXPECT_EQ(p.party_drivers[2], 6u);
    EXPECT_EQ(p.party_groups[0].driver_id, 1u);
    EXPECT_EQ(p.party_groups[0].blades[0], 1001u);
    EXPECT_EQ(p.party_groups[0].blades[1], 1011u);
    EXPECT_EQ(p.party_groups[0].blades[2], 1039u);
    EXPECT_EQ(p.party_groups[1].driver_id, 2u);
    EXPECT_EQ(p.party_groups[1].blades[1], 1106u);
    EXPECT_EQ(p.party_groups[2].driver_id, 6u);
    EXPECT_EQ(p.party_groups[2].blades[0], 1009u);
    EXPECT_EQ(p.party_groups[2].blades[2], 0u);
    EXPECT_EQ(driver_face_cell_for(1u), 8);
    EXPECT_EQ(driver_face_cell_for(2u), 9);
    EXPECT_EQ(driver_face_cell_for(6u), 12);
    EXPECT_EQ(driver_face_cell_for(99u), -1);
    EXPECT_EQ(torna_face_cell_for(17u), 0);   // Lora
    EXPECT_EQ(torna_face_cell_for(20u), 3);   // Jin
    EXPECT_EQ(torna_face_cell_for(25u), 8);   // Aegaeon
    EXPECT_EQ(torna_face_cell_for(16u), -1);
    EXPECT_EQ(torna_face_cell_for(26u), -1);

    EXPECT_TRUE(format_playtime_hm(1086868u) == "301:54");
    EXPECT_TRUE(format_chapter_zh(1u, false, false) == "第 1 章 · 相遇");
    EXPECT_TRUE(format_chapter_zh(3u, false, false) == "第 3 章 · 战争");
    EXPECT_TRUE(format_chapter_zh(10u, false, false) == "最终章 · 于是少年遇到了少女");
    EXPECT_TRUE(format_chapter_zh(10u, true, false) == "最终章 · 于是少年遇到了少女 · 二周目");
    EXPECT_TRUE(format_chapter_zh(11u, false, true) == "黄金之国伊拉");
    EXPECT_TRUE(format_chapter_zh(11u, true, true) == "黄金之国伊拉 · 二周目");

    std::vector<uint8_t> bad(0x80, 0xFFu);
    uint32_t g = 0, m = 0;
    EXPECT_TRUE(!parse_bf2_save_header(bad.data(), bad.size(), &g, &m));

    std::vector<SlotEntry> slots(3);
    slots[0].id = "slot_01";
    slots[0].label = "槽位 01 \"Boss前\"";
    slots[0].area_name = "古拉 · 托里格镇";
    slots[0].trigger_reason = "";
    slots[0].updated_at = "2026-12-22 20:10:00";
    slots[0].locked = true;
    slots[0].is_autosave = false;
    slots[0].occupied = true;
    slots[0].preview = p;

    slots[1].id = "autosave_01";
    slots[1].label = "自动保存 01";
    slots[1].area_name = "伊拉王国";
    slots[1].trigger_reason = "自动 · 脱战";
    slots[1].updated_at = "2026-12-22 20:12:00";
    slots[1].locked = false;
    slots[1].is_autosave = true;
    slots[1].is_torna = true;
    slots[1].occupied = true;
    slots[1].preview = {};
    slots[1].preview.playtime_sec = 5400u;
    slots[1].preview.lead_level = 34u;
    slots[1].preview.gold = 24680u;
    slots[1].preview.party_groups[0] = {17u, {20u, 21u, 0u}};  // Lora + Jin + Haze
    slots[1].preview.party_groups[1] = {18u, {22u, 23u, 0u}};  // Addam + Mythra + Minoth

    slots[2].id = "slot_02";
    slots[2].occupied = false;

    const std::string json = serialize_slots_index_json(slots);
    const auto parsed = parse_slots_index_json(json);
    EXPECT_EQ(parsed.size(), 2u);
    EXPECT_TRUE(parsed[0].id == "slot_01");
    EXPECT_TRUE(parsed[0].label == "槽位 01 \"Boss前\"");
    EXPECT_TRUE(parsed[0].area_name == "古拉 · 托里格镇");
    EXPECT_TRUE(parsed[0].locked);
    EXPECT_TRUE(!parsed[0].is_autosave);
    EXPECT_TRUE(!parsed[0].is_torna);
    EXPECT_TRUE(parsed[0].has_party);
    EXPECT_EQ(parsed[0].party_groups[0].driver_id, 1u);
    EXPECT_EQ(parsed[0].party_groups[0].blades[2], 1039u);
    EXPECT_TRUE(parsed[1].id == "autosave_01");
    EXPECT_TRUE(parsed[1].trigger_reason == "自动 · 脱战");
    EXPECT_TRUE(!parsed[1].locked);
    EXPECT_TRUE(parsed[1].is_autosave);
    EXPECT_TRUE(parsed[1].is_torna);
    EXPECT_TRUE(parsed[1].has_party);
    EXPECT_EQ(parsed[1].lead_level, 34u);
    EXPECT_EQ(parsed[1].playtime_sec, 5400u);
    EXPECT_EQ(parsed[1].gold, 24680u);
    EXPECT_EQ(parsed[1].party_groups[0].driver_id, 17u);
    EXPECT_EQ(parsed[1].party_groups[0].blades[0], 20u);
    EXPECT_EQ(parsed[1].party_groups[0].blades[1], 21u);
    EXPECT_EQ(parsed[1].party_groups[1].driver_id, 18u);
    EXPECT_EQ(parsed[1].party_groups[1].blades[1], 23u);
}

void test_wheel_and_scrollbar_math() {
    float acc = 0.f;
    // 32 total slots, 4 visible -> max_top = 28.
    EXPECT_EQ(apply_wheel_scroll(0, -1.f, 4, 32, &acc), 1);
    EXPECT_EQ(apply_wheel_scroll(1, -3.f, 4, 32, &acc), 4);
    EXPECT_EQ(apply_wheel_scroll(4, 2.f, 4, 32, &acc), 2);
    EXPECT_EQ(apply_wheel_scroll(2, 10.f, 4, 32, &acc), 0);
    EXPECT_EQ(apply_wheel_scroll(26, -10.f, 4, 32, &acc), 28);
    // Fractional precision-touchpad accumulation.
    acc = 0.f;
    EXPECT_EQ(apply_wheel_scroll(5, -0.6f, 4, 32, &acc), 5);
    EXPECT_EQ(apply_wheel_scroll(5, -0.6f, 4, 32, &acc), 6);
    // List shorter than viewport always stays 0.
    EXPECT_EQ(apply_wheel_scroll(0, -2.f, 4, 3, &acc), 0);

    // Scrollbar rail click/drag mapping: rail [100..500], 32 rows, 4 visible -> 0 at top, 28 at bottom.
    EXPECT_EQ(scroll_top_from_rail_y(100.f, 100.f, 400.f, 4, 32), 0);
    EXPECT_EQ(scroll_top_from_rail_y(500.f, 100.f, 400.f, 4, 32), 28);
    const int mid = scroll_top_from_rail_y(300.f, 100.f, 400.f, 4, 32);
    EXPECT_TRUE(mid >= 13 && mid <= 15);
}

void test_downsample_16x9() {
    // 21:9 ultrawide source (252x108): left/right letterbox red, centered 16:9 (192x108) green.
    const uint32_t sw = 252u, sh = 108u;
    std::vector<uint8_t> src(static_cast<size_t>(sw) * sh * 4u, 0u);
    for (uint32_t y = 0; y < sh; ++y) {
        for (uint32_t x = 0; x < sw; ++x) {
            uint8_t* px = src.data() + (static_cast<size_t>(y) * sw + x) * 4u;
            const bool in_center = (x >= 30u && x < 222u);
            px[0] = in_center ? 10u : 250u;
            px[1] = in_center ? 200u : 10u;
            px[2] = in_center ? 40u : 10u;
            px[3] = 128u;
        }
    }
    std::vector<uint8_t> out;
    EXPECT_TRUE(downsample_rgba8_16x9(src.data(), sw, sh, 64u, 36u, &out));
    EXPECT_EQ(out.size(), 64u * 36u * 4u);
    // Center crop should contain pure green (10, 200, 40, 255) with zero red bleed from ultrawide wings.
    EXPECT_EQ(out[0], 10u);
    EXPECT_EQ(out[1], 200u);
    EXPECT_EQ(out[2], 40u);
    EXPECT_EQ(out[3], 255u);
}

void test_gates_autosave_and_double_click() {
    RestoreEnv re{};
    re.field_ready = true;
    re.has_map = true;
    re.save_task_busy = true;
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    re = {};
    re.field_ready = true;
    re.has_map = true;
    re.in_battle = true;
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    EXPECT_TRUE(!evaluate_return_title_gate(re).allowed);
    re = {};
    re.field_ready = true;
    re.has_map = true;
    re.in_event = true;
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    re = {};
    re.field_ready = true;
    re.has_map = true;
    re.has_dirty_work_files = true;
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    // Boot logo / loading screen / title submenu (neither on_title_screen nor in-game field): MUST be blocked!
    re = {};
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    EXPECT_TRUE(!evaluate_return_title_gate(re).allowed);
    // Title screen: load allowed (immediate_load=true) EVEN when in_event=true (XC2 title screen runs a live
    // scripted background diorama where isEvent() is true!), return-to-title disabled.
    re = {};
    re.on_title_screen = true;
    re.in_event = true;
    EXPECT_TRUE(evaluate_restore_gate(re).allowed && evaluate_restore_gate(re).immediate_load);
    EXPECT_TRUE(!evaluate_return_title_gate(re).allowed);
    // Title screen still blocks if disk save is in flight or dirty.
    re.save_task_busy = true;
    EXPECT_TRUE(!evaluate_restore_gate(re).allowed);
    // In-game free exploration: both load and return-to-title allowed.
    re = {};
    re.field_ready = true;
    re.has_map = true;
    EXPECT_TRUE(evaluate_restore_gate(re).allowed && !evaluate_restore_gate(re).immediate_load);
    EXPECT_TRUE(evaluate_return_title_gate(re).allowed);

    NativeSaveEnv ne{};
    ne.field_ready = true;
    ne.has_map = true;
    EXPECT_TRUE(evaluate_native_save_gate(ne).allowed);
    ne.on_title_screen = true;
    EXPECT_TRUE(!evaluate_native_save_gate(ne).allowed);
    ne.on_title_screen = false;
    ne.in_battle = true;
    EXPECT_TRUE(!evaluate_native_save_gate(ne).allowed);
    ne.in_battle = false;
    ne.has_map = false;
    EXPECT_TRUE(!evaluate_native_save_gate(ne).allowed);

    // Interval cycling helper.
    EXPECT_EQ(next_autosave_interval_min(0), 3);
    EXPECT_EQ(next_autosave_interval_min(3), 5);
    EXPECT_EQ(next_autosave_interval_min(5), 10);
    EXPECT_EQ(next_autosave_interval_min(10), 15);
    EXPECT_EQ(next_autosave_interval_min(15), 30);
    EXPECT_EQ(next_autosave_interval_min(30), 0);

    // AutoSaveScheduler: initialize -> cutscene pause -> immediate first PostBattle (no initial 20s stall!).
    AutoSaveScheduler sched{};
    EXPECT_EQ(static_cast<int>(sched.update(true, false, /*on_title=*/false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    // Cutscene / pause (!safe_now && !in_battle) must NOT accumulate periodic timer.
    for (int i = 0; i < 400; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(false, false, false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }
    EXPECT_TRUE(sched.since_last_save < 1.0f);
    // Enter and exit battle right away -> fires after 2s PostBattle delay without waiting 20s initial cooldown!
    EXPECT_EQ(static_cast<int>(sched.update(false, true, false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 5u, 1.0f)), static_cast<int>(AutoSaveReason::PostBattle));

    // Transient loading screen (on_title=false, map_id=0) during fast-travel MUST preserve prev_map_id and detect MapChange!
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(false, false, false, 0u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }
    EXPECT_TRUE(sched.initialized);
    EXPECT_EQ(sched.prev_map_id, 5u);
    // Land on map 9 inside 20s cooldown: queued (not dropped) and fires once 20s cooldown finishes.
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 9u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    for (int i = 0; i < 18; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 9u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 9u, 1.0f)), static_cast<int>(AutoSaveReason::MapChange));

    // Transient guest failure re-queues the event with a 4s backoff instead of silently dropping it.
    sched.notify_failed(AutoSaveReason::MapChange);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 9u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 9u, 1.0f)), static_cast<int>(AutoSaveReason::MapChange));

    // Returning to Title Screen (on_title=true) resets anchor so landing on map 12 is NOT treated as MapChange.
    EXPECT_EQ(static_cast<int>(sched.update(false, false, /*on_title=*/true, 0u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    EXPECT_TRUE(!sched.initialized);
    for (int i = 0; i < 25; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 12u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }

    // Periodic timer keeps advancing while Hub is open (allow_dispatch=false), and fires immediately once Hub closes!
    AutoSaveConfig pcfg{};
    pcfg.enabled = true;
    pcfg.on_post_battle = true;
    pcfg.on_map_change = true;
    pcfg.periodic_min = 3;
    sched.apply_config(pcfg);
    sched.reset_anchor();
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 12u, 1.0f, true)), static_cast<int>(AutoSaveReason::None));
    for (int i = 0; i < 185; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 12u, 1.0f, /*allow_dispatch=*/false)),
                  static_cast<int>(AutoSaveReason::None));
    }
    EXPECT_TRUE(sched.periodic_remaining_sec() <= 0.01f);
    EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 12u, 1.0f, /*allow_dispatch=*/true)),
              static_cast<int>(AutoSaveReason::Periodic));

    // Disabling post-battle or master toggle suppresses triggers immediately.
    AutoSaveConfig cfg{};
    cfg.enabled = true;
    cfg.on_post_battle = false;
    cfg.on_map_change = true;
    cfg.periodic_min = 0;
    sched.apply_config(cfg);
    EXPECT_EQ(static_cast<int>(sched.update(false, true, false, 12u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(static_cast<int>(sched.update(true, false, false, 12u, 1.0f)), static_cast<int>(AutoSaveReason::None));
    }

    // DoubleClickTracker.
    DoubleClickTracker dc{};
    EXPECT_TRUE(!dc.register_click(2, 1.00f));
    EXPECT_TRUE(dc.register_click(2, 1.30f));   // within 0.42s -> double click!
    EXPECT_TRUE(!dc.register_click(2, 1.40f));  // reset after firing
    EXPECT_TRUE(!dc.register_click(3, 1.50f));  // different row
    EXPECT_TRUE(!dc.register_click(3, 2.20f));  // > 0.42s expired
}

void test_snapshot_restore_and_safety_backup_roundtrip() {
    const stdfs::path tmp_base = stdfs::temp_directory_path() / "xc2_test_save_slots_v2";
    std::error_code ec;
    stdfs::remove_all(tmp_base, ec);

    const stdfs::path save_root = tmp_base / "save";
    const stdfs::path slots_root = slots_root_for(save_root);
    const stdfs::path backups_root = backups_root_for(save_root);

    const stdfs::path acc = save_root / "account" / "0100000000000000635232534e324358";
    write_bytes(acc / "bf2savefile.sav", make_fake_bf2_save(100u, 29u, 4012u, 7200u, false, true));
    write_bytes(acc / "irasavefile.sav", {1, 2, 3, 4});
    write_bytes(save_root / "account" / "0100000000000000635232534e324358.meta", {'m', 'e', 't', 'a'});
    stdfs::create_directories(save_root / "account" / "0100000000000000635232534e324358.work.9999");
    write_bytes(save_root / "cache" / "0" / "skip.bin", {9, 9, 9});

    bool busy = true, dirty = true;
    probe_save_dir_activity(save_root, &busy, &dirty);
    EXPECT_TRUE(!busy && !dirty);

    std::string err;
    const stdfs::path slot1 = slots_root / "slot_01";
    EXPECT_TRUE(snapshot_save_tree_atomic(save_root, slot1, &err));
    EXPECT_TRUE(!stdfs::exists(slot1 / "cache"));
    // Place a thumb.png in slot1 and verify restore ignores thumb.png (never leaks into active save_dir!).
    write_bytes(slot1 / "thumb.png", {0x89, 'P', 'N', 'G'});

    const SavePreview p1 = inspect_save_tree(slot1);
    EXPECT_TRUE(p1.has_base && p1.has_torna && p1.base_header_valid);
    EXPECT_EQ(p1.gold, 100u);
    EXPECT_EQ(p1.map_id, 29u);
    EXPECT_EQ(p1.chapter, 4u);
    EXPECT_EQ(p1.playtime_sec, 7200u);
    EXPECT_EQ(p1.lead_level, 99u);

    write_bytes(acc / "bf2savefile.sav", make_fake_bf2_save(5000u, 46u, 8025u, 36000u, true, true));

    // Dirty .work file MUST block restore!
    const stdfs::path dirty_file = save_root / "account" / "0100000000000000635232534e324358.work.9999" / "bf2savefile.sav";
    write_bytes(dirty_file, {1, 2, 3});
    EXPECT_TRUE(!restore_save_tree_safe(slot1, save_root, backups_root, "2026-12-22_20-15-00", nullptr, &err));
    stdfs::remove(dirty_file, ec);

    std::string safety_name;
    SlotEntry smeta{};
    smeta.is_torna = true;
    smeta.area_name = "伊拉王国";
    smeta.preview.lead_level = 42u;
    EXPECT_TRUE(restore_save_tree_safe(slot1, save_root, backups_root, "2026-12-22_20-15-00",
                                       &safety_name, &err, &smeta));
    EXPECT_TRUE(safety_name == "2026-12-22_20-15-00_pre_restore");
    EXPECT_TRUE(!stdfs::exists(save_root / "thumb.png"));
    EXPECT_TRUE(!stdfs::exists(save_root / "backup_meta.json"));

    ParsedSlotMeta read_smeta{};
    EXPECT_TRUE(read_backup_meta_file(backups_root / u8_to_path(safety_name), &read_smeta));
    EXPECT_TRUE(read_smeta.is_torna);
    EXPECT_TRUE(read_smeta.area_name == "伊拉王国");
    EXPECT_EQ(read_smeta.lead_level, 42u);

    // Pre-restore automatic rotation keeps newest 15 folders on disk.
    for (int i = 1; i <= 18; ++i) {
        char st[32];
        std::snprintf(st, sizeof st, "2026-12-%02d_10-00-00", i);
        EXPECT_TRUE(restore_save_tree_safe(slot1, save_root, backups_root, st, nullptr, &err));
    }
    int pre_cnt = 0;
    for (const auto& ent : stdfs::directory_iterator(backups_root, ec)) {
        if (ent.is_directory() && is_pre_restore_backup_name(path_to_u8(ent.path().filename()))) ++pre_cnt;
    }
    EXPECT_EQ(pre_cnt, kMaxPreRestoreBackups);

    const SavePreview active_after = inspect_save_tree(save_root);
    EXPECT_EQ(active_after.gold, 100u);
    EXPECT_EQ(active_after.map_id, 29u);
    EXPECT_EQ(active_after.chapter, 4u);

    const SavePreview safety_prev = inspect_save_tree(backups_root / u8_to_path(safety_name));
    EXPECT_TRUE(safety_prev.base_header_valid);
    EXPECT_EQ(safety_prev.gold, 5000u);
    EXPECT_EQ(safety_prev.map_id, 46u);
    EXPECT_EQ(safety_prev.chapter, 8u);
    EXPECT_TRUE(safety_prev.ng_plus);

    EXPECT_TRUE(!snapshot_save_tree_atomic(save_root, save_root / "sub", &err));

    stdfs::remove_all(tmp_base, ec);
}

}  // namespace

int main() {
    test_path_and_id_rules();
    test_full_bf2_parser_and_json_v2();
    test_wheel_and_scrollbar_math();
    test_downsample_16x9();
    test_gates_autosave_and_double_click();
    test_snapshot_restore_and_safety_backup_roundtrip();
    if (g_failures) {
        std::fprintf(stderr, "test_save_slots_logic: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_save_slots_logic: ALL PASS\n");
    return 0;
}
