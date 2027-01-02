// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-5 Presets Center logic for the full-bleed Alvis workspace:
//   - Sub-tab 0: Dynamic Party Presets (P4-A/B/C: isolated per save root, capture active looks,
//     read-only preview, partial restore scopes, separate consumable confirmation, non-rollback
//     truthful partial-interrupt report, 20s timeout & epoch/menu drift guard)
//   - Sub-tab 1: Team Equipment Loadouts (Accessories & Aux Cores snapshot library, diff preview
//     with conflict detection, 20s confirmation & single-step undo)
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
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace xc2::alvis::presets_ui {

using Rect2D = shell::Rect2D;

enum class PresetsSubTab : int {
    PartyPresets = 0,
    TeamLoadouts = 1,
};

constexpr int kPresetsSubTabCount = 2;

inline const char* presets_subtab_label(PresetsSubTab tab, bool english) {
    return tab == PresetsSubTab::TeamLoadouts
               ? (english ? "Gear Only (Legacy)" : "纯装备快照")
               : (english ? "Party Snapshots" : "完整队伍预设");
}

inline Rect2D compute_presets_subtab_pill(const Rect2D& workspace, int idx, float sc, bool compact) {
    const float s = sc > 0.01f ? sc : 1.0f;
    const float h = (compact ? 32.f : 36.f) * s;
    const float w = (compact ? 186.f : 220.f) * s;
    const float gap = 10.f * s;
    return {workspace.x + static_cast<float>(idx) * (w + gap), workspace.y, w, h};
}

inline Rect2D presets_subtab_body(const Rect2D& workspace, float sc, bool compact) {
    const float s = sc > 0.01f ? sc : 1.0f;
    const float top_h = (compact ? 42.f : 48.f) * s;
    return {workspace.x, workspace.y + top_h, workspace.w, (std::max)(100.f * s, workspace.h - top_h)};
}

// ---------------------------------------------------------------------------
// Shared Two-Column Layout Geometry for Presets Center
// ---------------------------------------------------------------------------

struct PresetsLayout {
    Rect2D left_card{};
    Rect2D right_card{};
    Rect2D save_new_btn{};
    Rect2D overwrite_btn{};
    Rect2D dup_or_undo_btn{};
    Rect2D del_btn{};
    shell::ListMetrics list{};
    // Right card visual/detail toggle pill + structured party preview area
    Rect2D detail_toggle_btn{};
    Rect2D visual_detail_area{};
    // Right card scope toggles (for Dynamic Party Presets)
    std::array<Rect2D, 4> scope_pills{};
    // Right card primary/secondary review & consumable action buttons
    Rect2D primary_btn{};     // Review selected settings / Confirm Apply / Back
    Rect2D pouch_btn{};       // Separate Pouch consumable review
    Rect2D chip_btn{};        // Separate Core Chip consumable review
    Rect2D cancel_btn{};      // Cancel / Back / Abort running restore
    shell::ListMetrics detail_list{};
};

inline PresetsLayout compute_presets_layout(const Rect2D& body, float sc, bool compact) {
    PresetsLayout L{};
    const float s = sc > 0.01f ? sc : 1.0f;
    const float gap = (compact ? 14.f : 18.f) * s;
    // F2 Save Manager inspired split: Left 52% visual party snapshot cards, Right 48% selected party details & restore
    const auto split = shell::split_two_col(body, 0.52f, gap);
    L.left_card = split.left;
    L.right_card = split.right;

    const float pad = (compact ? 14.f : 18.f) * s;
    const float inner_lw = (std::max)(160.f * s, L.left_card.w - pad * 2.f);
    const float inner_rw = (std::max)(160.f * s, L.right_card.w - pad * 2.f);

    // Left toolbar: Save New | Overwrite | Duplicate/Undo | Delete
    const float tb_y = L.left_card.y + (compact ? 44.f : 50.f) * s;
    const float tb_h = (compact ? 30.f : 34.f) * s;
    const float tb_gap = 6.f * s;
    const float btn_w = (inner_lw - 3.f * tb_gap) * 0.25f;
    L.save_new_btn    = {L.left_card.x + pad, tb_y, btn_w, tb_h};
    L.overwrite_btn   = {L.save_new_btn.x + btn_w + tb_gap, tb_y, btn_w, tb_h};
    L.dup_or_undo_btn = {L.overwrite_btn.x + btn_w + tb_gap, tb_y, btn_w, tb_h};
    L.del_btn         = {L.dup_or_undo_btn.x + btn_w + tb_gap, tb_y, btn_w, tb_h};

    const float list_y = tb_y + tb_h + (compact ? 10.f : 14.f) * s;
    const float list_h = (std::max)(100.f * s, L.left_card.y + L.left_card.h - list_y - pad);
    L.list = shell::compute_list_metrics({L.left_card.x + pad, list_y, inner_lw - 8.f * s, list_h},
                                         (compact ? 94.f : 108.f) * s, (compact ? 7.f : 9.f) * s);

    // Right card header detail toggle pill (Squad Visual vs Gear/Arts Breakdown)
    const float dt_w = (compact ? 116.f : 132.f) * s;
    const float dt_h = (compact ? 26.f : 30.f) * s;
    L.detail_toggle_btn = {L.right_card.x + L.right_card.w - pad - dt_w,
                           L.right_card.y + (compact ? 12.f : 14.f) * s, dt_w, dt_h};

    // Bottom action area on right card (Scope 2x2 + Primary/Cancel + Consumables strip)
    const float act_h = (compact ? 32.f : 36.f) * s;
    const float act_y2 = L.right_card.y + L.right_card.h - pad - act_h;
    const float act_y1 = act_y2 - act_h - (compact ? 18.f : 22.f) * s;
    const float half_w = (inner_rw - 10.f * s) * 0.5f;
    L.primary_btn = {L.right_card.x + pad, act_y1, half_w, act_h};
    L.cancel_btn  = {L.right_card.x + pad + half_w + 10.f * s, act_y1, half_w, act_h};
    L.pouch_btn   = {L.right_card.x + pad, act_y2, half_w, act_h};
    L.chip_btn    = {L.right_card.x + pad + half_w + 10.f * s, act_y2, half_w, act_h};

    // Scope toggle 2x2 grid sits cleanly above Primary action buttons
    const float sc_h = (compact ? 28.f : 31.f) * s;
    const float sc_gap = 8.f * s;
    const float sc_w = (inner_rw - sc_gap) * 0.5f;
    const float sc_y = act_y1 - 2.f * sc_h - 6.f * s - (compact ? 10.f : 12.f) * s;
    for (int i = 0; i < 4; ++i) {
        const int col = i % 2;
        const int row = i / 2;
        L.scope_pills[static_cast<size_t>(i)] = {
            L.right_card.x + pad + static_cast<float>(col) * (sc_w + sc_gap),
            sc_y + static_cast<float>(row) * (sc_h + 6.f * s),
            sc_w,
            sc_h,
        };
    }

    // Upper visual detail / review viewport on right card (between header status and scope toggles)
    const float det_y = L.right_card.y + (compact ? 60.f : 68.f) * s;
    const float det_h = (std::max)(80.f * s, sc_y - det_y - (compact ? 22.f : 26.f) * s);
    L.visual_detail_area = {L.right_card.x + pad, det_y, inner_rw, det_h};
    L.detail_list = shell::compute_list_metrics({L.right_card.x + pad, det_y, inner_rw, det_h},
                                                (compact ? 26.f : 30.f) * s, 4.f * s);
    return L;
}

// ---------------------------------------------------------------------------
// Dynamic Party Presets State Machine (P4-A / P4-B / P4-C preserved)
// ---------------------------------------------------------------------------

enum class PartyPresetPhase : uint8_t {
    Browse = 0,
    ConfirmOverwrite = 1,
    ConfirmDelete = 2,
    Review = 3,
    SpendConfirm = 4,  // Mandatory separate 2nd confirmation for Pouch / Core Chip consumables
    Running = 5,
    Report = 6,        // Non-rollback truthful report showing verified steps + skipped + live readback
};

enum class PartyPresetCommandKind : uint8_t {
    None = 0,
    Consumed = 1,
    SubmitRestore = 2,       // ordinary scoped restore (allow_consumption = false)
    SubmitConsumables = 3,   // separate consumable restore (allow_consumption = true)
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

inline const char* issue_label(party_presets::Issue issue, bool english) {
    using I = party_presets::Issue;
    switch (issue) {
        case I::Data:     return english ? "Invalid preset data; capture a fresh copy" : "预设记录异常，请重新保存";
        case I::Gear:     return english ? "Gear slot unavailable" : "装备槽不可用";
        case I::Missing:  return english ? "No spare equipment copy" : "无空闲装备副本";
        case I::Look:     return english ? "Look unavailable or Fitting draft pending" : "外观缺失、受限或试衣草稿未保存";
        case I::Pouch:    return english ? "Pouch item missing, duplicate or locked" : "收纳包缺件、重复或槽位未解锁";
        case I::Chip:     return english ? "Core Chip missing or incompatible" : "晶片缺失或不匹配";
        case I::Dispatch: return english ? "Recall Merc team separately" : "需单独撤回派遣";
        case I::Bond:     return english ? "Check Blade bond separately" : "请单独检查异刃调谐";
        case I::Field:    return english ? "Wait for an editable base-game field party" : "请在本篇大地图等待队伍可编辑";
        case I::Members:  return english ? "Party members or active size mismatch" : "成员或出战人数不符";
        case I::Identity: return english ? "Change Nia's identity separately first" : "尼娅身份不同，请先单独切换";
        case I::Form:     return english ? "Adjust special forms separately first" : "特殊形态不符，请先单独调整";
        case I::Leader:   return english ? "Leader or story restriction" : "队长或剧情限制";
        case I::Blade:    return english ? "Blade unavailable or identity changed" : "异刃身份或状态不符";
        case I::Slots:    return english ? "Cannot safely restore Blade slots or lead" : "无法安全完成异刃或首发调整";
        case I::Arts:     return english ? "Unlearned Art or weapon set mismatch" : "武技未习得或武器组不符";
        default:          return "";
    }
}

class PartyPresetsController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    // Isolated per save-root library path (e.g. <save_root>_codex/alvis_party_presets.json).
    bool sync_library_path(const std::filesystem::path& path) {
        if (path == library_.path) return false;
        reset_transaction();
        library_.open(path);
        selected_ = 0;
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
        selected_ = 0;
        scroll_top_ = 0;
    }

    bool library_ready() const { return library_.ready; }
    const std::filesystem::path& library_path() const { return library_.path; }
    const party_presets::Book& book() const { return library_.book; }
    PartyPresetPhase phase() const { return phase_; }
    bool is_modal() const { return phase_ != PartyPresetPhase::Browse; }
    bool is_running() const { return phase_ == PartyPresetPhase::Running; }
    int selected() const { return selected_; }
    int scroll_top() const { return scroll_top_; }
    int detail_scroll() const { return detail_scroll_; }
    bool show_gear_detail() const { return show_gear_detail_; }
    void toggle_gear_detail() {
        show_gear_detail_ = !show_gear_detail_;
        detail_scroll_ = 0;
    }
    const party_presets::Scope& scope() const { return scope_; }
    const party_presets::Restore& plan() const { return plan_; }
    bool has_appearance_plan() const { return has_appearance_plan_; }
    size_t verified_steps() const { return verified_steps_; }
    formation::Result run_result() const { return run_result_; }
    bool cancelled() const { return cancelled_; }
    bool look_failed() const { return look_failed_; }
    bool consumables_mode() const { return consumables_mode_; }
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

    void select_index(int idx, int visible_rows) {
        const int n = static_cast<int>(library_.book.size());
        if (n <= 0) {
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
        selected_ = std::clamp(idx, 0, n - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_, scroll_top_, (std::max)(1, visible_rows), n);
        detail_scroll_ = 0;
    }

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

    bool save_current(const codex::LiveProgressSnapshot& live, const codex::TeamLook& active_look, bool overwrite) {
        if (!library_.ready) {
            set_notice("预设库不可用或已变化，请检查后重新进入", "Preset library unavailable or modified externally.", true);
            return false;
        }
        if (overwrite && (selected_ < 0 || selected_ >= static_cast<int>(library_.book.size()))) {
            set_notice("未选中要覆盖的预设", "No preset selected to overwrite.", true);
            return false;
        }
        const std::string name = overwrite
                                     ? library_.book[static_cast<size_t>(selected_)].name
                                     : ("Party " + std::to_string(library_.book.size() + 1));
        auto captured = party_presets::capture(live, active_look, name);
        if (!captured) {
            set_notice("需要完整的本篇大地图实时队伍", "A live base-game party is required to capture.", true);
            return false;
        }
        auto next = library_.book;
        int next_sel = selected_;
        if (overwrite) {
            next[static_cast<size_t>(selected_)] = std::move(*captured);
        } else {
            next.push_back(std::move(*captured));
            next_sel = static_cast<int>(next.size()) - 1;
        }
        if (!library_.save(std::move(next))) {
            set_notice("预设文件写入失败或已被外部修改", "Save failed or preset file changed on disk.", true);
            return false;
        }
        selected_ = std::clamp(next_sel, 0, (std::max)(0, static_cast<int>(library_.book.size()) - 1));
        phase_ = PartyPresetPhase::Browse;
        set_notice(overwrite ? "已用当前队伍覆盖所选预设" : "已保存当前动态队伍预设",
                   overwrite ? "Overwrote preset with current party." : "Captured current dynamic party preset.", false);
        return true;
    }

    bool duplicate_selected() {
        if (!library_.ready || selected_ < 0 || selected_ >= static_cast<int>(library_.book.size())) return false;
        auto next = library_.book;
        auto copy = next[static_cast<size_t>(selected_)];
        copy.name = "Copy " + std::to_string(next.size() + 1);
        next.push_back(std::move(copy));
        if (!library_.save(std::move(next))) {
            set_notice("复制预设失败", "Failed to duplicate preset.", true);
            return false;
        }
        selected_ = static_cast<int>(library_.book.size()) - 1;
        set_notice("已复制所选预设", "Duplicated selected preset.", false);
        return true;
    }

    bool delete_selected() {
        if (!library_.ready || selected_ < 0 || selected_ >= static_cast<int>(library_.book.size())) return false;
        auto next = library_.book;
        next.erase(next.begin() + selected_);
        if (!library_.save(std::move(next))) {
            set_notice("删除预设失败", "Failed to delete preset.", true);
            return false;
        }
        selected_ = library_.book.empty() ? 0 : std::clamp(selected_, 0, static_cast<int>(library_.book.size()) - 1);
        phase_ = PartyPresetPhase::Browse;
        set_notice("已删除所选预设", "Deleted selected preset.", false);
        return true;
    }

    void begin_confirm_overwrite() {
        if (selected_ >= 0 && selected_ < static_cast<int>(library_.book.size())) {
            phase_ = PartyPresetPhase::ConfirmOverwrite;
        }
    }

    void begin_confirm_delete() {
        if (selected_ >= 0 && selected_ < static_cast<int>(library_.book.size())) {
            phase_ = PartyPresetPhase::ConfirmDelete;
        }
    }

    void begin_scoped_review(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                             const PartyPresetLiveGate& gate, bool appearance_valid_and_dirty, double now_sec) {
        if (selected_ < 0 || selected_ >= static_cast<int>(library_.book.size())) return;
        const auto& p = library_.book[static_cast<size_t>(selected_)];
        plan_ = party_presets::scoped_restore(p, live, db, gate.epoch, gate.relaxed, scope_);
        has_appearance_plan_ = false;
        if (scope_.appearance && plan_.issue == party_presets::Issue::None) {
            if (!appearance_valid_and_dirty) {
                // Only record Look skipped if appearance was requested and invalid/blocked (caller passes false when clean no-op too via separate flag)
            } else {
                has_appearance_plan_ = true;
            }
        }
        consumables_mode_ = false;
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

    void mark_appearance_skipped() {
        has_appearance_plan_ = false;
        plan_.skipped.push_back({party_presets::Issue::Look, 0, 0});
    }

    void begin_consumables_review(const codex::LiveProgressSnapshot& live, const guide::world::Index& db,
                                  const PartyPresetLiveGate& gate, bool pouches, bool chips, double now_sec) {
        if (selected_ < 0 || selected_ >= static_cast<int>(library_.book.size())) return;
        const auto& p = library_.book[static_cast<size_t>(selected_)];
        plan_ = party_presets::consumables(p, live, db, gate.epoch, pouches, chips);
        has_appearance_plan_ = false;
        consumables_mode_ = true;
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
        if (plan_.issue != party_presets::Issue::None) return false;
        if (plan_.size() == 0 && !has_appearance_plan_) return false;
        if (now_sec > expires_at_sec_) return false;
        if (!gate.in_game || gate.is_torna || gate.menu_open || gate.epoch == 0 || gate.epoch != plan_.epoch)
            return false;
        if (has_appearance_plan_ && gate.fitting_draft_dirty) return false;
        return plan_.matches(live, 0);
    }

    // Confirm step from Review or SpendConfirm:
    //   - Consumables ALWAYS pass through SpendConfirm (separate explicit consent).
    //   - Ordinary scoped restore submits immediately on Review confirm.
    PartyPresetCommand confirm_review(const codex::LiveProgressSnapshot& live, const PartyPresetLiveGate& gate,
                                      double now_sec) {
        if (!review_is_executable(live, gate, now_sec)) {
            set_notice("状态已变化或 20 秒复核已超时，请重新预检",
                       "Live state changed or 20s review expired. Recheck first.", true);
            return {PartyPresetCommandKind::Consumed, false};
        }
        if (phase_ == PartyPresetPhase::Review && !plan_.uses.empty()) {
            // Mandatory second confirmation gate for consumables!
            phase_ = PartyPresetPhase::SpendConfirm;
            return {PartyPresetCommandKind::Consumed, false};
        }
        if (phase_ == PartyPresetPhase::SpendConfirm) {
            return {PartyPresetCommandKind::SubmitConsumables, true};
        }
        if (plan_.size() == 0 && has_appearance_plan_) {
            return {PartyPresetCommandKind::ApplyLookOnly, false};
        }
        return {PartyPresetCommandKind::SubmitRestore, false};
    }

    void note_submit_started(formation::Result res, size_t completed) {
        run_result_ = res;
        verified_steps_ = completed;
        phase_ = (res == formation::Result::Pending) ? PartyPresetPhase::Running : PartyPresetPhase::Report;
        detail_scroll_ = 0;
    }

    // Poll progress while Running. On non-Pending result, transition to truthful Report without rollback!
    void sync_running(formation::Result res, size_t completed, const codex::LiveProgressSnapshot& live) {
        if (phase_ != PartyPresetPhase::Running) return;
        run_result_ = res;
        verified_steps_ = completed;
        if (res != formation::Result::Pending) {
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
            phase_ = PartyPresetPhase::Report;
            detail_scroll_ = 0;
            capture_truthful_actual_readback(live);
            return {PartyPresetCommandKind::CancelRunning, false};
        }
        if (phase_ == PartyPresetPhase::SpendConfirm) {
            phase_ = PartyPresetPhase::Review;
            return {PartyPresetCommandKind::Consumed, false};
        }
        reset_transaction();
        return {PartyPresetCommandKind::Consumed, false};
    }

    void on_leave_section() {
        if (phase_ != PartyPresetPhase::Running) {
            reset_transaction();
        }
    }

    // Builds truthful non-rollback readback of gear/lineup when interrupted mid-flight.
    void capture_truthful_actual_readback(const codex::LiveProgressSnapshot& live) {
        report_actual_zh_.clear();
        report_actual_en_.clear();
        if (!live.valid || !live.in_game || live.is_torna) return;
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

    // Injects an interrupted report state directly for offscreen sample rendering or tests.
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
    void reset_transaction() {
        phase_ = PartyPresetPhase::Browse;
        plan_ = {};
        has_appearance_plan_ = false;
        consumables_mode_ = false;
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
    PartyPresetPhase phase_ = PartyPresetPhase::Browse;
    party_presets::Scope scope_{};
    party_presets::Restore plan_{};
    bool has_appearance_plan_ = false;
    bool consumables_mode_ = false;
    int selected_ = 0;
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
// Team Equipment Loadout Presets Controller (Accessories + Aux Cores snapshots & Undo)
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
