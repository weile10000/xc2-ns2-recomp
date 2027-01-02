// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/xc2_hub_language.h"
#include "saves/xc2_save_slots.h"
#include "saves/xc2_travel_sequence.h"
#include "alvis/xc2_panel.h"
#include "alvis/xc2_inventory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/overlay_canvas.h"
#include "nxrt/play.h"
#include "nxrt/services.h"
#include "saves/xc2_save_slots_logic.h"
#include "ui/xc2_atlas_cache.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"
#include "ui/xc2_ui_sfx.h"
#include "xc2_game_state.h"
#include "xc2_party_logic.h"

namespace xc2::saves {
namespace {

namespace stdfs = std::filesystem;
constexpr const char* kTag = "xc2.saves";

// Verified Retail 3.0.1 RVAs (zero sites-main.txt changes: all hooks are vtable entries).
constexpr uint64_t kRvaGameAppletUpdate        = 0x149250ull;  // GameApplet::update(this, ctx)
constexpr uint64_t kRvaTitleMainScreenUpdate   = 0x1521f0ull;  // TitleStateMainScreen::onUpdate(state, title_ctx)
constexpr uint64_t kRvaTitleReloadSaveFromDisk = 0x14eea0ull;  // TitleStateMainScreen save reload from save:/
constexpr uint64_t kRvaReturnToTitle           = 0x38b5b0ull;  // System Menu return-to-title trigger(u16* flag)
constexpr uint64_t kRvaSyncBeforeSave          = 0x52f8b0ull;  // System Menu pre-save sync flag (called before 0x63cbc0)
constexpr uint64_t kRvaNativeSaveAsync         = 0x63cbc0ull;  // System Menu async save launcher(save_type = 0x16) -> u32 task_id
constexpr uint64_t kRvaNativeSaveTaskMain      = 0x63cc20ull;  // Async save worker fn enqueued by 0x63cbc0 / 0x63cee0
constexpr uint64_t kRvaNativeSaveTaskSub       = 0x63cf90ull;  // Async save worker fn enqueued by 0x63cf40
constexpr uint64_t kRvaTaskMgrHasFn            = 0x6415a0ull;  // TaskManager::hasPendingFn(fn_va) -> bit 0 (save-queue only; ignores bg streaming)
constexpr uint64_t kRvaTaskMgrHasId            = 0x641640ull;  // TaskManager::hasPendingTaskId(u32 id) -> bit 0 (used by System Menu save wait)

// Verified Retail 3.0.1 Skip Travel (mnu018_world_map & mnu087_dialog) RVAs (all hooks are vtable entries).
constexpr uint64_t kRvaCallSkipTravel          = 0x314f50ull;  // call_skiptravel()
constexpr uint64_t kRvaSeqMgrPtr               = 0x11a98c0ull; // sequence manager singleton (f_710038f4b0 queues MenuTask 0x59 at +8424)
constexpr uint64_t kRvaWorldMapCreate          = 0x531380ull;  // MenuWorldMap::onCreate(menu) [vtable]
constexpr uint64_t kRvaWorldMapDestroy         = 0x530fe0ull;  // MenuWorldMap::~MenuWorldMap(menu) [vtable 0]
constexpr uint64_t kRvaWorldMapDeletingDestroy = 0x531340ull;  // MenuWorldMap::~MenuWorldMap(menu) deleting [vtable 1]
constexpr uint64_t kRvaWorldMapZoneEvent       = 0x5346f0ull;  // LAY_zone_sellect::onEvent(widget, msg, handle) [vtable]
constexpr uint64_t kRvaWorldMapPointEvent      = 0x535fa0ull;  // LAY_point_sellect::onEvent(widget, msg, handle) [vtable]
constexpr uint64_t kRvaGetBdatTable            = 0x266940ull;  // get_bdat_table(u32 idx) -> void*
constexpr uint64_t kRvaFlagGet                 = 0x2a5a10ull;  // get_flag(u32 type, u32 idx) -> u32
constexpr uint64_t kRvaSetSelectedMapId        = 0x3e6c30ull;  // set_selected_map_id(u32 map_id)
constexpr uint64_t kRvaGetSelectedMapId        = 0x3e6c70ull;  // get_selected_map_id() -> u32
constexpr uint64_t kRvaTitanUnlocked           = 0x539020ull;  // is_titan_unlocked(u32 map_id, void* out) -> bool
constexpr uint64_t kRvaTitanCanEnter           = 0x534580ull;  // can_enter_titan(u32 map_id) -> bool
constexpr uint64_t kRvaPopulateTitanList       = 0x532400ull;  // populate_titan_list(list*)
constexpr uint64_t kRvaPopulateZoneList        = 0x5324e0ull;  // populate_zone_list(menu*, zone_list*) -> bool
constexpr uint64_t kRvaListPush24              = 0x532700ull;  // list_push_24(list*, const item24*)
constexpr uint64_t kRvaVecResize8              = 0x532860ull;  // vec_resize_8(vec*, u32 count, const u64* init)
constexpr uint64_t kRvaSortPointList           = 0x3f95f0ull;  // sort_point_list(list*)
constexpr uint64_t kRvaLandmarkCanJump         = 0x537040ull;  // can_skip_travel_landmark(const item24*) -> bool
constexpr uint64_t kRvaGmkFindMapSet           = 0x662c60ull;  // gmk_find_set(gmk_mgr*, u32 map_id) -> u32
constexpr uint64_t kRvaGmkGetBdatEntry         = 0x662810ull;  // gmk_get_bdat_entry(gmk_mgr*, u32 set_id, u32 kind) -> void*
constexpr uint64_t kRvaGmkBdatDeref            = 0x74cae0ull;  // gmk_bdat_deref(entry*) -> void*
constexpr uint64_t kRvaBdatIdTop               = 0x74d990ull;  // bdat_id_top(bdat*) -> u32
constexpr uint64_t kRvaBdatRowCount            = 0x74d980ull;  // bdat_row_count(bdat*) -> u32
constexpr uint64_t kRvaBdatReadCol             = 0x74ce20ull;  // bdat_read_col(bdat*, const char* col, u32 row_id) -> u64
constexpr uint64_t kRvaUiListCount             = 0x776e90ull;  // ui_list_count(list*) -> u32
constexpr uint64_t kRvaUiListSetSel            = 0x776d30ull;  // ui_list_set_sel(list*, u32 idx)
constexpr uint64_t kRvaUiListGetSel            = 0x777020ull;  // ui_list_get_sel(list*, u32 mode) -> u32
constexpr uint64_t kRvaUiLayoutOpen            = 0x7891c0ull;  // ui_layout_open(ref*, u32 handle)
constexpr uint64_t kRvaUiLayoutClose           = 0x7892a0ull;  // ui_layout_close(ref*)
constexpr uint64_t kRvaUiLayoutFindChild       = 0x789e30ull;  // ui_layout_find_child(ref*, const char* name) -> u32
constexpr uint64_t kRvaUiPostMsg               = 0x788100ull;  // ui_post_msg(queue*, u32 target, const msg*, float delay)
constexpr uint64_t kRvaDialogOpenCustom        = 0x45db30ull;  // dialog_open_custom(dialog_helper*, const DialogDesc*)
constexpr uint64_t kRvaDialogOpenPreset        = 0x45ddb0ull;  // dialog_open_preset(dialog_helper*, u32 id, u32 arg2)
constexpr uint64_t kRvaDialogBindParent        = 0x3e1460ull;  // dialog_bind_parent(dialog_helper*, u32 parent_handle)
constexpr uint64_t kRvaMenuPopFocus            = 0x3e1a30ull;  // menu_pop_focus()
constexpr uint64_t kRvaMenuHideFooter          = 0x4ea230ull;  // menu_hide_footer(u32 handle, 0, 0, 0)
constexpr uint64_t kRvaMenuClose               = 0x3e20a0ull;  // menu_close(u32 root_handle, u32 arg1, u32 arg2)
constexpr uint64_t kRvaGotGmkMgr               = 0xe682c8ull;  // GOT slot -> gmk_bdat_mgr*
constexpr uint64_t kRvaGotUiMsgQueue           = 0xe6a260ull;  // GOT slot -> ui_msg_queue*
constexpr uint64_t kRvaStrLayZonemap           = 0xc1ae18ull;  // "LAY_zonemap"
constexpr uint64_t kRvaStrLayIconFilter        = 0xc2740dull;  // "LAY_icon_filter"
constexpr uint64_t kRvaStrLayPointSelect       = 0xc10a00ull;  // "LAY_point_sellect"
constexpr uint64_t kRvaStrColMenuGroup         = 0xc08047ull;  // "menuGroup"
constexpr uint64_t kRvaStrColMapJumpId         = 0xc1a59dull;  // "MAPJUMPID"
constexpr uint64_t kRvaStrColMsgId             = 0xc076e7ull;  // "MSGID"
constexpr uint64_t kRvaStrColStoffCndId        = 0xc1ff1full;  // "stoff_cndID"
constexpr uint64_t kRvaStrColMenuPriority      = 0xc096faull;  // "menuPriority"

constexpr uint64_t kRvaReturnTitleGuardU64     = 0x11a9858ull; // u64 == 0 required by f_710038b5b0
constexpr uint64_t kRvaGfDataSingleton         = 0x0f2d2c0ull; // GfData::s_instance (f_7100272ca0 / f_7100272ce0)

constexpr uint64_t kGfDataOffBaseSave          = 0x000020ull;  // base_save_data inside GfData
constexpr uint64_t kGfDataOffIraSave           = 0x126e28ull;  // ira_save_data inside GfData (1204224 + 3624)
constexpr uint64_t kBaseOffPartyVanguard       = 0x0e9884ull;  // f_7100298f10(slot, 0): active party Vanguard (u16, stride 6)
constexpr uint64_t kBaseOffScenarioFlag        = 0x104bc6ull;  // f_7100278020 / f_71003504e0: u16 scenario flag (file +0x104bd6)
constexpr uint64_t kBaseOffPlayTimeSec         = 0x1067d4ull;  // base_save_data playtime seconds
constexpr uint64_t kBaseOffNgPlus              = 0x10ae81ull;  // base_save_data NG+ flag
constexpr uint64_t kIraOffPartyRear1           = 0x010d04ull;  // f_7100298f10(slot, 1): Torna Rear Guard 1 (u16, stride 6)
constexpr uint64_t kIraOffPartyRear2           = 0x010d40ull;  // f_7100298f10(slot, 2): Torna Rear Guard 2 (u16, stride 6)
constexpr uint64_t kIraOffDriverStride         = 0x000dacull;  // Torna CHR_Dr (17..25) struct stride inside ira_save_data
constexpr uint64_t kIraOffDriverLevel          = 0x000094ull;  // +148 (matches base +44 +148 = 0xC0 -> file 0xD0)

constexpr uint32_t kNativeSaveTypeMain         = 0x16u;
constexpr uint32_t kTitleActionContinue        = 2u;
constexpr uint32_t kTitleActionChangeGameType  = 7u;
constexpr uint32_t kTitleStatePlayGame         = 6u;
constexpr uint32_t kTitleStateChangeGameType   = 10u;
constexpr int      kVisibleCards               = 4;
constexpr uint32_t kFaceAtlasCellPx            = 256u;

enum class SubPane : int {
    Manual = 0,
    AutoSave = 1,
    Backups = 2,
};

enum class ConfirmKind : int {
    None = 0,
    OverwriteManual = 1,
    LoadSlot = 2,
    DeleteSlot = 3,
    DeleteBackup = 4,
    ReturnToTitle = 5,
};

enum class NativeSavePhase : int {
    Idle = 0,
    Requested = 1,
    WaitingGuestTask = 2,
    GuestDone = 3,
    Failed = 4,
};

enum class HotLoadPhase : int {
    Idle = 0,
    TriggerReturnTitle = 1,
    TriggerTitleReload = 2,
    WaitingTitleIntercept = 3,
    Completed = 4,
    Failed = 5,
    TriggerReturnTitleOnly = 6,
    ReturnTitleCompleted = 7,
};

struct LiveTornaSnapshot {
    bool valid = false;
    uint32_t gold = 0;
    uint32_t map_id = 0;
    uint32_t chapter = 0;
    uint32_t playtime_sec = 0;
    uint16_t lead_level = 0;
    bool ng_plus = false;
    std::array<logic::PartyGroup, 3> party_groups{};
};

struct GuestBridge {
    std::atomic<uint64_t> main_base{0};
    std::atomic<bool> armed{false};

    // Original chained HLE/lifted handlers.
    nxrt::HleFn orig_applet_update = nullptr;
    nxrt::HleFn orig_title_update = nullptr;
    nxrt::HleFn orig_world_map_create = nullptr;
    nxrt::HleFn orig_world_map_destroy = nullptr;
    nxrt::HleFn orig_world_map_deleting_destroy = nullptr;
    nxrt::HleFn orig_world_map_zone_event = nullptr;
    nxrt::HleFn orig_world_map_point_event = nullptr;

    // Live guest state published every frame by GameApplet::update.
    static_assert(std::atomic<xc2::game::FieldFrame>::is_always_lock_free);
    std::atomic<xc2::game::FieldFrame> field{};
    std::atomic<bool> save_task_busy{false};
    std::atomic<uint64_t> codex_visit{0};
    std::atomic<uint64_t> session{1};
    std::mutex travel_mu;
    TravelRequest pending_travel{};
    bool pending_travel_ready = false;
    std::atomic<uint64_t> travel_cancelled{0}, travel_completed{0};
    // Only touched on the game thread. Never dereference a retired task.
    uint64_t jump_task = 0, jump_serial = 0, jump_session = 0;
    unsigned jump_wait = 0;

    // Game-thread-only Skip Travel orchestration state (4A.2).
    enum class MapStage : int { None = 0, WantConfirm = 1, ConfirmOpen = 2, CursorOnly = 3, Done = 4 };
    struct ActiveTravelMenu {
        bool active = false;
        bool confirmed = false;
        bool suppress_zone_103 = false;
        uint64_t menu = 0;
        uint64_t serial = 0;
        uint32_t target_map = 0;
        uint32_t landmark_row = 0;
        uint32_t menu_group = 0;
        uint32_t jump_id = 0;
        uint32_t msg_id = 0;
        MapStage stage = MapStage::None;
    };
    TravelRequest armed_travel{};
    bool has_armed_travel = false;
    unsigned travel_wait = 0;       // frames waiting for clean field state before call_skiptravel
    unsigned travel_open_grace = 0; // frames waiting for MenuWorldMap::onCreate after call_skiptravel
    ActiveTravelMenu active_map{};
    bool last_title = false; // game thread only
    void publish_field(uint32_t id, bool torna, bool title) {
        const auto previous = codex_visit.load();
        const uint64_t key = id | (uint64_t(id && torna) << 32);
        if ((previous & 0x1ffffffffull) == key && last_title == title) return;
        std::lock_guard lock(codex_prog_mu);
        if (title && !last_title) ++session;
        last_title = title;
        codex_visit.store((((previous >> 33) + 1) << 33) | key);
        codex_prog = {};
        codex_disk_probed = false;
        last_codex_guest_sample = {};
        codex_prog_rev.fetch_add(1, std::memory_order_release);
    }

    std::mutex live_mu;
    LiveTornaSnapshot live_torna{};

    // Read-only World Codex progress snapshot sampled from GfData (~1 s cadence) or disk .sav on Title Screen.
    std::mutex codex_prog_mu;
    xc2::codex::LiveProgressSnapshot codex_prog{};
    std::atomic<uint64_t> codex_prog_rev{0};
    std::chrono::steady_clock::time_point last_codex_guest_sample{};
    std::chrono::steady_clock::time_point last_codex_disk_probe{};
    xc2::codex::LiveProgressSnapshot codex_disk_prog{};
    bool codex_disk_probed = false;

    // Title screen state tracked by wrap_title_main_screen_update.
    std::atomic<bool> in_title_screen{false};
    std::atomic<uint32_t> title_ready_frames{0};
    std::atomic<uint64_t> title_ctx{0};

    // Cross-thread state machines (present thread <-> guest thread).
    std::atomic<int> native_save_phase{static_cast<int>(NativeSavePhase::Idle)};
    std::atomic<int> hotload_phase{static_cast<int>(HotLoadPhase::Idle)};
    std::atomic<bool> hotload_want_torna{false};
    std::atomic<bool> hotload_did_switch{false};
    uint32_t guest_save_task_id = 0xFFFFFFFFu;
    uint32_t guest_save_wait_frames = 0;
};

GuestBridge& bridge() {
    static GuestBridge g;
    return g;
}

bool capture_live_torna_snapshot_guest(uint64_t mb, LiveTornaSnapshot& out) {
    out = {};
    if (!mb) return false;
    const uint64_t gf = xc2::game::deref_ptr(mb + kRvaGfDataSingleton);
    if (!gf) return false;
    const uint64_t base_sd = gf + kGfDataOffBaseSave;
    const uint64_t ira_sd = gf + kGfDataOffIraSave;
    if (!nxrt::mem::is_mapped(base_sd, 0x10B000u) || !nxrt::mem::is_mapped(ira_sd, 0x10D80u)) return false;

    auto is_torna_hero = [](uint16_t id) { return id >= 17u && id <= 25u; };
    bool any_member = false;
    for (size_t s = 0; s < 3u; ++s) {
        uint16_t v = 0, r1 = 0, r2 = 0;
        xc2::game::read_guest(base_sd + kBaseOffPartyVanguard + s * 6ull, v);
        xc2::game::read_guest(ira_sd + kIraOffPartyRear1 + s * 6ull, r1);
        xc2::game::read_guest(ira_sd + kIraOffPartyRear2 + s * 6ull, r2);
        if (!is_torna_hero(v)) continue;
        out.party_groups[s].driver_id = v;
        size_t bi = 0;
        if (is_torna_hero(r1) && r1 != v) out.party_groups[s].blades[bi++] = r1;
        if (is_torna_hero(r2) && r2 != v && r2 != r1) out.party_groups[s].blades[bi++] = r2;
        any_member = true;
    }
    if (!any_member) return false;

    uint32_t gold = 0, map_id = 0, pt = 0;
    uint16_t scen = 0;
    uint8_t ng = 0;
    if (xc2::game::read_guest(base_sd + 0x00ull, gold) && gold <= 999999999u) out.gold = gold;
    if (xc2::game::read_guest(base_sd + 0x04ull, map_id)) out.map_id = map_id;
    if (xc2::game::read_guest(base_sd + kBaseOffScenarioFlag, scen)) {
        out.chapter = logic::chapter_from_scenario_flag(scen);
    }
    if (xc2::game::read_guest(base_sd + kBaseOffPlayTimeSec, pt) && pt <= 36000000u) out.playtime_sec = pt;
    if (xc2::game::read_guest(base_sd + kBaseOffNgPlus, ng)) out.ng_plus = (ng != 0u);

    const uint16_t lead_id = out.party_groups[0].driver_id;
    if (is_torna_hero(lead_id)) {
        uint16_t lv = 0;
        const uint64_t lv_addr = ira_sd + static_cast<uint64_t>(lead_id - 17u) * kIraOffDriverStride + kIraOffDriverLevel;
        if (xc2::game::read_guest(lv_addr, lv) && lv >= 1u && lv <= 99u) {
            out.lead_level = lv;
        }
    }
    out.valid = true;
    return true;
}

bool capture_codex_progress_guest(uint64_t mb, bool cur_ira, xc2::codex::LiveProgressSnapshot& out) {
    out = {};
    if (!mb) return false;
    const uint64_t gf = xc2::game::deref_ptr(mb + kRvaGfDataSingleton);
    if (!gf) return false;
    const uint64_t base_sd = gf + kGfDataOffBaseSave;
    if (!nxrt::mem::is_mapped(base_sd, 0x10B000u)) return false;

    // The complete base range was checked above. No Guest pointer escapes this tick.
    const size_t progress_size = !cur_ira && nxrt::mem::is_mapped(base_sd, xc2::arts::Extent)
                               ? xc2::arts::Extent : 0x10B000u;
    if (!xc2::codex::parse_base_progress(reinterpret_cast<const uint8_t*>(base_sd), progress_size,
                                         out, xc2::codex::ProgressSource::Live, cur_ira)) return false;
    constexpr size_t discovery = 0xfbbc4u + 4u * (0xc7d9u / 32u);
    static_assert(discovery + sizeof(out.landmark_flags) <= 0x10B000u);
    std::memcpy(out.landmark_flags.data(), reinterpret_cast<const void*>(base_sd + discovery),
                sizeof(out.landmark_flags));
    if (cur_ira) {
        const uint64_t ira_sd = gf + kGfDataOffIraSave;
        if (nxrt::mem::is_mapped(ira_sd, 0x10D80u)) {
            auto push_torna_hero = [&](uint16_t h) {
                if (h >= 17u && h <= 19u) {
                    xc2::codex::push_unique_u16(out.active_party_drivers, h);
                } else if (const uint16_t bid = xc2::codex::torna_hero_to_blade_id(h); bid != 0u) {
                    xc2::codex::push_unique_u16(out.active_party_blades, bid);
                }
            };
            for (size_t s = 0; s < 3u; ++s) {
                uint16_t v = 0, r1 = 0, r2 = 0;
                xc2::game::read_guest(base_sd + kBaseOffPartyVanguard + s * 6ull, v);
                xc2::game::read_guest(ira_sd + kIraOffPartyRear1 + s * 6ull, r1);
                xc2::game::read_guest(ira_sd + kIraOffPartyRear2 + s * 6ull, r2);
                push_torna_hero(v);
                push_torna_hero(r1);
                push_torna_hero(r2);
                for (uint16_t driver : {v, r1, r2}) {
                    if (driver < 17 || driver > 19) continue;
                    out.party_slots[driver] = {xc2::codex::torna_hero_to_blade_id(v),
                                              xc2::codex::torna_hero_to_blade_id(r1),
                                              xc2::codex::torna_hero_to_blade_id(r2)};
                }
            }
        }
    }
    return true;
}

bool probe_disk_codex_progress(xc2::codex::LiveProgressSnapshot& out) {
    out = {};
    std::string sr = nxrt::services::save_dir();
    if (sr.empty()) sr = nxrt::config_get_str("fs", "save_dir", "work/save");
    const stdfs::path root = logic::u8_to_path(sr);
    std::error_code ec;
    if (!stdfs::is_directory(root, ec)) return false;

    stdfs::path best_path;
    int64_t best_mtime = -1;
    for (stdfs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        const std::string name = logic::path_to_u8(it->path().filename());
        if (logic::is_transient_name(name)) {
            if (it->is_directory(e2)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(e2) || name != "bf2savefile.sav") continue;
        const std::string rel = logic::path_to_u8(stdfs::relative(it->path(), root, e2));
        if (e2 || !logic::is_backed_up_rel(rel)) continue;
        const auto ft = stdfs::last_write_time(it->path(), e2);
        const int64_t mt = e2 ? 0 : static_cast<int64_t>(ft.time_since_epoch().count());
        if (best_path.empty() || mt > best_mtime) {
            best_mtime = mt;
            best_path = it->path();
        }
    }
    if (best_path.empty()) return false;
    return xc2::codex::inspect_bf2_save_codex_progress(best_path, out);
}

// Checks ONLY whether an actual native save task (0x63cc20 or 0x63cf90) is queued/running in TaskManager.
// Unlike f_7100641520(0), f_71006415a0 never tail-calls f_7100659d40 (general asset/streaming I/O), so Title Screen
// and free-roam asset streaming never cause false-positive "save busy" locks.
bool query_native_save_busy_guest(::Ctx* c, uint64_t mb) {
    if (!c || !mb) return false;
    const ::Ctx saved = *c;
    c->x[0] = mb + kRvaNativeSaveTaskMain;
    nxrt::dispatch_call(c, mb + kRvaTaskMgrHasFn);
    bool busy = (c->x[0] & 1ull) != 0;
    if (!busy) {
        *c = saved;
        c->x[0] = mb + kRvaNativeSaveTaskSub;
        nxrt::dispatch_call(c, mb + kRvaTaskMgrHasFn);
        busy = (c->x[0] & 1ull) != 0;
    }
    *c = saved;
    return busy;
}

// Exact System Menu completion probe (f_710050f970): returns true while `task_id` is still queued/executing.
bool query_task_id_active_guest(::Ctx* c, uint64_t mb, uint32_t task_id) {
    if (!c || !mb || task_id == 0xFFFFFFFFu) return false;
    const ::Ctx saved = *c;
    c->x[0] = task_id;
    nxrt::dispatch_call(c, mb + kRvaTaskMgrHasId);
    const bool active = (c->x[0] & 1ull) != 0;
    *c = saved;
    return active;
}

constexpr auto read_sequence = [](uint64_t addr, auto& value) {
    return game::read_guest(addr, value);
};

std::optional<bool> alvis_io_idle();

void wrap_game_applet_update(::Ctx* c) {
    auto& g = bridge();
    const uint64_t mb = g.main_base.load(std::memory_order_relaxed);
    if (mb && c) {
        const auto fs = xc2::game::sample_field(mb);
        const bool in_battle = fs.in_battle, in_event = fs.in_event;
        const bool merc = fs.block == xc2::game::FieldBlock::MercAssault;
        const uint32_t map_id = fs.map_id;

        const bool raw_on_title = g.in_title_screen.load(std::memory_order_acquire);
        if (raw_on_title) {
            const uint32_t cur_tf = g.title_ready_frames.load(std::memory_order_relaxed);
            if (cur_tf < 60u) g.title_ready_frames.store(cur_tf + 1u, std::memory_order_release);
        } else {
            g.title_ready_frames.store(0u, std::memory_order_release);
        }
        const bool on_title = raw_on_title && (g.title_ready_frames.load(std::memory_order_acquire) >= 2u);
        const int save_ph = g.native_save_phase.load(std::memory_order_acquire);
        const int load_ph = g.hotload_phase.load(std::memory_order_acquire);

        // Fast, pure read-only check on TaskManager's ring buffer every frame so both Hub UI and background
        // Auto-Save always observe identical, zero-false-positive save busy state.
        const bool save_fn_busy = query_native_save_busy_guest(c, mb);
        const bool own_task_active =
            (save_ph == static_cast<int>(NativeSavePhase::WaitingGuestTask)) &&
            query_task_id_active_guest(c, mb, g.guest_save_task_id);
        const bool busy = save_fn_busy || own_task_active;

        const bool cur_ira = fs.torna;
        g.field.store(fs, std::memory_order_relaxed);
        g.publish_field(raw_on_title || load_ph != static_cast<int>(HotLoadPhase::Idle) ? 0 : map_id, cur_ira, raw_on_title);
        g.save_task_busy.store(busy, std::memory_order_relaxed);

        if (g.jump_task) {
            if (g.jump_session != travel_session() || !g.jump_wait) {
                g.travel_cancelled.store(g.jump_serial);
                g.jump_task = 0;
            } else if (sequence::jump_retired(read_sequence, game::deref_ptr(mb + kRvaSeqMgrPtr), g.jump_task)) {
                g.travel_completed.store(g.jump_serial);
                NXLOG_I(kTag, "native skip travel sequence finished (serial=%llu)",
                        static_cast<unsigned long long>(g.jump_serial));
                g.jump_task = 0;
            } else --g.jump_wait;
        }

        // Retail call_skiptravel callback, registered at +314a84. It consumes
        // no arguments and runs the native permission checks and menu flow.
        // Never bypass native restrictions or write landmark discovery flags.
        {
            std::lock_guard<std::mutex> tlk(g.travel_mu);
            if (g.pending_travel_ready) {
                g.jump_task = 0;
                g.armed_travel = g.pending_travel;
                g.pending_travel = {};
                g.pending_travel_ready = false;
                g.has_armed_travel = g.armed_travel.visit != 0;
                g.travel_wait = g.has_armed_travel ? 45u : 0u;
                g.travel_open_grace = 0;
            }
        }
        if (g.travel_open_grace) {
            if (g.armed_travel.visit != codex_field().token) g.travel_open_grace = 1;
            --g.travel_open_grace;
            if (!g.travel_open_grace && g.has_armed_travel) {
                const uint64_t cancelled_ser = g.armed_travel.serial;
                g.has_armed_travel = false;
                g.armed_travel = {};
                if (cancelled_ser) g.travel_cancelled.store(cancelled_ser, std::memory_order_release);
                NXLOG_I(kTag, "native skip travel menu did not open (rejected by game state), cancelled serial=%llu",
                        static_cast<unsigned long long>(cancelled_ser));
                ui::push_toast(ui::tr("当前无法跳跃旅行", "Skip Travel currently unavailable"),
                               ui::tr("请稍后重试或从原菜单查看", "Try again later or check the game menu"));
            }
        }
        if (g.travel_wait) {
            --g.travel_wait;
            if (raw_on_title || load_ph != int(HotLoadPhase::Idle) || in_event || in_battle ||
                !g.has_armed_travel || g.armed_travel.visit != g.codex_visit.load() || merc || ui::quick_hub_open()) {
                if (g.has_armed_travel && g.armed_travel.serial) {
                    g.travel_cancelled.store(g.armed_travel.serial, std::memory_order_release);
                }
                g.travel_wait = 0;
                g.has_armed_travel = false;
                g.armed_travel = {};
            } else if (g.travel_wait < 42 && !busy && save_ph == int(NativeSavePhase::Idle) &&
                       fs.block == game::FieldBlock::None && nxrt::fn_lookup(mb + kRvaCallSkipTravel)) {
                g.travel_wait = 0;
                const uint64_t seq_mgr = xc2::game::deref_ptr(mb + kRvaSeqMgrPtr);
                uint32_t seq_q_before = 0;
                const bool have_seq = seq_mgr && game::read_guest(seq_mgr + 0x20e8, seq_q_before);
                const ::Ctx saved = *c;
                nxrt::dispatch_call(c, mb + kRvaCallSkipTravel);
                const bool accepted = uint32_t(c->x[0]) == 1;
                *c = saved;
                const bool queued = accepted && have_seq && sequence::new_travel_task(read_sequence, mb, seq_mgr, true, seq_q_before);
                if (queued) {
                    // Screen fade-out (~14 ticks at 30 Hz = ~470 ms) + async mnu018_world_map archive load can
                    // easily exceed 16 ticks (~530 ms); give a generous 180-tick (~6 s at 30 Hz) safety window.
                    g.travel_open_grace = 180u;
                    NXLOG_I(kTag, "requested native skip travel menu from map=%u -> target_map=%u lm_row=%u grp=%u (task=0x59)",
                            map_id, g.armed_travel.target_map, g.armed_travel.landmark_row, g.armed_travel.menu_group);
                } else {
                    const uint64_t cancelled_ser = g.armed_travel.serial;
                    g.has_armed_travel = false;
                    g.armed_travel = {};
                    g.travel_open_grace = 0;
                    if (cancelled_ser) g.travel_cancelled.store(cancelled_ser, std::memory_order_release);
                    NXLOG_I(kTag, "call_skiptravel rejected immediately on map=%u (seq_q=%u), cancelled serial=%llu",
                            map_id, seq_q_before, static_cast<unsigned long long>(cancelled_ser));
                    ui::push_toast(ui::tr("当前无法跳跃旅行", "Skip Travel currently unavailable"),
                                   ui::tr("请稍后重试或从原菜单查看", "Try again later or check the game menu"));
                }
            } else if (!g.travel_wait) {
                if (g.has_armed_travel && g.armed_travel.serial) {
                    g.travel_cancelled.store(g.armed_travel.serial, std::memory_order_release);
                }
                g.has_armed_travel = false;
                g.armed_travel = {};
                NXLOG_I(kTag, "skip travel menu unavailable (block=%d busy=%d)",
                        int(fs.block), int(busy));
                ui::push_toast(ui::tr("当前无法跳跃旅行", "Skip Travel currently unavailable"),
                               ui::tr("请稍后重试或从原菜单操作", "Try again later or use the game menu"));
            }
        }

        // Snapshot live Torna party & stats when Hub is open or saving in Torna (read-only).
        if (cur_ira && !on_title &&
            (xc2::ui::quick_hub_open() ||
             save_ph == static_cast<int>(NativeSavePhase::Requested) ||
             save_ph == static_cast<int>(NativeSavePhase::WaitingGuestTask))) {
            LiveTornaSnapshot snap{};
            if (capture_live_torna_snapshot_guest(mb, snap)) {
                std::lock_guard<std::mutex> llk(g.live_mu);
                g.live_torna = snap;
            }
        }

        // Read-only World Codex progress sample (~1 s interval in-game, faster when F2 Hub is open).
        if (!raw_on_title && map_id != 0u && load_ph == static_cast<int>(HotLoadPhase::Idle)) {
            const auto now_tp = std::chrono::steady_clock::now();
            const auto interval = xc2::ui::quick_hub_open()
                                      ? std::chrono::milliseconds(500)
                                      : std::chrono::milliseconds(1200);
            bool need_sample = false;
            {
                std::lock_guard<std::mutex> clk(g.codex_prog_mu);
                need_sample = now_tp - g.last_codex_guest_sample >= interval;
                if (need_sample) g.last_codex_guest_sample = now_tp;
            }
            if (need_sample) {
                xc2::codex::LiveProgressSnapshot snap{};
                if (!capture_codex_progress_guest(mb, cur_ira, snap)) snap = {};
                {
                    std::lock_guard<std::mutex> clk(g.codex_prog_mu);
                    if (g.codex_prog != snap) {
                        g.codex_prog = std::move(snap);
                        g.codex_prog_rev.fetch_add(1, std::memory_order_release);
                    }
                }
            }
        }

        if (logos::panel.active.load() || inventory::active()) {
            const bool live = !raw_on_title && map_id && !cur_ira && load_ph == int(HotLoadPhase::Idle);
            const auto gf = live ? game::deref_ptr(mb + kRvaGfDataSingleton) : 0;
            const bool safe = live && !busy && save_ph == int(NativeSavePhase::Idle) &&
                fs.block == game::FieldBlock::None && !in_battle && !in_event &&
                !g.jump_task && !g.travel_wait && !g.has_armed_travel && !g.active_map.active &&
                !g.travel_open_grace && ui::quick_hub_open();
            // A manual backup can hold the save mutex across several frames.
            // Defer on contention, never block the guest or treat it as permission.
            const auto idle = alvis_io_idle();
            if (idle || !safe) {
                const auto visit = live ? g.codex_visit.load() : 0;
                const auto base = gf ? gf + kGfDataOffBaseSave : 0;
                bool writable = safe && idle.value_or(false);
                {
                    std::lock_guard guard(g.travel_mu);
                    writable = writable && !g.pending_travel_ready;
                }
                if (logos::panel.active.load()) {
                    std::lock_guard guard(g.codex_prog_mu);
                    logos::panel.sample(mb, visit, base, writable, g.codex_prog);
                }
                if (inventory::active())
                    inventory::sample(c, mb, visit, base, writable, logos::panel.supported.load(),
                                      logos::panel.inventory_edits.load());
            }
        }

        // 1. Native async save state machine (matches System Menu Save: f_710052f8b0 + f_710063cbc0(0x16) + f_7100641640(id)).
        if (save_ph == static_cast<int>(NativeSavePhase::Requested)) {
            if (!on_title && map_id != 0u && fs.block == xc2::game::FieldBlock::None &&
                !in_battle && !in_event && !merc && !busy) {
                const ::Ctx saved = *c;
                nxrt::dispatch_call(c, mb + kRvaSyncBeforeSave);
                c->x[0] = kNativeSaveTypeMain;
                nxrt::dispatch_call(c, mb + kRvaNativeSaveAsync);
                const uint32_t tid = static_cast<uint32_t>(c->x[0]);
                *c = saved;
                if (tid == 0xFFFFFFFFu) {
                    g.guest_save_task_id = 0xFFFFFFFFu;
                    g.native_save_phase.store(static_cast<int>(NativeSavePhase::Failed), std::memory_order_release);
                    NXLOG_W(kTag, "native async save enqueue returned invalid task_id (map=%u)", map_id);
                } else {
                    g.guest_save_task_id = tid;
                    g.guest_save_wait_frames = 0;
                    g.native_save_phase.store(static_cast<int>(NativeSavePhase::WaitingGuestTask),
                                              std::memory_order_release);
                    NXLOG_I(kTag, "dispatched native async save (type=0x%x, task_id=%u, map=%u)",
                            kNativeSaveTypeMain, tid, map_id);
                }
            } else {
                g.native_save_phase.store(static_cast<int>(NativeSavePhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "native save rejected on guest thread (title=%d map=%u block=%d battle=%d event=%d merc=%d busy=%d)",
                        on_title ? 1 : 0, map_id, static_cast<int>(fs.block), in_battle ? 1 : 0,
                        in_event ? 1 : 0, merc ? 1 : 0, busy ? 1 : 0);
            }
        } else if (save_ph == static_cast<int>(NativeSavePhase::WaitingGuestTask)) {
            ++g.guest_save_wait_frames;
            if (g.guest_save_wait_frames >= 2u && !own_task_active && !save_fn_busy) {
                const uint32_t done_id = g.guest_save_task_id;
                g.guest_save_task_id = 0xFFFFFFFFu;
                g.native_save_phase.store(static_cast<int>(NativeSavePhase::GuestDone), std::memory_order_release);
                NXLOG_I(kTag, "native async save finished on guest (task_id=%u, %u frames)", done_id, g.guest_save_wait_frames);
            } else if (g.guest_save_wait_frames > 900u) {
                g.guest_save_task_id = 0xFFFFFFFFu;
                g.native_save_phase.store(static_cast<int>(NativeSavePhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "native async save timed out after %u frames", g.guest_save_wait_frames);
            }
        }

        // 2. Seamless Hot-Load trigger (in-game returnTitle OR Title-Screen soft reload).
        if (load_ph == static_cast<int>(HotLoadPhase::TriggerReturnTitle)) {
            uint64_t guard = 1;
            const bool guard_ok = xc2::game::read_guest(mb + kRvaReturnTitleGuardU64, guard) && guard == 0;
            const uint64_t flag_addr = (c->x[31] & ~0xfull) - 0x40ull;
            if (guard_ok && !busy && nxrt::mem::is_mapped(flag_addr, 16)) {
                const uint16_t zero = 0;
                xc2::game::write_guest(flag_addr, zero);
                const ::Ctx saved = *c;
                c->x[0] = flag_addr;
                nxrt::dispatch_call(c, mb + kRvaReturnToTitle);
                *c = saved;
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::WaitingTitleIntercept),
                                      std::memory_order_release);
                NXLOG_I(kTag, "hot-load: triggered native returnToTitle (f_710038b5b0)");
            } else {
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "hot-load: returnToTitle guard blocked (guard=0x%llx busy=%d)",
                        static_cast<unsigned long long>(guard), busy ? 1 : 0);
            }
        } else if (load_ph == static_cast<int>(HotLoadPhase::TriggerTitleReload)) {
            const uint64_t tctx = g.title_ctx.load(std::memory_order_acquire);
            if (on_title && tctx && nxrt::mem::is_mapped(tctx, 544)) {
                const uint8_t one = 1;
                xc2::game::write_guest(tctx + 141ull, one);
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::WaitingTitleIntercept),
                                      std::memory_order_release);
                NXLOG_I(kTag, "hot-load: triggered TitleScreen soft reload (ctx=0x%llx +141=1)",
                        static_cast<unsigned long long>(tctx));
            } else {
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "hot-load: TitleScreen reload unavailable (on_title=%d ctx=0x%llx)",
                        on_title ? 1 : 0, static_cast<unsigned long long>(tctx));
            }
        } else if (load_ph == static_cast<int>(HotLoadPhase::TriggerReturnTitleOnly)) {
            uint64_t guard = 1;
            const bool guard_ok = xc2::game::read_guest(mb + kRvaReturnTitleGuardU64, guard) && guard == 0;
            const uint64_t flag_addr = (c->x[31] & ~0xfull) - 0x40ull;
            if (!on_title && guard_ok && !busy && nxrt::mem::is_mapped(flag_addr, 16)) {
                const uint16_t zero = 0;
                xc2::game::write_guest(flag_addr, zero);
                const ::Ctx saved = *c;
                c->x[0] = flag_addr;
                nxrt::dispatch_call(c, mb + kRvaReturnToTitle);
                *c = saved;
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::ReturnTitleCompleted),
                                      std::memory_order_release);
                NXLOG_I(kTag, "return-to-title: triggered native returnToTitle (f_710038b5b0)");
            } else {
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "return-to-title: guard blocked (on_title=%d guard=0x%llx busy=%d)",
                        on_title ? 1 : 0, static_cast<unsigned long long>(guard), busy ? 1 : 0);
            }
        }
    }

    // Flush queued official XC2 Menu SE cues cleanly on the guest thread (works on Title Screen & In-Game).
    if (mb && c) {
        xc2::ui::sfx::flush_guest(c, mb);
    }

    if (g.orig_applet_update) g.orig_applet_update(c);
}

void wrap_title_main_screen_update(::Ctx* c) {
    auto& g = bridge();
    const uint64_t mb = g.main_base.load(std::memory_order_relaxed);
    const uint64_t state = c ? c->x[0] : 0;
    const uint64_t tctx = c ? c->x[1] : 0;

    if (mb && c && state && tctx &&
        g.hotload_phase.load(std::memory_order_acquire) == static_cast<int>(HotLoadPhase::WaitingTitleIntercept)) {
        const bool cur_ira = xc2::game::is_torna(mb);
        const bool want_torna = g.hotload_want_torna.load(std::memory_order_acquire);
        auto frame = g.field.load();
        frame.torna = cur_ira;
        g.field.store(frame);

        if (nxrt::mem::is_mapped(tctx, 544) && nxrt::mem::is_mapped(state, 32)) {
            const uint32_t zero32 = 0;
            const uint16_t zero16 = 0;
            xc2::game::write_guest(tctx + 408ull, zero32);
            xc2::game::write_guest(tctx + 141ull, zero16);

            // Cross-mode Base <-> Torna load: first hop through TitleStateChangeGameType (state 10),
            // which switches game type & archives and re-enters TitleStateMainScreen (state 2).
            if (cur_ira != want_torna) {
                if (!g.hotload_did_switch.exchange(true, std::memory_order_acq_rel)) {
                    const uint32_t sw_action = kTitleActionChangeGameType;
                    const uint32_t sw_state = kTitleStateChangeGameType;
                    xc2::game::write_guest(tctx + 408ull, sw_action);
                    xc2::game::write_guest(state + 12ull, sw_state);
                    c->x[0] = 1ull;
                    NXLOG_I(kTag, "hot-load: switching game mode (%s -> %s) via TitleStateChangeGameType (state=10)",
                            cur_ira ? "Torna" : "Base", want_torna ? "Torna" : "Base");
                    return;
                }
                // Guard against infinite loop if switching failed (e.g. DLC unavailable).
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::Failed), std::memory_order_release);
                NXLOG_W(kTag, "hot-load: game mode did not switch to %s; falling back to TitleScreen",
                        want_torna ? "Torna" : "Base");
            } else {
                // Reload active save file from save:/ via f_710014eea0, then jump directly to PlayGame (Continue).
                g.hotload_phase.store(static_cast<int>(HotLoadPhase::Completed), std::memory_order_release);
                const ::Ctx saved = *c;
                c->x[0] = state;
                c->x[1] = tctx;
                nxrt::dispatch_call(c, mb + kRvaTitleReloadSaveFromDisk);
                *c = saved;

                const uint32_t cont_action = kTitleActionContinue;
                const uint32_t play_state = kTitleStatePlayGame;
                xc2::game::write_guest(tctx + 408ull, cont_action);
                xc2::game::write_guest(state + 12ull, play_state);
                c->x[0] = 1ull;
                NXLOG_I(kTag, "hot-load: intercepted TitleStateMainScreen (%s) -> disk reloaded -> auto-Continue (state=6)",
                        cur_ira ? "Torna" : "Base");
                return;
            }
        } else {
            g.hotload_phase.store(static_cast<int>(HotLoadPhase::Failed), std::memory_order_release);
        }
    }

    g.title_ctx.store(tctx, std::memory_order_release);
    g.publish_field(0, false, true);
    g.in_title_screen.store(true, std::memory_order_release);
    if (g.orig_title_update) g.orig_title_update(c);
    g.in_title_screen.store(false, std::memory_order_release);
    g.title_ctx.store(0, std::memory_order_release);
}

// ---- Native Skip Travel Direct Target & Confirmation Dialog Hooks (4A.2) ----

uint64_t guest_call_s(::Ctx* c, uint64_t scratch_sp, uint64_t fn_va,
                      uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0,
                      uint32_t s0_bits = 0) {
    const ::Ctx saved = *c;
    c->x[31] = scratch_sp;
    c->x[0] = a0;
    c->x[1] = a1;
    c->x[2] = a2;
    c->x[3] = a3;
    std::memset(&c->v[0], 0, sizeof(c->v[0]));
    if (s0_bits) std::memcpy(&c->v[0], &s0_bits, 4);
    nxrt::dispatch_call(c, fn_va);
    const uint64_t ret = c->x[0];
    *c = saved;
    return ret;
}

uint64_t ui_list_elem_ptr(uint64_t list_ptr, uint32_t idx, uint64_t stride) {
    uint64_t beg = 0, end = 0;
    if (!xc2::game::read_guest(list_ptr + 0x38ull, beg) ||
        !xc2::game::read_guest(list_ptr + 0x40ull, end) ||
        end < beg || !stride) {
        return 0;
    }
    const uint64_t cnt = (end - beg) / stride;
    return (idx < cnt) ? (beg + static_cast<uint64_t>(idx) * stride) : (list_ptr + 0x58ull);
}

int find_in_ui_list_u32(uint64_t list_ptr, uint32_t count, uint64_t stride, uint32_t wanted) {
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t elem = ui_list_elem_ptr(list_ptr, i, stride);
        uint32_t val = 0;
        if (elem && xc2::game::read_guest(elem, val) && val == wanted) return static_cast<int>(i);
    }
    return -1;
}

void post_world_map_activate(::Ctx* c, uint64_t mb, uint64_t scratch, uint32_t root_handle) {
    const uint64_t q_slot = xc2::game::deref_ptr(mb + kRvaGotUiMsgQueue);
    const uint64_t q_ptr = q_slot ? xc2::game::deref_ptr(q_slot) : 0;
    if (!q_ptr || !root_handle) return;

    const uint64_t ref_addr = scratch + 0x80ull;  // 0x20 bytes for layout handle ref
    const uint64_t msg_addr = scratch + 0xA0ull;  // 0x20 bytes for UI message
    const uint64_t zero = 0;
    for (uint64_t off = 0; off < 0x40ull; off += 8ull) xc2::game::write_guest(ref_addr + off, zero);
    guest_call_s(c, scratch, mb + kRvaUiLayoutOpen, ref_addr, root_handle);

    auto send = [&](uint64_t name_rva, uint32_t delay_bits) {
        const uint32_t child = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaUiLayoutFindChild, ref_addr, mb + name_rva));
        if (!child) return;
        for (uint64_t off = 0; off < 0x20ull; off += 8ull) xc2::game::write_guest(msg_addr + off, zero);
        const uint16_t msg_type = 0x103u;
        xc2::game::write_guest(msg_addr, msg_type);
        guest_call_s(c, scratch, mb + kRvaUiPostMsg, q_ptr, child, msg_addr, 0, delay_bits);
    };
    send(kRvaStrLayZonemap, 0u);
    send(kRvaStrLayIconFilter, 0u);
    send(kRvaStrLayPointSelect, 0x3d888889u);  // ~0.06667s, matches 0x5323e8

    guest_call_s(c, scratch, mb + kRvaUiLayoutClose, ref_addr);
}

void wrap_world_map_create(::Ctx* c) {
    auto& g = bridge();
    const uint64_t mb = g.main_base.load(std::memory_order_relaxed);
    const uint64_t menu = c ? c->x[0] : 0;

    if (g.orig_world_map_create) g.orig_world_map_create(c);
    if (!mb || !c || !menu || !g.has_armed_travel || !g.travel_open_grace ||
        g.armed_travel.visit != codex_field().token) return;

    const TravelRequest req = g.armed_travel;
    g.has_armed_travel = false;
    g.armed_travel = {};
    g.travel_open_grace = 0;

    g.active_map = {};
    g.active_map.active = true;
    g.active_map.menu = menu;
    g.active_map.serial = req.serial;
    g.active_map.target_map = req.target_map;
    g.active_map.landmark_row = req.landmark_row;
    g.active_map.menu_group = req.menu_group;
    g.active_map.jump_id = req.jump_id;
    g.active_map.msg_id = req.msg_id;

    if (!req.target_map || !nxrt::mem::is_mapped(menu, 0x3000u)) return;
    const uint64_t scratch = (c->x[31] & ~0xfull) - 0x200ull;
    if (!nxrt::mem::is_mapped(scratch, 0x200u)) return;

    // 1. Verify native Titan unlock & entry permissions BEFORE mutating MenuWorldMap.
    const bool titan_unlocked = (guest_call_s(c, scratch, mb + kRvaTitanUnlocked, req.target_map, 0) & 1ull) != 0;
    const bool titan_enterable = (guest_call_s(c, scratch, mb + kRvaTitanCanEnter, req.target_map) & 1ull) != 0;
    if (!titan_unlocked || !titan_enterable) {
        NXLOG_I(kTag, "codex travel target_map=%u locked (unlocked=%d enter=%d), keeping vanilla map",
                req.target_map, int(titan_unlocked), int(titan_enterable));
        ui::push_toast(ui::tr("目标区域尚未开放跳跃旅行", "Target area not yet available for Skip Travel"),
                       ui::tr("已打开原生地图", "Opened native map"));
        return;
    }

    // 2. Fetch target map's FLD_LandmarkPop BDAT and verify at least one discovered landmark exists.
    const uint64_t gmk_slot = xc2::game::deref_ptr(mb + kRvaGotGmkMgr);
    const uint64_t gmk_mgr = gmk_slot ? xc2::game::deref_ptr(gmk_slot) : 0;
    const uint32_t set_id = gmk_mgr
        ? static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaGmkFindMapSet, gmk_mgr, req.target_map))
        : 0u;
    const uint64_t bdat_ent = set_id
        ? guest_call_s(c, scratch, mb + kRvaGmkGetBdatEntry, gmk_mgr, set_id, 0x15u)
        : 0ull;
    const uint64_t target_bdat = bdat_ent ? guest_call_s(c, scratch, mb + kRvaGmkBdatDeref, bdat_ent) : 0ull;
    if (!target_bdat) {
        NXLOG_I(kTag, "codex travel target_map=%u FLD_LandmarkPop unavailable (set=%u), keeping vanilla map",
                req.target_map, set_id);
        return;
    }

    const uint32_t id_top = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaBdatIdTop, target_bdat));
    const uint32_t row_cnt = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaBdatRowCount, target_bdat));
    bool any_discovered = false;
    for (uint32_t r = 0; r < row_cnt; ++r) {
        const uint32_t row_id = id_top + r;
        const uint32_t mj = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColMapJumpId, row_id)) & 0xFFFFu;
        if (!mj) continue;
        if (guest_call_s(c, scratch, mb + kRvaFlagGet, 1u, row_id + 0xc7d9u) == 1ull) {
            any_discovered = true;
            break;
        }
    }
    if (!any_discovered) {
        NXLOG_I(kTag, "codex travel target_map=%u has no discovered landmarks, keeping vanilla map", req.target_map);
        ui::push_toast(ui::tr("目标区域尚未发现地标", "No discovered landmarks in target area"),
                       ui::tr("已打开原生地图", "Opened native map"));
        return;
    }

    // 3. Ensure Titan list (menu+0x28) contains target_map.
    uint64_t titan_list = 0, zone_list = 0, zone_list_b = 0, point_list = 0, point_list_b = 0;
    if (!xc2::game::read_guest(menu + 0x28ull, titan_list) || !titan_list ||
        !xc2::game::read_guest(menu + 0x40ull, zone_list) || !zone_list ||
        !xc2::game::read_guest(menu + 0x48ull, zone_list_b) || !zone_list_b ||
        !xc2::game::read_guest(menu + 0x2e8ull, point_list) || !point_list ||
        !xc2::game::read_guest(menu + 0x2f0ull, point_list_b) || !point_list_b) {
        return;
    }
    // Snapshot values, never vector pointers: the native population helpers can reallocate.
    using Item = std::array<uint32_t, 6>;
    const uint64_t item_addr = scratch + 0x20;
    auto clear_fn = [](uint64_t list) {
        const auto vt = game::deref_ptr(list);
        return vt ? game::deref_ptr(vt + 0x10) : 0;
    };
    const auto pt_clear = clear_fn(point_list), zone_clear = clear_fn(zone_list), titan_clear = clear_fn(titan_list);
    if (!pt_clear || !zone_clear || !titan_clear) return;
    struct Snapshot {
        std::vector<Item> rows;
        uint32_t selection{};
    } zones, points;
    auto snapshot = [&](uint64_t list, Snapshot& out) {
        uint32_t n = 0;
        uint64_t begin = 0, end = 0;
        if (!game::read_guest(list + 0x20, n) || n > 4096 ||
            !game::read_guest(list + 0x38, begin) || !game::read_guest(list + 0x40, end) ||
            end < begin || end - begin < n * sizeof(Item)) return false;
        out.selection = uint32_t(guest_call_s(c, scratch, mb + kRvaUiListGetSel, list));
        out.rows.resize(n);
        for (size_t i = 0; i < n; ++i)
            if (!game::read_guest(begin + i * sizeof(Item), out.rows[i])) return false;
        return true;
    };
    if (!snapshot(zone_list, zones) || !snapshot(point_list, points)) return;
    auto restore = [&](uint64_t list, uint64_t clear, const Snapshot& old) {
        guest_call_s(c, scratch, clear, list);
        for (const auto& row : old.rows) {
            game::write_guest(item_addr, row);
            guest_call_s(c, scratch, mb + kRvaListPush24, list, item_addr);
        }
        if (!old.rows.empty()) guest_call_s(c, scratch, mb + kRvaUiListSetSel, list, old.selection);
    };
    uint32_t titan_cnt = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaUiListCount, titan_list));
    const bool filled_titans = titan_cnt == 0;
    if (filled_titans) {
        guest_call_s(c, scratch, mb + kRvaPopulateTitanList, titan_list);
        titan_cnt = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaUiListCount, titan_list));
    }
    const int titan_idx = find_in_ui_list_u32(titan_list, titan_cnt, 8ull, req.target_map);
    if (titan_idx < 0) {
        if (filled_titans) guest_call_s(c, scratch, titan_clear, titan_list);
        NXLOG_I(kTag, "codex travel target_map=%u not in titan list (cnt=%u), keeping vanilla map",
                req.target_map, titan_cnt);
        return;
    }

    // 4. Retarget sel_map, menu+0x2f78, and zone list (menu+0x40), rolling back cleanly if empty.
    uint32_t orig_mode = 0;
    uint64_t old_bdat = 0;
    xc2::game::read_guest(menu + 0x2fd0ull, orig_mode);
    xc2::game::read_guest(menu + 0x2f78ull, old_bdat);
    const uint32_t old_sel_map = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaGetSelectedMapId));

    auto rollback = [&](bool touched_points) {
        guest_call_s(c, scratch, mb + kRvaSetSelectedMapId, old_sel_map);
        game::write_guest(menu + 0x2f78, old_bdat);
        restore(zone_list, zone_clear, zones);
        if (touched_points) restore(point_list, pt_clear, points);
        if (filled_titans) guest_call_s(c, scratch, titan_clear, titan_list);
        NXLOG_I(kTag, "codex travel: restored original lists for map=%u", old_sel_map);
    };
    guest_call_s(c, scratch, mb + kRvaSetSelectedMapId, req.target_map);
    xc2::game::write_guest(menu + 0x2f78ull, target_bdat);
    guest_call_s(c, scratch, mb + kRvaPopulateZoneList, menu, zone_list);
    const uint32_t zone_cnt = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaUiListCount, zone_list));
    if (!zone_cnt) { rollback(false); return; }
    int zone_idx = req.menu_group ? find_in_ui_list_u32(zone_list, zone_cnt, 0x18ull, req.menu_group) : -1;
    const bool matched_zone = (zone_idx >= 0);
    if (!matched_zone) zone_idx = 0;
    uint32_t active_zone_grp = 0;
    if (const uint64_t zptr = ui_list_elem_ptr(zone_list, static_cast<uint32_t>(zone_idx), 0x18ull)) {
        xc2::game::read_guest(zptr, active_zone_grp);
    }
    // Prepare all rows before touching the old points, cursor or mode flags.
    std::vector<Item> staged;
    bool jump_matches = false;
    for (uint32_t r = 0; r < row_cnt; ++r) {
        const uint32_t row_id = id_top + r;
        const uint32_t grp = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColMenuGroup, row_id)) & 0xFFFFu;
        if (grp != active_zone_grp) continue;
        const uint32_t mj = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColMapJumpId, row_id)) & 0xFFFFu;
        if (!mj) continue;
        if (guest_call_s(c, scratch, mb + kRvaFlagGet, 1u, row_id + 0xc7d9u) != 1ull) continue;

        const uint32_t msgid = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColMsgId, row_id)) & 0xFFFFu;
        const uint32_t stoff = static_cast<uint32_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColStoffCndId, row_id)) & 0xFFFFu;
        const uint16_t prio = static_cast<uint16_t>(
            guest_call_s(c, scratch, mb + kRvaBdatReadCol, target_bdat, mb + kRvaStrColMenuPriority, row_id) & 0xFFFFu);
        staged.push_back({row_id, msgid, stoff, 0, 0, prio});
        if (row_id == req.landmark_row && mj == req.jump_id) jump_matches = true;
    }
    if (staged.empty()) { rollback(false); return; }
    guest_call_s(c, scratch, pt_clear, point_list);
    for (const auto& row : staged) {
        game::write_guest(item_addr, row);
        guest_call_s(c, scratch, mb + kRvaListPush24, point_list, item_addr);
    }
    const auto pt_cnt = uint32_t(guest_call_s(c, scratch, mb + kRvaUiListCount, point_list));
    if (pt_cnt != staged.size()) { rollback(true); return; }

    guest_call_s(c, scratch, mb + kRvaUiListSetSel, titan_list, uint32_t(titan_idx));
    guest_call_s(c, scratch, mb + kRvaUiListSetSel, zone_list, uint32_t(zone_idx));
    guest_call_s(c, scratch, mb + kRvaUiListSetSel, zone_list_b, uint32_t(zone_idx));
    game::write_guest(menu + 0x2f70, uint8_t{1});
    game::write_guest(zone_list + 0x71, uint8_t{1});
    game::write_guest(point_list + 0x71, uint8_t{1});
    guest_call_s(c, scratch, mb + kRvaSortPointList, point_list);
    const uint64_t init_m1 = 0xFFFFFFFF00000000ull;
    xc2::game::write_guest(item_addr, init_m1);
    guest_call_s(c, scratch, mb + kRvaVecResize8, menu + 0x2f8ull, pt_cnt, item_addr);

    int lm_idx = req.landmark_row ? find_in_ui_list_u32(point_list, pt_cnt, 0x18ull, req.landmark_row) : -1;
    if (lm_idx >= 0) {
        guest_call_s(c, scratch, mb + kRvaUiListSetSel, point_list, static_cast<uint32_t>(lm_idx));
        guest_call_s(c, scratch, mb + kRvaUiListSetSel, point_list_b, static_cast<uint32_t>(lm_idx));
        const uint64_t lm_elem = ui_list_elem_ptr(point_list, static_cast<uint32_t>(lm_idx), 0x18ull);
        uint32_t live_msg = 0;
        if (lm_elem && xc2::game::read_guest(lm_elem + 0x04ull, live_msg) && live_msg) {
            g.active_map.msg_id = live_msg;
        }
        const bool can_jump = lm_elem && (guest_call_s(c, scratch, mb + kRvaLandmarkCanJump, lm_elem) & 1ull) != 0;
        if (can_jump && req.auto_confirm && jump_matches) {
            g.active_map.stage = GuestBridge::MapStage::WantConfirm;
            NXLOG_I(kTag, "codex travel retargeted -> Level 1 (direct confirm) map=%u grp=%u row=%u idx=%d/%u",
                    req.target_map, active_zone_grp, req.landmark_row, lm_idx, pt_cnt);
        } else {
            g.active_map.stage = GuestBridge::MapStage::CursorOnly;
            NXLOG_I(kTag, "codex travel retargeted -> Level 2 (cursor only, can_jump=%d) map=%u grp=%u row=%u",
                    int(can_jump), req.target_map, active_zone_grp, req.landmark_row);
        }
    } else {
        guest_call_s(c, scratch, mb + kRvaUiListSetSel, point_list, 0u);
        guest_call_s(c, scratch, mb + kRvaUiListSetSel, point_list_b, 0u);
        g.active_map.stage = GuestBridge::MapStage::CursorOnly;
        NXLOG_I(kTag, "codex travel retargeted -> Level 3 (zone fallback) map=%u grp=%u wanted_row=%u",
                req.target_map, active_zone_grp, req.landmark_row);
        ui::push_toast(ui::tr("目标地标尚未发现，已定位到目标区域", "Landmark undiscovered — opened target area"),
                       ui::tr("可在原生地图中手动选择", "Select a landmark on the game map"));
    }

    const uint32_t mode1 = 1u;
    xc2::game::write_guest(menu + 0x2fd0ull, mode1);
    if (orig_mode != 1u) {
        if (orig_mode == 2u) g.active_map.suppress_zone_103 = true;
        uint32_t root_handle = 0;
        if (xc2::game::read_guest(menu + 0x18ull, root_handle) && root_handle) {
            post_world_map_activate(c, mb, scratch, root_handle);
        }
    }
}

void wrap_world_map_zone_event(::Ctx* c) {
    auto& g = bridge();
    if (c && g.active_map.active && g.active_map.suppress_zone_103) {
        uint64_t menu = 0;
        uint16_t msg_type = 0;
        if (xc2::game::read_guest(c->x[0] + 0x20ull, menu) && menu == g.active_map.menu &&
            xc2::game::read_guest(c->x[1], msg_type) && msg_type == 0x103u) {
            g.active_map.suppress_zone_103 = false;
            return;
        }
    }
    if (g.orig_world_map_zone_event) g.orig_world_map_zone_event(c);
}

void wrap_world_map_point_event(::Ctx* c) {
    auto& g = bridge();
    const uint64_t mb = g.main_base.load(std::memory_order_relaxed);
    const uint64_t widget = c ? c->x[0] : 0;
    const uint64_t msg = c ? c->x[1] : 0;
    const uint32_t ui_handle = c ? static_cast<uint32_t>(c->x[2]) : 0;

    uint64_t menu = 0;
    uint16_t msg_type = 0;
    uint32_t dlg_id = 0, dlg_res = 0;
    const bool ours = mb && c && widget && msg && g.active_map.active &&
                      xc2::game::read_guest(widget + 0x20ull, menu) && menu == g.active_map.menu &&
                      xc2::game::read_guest(msg, msg_type);
    const uint64_t serial = g.active_map.serial;
    uint64_t helper = 0;
    uint32_t expected = 0, before = 0;
    const bool reply = ours && msg_type == 0x41u &&
        game::read_guest(msg + 8, dlg_id) && game::read_guest(msg + 16, dlg_res) &&
        game::read_guest(menu + 0x2f68, helper) && helper &&
        game::read_guest(helper + 12, expected) && expected == dlg_id;
    const auto mgr = reply && !dlg_res ? game::deref_ptr(mb + kRvaSeqMgrPtr) : 0;
    const bool watch = mgr && game::read_guest(mgr + 0x1220, before);
    if (g.orig_world_map_point_event) g.orig_world_map_point_event(c);
    if (!ours || !g.active_map.active || g.active_map.menu != menu || g.active_map.serial != serial) return;

    const uint64_t scratch = (c->x[31] & ~0xfull) - 0x200ull;
    if (!nxrt::mem::is_mapped(scratch, 0x200u)) return;

    if (msg_type == 0x0Cu && g.active_map.stage == GuestBridge::MapStage::WantConfirm) {
        uint64_t point_list = 0, dialog_helper = 0;
        if (!xc2::game::read_guest(menu + 0x2e8ull, point_list) || !point_list ||
            !xc2::game::read_guest(menu + 0x2f68ull, dialog_helper) || !dialog_helper) {
            g.active_map.stage = GuestBridge::MapStage::CursorOnly;
            return;
        }
        const uint32_t sel_idx = static_cast<uint32_t>(guest_call_s(c, scratch, mb + kRvaUiListGetSel, point_list, 0u));
        const uint64_t elem = ui_list_elem_ptr(point_list, sel_idx, 0x18ull);
        uint32_t row_id = 0, live_msg = 0;
        if (!elem || !xc2::game::read_guest(elem, row_id) || row_id != g.active_map.landmark_row ||
            (guest_call_s(c, scratch, mb + kRvaLandmarkCanJump, elem) & 1ull) == 0) {
            g.active_map.stage = GuestBridge::MapStage::CursorOnly;
            NXLOG_I(kTag, "codex travel confirm guard fell back to cursor (sel_row=%u want=%u)",
                    row_id, g.active_map.landmark_row);
            return;
        }
        if (xc2::game::read_guest(elem + 0x04ull, live_msg) && live_msg) g.active_map.msg_id = live_msg;

        // Open native mnu087_dialog: exact MNU_CmnWindow[0x3d] ("是否移动至该地点？" / "Travel to this destination?")
        // with the target landmark's localized fld_landmark name in LAY_dialog_title.
        const uint64_t lm_msg_bdat = guest_call_s(c, scratch, mb + kRvaGetBdatTable, 0x1bbu);
        const uint64_t cmn_win_bdat = guest_call_s(c, scratch, mb + kRvaGetBdatTable, 0x118u);
        if (lm_msg_bdat && cmn_win_bdat && g.active_map.msg_id) {
            const uint64_t desc = scratch + 0x20ull;  // 0x4C bytes matching 0x45ddb0 -> 0x45db30
            const uint64_t zero = 0;
            for (uint64_t off = 0; off < 0x50ull; off += 8ull) xc2::game::write_guest(desc + off, zero);
            xc2::game::write_guest(desc + 0x00ull, lm_msg_bdat);
            xc2::game::write_guest(desc + 0x08ull, g.active_map.msg_id);
            xc2::game::write_guest(desc + 0x10ull, cmn_win_bdat);
            xc2::game::write_guest(desc + 0x18ull, uint32_t(96u));
            xc2::game::write_guest(desc + 0x20ull, cmn_win_bdat);
            xc2::game::write_guest(desc + 0x28ull, uint32_t(235u));
            xc2::game::write_guest(desc + 0x30ull, cmn_win_bdat);
            xc2::game::write_guest(desc + 0x38ull, uint32_t(236u));
            xc2::game::write_guest(desc + 0x3cull, uint32_t(1u));  // type = Yes/No
            xc2::game::write_guest(desc + 0x40ull, uint32_t(0u));  // default selection = Yes
            guest_call_s(c, scratch, mb + kRvaDialogOpenCustom, dialog_helper, desc);
        } else {
            guest_call_s(c, scratch, mb + kRvaDialogOpenPreset, dialog_helper, 0x3du, 0u);
        }
        guest_call_s(c, scratch, mb + kRvaDialogBindParent, dialog_helper, ui_handle);
        g.active_map.stage = GuestBridge::MapStage::ConfirmOpen;
        NXLOG_I(kTag, "opened native skip travel confirm dialog (map=%u row=%u msg=%u)",
                g.active_map.target_map, row_id, g.active_map.msg_id);
    } else if (reply) {
        if (dlg_res == 0u) {
            const auto task = watch ? sequence::new_travel_task(read_sequence, mb, mgr, false, before) : 0;
            if (!task) {
                if (serial) g.travel_cancelled.store(serial);
                NXLOG_I(kTag, "native skip travel: no matching map jump, not resuming");
                return;
            }
            g.jump_task = task;
            g.jump_serial = serial;
            g.jump_session = travel_session();
            g.jump_wait = 9000;
            g.active_map.confirmed = true;
            g.active_map.stage = GuestBridge::MapStage::Done;
            NXLOG_I(kTag, "native skip travel confirmed (serial=%llu map=%u row=%u)",
                    static_cast<unsigned long long>(g.active_map.serial),
                    g.active_map.target_map, g.active_map.landmark_row);
        } else if (g.active_map.stage == GuestBridge::MapStage::ConfirmOpen) {
            g.active_map.stage = GuestBridge::MapStage::Done;
            if (g.active_map.serial) {
                g.travel_cancelled.store(g.active_map.serial, std::memory_order_release);
            }
            uint32_t root_handle = 0;
            xc2::game::read_guest(menu + 0x18ull, root_handle);
            guest_call_s(c, scratch, mb + kRvaMenuPopFocus);
            guest_call_s(c, scratch, mb + kRvaMenuHideFooter, ui_handle, 0u, 0u, 0u);
            if (root_handle) guest_call_s(c, scratch, mb + kRvaMenuClose, root_handle, 1u, 1u);
            NXLOG_I(kTag, "native skip travel cancelled (serial=%llu), closed world map",
                    static_cast<unsigned long long>(g.active_map.serial));
        }
    }
}

void on_world_map_destroy(uint64_t menu) {
    auto& g = bridge();
    if (g.active_map.active && g.active_map.menu == menu) {
        if (!g.active_map.confirmed && g.active_map.serial) {
            g.travel_cancelled.store(g.active_map.serial, std::memory_order_release);
            NXLOG_I(kTag, "native skip travel menu closed without travel, cancelled serial=%llu",
                    static_cast<unsigned long long>(g.active_map.serial));
        }
        g.active_map = {};
    }
}

void wrap_world_map_destroy(::Ctx* c) {
    auto& g = bridge();
    on_world_map_destroy(c ? c->x[0] : 0);
    if (g.orig_world_map_destroy) g.orig_world_map_destroy(c);
}

void wrap_world_map_deleting_destroy(::Ctx* c) {
    auto& g = bridge();
    on_world_map_destroy(c ? c->x[0] : 0);
    if (g.orig_world_map_deleting_destroy) g.orig_world_map_deleting_destroy(c);
}

// ---- Host-side timestamps & UI layout ----

std::string now_pretty_stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

std::string now_folder_stamp() {
    std::string s = now_pretty_stamp();
    if (s.size() >= 19) {
        s[10] = '_';
        s[13] = '-';
        s[16] = '-';
    }
    return s;
}

std::string format_gold(uint32_t g) {
    char raw[32];
    std::snprintf(raw, sizeof raw, "%u", g);
    std::string in(raw);
    std::string out;
    const size_t n = in.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && (n - i) % 3 == 0) out.push_back(',');
        out.push_back(in[i]);
    }
    out += " G";
    return out;
}

struct ThumbCacheEntry {
    uint64_t tex = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    bool tried = false;
};

struct PendingSaveJob {
    bool active = false;
    bool is_autosave = false;
    bool return_to_title_after = false;
    bool native_dispatched = false;
    bool io_dispatched = false;
    logic::AutoSaveReason autosave_reason = logic::AutoSaveReason::None;
    std::string slot_id;
    std::string label;
    std::string trigger_reason;
    float elapsed_sec = 0.f;
    float thumb_wait_sec = 0.f;
    // Captured clean thumbnail (downsampled 320x180 RGBA8) if grabbed before save started.
    std::vector<uint8_t> thumb_rgba;
    uint64_t want_thumb_gen = 0;
    bool thumb_ready = false;
};

struct AsyncSnapshotResult {
    bool ready = false;
    bool ok = false;
    bool is_autosave = false;
    bool return_to_title_after = false;
    std::string slot_id;
    std::string label;
    std::string trigger_reason;
    std::string err;
    logic::SlotEntry updated_entry{};
};

struct ModuleLayout {
    nxrt::gfx::RectF pane_btn[3]{};
    nxrt::gfx::RectF status_bar{};
    nxrt::gfx::RectF return_title_btn{};
    nxrt::gfx::RectF autosave_chip[4]{};
    nxrt::gfx::RectF list_area{};
    nxrt::gfx::RectF scrollbar_hit_rect{};
    nxrt::gfx::RectF card_rects[kVisibleCards]{};
    nxrt::gfx::RectF action_btn[4]{};
    nxrt::gfx::RectF dialog_box{};
    nxrt::gfx::RectF dialog_confirm_btn{};
    nxrt::gfx::RectF dialog_cancel_btn{};
    nxrt::gfx::RectF dialog3_box{};
    nxrt::gfx::RectF dialog3_btn[3]{};
};

ModuleLayout compute_layout(const nxrt::gfx::RectF& body, float sc, bool show_return_title, bool show_autosave_bar) {
    ModuleLayout L{};
    const float pad = 12.f * sc;
    const float x0 = body.x + pad;
    const float w = body.w - pad * 2.f;

    // 1. Sub-pane selector pills (Manual / AutoSave / Backups) with comfortable top clearance below divider.
    const float pill_h = 34.f * sc;
    const float pill_gap = 10.f * sc;
    const float pill_w = (w - pill_gap * 2.f) / 3.f;
    for (int i = 0; i < 3; ++i) {
        L.pane_btn[i] = {x0 + i * (pill_w + pill_gap), body.y + 8.f * sc, pill_w, pill_h};
    }

    // 2. Status & live gate bar (+ right-aligned One-Click Return-to-Title button when in-game).
    const float sb_y = L.pane_btn[0].y + pill_h + 8.f * sc;
    const float sb_h = 28.f * sc;
    if (show_return_title) {
        const float ret_w = 152.f * sc;
        const float ret_gap = 8.f * sc;
        L.status_bar = {x0, sb_y, (std::max)(120.f * sc, w - ret_w - ret_gap), sb_h};
        L.return_title_btn = {x0 + w - ret_w, sb_y, ret_w, sb_h};
    } else {
        L.status_bar = {x0, sb_y, w, sb_h};
        L.return_title_btn = {};
    }

    // 2b. Optional inline Auto-Save settings strip on the AutoSave pane.
    float cur_y = sb_y + sb_h + 8.f * sc;
    if (show_autosave_bar) {
        const float ch_h = 28.f * sc;
        const float ch_gap = 8.f * sc;
        const float ch_w = (w - ch_gap * 3.f) / 4.f;
        for (int i = 0; i < 4; ++i) {
            L.autosave_chip[i] = {x0 + i * (ch_w + ch_gap), cur_y, ch_w, ch_h};
        }
        cur_y += ch_h + 8.f * sc;
    }

    // 3. Bottom action bar (4 buttons).
    const float act_h = 40.f * sc;
    const float act_y = body.y + body.h - act_h - 6.f * sc;
    const float act_gap = 10.f * sc;
    const float act_w = (w - act_gap * 3.f) / 4.f;
    for (int i = 0; i < 4; ++i) {
        L.action_btn[i] = {x0 + i * (act_w + act_gap), act_y, act_w, act_h};
    }

    // 4. Scrollable list area holding 4 tall modern cards + right scrollbar rail.
    const float list_y = cur_y;
    const float list_h = (std::max)(80.f * sc, act_y - list_y - 10.f * sc);
    L.list_area = {x0, list_y, w, list_h};
    L.scrollbar_hit_rect = {x0 + w - 14.f * sc, list_y, 16.f * sc, list_h};

    const float gap = 8.f * sc;
    const float card_h = (list_h - gap * (kVisibleCards - 1)) / static_cast<float>(kVisibleCards);
    const float card_w = w - 14.f * sc;  // reserve right rail for interactive scrollbar
    for (int i = 0; i < kVisibleCards; ++i) {
        L.card_rects[i] = {x0, list_y + i * (card_h + gap), card_w, card_h};
    }

    // 5a. Standard 2-button confirmation dialog centered in body.
    const float dw = (std::min)(w * 0.72f, 560.f * sc);
    const float dh = 196.f * sc;
    L.dialog_box = {body.x + (body.w - dw) * 0.5f, body.y + (body.h - dh) * 0.5f, dw, dh};
    const float dbtn_w = 154.f * sc;
    const float dbtn_h = 38.f * sc;
    const float dbtn_y = L.dialog_box.y + dh - dbtn_h - 18.f * sc;
    const float dbtn_gap = 22.f * sc;
    const float dbtn_x0 = L.dialog_box.x + (dw - dbtn_w * 2.f - dbtn_gap) * 0.5f;
    L.dialog_confirm_btn = {dbtn_x0, dbtn_y, dbtn_w, dbtn_h};
    L.dialog_cancel_btn = {dbtn_x0 + dbtn_w + dbtn_gap, dbtn_y, dbtn_w, dbtn_h};

    // 5b. 3-button Return-to-Title confirmation dialog centered in body.
    const float d3w = (std::min)(w * 0.86f, 680.f * sc);
    const float d3h = 204.f * sc;
    L.dialog3_box = {body.x + (body.w - d3w) * 0.5f, body.y + (body.h - d3h) * 0.5f, d3w, d3h};
    const float d3_pad = 22.f * sc;
    const float d3_gap = 12.f * sc;
    const float d3_bh = 38.f * sc;
    const float d3_by = L.dialog3_box.y + d3h - d3_bh - 18.f * sc;
    const float d3_inner = d3w - d3_pad * 2.f - d3_gap * 2.f;
    const float d3_w0 = d3_inner * 0.44f;  // "保存至自动槽并返回"
    const float d3_w1 = d3_inner * 0.30f;  // "直接返回标题"
    const float d3_w2 = d3_inner - d3_w0 - d3_w1;  // "[B/Esc] 取消"
    L.dialog3_btn[0] = {L.dialog3_box.x + d3_pad, d3_by, d3_w0, d3_bh};
    L.dialog3_btn[1] = {L.dialog3_btn[0].x + d3_w0 + d3_gap, d3_by, d3_w1, d3_bh};
    L.dialog3_btn[2] = {L.dialog3_btn[1].x + d3_w1 + d3_gap, d3_by, d3_w2, d3_bh};
    return L;
}

struct SaveSlotsState {
    std::mutex mu;
    SaveInitDeps deps{};
    bool registered = false;
    bool autosave_cfg_loaded = false;

    stdfs::path save_root;
    stdfs::path slots_root;
    stdfs::path backups_root;

    SubPane pane = SubPane::Manual;
    std::vector<logic::SlotEntry> manual_slots;
    std::vector<logic::SlotEntry> auto_slots;
    std::vector<logic::SlotEntry> backup_slots;

    int selected_idx[3] = {0, 0, 0};
    int scroll_top[3] = {0, 0, 0};
    float wheel_accum = 0.f;
    bool dragging_scrollbar = false;
    bool hovered_scrollbar = false;
    int hovered_card = -1;
    int hovered_action = -1;
    int hovered_dialog_btn = -1;
    int dialog_focus_idx = 0;
    bool hovered_return_title = false;
    int hovered_autosave_chip = -1;

    ConfirmKind confirm = ConfirmKind::None;
    std::string confirm_target_id;
    std::string confirm_target_label;

    logic::RestoreEnv env{};
    logic::RestoreGateResult load_gate{};
    logic::NativeSaveEnv save_env{};
    logic::NativeSaveGateResult save_gate{};
    logic::ReturnTitleGateResult return_title_gate{};
    logic::AutoSaveConfig autosave_cfg{};
    logic::AutoSaveScheduler autosave_sched{};
    logic::DoubleClickTracker dbl_click{};

    PendingSaveJob pending_save{};
    float hotload_wait_sec = 0.f;
    float env_probe_accum = 0.f;
    float all_locked_toast_cd = 0.f;

    // Background snapshot/PNG I/O worker (keeps render/present thread completely free of disk/PNG stalls).
    std::thread io_thread;
    std::mutex io_mu;
    AsyncSnapshotResult io_result{};
    bool io_in_flight = false;

    std::unordered_map<std::string, ThumbCacheEntry> thumb_cache;
    // Snapshot of resolved texture handles for pure read-only draw (key = slot_id).
    std::unordered_map<std::string, uint64_t> draw_thumbs;
};

SaveSlotsState& mod() {
    static SaveSlotsState s;
    return s;
}

std::optional<bool> alvis_io_idle() {
    auto& s = mod();
    std::unique_lock lock(s.mu, std::try_to_lock);
    if (!lock) return std::nullopt;
    return !s.pending_save.active && !s.io_in_flight &&
           !s.env.has_commit_or_journal && !s.env.has_dirty_work_files;
}

std::string resolve_area_name_locked(const SaveSlotsState& s, uint32_t mapjump_id, bool slot_is_torna,
                                     const std::string& cached) {
    const bool cur_ira = bridge().field.load().torna;
    if (slot_is_torna) {
        return !cached.empty() ? cached : "黄金之国伊拉";
    }
    // Base Game slot: bf2savefile.sav+0x14 is a SYS_MapJumpList / SYS_MapJumpEvList row ID.
    if (!cur_ira && mapjump_id != 0u && s.deps.resolve_mapjump_name) {
        std::string resolved = s.deps.resolve_mapjump_name(mapjump_id);
        if (!resolved.empty()) return resolved;
    }
    if (!cached.empty()) return cached;
    if (mapjump_id != 0u) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "区域 #%u", mapjump_id);
        return buf;
    }
    return {};
}

std::vector<logic::SlotEntry>& active_list_locked(SaveSlotsState& s) {
    if (s.pane == SubPane::Manual) return s.manual_slots;
    if (s.pane == SubPane::AutoSave) return s.auto_slots;
    return s.backup_slots;
}

const std::vector<logic::SlotEntry>& active_list_const(const SaveSlotsState& s) {
    if (s.pane == SubPane::Manual) return s.manual_slots;
    if (s.pane == SubPane::AutoSave) return s.auto_slots;
    return s.backup_slots;
}

void clamp_selection_locked(SaveSlotsState& s, int pane_i) {
    const auto& vec = (pane_i == 0) ? s.manual_slots : (pane_i == 1 ? s.auto_slots : s.backup_slots);
    const int n = static_cast<int>(vec.size());
    if (n <= 0) {
        s.selected_idx[pane_i] = 0;
        s.scroll_top[pane_i] = 0;
        return;
    }
    s.selected_idx[pane_i] = std::clamp(s.selected_idx[pane_i], 0, n - 1);
    const int max_top = (std::max)(0, n - kVisibleCards);
    if (s.selected_idx[pane_i] < s.scroll_top[pane_i]) {
        s.scroll_top[pane_i] = s.selected_idx[pane_i];
    } else if (s.selected_idx[pane_i] >= s.scroll_top[pane_i] + kVisibleCards) {
        s.scroll_top[pane_i] = s.selected_idx[pane_i] - kVisibleCards + 1;
    }
    s.scroll_top[pane_i] = std::clamp(s.scroll_top[pane_i], 0, max_top);
}

void invalidate_thumb_locked(SaveSlotsState& s, const std::string& slot_id) {
    auto it = s.thumb_cache.find(slot_id);
    if (it != s.thumb_cache.end()) {
        if (it->second.tex != 0) {
            nxrt::play::destroy_hud_texture(it->second.tex);
        }
        s.thumb_cache.erase(it);
    }
    s.draw_thumbs.erase(slot_id);
}

void destroy_all_thumbs_locked(SaveSlotsState& s) {
    for (auto& kv : s.thumb_cache) {
        if (kv.second.tex != 0) {
            nxrt::play::destroy_hud_texture(kv.second.tex);
        }
    }
    s.thumb_cache.clear();
    s.draw_thumbs.clear();
}

void refresh_paths_locked(SaveSlotsState& s) {
    std::string sr = nxrt::services::save_dir();
    if (sr.empty()) sr = nxrt::config_get_str("fs", "save_dir", "work/save");
    s.save_root = logic::u8_to_path(sr);
    s.slots_root = logic::slots_root_for(s.save_root);
    s.backups_root = logic::backups_root_for(s.save_root);
}

bool write_slots_index_locked(const SaveSlotsState& s, std::string* out_err = nullptr) {
    std::error_code ec;
    stdfs::create_directories(s.slots_root, ec);
    if (ec) {
        if (out_err) *out_err = ec.message();
        return false;
    }
    std::vector<logic::SlotEntry> all;
    all.reserve(s.manual_slots.size() + s.auto_slots.size());
    for (const auto& e : s.manual_slots) all.push_back(e);
    for (const auto& e : s.auto_slots) all.push_back(e);

    const stdfs::path idx = s.slots_root / "slots.json";
    const stdfs::path tmp = s.slots_root / "slots.json.tmp";
    const std::string body = logic::serialize_slots_index_json(all);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (out_err) *out_err = "无法写入 slots.json.tmp";
            return false;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) {
            if (out_err) *out_err = "写入 slots.json.tmp 失败";
            return false;
        }
    }
    if (!logic::atomic_replace_file(tmp, idx, out_err)) {
        stdfs::remove(tmp, ec);
        return false;
    }
    stdfs::remove(tmp, ec);
    return true;
}

void apply_live_torna_to_preview(const LiveTornaSnapshot& snap, logic::SavePreview& dst) {
    if (!snap.valid) return;
    dst.party_groups = snap.party_groups;
    for (size_t i = 0; i < 3u; ++i) dst.party_drivers[i] = snap.party_groups[i].driver_id;
    dst.gold = snap.gold;
    dst.playtime_sec = snap.playtime_sec;
    dst.lead_level = snap.lead_level;
    dst.ng_plus = snap.ng_plus;
    if (snap.chapter > 0u) dst.chapter = snap.chapter;
    if (snap.map_id > 0u) dst.map_id = snap.map_id;
}

void refresh_slots_locked(SaveSlotsState& s) {
    refresh_paths_locked(s);

    std::unordered_map<std::string, logic::ParsedSlotMeta> meta_map;
    {
        std::ifstream in(s.slots_root / "slots.json", std::ios::binary);
        if (in) {
            std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            for (auto& m : logic::parse_slots_index_json(json)) {
                meta_map[m.id] = std::move(m);
            }
        }
    }

    const bool cur_ira = bridge().field.load().torna;
    LiveTornaSnapshot live_torna{};
    if (cur_ira) {
        std::lock_guard<std::mutex> llk(bridge().live_mu);
        live_torna = bridge().live_torna;
    }
    const stdfs::path active_ira_file =
        (cur_ira && live_torna.valid) ? logic::find_save_file_in_tree(s.save_root, "irasavefile.sav") : stdfs::path{};
    bool index_dirty = false;

    auto populate_slot = [&](logic::SlotEntry& e, bool is_auto, int idx_1based) {
        std::error_code ec;
        const stdfs::path dir = s.slots_root / logic::u8_to_path(e.id);
        e.is_autosave = is_auto;
        e.is_backup = false;
        if (stdfs::is_directory(dir, ec)) {
            e.preview = logic::inspect_save_tree(dir);
            e.occupied = (e.preview.total_bytes > 0);
            e.has_thumb = stdfs::is_regular_file(dir / "thumb.png", ec);
        }
        auto it = meta_map.find(e.id);
        if (it != meta_map.end()) {
            if (!it->second.label.empty()) e.label = it->second.label;
            e.is_torna = it->second.is_torna || (!e.preview.has_base && e.preview.has_torna);
            e.area_name = resolve_area_name_locked(s, e.preview.map_id, e.is_torna, it->second.area_name);
            e.trigger_reason = it->second.trigger_reason;
            e.updated_at = it->second.updated_at;
            e.locked = it->second.locked;

            if (e.is_torna) {
                // Restore cached Torna party & stats (irasavefile.sav is compressed on disk).
                if (it->second.has_party) {
                    e.preview.party_groups = it->second.party_groups;
                    for (size_t k = 0; k < 3u; ++k) e.preview.party_drivers[k] = e.preview.party_groups[k].driver_id;
                }
                if (it->second.playtime_sec > 0u || it->second.lead_level > 0u || it->second.gold > 0u) {
                    e.preview.playtime_sec = it->second.playtime_sec;
                    e.preview.lead_level = it->second.lead_level;
                    e.preview.gold = it->second.gold;
                    e.preview.ng_plus = it->second.ng_plus;
                    e.preview.chapter = it->second.chapter;
                }
                // Backfill older Torna slots created before party/chapter capture if their irasavefile.sav matches active save.
                if (e.occupied && (!it->second.has_party || it->second.chapter < 11u) &&
                    cur_ira && live_torna.valid && !active_ira_file.empty()) {
                    const stdfs::path slot_ira = logic::find_save_file_in_tree(dir, "irasavefile.sav");
                    if (!slot_ira.empty() && logic::files_byte_equal(slot_ira, active_ira_file)) {
                        apply_live_torna_to_preview(live_torna, e.preview);
                        index_dirty = true;
                    }
                }
            } else if (e.occupied && !cur_ira) {
                // Persist refreshed Base Game localized mapjump area_name, verified chapter & 3-group party back to slots.json.
                if (!e.area_name.empty() && e.area_name != it->second.area_name) {
                    index_dirty = true;
                }
                if (e.preview.chapter != it->second.chapter) {
                    index_dirty = true;
                }
                if (!it->second.has_party && e.preview.party_groups[0].driver_id != 0u) {
                    index_dirty = true;
                }
            }
        } else {
            e.is_torna = (!e.preview.has_base && e.preview.has_torna);
            e.area_name = resolve_area_name_locked(s, e.preview.map_id, e.is_torna, "");
            if (e.occupied) index_dirty = true;
        }
        if (e.label.empty()) {
            char buf[32];
            std::snprintf(buf, sizeof buf, is_auto ? "自动保存 %02d" : "存档槽位 %02d", idx_1based);
            e.label = buf;
        }
        if (e.occupied && e.updated_at.empty()) {
            e.updated_at = "本地快照";
        }
    };

    s.manual_slots.clear();
    s.manual_slots.reserve(logic::kMaxManualSlots);
    for (int i = 1; i <= logic::kMaxManualSlots; ++i) {
        logic::SlotEntry e{};
        char id[24];
        std::snprintf(id, sizeof id, "slot_%02d", i);
        e.id = id;
        populate_slot(e, false, i);
        s.manual_slots.push_back(std::move(e));
    }

    s.auto_slots.clear();
    s.auto_slots.reserve(logic::kMaxAutoSlots);
    for (int i = 1; i <= logic::kMaxAutoSlots; ++i) {
        logic::SlotEntry e{};
        char id[24];
        std::snprintf(id, sizeof id, "autosave_%02d", i);
        e.id = id;
        populate_slot(e, true, i);
        s.auto_slots.push_back(std::move(e));
    }
    // Sort autosaves: occupied newest-first at top, empty slots below.
    std::stable_sort(s.auto_slots.begin(), s.auto_slots.end(), [](const logic::SlotEntry& a, const logic::SlotEntry& b) {
        if (a.occupied != b.occupied) return a.occupied > b.occupied;
        if (a.occupied && b.occupied && a.updated_at != b.updated_at) return a.updated_at > b.updated_at;
        return a.id < b.id;
    });

    s.backup_slots.clear();
    {
        const int pruned = logic::prune_auto_backups(s.backups_root, logic::kMaxAutoBackups,
                                                     logic::kMinNativeBackupReserve);
        if (pruned > 0) {
            NXLOG_I(kTag, "pruned %d old automatic backup(s) (limit=%d, native_reserve=%d)",
                    pruned, logic::kMaxAutoBackups, logic::kMinNativeBackupReserve);
        }
        const int pruned_alvis = logic::prune_alvis_backups(s.backups_root, logic::kMaxAlvisBackups);
        if (pruned_alvis > 0) {
            NXLOG_I(kTag, "pruned %d old Alvis backup(s) (limit=%d)", pruned_alvis, logic::kMaxAlvisBackups);
        }
        std::error_code ec;
        if (stdfs::is_directory(s.backups_root, ec)) {
            for (const auto& ent : stdfs::directory_iterator(s.backups_root, ec)) {
                std::error_code e2;
                if (!ent.is_directory(e2)) continue;
                const std::string name = logic::path_to_u8(ent.path().filename());
                if (!logic::is_backup_folder_name(name)) continue;
                logic::SlotEntry b{};
                b.id = name;
                b.label = logic::format_stamp_pretty(name);
                b.updated_at = name.substr(0, (std::min)(name.size(), size_t{19}));
                if (b.updated_at.size() == 19) {
                    b.updated_at[10] = ' ';
                    b.updated_at[13] = ':';
                    b.updated_at[16] = ':';
                }
                b.is_backup = true;
                b.preview = logic::inspect_save_tree(ent.path());
                logic::ParsedSlotMeta bmeta{};
                const bool has_bmeta = logic::read_backup_meta_file(ent.path(), &bmeta);
                b.is_torna = logic::infer_backup_is_torna(b.preview, has_bmeta, bmeta.is_torna);
                b.occupied = (b.preview.total_bytes > 0);
                if (b.is_torna) {
                    // Clear Base-only preview fields when a dual-save backup actually represents Torna DLC.
                    b.preview.base_header_valid = false;
                    b.preview.party_drivers = {0, 0, 0};
                    b.preview.party_levels = {0, 0, 0};
                    b.preview.party_groups = {};
                    b.preview.gold = 0;
                    b.preview.playtime_sec = 0;
                    b.preview.lead_level = 0;
                    b.preview.chapter = 11u;
                    b.preview.ng_plus = false;
                    if (has_bmeta && bmeta.is_torna) {
                        if (bmeta.has_party) {
                            b.preview.party_groups = bmeta.party_groups;
                            for (size_t k = 0; k < 3u; ++k) b.preview.party_drivers[k] = b.preview.party_groups[k].driver_id;
                        }
                        if (bmeta.playtime_sec > 0u || bmeta.lead_level > 0u || bmeta.gold > 0u) {
                            b.preview.playtime_sec = bmeta.playtime_sec;
                            b.preview.lead_level = bmeta.lead_level;
                            b.preview.gold = bmeta.gold;
                            b.preview.ng_plus = bmeta.ng_plus;
                            b.preview.chapter = bmeta.chapter ? bmeta.chapter : 11u;
                        }
                    }
                    b.area_name = resolve_area_name_locked(s, b.preview.map_id, true,
                                                           (has_bmeta && bmeta.is_torna) ? bmeta.area_name : "");
                } else {
                    b.area_name = resolve_area_name_locked(s, b.preview.map_id, false,
                                                           (has_bmeta && !bmeta.is_torna) ? bmeta.area_name : "");
                }
                if (b.preview.has_base && b.preview.has_torna) {
                    b.trigger_reason = b.is_torna ? "双档 · 伊拉" : "双档 · 本篇";
                }
                if (b.occupied) s.backup_slots.push_back(std::move(b));
            }
            std::sort(s.backup_slots.begin(), s.backup_slots.end(),
                      [](const logic::SlotEntry& a, const logic::SlotEntry& b) { return a.id > b.id; });
        }
    }

    for (int i = 0; i < 3; ++i) clamp_selection_locked(s, i);
    if (index_dirty) {
        write_slots_index_locked(s);
    }
}

void load_autosave_config_locked(SaveSlotsState& s) {
    if (s.autosave_cfg_loaded) return;
    s.autosave_cfg_loaded = true;
    // Preserve autosave for existing Hub opt-ins without enabling background
    // saves for players who only gained F2 through the new UI default.
    const bool opted_in = nxrt::config_has("xc2", "ui_conduit") && nxrt::config_get_bool("xc2", "ui_conduit", false);
    s.autosave_cfg.enabled = nxrt::config_get_bool("xc2", "autosave", opted_in);
    s.autosave_cfg.on_post_battle = nxrt::config_get_bool("xc2", "autosave_post_battle", true);
    s.autosave_cfg.on_map_change = nxrt::config_get_bool("xc2", "autosave_map_change", true);
    s.autosave_cfg.periodic_min = static_cast<int>(
        std::clamp<int64_t>(nxrt::config_get_int("xc2", "autosave_interval_min", 5), 0, 120));
    s.autosave_sched.apply_config(s.autosave_cfg);
}

void persist_autosave_config_locked(SaveSlotsState& s) {
    s.autosave_sched.apply_config(s.autosave_cfg);
    const std::string en_s = s.autosave_cfg.enabled ? "true" : "false";
    const std::string pb_s = s.autosave_cfg.on_post_battle ? "true" : "false";
    const std::string mc_s = s.autosave_cfg.on_map_change ? "true" : "false";
    const std::string iv_s = std::to_string(s.autosave_cfg.periodic_min);
    std::string werr;
    if (!nxrt::config_write_keys("xc2",
                                 {{"autosave", en_s},
                                  {"autosave_post_battle", pb_s},
                                  {"autosave_map_change", mc_s},
                                  {"autosave_interval_min", iv_s}},
                                 &werr)) {
        nxrt::config_set("xc2", "autosave", en_s.c_str());
        nxrt::config_set("xc2", "autosave_post_battle", pb_s.c_str());
        nxrt::config_set("xc2", "autosave_map_change", mc_s.c_str());
        nxrt::config_set("xc2", "autosave_interval_min", iv_s.c_str());
    }
}

void refresh_env_locked(SaveSlotsState& s) {
    const auto& g = bridge();
    bool commit_busy = false, dirty_work = false;
    logic::probe_save_dir_activity(s.save_root, &commit_busy, &dirty_work);

    const bool raw_title = g.in_title_screen.load(std::memory_order_acquire);
    const bool title_ready = raw_title && (g.title_ready_frames.load(std::memory_order_acquire) >= 2u);
    const auto frame = g.field.load();
    const bool field_ready = frame.block == xc2::game::FieldBlock::None;
    const bool has_map = (frame.map_id != 0u);

    s.env.field_ready = field_ready;
    s.env.has_map = has_map;
    s.env.in_battle = frame.in_battle;
    s.env.in_event = frame.in_event;
    s.env.merc_assault = frame.block == xc2::game::FieldBlock::MercAssault;
    s.env.on_title_screen = title_ready;
    s.env.save_task_busy = g.save_task_busy.load(std::memory_order_relaxed) || s.pending_save.active || s.io_in_flight;
    s.env.has_commit_or_journal = commit_busy;
    s.env.has_dirty_work_files = dirty_work;
    s.load_gate = logic::evaluate_restore_gate(s.env);
    s.return_title_gate = logic::evaluate_return_title_gate(s.env);

    s.save_env.field_ready = field_ready;
    s.save_env.has_map = has_map;
    s.save_env.in_battle = s.env.in_battle;
    s.save_env.in_event = s.env.in_event;
    s.save_env.on_title_screen = s.env.on_title_screen;
    s.save_env.save_task_busy = s.env.save_task_busy;
    s.save_gate = logic::evaluate_native_save_gate(s.save_env);
}

void ensure_visible_thumbs_loaded_locked(SaveSlotsState& s) {
    if (s.pane == SubPane::Backups) return;
    const auto& vec = active_list_const(s);
    const int pi = static_cast<int>(s.pane);
    const int start = (std::max)(0, s.scroll_top[pi]);
    const int end = (std::min)(static_cast<int>(vec.size()), start + kVisibleCards + 1);

    for (int i = start; i < end; ++i) {
        const auto& slot = vec[static_cast<size_t>(i)];
        if (!slot.occupied || !slot.has_thumb) continue;
        auto& entry = s.thumb_cache[slot.id];
        if (entry.tried) continue;
        entry.tried = true;

        const stdfs::path p = s.slots_root / logic::u8_to_path(slot.id) / "thumb.png";
        std::vector<uint8_t> rgba;
        uint32_t w = 0, h = 0;
        if (nxrt::gfx::load_png_rgba(logic::path_to_u8(p), &rgba, &w, &h) && w > 0 && h > 0 &&
            rgba.size() == static_cast<size_t>(w) * h * 4u) {
            const uint64_t hnd = nxrt::play::create_hud_texture_rgba8(w, h, rgba.data(), rgba.size());
            if (hnd != 0) {
                entry.tex = hnd;
                entry.w = w;
                entry.h = h;
                s.draw_thumbs[slot.id] = hnd;
            }
        }
    }
}

void capture_thumb_into_job(PendingSaveJob& job) {
    if (job.thumb_ready) return;
    std::vector<uint8_t> clean;
    uint32_t cw = 0, ch = 0;
    uint64_t gen = 0;
    if (xc2::ui::copy_latest_clean_frame(&clean, &cw, &ch, &gen) &&
        gen >= job.want_thumb_gen && cw >= 16 && ch >= 16) {
        if (logic::downsample_rgba8_16x9(clean.data(), cw, ch, logic::kThumbW, logic::kThumbH, &job.thumb_rgba)) {
            job.thumb_ready = true;
        }
    }
}

logic::SlotEntry build_live_backup_meta_locked(const SaveSlotsState& s, const std::string& label) {
    const auto frame = bridge().field.load();
    const bool cur_ira = frame.torna;
    const uint32_t live_map = frame.map_id;
    LiveTornaSnapshot live_torna{};
    if (cur_ira) {
        std::lock_guard<std::mutex> llk(bridge().live_mu);
        live_torna = bridge().live_torna;
    }
    std::string live_area;
    if (live_map != 0u && s.deps.resolve_map_name) {
        live_area = s.deps.resolve_map_name(live_map);
    }
    logic::SlotEntry meta{};
    meta.id = "backup_meta";
    meta.label = label;
    meta.updated_at = now_pretty_stamp();
    meta.is_torna = cur_ira;
    meta.occupied = true;
    meta.preview = logic::inspect_save_tree(s.save_root);
    if (cur_ira && live_torna.valid) {
        apply_live_torna_to_preview(live_torna, meta.preview);
    }
    meta.area_name = !live_area.empty()
        ? live_area
        : resolve_area_name_locked(s, meta.preview.map_id, meta.is_torna, "");
    return meta;
}

// Dispatches snapshot copy + PNG encode + slots.json write onto a background worker thread
// so the presenting thread never stalls on disk I/O or PNG compression.
void launch_async_slot_snapshot_locked(SaveSlotsState& s) {
    if (s.io_thread.joinable()) s.io_thread.join();

    const std::string slot_id = s.pending_save.slot_id;
    const std::string label = s.pending_save.label;
    const bool is_autosave = s.pending_save.is_autosave;
    const bool ret_after = s.pending_save.return_to_title_after;
    const std::string trigger_reason = s.pending_save.trigger_reason;
    const stdfs::path save_root = s.save_root;
    const stdfs::path slots_root = s.slots_root;
    const std::string stamp = now_pretty_stamp();
    std::vector<uint8_t> thumb_rgba = s.pending_save.thumb_ready ? s.pending_save.thumb_rgba : std::vector<uint8_t>{};

    const auto frame = bridge().field.load();
    const bool cur_ira = frame.torna;
    const uint32_t live_map = frame.map_id;
    LiveTornaSnapshot live_torna{};
    if (cur_ira) {
        std::lock_guard<std::mutex> llk(bridge().live_mu);
        live_torna = bridge().live_torna;
    }
    std::string live_area;
    if (live_map != 0u && s.deps.resolve_map_name) {
        live_area = s.deps.resolve_map_name(live_map);
    }

    // Snapshot current slot table & build fallback area resolver text for the worker (zero access to `s.mu` in worker).
    std::vector<logic::SlotEntry> all_slots;
    all_slots.reserve(s.manual_slots.size() + s.auto_slots.size());
    for (const auto& e : s.manual_slots) all_slots.push_back(e);
    for (const auto& e : s.auto_slots) all_slots.push_back(e);

    auto resolve_mapjump_cb = s.deps.resolve_mapjump_name;

    {
        std::lock_guard<std::mutex> iolk(s.io_mu);
        s.io_result = {};
    }
    s.io_in_flight = true;
    s.pending_save.io_dispatched = true;

    s.io_thread = std::thread([&s, slot_id, label, is_autosave, ret_after, trigger_reason,
                               save_root, slots_root, stamp, thumb = std::move(thumb_rgba),
                               cur_ira, live_map, live_torna, live_area,
                               all_slots = std::move(all_slots), resolve_mapjump_cb]() mutable {
        AsyncSnapshotResult res{};
        res.is_autosave = is_autosave;
        res.return_to_title_after = ret_after;
        res.slot_id = slot_id;
        res.label = label;
        res.trigger_reason = trigger_reason;

        if (!logic::is_valid_slot_id(slot_id)) {
            res.err = "无效槽位 ID";
        } else {
            const stdfs::path dst = slots_root / logic::u8_to_path(slot_id);
            if (logic::snapshot_save_tree_atomic(save_root, dst, &res.err)) {
                bool wrote_thumb = false;
                if (thumb.size() == static_cast<size_t>(logic::kThumbW) * logic::kThumbH * 4u) {
                    const stdfs::path tp = dst / "thumb.png";
                    wrote_thumb = nxrt::gfx::save_png_rgba(logic::path_to_u8(tp), thumb.data(),
                                                           logic::kThumbW, logic::kThumbH);
                }

                logic::SlotEntry updated{};
                for (auto& e : all_slots) {
                    if (e.id == slot_id) {
                        e.label = label.empty() ? e.label : label;
                        e.updated_at = stamp;
                        e.trigger_reason = trigger_reason;
                        e.is_autosave = is_autosave;
                        e.is_torna = cur_ira;
                        e.occupied = true;
                        e.has_thumb = wrote_thumb;
                        e.preview = logic::inspect_save_tree(dst);
                        if (cur_ira && live_torna.valid) {
                            apply_live_torna_to_preview(live_torna, e.preview);
                        }
                        if (!live_area.empty()) {
                            e.area_name = live_area;
                        } else if (e.is_torna) {
                            e.area_name = "黄金之国伊拉";
                        } else if (!cur_ira && e.preview.map_id != 0u && resolve_mapjump_cb) {
                            e.area_name = resolve_mapjump_cb(e.preview.map_id);
                        }
                        updated = e;
                        break;
                    }
                }

                // Atomically persist updated slots.json on the worker thread.
                std::error_code ec;
                stdfs::create_directories(slots_root, ec);
                const stdfs::path idx = slots_root / "slots.json";
                const stdfs::path tmp = slots_root / "slots.json.tmp";
                const std::string body = logic::serialize_slots_index_json(all_slots);
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                if (out) {
                    out.write(body.data(), static_cast<std::streamsize>(body.size()));
                    out.close();
                    std::string rerr;
                    logic::atomic_replace_file(tmp, idx, &rerr);
                    stdfs::remove(tmp, ec);
                }

                res.updated_entry = std::move(updated);
                res.ok = true;
                NXLOG_I(kTag, "saved slot '%s' async (auto=%d, thumb=%d, map=%u)",
                        slot_id.c_str(), is_autosave ? 1 : 0, wrote_thumb ? 1 : 0, live_map);
            }
        }

        std::lock_guard<std::mutex> iolk(s.io_mu);
        res.ready = true;
        s.io_result = std::move(res);
    });
}

// Starts a native async save (in-game only; Title Screen is strictly read-only load & manage).
void start_save_to_slot_locked(SaveSlotsState& s, const std::string& slot_id, const std::string& label,
                               bool is_autosave, const std::string& trigger_reason,
                               bool return_to_title_after = false,
                               logic::AutoSaveReason autosave_reason = logic::AutoSaveReason::None) {
    if (s.pending_save.active || s.io_in_flight) {
        if (!is_autosave || return_to_title_after) {
            xc2::ui::push_toast("正在保存中", "请等待当前保存任务完成", 0xF5B942FFu, 2.5f);
        }
        return;
    }
    refresh_env_locked(s);

    if (s.save_env.on_title_screen) {
        if (!is_autosave) {
            xc2::ui::push_toast("标题画面仅支持读档", "请先进入游戏大世界后再新建或覆盖存档", 0xF5B942FFu, 3.0f);
        }
        return;
    }

    if (!s.save_gate.allowed) {
        if (!is_autosave || return_to_title_after) {
            xc2::ui::push_toast("当前无法保存", s.save_gate.reason, 0xF5B942FFu, 3.2f);
        } else if (autosave_reason != logic::AutoSaveReason::None) {
            s.autosave_sched.notify_failed(autosave_reason);
        }
        return;
    }

    PendingSaveJob job{};
    job.active = true;
    job.is_autosave = is_autosave;
    job.return_to_title_after = return_to_title_after;
    job.autosave_reason = autosave_reason;
    job.slot_id = slot_id;
    job.label = label;
    job.trigger_reason = trigger_reason;
    job.elapsed_sec = 0.f;
    job.thumb_wait_sec = 0.f;

    if (is_autosave && !return_to_title_after) {
        // Ask Quick Hub to grab a brand-new clean frame (generation >= want_thumb_gen) while native save runs.
        job.want_thumb_gen = xc2::ui::request_clean_frame_capture();
        NXLOG_I(kTag, "autosave: dispatching '%s' (%s)", slot_id.c_str(), trigger_reason.c_str());
    } else {
        // Manual save or Return-to-Title save while Quick Hub is open: clean frame was captured when F2 opened.
        job.want_thumb_gen = 0;
        capture_thumb_into_job(job);
    }

    s.pending_save = std::move(job);
    s.pending_save.native_dispatched = true;
    bridge().native_save_phase.store(static_cast<int>(NativeSavePhase::Requested), std::memory_order_release);

    if (return_to_title_after) {
        xc2::ui::push_toast("保存至自动槽并返回...", label + "（完成后自动返回主标题）", 0x62E2F5FFu, 2.5f);
    } else if (!is_autosave) {
        xc2::ui::push_toast("正在保存...", label + "（写入原生存档与缩略图）", 0x62E2F5FFu, 2.2f);
    }
}

void execute_return_to_title_locked(SaveSlotsState& s, bool already_saved) {
    refresh_env_locked(s);
    if (!s.return_title_gate.allowed) {
        xc2::ui::push_toast("无法返回标题画面", s.return_title_gate.reason, 0xF5B942FFu, 3.5f);
        return;
    }
    if (!bridge().armed.load(std::memory_order_acquire)) {
        xc2::ui::push_toast("未启用热跳转钩子", "请使用游戏内系统菜单返回标题画面", 0xF5B942FFu, 3.5f);
        return;
    }
    if (bridge().hotload_phase.load(std::memory_order_acquire) != static_cast<int>(HotLoadPhase::Idle)) {
        xc2::ui::push_toast("跳转进行中", "请等待当前流程完成", 0xF5B942FFu, 2.5f);
        return;
    }

    bridge().hotload_phase.store(static_cast<int>(HotLoadPhase::TriggerReturnTitleOnly), std::memory_order_release);
    s.hotload_wait_sec = 0.f;
    s.autosave_sched.reset_anchor();
    xc2::ui::close_quick_hub();
    xc2::ui::push_toast("正在返回标题画面...",
                        already_saved ? "已保存至自动存档槽，正在返回主标题" : "正在返回原版主标题画面",
                        0x5CE1E6FFu, 3.0f);
    NXLOG_I(kTag, "return-to-title requested (already_saved=%d)", already_saved ? 1 : 0);
}

void execute_hot_load_locked(SaveSlotsState& s, const std::string& id, const std::string& label,
                             bool is_backup, bool slot_is_torna) {
    refresh_env_locked(s);
    if (!s.load_gate.allowed) {
        xc2::ui::push_toast("当前无法载入", s.load_gate.reason, 0xF5B942FFu, 3.5f);
        return;
    }
    if (bridge().hotload_phase.load(std::memory_order_acquire) != static_cast<int>(HotLoadPhase::Idle)) {
        xc2::ui::push_toast("载入进行中", "请等待当前读档流程完成", 0xF5B942FFu, 2.5f);
        return;
    }

    const stdfs::path src = (is_backup ? s.backups_root : s.slots_root) / logic::u8_to_path(id);
    const logic::SavePreview prev = logic::inspect_save_tree(src);
    if (prev.total_bytes == 0) {
        xc2::ui::push_toast("载入失败", "目标槽位中未找到有效存档文件", 0xFF6B6BFFu, 3.5f);
        return;
    }

    const bool cur_ira = bridge().field.load().torna;
    // WYSIWYG mode selection: use the exact mode resolved and displayed on the card (`slot_is_torna`).
    bool want_torna = slot_is_torna;
    if (want_torna && !prev.has_torna && prev.has_base) want_torna = false;
    if (!want_torna && !prev.has_base && prev.has_torna) want_torna = true;
    if (want_torna && !prev.has_torna) {
        xc2::ui::push_toast("无法载入黄金之国存档", "该槽位不包含 irasavefile.sav", 0xFF6B6BFFu, 3.5f);
        return;
    }
    if (!want_torna && !prev.has_base) {
        xc2::ui::push_toast("无法载入本篇存档", "该槽位不包含 bf2savefile.sav", 0xFF6B6BFFu, 3.5f);
        return;
    }

    const logic::SlotEntry safety_meta = build_live_backup_meta_locked(s, "载入前备份");
    std::string safety_name;
    std::string err;
    if (!logic::restore_save_tree_safe(src, s.save_root, s.backups_root, now_folder_stamp(),
                                       &safety_name, &err, &safety_meta)) {
        xc2::ui::push_toast("载入失败", err, 0xFF6B6BFFu, 4.0f);
        NXLOG_W(kTag, "restore_save_tree_safe failed for '%s': %s", id.c_str(), err.c_str());
        return;
    }

    refresh_slots_locked(s);
    const bool on_title = s.env.on_title_screen;
    const bool armed = bridge().armed.load(std::memory_order_acquire);

    if (!armed) {
        xc2::ui::push_toast("存档已恢复至磁盘", label + "（请返回标题界面点击继续）", 0x5CE1E6FFu, 4.5f);
        return;
    }

    bridge().hotload_want_torna.store(want_torna, std::memory_order_release);
    bridge().hotload_did_switch.store(false, std::memory_order_release);
    bridge().hotload_phase.store(
        static_cast<int>(on_title ? HotLoadPhase::TriggerTitleReload : HotLoadPhase::TriggerReturnTitle),
        std::memory_order_release);
    s.hotload_wait_sec = 0.f;
    s.autosave_sched.reset_anchor();

    // Close Quick Hub immediately so the player sees the clean fade & reload transition.
    xc2::ui::close_quick_hub();
    const bool cross_mode = (cur_ira != want_torna);
    const std::string sub = cross_mode
        ? (label + (want_torna ? "（自动切换至黄金之国并载入）" : "（自动切换至本篇并载入）"))
        : (label + "（已备份原进度，正在自动载入）");
    xc2::ui::push_toast("正在载入存档...", sub, want_torna ? 0xF5B942FFu : 0x5CE1E6FFu, 3.8f);
    NXLOG_I(kTag, "hot-load started for '%s' (on_title=%d, cur_ira=%d, want_torna=%d, safety=%s)",
            id.c_str(), on_title ? 1 : 0, cur_ira ? 1 : 0, want_torna ? 1 : 0, safety_name.c_str());
}

bool create_manual_backup_locked(SaveSlotsState& s) {
    refresh_env_locked(s);
    if (s.env.save_task_busy || s.env.has_commit_or_journal || s.env.has_dirty_work_files) {
        xc2::ui::push_toast("当前无法备份", "检测到存档正在写入，请稍候再试", 0xF5B942FFu, 3.0f);
        return false;
    }
    const std::string base_name = now_folder_stamp() + "_manual";
    std::string folder_name = base_name;
    stdfs::path dst = s.backups_root / logic::u8_to_path(folder_name);
    std::error_code ec;
    int suffix = 1;
    while (stdfs::exists(dst, ec) && suffix < 100) {
        folder_name = base_name + "_" + std::to_string(suffix++);
        dst = s.backups_root / logic::u8_to_path(folder_name);
    }
    std::string err;
    if (!logic::snapshot_save_tree_atomic(s.save_root, dst, &err)) {
        xc2::ui::push_toast("手动备份失败", err, 0xFF6B6BFFu, 3.8f);
        return false;
    }
    const logic::SlotEntry meta = build_live_backup_meta_locked(s, "手动备份");
    logic::write_backup_meta_file(dst, meta);
    refresh_slots_locked(s);
    xc2::ui::push_toast("已创建手动备份", logic::format_stamp_pretty(folder_name), 0x34D399FFu, 3.0f);
    NXLOG_I(kTag, "created manual backup '%s'", folder_name.c_str());
    return true;
}

bool create_alvis_backup_locked(SaveSlotsState& s) {
    refresh_env_locked(s);
    if (s.env.save_task_busy || s.env.has_commit_or_journal || s.env.has_dirty_work_files) {
        xc2::ui::push_toast("当前无法备份", "检测到存档正在写入，请稍候再试", 0xF5B942FFu, 3.0f);
        return false;
    }
    const stdfs::path newest = logic::find_newest_alvis_backup(s.backups_root);
    if (!newest.empty() && logic::save_tree_matches(s.save_root, newest)) {
        NXLOG_I(kTag, "reused identical Alvis backup '%s'", logic::path_to_u8(newest.filename()).c_str());
        return true;
    }
    const std::string base_name = now_folder_stamp() + "_alvis";
    std::string folder_name = base_name;
    stdfs::path dst = s.backups_root / logic::u8_to_path(folder_name);
    std::error_code ec;
    int suffix = 1;
    while (stdfs::exists(dst, ec) && suffix < 100) {
        folder_name = base_name + "_" + std::to_string(suffix++);
        dst = s.backups_root / logic::u8_to_path(folder_name);
    }
    std::string err;
    if (!logic::snapshot_save_tree_atomic(s.save_root, dst, &err)) {
        xc2::ui::push_toast("Alvis 备份失败", err, 0xFF6B6BFFu, 3.8f);
        return false;
    }
    const logic::SlotEntry meta = build_live_backup_meta_locked(s, "Alvis 备份");
    logic::write_backup_meta_file(dst, meta);
    logic::prune_alvis_backups(s.backups_root, logic::kMaxAlvisBackups);
    refresh_slots_locked(s);
    NXLOG_I(kTag, "created Alvis rolling backup '%s'", folder_name.c_str());
    return true;
}

void delete_backup_locked(SaveSlotsState& s, const std::string& backup_id) {
    if (!logic::is_backup_folder_name(backup_id)) return;
    const stdfs::path target = s.backups_root / logic::u8_to_path(backup_id);
    if (logic::paths_overlap(target, s.save_root)) return;
    std::error_code ec;
    stdfs::remove_all(target, ec);
    if (ec) {
        xc2::ui::push_toast("删除备份失败", ec.message(), 0xFF6B6BFFu, 3.5f);
        return;
    }
    refresh_slots_locked(s);
    xc2::ui::push_toast("已删除历史备份", logic::format_stamp_pretty(backup_id), 0x94A3B8FFu, 2.5f);
    NXLOG_I(kTag, "deleted backup '%s'", backup_id.c_str());
}

void delete_slot_locked(SaveSlotsState& s, const std::string& slot_id, bool is_autosave) {
    auto& vec = is_autosave ? s.auto_slots : s.manual_slots;
    for (const auto& e : vec) {
        if (e.id == slot_id && e.locked) {
            xc2::ui::push_toast("槽位已锁定", "请先按 [L] 解锁后再删除", 0xF5B942FFu, 3.0f);
            return;
        }
    }
    if (!logic::is_valid_slot_id(slot_id)) return;
    const stdfs::path target = s.slots_root / logic::u8_to_path(slot_id);
    if (logic::paths_overlap(target, s.save_root)) return;
    std::error_code ec;
    stdfs::remove_all(target, ec);
    if (ec) {
        xc2::ui::push_toast("删除失败", ec.message(), 0xFF6B6BFFu, 3.5f);
        return;
    }
    for (auto& e : vec) {
        if (e.id == slot_id) {
            e.occupied = false;
            e.has_thumb = false;
            e.locked = false;
            e.updated_at.clear();
            e.area_name.clear();
            e.trigger_reason.clear();
            e.preview = {};
            break;
        }
    }
    write_slots_index_locked(s);
    invalidate_thumb_locked(s, slot_id);
    refresh_slots_locked(s);
    xc2::ui::push_toast("已删除存档槽位", slot_id, 0x94A3B8FFu, 2.5f);
}

void toggle_lock_locked(SaveSlotsState& s) {
    if (s.pane == SubPane::Backups) return;
    auto& vec = active_list_locked(s);
    const int idx = s.selected_idx[static_cast<int>(s.pane)];
    if (idx < 0 || idx >= static_cast<int>(vec.size())) return;
    auto& e = vec[static_cast<size_t>(idx)];
    if (!e.occupied) return;
    e.locked = !e.locked;
    write_slots_index_locked(s);
    xc2::ui::push_toast(e.locked ? "已锁定存档槽位" : "已解锁存档槽位",
                        e.label + (e.locked ? "（防止误覆盖或删除）" : "（可重新覆盖或删除）"),
                        e.locked ? 0xF5B942FFu : 0x5CE1E6FFu, 2.4f);
}

std::string pick_next_autosave_slot_locked(const SaveSlotsState& s) {
    // 1. Prefer the first unoccupied autosave slot (autosave_01..05).
    for (int i = 1; i <= logic::kMaxAutoSlots; ++i) {
        char id[24];
        std::snprintf(id, sizeof id, "autosave_%02d", i);
        bool occupied = false;
        for (const auto& e : s.auto_slots) {
            if (e.id == id) {
                occupied = e.occupied;
                break;
            }
        }
        if (!occupied) return id;
    }
    // 2. Otherwise overwrite the oldest UNLOCKED autosave slot.
    const logic::SlotEntry* oldest = nullptr;
    for (const auto& e : s.auto_slots) {
        if (e.locked) continue;
        if (!oldest || e.updated_at < oldest->updated_at) {
            oldest = &e;
        }
    }
    return oldest ? oldest->id : std::string{};
}

void trigger_action_for_selected_locked(SaveSlotsState& s, int act_idx) {
    const int pi = static_cast<int>(s.pane);
    const auto& vec = active_list_const(s);
    const bool has_sel = (!vec.empty() && s.selected_idx[pi] >= 0 &&
                          s.selected_idx[pi] < static_cast<int>(vec.size()));
    const logic::SlotEntry* sel = has_sel ? &vec[static_cast<size_t>(s.selected_idx[pi])] : nullptr;

    if (s.pane == SubPane::Manual) {
        if (act_idx == 0 && sel) {
            if (s.env.on_title_screen) {
                xc2::ui::push_toast("标题画面仅支持读档", "请先进入游戏后再新建或覆盖存档", 0xF5B942FFu, 3.0f);
                return;
            }
            // New / Overwrite manual slot.
            if (sel->occupied && sel->locked) {
                xc2::ui::push_toast("槽位已锁定", "请先按 [L] 解锁后再覆盖", 0xF5B942FFu, 3.0f);
                return;
            }
            if (!sel->occupied) {
                start_save_to_slot_locked(s, sel->id, sel->label, false, "");
            } else {
                s.confirm = ConfirmKind::OverwriteManual;
                s.confirm_target_id = sel->id;
                s.confirm_target_label = sel->label;
            }
        } else if (act_idx == 1 && sel && sel->occupied) {
            s.confirm = ConfirmKind::LoadSlot;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        } else if (act_idx == 2 && sel && sel->occupied) {
            toggle_lock_locked(s);
        } else if (act_idx == 3 && sel && sel->occupied) {
            if (sel->locked) {
                xc2::ui::push_toast("槽位已锁定", "请先按 [L] 解锁后再删除", 0xF5B942FFu, 3.0f);
                return;
            }
            s.confirm = ConfirmKind::DeleteSlot;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        }
    } else if (s.pane == SubPane::AutoSave) {
        if (act_idx == 0 && sel && sel->occupied) {
            s.confirm = ConfirmKind::LoadSlot;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        } else if (act_idx == 1 && sel && sel->occupied) {
            toggle_lock_locked(s);
        } else if (act_idx == 2 && sel && sel->occupied) {
            if (sel->locked) {
                xc2::ui::push_toast("槽位已锁定", "请先按 [L] 解锁后再删除", 0xF5B942FFu, 3.0f);
                return;
            }
            s.confirm = ConfirmKind::DeleteSlot;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        } else if (act_idx == 3) {
            s.autosave_cfg.enabled = !s.autosave_cfg.enabled;
            persist_autosave_config_locked(s);
            xc2::ui::push_toast(s.autosave_cfg.enabled ? "已开启自动保存" : "已关闭自动保存",
                                s.autosave_cfg.enabled ? "可在上方自由开关脱战/切图/定时触发" : "手动存档与读前安全备份仍正常工作",
                                s.autosave_cfg.enabled ? 0x34D399FFu : 0x94A3B8FFu, 2.6f);
        }
    } else {
        // Backups pane: Load backup, Instant Manual Backup, Delete backup, Refresh list.
        if (act_idx == 0 && sel && sel->occupied) {
            s.confirm = ConfirmKind::LoadSlot;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        } else if (act_idx == 1) {
            create_manual_backup_locked(s);
        } else if (act_idx == 2 && sel && sel->occupied) {
            s.confirm = ConfirmKind::DeleteBackup;
            s.confirm_target_id = sel->id;
            s.confirm_target_label = sel->label;
        } else if (act_idx == 3) {
            refresh_slots_locked(s);
            xc2::ui::push_toast("已刷新历史备份", "共 " + std::to_string(s.backup_slots.size()) + " 份记录",
                                0x5CE1E6FFu, 2.0f);
        }
    }
}

void open_return_title_dialog_locked(SaveSlotsState& s) {
    refresh_env_locked(s);
    if (!s.return_title_gate.allowed) {
        xc2::ui::push_toast("当前无法返回标题", s.return_title_gate.reason, 0xF5B942FFu, 3.0f);
        return;
    }
    const bool can_autosave = s.save_gate.allowed && !pick_next_autosave_slot_locked(s).empty();
    s.confirm = ConfirmKind::ReturnToTitle;
    s.confirm_target_id.clear();
    s.confirm_target_label.clear();
    s.dialog_focus_idx = can_autosave ? 0 : 1;
    s.hovered_dialog_btn = -1;
}

void on_open_module() {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    load_autosave_config_locked(s);
    s.confirm = ConfirmKind::None;
    s.wheel_accum = 0.f;
    s.dragging_scrollbar = false;
    s.hovered_scrollbar = false;
    s.hovered_dialog_btn = -1;
    s.hovered_return_title = false;
    s.hovered_autosave_chip = -1;
    s.dbl_click.reset();
    refresh_slots_locked(s);
    refresh_env_locked(s);
    ensure_visible_thumbs_loaded_locked(s);
}

void on_close_module() {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    s.confirm = ConfirmKind::None;
    s.wheel_accum = 0.f;
    s.dragging_scrollbar = false;
    s.hovered_scrollbar = false;
    s.hovered_dialog_btn = -1;
    s.hovered_return_title = false;
    s.hovered_autosave_chip = -1;
    s.dbl_click.reset();
}

void on_tick_module(float dt_sec, bool hub_open) {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    const float dt = std::clamp(dt_sec, 0.f, 0.25f);
    if (s.all_locked_toast_cd > 0.f) s.all_locked_toast_cd = (std::max)(0.f, s.all_locked_toast_cd - dt);

    load_autosave_config_locked(s);
    if (s.save_root.empty()) {
        refresh_paths_locked(s);
        refresh_slots_locked(s);
    }

    // 0. Harvest completed background disk snapshot / PNG encode job (zero render-thread disk hitch!).
    if (s.io_in_flight) {
        AsyncSnapshotResult done{};
        {
            std::lock_guard<std::mutex> iolk(s.io_mu);
            if (s.io_result.ready) {
                done = std::move(s.io_result);
                s.io_result = {};
            }
        }
        if (done.ready) {
            if (s.io_thread.joinable()) s.io_thread.join();
            s.io_in_flight = false;
            s.pending_save = {};
            bridge().native_save_phase.store(static_cast<int>(NativeSavePhase::Idle), std::memory_order_release);

            if (done.ok) {
                auto& vec = done.is_autosave ? s.auto_slots : s.manual_slots;
                for (auto& e : vec) {
                    if (e.id == done.slot_id) {
                        e = done.updated_entry;
                        break;
                    }
                }
                if (done.is_autosave) {
                    std::stable_sort(s.auto_slots.begin(), s.auto_slots.end(),
                                     [](const logic::SlotEntry& a, const logic::SlotEntry& b) {
                                         if (a.occupied != b.occupied) return a.occupied > b.occupied;
                                         if (a.occupied && b.occupied && a.updated_at != b.updated_at)
                                             return a.updated_at > b.updated_at;
                                         return a.id < b.id;
                                     });
                }
                clamp_selection_locked(s, done.is_autosave ? 1 : 0);
                invalidate_thumb_locked(s, done.slot_id);
                s.autosave_sched.notify_saved();
                if (done.return_to_title_after) {
                    execute_return_to_title_locked(s, /*already_saved=*/true);
                } else if (done.is_autosave) {
                    xc2::ui::push_toast("自动保存完成", done.trigger_reason + " · " + done.label, 0x38BDF8FFu, 2.8f);
                } else {
                    xc2::ui::push_toast("保存成功", done.label + "（原生存档 + 场景缩略图）", 0x34D399FFu, 3.0f);
                }
            } else {
                xc2::ui::push_toast("快照写入失败", done.err, 0xFF6B6BFFu, 4.0f);
            }
        }
    }

    // 1. Poll pending native async save guest completion -> hand off to background disk worker.
    if (s.pending_save.active && !s.pending_save.io_dispatched) {
        s.pending_save.elapsed_sec += dt;
        if (!s.pending_save.thumb_ready) {
            capture_thumb_into_job(s.pending_save);
        }
        const int ph = bridge().native_save_phase.load(std::memory_order_acquire);
        if (ph == static_cast<int>(NativeSavePhase::GuestDone)) {
            bool commit_busy = false, dirty_work = false;
            logic::probe_save_dir_activity(s.save_root, &commit_busy, &dirty_work);
            if (!commit_busy && !dirty_work) {
                // Give async GPU thumbnail capture up to 0.35s to arrive (normally 1-2 frames = 16-33 ms) before falling back.
                if (!s.pending_save.thumb_ready && s.pending_save.thumb_wait_sec < 0.35f) {
                    s.pending_save.thumb_wait_sec += dt;
                } else {
                    launch_async_slot_snapshot_locked(s);
                }
            }
        } else if (ph == static_cast<int>(NativeSavePhase::Failed) || s.pending_save.elapsed_sec > 15.0f) {
            const bool was_auto = s.pending_save.is_autosave;
            const bool was_ret = s.pending_save.return_to_title_after;
            const logic::AutoSaveReason failed_reason = s.pending_save.autosave_reason;
            s.pending_save = {};
            bridge().native_save_phase.store(static_cast<int>(NativeSavePhase::Idle), std::memory_order_release);
            if (was_auto && !was_ret && failed_reason != logic::AutoSaveReason::None) {
                s.autosave_sched.notify_failed(failed_reason);
                NXLOG_W(kTag, "autosave: native save failed; re-queued '%s' for retry",
                        logic::autosave_reason_label(failed_reason));
            }
            if (!was_auto || was_ret) {
                xc2::ui::push_toast("原生保存失败", "当前游戏状态拒绝存盘或等待超时", 0xFF6B6BFFu, 3.8f);
            }
        }
    }

    // 2. Poll Hot-Load / Return-to-Title completion / failure feedback.
    const int lph = bridge().hotload_phase.load(std::memory_order_acquire);
    if (lph == static_cast<int>(HotLoadPhase::Completed)) {
        bridge().hotload_phase.store(static_cast<int>(HotLoadPhase::Idle), std::memory_order_release);
        s.hotload_wait_sec = 0.f;
        s.autosave_sched.reset_anchor();  // avoid misclassifying loaded map as an in-session MapChange
    } else if (lph == static_cast<int>(HotLoadPhase::ReturnTitleCompleted)) {
        bridge().hotload_phase.store(static_cast<int>(HotLoadPhase::Idle), std::memory_order_release);
        s.hotload_wait_sec = 0.f;
        s.autosave_sched.reset_anchor();
    } else if (lph == static_cast<int>(HotLoadPhase::Failed)) {
        bridge().hotload_phase.store(static_cast<int>(HotLoadPhase::Idle), std::memory_order_release);
        s.hotload_wait_sec = 0.f;
        xc2::ui::push_toast("跳转未能自动完成", "如已读档请手动返回标题点击「继续」", 0xF5B942FFu, 5.0f);
    } else if (lph != static_cast<int>(HotLoadPhase::Idle)) {
        s.hotload_wait_sec += dt;
        if (s.hotload_wait_sec > 25.0f) {
            bridge().hotload_phase.store(static_cast<int>(HotLoadPhase::Idle), std::memory_order_release);
            s.hotload_wait_sec = 0.f;
            xc2::ui::push_toast("跳转等待超时", "请检查游戏状态，必要时手动返回标题画面", 0xF5B942FFu, 4.5f);
        }
    }

    // 3. Background Auto-Save scheduler: always advances active-play timers (even while F2 is open, since XC2
    // keeps running underneath), but only dispatches saves when Hub is closed so clean thumbnails never capture UI.
    if (!s.pending_save.active && !s.io_in_flight &&
        lph == static_cast<int>(HotLoadPhase::Idle) &&
        bridge().armed.load(std::memory_order_acquire)) {
        const auto& g = bridge();
        const auto frame = g.field.load();
        const uint32_t map_id = frame.map_id;
        const bool on_title = g.in_title_screen.load(std::memory_order_acquire);
        logic::NativeSaveEnv nenv{};
        nenv.field_ready = frame.block == xc2::game::FieldBlock::None;
        nenv.has_map = (map_id != 0u);
        nenv.in_battle = frame.in_battle;
        nenv.in_event = frame.in_event;
        nenv.on_title_screen = on_title;
        nenv.save_task_busy = g.save_task_busy.load(std::memory_order_relaxed);
        const bool safe_now = logic::evaluate_native_save_gate(nenv).allowed;

        const logic::AutoSaveReason reason =
            s.autosave_sched.update(safe_now, nenv.in_battle, on_title, map_id, dt, /*allow_dispatch=*/!hub_open);
        if (reason != logic::AutoSaveReason::None) {
            const std::string slot_id = pick_next_autosave_slot_locked(s);
            if (!slot_id.empty()) {
                std::string label = "自动保存";
                for (const auto& e : s.auto_slots) {
                    if (e.id == slot_id) {
                        label = e.label;
                        break;
                    }
                }
                start_save_to_slot_locked(s, slot_id, label, true, logic::autosave_reason_label(reason), false, reason);
            } else if (s.all_locked_toast_cd <= 0.f) {
                s.all_locked_toast_cd = 60.f;
                xc2::ui::push_toast("自动保存已跳过", "5 个自动槽位均已锁定，请解锁至少 1 个", 0xF5B942FFu, 3.5f);
            }
        }
    }

    // 4. While Hub is open: periodically re-probe gate & lazy-load visible thumbnails.
    if (hub_open) {
        s.env_probe_accum += dt;
        if (s.env_probe_accum >= 0.35f) {
            s.env_probe_accum = 0.f;
            refresh_env_locked(s);
        }
        ensure_visible_thumbs_loaded_locked(s);
    }
}

bool on_input_module(const xc2::ui::HubInputEvent& ev, const nxrt::gfx::RectF& body_rect, float scale) {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    const bool show_ret = !s.env.on_title_screen;
    const bool show_auto_bar = (s.pane == SubPane::AutoSave);
    const ModuleLayout L = compute_layout(body_rect, scale, show_ret, show_auto_bar);

    // 1. Confirmation dialog modal intercepts all input first.
    if (s.confirm != ConfirmKind::None) {
        s.dragging_scrollbar = false;
        s.hovered_scrollbar = false;
        s.hovered_return_title = false;
        s.hovered_autosave_chip = -1;
        s.hovered_dialog_btn = -1;

        if (s.confirm == ConfirmKind::ReturnToTitle) {
            const bool can_autosave = s.save_gate.allowed && !pick_next_autosave_slot_locked(s).empty();
            if (ev.left) s.dialog_focus_idx = (s.dialog_focus_idx + 2) % 3;
            else if (ev.right) s.dialog_focus_idx = (s.dialog_focus_idx + 1) % 3;
            if (ev.mouse_in_safe) {
                for (int i = 0; i < 3; ++i) {
                    if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog3_btn[i])) {
                        s.hovered_dialog_btn = i;
                        s.dialog_focus_idx = i;
                    }
                }
            }
            if (ev.cancel) {
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cancel);
                s.confirm = ConfirmKind::None;
                s.hovered_dialog_btn = -1;
                return true;
            }
            int chosen = -1;
            if (ev.confirm) chosen = s.dialog_focus_idx;
            if (ev.mouse_click && ev.mouse_in_safe) {
                if (!nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog3_box)) {
                    xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cancel);
                    s.confirm = ConfirmKind::None;
                    s.hovered_dialog_btn = -1;
                    return true;
                }
                for (int i = 0; i < 3; ++i) {
                    if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog3_btn[i])) {
                        chosen = i;
                    }
                }
            }
            if (chosen == 2) {
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cancel);
                s.confirm = ConfirmKind::None;
                s.hovered_dialog_btn = -1;
                return true;
            } else if (chosen == 0) {
                if (!can_autosave) {
                    xc2::ui::sfx::play(xc2::ui::sfx::Cue::Error);
                    xc2::ui::push_toast("无法保存至自动槽",
                                        !s.save_gate.allowed ? s.save_gate.reason : "5 个自动槽位均已锁定",
                                        0xF5B942FFu, 3.2f);
                    return true;
                }
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                const std::string slot_id = pick_next_autosave_slot_locked(s);
                std::string label = "自动保存";
                for (const auto& e : s.auto_slots) {
                    if (e.id == slot_id) { label = e.label; break; }
                }
                s.confirm = ConfirmKind::None;
                s.hovered_dialog_btn = -1;
                start_save_to_slot_locked(s, slot_id, label, true, "返回标题前保存", /*return_to_title_after=*/true);
                return true;
            } else if (chosen == 1) {
                s.confirm = ConfirmKind::None;
                s.hovered_dialog_btn = -1;
                execute_return_to_title_locked(s, /*already_saved=*/false);
                return true;
            }
            return false;
        }

        if (ev.mouse_in_safe) {
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog_confirm_btn)) {
                s.hovered_dialog_btn = 0;
            } else if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog_cancel_btn)) {
                s.hovered_dialog_btn = 1;
            }
        }
        if (ev.cancel) {
            xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cancel);
            s.confirm = ConfirmKind::None;
            s.hovered_dialog_btn = -1;
            return true;
        }
        bool do_confirm = ev.confirm;
        if (ev.mouse_click && ev.mouse_in_safe) {
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog_confirm_btn)) {
                do_confirm = true;
            } else if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog_cancel_btn) ||
                       !nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.dialog_box)) {
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cancel);
                s.confirm = ConfirmKind::None;
                s.hovered_dialog_btn = -1;
                return true;
            }
        }
        if (do_confirm) {
            xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
            const ConfirmKind kind = s.confirm;
            const std::string tid = s.confirm_target_id;
            const std::string tlbl = s.confirm_target_label;
            const bool is_auto = (s.pane == SubPane::AutoSave);
            const bool is_bak = (s.pane == SubPane::Backups);
            s.confirm = ConfirmKind::None;
            s.hovered_dialog_btn = -1;
            if (kind == ConfirmKind::OverwriteManual) {
                start_save_to_slot_locked(s, tid, tlbl, false, "");
            } else if (kind == ConfirmKind::LoadSlot) {
                bool target_is_torna = false;
                for (const auto& e : active_list_const(s)) {
                    if (e.id == tid) { target_is_torna = e.is_torna; break; }
                }
                execute_hot_load_locked(s, tid, tlbl, is_bak, target_is_torna);
            } else if (kind == ConfirmKind::DeleteSlot) {
                delete_slot_locked(s, tid, is_auto);
            } else if (kind == ConfirmKind::DeleteBackup) {
                delete_backup_locked(s, tid);
            }
            return true;
        }
        return false;
    }

    // 2. Sub-pane navigation (Left / Right or mouse click on sub-pane pills).
    if (ev.left) {
        s.pane = static_cast<SubPane>((static_cast<int>(s.pane) + 2) % 3);
        s.wheel_accum = 0.f;
        s.dragging_scrollbar = false;
        s.dbl_click.reset();
        ensure_visible_thumbs_loaded_locked(s);
        xc2::ui::sfx::play(xc2::ui::sfx::Cue::Tab);
    } else if (ev.right) {
        s.pane = static_cast<SubPane>((static_cast<int>(s.pane) + 1) % 3);
        s.wheel_accum = 0.f;
        s.dragging_scrollbar = false;
        s.dbl_click.reset();
        ensure_visible_thumbs_loaded_locked(s);
        xc2::ui::sfx::play(xc2::ui::sfx::Cue::Tab);
    }

    const int pi = static_cast<int>(s.pane);
    const auto& vec = active_list_const(s);
    const int n = static_cast<int>(vec.size());
    if (ev.up && n > 0) {
        s.selected_idx[pi] = (s.selected_idx[pi] + n - 1) % n;
        clamp_selection_locked(s, pi);
        ensure_visible_thumbs_loaded_locked(s);
        xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cursor);
    } else if (ev.down && n > 0) {
        s.selected_idx[pi] = (s.selected_idx[pi] + 1) % n;
        clamp_selection_locked(s, pi);
        ensure_visible_thumbs_loaded_locked(s);
        xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cursor);
    }

    // 2b. Mouse wheel scrolling linked directly to list viewport & scrollbar thumb.
    if (std::fabs(ev.mouse_wheel_y) > 0.001f && n > kVisibleCards) {
        const int next_top = logic::apply_wheel_scroll(s.scroll_top[pi], ev.mouse_wheel_y, kVisibleCards, n, &s.wheel_accum);
        if (next_top != s.scroll_top[pi]) {
            s.scroll_top[pi] = next_top;
            ensure_visible_thumbs_loaded_locked(s);
        }
    }

    // 3. Mouse hover, scrollbar drag & click hit-testing (strictly inside 16:9 safe_rect).
    s.hovered_card = -1;
    s.hovered_action = -1;
    s.hovered_scrollbar = false;
    s.hovered_return_title = false;
    s.hovered_autosave_chip = -1;
    if (!ev.mouse_down) s.dragging_scrollbar = false;

    if (ev.mouse_in_safe) {
        if (show_ret && nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.return_title_btn)) {
            s.hovered_return_title = true;
            if (ev.mouse_click) {
                open_return_title_dialog_locked(s);
                return false;
            }
        }
        if (show_auto_bar) {
            for (int i = 0; i < 4; ++i) {
                if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.autosave_chip[i])) {
                    s.hovered_autosave_chip = i;
                    if (ev.mouse_click) {
                        if (i == 0) s.autosave_cfg.enabled = !s.autosave_cfg.enabled;
                        else if (i == 1) s.autosave_cfg.on_post_battle = !s.autosave_cfg.on_post_battle;
                        else if (i == 2) s.autosave_cfg.on_map_change = !s.autosave_cfg.on_map_change;
                        else if (i == 3) s.autosave_cfg.periodic_min = logic::next_autosave_interval_min(s.autosave_cfg.periodic_min);
                        persist_autosave_config_locked(s);
                        return false;
                    }
                }
            }
        }
        if (n > kVisibleCards) {
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.scrollbar_hit_rect)) {
                s.hovered_scrollbar = true;
                if (ev.mouse_click) {
                    s.dragging_scrollbar = true;
                }
            }
            if (s.dragging_scrollbar && ev.mouse_down) {
                const int next_top = logic::scroll_top_from_rail_y(
                    ev.mouse_y, L.list_area.y, L.list_area.h, kVisibleCards, n);
                if (next_top != s.scroll_top[pi]) {
                    s.scroll_top[pi] = next_top;
                    ensure_visible_thumbs_loaded_locked(s);
                }
                return false;
            }
        }
        for (int i = 0; i < 3; ++i) {
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.pane_btn[i])) {
                if (ev.mouse_click && static_cast<int>(s.pane) != i) {
                    s.pane = static_cast<SubPane>(i);
                    s.wheel_accum = 0.f;
                    s.dragging_scrollbar = false;
                    s.dbl_click.reset();
                    ensure_visible_thumbs_loaded_locked(s);
                    xc2::ui::sfx::play(xc2::ui::sfx::Cue::Tab);
                }
            }
        }
        const int top = s.scroll_top[pi];
        for (int row = 0; row < kVisibleCards; ++row) {
            const int idx = top + row;
            if (idx >= n) break;
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.card_rects[row])) {
                s.hovered_card = idx;
                if (ev.mouse_click) {
                    s.selected_idx[pi] = idx;
                    clamp_selection_locked(s, pi);
                    xc2::ui::sfx::play(xc2::ui::sfx::Cue::Cursor);
                    if (s.dbl_click.register_click(idx, ev.now_sec)) {
                        const auto& slot = vec[static_cast<size_t>(idx)];
                        if (slot.occupied) {
                            xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                            s.confirm = ConfirmKind::LoadSlot;
                            s.confirm_target_id = slot.id;
                            s.confirm_target_label = slot.label;
                        } else if (s.pane == SubPane::Manual && !s.env.on_title_screen) {
                            xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                            // Double-click empty manual slot -> direct new save (in-game only).
                            start_save_to_slot_locked(s, slot.id, slot.label, false, "");
                        }
                    }
                }
            }
        }
        const int act_count = 4;
        for (int i = 0; i < act_count; ++i) {
            if (nxrt::gfx::point_in_rect(ev.mouse_x, ev.mouse_y, L.action_btn[i])) {
                s.hovered_action = i;
                if (ev.mouse_click) {
                    xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                    trigger_action_for_selected_locked(s, i);
                }
            }
        }
    }

    // 4. Keyboard / Gamepad shortcuts.
    if (ev.confirm) {
        const bool has_sel = (n > 0 && s.selected_idx[pi] >= 0 && s.selected_idx[pi] < n);
        if (has_sel) {
            const auto& slot = vec[static_cast<size_t>(s.selected_idx[pi])];
            if (slot.occupied) {
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                s.confirm = ConfirmKind::LoadSlot;
                s.confirm_target_id = slot.id;
                s.confirm_target_label = slot.label;
            } else if (s.pane == SubPane::Manual && !s.env.on_title_screen) {
                xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
                start_save_to_slot_locked(s, slot.id, slot.label, false, "");
            }
        }
    } else if (ev.action_x) {
        xc2::ui::sfx::play(xc2::ui::sfx::Cue::Confirm);
        if (s.pane == SubPane::Manual) {
            trigger_action_for_selected_locked(s, 0);
        } else if (s.pane == SubPane::AutoSave) {
            trigger_action_for_selected_locked(s, 3);
        } else if (s.pane == SubPane::Backups) {
            trigger_action_for_selected_locked(s, 1);
        }
    } else if (ev.action_l) {
        if (s.pane == SubPane::Backups) trigger_action_for_selected_locked(s, 3);
        else toggle_lock_locked(s);
    } else if (ev.action_y) {
        if (s.pane == SubPane::Manual) trigger_action_for_selected_locked(s, 3);
        else if (s.pane == SubPane::AutoSave) trigger_action_for_selected_locked(s, 2);
        else if (s.pane == SubPane::Backups) trigger_action_for_selected_locked(s, 2);
    }
    return false;
}

// Pure read-only UI renderer. ZERO guest writes, ZERO disk I/O, ZERO state mutation.
void on_draw_module(const nxrt::gfx::CanvasBuildCtx& ctx, const nxrt::gfx::RectF& body_rect, float alpha) {
    auto& s = mod();
    SubPane pane;
    std::vector<logic::SlotEntry> vec;
    int manual_occ = 0, auto_occ = 0, backup_cnt = 0;
    int sel_idx = 0, scroll_top = 0, hov_card = -1, hov_act = -1, hov_dlg_btn = -1, dlg_focus = 0;
    int hov_auto_chip = -1;
    bool hov_sb = false, drag_sb = false, hov_ret = false;
    ConfirmKind confirm = ConfirmKind::None;
    std::string confirm_label;
    logic::RestoreGateResult load_gate{};
    logic::NativeSaveGateResult save_gate{};
    logic::ReturnTitleGateResult ret_gate{};
    logic::AutoSaveConfig auto_cfg{};
    float periodic_rem_sec = -1.f;
    bool sched_inited = false;
    bool can_autosave_for_ret = false;
    bool save_busy = false;
    bool on_title = false;
    std::unordered_map<std::string, uint64_t> thumbs;

    {
        std::lock_guard<std::mutex> lk(s.mu);
        pane = s.pane;
        const int pi = static_cast<int>(pane);
        vec = active_list_const(s);
        for (const auto& e : s.manual_slots) if (e.occupied) ++manual_occ;
        for (const auto& e : s.auto_slots) if (e.occupied) ++auto_occ;
        backup_cnt = static_cast<int>(s.backup_slots.size());
        sel_idx = s.selected_idx[pi];
        scroll_top = s.scroll_top[pi];
        hov_card = s.hovered_card;
        hov_act = s.hovered_action;
        hov_dlg_btn = s.hovered_dialog_btn;
        dlg_focus = s.dialog_focus_idx;
        hov_sb = s.hovered_scrollbar;
        drag_sb = s.dragging_scrollbar;
        hov_ret = s.hovered_return_title;
        hov_auto_chip = s.hovered_autosave_chip;
        confirm = s.confirm;
        confirm_label = xc2::ui::hub_message(s.confirm_target_label);
        load_gate = s.load_gate;
        save_gate = s.save_gate;
        ret_gate = s.return_title_gate;
        auto_cfg = s.autosave_cfg;
        periodic_rem_sec = s.autosave_sched.periodic_remaining_sec();
        sched_inited = s.autosave_sched.initialized;
        can_autosave_for_ret = s.save_gate.allowed && !pick_next_autosave_slot_locked(s).empty();
        save_busy = s.pending_save.active || s.io_in_flight;
        on_title = s.env.on_title_screen;
        thumbs = s.draw_thumbs;
    }

    const float sc = ctx.scale;
    const bool show_ret = !on_title;
    const bool show_auto_bar = (pane == SubPane::AutoSave);
    const ModuleLayout L = compute_layout(body_rect, sc, show_ret, show_auto_bar);
    const xc2::ui::WilayAtlas* face_atlas = nullptr;
    const xc2::ui::WilayAtlas* mnu_face_atlas = nullptr;
    const xc2::ui::WilayAtlas* ira_face_atlas = nullptr;

    auto resolve_portrait_uv = [&](uint16_t char_id, xc2::ui::AtlasCellUV& out_uv) -> bool {
        if (char_id == 0u) return false;
        const int ira_cell = logic::torna_face_cell_for(char_id);
        if (ira_cell >= 0) {
            if (!ira_face_atlas) ira_face_atlas = xc2::ui::acquire_wilay("/menu/image/dlc3_btl_face.wilay");
            return xc2::ui::compute_cell_uv(ira_face_atlas, kFaceAtlasCellPx,
                                            static_cast<uint32_t>(ira_cell), 0.055f, out_uv);
        }
        const xc2::party::PortraitCellRef ref = xc2::party::portrait_for_character(char_id);
        if (ref.atlas == xc2::party::PortraitAtlasKind::FaceWilay) {
            if (!face_atlas) face_atlas = xc2::ui::acquire_wilay("/menu/image/face.wilay");
            return xc2::ui::compute_cell_uv(face_atlas, kFaceAtlasCellPx,
                                            static_cast<uint32_t>(ref.cell), 0.055f, out_uv);
        }
        if (ref.atlas == xc2::party::PortraitAtlasKind::MenuFaceWilay) {
            if (!mnu_face_atlas) mnu_face_atlas = xc2::ui::acquire_wilay("/menu/image/mnu_face.wilay");
            return xc2::ui::compute_cell_uv(mnu_face_atlas, 192u,
                                            static_cast<uint32_t>(ref.cell), 0.145f, out_uv);
        }
        return false;
    };

    // 1. Sub-pane pills.
    char pill_txt[3][64];
    std::snprintf(pill_txt[0], sizeof pill_txt[0], xc2::ui::tr("手动存档 (%d/%d)", "Manual (%d/%d)"), manual_occ, logic::kMaxManualSlots);
    std::snprintf(pill_txt[1], sizeof pill_txt[1], xc2::ui::tr("自动保存 (%d/%d)", "Auto (%d/%d)"), auto_occ, logic::kMaxAutoSlots);
    std::snprintf(pill_txt[2], sizeof pill_txt[2], xc2::ui::tr("历史备份 (%d)", "Backups (%d)"), backup_cnt);
    for (int i = 0; i < 3; ++i) {
        const bool active = (static_cast<int>(pane) == i);
        nxrt::gfx::SdfDrawParams p{};
        p.x = L.pane_btn[i].x;
        p.y = L.pane_btn[i].y;
        p.w = L.pane_btn[i].w;
        p.h = L.pane_btn[i].h;
        p.bevel_px = 7.f * sc;
        p.border_px = active ? 1.8f * sc : 1.0f * sc;
        p.glow_softness_px = active ? 7.f * sc : 0.f;
        p.focus_t = active ? 0.45f : 0.f;
        p.alpha = alpha;
        p.fill_rgba0 = active ? 0x133852EB : 0x0A1526CC;
        p.fill_rgba1 = active ? 0x0A2135EB : 0x070E1BCC;
        p.border_rgba = active ? 0x62E2F5FF : 0x334D66AA;
        p.glow_rgba = active ? 0x38BDF844 : 0x00000000;
        ctx.emit_sdf(p);

        float tw = 0.f, th = 0.f;
        const float fsz = 17.f * sc;
        ctx.measure_text(fsz, pill_txt[i], &tw, &th);
        ctx.text_outlined(p.x + (p.w - tw) * 0.5f, p.y + (p.h - th) * 0.5f, fsz,
                          active ? 0xF0FBFFFFu : 0x94A3B8EEu, 0x020610CCu, pill_txt[i]);
    }

    // 2. Status & live gate bar (+ One-Click Return-to-Title button when in-game).
    {
        const bool ok_green = save_busy ? false : (load_gate.allowed && (save_gate.allowed || on_title));
        const uint32_t accent = save_busy ? 0x62E2F5FFu : (ok_green ? 0x34D399FFu : 0xF5B942FFu);
        nxrt::gfx::SdfDrawParams sb{};
        sb.x = L.status_bar.x;
        sb.y = L.status_bar.y;
        sb.w = L.status_bar.w;
        sb.h = L.status_bar.h;
        sb.bevel_px = 5.f * sc;
        sb.border_px = 1.0f * sc;
        sb.alpha = alpha;
        sb.fill_rgba0 = 0x081322CCu;
        sb.fill_rgba1 = 0x060D18CCu;
        sb.border_rgba = (accent & 0xFFFFFF00u) | 0x88u;
        ctx.emit_sdf(sb);

        const char* status_msg = save_busy
            ? xc2::ui::tr("正在后台执行原生保存并生成缩略图，请稍候...", "Saving progress and thumbnail…")
            : (load_gate.allowed ? (on_title ? load_gate.reason
                                             : (save_gate.allowed ? load_gate.reason : save_gate.reason))
                                 : load_gate.reason);
        ctx.text(sb.x + 12.f * sc, sb.y + 5.f * sc, 15.f * sc, accent, xc2::ui::hub_message(status_msg).c_str());

        if (show_ret) {
            const bool ret_en = ret_gate.allowed && !save_busy;
            nxrt::gfx::SdfDrawParams rb{};
            rb.x = L.return_title_btn.x;
            rb.y = L.return_title_btn.y;
            rb.w = L.return_title_btn.w;
            rb.h = L.return_title_btn.h;
            rb.bevel_px = 5.f * sc;
            rb.border_px = (ret_en && hov_ret) ? 1.6f * sc : 1.0f * sc;
            rb.alpha = alpha;
            rb.fill_rgba0 = ret_en ? (hov_ret ? 0x2B2412EEu : 0x1A1810DDu) : 0x08101A99u;
            rb.fill_rgba1 = ret_en ? 0x12100CDDu : 0x060B1299u;
            rb.border_rgba = ret_en ? (hov_ret ? 0xFFD97AFFu : 0xF5B942CCu) : 0x2A3B4D66u;
            ctx.emit_sdf(rb);

            const char* rtxt = xc2::ui::tr("返回主标题", "Title screen");
            float rw = 0.f, rh = 0.f;
            ctx.measure_text(14.5f * sc, rtxt, &rw, &rh);
            ctx.text(rb.x + (rb.w - rw) * 0.5f, rb.y + (rb.h - rh) * 0.5f,
                     14.5f * sc, ret_en ? 0xFFE8A3FFu : 0x5A6F8588u, rtxt);
        }
    }

    // 2b. Inline Auto-Save toggle chips on AutoSave pane (live-persisted to nxrt.ini).
    if (show_auto_bar) {
        char iv_buf[48];
        if (auto_cfg.periodic_min > 0) {
            if (auto_cfg.enabled && !on_title && sched_inited && periodic_rem_sec >= 0.f) {
                const int rem_s = static_cast<int>(std::ceil(periodic_rem_sec));
                if (rem_s <= 0) {
                    std::snprintf(iv_buf, sizeof iv_buf, xc2::ui::tr("定时: %d分 (关F2存)", "%dm · Close F2 to save"), auto_cfg.periodic_min);
                } else {
                    std::snprintf(iv_buf, sizeof iv_buf, xc2::ui::tr("定时: %d分 (%02d:%02d)", "%dm (%02d:%02d)"),
                                  auto_cfg.periodic_min, rem_s / 60, rem_s % 60);
                }
            } else {
                std::snprintf(iv_buf, sizeof iv_buf, xc2::ui::tr("定时: %d分钟", "Timer: %dm"), auto_cfg.periodic_min);
            }
        } else {
            std::snprintf(iv_buf, sizeof iv_buf, "%s", xc2::ui::tr("定时: 关", "Timer: Off"));
        }

        const char* chip_lbl[4] = {
            auto_cfg.enabled ? xc2::ui::tr("自动保存: 开", "Autosave: On") : xc2::ui::tr("自动保存: 关", "Autosave: Off"),
            auto_cfg.on_post_battle ? xc2::ui::tr("脱战触发: 开", "Battle: On") : xc2::ui::tr("脱战触发: 关", "Battle: Off"),
            auto_cfg.on_map_change ? xc2::ui::tr("切图触发: 开", "Travel: On") : xc2::ui::tr("切图触发: 关", "Travel: Off"),
            iv_buf,
        };
        const bool chip_on[4] = {
            auto_cfg.enabled,
            auto_cfg.enabled && auto_cfg.on_post_battle,
            auto_cfg.enabled && auto_cfg.on_map_change,
            auto_cfg.enabled && auto_cfg.periodic_min > 0,
        };
        for (int i = 0; i < 4; ++i) {
            const bool hov = (hov_auto_chip == i);
            const bool on = chip_on[i];
            nxrt::gfx::SdfDrawParams cp{};
            cp.x = L.autosave_chip[i].x;
            cp.y = L.autosave_chip[i].y;
            cp.w = L.autosave_chip[i].w;
            cp.h = L.autosave_chip[i].h;
            cp.bevel_px = 5.f * sc;
            cp.border_px = hov ? 1.5f * sc : 1.0f * sc;
            cp.alpha = alpha;
            cp.fill_rgba0 = on ? (hov ? 0x13384CEEu : 0x0C2636DDu) : (hov ? 0x132030DDu : 0x08111CCCu);
            cp.fill_rgba1 = on ? 0x081A26DDu : 0x060B12CCu;
            cp.border_rgba = on ? (hov ? 0x7CEEFFFFu : 0x38BDF8BBu) : (hov ? 0x647B94CCu : 0x2B3F5488u);
            ctx.emit_sdf(cp);

            float cw = 0.f, ch = 0.f;
            ctx.measure_text(14.f * sc, chip_lbl[i], &cw, &ch);
            ctx.text(cp.x + (cp.w - cw) * 0.5f, cp.y + (cp.h - ch) * 0.5f,
                     14.f * sc, on ? 0xE6F8FFFFu : 0x8BA2B8CCu, chip_lbl[i]);
        }
    }

    // 3. Modern Save Cards (4 visible at once, scrollable).
    const int total = static_cast<int>(vec.size());
    if (total == 0) {
        const float fsz = 18.f * sc;
        const char* empty_msg = xc2::ui::tr("暂无历史备份记录（载入或提交存档时将自动生成安全备份）", "No backups yet. Backups are created when saving or loading.");
        float tw = 0.f, th = 0.f;
        ctx.measure_text(fsz, empty_msg, &tw, &th);
        ctx.text(L.list_area.x + (L.list_area.w - tw) * 0.5f,
                 L.list_area.y + (L.list_area.h - th) * 0.5f,
                 fsz, 0x94A3B8CCu, empty_msg);
    } else {
        for (int row = 0; row < kVisibleCards; ++row) {
            const int idx = scroll_top + row;
            if (idx >= total) break;
            const auto& slot = vec[static_cast<size_t>(idx)];
            const auto shown_label = xc2::ui::hub_message(slot.label);
            const auto shown_reason = xc2::ui::hub_message(slot.trigger_reason);
            const auto shown_date = xc2::ui::hub_message(slot.updated_at);
            const bool selected = (idx == sel_idx);
            const bool hovered = (idx == hov_card);
            const nxrt::gfx::RectF& cr = L.card_rects[row];

            nxrt::gfx::SdfDrawParams card{};
            card.x = cr.x;
            card.y = cr.y;
            card.w = cr.w;
            card.h = cr.h;
            card.bevel_px = 9.f * sc;
            card.border_px = selected ? 2.0f * sc : (hovered ? 1.4f * sc : 1.0f * sc);
            card.glow_softness_px = selected ? 8.f * sc : 0.f;
            card.focus_t = selected ? 0.55f : (hovered ? 0.2f : 0.f);
            card.alpha = alpha;
            card.fill_rgba0 = selected ? 0x12304AE6u : (hovered ? 0x0E2236DDu : 0x091524CCu);
            card.fill_rgba1 = selected ? 0x0A1C30E6u : 0x060E1ACCu;
            card.border_rgba = selected ? 0x62E2F5FFu : (slot.locked ? 0xF5B942BBu : 0x2B425BAAu);
            card.glow_rgba = selected ? 0x38BDF844u : 0x00000000u;
            ctx.emit_sdf(card);

            // Left 16:9 thumbnail box.
            const float pad_in = 8.f * sc;
            const float th_h = cr.h - pad_in * 2.f;
            const float th_w = th_h * (16.f / 9.f);
            const float th_x = cr.x + pad_in;
            const float th_y = cr.y + pad_in;

            uint64_t thumb_tex = 0;
            if (slot.occupied && slot.has_thumb) {
                auto it = thumbs.find(slot.id);
                if (it != thumbs.end()) thumb_tex = it->second;
            }

            if (thumb_tex != 0) {
                nxrt::gfx::SdfDrawParams tp{};
                tp.x = th_x;
                tp.y = th_y;
                tp.w = th_w;
                tp.h = th_h;
                tp.bevel_px = 6.f * sc;
                tp.border_px = selected ? 1.5f * sc : 1.0f * sc;
                tp.glow_softness_px = 0.f;
                tp.fill_rgba0 = 0xFFFFFFFFu;
                tp.fill_rgba1 = 0xFFFFFFFFu;
                tp.border_rgba = selected ? 0x62E2F5FFu : 0x3B5773CCu;
                tp.glow_rgba = 0u;
                tp.alpha = alpha;
                tp.mode = nxrt::gfx::SdfMode::ChamferTex;
                tp.u0 = 0.f; tp.v0 = 0.f; tp.u1 = 1.f; tp.v1 = 1.f;
                ctx.emit_sdf(tp, thumb_tex);
            } else if (slot.occupied && slot.is_backup) {
                const bool is_alvis = logic::is_alvis_backup_name(slot.id);
                const bool is_manual = logic::is_manual_backup_name(slot.id);
                const bool is_pre = logic::is_pre_restore_backup_name(slot.id);
                const uint32_t accent = is_alvis    ? 0xF5D27AFFu
                                        : is_manual ? 0x7CE8B5FFu
                                        : is_pre    ? 0xF5A855FFu
                                                    : 0x70DEEDFFu;
                const char* tag_txt = is_alvis    ? xc2::ui::tr("Alvis 备份", "Alvis")
                                      : is_manual ? xc2::ui::tr("手动备份", "Manual")
                                      : is_pre    ? xc2::ui::tr("载入前备份", "Pre-load")
                                                  : xc2::ui::tr("原生备份", "Native");

                nxrt::gfx::SdfDrawParams ph{};
                ph.x = th_x;
                ph.y = th_y;
                ph.w = th_w;
                ph.h = th_h;
                ph.bevel_px = 6.f * sc;
                ph.border_px = selected ? 1.5f * sc : 1.0f * sc;
                ph.alpha = alpha;
                ph.fill_rgba0 = 0x0D1E32DDu;
                ph.fill_rgba1 = 0x060E1ADDu;
                ph.border_rgba = (accent & 0xFFFFFF00u) | (selected ? 0xFFu : 0x99u);
                ctx.emit_sdf(ph);

                std::vector<xc2::ui::AtlasCellUV> puvs;
                for (size_t k = 0; k < 3u; ++k) {
                    uint16_t cid = slot.preview.party_groups[k].driver_id;
                    if (!cid) cid = slot.preview.party_drivers[k];
                    xc2::ui::AtlasCellUV uv{};
                    if (cid && resolve_portrait_uv(cid, uv)) puvs.push_back(uv);
                }
                if (!puvs.empty()) {
                    const float gap = 4.f * sc;
                    const float psize = (std::min)(th_h * 0.56f, (th_w - gap * 4.f) / 3.f);
                    const float row_w = psize * static_cast<float>(puvs.size()) +
                                        gap * static_cast<float>(puvs.size() - 1u);
                    const float px0 = th_x + (th_w - row_w) * 0.5f;
                    const float py0 = th_y + 6.f * sc;
                    for (size_t k = 0; k < puvs.size(); ++k) {
                        nxrt::gfx::SdfDrawParams pp{};
                        pp.mode = nxrt::gfx::SdfMode::ChamferTex;
                        pp.x = px0 + static_cast<float>(k) * (psize + gap);
                        pp.y = py0;
                        pp.w = psize;
                        pp.h = psize;
                        pp.bevel_px = 4.f * sc;
                        pp.border_px = 1.0f * sc;
                        pp.fill_rgba0 = 0xFFFFFFFFu;
                        pp.fill_rgba1 = 0xFFFFFFFFu;
                        pp.border_rgba = (accent & 0xFFFFFF00u) | 0xBBu;
                        pp.alpha = alpha;
                        pp.u0 = puvs[k].u0;
                        pp.v0 = puvs[k].v0;
                        pp.u1 = puvs[k].u1;
                        pp.v1 = puvs[k].v1;
                        ctx.emit_sdf(pp, puvs[k].tex_handle);
                    }
                    float tw = 0.f, thh = 0.f;
                    const float tfsz = 12.5f * sc;
                    ctx.measure_text(tfsz, tag_txt, &tw, &thh);
                    ctx.text(th_x + (th_w - tw) * 0.5f, th_y + th_h - thh - 5.f * sc, tfsz, accent, tag_txt);
                } else {
                    float pw = 0.f, phh = 0.f;
                    const float pfsz = 14.f * sc;
                    ctx.measure_text(pfsz, tag_txt, &pw, &phh);
                    ctx.text(th_x + (th_w - pw) * 0.5f, th_y + (th_h - phh) * 0.5f, pfsz, accent, tag_txt);
                }
            } else {
                nxrt::gfx::SdfDrawParams ph{};
                ph.x = th_x;
                ph.y = th_y;
                ph.w = th_w;
                ph.h = th_h;
                ph.bevel_px = 6.f * sc;
                ph.border_px = 1.0f * sc;
                ph.alpha = alpha;
                ph.fill_rgba0 = slot.occupied ? 0x0B1B2ECCu : 0x060D17AAu;
                ph.fill_rgba1 = 0x050A12CCu;
                ph.border_rgba = slot.occupied ? 0x34516DAAu : 0x22334688u;
                ctx.emit_sdf(ph);

                const char* ph_txt = !slot.occupied ? xc2::ui::tr("+ 空槽位", "+ Empty")
                                                    : xc2::ui::tr("无缩略图", "No preview");
                float pw = 0.f, phh = 0.f;
                const float pfsz = 14.f * sc;
                ctx.measure_text(pfsz, ph_txt, &pw, &phh);
                ctx.text(th_x + (th_w - pw) * 0.5f, th_y + (th_h - phh) * 0.5f,
                         pfsz, slot.occupied ? 0x7D97B2CCu : 0x526A82AAu, ph_txt);
            }

            // Middle metadata columns.
            const float mid_x = th_x + th_w + 14.f * sc;
            const float right_edge = cr.x + cr.w - 14.f * sc;

            // Row 1: Title + Lock badge + Chapter/NG+ badge + Trigger badge.
            const float r1_y = cr.y + 9.f * sc;
            ctx.text_outlined(mid_x, r1_y, 18.f * sc,
                              selected ? 0xFFFFFFFFu : (slot.occupied ? 0xE2F1FCFFu : 0x7A90A8CCu),
                              0x020610CCu, shown_label.c_str());

            float title_w = 0.f, title_h = 0.f;
            ctx.measure_text(18.f * sc, shown_label.c_str(), &title_w, &title_h);
            float badge_x = mid_x + title_w + 10.f * sc;

            if (slot.locked) {
                const char* lk_txt = xc2::ui::tr("[已锁定]", "[Locked]");
                ctx.text(badge_x, r1_y + 2.f * sc, 14.f * sc, 0xF5B942FFu, lk_txt);
                float bw = 0.f, bh = 0.f;
                ctx.measure_text(14.f * sc, lk_txt, &bw, &bh);
                badge_x += bw + 10.f * sc;
            }
            if (slot.occupied) {
                const bool torna_slot = slot.is_torna || (slot.preview.has_torna && !slot.preview.has_base);
                const std::string ch_str = xc2::ui::hub_message(logic::format_chapter_zh(slot.preview.chapter,
                                                                    slot.preview.ng_plus, torna_slot));
                ctx.text(badge_x, r1_y + 2.5f * sc, 14.5f * sc,
                         torna_slot ? 0xF5B942FFu : 0x62E2F5FFu, ch_str.c_str());
                float bw = 0.f, bh = 0.f;
                ctx.measure_text(14.5f * sc, ch_str.c_str(), &bw, &bh);
                badge_x += bw + 10.f * sc;
                if (!slot.trigger_reason.empty()) {
                    ctx.text(badge_x, r1_y + 2.5f * sc, 14.f * sc, 0x38BDF8EEu, shown_reason.c_str());
                    float tw = 0.f, th = 0.f;
                    ctx.measure_text(14.f * sc, shown_reason.c_str(), &tw, &th);
                    badge_x += tw + 10.f * sc;
                }
            }
            const float r1_end_x = badge_x;

            // Row 2: Localized scene / area name.
            const float r2_y = cr.y + cr.h * 0.40f;
            float r2_end_x = mid_x;
            if (slot.occupied) {
                const bool torna_slot = slot.is_torna || (slot.preview.has_torna && !slot.preview.has_base);
                const std::string scene = !slot.area_name.empty()
                    ? xc2::ui::hub_save_area(slot.preview.map_id, torna_slot, slot.area_name)
                    : (torna_slot ? xc2::ui::tr("黄金之国伊拉", "Torna") : xc2::ui::tr("阿伐利缇亚 / 探索区域", "Field"));
                ctx.text(mid_x, r2_y, 17.f * sc, 0xD7EEFCFFu, scene.c_str());
                float sw = 0.f, sh = 0.f;
                ctx.measure_text(17.f * sc, scene.c_str(), &sw, &sh);
                r2_end_x = mid_x + sw;
            } else {
                const char* empty_hint = (pane == SubPane::Manual)
                    ? (on_title ? xc2::ui::tr("标题画面仅支持载入已有槽位（进入游戏后可新建保存）", "Load only. Enter the game to create saves.")
                                : xc2::ui::tr("双击或按 [N / X] 直接触发原生保存并写入此槽位", "Double-click or press N / X to save here."))
                    : (auto_cfg.enabled ? xc2::ui::tr("等待脱战 / 切图 / 定时自动保存触发", "Waiting for an autosave trigger.")
                                        : xc2::ui::tr("自动保存已关闭（点击上方「自动保存」可随时开启）", "Autosave is off. Enable it above."));
                ctx.text(mid_x, r2_y, 15.f * sc, 0x647B94CCu, empty_hint);
            }

            // Row 3: Play time + Lead Level + Gold (Base Game, or Torna DLC when cached).
            const float r3_y = cr.y + cr.h - 24.f * sc;
            const bool is_torna_card = slot.is_torna || (slot.preview.has_torna && !slot.preview.has_base);
            const bool has_rich_stats =
                (!is_torna_card && slot.preview.base_header_valid) ||
                (is_torna_card && (slot.preview.playtime_sec > 0u || slot.preview.lead_level > 0u || slot.preview.gold > 0u));
            if (slot.occupied && has_rich_stats) {
                char info[128];
                const std::string pt = logic::format_playtime_hm(slot.preview.playtime_sec);
                const std::string gd = format_gold(slot.preview.gold);
                if (slot.preview.lead_level > 0) {
                    std::snprintf(info, sizeof info, xc2::ui::tr("游玩 %s   Lv.%u   %s", "Time %s   Lv.%u   %s"),
                                  pt.c_str(), static_cast<unsigned>(slot.preview.lead_level), gd.c_str());
                } else {
                    std::snprintf(info, sizeof info, xc2::ui::tr("游玩 %s   %s", "Time %s   %s"), pt.c_str(), gd.c_str());
                }
                ctx.text(mid_x, r3_y, 14.f * sc, is_torna_card ? 0xF5D27AE8u : 0x9BB5CCEEu, info);
            } else if (slot.occupied) {
                const std::string sz = logic::format_bytes_short(slot.preview.total_bytes);
                const std::string sub_info = is_torna_card ? (xc2::ui::tr("黄金之国伊拉 DLC 存档 · ", "Torna DLC · ") + sz) : sz;
                ctx.text(mid_x, r3_y, 14.f * sc, is_torna_card ? 0xF5D27ACCu : 0x9BB5CCEEu, sub_info.c_str());
            }

            // Right side: Plan A horizontal 3-group active party portraits (Base Game & Torna DLC) + timestamp.
            // Each group renders Leader/Vanguard (32x32 gold chamfered frame) + up to 3 Blades / 2 Rear Guards
            // (24x24 cyan chamfered frames), right-aligned with subtle vertical dividers between groups.
            if (slot.occupied) {
                struct ResolvedGroup {
                    bool has_leader = false;
                    xc2::ui::AtlasCellUV leader_uv{};
                    xc2::ui::AtlasCellUV blade_uvs[3]{};
                    int blade_cnt = 0;
                };
                ResolvedGroup groups[3]{};
                int grp_cnt = 0;

                for (size_t gi = 0; gi < 3u; ++gi) {
                    const auto& pg = slot.preview.party_groups[gi];
                    const uint16_t leader_id = pg.driver_id ? pg.driver_id : slot.preview.party_drivers[gi];
                    if (leader_id == 0u) continue;
                    ResolvedGroup rg{};
                    rg.has_leader = resolve_portrait_uv(leader_id, rg.leader_uv);
                    for (size_t bi = 0; bi < 3u; ++bi) {
                        if (pg.blades[bi] == 0u) continue;
                        xc2::ui::AtlasCellUV buv{};
                        if (resolve_portrait_uv(pg.blades[bi], buv)) {
                            rg.blade_uvs[rg.blade_cnt++] = buv;
                        }
                    }
                    if (rg.has_leader || rg.blade_cnt > 0) {
                        groups[grp_cnt++] = rg;
                    }
                }

                if (grp_cnt > 0) {
                    // Enlarged Plan A portrait sizes (96x96 / 76x76 px at 2K) with measured anti-overlap fit.
                    constexpr float kBaseDrv = 48.f;
                    constexpr float kBaseBld = 38.f;
                    constexpr float kBaseInGap = 3.5f;
                    constexpr float kBaseBldGap = 2.5f;
                    constexpr float kBaseGrpGap = 10.f;

                    float raw_w = 0.f;
                    for (int g = 0; g < grp_cnt; ++g) {
                        if (g > 0) raw_w += kBaseGrpGap;
                        if (groups[g].has_leader) raw_w += kBaseDrv;
                        if (groups[g].blade_cnt > 0) {
                            if (groups[g].has_leader) raw_w += kBaseInGap;
                            raw_w += static_cast<float>(groups[g].blade_cnt) * kBaseBld +
                                     static_cast<float>(groups[g].blade_cnt - 1) * kBaseBldGap;
                        }
                    }
                    const float text_left_bound = (std::max)(r1_end_x, r2_end_x) + 12.f * sc;
                    const float max_avail_w = (std::max)(160.f * sc, right_edge - text_left_bound);
                    const float fit_k = (raw_w * sc > max_avail_w && raw_w > 0.f)
                                            ? std::clamp(max_avail_w / (raw_w * sc), 0.68f, 1.0f)
                                            : 1.0f;
                    const float ps = sc * fit_k;
                    const float drv_sz = kBaseDrv * ps;
                    const float bld_sz = kBaseBld * ps;
                    const float in_gap = kBaseInGap * ps;
                    const float bld_gap = kBaseBldGap * ps;
                    const float grp_gap = kBaseGrpGap * ps;
                    const float total_w = raw_w * ps;

                    float px = right_edge - total_w;
                    const float band_top = cr.y + 7.f * sc;
                    const float band_bot = r3_y - 5.f * sc;
                    const float py = band_top + (std::max)(0.f, (band_bot - band_top - drv_sz) * 0.5f);
                    const float bld_y = py + (drv_sz - bld_sz);  // crisp shared bottom baseline above timestamp
                    const uint32_t drv_border = selected ? 0xFFE082FFu : (is_torna_card ? 0xF5B942EEu : 0xF5C862DDu);
                    const uint32_t bld_border = selected ? 0x6BE7F8FFu : (is_torna_card ? 0xD9A955CCu : 0x4EAAC8CCu);

                    for (int g = 0; g < grp_cnt; ++g) {
                        if (g > 0) {
                            // Subtle vertical group separator centered inside grp_gap.
                            nxrt::gfx::SdfDrawParams sep{};
                            sep.x = px + grp_gap * 0.5f - 0.6f * sc;
                            sep.y = py + 6.f * ps;
                            sep.w = 1.2f * sc;
                            sep.h = drv_sz - 12.f * ps;
                            sep.radius_px = 0.5f * sc;
                            sep.border_px = 0.f;
                            sep.alpha = alpha * 0.65f;
                            sep.fill_rgba0 = is_torna_card ? 0xF5B94277u : 0x5CE1E677u;
                            sep.fill_rgba1 = is_torna_card ? 0xF5B94222u : 0x5CE1E622u;
                            sep.mode = nxrt::gfx::SdfMode::RoundBox;
                            ctx.emit_sdf(sep);
                            px += grp_gap;
                        }
                        if (groups[g].has_leader) {
                            nxrt::gfx::SdfDrawParams dp{};
                            dp.x = px;
                            dp.y = py;
                            dp.w = drv_sz;
                            dp.h = drv_sz;
                            dp.bevel_px = 6.f * ps;
                            dp.border_px = 1.8f * sc;
                            dp.glow_softness_px = selected ? 3.5f * sc : 0.f;
                            dp.fill_rgba0 = 0xFFFFFFFFu;
                            dp.fill_rgba1 = 0xFFFFFFFFu;
                            dp.border_rgba = drv_border;
                            dp.glow_rgba = selected ? 0xF5D27A44u : 0u;
                            dp.alpha = alpha;
                            dp.mode = nxrt::gfx::SdfMode::ChamferTex;
                            dp.u0 = groups[g].leader_uv.u0;
                            dp.v0 = groups[g].leader_uv.v0;
                            dp.u1 = groups[g].leader_uv.u1;
                            dp.v1 = groups[g].leader_uv.v1;
                            ctx.emit_sdf(dp, groups[g].leader_uv.tex_handle);
                            px += drv_sz;
                            if (groups[g].blade_cnt > 0) px += in_gap;
                        }
                        for (int b = 0; b < groups[g].blade_cnt; ++b) {
                            nxrt::gfx::SdfDrawParams bp{};
                            bp.x = px;
                            bp.y = bld_y;
                            bp.w = bld_sz;
                            bp.h = bld_sz;
                            bp.bevel_px = 5.f * ps;
                            bp.border_px = 1.4f * sc;
                            bp.glow_softness_px = 0.f;
                            bp.fill_rgba0 = 0xFFFFFFFFu;
                            bp.fill_rgba1 = 0xFFFFFFFFu;
                            bp.border_rgba = bld_border;
                            bp.glow_rgba = 0u;
                            bp.alpha = alpha;
                            bp.mode = nxrt::gfx::SdfMode::ChamferTex;
                            bp.u0 = groups[g].blade_uvs[b].u0;
                            bp.v0 = groups[g].blade_uvs[b].v0;
                            bp.u1 = groups[g].blade_uvs[b].u1;
                            bp.v1 = groups[g].blade_uvs[b].v1;
                            ctx.emit_sdf(bp, groups[g].blade_uvs[b].tex_handle);
                            px += bld_sz;
                            if (b + 1 < groups[g].blade_cnt) px += bld_gap;
                        }
                    }
                }

                if (!slot.updated_at.empty()) {
                    float tw = 0.f, th = 0.f;
                    const float tfsz = 14.f * sc;
                    ctx.measure_text(tfsz, shown_date.c_str(), &tw, &th);
                    ctx.text(right_edge - tw, r3_y, tfsz, 0x8BA5BECCu, shown_date.c_str());
                }
            }
        }

        // Interactive scrollbar rail on right when list exceeds visible cards (linked with mouse wheel & drag).
        if (total > kVisibleCards) {
            const bool sb_active = hov_sb || drag_sb;
            const float rail_w = sb_active ? 7.f * sc : 5.5f * sc;
            const float rail_x = L.list_area.x + L.list_area.w - rail_w - 1.f * sc;
            xc2::ui::sdf::ScrollbarStyle sb_style{};
            sb_style.mode = nxrt::gfx::SdfMode::RoundBox;
            sb_style.corner_px = rail_w * 0.5f;
            sb_style.min_thumb_h = 26.f * sc;
            sb_style.max_thumb_ratio = 0.9f;
            sb_style.track_rgba = sb_active ? 0x1D334ABBu : 0x16263899u;
            sb_style.thumb_rgba0 = drag_sb ? 0xA8F6FFFFu : (hov_sb ? 0x8AEFFFFFu : 0x62E2F5DDu);
            sb_style.thumb_rgba1 = drag_sb ? 0x5CE1E6FFu : (hov_sb ? 0x4CD4F5FFu : 0x38BDF8DDu);
            xc2::ui::sdf::scrollbar(ctx, {rail_x, L.list_area.y, rail_w, L.list_area.h},
                                    kVisibleCards, total, scroll_top, alpha, sb_style);
        }
    }

    // 4. Bottom Action Bar.
    const bool has_sel = (total > 0 && sel_idx >= 0 && sel_idx < total);
    const bool sel_occ = has_sel && vec[static_cast<size_t>(sel_idx)].occupied;
    const bool sel_locked = has_sel && vec[static_cast<size_t>(sel_idx)].locked;

    struct ActBtn {
        const char* label;
        bool enabled;
        uint32_t border_rgba;
    };
    std::vector<ActBtn> acts;
    if (pane == SubPane::Manual) {
        acts.push_back({sel_occ ? xc2::ui::tr("[N/X] 覆盖保存", "[N/X] Overwrite") : xc2::ui::tr("[N/X] 新建存档", "[N/X] New save"),
                        has_sel && !sel_locked && !save_busy && save_gate.allowed && !on_title, 0x34D399FFu});
        acts.push_back({xc2::ui::tr("[A/双击] 直接载入", "[A/2×] Load"), sel_occ && load_gate.allowed, 0x62E2F5FFu});
        acts.push_back({sel_locked ? xc2::ui::tr("[L] 解锁槽位", "[L] Unlock") : xc2::ui::tr("[L] 锁定保护", "[L] Lock"), sel_occ, 0xF5B942FFu});
        acts.push_back({xc2::ui::tr("[Del/Y] 删除槽位", "[Del/Y] Delete"), sel_occ && !sel_locked, 0xF87171FFu});
    } else if (pane == SubPane::AutoSave) {
        acts.push_back({xc2::ui::tr("[A/双击] 直接载入", "[A/2×] Load"), sel_occ && load_gate.allowed, 0x62E2F5FFu});
        acts.push_back({sel_locked ? xc2::ui::tr("[L] 解锁槽位", "[L] Unlock") : xc2::ui::tr("[L] 锁定保护", "[L] Lock"), sel_occ, 0xF5B942FFu});
        acts.push_back({xc2::ui::tr("[Del/Y] 删除槽位", "[Del/Y] Delete"), sel_occ && !sel_locked, 0xF87171FFu});
        acts.push_back({auto_cfg.enabled ? xc2::ui::tr("[N/X] 关闭自动存", "[N/X] Auto off") : xc2::ui::tr("[N/X] 开启自动存", "[N/X] Auto on"), true, 0x38BDF8FFu});
    } else {
        acts.push_back({xc2::ui::tr("[A/双击] 直接载入", "[A/2×] Load"), sel_occ && load_gate.allowed, 0x62E2F5FFu});
        acts.push_back({xc2::ui::tr("[N/X] 立即备份", "[N/X] Back up now"), !save_busy, 0x34D399FFu});
        acts.push_back({xc2::ui::tr("[Del/Y] 删除备份", "[Del/Y] Delete"), sel_occ, 0xF87171FFu});
        acts.push_back({xc2::ui::tr("[L] 刷新列表", "[L] Refresh"), true, 0x5CE1E6FFu});
    }

    for (size_t i = 0; i < acts.size() && i < 4; ++i) {
        const auto& a = acts[i];
        const bool hov = (static_cast<int>(i) == hov_act);
        nxrt::gfx::SdfDrawParams bp{};
        bp.x = L.action_btn[i].x;
        bp.y = L.action_btn[i].y;
        bp.w = L.action_btn[i].w;
        bp.h = L.action_btn[i].h;
        bp.bevel_px = 7.f * sc;
        bp.border_px = (a.enabled && hov) ? 1.8f * sc : 1.1f * sc;
        bp.alpha = alpha;
        bp.fill_rgba0 = a.enabled ? (hov ? 0x163852EEu : 0x0D2236DDu) : 0x08101A99u;
        bp.fill_rgba1 = a.enabled ? 0x081726DDu : 0x060B1299u;
        bp.border_rgba = a.enabled ? a.border_rgba : 0x2A3B4D66u;
        ctx.emit_sdf(bp);

        float tw = 0.f, th = 0.f;
        const float fsz = 16.f * sc;
        ctx.measure_text(fsz, a.label, &tw, &th);
        ctx.text(bp.x + (bp.w - tw) * 0.5f, bp.y + (bp.h - th) * 0.5f,
                 fsz, a.enabled ? 0xEFF8FFFFu : 0x5A6F8588u, a.label);
    }

    // 5. Confirmation Modal Dialog (strictly layered over background cards & text via painter's-order replay).
    if (confirm != ConfirmKind::None) {
        nxrt::gfx::SdfDrawParams scrim{};
        scrim.x = body_rect.x;
        scrim.y = body_rect.y;
        scrim.w = body_rect.w;
        scrim.h = body_rect.h;
        scrim.radius_px = 10.f * sc;
        scrim.border_px = 0.f;
        scrim.mode = nxrt::gfx::SdfMode::RoundBox;
        scrim.alpha = alpha;
        scrim.fill_rgba0 = 0x030812D2u;
        scrim.fill_rgba1 = 0x02050CDCu;
        ctx.emit_sdf(scrim);

        const bool is_return_modal = (confirm == ConfirmKind::ReturnToTitle);
        const bool is_danger = (confirm == ConfirmKind::DeleteSlot || confirm == ConfirmKind::DeleteBackup);
        const uint32_t modal_accent = is_danger ? 0xF87171FFu : (is_return_modal ? 0xF5B942FFu : 0x62E2F5FFu);
        const uint32_t modal_glow = is_danger ? 0xF8717155u : (is_return_modal ? 0xF5B94255u : 0x38BDF855u);
        const nxrt::gfx::RectF& dbox = is_return_modal ? L.dialog3_box : L.dialog_box;

        nxrt::gfx::SdfDrawParams dlg{};
        dlg.x = dbox.x;
        dlg.y = dbox.y;
        dlg.w = dbox.w;
        dlg.h = dbox.h;
        dlg.bevel_px = 14.f * sc;
        dlg.border_px = 2.0f * sc;
        dlg.glow_softness_px = 14.f * sc;
        dlg.focus_t = 0.40f;
        dlg.alpha = alpha;
        dlg.fill_rgba0 = 0x0D2238F7u;
        dlg.fill_rgba1 = 0x06111FF9u;
        dlg.border_rgba = modal_accent;
        dlg.glow_rgba = modal_glow;
        ctx.emit_sdf(dlg);

        // Subtle ConduitRT top accent bar inside modal dialog.
        nxrt::gfx::SdfDrawParams accent_bar{};
        accent_bar.x = dlg.x + 22.f * sc;
        accent_bar.y = dlg.y + 49.f * sc;
        accent_bar.w = dlg.w - 44.f * sc;
        accent_bar.h = 1.4f * sc;
        accent_bar.radius_px = 0.7f * sc;
        accent_bar.border_px = 0.f;
        accent_bar.alpha = alpha * 0.65f;
        accent_bar.fill_rgba0 = modal_accent;
        accent_bar.fill_rgba1 = (modal_accent & 0xFFFFFF00u) | 0x22u;
        accent_bar.mode = nxrt::gfx::SdfMode::RoundBox;
        ctx.emit_sdf(accent_bar);

        auto draw_dbtn = [&](const nxrt::gfx::RectF& r, const char* txt, uint32_t border, bool active_hi, bool enabled) {
            nxrt::gfx::SdfDrawParams b{};
            b.x = r.x; b.y = r.y; b.w = r.w; b.h = r.h;
            b.bevel_px = 7.f * sc;
            b.border_px = (enabled && active_hi) ? 2.0f * sc : 1.4f * sc;
            b.glow_softness_px = (enabled && active_hi) ? 6.f * sc : 0.f;
            b.focus_t = (enabled && active_hi) ? 0.35f : 0.f;
            b.alpha = alpha;
            b.fill_rgba0 = enabled ? (active_hi ? 0x1A4264F5u : 0x112C45F0u) : 0x0A141FD0u;
            b.fill_rgba1 = enabled ? (active_hi ? 0x0E2840F5u : 0x081828F0u) : 0x060C14D0u;
            b.border_rgba = enabled ? border : 0x2E415588u;
            b.glow_rgba = (enabled && active_hi) ? ((border & 0xFFFFFF00u) | 0x55u) : 0u;
            ctx.emit_sdf(b);
            float tw = 0.f, th = 0.f;
            ctx.measure_text(15.5f * sc, txt, &tw, &th);
            ctx.text_outlined(r.x + (r.w - tw) * 0.5f, r.y + (r.h - th) * 0.5f,
                              15.5f * sc, enabled ? 0xF8FAFCFFu : 0x62788E99u, 0x020610CCu, txt);
        };

        if (is_return_modal) {
            ctx.text_outlined(dlg.x + 22.f * sc, dlg.y + 18.f * sc, 21.f * sc, 0xFFE8A3FFu, 0x020610DDu, xc2::ui::tr("确认返回标题画面？", "Return to title?"));
            ctx.text(dlg.x + 22.f * sc, dlg.y + 66.f * sc, 15.5f * sc, 0xDCEAF5F5u,
                     xc2::ui::tr("可先将当前进度写入自动存档槽再返回；直接返回将丢失未保存进度。", "Leaving without saving will discard unsaved progress."));
            ctx.text(dlg.x + 22.f * sc, dlg.y + 94.f * sc, 13.5f * sc, 0x8BA8BCFFu,
                     xc2::ui::tr("[←/→] 切换选项   [A / Enter] 确认   [B / Esc] 取消", "[←/→] Select   [A / Enter] Confirm   [B / Esc] Cancel"));
            draw_dbtn(L.dialog3_btn[0], xc2::ui::tr("保存至自动槽并返回", "Save and exit"), 0x34D399FFu,
                      (hov_dlg_btn == 0 || dlg_focus == 0), can_autosave_for_ret);
            draw_dbtn(L.dialog3_btn[1], xc2::ui::tr("直接返回标题", "Exit unsaved"), 0xF5B942FFu,
                      (hov_dlg_btn == 1 || dlg_focus == 1), ret_gate.allowed);
            draw_dbtn(L.dialog3_btn[2], xc2::ui::tr("[B/Esc] 取消", "Cancel"),
                      (hov_dlg_btn == 2 || dlg_focus == 2) ? 0x94A3B8FFu : 0x64748BDDu,
                      (hov_dlg_btn == 2 || dlg_focus == 2), true);
        } else {
            const char* heading = (confirm == ConfirmKind::OverwriteManual) ? xc2::ui::tr("确认覆盖存档？", "Overwrite save?")
                                : (confirm == ConfirmKind::LoadSlot)        ? xc2::ui::tr("确认载入此存档？", "Load this save?")
                                : (confirm == ConfirmKind::DeleteBackup)    ? xc2::ui::tr("确认删除此历史备份？", "Delete backup?")
                                                                            : xc2::ui::tr("确认删除此槽位？", "Delete slot?");
            const std::string detail = (confirm == ConfirmKind::OverwriteManual)
                ? (xc2::ui::tr("将触发游戏原生保存并覆盖：「", "Save and overwrite “") + confirm_label + xc2::ui::tr("」", "”"))
                : (confirm == ConfirmKind::LoadSlot)
                ? (xc2::ui::tr("将自动备份当前进度，然后无缝载入：「", "Back up progress and load “") + confirm_label + xc2::ui::tr("」", "”"))
                : (confirm == ConfirmKind::DeleteBackup)
                ? (xc2::ui::tr("将永久删除该历史备份文件夹：「", "Permanently delete backup “") + confirm_label + xc2::ui::tr("」", "”"))
                : (xc2::ui::tr("将永久删除槽位快照及缩略图：「", "Delete save and thumbnail for “") + confirm_label + xc2::ui::tr("」", "”"));

            ctx.text_outlined(dlg.x + 22.f * sc, dlg.y + 18.f * sc, 21.f * sc, 0xF2FBFFFFu, 0x020610DDu, heading);
            ctx.text(dlg.x + 22.f * sc, dlg.y + 66.f * sc, 16.f * sc, 0xDCEAF5F5u, detail.c_str());

            draw_dbtn(L.dialog_confirm_btn, xc2::ui::tr("[A / Enter] 确认", "[A] Confirm"),
                      is_danger ? 0xF87171FFu : 0x34D399FFu, hov_dlg_btn == 0, true);
            draw_dbtn(L.dialog_cancel_btn, xc2::ui::tr("[B / Esc] 取消", "[B] Cancel"),
                      hov_dlg_btn == 1 ? 0x94A3B8FFu : 0x64748BDDu, hov_dlg_btn == 1, true);
        }
    }
}

}  // namespace

void init(SaveInitDeps deps) {
    auto& s = mod();
    std::lock_guard<std::mutex> lk(s.mu);
    s.deps = std::move(deps);
    if (s.deps.main_base) {
        bridge().main_base.store(s.deps.main_base, std::memory_order_relaxed);
    }
    if (s.registered) return;
    s.registered = true;

    xc2::ui::HubModuleDesc desc{};
    desc.id = "save_slots";
    desc.title = "存档管理";
    desc.subtitle = "原生多槽位存盘 · 脱战/切图自动保存 · 双击无缝载入";
    desc.footer_hint = "[↑↓] 选槽  [←→] 切分页  [A/Enter/双击] 载入  [N/X] 新建/备份/开关  [L] 锁定/刷新  [Del/Y] 删除";
    desc.title_en = "Save manager";
    desc.subtitle_en = "Save slots · Autosaves · Backups";
    desc.footer_en = "[↑↓] Slot  [←→] Tab  [A/Enter] Load  [N/X] Save / Back up / Toggle  [L] Lock / Refresh  [Del/Y] Delete";
    desc.order = 10;
    desc.on_open = on_open_module;
    desc.on_close = on_close_module;
    desc.on_input = on_input_module;
    desc.on_tick = on_tick_module;
    desc.on_draw = on_draw_module;
    xc2::ui::register_hub_module(std::move(desc));
    ui::HubModuleDesc alvis_tab{};
    alvis_tab.id = "alvis";
    alvis_tab.title = "Alvis";
    alvis_tab.title_en = "Alvis";
    alvis_tab.subtitle = "游戏状态与开发工具";
    alvis_tab.subtitle_en = "Game state and developer tools";
    alvis_tab.footer_hint = "[←→] 选位   [↑↓] 加减   [A/Enter] 预览与确认   [N/X] 撤销   [B/Esc] 取消";
    alvis_tab.footer_en = "[Left/Right] Digit   [Up/Down] Adjust   [A/Enter] Preview / Confirm   [N/X] Undo   [B/Esc] Cancel";
    alvis_tab.order = 90;
    alvis_tab.on_open = [] {
        auto& state = mod();
        std::lock_guard lock(state.mu);
        refresh_paths_locked(state);
        refresh_env_locked(state);
        logos::panel.open(logic::inspect_save_tree(state.save_root));
    };
    alvis_tab.on_close = [] { logos::panel.close(); };
    auto backup = [] {
        auto& state = mod();
        std::lock_guard lock(state.mu);
        if (!logic::inspect_save_tree(state.save_root).base_header_valid) return false;
        return create_alvis_backup_locked(state);
    };
    alvis_tab.on_input = [backup](const ui::HubInputEvent& e, const nxrt::gfx::RectF& r, float) {
        return logos::panel.input(e, r, backup);
    };
    alvis_tab.on_draw = [](const nxrt::gfx::CanvasBuildCtx& c, const nxrt::gfx::RectF& r, float a) {
        logos::panel.draw(c, r, a);
    };
    ui::register_hub_module(std::move(alvis_tab));
    inventory::init(
        backup,
        [] {
            auto& state = mod();
            std::lock_guard lock(state.mu);
            refresh_paths_locked(state);
            auto path = state.save_root;
            path += "_codex";
            return path / "alvis_favorites.txt";
        },
        [] { return logos::panel.inventory_edits.load(); });
    NXLOG_I(kTag, "modern multi-slot save manager registered (32 manual + 5 autosave)");
}

uint32_t guide_field_map() {
    const auto field = codex_field();
    return field.torna() ? 0 : field.map();
}

uint64_t travel_session() {
    auto &g = bridge();
    if (g.in_title_screen.load() || g.hotload_phase.load() != int(HotLoadPhase::Idle)) return 0;
    return g.session.load();
}

bool request_travel_target(const TravelRequest& req) {
    if (!req.visit || codex_field().token != req.visit) return false;
    auto& g = bridge();
    std::lock_guard<std::mutex> lk(g.travel_mu);
    g.pending_travel = req;
    g.pending_travel_ready = true;
    return true;
}

void request_travel_menu(uint64_t visit) {
    TravelRequest req{};
    req.visit = visit;
    request_travel_target(req);
}

uint64_t travel_completed_serial() {
    return bridge().travel_completed.load();
}

uint64_t travel_cancelled_serial() {
    return bridge().travel_cancelled.load(std::memory_order_acquire);
}

bool travel_position(uint64_t visit, float &x, float &y, float &z) {
    auto &g = bridge();
    const auto frame = g.field.load();
    game::Position p{};
    if (!visit || frame.map_id != CodexField{visit}.map() || !frame.map_id ||
        frame.block != game::FieldBlock::None || frame.in_battle || frame.in_event ||
        !game::control_position(g.main_base.load(), p) || !game::valid_position(p) ||
        codex_field().token != visit) return false;
    x = p.x; y = p.y; z = p.z;
    return true;
}

CodexField codex_field() {
    auto& g = bridge();
    // Browsing a host-side book neither saves nor changes the party. Paused
    // gameplay and a locked party manager are valid while Quick Hub is open.
    if (g.in_title_screen.load() || g.hotload_phase.load() != static_cast<int>(HotLoadPhase::Idle)) return {};
    return {g.codex_visit.load()};
}

xc2::codex::LiveProgressSnapshot codex_progress_snapshot() {
    auto& g = bridge();
    if (g.hotload_phase.load() != static_cast<int>(HotLoadPhase::Idle)) return {};
    if (!g.in_title_screen.load(std::memory_order_acquire)) {
        std::lock_guard lock(g.codex_prog_mu);
        if (!g.field.load().map_id || !(g.codex_visit.load() & 0xffffffffull)) return {};
        return g.codex_prog;
    }
    // Only the title screen can use disk progress. Never substitute a
    // different playthrough while changing maps or loading another save.
    const auto now_tp = std::chrono::steady_clock::now();
    bool need_probe = false;
    {
        std::lock_guard<std::mutex> clk(g.codex_prog_mu);
        if (!g.codex_disk_probed || now_tp - g.last_codex_disk_probe >= std::chrono::seconds(2)) {
            need_probe = true;
            g.last_codex_disk_probe = now_tp;
        } else {
            return g.codex_disk_prog;
        }
    }
    xc2::codex::LiveProgressSnapshot disk{};
    if (need_probe) {
        probe_disk_codex_progress(disk);
        std::lock_guard<std::mutex> clk(g.codex_prog_mu);
        g.codex_disk_probed = true;
        if (g.codex_disk_prog != disk) {
            g.codex_disk_prog = disk;
            g.codex_prog_rev.fetch_add(1, std::memory_order_release);
        }
        return g.codex_disk_prog;
    }
    return disk;
}

uint64_t codex_progress_rev() {
    return bridge().codex_prog_rev.load(std::memory_order_acquire);
}

void arm_301(uint64_t main_base, const std::string& main_file) {
    if (!main_base || !xc2::ui::quick_hub_enabled()) return;
    auto& g = bridge();
    if (g.armed.exchange(true, std::memory_order_acq_rel)) return;
    g.main_base.store(main_base, std::memory_order_release);

    logos::panel.supported = logos::supported_main(main_file);
    const uint64_t addr_applet = main_base + kRvaGameAppletUpdate;
    g.orig_applet_update = nxrt::fn_lookup(addr_applet);
    nxrt::fn_register(addr_applet, wrap_game_applet_update);

    const uint64_t addr_title = main_base + kRvaTitleMainScreenUpdate;
    g.orig_title_update = nxrt::fn_lookup(addr_title);
    nxrt::fn_register(addr_title, wrap_title_main_screen_update);

    const uint64_t addr_wm_create = main_base + kRvaWorldMapCreate;
    g.orig_world_map_create = nxrt::fn_lookup(addr_wm_create);
    if (g.orig_world_map_create) nxrt::fn_register(addr_wm_create, wrap_world_map_create);

    const uint64_t addr_wm_destroy = main_base + kRvaWorldMapDestroy;
    g.orig_world_map_destroy = nxrt::fn_lookup(addr_wm_destroy);
    if (g.orig_world_map_destroy) nxrt::fn_register(addr_wm_destroy, wrap_world_map_destroy);

    const uint64_t addr_wm_del_destroy = main_base + kRvaWorldMapDeletingDestroy;
    g.orig_world_map_deleting_destroy = nxrt::fn_lookup(addr_wm_del_destroy);
    if (g.orig_world_map_deleting_destroy) nxrt::fn_register(addr_wm_del_destroy, wrap_world_map_deleting_destroy);

    const uint64_t addr_wm_zone = main_base + kRvaWorldMapZoneEvent;
    g.orig_world_map_zone_event = nxrt::fn_lookup(addr_wm_zone);
    if (g.orig_world_map_zone_event) nxrt::fn_register(addr_wm_zone, wrap_world_map_zone_event);

    const uint64_t addr_wm_point = main_base + kRvaWorldMapPointEvent;
    g.orig_world_map_point_event = nxrt::fn_lookup(addr_wm_point);
    if (g.orig_world_map_point_event) nxrt::fn_register(addr_wm_point, wrap_world_map_point_event);

    NXLOG_I(kTag, "armed 3.0.1 save/hot-load/skip-travel hooks (zero relift)");
}

void shutdown() {
    auto& s = mod();
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        to_join = std::move(s.io_thread);
        s.io_in_flight = false;
        destroy_all_thumbs_locked(s);
    }
    if (to_join.joinable()) to_join.join();
}

}  // namespace xc2::saves
