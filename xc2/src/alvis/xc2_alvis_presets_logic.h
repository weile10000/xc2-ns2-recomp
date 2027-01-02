// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable Alvis Presets Center logic (F2-Save-style 17 fixed slots):
//   - Slot 00: Pinned Auto-Backup Before Switch ("换队前自动快照", captured automatically before loading 01..16)
//   - Slots 01..16: 16 manual preset slots with custom name, quick scenario tags, lock toggle,
//     and save-progress fingerprint (save-root isolated + chapter/NG+/timestamp sidecar).
//   - Double-click / [A] on empty slot -> Save dialog; on occupied slot -> Load confirmation modal
//     with live diff, missing/skipped list (maximize-load best effort), scope checkboxes,
//     and opt-in consumables (OFF by default, mandatory 2nd SpendConfirm + safe 2-stage execution).
//   - Truthful non-rollback interrupt report & 20s timeout / epoch drift guard preserved.
// Zero Vulkan or Guest dependencies.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/loadout.h"
#include "ui/xc2_party_restore_scope.h"
#include "alvis/xc2_alvis_shell_logic.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace xc2::alvis::presets_ui {

using Rect2D = shell::Rect2D;

// Presets Center is now a single unified F2-style Party Snapshots library (Legacy Gear-Only tab merged).
enum class PresetsSubTab : int {
    PartyPresets = 0,
    TeamLoadouts = 1,  // Kept for backward compatibility in unit tests only.
};

constexpr int kPresetsSubTabCount = 1;

inline const char* presets_subtab_label(PresetsSubTab tab, bool english) {
    return tab == PresetsSubTab::TeamLoadouts
               ? (english ? "Gear Only (Legacy)" : "纯装备快照")
               : (english ? "Party Snapshots" : "队伍预设槽位");
}

inline Rect2D compute_presets_subtab_pill(const Rect2D& workspace, int idx, float sc, bool compact) {
    const float s = sc > 0.01f ? sc : 1.0f;
    const float h = (compact ? 32.f : 36.f) * s;
    const float w = (compact ? 186.f : 220.f) * s;
    const float gap = 10.f * s;
    return {workspace.x + static_cast<float>(idx) * (w + gap), workspace.y, w, h};
}

// Unified workspace uses full height (no subtab bar wasted at top).
inline Rect2D presets_subtab_body(const Rect2D& workspace, float /*sc*/, bool /*compact*/) {
    return workspace;
}

// ---------------------------------------------------------------------------
// Fixed Slot Constants & Scenario Quick Tags
// ---------------------------------------------------------------------------

constexpr int kAutoBackupSlot = 0;
constexpr int kManualSlotCount = 16;
constexpr int kTotalSlotCount = 1 + kManualSlotCount;  // 00 (Auto) + 01..16 (Manual)
constexpr int kPresetTagCount = 8;

struct PresetTagInfo {
    uint8_t id;
    const char* zh;
    const char* en;
    uint32_t color;
};

inline constexpr std::array<PresetTagInfo, kPresetTagCount> kPresetTags = {{
    {0, "推图主力", "Main Party", 0x5CE8FFFFu},
    {1, "破球队",   "Orb Break",  0xFFD966FFu},
    {2, "刷素材",   "Farming",    0x5CE6A0FFu},
    {3, "刷金币",   "Gold Farm",  0xF5B841FFu},
    {4, "刷信赖",   "Trust Farm", 0xFF8FB8FFu},
    {5, "场景技能", "Field Skill", 0x7EC8FFFFu},
    {6, "挑战速杀", "Speedrun",   0xFF7B6BFFu},
    {7, "自定义",   "Custom",     0xB8D0E4FFu},
}};

inline const PresetTagInfo& preset_tag_info(uint8_t tag_id) {
    return kPresetTags[static_cast<size_t>(tag_id < kPresetTagCount ? tag_id : 7)];
}

struct SlotMeta {
    int slot = 1;           // 0 = Auto Backup, 1..16 = Manual
    bool locked = false;
    uint8_t tag_id = 7;     // 0..7
    uint8_t chapter = 0;
    bool ng_plus = false;
    std::string saved_at;   // "MM-DD HH:MM"
};

struct SlotEntry {
    bool occupied = false;
    SlotMeta meta{};
    party_presets::Preset preset{};
};

inline std::string current_timestamp_short() {
    std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof buf, "%02d-%02d %02d:%02d",
                  tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min);
    return buf;
}

// ---------------------------------------------------------------------------
// Layout Geometry (Left 50% 17-Slot Library, Right 50% Live-Diff Inspector + Modals)
// ---------------------------------------------------------------------------

struct PresetsLayout {
    Rect2D left_card{};
    Rect2D right_card{};
    shell::ListMetrics list{};
    // Right card header detail toggle pill + spacious visual/detail viewport
    Rect2D detail_toggle_btn{};
    Rect2D visual_detail_area{};
    shell::ListMetrics detail_list{};
    // Right card sleek bottom action bar (up to 5 pills: Load | Overwrite | Rename/Tag | Lock | Clear)
    std::array<Rect2D, 5> action_btns{};

    // Centered Modal Dialog Geometry (SaveDialog / Review / SpendConfirm / ConfirmDelete / Running / Report)
    Rect2D modal_box{};
    Rect2D modal_name_box{};
    std::array<Rect2D, kPresetTagCount> modal_tag_pills{};
    shell::ListMetrics modal_list{};
    std::array<Rect2D, 4> modal_scope_checks{};
    std::array<Rect2D, 2> modal_consumable_checks{};
    Rect2D modal_confirm_btn{};
    Rect2D modal_cancel_btn{};

    // Legacy rect aliases kept for LoadoutPresetsController compatibility if referenced
    Rect2D save_new_btn{};
    Rect2D overwrite_btn{};
    Rect2D dup_or_undo_btn{};
    Rect2D del_btn{};
    std::array<Rect2D, 4> scope_pills{};
    Rect2D primary_btn{};
    Rect2D pouch_btn{};
    Rect2D chip_btn{};
    Rect2D cancel_btn{};
};

inline PresetsLayout compute_presets_layout(const Rect2D& body, float sc, bool compact) {
    PresetsLayout L{};
    const float s = sc > 0.01f ? sc : 1.0f;
    const float gap = (compact ? 14.f : 18.f) * s;
    const auto split = shell::split_two_col(body, 0.50f, gap);
    L.left_card = split.left;
    L.right_card = split.right;

    const float pad = (compact ? 14.f : 18.f) * s;
    const float inner_lw = (std::max)(160.f * s, L.left_card.w - pad * 2.f);
    const float inner_rw = (std::max)(160.f * s, L.right_card.w - pad * 2.f);

    // Left 17-slot F2-Save-style visual list (full height below header!)
    const float list_y = L.left_card.y + (compact ? 46.f : 52.f) * s;
    const float list_h = (std::max)(120.f * s, L.left_card.y + L.left_card.h - list_y - pad);
    L.list = shell::compute_list_metrics({L.left_card.x + pad, list_y, inner_lw - 8.f * s, list_h},
                                         (compact ? 84.f : 96.f) * s, (compact ? 6.f : 8.f) * s);

    // Right card header detail toggle pill (Squad Visual vs Itemized Breakdown)
    const float dt_w = (compact ? 116.f : 132.f) * s;
    const float dt_h = (compact ? 26.f : 30.f) * s;
    L.detail_toggle_btn = {L.right_card.x + L.right_card.w - pad - dt_w,
                           L.right_card.y + (compact ? 12.f : 14.f) * s, dt_w, dt_h};

    // Right card sleek bottom single-row action bar (5 buttons)
    const float act_h = (compact ? 34.f : 38.f) * s;
    const float act_y = L.right_card.y + L.right_card.h - pad - act_h;
    const float act_gap = 6.f * s;
    // Primary Load button gets 28% width, 4 secondary buttons share remaining 72%
    const float load_w = (inner_rw - 4.f * act_gap) * 0.30f;
    const float sub_w = (inner_rw - 4.f * act_gap - load_w) * 0.25f;
    float ax = L.right_card.x + pad;
    L.action_btns[0] = {ax, act_y, load_w, act_h};
    ax += load_w + act_gap;
    for (int i = 1; i < 5; ++i) {
        L.action_btns[static_cast<size_t>(i)] = {ax, act_y, sub_w, act_h};
        ax += sub_w + act_gap;
    }

    // Spacious Right Inspector viewport (between header status and single bottom action row!)
    const float det_y = L.right_card.y + (compact ? 64.f : 72.f) * s;
    const float det_h = (std::max)(120.f * s, act_y - det_y - (compact ? 12.f : 16.f) * s);
    L.visual_detail_area = {L.right_card.x + pad, det_y, inner_rw, det_h};
    L.detail_list = shell::compute_list_metrics(L.visual_detail_area, (compact ? 25.f : 28.f) * s, 4.f * s);

    // Centered Modal Card Geometry
    const float mw = (std::min)(body.w - 40.f * s, (compact ? 680.f : 780.f) * s);
    const float mh = (std::min)(body.h - 24.f * s, (compact ? 500.f : 560.f) * s);
    L.modal_box = {body.x + (body.w - mw) * 0.5f, body.y + (body.h - mh) * 0.5f, mw, mh};
    const float mpad = (compact ? 18.f : 24.f) * s;
    const float minner = mw - mpad * 2.f;

    // SaveDialog controls inside modal_box
    L.modal_name_box = {L.modal_box.x + mpad, L.modal_box.y + (compact ? 92.f : 104.f) * s, minner,
                        (compact ? 38.f : 42.f) * s};
    const float tag_y = L.modal_name_box.y + L.modal_name_box.h + (compact ? 34.f : 40.f) * s;
    const float tag_h = (compact ? 34.f : 38.f) * s;
    const float tag_gap = 8.f * s;
    const float tag_w = (minner - 3.f * tag_gap) * 0.25f;
    for (int i = 0; i < kPresetTagCount; ++i) {
        const int col = i % 4;
        const int row = i / 4;
        L.modal_tag_pills[static_cast<size_t>(i)] = {
            L.modal_box.x + mpad + static_cast<float>(col) * (tag_w + tag_gap),
            tag_y + static_cast<float>(row) * (tag_h + tag_gap),
            tag_w,
            tag_h,
        };
    }

    // Modal Bottom Confirm / Cancel Buttons
    const float mbtn_h = (compact ? 38.f : 42.f) * s;
    const float mbtn_y = L.modal_box.y + L.modal_box.h - mpad - mbtn_h;
    const float mbtn_gap = 14.f * s;
    const float mbtn_w = (minner - mbtn_gap) * 0.5f;
    L.modal_confirm_btn = {L.modal_box.x + mpad, mbtn_y, mbtn_w, mbtn_h};
    L.modal_cancel_btn  = {L.modal_box.x + mpad + mbtn_w + mbtn_gap, mbtn_y, mbtn_w, mbtn_h};

    // Review Modal Checkboxes (2 Consumables above buttons + 4 Scopes above consumables)
    const float chk_h = (compact ? 30.f : 34.f) * s;
    const float chk_gap = 8.f * s;
    const float chk_w = (minner - chk_gap) * 0.5f;
    const float cons_y = mbtn_y - chk_h - (compact ? 14.f : 16.f) * s;
    for (int i = 0; i < 2; ++i) {
        L.modal_consumable_checks[static_cast<size_t>(i)] = {
            L.modal_box.x + mpad + static_cast<float>(i) * (chk_w + chk_gap),
            cons_y,
            chk_w,
            chk_h,
        };
    }
    const float scope_y = cons_y - 2.f * chk_h - chk_gap - (compact ? 26.f : 30.f) * s;
    for (int i = 0; i < 4; ++i) {
        const int col = i % 2;
        const int row = i / 2;
        L.modal_scope_checks[static_cast<size_t>(i)] = {
            L.modal_box.x + mpad + static_cast<float>(col) * (chk_w + chk_gap),
            scope_y + static_cast<float>(row) * (chk_h + chk_gap),
            chk_w,
            chk_h,
        };
    }

    // Review / SpendConfirm / Report scrollable diff & skipped area inside modal
    const float ml_y = L.modal_box.y + (compact ? 72.f : 82.f) * s;
    const float ml_h = (std::max)(80.f * s, scope_y - ml_y - (compact ? 24.f : 28.f) * s);
    L.modal_list = shell::compute_list_metrics({L.modal_box.x + mpad, ml_y, minner, ml_h},
                                               (compact ? 24.f : 26.f) * s, 3.f * s);

    // Map legacy fields for compatibility
    L.primary_btn = L.modal_confirm_btn;
    L.cancel_btn = L.modal_cancel_btn;
    L.scope_pills = L.modal_scope_checks;
    return L;
}

// ---------------------------------------------------------------------------
// Dynamic Party Presets State Machine (17 Fixed Slots + Modals + Chained Consumables)
// ---------------------------------------------------------------------------

enum class PartyPresetPhase : uint8_t {
    Browse = 0,
    SaveDialog = 1,       // Save into empty slot / Overwrite occupied / Rename & Tag
    ConfirmOverwrite = 2, // Legacy alias kept for compatibility
    ConfirmDelete = 3,    // Clear selected slot
    Review = 4,           // Load confirmation modal (diff + missing + scopes + opt-in consumables)
    SpendConfirm = 5,     // Mandatory 2nd confirmation when consumables are checked & non-empty
    Running = 6,
    Report = 7,           // Non-rollback truthful report showing verified steps + skipped + live readback
};

enum class SaveDialogMode : uint8_t {
    SaveNew = 0,
    Overwrite = 1,
    Rename = 2,
};

enum class PartyPresetCommandKind : uint8_t {
    None = 0,
    Consumed = 1,
    SubmitRestore = 2,       // ordinary scoped restore (allow_consumption = false)
    SubmitConsumables = 3,   // consumable restore pass (allow_consumption = true)
    ApplyLookOnly = 4,       // appearance-only restore when plan.size() == 0
    CancelRunning = 5,       // cancel remaining restore queue (never rolls back completed steps)
};

struct PartyPresetCommand {
    PartyPresetCommandKind kind = PartyPresetCommandKind::None;
    bool allow_consumption = false;
};

struct PartyPresetLiveGate {
    bool in_game = false;
    bool is_torna = false;
    bool menu_open = false;
    uint64_t epoch = 0;
    bool relaxed = false;
    bool fitting_draft_dirty = false;
    bool mods_added = false;
};

struct LiveSlotPreview {
    bool computed = false;
    bool has_changes = false;
    size_t party_steps = 0;
    size_t art_steps = 0;
    size_t gear_steps = 0;
    size_t pouch_diff = 0;
    size_t pouch_missing = 0;
    size_t chip_diff = 0;
    size_t chip_missing = 0;
    bool cross_progress_warn = false;
    std::vector<party_presets::Skipped> skipped;
    std::unordered_set<uint16_t> changed_drivers;
    std::unordered_set<uint16_t> changed_blades;
    std::unordered_set<uint16_t> missing_owners;
    std::unordered_set<uint32_t> missing_items;
};

inline const char* issue_label(party_presets::Issue issue, bool english) {
    using I = party_presets::Issue;
    switch (issue) {
        case I::Data:     return english ? "Invalid preset data; capture a fresh copy" : "预设记录异常，请重新保存";
        case I::Gear:     return english ? "Gear slot unavailable" : "装备槽位不可用";
        case I::Missing:  return english ? "No spare item copy (sold or equipped)" : "缺少空闲副本（已售出或不足）";
        case I::Look:     return english ? "Look unavailable or Fitting draft pending" : "外观不可用或试衣草稿未保存";
        case I::Pouch:    return english ? "Pouch item missing, duplicate or locked" : "收纳包物品缺货、重复或未解锁";
        case I::Chip:     return english ? "Core Chip missing or incompatible" : "核心晶片缺货或不匹配";
        case I::Dispatch: return english ? "Blade on Merc Mission (recall separately)" : "异刃正在佣兵团派遣中";
        case I::Bond:     return english ? "Blade bonded to another Driver" : "异刃调谐归属不符";
        case I::Field:    return english ? "Wait for an editable field party" : "请在大地图等待队伍可编辑";
        case I::Members:  return english ? "Party member not in current roster" : "角色尚未入队或出战人数不符";
        case I::Identity: return english ? "Change Nia's identity separately first" : "尼娅形态不同，请先单独切换";
        case I::Form:     return english ? "Special form mismatch" : "特殊形态不符";
        case I::Leader:   return english ? "Leader or story restriction" : "队长或剧情限制";
        case I::Blade:    return english ? "Blade unavailable or not awakened" : "异刃未唤醒或状态不符";
        case I::Slots:    return english ? "Cannot safely restore Blade slots or lead" : "无法安全完成异刃槽位调整";
        case I::Arts:     return english ? "Unlearned Art or weapon set mismatch" : "武技未习得或武器组不符";
        default:          return "";
    }
}

namespace sidecar {

inline std::filesystem::path meta_path_for(const std::filesystem::path& library_path) {
    if (library_path.empty()) return {};
    const std::string fname = library_path.filename().string();
    const bool is_ira = (fname.find("_ira") != std::string::npos);
    return library_path.parent_path() / (is_ira ? "alvis_party_slots_ira.json" : "alvis_party_slots.json");
}

inline std::string serialize(const std::vector<SlotMeta>& metas) {
    std::string out = R"({"v":1,"slots":[)";
    for (size_t i = 0; i < metas.size(); ++i) {
        if (i) out += ',';
        const auto& m = metas[i];
        out += "{\"slot\":" + std::to_string(m.slot) +
               ",\"locked\":" + (m.locked ? "1" : "0") +
               ",\"tag\":" + std::to_string(m.tag_id) +
               ",\"ch\":" + std::to_string(m.chapter) +
               ",\"ng\":" + (m.ng_plus ? "1" : "0") +
               ",\"ts\":\"" + codex::json_escape(m.saved_at) + "\"}";
    }
    out += "]}\n";
    return out;
}

inline bool parse_int(codex::detail::JsonCursor& cur, int& out) {
    cur.skip_ws();
    const char* base = cur.s.data();
    const char* start = base + cur.pos;
    auto [end, ec] = std::from_chars(start, base + cur.s.size(), out);
    if (ec != std::errc{}) return false;
    cur.pos = static_cast<size_t>(end - base);
    return true;
}

inline bool parse(const std::string& text, std::vector<SlotMeta>& out) {
    out.clear();
    codex::detail::JsonCursor cur{text};
    if (!cur.consume('{')) return false;
    bool got_slots = false;
    while (!cur.consume('}')) {
        std::string key;
        if (!cur.parse_string(key) || !cur.consume(':')) return false;
        if (key == "v") {
            int v = 0;
            if (!parse_int(cur, v) || v != 1) return false;
        } else if (key == "slots") {
            if (!cur.consume('[')) return false;
            while (!cur.consume(']')) {
                if (!cur.consume('{')) return false;
                SlotMeta m{};
                while (!cur.consume('}')) {
                    std::string sk;
                    if (!cur.parse_string(sk) || !cur.consume(':')) return false;
                    if (sk == "slot") {
                        if (!parse_int(cur, m.slot)) return false;
                    } else if (sk == "locked") {
                        int v = 0;
                        if (!parse_int(cur, v)) return false;
                        m.locked = (v != 0);
                    } else if (sk == "tag") {
                        int v = 7;
                        if (!parse_int(cur, v)) return false;
                        m.tag_id = static_cast<uint8_t>(std::clamp(v, 0, kPresetTagCount - 1));
                    } else if (sk == "ch") {
                        int v = 0;
                        if (!parse_int(cur, v)) return false;
                        m.chapter = static_cast<uint8_t>(std::clamp(v, 0, 20));
                    } else if (sk == "ng") {
                        int v = 0;
                        if (!parse_int(cur, v)) return false;
                        m.ng_plus = (v != 0);
                    } else if (sk == "ts") {
                        if (!cur.parse_string(m.saved_at)) return false;
                    } else {
                        if (!cur.skip_value()) return false;
                    }
                    cur.consume(',');
                }
                out.push_back(std::move(m));
                cur.consume(',');
            }
            got_slots = true;
        } else {
            if (!cur.skip_value()) return false;
        }
        cur.consume(',');
    }
    return got_slots;
}

}  // namespace sidecar

inline void append_utf8_keys(std::string& dst, const std::string& keys, size_t max_bytes = 48) {
    for (size_t i = 0; i < keys.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(keys[i]);
        if (ch == '\b' || ch == 0x7Fu) {
            while (!dst.empty()) {
                const unsigned char back = static_cast<unsigned char>(dst.back());
                dst.pop_back();
                if ((back & 0xC0u) != 0x80u) break;
            }
        } else if (ch == '\r' || ch == '\n') {
            continue;
        } else if (ch >= 0x20u) {
            if (dst.size() < max_bytes) dst.push_back(static_cast<char>(ch));
        }
    }
}

class PartyPresetsController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    PartyPresetsController() {
        for (int i = 0; i < kTotalSlotCount; ++i) {
            slots_[static_cast<size_t>(i)].meta.slot = i;
        }
        scope_.party = true;
        scope_.gear = true;
        scope_.appearance = true;
        scope_.forms = false;
    }

    // Isolated per save-root library path (e.g. <save_root>_codex/alvis_party_presets.json).
    bool sync_library_path(const std::filesystem::path& path) {
        if (path == library_.path) return false;
        reset_transaction();
        library_.open(path);
        rebuild_slots_from_library();
        selected_slot_ = first_occupied_manual_or_one();
        scroll_top_ = 0;
        detail_scroll_ = 0;
        notice_zh_.clear();
        notice_en_.clear();
        notice_warn_ = false;
        return true;
    }

    // Allows unit tests or offscreen sample renders to inject an in-memory book directly.
    void set_sample_book(party_presets::Book book) {
        library_.book = std::move(book);
        library_.ready = true;
        clear_slots();
        for (size_t i = 0; i < library_.book.size() && i < static_cast<size_t>(kManualSlotCount); ++i) {
            auto& e = slots_[i + 1];
            e.occupied = true;
            e.meta = {static_cast<int>(i + 1), false, 0, 8, false, ""};
            e.preset = library_.book[i];
        }
        selected_slot_ = 1;
        scroll_top_ = 0;
    }

    bool library_ready() const { return library_.ready; }
    const std::filesystem::path& library_path() const { return library_.path; }
    const party_presets::Book& book() const { return library_.book; }

    // 17 fixed slots accessors
    const std::array<SlotEntry, kTotalSlotCount>& slots() const { return slots_; }
    const SlotEntry& slot_at(int slot_idx) const {
        return slots_[static_cast<size_t>(std::clamp(slot_idx, 0, kTotalSlotCount - 1))];
    }
    const SlotEntry& selected_entry() const { return slot_at(selected_slot_); }
    bool selected_occupied() const { return selected_entry().occupied; }
    int occupied_manual_count() const {
        int n = 0;
        for (int i = 1; i < kTotalSlotCount; ++i) {
            if (slots_[static_cast<size_t>(i)].occupied) ++n;
        }
        return n;
    }

    PartyPresetPhase phase() const { return phase_; }
    bool is_modal() const { return phase_ != PartyPresetPhase::Browse; }
    bool is_running() const { return phase_ == PartyPresetPhase::Running; }
    bool is_typing() const { return phase_ == PartyPresetPhase::SaveDialog && name_typing_; }
    void set_name_typing(bool v) { name_typing_ = v; }
    SaveDialogMode save_dialog_mode() const { return save_mode_; }
    const std::string& draft_name() const { return draft_name_; }
    uint8_t draft_tag() const { return draft_tag_; }
    int modal_cursor() const { return modal_cursor_; }
    void set_modal_cursor(int c) { modal_cursor_ = c; }

    int selected_slot() const { return selected_slot_; }
    int selected() const { return selected_slot_; }  // alias
    int scroll_top() const { return scroll_top_; }
    int detail_scroll() const { return detail_scroll_; }
    bool show_gear_detail() const { return show_gear_detail_; }
    void toggle_gear_detail() {
        show_gear_detail_ = !show_gear_detail_;
        detail_scroll_ = 0;
    }

    const party_presets::Scope& scope() const { return scope_; }
    bool want_pouch() const { return want_pouch_; }
    bool want_chip() const { return want_chip_; }
    const party_presets::Restore& plan() const { return plan_; }
    const party_presets::Restore& consumable_plan() const { return consumable_plan_; }
    bool has_appearance_plan() const { return has_appearance_plan_; }
    bool has_selected_consumables() const {
        return (want_pouch_ || want_chip_) && !consumable_plan_.uses.empty();
    }
    bool needs_chained_consumables() const { return trigger_chained_consumables_; }
    void clear_chained_trigger() { trigger_chained_consumables_ = false; }
    bool running_consumables_stage() const { return running_consumables_stage_; }
    size_t verified_steps() const { return stage1_verified_steps_ + verified_steps_; }
    size_t total_planned_steps() const {
        if (running_consumables_stage_) return stage1_total_steps_ + plan_.size();
        return plan_.size() + (has_appearance_plan_ ? 1u : 0u) +
               (chained_consumables_pending_ ? consumable_plan_.uses.size() : 0u);
    }
    formation::Result run_result() const { return run_result_; }
    bool cancelled() const { return cancelled_; }
    bool look_failed() const { return look_failed_; }
    bool consumables_mode() const { return consumables_mode_ || running_consumables_stage_; }
    const std::vector<std::string>& report_actual_lines_zh() const { return report_actual_zh_; }
    const std::vector<std::string>& report_actual_lines_en() const { return report_actual_en_; }
    const std::string& notice(bool en) const { return en ? notice_en_ : notice_zh_; }
    bool notice_warn() const { return notice_warn_; }

    double remaining_confirm_sec(double now_sec) const {
        if (phase_ != PartyPresetPhase::Review && phase_ != PartyPresetPhase::SpendConfirm) return 0.0;
        return (std::max)(0.0, expires_at_sec_ - now_sec);
    }

    void set_notice(std::string zh, std::string en, bool warn = false) {
        notice_zh_ = std::move(zh);
        notice_en_ = std::move(en);
        notice_warn_ = warn;
    }

    void select_slot(int slot_idx, int visible_rows) {
        selected_slot_ = std::clamp(slot_idx, 0, kTotalSlotCount - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_slot_, scroll_top_, (std::max)(1, visible_rows),
                                                      kTotalSlotCount);
        detail_scroll_ = 0;
    }
    void select_index(int idx, int visible_rows) { select_slot(idx, visible_rows); }

    void scroll_detail(int delta, int total_lines, int visible_lines) {
        const int max_top = (std::max)(0, total_lines - (std::max)(1, visible_lines));
        detail_scroll_ = std::clamp(detail_scroll_ + delta, 0, max_top);
    }

    void toggle_scope(int idx) {
        switch (idx) {
            case 0:
                scope_.party = !scope_.party;
                if (!scope_.party) scope_.forms = false;
                break;
            case 1:
                scope_.gear = !scope_.gear;
                break;
            case 2:
                scope_.appearance = !scope_.appearance;
                break;
            case 3:
                scope_.forms = !scope_.forms;
                if (scope_.forms) scope_.party = true;
                break;
            default:
                break;
        }
    }

    void toggle_consumable(int idx) {
        if (idx == 0) want_pouch_ = !want_pouch_;
        else if (idx == 1) want_chip_ = !want_chip_;
    }

    // -----------------------------------------------------------------------
    // Save / Overwrite / Rename / Lock / Delete Dialogs & Operations
    // -----------------------------------------------------------------------

    bool open_save_dialog(SaveDialogMode mode, bool english) {
        if (selected_slot_ == kAutoBackupSlot) {
            set_notice("00 号位为换队前自动快照，读取预设时自动更新",
                       "Slot 00 is auto-captured before loading any preset.", true);
            return false;
        }
        const auto& e = selected_entry();
        if (mode == SaveDialogMode::Overwrite && e.occupied && e.meta.locked) {
            set_notice("该槽位已锁定，请先解锁再覆盖", "Slot is locked. Unlock before overwriting.", true);
            return false;
        }
        if ((mode == SaveDialogMode::Overwrite || mode == SaveDialogMode::Rename) && !e.occupied) {
            mode = SaveDialogMode::SaveNew;
        }
        save_mode_ = mode;
        if (e.occupied) {
            draft_tag_ = e.meta.tag_id < kPresetTagCount ? e.meta.tag_id : 7;
            draft_name_ = e.preset.name;
        } else {
            draft_tag_ = 0;
            draft_name_ = english ? kPresetTags[0].en : kPresetTags[0].zh;
        }
        draft_name_custom_ = (mode == SaveDialogMode::Rename || mode == SaveDialogMode::Overwrite);
        name_typing_ = false;
        modal_cursor_ = 0;  // 0..7 tags, 8=confirm, 9=cancel
        phase_ = PartyPresetPhase::SaveDialog;
        return true;
    }

    void select_draft_tag(uint8_t tag_id, bool english) {
        if (tag_id >= kPresetTagCount) return;
        draft_tag_ = tag_id;
        if (tag_id < 7) {
            // Auto-fill clean scenario name when user clicks a preset scenario tag
            draft_name_ = english ? kPresetTags[tag_id].en : kPresetTags[tag_id].zh;
            draft_name_custom_ = false;
        } else {
            // "Custom" activates typing focus directly
            name_typing_ = true;
            draft_name_custom_ = true;
        }
    }

    void apply_name_keys(const std::string& keys) {
        if (keys.empty()) return;
        append_utf8_keys(draft_name_, keys, 42);
        draft_name_custom_ = true;
    }

    void clear_draft_name() {
        draft_name_.clear();
        draft_name_custom_ = true;
    }

    bool confirm_save_dialog(const codex::LiveProgressSnapshot& live, const codex::TeamLook& active_look,
                             bool english) {
        if (selected_slot_ == kAutoBackupSlot) return false;
        if (!library_.ready) {
            set_notice("预设库不可用或已被外部修改，请检查后重进",
                       "Preset library unavailable or modified externally.", true);
            return false;
        }
        std::string final_name = draft_name_;
        // Trim whitespace
        while (!final_name.empty() && final_name.front() == ' ') final_name.erase(final_name.begin());
        while (!final_name.empty() && final_name.back() == ' ') final_name.pop_back();
        if (final_name.empty()) {
            if (draft_tag_ < 7) {
                final_name = english ? kPresetTags[draft_tag_].en : kPresetTags[draft_tag_].zh;
            } else {
                char buf[32]{};
                std::snprintf(buf, sizeof buf, english ? "Party %02d" : "队伍预设 %02d", selected_slot_);
                final_name = buf;
            }
        }

        auto next_slots = slots_;
        auto& target = next_slots[static_cast<size_t>(selected_slot_)];
        if (save_mode_ == SaveDialogMode::Rename) {
            if (!target.occupied) return false;
            target.preset.name = final_name;
            target.meta.tag_id = draft_tag_;
        } else {
            if (target.occupied && target.meta.locked) {
                set_notice("该槽位已锁定，请先解锁再覆盖", "Slot is locked. Unlock before overwriting.", true);
                return false;
            }
            auto captured = party_presets::capture(live, active_look, final_name);
            if (!captured) {
                set_notice("需要完整的大地图实时队伍才能保存",
                           "A live field party is required to capture.", true);
                return false;
            }
            target.occupied = true;
            target.preset = std::move(*captured);
            target.meta.slot = selected_slot_;
            target.meta.locked = false;
            target.meta.tag_id = draft_tag_;
            target.meta.chapter = static_cast<uint8_t>(std::clamp<uint32_t>(live.chapter, 0u, 20u));
            target.meta.ng_plus = live.ng_plus;
            target.meta.saved_at = current_timestamp_short();
        }

        if (!commit_slots(next_slots)) {
            set_notice("预设文件写入失败或已被外部修改", "Save failed or preset file changed on disk.", true);
            return false;
        }
        name_typing_ = false;
        phase_ = PartyPresetPhase::Browse;
        if (save_mode_ == SaveDialogMode::Rename) {
            set_notice("已更新预设名称与标签", "Updated preset name and tag.", false);
        } else if (save_mode_ == SaveDialogMode::Overwrite) {
            set_notice("已用当前实时队伍覆盖该槽位", "Overwrote slot with current party.", false);
        } else {
            set_notice("已将当前队伍保存到该槽位", "Saved current party to slot.", false);
        }
        return true;
    }

    // Automatic pre-switch snapshot into pinned Slot 00 before applying any manual preset (01..16).
    bool capture_auto_backup(const codex::LiveProgressSnapshot& live, const codex::TeamLook& active_look) {
        if (!library_.ready) return false;
        auto captured = party_presets::capture(live, active_look, "换队前自动快照");
        if (!captured) return false;
        auto next_slots = slots_;
        auto& auto_slot = next_slots[kAutoBackupSlot];
        auto_slot.occupied = true;
        auto_slot.preset = std::move(*captured);
        auto_slot.meta.slot = kAutoBackupSlot;
        auto_slot.meta.locked = false;
        auto_slot.meta.tag_id = 7;
        auto_slot.meta.chapter = static_cast<uint8_t>(std::clamp<uint32_t>(live.chapter, 0u, 20u));
        auto_slot.meta.ng_plus = live.ng_plus;
        auto_slot.meta.saved_at = current_timestamp_short();
        return commit_slots(next_slots);
    }

    bool toggle_lock_selected() {
        if (selected_slot_ == kAutoBackupSlot || !selected_entry().occupied) return false;
        auto next_slots = slots_;
        auto& e = next_slots[static_cast<size_t>(selected_slot_)];
        e.meta.locked = !e.meta.locked;
        if (!commit_slots(next_slots)) {
            set_notice("更新锁定状态失败", "Failed to update lock state.", true);
            return false;
        }
        set_notice(e.meta.locked ? "已锁定该预设槽位（防止误覆盖或误删）" : "已解除该预设槽位锁定",
                   e.meta.locked ? "Locked preset slot." : "Unlocked preset slot.", false);
        return true;
    }

    void begin_confirm_delete() {
        if (selected_slot_ == kAutoBackupSlot) {
            set_notice("00 号自动快照无需手动清空", "Auto-backup slot 00 is managed automatically.", true);
            return;
        }
        const auto& e = selected_entry();
        if (!e.occupied) return;
        if (e.meta.locked) {
            set_notice("该槽位已锁定，请先解锁再清空", "Slot is locked. Unlock before clearing.", true);
            return;
        }
        phase_ = PartyPresetPhase::ConfirmDelete;
    }

    bool delete_selected() {
        if (!library_.ready || selected_slot_ == kAutoBackupSlot) return false;
        auto next_slots = slots_;
        auto& e = next_slots[static_cast<size_t>(selected_slot_)];
        if (!e.occupied) return false;
        if (e.meta.locked) {
            set_notice("该槽位已锁定，无法清空", "Slot is locked.", true);
            return false;
        }
        e.occupied = false;
        e.preset = {};
        e.meta = {selected_slot_, false, 7, 0, false, ""};
        if (!commit_slots(next_slots)) {
            set_notice("清空预设槽位失败", "Failed to clear preset slot.", true);
            return false;
        }
        phase_ = PartyPresetPhase::Browse;
        set_notice("已清空所选预设槽位", "Cleared selected preset slot.", false);
        return true;
    }

    // Legacy compatibility helpers (used by existing unit tests)
    bool save_current(const codex::LiveProgressSnapshot& live, const codex::TeamLook& active_look, bool overwrite) {
        if (!library_.ready) {
            set_notice("预设库不可用或已变化，请检查后重新进入", "Preset library unavailable or modified externally.", true);
            return false;
        }
        int target_slot = selected_slot_;
        if (!overwrite) {
            target_slot = first_empty_manual_slot();
            if (target_slot < 0) {
                set_notice("16 个手动槽位已满，请先清空或覆盖已有槽位", "All 16 manual slots are full.", true);
                return false;
            }
        } else if (target_slot <= 0 || !slots_[static_cast<size_t>(target_slot)].occupied) {
            set_notice("未选中要覆盖的预设", "No preset selected to overwrite.", true);
            return false;
        }
        selected_slot_ = target_slot;
        save_mode_ = overwrite ? SaveDialogMode::Overwrite : SaveDialogMode::SaveNew;
        draft_tag_ = overwrite ? slots_[static_cast<size_t>(target_slot)].meta.tag_id : 0;
        draft_name_ = overwrite ? slots_[static_cast<size_t>(target_slot)].preset.name
                                : ("Party " + std::to_string(target_slot));
        return confirm_save_dialog(live, active_look, true);
    }

    bool duplicate_selected() {
        if (!library_.ready || !selected_entry().occupied) return false;
        const int dst = first_empty_manual_slot();
        if (dst < 0) {
            set_notice("没有空槽位可复制", "No empty slot available for copy.", true);
            return false;
        }
        auto next_slots = slots_;
        next_slots[static_cast<size_t>(dst)] = selected_entry();
        next_slots[static_cast<size_t>(dst)].meta.slot = dst;
        next_slots[static_cast<size_t>(dst)].meta.locked = false;
        next_slots[static_cast<size_t>(dst)].preset.name = "Copy " + std::to_string(dst);
        if (!commit_slots(next_slots)) {
            set_notice("复制预设失败", "Failed to duplicate preset.", true);
            return false;
        }
        selected_slot_ = dst;
        set_notice("已复制到空闲槽位", "Duplicated preset to empty slot.", false);
        return true;
    }

    void begin_confirm_overwrite() { open_save_dialog(SaveDialogMode::Overwrite, false); }

    // -----------------------------------------------------------------------
    // Read-Only Live Diff Preview for Browse Inspector
    // -----------------------------------------------------------------------

    LiveSlotPreview compute_live_preview(const codex::LiveProgressSnapshot& live, const guide::world::Index* db,
                                         const PartyPresetLiveGate& gate) const {
        LiveSlotPreview out{};
        const auto& e = selected_entry();
        if (!e.occupied || !live.valid || !live.in_game || !db) return out;
        out.computed = true;
        if (e.meta.chapter > 0 && (e.meta.ng_plus != live.ng_plus ||
                                   (e.meta.chapter > live.chapter + 1))) {
            out.cross_progress_warn = true;
        }
        const auto pl = party_presets::scoped_restore(e.preset, live, *db, 1, gate.relaxed,
                                                      party_presets::Scope{true, true, false, false});
        out.party_steps = pl.edits.size();
        out.art_steps = pl.assignments.size();
        out.gear_steps = pl.gear.size();
        out.skipped = pl.skipped;
        for (const auto& sk : pl.skipped) {
            if (sk.owner) out.missing_owners.insert(static_cast<uint16_t>(sk.owner));
            if (sk.item) out.missing_items.insert(sk.item);
        }
        // Highlight Drivers / Blades whose membership or engaged blades differ from live
        for (size_t i = 0; i < 3u; ++i) {
            const uint16_t pd = e.preset.members[i];
            if (pd && pd != live.roster.members[i]) out.changed_drivers.insert(pd);
        }
        for (const auto& pd : e.preset.drivers) {
            auto it = live.driver_status.find(pd.id);
            if (it == live.driver_status.end()) {
                out.changed_drivers.insert(pd.id);
                out.missing_owners.insert(pd.id);
                continue;
            }
            for (size_t bi = 0; bi < 3u; ++bi) {
                const uint16_t want_b = pd.blades[bi];
                if (!want_b) continue;
                const uint16_t cur_b = (pd.id < live.roster.gear.size()) ? live.roster.gear[pd.id].blades[bi]
                                                                         : it->second.blades[bi];
                if (want_b != cur_b) {
                    out.changed_blades.insert(want_b);
                    out.changed_drivers.insert(pd.id);
                }
            }
        }
        for (const auto& gc : pl.gear) {
            if (gc.after.owner_id < 1001) out.changed_drivers.insert(static_cast<uint16_t>(gc.after.owner_id));
            else out.changed_blades.insert(static_cast<uint16_t>(gc.after.owner_id));
        }
        // Also peek pouch / chip diffs (read-only, zero side effects)
        const auto cpl = party_presets::consumables(e.preset, live, *db, 1, true, true);
        for (const auto& u : cpl.uses) {
            if (u.weapon_type) ++out.chip_diff;
            else ++out.pouch_diff;
        }
        for (const auto& sk : cpl.skipped) {
            if (sk.why == party_presets::Issue::Pouch) ++out.pouch_missing;
            else if (sk.why == party_presets::Issue::Chip) ++out.chip_missing;
        }
        out.has_changes = (out.party_steps + out.art_steps + out.gear_steps) > 0;
        return out;
    }

    // -----------------------------------------------------------------------
    // Load Review Modal, Live Checkbox Re-plan & Chained Consumables
    // -----------------------------------------------------------------------

    void begin_load_modal(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                          const PartyPresetLiveGate& gate, bool appearance_valid_and_dirty, bool appearance_blocked,
                          double now_sec) {
        if (!selected_entry().occupied) return;
        // Consumables are ALWAYS unchecked by default when opening the load modal!
        want_pouch_ = false;
        want_chip_ = false;
        chained_consumables_pending_ = false;
        running_consumables_stage_ = false;
        trigger_chained_consumables_ = false;
        stage1_verified_steps_ = 0;
        stage1_total_steps_ = 0;
        consumables_mode_ = false;
        modal_cursor_ = 6;  // Default focus on Confirm button for effortless 2-tap [A]->[A] load!
        recompute_review_plans(live, db, gate, appearance_valid_and_dirty, appearance_blocked, now_sec);
        phase_ = PartyPresetPhase::Review;
    }

    void recompute_review_plans(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                                const PartyPresetLiveGate& gate, bool appearance_valid_and_dirty,
                                bool appearance_blocked, double now_sec) {
        if (!selected_entry().occupied) return;
        const auto& p = selected_entry().preset;
        plan_ = party_presets::scoped_restore(p, live, db, gate.epoch, gate.relaxed, scope_);
        has_appearance_plan_ = false;
        if (scope_.appearance && plan_.issue == party_presets::Issue::None) {
            if (appearance_blocked) {
                plan_.skipped.push_back({party_presets::Issue::Look, 0, 0});
            } else if (appearance_valid_and_dirty) {
                has_appearance_plan_ = true;
            }
        }
        if (want_pouch_ || want_chip_) {
            consumable_plan_ = party_presets::consumables(p, live, db, gate.epoch, want_pouch_, want_chip_);
        } else {
            consumable_plan_ = {};
        }
        verified_steps_ = 0;
        run_result_ = formation::Result::Idle;
        cancelled_ = false;
        look_failed_ = false;
        report_actual_zh_.clear();
        report_actual_en_.clear();
        detail_scroll_ = 0;
        expires_at_sec_ = now_sec + kConfirmTimeoutSec;
    }

    // Legacy wrappers kept for existing unit tests
    void begin_scoped_review(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                             const PartyPresetLiveGate& gate, bool appearance_valid_and_dirty, double now_sec) {
        begin_load_modal(live, db, gate, appearance_valid_and_dirty, false, now_sec);
    }

    void mark_appearance_skipped() {
        has_appearance_plan_ = false;
        plan_.skipped.push_back({party_presets::Issue::Look, 0, 0});
    }

    void begin_consumables_review(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                                  const PartyPresetLiveGate& gate, bool pouches, bool chips, double now_sec) {
        if (!selected_entry().occupied) return;
        const auto& p = selected_entry().preset;
        plan_ = party_presets::consumables(p, live, db, gate.epoch, pouches, chips);
        consumable_plan_ = plan_;
        want_pouch_ = pouches;
        want_chip_ = chips;
        has_appearance_plan_ = false;
        consumables_mode_ = true;
        chained_consumables_pending_ = false;
        running_consumables_stage_ = false;
        verified_steps_ = 0;
        run_result_ = formation::Result::Idle;
        cancelled_ = false;
        look_failed_ = false;
        report_actual_zh_.clear();
        report_actual_en_.clear();
        detail_scroll_ = 0;
        expires_at_sec_ = now_sec + kConfirmTimeoutSec;
        phase_ = PartyPresetPhase::Review;
    }

    bool review_is_executable(const codex::LiveProgressSnapshot& live, const PartyPresetLiveGate& gate,
                              double now_sec) const {
        if (phase_ != PartyPresetPhase::Review && phase_ != PartyPresetPhase::SpendConfirm) return false;
        if (now_sec > expires_at_sec_) return false;
        if (!gate.in_game || gate.menu_open || gate.epoch == 0) return false;

        const bool has_ord = (plan_.issue == party_presets::Issue::None) &&
                             (plan_.size() > 0 || has_appearance_plan_);
        const bool has_cons = (want_pouch_ || want_chip_) &&
                              (consumable_plan_.issue == party_presets::Issue::None) &&
                              !consumable_plan_.uses.empty();
        if (!has_ord && !has_cons) return false;
        if (has_appearance_plan_ && gate.fitting_draft_dirty) return false;

        if (has_ord && plan_.size() > 0) {
            if (gate.epoch != plan_.epoch || !plan_.matches(live, 0)) return false;
        }
        if (has_cons) {
            if (gate.epoch != consumable_plan_.epoch || !consumable_plan_.matches(live, 0)) return false;
        }
        return true;
    }

    // Confirm step from Review or SpendConfirm:
    //   - If consumables are checked & non-empty, ALWAYS pass through SpendConfirm (2nd explicit consent).
    //   - Otherwise submit ordinary restore immediately.
    PartyPresetCommand confirm_review(const codex::LiveProgressSnapshot& live, const PartyPresetLiveGate& gate,
                                      double now_sec) {
        if (!review_is_executable(live, gate, now_sec)) {
            set_notice("状态已变化或 20 秒复核已超时，请重新预检",
                       "Live state changed or 20s review expired. Recheck first.", true);
            return {PartyPresetCommandKind::Consumed, false};
        }
        const bool any_cons = !plan_.uses.empty() || has_selected_consumables();
        if (phase_ == PartyPresetPhase::Review && any_cons) {
            // Mandatory second confirmation gate for consumables!
            phase_ = PartyPresetPhase::SpendConfirm;
            return {PartyPresetCommandKind::Consumed, false};
        }
        if (phase_ == PartyPresetPhase::SpendConfirm) {
            if (!consumables_mode_ && (plan_.size() > 0 || has_appearance_plan_)) {
                // Stage 1: Execute ordinary Party/Gear/Look first; Stage 2 consumables chains automatically!
                chained_consumables_pending_ = has_selected_consumables();
                running_consumables_stage_ = false;
                if (plan_.size() == 0 && has_appearance_plan_) {
                    return {PartyPresetCommandKind::ApplyLookOnly, false};
                }
                return {PartyPresetCommandKind::SubmitRestore, false};
            }
            // Consumables-only pass (either standalone or ordinary had 0 diffs)
            if (plan_.uses.empty() && !consumable_plan_.uses.empty()) {
                plan_ = consumable_plan_;
            }
            running_consumables_stage_ = true;
            chained_consumables_pending_ = false;
            return {PartyPresetCommandKind::SubmitConsumables, true};
        }
        chained_consumables_pending_ = false;
        running_consumables_stage_ = false;
        if (plan_.size() == 0 && has_appearance_plan_) {
            return {PartyPresetCommandKind::ApplyLookOnly, false};
        }
        return {PartyPresetCommandKind::SubmitRestore, false};
    }

    // Prepares Stage 2 consumables plan right after Stage 1 succeeded against the freshly updated live state.
    bool prepare_chained_consumables(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                                     uint64_t fresh_epoch) {
        trigger_chained_consumables_ = false;
        chained_consumables_pending_ = false;
        if (!selected_entry().occupied || (!want_pouch_ && !want_chip_)) {
            phase_ = PartyPresetPhase::Report;
            return false;
        }
        stage1_verified_steps_ += verified_steps_;
        stage1_total_steps_ += plan_.size();
        const auto& p = selected_entry().preset;
        auto next_c = party_presets::consumables(p, live, db, fresh_epoch, want_pouch_, want_chip_);
        if (next_c.issue != party_presets::Issue::None || next_c.uses.empty()) {
            // Merge any newly skipped consumables into report and finish cleanly
            for (const auto& sk : next_c.skipped) plan_.skipped.push_back(sk);
            phase_ = PartyPresetPhase::Report;
            return false;
        }
        // Preserve stage-1 skipped items alongside stage-2 skipped items
        const auto prev_skipped = plan_.skipped;
        plan_ = std::move(next_c);
        plan_.skipped.insert(plan_.skipped.begin(), prev_skipped.begin(), prev_skipped.end());
        verified_steps_ = 0;
        running_consumables_stage_ = true;
        return true;
    }

    void note_submit_started(formation::Result res, size_t completed) {
        run_result_ = res;
        verified_steps_ = completed;
        if (res == formation::Result::Pending) {
            phase_ = PartyPresetPhase::Running;
        } else if (res == formation::Result::Applied && chained_consumables_pending_) {
            trigger_chained_consumables_ = true;
            phase_ = PartyPresetPhase::Running;
        } else {
            chained_consumables_pending_ = false;
            phase_ = PartyPresetPhase::Report;
        }
        detail_scroll_ = 0;
    }

    // Poll progress while Running. On non-Pending result, either chain Stage 2 consumables or enter truthful Report.
    void sync_running(formation::Result res, size_t completed, const codex::LiveProgressSnapshot& live) {
        if (phase_ != PartyPresetPhase::Running) return;
        run_result_ = res;
        verified_steps_ = completed;
        if (res != formation::Result::Pending) {
            if (res == formation::Result::Applied && chained_consumables_pending_) {
                trigger_chained_consumables_ = true;
                return;
            }
            chained_consumables_pending_ = false;
            phase_ = PartyPresetPhase::Report;
            detail_scroll_ = 0;
            if (res != formation::Result::Applied) {
                capture_truthful_actual_readback(live);
            }
        }
    }

    void mark_look_result(bool failed) { look_failed_ = failed; }

    PartyPresetCommand cancel_or_back(const codex::LiveProgressSnapshot& live) {
        if (phase_ == PartyPresetPhase::Running) {
            cancelled_ = true;
            chained_consumables_pending_ = false;
            trigger_chained_consumables_ = false;
            phase_ = PartyPresetPhase::Report;
            detail_scroll_ = 0;
            capture_truthful_actual_readback(live);
            return {PartyPresetCommandKind::CancelRunning, false};
        }
        if (phase_ == PartyPresetPhase::SpendConfirm) {
            phase_ = PartyPresetPhase::Review;
            return {PartyPresetCommandKind::Consumed, false};
        }
        name_typing_ = false;
        reset_transaction();
        return {PartyPresetCommandKind::Consumed, false};
    }

    void on_leave_section() {
        name_typing_ = false;
        if (phase_ != PartyPresetPhase::Running) {
            reset_transaction();
        }
    }

    // Builds truthful non-rollback readback of gear/lineup when interrupted mid-flight.
    void capture_truthful_actual_readback(const codex::LiveProgressSnapshot& live) {
        report_actual_zh_.clear();
        report_actual_en_.clear();
        if (!live.valid || !live.in_game) return;
        for (const auto& change : plan_.gear) {
            const auto& to = change.after;
            const auto* actual = party_presets::slot_at(live.equipment, to);
            const std::string act_s = actual ? std::to_string(actual->item_id) : "?";
            report_actual_zh_.push_back("对象 #" + std::to_string(to.owner_id) + " 槽位 " +
                                        std::to_string(to.slot_index + 1) + " · 实际 #" + act_s + " / 目标 #" +
                                        std::to_string(to.item_id));
            report_actual_en_.push_back("Owner #" + std::to_string(to.owner_id) + " Slot " +
                                        std::to_string(to.slot_index + 1) + " · Actual #" + act_s + " / Target #" +
                                        std::to_string(to.item_id));
        }
    }

    void set_sample_interrupted_report(party_presets::Restore sample_plan, size_t verified, formation::Result res,
                                       bool was_cancelled, std::vector<std::string> actual_zh) {
        plan_ = std::move(sample_plan);
        verified_steps_ = verified;
        run_result_ = res;
        cancelled_ = was_cancelled;
        report_actual_zh_ = std::move(actual_zh);
        phase_ = PartyPresetPhase::Report;
    }

private:
    void clear_slots() {
        for (int i = 0; i < kTotalSlotCount; ++i) {
            slots_[static_cast<size_t>(i)] = {};
            slots_[static_cast<size_t>(i)].meta.slot = i;
        }
    }

    int first_empty_manual_slot() const {
        for (int i = 1; i < kTotalSlotCount; ++i) {
            if (!slots_[static_cast<size_t>(i)].occupied) return i;
        }
        return -1;
    }

    int first_occupied_manual_or_one() const {
        for (int i = 1; i < kTotalSlotCount; ++i) {
            if (slots_[static_cast<size_t>(i)].occupied) return i;
        }
        return 1;
    }

    void rebuild_slots_from_library() {
        clear_slots();
        if (!library_.ready || library_.book.empty()) return;

        // Try loading sidecar slot metadata aligned 1:1 with library_.book
        std::vector<SlotMeta> metas;
        bool meta_ok = false;
        const auto mp = sidecar::meta_path_for(library_.path);
        std::string raw;
        if (!mp.empty() && party_presets::Library::read(mp, raw) && !raw.empty() &&
            sidecar::parse(raw, metas) && metas.size() == library_.book.size()) {
            std::set<int> used;
            meta_ok = true;
            for (const auto& m : metas) {
                if (m.slot < 0 || m.slot >= kTotalSlotCount || !used.insert(m.slot).second) {
                    meta_ok = false;
                    break;
                }
            }
        }

        if (meta_ok) {
            for (size_t i = 0; i < library_.book.size(); ++i) {
                auto& dst = slots_[static_cast<size_t>(metas[i].slot)];
                dst.occupied = true;
                dst.meta = metas[i];
                dst.preset = library_.book[i];
            }
        } else {
            // Seamless upgrade from pre-slot library: map existing presets sequentially to manual slots 01..N
            for (size_t i = 0; i < library_.book.size() && i < static_cast<size_t>(kManualSlotCount); ++i) {
                auto& dst = slots_[i + 1];
                dst.occupied = true;
                dst.meta = {static_cast<int>(i + 1), false, 7, 0, false, ""};
                dst.preset = library_.book[i];
            }
        }
    }

    bool commit_slots(const std::array<SlotEntry, kTotalSlotCount>& next_slots) {
        party_presets::Book next_book;
        std::vector<SlotMeta> next_metas;
        for (int i = 0; i < kTotalSlotCount; ++i) {
            const auto& e = next_slots[static_cast<size_t>(i)];
            if (!e.occupied) continue;
            next_book.push_back(e.preset);
            auto m = e.meta;
            m.slot = i;
            next_metas.push_back(std::move(m));
        }
        if (!library_.save(std::move(next_book))) return false;
        const auto mp = sidecar::meta_path_for(library_.path);
        if (!mp.empty()) {
            codex::write_json_atomic(mp, sidecar::serialize(next_metas));
        }
        slots_ = next_slots;
        return true;
    }

    void reset_transaction() {
        phase_ = PartyPresetPhase::Browse;
        plan_ = {};
        consumable_plan_ = {};
        has_appearance_plan_ = false;
        consumables_mode_ = false;
        want_pouch_ = false;
        want_chip_ = false;
        chained_consumables_pending_ = false;
        running_consumables_stage_ = false;
        trigger_chained_consumables_ = false;
        stage1_verified_steps_ = 0;
        stage1_total_steps_ = 0;
        verified_steps_ = 0;
        run_result_ = formation::Result::Idle;
        cancelled_ = false;
        look_failed_ = false;
        expires_at_sec_ = 0.0;
        report_actual_zh_.clear();
        report_actual_en_.clear();
        detail_scroll_ = 0;
    }

    party_presets::Library library_{};
    std::array<SlotEntry, kTotalSlotCount> slots_{};
    PartyPresetPhase phase_ = PartyPresetPhase::Browse;
    SaveDialogMode save_mode_ = SaveDialogMode::SaveNew;
    std::string draft_name_;
    uint8_t draft_tag_ = 0;
    bool draft_name_custom_ = false;
    bool name_typing_ = false;
    int modal_cursor_ = 0;

    party_presets::Scope scope_{};
    bool want_pouch_ = false;
    bool want_chip_ = false;
    party_presets::Restore plan_{};
    party_presets::Restore consumable_plan_{};
    bool has_appearance_plan_ = false;
    bool consumables_mode_ = false;
    bool chained_consumables_pending_ = false;
    bool running_consumables_stage_ = false;
    bool trigger_chained_consumables_ = false;
    size_t stage1_verified_steps_ = 0;
    size_t stage1_total_steps_ = 0;

    int selected_slot_ = 1;
    int scroll_top_ = 0;
    int detail_scroll_ = 0;
    bool show_gear_detail_ = false;
    double expires_at_sec_ = 0.0;
    size_t verified_steps_ = 0;
    formation::Result run_result_ = formation::Result::Idle;
    bool cancelled_ = false;
    bool look_failed_ = false;
    std::vector<std::string> report_actual_zh_;
    std::vector<std::string> report_actual_en_;
    std::string notice_zh_;
    std::string notice_en_;
    bool notice_warn_ = false;
};

// ---------------------------------------------------------------------------
// Legacy Team Equipment Loadout Controller (Retained for unit test compatibility)
// ---------------------------------------------------------------------------

enum class LoadoutPhase : uint8_t {
    Browse = 0,
    ConfirmApply = 1,
    ConfirmUndo = 2,
    Pending = 3,
};

struct LoadoutCommand {
    enum class Kind : uint8_t { None, Consumed, SaveNew, OverwriteSelected, DeleteSelected, SubmitApply, SubmitUndo };
    Kind kind = Kind::None;
    int preset_index = 0;
    ::alvis::loadout::ApplyPlan plan{};
    std::optional<::alvis::loadout::Preset> undo_snapshot;
};

class LoadoutPresetsController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    LoadoutPhase phase() const { return phase_; }
    bool is_modal() const { return phase_ != LoadoutPhase::Browse; }
    int selected() const { return selected_; }
    int scroll_top() const { return scroll_top_; }
    int diff_scroll() const { return diff_scroll_; }
    const ::alvis::loadout::ApplyPlan& staged_plan() const { return staged_plan_; }
    const std::string& notice(bool en) const { return en ? notice_en_ : notice_zh_; }
    bool notice_warn() const { return notice_warn_; }

    double remaining_confirm_sec(double now_sec) const {
        if (phase_ != LoadoutPhase::ConfirmApply && phase_ != LoadoutPhase::ConfirmUndo) return 0.0;
        return (std::max)(0.0, expires_at_sec_ - now_sec);
    }

    void set_notice(std::string zh, std::string en, bool warn = false) {
        notice_zh_ = std::move(zh);
        notice_en_ = std::move(en);
        notice_warn_ = warn;
    }

    void select_index(int idx, int total, int visible_rows) {
        if (total <= 0) {
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
        selected_ = std::clamp(idx, 0, total - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_, scroll_top_, (std::max)(1, visible_rows), total);
        diff_scroll_ = 0;
    }

    void scroll_diff(int delta, int total_changes, int visible_rows) {
        const int max_top = (std::max)(0, total_changes - (std::max)(1, visible_rows));
        diff_scroll_ = std::clamp(diff_scroll_ + delta, 0, max_top);
    }

    bool stage_apply(uint64_t epoch, bool ready, const std::vector<::alvis::loadout::Preset>& presets,
                     const std::vector<::alvis::loadout::EquippedSlot>& current,
                     const ::alvis::bag::Holdings& stock, double now_sec) {
        if (!ready || !epoch || selected_ < 0 || selected_ >= static_cast<int>(presets.size())) {
            set_notice("当前不可应用装备快照（需本篇大地图就绪）", "Equipment loadout apply unavailable.", true);
            return false;
        }
        auto p = ::alvis::loadout::build_apply_plan(::alvis::Title::XC2, epoch,
                                                    presets[static_cast<size_t>(selected_)], current, stock);
        if (!p.valid(::alvis::Title::XC2, epoch)) {
            set_notice("当前装备与该快照一致，无需变更", "Current equipment already matches this loadout.", false);
            return false;
        }
        staged_plan_ = std::move(p);
        pending_undo_ = ::alvis::loadout::Preset{"Undo", ::alvis::Title::XC2, current};
        expires_at_sec_ = now_sec + kConfirmTimeoutSec;
        phase_ = LoadoutPhase::ConfirmApply;
        return true;
    }

    bool stage_undo(uint64_t epoch, bool ready, const std::optional<::alvis::loadout::Preset>& undo_preset,
                    const std::vector<::alvis::loadout::EquippedSlot>& current,
                    const ::alvis::bag::Holdings& stock, double now_sec) {
        if (!ready || !epoch || !undo_preset) {
            set_notice("暂无可撤销的装备换装记录", "No loadout swap available to undo.", true);
            return false;
        }
        auto p = ::alvis::loadout::build_apply_plan(::alvis::Title::XC2, epoch, *undo_preset, current, stock);
        if (!p.valid(::alvis::Title::XC2, epoch)) {
            set_notice("当前装备已与撤销前一致", "Equipment already matches undo state.", false);
            return false;
        }
        staged_plan_ = std::move(p);
        pending_undo_.reset();
        expires_at_sec_ = now_sec + kConfirmTimeoutSec;
        phase_ = LoadoutPhase::ConfirmUndo;
        return true;
    }

    LoadoutCommand confirm_staged(uint64_t epoch, bool ready, double now_sec) {
        if ((phase_ != LoadoutPhase::ConfirmApply && phase_ != LoadoutPhase::ConfirmUndo) ||
            !ready || !epoch || epoch != staged_plan_.epoch || now_sec > expires_at_sec_) {
            cancel();
            set_notice("状态已变化或 20 秒确认已超时，请重新核对", "Live state changed or 20s confirmation expired.", true);
            return {LoadoutCommand::Kind::Consumed, selected_, {}, {}};
        }
        const bool is_undo = (phase_ == LoadoutPhase::ConfirmUndo);
        LoadoutCommand cmd{};
        cmd.kind = is_undo ? LoadoutCommand::Kind::SubmitUndo : LoadoutCommand::Kind::SubmitApply;
        cmd.preset_index = selected_;
        cmd.plan = staged_plan_;
        cmd.undo_snapshot = pending_undo_;
        phase_ = LoadoutPhase::Pending;
        return cmd;
    }

    void sync_live(uint64_t epoch, bool ready, bool pending_in_bridge, double now_sec) {
        if (phase_ == LoadoutPhase::Pending && !pending_in_bridge) {
            phase_ = LoadoutPhase::Browse;
            staged_plan_ = {};
            pending_undo_.reset();
        }
        if ((phase_ == LoadoutPhase::ConfirmApply || phase_ == LoadoutPhase::ConfirmUndo) &&
            (!ready || !epoch || epoch != staged_plan_.epoch || now_sec > expires_at_sec_)) {
            cancel();
            set_notice("状态变化或超时，已取消未提交的装备换装", "State changed or timed out; loadout swap cancelled.", true);
        }
    }

    void cancel() {
        phase_ = LoadoutPhase::Browse;
        staged_plan_ = {};
        pending_undo_.reset();
        expires_at_sec_ = 0.0;
    }

private:
    LoadoutPhase phase_ = LoadoutPhase::Browse;
    int selected_ = 0;
    int scroll_top_ = 0;
    int diff_scroll_ = 0;
    double expires_at_sec_ = 0.0;
    ::alvis::loadout::ApplyPlan staged_plan_{};
    std::optional<::alvis::loadout::Preset> pending_undo_;
    std::string notice_zh_;
    std::string notice_en_;
    bool notice_warn_ = false;
};

}  // namespace xc2::alvis::presets_ui
