// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-5 Logos Editor Boundary logic:
//   - Explicit standalone section; edit boundary is OFF (read-only) by default
//   - Sub-tab 0: Live Gold (GP) 9-digit editor with gate checks, 15s confirm, rolling backup & single-step undo
//   - Sub-tab 1: Whitelisted stackable item quantity editor with native cap guard (explicit opt-in override
//     up to 999 only when already owned), 20s confirm, rolling backup & single-step undo
//   - Closing edit boundary or leaving Logos immediately clears pending edits & undo buffers
// Zero Vulkan or Guest dependencies.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/editor.h"
#include "alvis/inventory.h"
#include "alvis/xc2_alvis_shell_logic.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace xc2::alvis::logos_ui {

using Rect2D = shell::Rect2D;

enum class LogosSubTab : int {
    Gold = 0,
    Stacks = 1,
};

constexpr int kLogosSubTabCount = 2;

inline const char* logos_subtab_label(LogosSubTab t, bool en) {
    return t == LogosSubTab::Stacks ? (en ? "02 · Stack Quantities" : "02 · 物品堆叠数量")
                                    : (en ? "01 · Currency & Gold" : "01 · 货币与资源");
}

struct StackCategoryOpt {
    uint32_t code;
    const char* zh;
    const char* en;
};

inline constexpr std::array<StackCategoryOpt, 9> kStackCategories{{
    {0,  "全部可堆叠", "All Stacks"},
    {1,  "核心晶片",   "Core Chips"},
    {10, "收纳包",     "Pouch"},
    {7,  "收藏道具",   "Collectibles"},
    {8,  "珍宝",       "Treasure"},
    {5,  "气瓶",       "Cylinders"},
    {11, "核心水晶",   "Crystals"},
    {12, "增幅器",     "Boosters"},
    {9,  "未精炼核心", "Unrefined"},
}};

enum class LogosGateState : uint8_t {
    Unsupported = 0,
    NoField = 1,
    Busy = 2,
    Cheats = 3,
    Ready = 4,
};

inline const char* logos_gate_message(LogosGateState g, bool en) {
    switch (g) {
        case LogosGateState::Unsupported: return en ? "Requires supported 3.0.1 build" : "需要受支持的 3.0.1 版本";
        case LogosGateState::NoField:     return en ? "Enter the base game field" : "请进入本篇大地图自由探索";
        case LogosGateState::Busy:        return en ? "Read-only during battle, events, travel or save/load"
                                                    : "战斗、事件、传送或存读档期间只读";
        case LogosGateState::Cheats:      return en ? "Disable runtime cheats to avoid conflicting writes"
                                                    : "请先关闭运行时金手指，避免重复写入冲突";
        case LogosGateState::Ready:       return en ? "Base-game live field ready" : "本篇实时大地图已就绪";
    }
    return "";
}

struct GoldSnapshotView {
    LogosGateState gate = LogosGateState::Unsupported;
    uint64_t live_epoch = 0;
    uint32_t live_gold = 0;
    bool live_writable = false;
    bool disk_valid = false;
    uint32_t disk_gold = 0;
    uint32_t disk_chapter = 0;
    uint32_t disk_lead_level = 0;
    bool progress_valid = false;
    uint32_t chapter = 0;
    uint32_t party_count = 0;
    uint32_t chips_count = 0;
    uint32_t pouch_count = 0;
    uint32_t target = 0;
    int digit = 5;
    ::alvis::Result status = ::alvis::Result::Idle;
    bool has_plan = false;
    uint32_t plan_target = 0;
    bool plan_undo = false;
    bool has_inverse = false;
    bool backup_failed = false;
    double remaining_sec = 0.0;
};

// ---------------------------------------------------------------------------
// Shared Trainer / Dev-Console Layout Geometry for Logos Section
// ---------------------------------------------------------------------------

struct LogosLayout {
    Rect2D boundary_bar{};
    Rect2D boundary_toggle_btn{};
    // Left scalable Trainer module rail (implemented modules + reserved dev extension card)
    Rect2D module_rail{};
    std::array<Rect2D, kLogosSubTabCount> subtab_pills{};
    Rect2D reserved_rail_card{};
    // Right high-density Trainer workspace
    Rect2D body{};
    // Gold subtab geometry (compact telemetry strip + high-density Gold entry + reserved entry space)
    Rect2D live_card{};
    Rect2D disk_card{};
    Rect2D editor_card{};
    std::array<Rect2D, 5> gold_preset_btns{};  // +100k, +1M, +10M, Max 999M, Reset
    std::array<Rect2D, 9> digit_boxes{};
    std::array<Rect2D, 6> gold_btns{};         // Left, Right, -, +, Preview/Confirm, Undo/Cancel
    Rect2D gold_reserved_card{};
    // Stacks subtab geometry (compact category+search toolbar + 2-col high-density list & editor)
    Rect2D stack_toolbar{};
    Rect2D stack_cat_pill{};
    Rect2D stack_search_box{};
    Rect2D stack_clear_btn{};
    Rect2D stacks_left{};
    Rect2D stacks_right{};
    shell::ListMetrics stacks_list{};
    Rect2D step_btn{};
    Rect2D minus_btn{};
    Rect2D plus_btn{};
    Rect2D fill_cap_btn{};
    Rect2D override_cap_btn{};
    Rect2D stack_confirm_btn{};
    Rect2D stack_undo_btn{};
};

inline LogosLayout compute_logos_layout(const Rect2D& workspace, float sc, bool compact) {
    LogosLayout L{};
    const float s = sc > 0.01f ? sc : 1.0f;

    // 1. Top explicit Dev/Test Warning + Edit Boundary Banner (always visible)
    const float bar_h = (compact ? 54.f : 62.f) * s;
    L.boundary_bar = {workspace.x, workspace.y, workspace.w, bar_h};
    const float tbtn_w = (compact ? 204.f : 238.f) * s;
    L.boundary_toggle_btn = {L.boundary_bar.x + L.boundary_bar.w - tbtn_w - 14.f * s,
                             L.boundary_bar.y + 9.f * s, tbtn_w, bar_h - 18.f * s};

    // 2. Main Split: Left Trainer Module Rail (~215px) + Right High-Density Workspace
    const float main_y = L.boundary_bar.y + L.boundary_bar.h + (compact ? 10.f : 12.f) * s;
    const float main_h = (std::max)(160.f * s, workspace.y + workspace.h - main_y);
    const float rail_w = (compact ? 196.f : 226.f) * s;
    const float col_gap = (compact ? 12.f : 16.f) * s;

    L.module_rail = {workspace.x, main_y, rail_w, main_h};
    L.body = {workspace.x + rail_w + col_gap, main_y,
              (std::max)(320.f * s, workspace.w - rail_w - col_gap), main_h};

    const float rpad = (compact ? 10.f : 12.f) * s;
    const float tab_h = (compact ? 40.f : 46.f) * s;
    const float tab_y0 = L.module_rail.y + (compact ? 34.f : 40.f) * s;
    for (int i = 0; i < kLogosSubTabCount; ++i) {
        L.subtab_pills[static_cast<size_t>(i)] = {
            L.module_rail.x + rpad,
            tab_y0 + static_cast<float>(i) * (tab_h + 8.f * s),
            L.module_rail.w - rpad * 2.f,
            tab_h,
        };
    }
    const float res_rail_y = tab_y0 + static_cast<float>(kLogosSubTabCount) * (tab_h + 8.f * s) + 12.f * s;
    const float res_rail_h = (std::max)(64.f * s, L.module_rail.y + L.module_rail.h - res_rail_y - rpad);
    L.reserved_rail_card = {L.module_rail.x + rpad, res_rail_y, L.module_rail.w - rpad * 2.f, res_rail_h};

    // 3. Gold subtab: compact single-row telemetry + compact Trainer GP row + reserved extension card below
    const float tele_h = (compact ? 48.f : 56.f) * s;
    const auto top_split = shell::split_two_col({L.body.x, L.body.y, L.body.w, tele_h}, 0.54f, (compact ? 10.f : 12.f) * s);
    L.live_card = top_split.left;
    L.disk_card = top_split.right;

    const float ed_y = L.body.y + tele_h + (compact ? 10.f : 12.f) * s;
    const float ed_h = (compact ? 236.f : 268.f) * s;
    L.editor_card = {L.body.x, ed_y, L.body.w, (std::min)(ed_h, (std::max)(170.f * s, L.body.y + L.body.h - ed_y))};

    const float pad = (compact ? 14.f : 18.f) * s;
    const float inner_w = L.editor_card.w - pad * 2.f;

    // Quick trainer preset row (+100k, +1M, +10M, Max 999M, Reset)
    const float p_gap = 8.f * s;
    const float p_w = (inner_w - 4.f * p_gap) / 5.f;
    const float p_h = (compact ? 28.f : 32.f) * s;
    const float p_y = L.editor_card.y + (compact ? 42.f : 48.f) * s;
    for (int i = 0; i < 5; ++i) {
        L.gold_preset_btns[static_cast<size_t>(i)] = {L.editor_card.x + pad + static_cast<float>(i) * (p_w + p_gap),
                                                      p_y, p_w, p_h};
    }

    // Compact 9-digit stepper row
    const float d_gap = 6.f * s;
    const float d_w = (inner_w - 8.f * d_gap) / 9.f;
    const float d_h = (compact ? 44.f : 52.f) * s;
    const float d_y = p_y + p_h + (compact ? 10.f : 12.f) * s;
    for (int i = 0; i < 9; ++i) {
        L.digit_boxes[static_cast<size_t>(i)] = {L.editor_card.x + pad + static_cast<float>(i) * (d_w + d_gap), d_y,
                                                 d_w, d_h};
    }

    // 6 control buttons below status line
    const float b_gap = 8.f * s;
    const float b_w = (inner_w - 5.f * b_gap) / 6.f;
    const float b_h = (compact ? 32.f : 36.f) * s;
    const float b_y = d_y + d_h + (compact ? 36.f : 42.f) * s;
    for (int i = 0; i < 6; ++i) {
        L.gold_btns[static_cast<size_t>(i)] = {L.editor_card.x + pad + static_cast<float>(i) * (b_w + b_gap), b_y, b_w,
                                               b_h};
    }

    // Reserved space below Gold card for future same-group trainer entries (Ether Crystals, Bonus EXP, etc.)
    const float gres_y = L.editor_card.y + L.editor_card.h + (compact ? 10.f : 12.f) * s;
    const float gres_h = (std::max)(48.f * s, L.body.y + L.body.h - gres_y);
    L.gold_reserved_card = {L.body.x, gres_y, L.body.w, gres_h};

    // 4. Stacks subtab: compact Category + Search toolbar + two-column high-density list & editor
    const float stb_h = (compact ? 32.f : 36.f) * s;
    L.stack_toolbar = {L.body.x, L.body.y, L.body.w, stb_h};
    const float scat_w = (compact ? 132.f : 152.f) * s;
    const float sclr_w = (compact ? 54.f : 64.f) * s;
    const float sgap = 8.f * s;
    L.stack_cat_pill = {L.body.x, L.body.y, scat_w, stb_h};
    L.stack_search_box = {L.body.x + scat_w + sgap, L.body.y,
                          (std::max)(120.f * s, L.body.w - scat_w - sclr_w - sgap * 2.f), stb_h};
    L.stack_clear_btn = {L.stack_search_box.x + L.stack_search_box.w + sgap, L.body.y, sclr_w, stb_h};

    const float st_y = L.body.y + stb_h + (compact ? 8.f : 10.f) * s;
    const float st_h = (std::max)(120.f * s, L.body.y + L.body.h - st_y);
    const auto st_split = shell::split_two_col({L.body.x, st_y, L.body.w, st_h}, 0.54f, (compact ? 12.f : 16.f) * s);
    L.stacks_left = st_split.left;
    L.stacks_right = st_split.right;

    const float spad = (compact ? 12.f : 16.f) * s;
    const float shdr = (compact ? 30.f : 34.f) * s;
    L.stacks_list = shell::compute_list_metrics(
        {L.stacks_left.x + spad, L.stacks_left.y + spad + shdr, L.stacks_left.w - spad * 2.f,
         (std::max)(80.f * s, L.stacks_left.h - spad * 2.f - shdr)},
        (compact ? 38.f : 44.f) * s, 4.f * s);

    const float rw = L.stacks_right.w - spad * 2.f;
    const float bh = (compact ? 32.f : 36.f) * s;
    const float r3_y = L.stacks_right.y + L.stacks_right.h - spad - bh;
    const float r2_y = r3_y - bh - 8.f * s;
    const float r1_y = r2_y - bh - 8.f * s;
    const float third = (rw - 16.f * s) / 3.f;
    const float half = (rw - 8.f * s) * 0.5f;

    L.minus_btn         = {L.stacks_right.x + spad, r1_y, third, bh};
    L.step_btn          = {L.minus_btn.x + third + 8.f * s, r1_y, third, bh};
    L.plus_btn          = {L.step_btn.x + third + 8.f * s, r1_y, third, bh};
    L.fill_cap_btn      = {L.stacks_right.x + spad, r2_y, half, bh};
    L.override_cap_btn  = {L.stacks_right.x + spad + half + 8.f * s, r2_y, half, bh};
    L.stack_confirm_btn = {L.stacks_right.x + spad, r3_y, half, bh};
    L.stack_undo_btn    = {L.stacks_right.x + spad + half + 8.f * s, r3_y, half, bh};
    return L;
}

// ---------------------------------------------------------------------------
// Stack Edit State Machine (with Over-Cap Guard & Single-Step Undo)
// ---------------------------------------------------------------------------

enum class StackEditPhase : uint8_t {
    Browse = 0,
    Review = 1,
    Pending = 2,
};

struct StackEditCommand {
    enum class Kind : uint8_t { None, Consumed, SubmitPlan, SubmitUndo };
    Kind kind = Kind::None;
    ::alvis::bag::Plan plan{};
};

class LogosController {
public:
    static constexpr double kStackConfirmTimeoutSec = 20.0;
    static constexpr uint32_t kOverCapMax = 999u;

    // Edit boundary is ALWAYS OFF by default!
    bool edits_unlocked() const { return edits_unlocked_; }
    LogosSubTab subtab() const { return subtab_; }
    StackEditPhase stack_phase() const { return stack_phase_; }
    bool is_modal() const { return stack_phase_ != StackEditPhase::Browse; }
    const std::vector<uint32_t>& stack_rows() const { return stack_rows_; }
    int selected_stack_row() const { return selected_row_; }
    int scroll_top() const { return scroll_top_; }
    uint32_t target_qty() const { return target_qty_; }
    int step_index() const { return step_idx_; }
    bool override_cap() const { return override_cap_; }
    bool reverting_stack() const { return reverting_; }
    const ::alvis::bag::Plan& staged_stack_plan() const { return staged_plan_; }
    const ::alvis::bag::Plan& undo_stack_plan() const { return undo_plan_; }
    bool has_stack_undo() const { return !undo_plan_.lines.empty(); }
    int stack_cat_index() const { return stack_cat_idx_; }
    uint32_t stack_cat_code() const { return kStackCategories[static_cast<size_t>(stack_cat_idx_)].code; }
    const std::string& stack_search_text() const { return stack_search_; }
    bool stack_search_typing() const { return stack_search_typing_; }
    const std::string& notice(bool en) const { return en ? notice_en_ : notice_zh_; }
    bool notice_warn() const { return notice_warn_; }

    void set_stack_search_typing(bool on) { stack_search_typing_ = on; }

    void set_stack_search_text(std::string text) {
        stack_search_ = std::move(text);
        selected_row_ = 0;
        scroll_top_ = 0;
    }

    bool apply_stack_search_keys(const std::string& keys) {
        if (keys.empty()) return false;
        for (char ch : keys) {
            if (ch == '\b') {
                if (!stack_search_.empty()) {
                    size_t n = stack_search_.size() - 1;
                    while (n > 0 && (static_cast<uint8_t>(stack_search_[n]) & 0xC0u) == 0x80u) --n;
                    stack_search_.resize(n);
                }
            } else if (static_cast<unsigned char>(ch) >= 0x20u && stack_search_.size() < 64) {
                stack_search_.push_back(ch);
            }
        }
        selected_row_ = 0;
        scroll_top_ = 0;
        return true;
    }

    void cycle_stack_category(int step = 1) {
        const int n = static_cast<int>(kStackCategories.size());
        stack_cat_idx_ = ((stack_cat_idx_ + step) % n + n) % n;
        selected_row_ = 0;
        scroll_top_ = 0;
    }

    static uint32_t step_amount(int idx) { return idx == 0 ? 1u : idx == 1 ? 10u : 100u; }

    uint32_t selected_item_id() const {
        return (selected_row_ >= 0 && selected_row_ < static_cast<int>(stack_rows_.size()))
                   ? stack_rows_[static_cast<size_t>(selected_row_)]
                   : 0u;
    }

    double remaining_stack_confirm_sec(double now_sec) const {
        if (stack_phase_ != StackEditPhase::Review) return 0.0;
        return (std::max)(0.0, expires_at_sec_ - now_sec);
    }

    void set_notice(std::string zh, std::string en, bool warn = false) {
        notice_zh_ = std::move(zh);
        notice_en_ = std::move(en);
        notice_warn_ = warn;
    }

    void set_subtab(LogosSubTab t) {
        if (subtab_ != t) {
            cancel_stack_review();
            subtab_ = t;
        }
    }

    // Explicit edit boundary toggle: turning OFF immediately cancels drafts, over-cap & undo!
    void set_edits_unlocked(bool unlocked) {
        edits_unlocked_ = unlocked;
        if (!unlocked) {
            cancel_stack_review();
            undo_plan_ = {};
            override_cap_ = false;
            set_notice("Logos 修改边界已关闭（当前为只读浏览模式）", "Logos edit boundary locked (read-only).", false);
        } else {
            set_notice("Logos 修改边界已开启 · 写入前自动滚动备份磁盘存档",
                       "Logos edit boundary unlocked · Rolling disk backup runs before any write.", true);
        }
    }

    static bool is_stack_editable(const ::alvis::bag::Item& item, const ::alvis::bag::Stock& st) {
        return item.stack && !item.gear && !st.equipped && st.copies <= 1;
    }

    void rebuild_stack_rows(const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                            bool english, int visible_rows) {
        const uint32_t prev = selected_item_id();
        const uint32_t want_cat = stack_cat_code();
        const std::string needle = ::alvis::bag::fold(stack_search_);
        stack_rows_.clear();
        for (const auto& [id, item] : catalog) {
            const auto& st = ::alvis::bag::lookup(stock, id);
            if (!is_stack_editable(item, st)) continue;
            if (want_cat && item.category != want_cat) continue;
            if (!needle.empty()) {
                const bool match_kw = !item.keywords.empty() && item.keywords.find(needle) != std::string::npos;
                const bool match_nm = ::alvis::bag::fold(item.name.cn).find(needle) != std::string::npos ||
                                      ::alvis::bag::fold(item.name.en).find(needle) != std::string::npos;
                if (!match_kw && !match_nm) continue;
            }
            stack_rows_.push_back(id);
        }
        std::stable_sort(stack_rows_.begin(), stack_rows_.end(), [&](uint32_t a, uint32_t b) {
            const auto ca = ::alvis::bag::lookup(stock, a).count;
            const auto cb = ::alvis::bag::lookup(stock, b).count;
            if ((ca > 0) != (cb > 0)) return ca > 0;
            return ::alvis::bag::compare_name(catalog.at(a), catalog.at(b), english) < 0;
        });
        if (stack_rows_.empty()) {
            selected_row_ = 0;
            scroll_top_ = 0;
            target_qty_ = 0;
            return;
        }
        auto it = prev ? std::find(stack_rows_.begin(), stack_rows_.end(), prev) : stack_rows_.end();
        selected_row_ = (it != stack_rows_.end()) ? static_cast<int>(it - stack_rows_.begin())
                                                  : std::clamp(selected_row_, 0, static_cast<int>(stack_rows_.size()) - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_row_, scroll_top_, (std::max)(1, visible_rows),
                                                      static_cast<int>(stack_rows_.size()));
        if (stack_phase_ == StackEditPhase::Browse && prev != selected_item_id()) {
            sync_target_to_selected(stock);
        }
    }

    void select_stack_row(int idx, int visible_rows, const ::alvis::bag::Holdings& stock) {
        if (stack_rows_.empty()) {
            selected_row_ = 0;
            scroll_top_ = 0;
            target_qty_ = 0;
            return;
        }
        const int next = std::clamp(idx, 0, static_cast<int>(stack_rows_.size()) - 1);
        if (next != selected_row_) {
            cancel_stack_review();
            selected_row_ = next;
            sync_target_to_selected(stock);
        }
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_row_, scroll_top_, (std::max)(1, visible_rows),
                                                      static_cast<int>(stack_rows_.size()));
    }

    void sync_target_to_selected(const ::alvis::bag::Holdings& stock) {
        const uint32_t id = selected_item_id();
        target_qty_ = id ? ::alvis::bag::lookup(stock, id).count : 0u;
        override_cap_ = false;
    }

    void cycle_step() { step_idx_ = (step_idx_ + 1) % 3; }

    // Effective upper bound obeying Over-Cap Guard:
    //   - Default: strictly clamped to native_cap.
    //   - Explicit override_cap_ allows up to 999 ONLY when currently owned (before > 0).
    uint32_t effective_limit(uint32_t before, uint32_t native_cap) const {
        if (!native_cap) return 0u;
        if (override_cap_ && before > 0u) return (std::max)(native_cap, kOverCapMax);
        return native_cap;
    }

    bool toggle_override_cap(uint32_t before, uint32_t native_cap) {
        if (!edits_unlocked_) {
            set_notice("请先显式开启 Logos 修改边界", "Unlock Logos edit boundary first.", true);
            return false;
        }
        if (!override_cap_ && before == 0u) {
            set_notice("超限护栏：当前未持有（0 件）的物品不可超限，仅支持按原生上限新增",
                       "Over-cap guard: unowned items (qty 0) cannot exceed native cap.", true);
            return false;
        }
        override_cap_ = !override_cap_;
        const uint32_t lim = effective_limit(before, native_cap);
        if (lim && target_qty_ > lim) target_qty_ = lim;
        set_notice(override_cap_ ? "已开启超限放行（上限 999，风险自担）" : "已恢复原生堆叠上限护栏",
                   override_cap_ ? "Over-cap enabled (up to 999 for owned stacks)." : "Native stack cap guard active.",
                   override_cap_);
        return true;
    }

    bool adjust_target(int delta_steps, uint32_t before, uint32_t native_cap) {
        if (!edits_unlocked_) {
            set_notice("Logos 修改边界已关闭，请先开启", "Logos edit boundary is locked.", true);
            return false;
        }
        const uint32_t lim = effective_limit(before, native_cap);
        if (!lim) {
            set_notice("尚未读取到该物品的原生堆叠上限", "Native stack cap unavailable.", true);
            return false;
        }
        const int64_t step = static_cast<int64_t>(step_amount(step_idx_)) * static_cast<int64_t>(delta_steps);
        const int64_t raw = static_cast<int64_t>(target_qty_) + step;
        if (raw > static_cast<int64_t>(lim)) {
            target_qty_ = lim;
            if (!override_cap_) {
                set_notice("已触及原生堆叠上限 (" + std::to_string(native_cap) + ")；如需突破请显式开启超限护栏",
                           "Clamped at native cap (" + std::to_string(native_cap) + "). Toggle Over-Cap to exceed.",
                           true);
            }
            return true;
        }
        target_qty_ = static_cast<uint32_t>((std::max<int64_t>)(0, raw));
        notice_zh_.clear();
        notice_en_.clear();
        return true;
    }

    bool fill_to_native_cap(uint32_t native_cap) {
        if (!edits_unlocked_) {
            set_notice("Logos 修改边界已关闭，请先开启", "Logos edit boundary is locked.", true);
            return false;
        }
        if (!native_cap) return false;
        target_qty_ = native_cap;
        override_cap_ = false;
        return true;
    }

    bool stage_stack_preview(uint64_t epoch, bool ready, const ::alvis::bag::Catalog& catalog,
                             const ::alvis::bag::Holdings& stock, uint32_t native_cap, double now_sec) {
        if (!edits_unlocked_) {
            set_notice("Logos 修改边界已关闭，禁止预览或写入", "Logos edit boundary is locked.", true);
            return false;
        }
        if (!ready || !epoch) {
            set_notice("需要本篇大地图实时就绪状态", "Requires live base-game field ready.", true);
            return false;
        }
        const uint32_t id = selected_item_id();
        if (!id || !catalog.contains(id)) return false;
        const auto& item = catalog.at(id);
        const auto& st = ::alvis::bag::lookup(stock, id);
        if (!is_stack_editable(item, st)) {
            set_notice("该物品不在可堆叠安全白名单内", "Item is protected / not stack-editable.", true);
            return false;
        }
        const uint32_t lim = effective_limit(st.count, native_cap);
        if (!lim || target_qty_ > lim) {
            set_notice("超限护栏拦截：目标数量超过允许上限 (" + std::to_string(lim) + ")",
                       "Over-cap guard blocked: target exceeds allowed limit (" + std::to_string(lim) + ").", true);
            return false;
        }
        if (target_qty_ == st.count) {
            set_notice("目标数量与当前持有数量一致，无需写入", "Target equals current quantity.", false);
            return false;
        }
        ::alvis::bag::Plan p{::alvis::Title::XC2, epoch, {{id, st.count, target_qty_, lim}},
                             override_cap_ && st.count > 0u};
        if (!p.valid(::alvis::Title::XC2, epoch, stock)) {
            set_notice("计划校验未通过（库存可能已变化）", "Plan validation failed.", true);
            return false;
        }
        staged_plan_ = std::move(p);
        reverting_ = false;
        expires_at_sec_ = now_sec + kStackConfirmTimeoutSec;
        stack_phase_ = StackEditPhase::Review;
        notice_zh_.clear();
        notice_en_.clear();
        return true;
    }

    bool stage_stack_undo(uint64_t epoch, bool ready, const ::alvis::bag::Holdings& stock, double now_sec) {
        if (!edits_unlocked_) {
            set_notice("Logos 修改边界已关闭", "Logos edit boundary is locked.", true);
            return false;
        }
        if (!ready || !epoch || undo_plan_.lines.empty() || !undo_plan_.valid(::alvis::Title::XC2, epoch, stock)) {
            undo_plan_ = {};
            set_notice("暂无可撤销的堆叠修改记录（库存或地图变化后自动失效）",
                       "No valid stack edit to undo (clears on stock or map change).", true);
            return false;
        }
        staged_plan_ = undo_plan_;
        reverting_ = true;
        expires_at_sec_ = now_sec + kStackConfirmTimeoutSec;
        stack_phase_ = StackEditPhase::Review;
        return true;
    }

    StackEditCommand confirm_stack_plan(uint64_t epoch, bool ready, const ::alvis::bag::Holdings& stock,
                                        double now_sec) {
        if (stack_phase_ != StackEditPhase::Review) return {StackEditCommand::Kind::None, {}};
        if (!edits_unlocked_ || !ready || !epoch || now_sec > expires_at_sec_ ||
            !staged_plan_.valid(::alvis::Title::XC2, epoch, stock)) {
            cancel_stack_review();
            set_notice("状态已变化或 20 秒确认超时，未写入", "State changed or 20s confirmation expired.", true);
            return {StackEditCommand::Kind::Consumed, {}};
        }
        StackEditCommand cmd{};
        cmd.kind = reverting_ ? StackEditCommand::Kind::SubmitUndo : StackEditCommand::Kind::SubmitPlan;
        cmd.plan = staged_plan_;
        stack_phase_ = StackEditPhase::Pending;
        return cmd;
    }

    void note_stack_result(bool applied, bool was_undo, const ::alvis::bag::Plan& executed_plan) {
        stack_phase_ = StackEditPhase::Browse;
        staged_plan_ = {};
        if (applied && !was_undo) {
            undo_plan_ = executed_plan;
            undo_plan_.override_cap = true;
            for (auto& l : undo_plan_.lines) {
                std::swap(l.before, l.after);
                l.limit = 1023u;
            }
            set_notice("堆叠数量已修改并回读确认 · 本页保留单步撤销", "Stack updated & verified · Single-step undo ready.",
                       false);
        } else if (applied && was_undo) {
            undo_plan_ = {};
            set_notice("已单步撤销上一次堆叠修改", "Undid last stack edit.", false);
        } else {
            undo_plan_ = {};
            set_notice("写入未通过回读或已取消，请核对背包", "Stack edit failed or cancelled; check bag.", true);
        }
        reverting_ = false;
    }

    void sync_live(uint64_t epoch, bool ready, bool pending_in_bridge, const ::alvis::bag::Holdings& stock,
                   double now_sec) {
        if (!edits_unlocked_) {
            cancel_stack_review();
            undo_plan_ = {};
            return;
        }
        if (!undo_plan_.lines.empty() && !undo_plan_.valid(::alvis::Title::XC2, epoch, stock)) {
            undo_plan_ = {};
        }
        if (stack_phase_ == StackEditPhase::Pending && !pending_in_bridge) {
            stack_phase_ = StackEditPhase::Browse;
            staged_plan_ = {};
        }
        if (stack_phase_ == StackEditPhase::Review &&
            (!ready || !epoch || now_sec > expires_at_sec_ || !staged_plan_.valid(::alvis::Title::XC2, epoch, stock))) {
            cancel_stack_review();
            set_notice("库存变动或 20 秒确认超时，已自动取消", "Stock changed or 20s confirmation expired.", true);
        }
    }

    void cancel_stack_review() {
        stack_phase_ = StackEditPhase::Browse;
        staged_plan_ = {};
        reverting_ = false;
        expires_at_sec_ = 0.0;
    }

    void on_leave_section() {
        stack_search_typing_ = false;
        cancel_stack_review();
        undo_plan_ = {};
    }

private:
    bool edits_unlocked_ = false;  // STRICT DEFAULT: OFF
    LogosSubTab subtab_ = LogosSubTab::Gold;
    StackEditPhase stack_phase_ = StackEditPhase::Browse;
    int stack_cat_idx_ = 0;
    std::string stack_search_;
    bool stack_search_typing_ = false;
    std::vector<uint32_t> stack_rows_;
    int selected_row_ = 0;
    int scroll_top_ = 0;
    uint32_t target_qty_ = 0;
    int step_idx_ = 0;
    bool override_cap_ = false;
    bool reverting_ = false;
    double expires_at_sec_ = 0.0;
    ::alvis::bag::Plan staged_plan_{};
    ::alvis::bag::Plan undo_plan_{};
    std::string notice_zh_;
    std::string notice_en_;
    bool notice_warn_ = false;
};

}  // namespace xc2::alvis::logos_ui
