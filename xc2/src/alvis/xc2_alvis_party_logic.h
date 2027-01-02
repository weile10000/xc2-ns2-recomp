// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-3A Party Management swap controller and read-only impact comparison.
// Reuses formation::Plan, comparison::project, synergy::analyze, and field::analyze.
// Guarantees: 1<->4 leader projection, cancel & 20s timeout never write, duplicate confirm submits strictly once.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/xc2_alvis_shell_logic.h"
#include "ui/xc2_party_comparison.h"
#include "xc2_party_formation.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace xc2::alvis::party_ui {

using Rect2D = shell::Rect2D;

enum class SwapPhase : int {
    Browse = 0,
    SelectTarget = 1,
    Review = 2,
    Pending = 3,
};

enum class SwapCommandKind : int {
    None = 0,
    Consumed = 1,
    SubmitPlan = 2,
};

struct SwapCommand {
    SwapCommandKind kind = SwapCommandKind::None;
    formation::Plan plan{};
};

struct PartyLiveGate {
    bool in_game = false;
    bool is_torna = false;
    bool menu_open = false;
    uint64_t epoch = 0;
    formation::Roster roster{};

    bool editable() const {
        return in_game && !is_torna && !menu_open && epoch != 0 && roster.editable();
    }
};

struct PartyImpactSummary {
    bool available = false;
    bool partial_data = false;
    bool db_loaded = false;
    unsigned chain_before = 0, chain_after = 0;      // out of 4
    unsigned elements_before = 0, elements_after = 0; // out of 8
    unsigned routes_before = 0, routes_after = 0;    // out of 25 (or db.blade_routes.size())
    unsigned routes_total = 25;
    unsigned field_before = 0, field_after = 0;      // cumulative passed check rows
    unsigned field_total = 663;
    std::array<int, 9> element_delta{};              // +1 gained, -1 lost, 0 unchanged (1..8)
    std::array<int, 4> combo_stage_delta{};          // +1 newly covered, -1 lost coverage (0..3)
    std::vector<std::string> detail_lines_zh;
    std::vector<std::string> detail_lines_en;
};

inline const char* element_label(uint8_t atr, bool en) {
    switch (atr) {
        case 1: return en ? "Fire" : "火";
        case 2: return en ? "Water" : "水";
        case 3: return en ? "Wind" : "风";
        case 4: return en ? "Earth" : "地";
        case 5: return en ? "Electric" : "雷";
        case 6: return en ? "Ice" : "冰";
        case 7: return en ? "Light" : "光";
        case 8: return en ? "Dark" : "暗";
        default: return "?";
    }
}

inline const char* combo_stage_label(int stage, bool en) {
    switch (stage) {
        case 0: return en ? "Break" : "破防";
        case 1: return en ? "Topple" : "倒地";
        case 2: return en ? "Launch" : "浮空";
        case 3: return en ? "Smash" : "猛击";
        default: return "?";
    }
}

inline PartyImpactSummary compute_party_impact(const guide::world::Index* db,
                                               const codex::LiveProgressSnapshot& live,
                                               const formation::Plan& plan) {
    PartyImpactSummary out{};
    codex::LiveProgressSnapshot next{};
    if (!guide::comparison::project(live, plan, next)) {
        return out;
    }
    out.available = true;
    if (!db || db->blade_routes.empty()) {
        out.db_loaded = false;
        out.partial_data = true;
        return out;
    }
    out.db_loaded = true;
    const auto a = guide::synergy::analyze(*db, live);
    const auto b = guide::synergy::analyze(*db, next);
    const auto fa = guide::field::analyze(*db, live);
    const auto fb = guide::field::analyze(*db, next);

    auto count_el = [](const auto& r) -> unsigned {
        unsigned n = 0;
        for (size_t i = 1; i <= 8; ++i) if (r.elements[i]) ++n;
        return n;
    };

    out.chain_before = a.chain_depth;
    out.chain_after = b.chain_depth;
    out.elements_before = count_el(a);
    out.elements_after = count_el(b);
    out.routes_before = static_cast<unsigned>(a.routes.size());
    out.routes_after = static_cast<unsigned>(b.routes.size());
    out.routes_total = static_cast<unsigned>(db->blade_routes.size());
    out.field_before = fa.passed;
    out.field_after = fb.passed;
    out.field_total = static_cast<unsigned>(db->field_checks.size());
    out.partial_data = a.incomplete || b.incomplete || a.unknown_arts || b.unknown_arts || fa.uncertain || fb.uncertain;

    for (uint8_t i = 1; i <= 8; ++i) {
        if (a.elements[i] != b.elements[i]) {
            out.element_delta[i] = b.elements[i] ? 1 : -1;
            const std::string sign = b.elements[i] ? "+ " : "- ";
            out.detail_lines_zh.push_back(sign + std::string(element_label(i, false)) + "属性");
            out.detail_lines_en.push_back(sign + std::string(element_label(i, true)));
        }
    }
    for (int i = 0; i < 4; ++i) {
        const bool had = !a.equipped[static_cast<size_t>(i)].empty();
        const bool has = !b.equipped[static_cast<size_t>(i)].empty();
        if (had != has) {
            out.combo_stage_delta[static_cast<size_t>(i)] = has ? 1 : -1;
            const std::string sign = has ? "+ " : "- ";
            out.detail_lines_zh.push_back(sign + std::string(combo_stage_label(i, false)) + "武技覆盖");
            out.detail_lines_en.push_back(sign + std::string(combo_stage_label(i, true)) + " coverage");
        }
    }
    return out;
}

inline const char* result_message(formation::Result r, bool en) {
    switch (r) {
        case formation::Result::Applied:
            return en ? "Party, leader and Blades verified." : "已核对阵容、队长及异刃配置。";
        case formation::Result::Pending:
            return en ? "Waiting for native party update..." : "正在等待原生编成完成…";
        case formation::Result::Mismatch:
            return en ? "Unverified readback. Inspect native menu before retrying."
                      : "回读未能完全核实，请先检查原生编成菜单。";
        case formation::Result::NoBackup:
            return en ? "Disk save backup failed. No changes applied." : "磁盘存档备份失败，未提交修改。";
        case formation::Result::Refused:
            return en ? "State changed or preview expired. Select again." : "状态已变化或预览已过期，请重新选择。";
        case formation::Result::Busy:
            return en ? "Field or async task busy. Try again shortly." : "当前场景或原生任务忙，请稍后再试。";
        case formation::Result::Locked:
            return en ? "Leader cannot be changed at this story point." : "当前剧情阶段锁定队长，暂不能更换。";
        case formation::Result::MenuOpen:
            return en ? "Close the native game menu and return to the field." : "请先退出原生菜单并回到自由探索场景。";
        case formation::Result::PositionUnverified:
            return en ? "Applied. Please verify character position on field." : "编成已生效，请核对角色现场位置。";
        case formation::Result::NoPosition:
            return en ? "Could not locate active player position. No changes." : "无法定位操控角色位置，未提交修改。";
        default:
            return "";
    }
}

struct ReviewButtons {
    Rect2D apply_btn{};
    Rect2D cancel_btn{};
};

inline ReviewButtons compute_review_buttons(const Rect2D& right_card, float sc, bool compact) {
    const float pad = (compact ? 14.f : 20.f) * sc;
    const float gap = 12.f * sc;
    const float btn_h = (compact ? 38.f : 44.f) * sc;
    const float btn_w = (std::max)(80.f * sc, (right_card.w - pad * 2.f - gap) * 0.5f);
    const float y = right_card.y + right_card.h - btn_h - pad;
    return {
        {right_card.x + pad, y, btn_w, btn_h},
        {right_card.x + pad + btn_w + gap, y, btn_w, btn_h},
    };
}

enum class RosterItemKind : int {
    ActiveMember = 0,   // Occupied active slot 0..2
    ActiveEmpty = 1,    // Empty active slot 0..2 (fixed 3-slot active zone)
    ReserveMember = 2,  // Occupied reserve slot 3..9
    ReserveDrop = 3,    // Virtual "+ Move to Reserve" target row shown only while SelectTarget has an active source & active > 1
};

struct RosterDisplayItem {
    RosterItemKind kind = RosterItemKind::ActiveMember;
    int roster_slot = -1;  // 0..2 active, 3..9 reserve, or reserve tail slot for ReserveDrop
    int vm_row_index = -1; // Index into PartyViewModel::rows when occupied, else -1
    Rect2D rect{};
};

struct PartyRosterLayout {
    Rect2D active_header{};
    float divider_y = 0.f;
    Rect2D reserve_header{};
    Rect2D reserve_empty_rect{};
    std::vector<RosterDisplayItem> items;
    int active_item_count = 0;
    int reserve_start_index = 0;

    int hit_item(float px, float py) const {
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            if (ui::logic::point_in_rect(px, py, items[static_cast<size_t>(i)].rect)) return i;
        }
        return -1;
    }
};

class PartySwapController {
public:
    static constexpr double kReviewTimeoutSec = 20.0;

    SwapPhase phase() const { return phase_; }
    int source_slot() const { return source_slot_; }
    bool source_is_empty_active() const { return source_was_empty_active_; }
    const std::optional<formation::Plan>& staged_plan() const { return plan_; }
    formation::Result last_result() const { return result_; }
    double expires_at_sec() const { return expires_at_sec_; }
    uint64_t submit_count() const { return submit_count_; }

    int remaining_seconds(double now_sec) const {
        if (phase_ != SwapPhase::Review || !plan_) return 0;
        const double rem = expires_at_sec_ - now_sec;
        return rem > 0.0 ? static_cast<int>(std::ceil(rem)) : 0;
    }

    bool has_active_operation() const { return phase_ != SwapPhase::Browse; }
    bool is_pending() const { return phase_ == SwapPhase::Pending; }

    void clear_result_banner() {
        if (phase_ == SwapPhase::Browse && result_ != formation::Result::Pending) {
            result_ = formation::Result::Idle;
        }
    }

    // Called on section change or Hub close. Never drops in-flight Pending tracking,
    // but always discards stale SelectTarget / Review plans so stale confirmations never leak.
    void on_leave_page() {
        if (phase_ == SwapPhase::SelectTarget || phase_ == SwapPhase::Review) {
            plan_.reset();
            source_slot_ = -1;
            source_was_empty_active_ = false;
            expires_at_sec_ = 0.0;
            phase_ = SwapPhase::Browse;
        }
    }

    int active_count(const PartyLiveGate& gate) const {
        int n = 0;
        for (int i = 0; i < 3; ++i) {
            if (gate.roster.members[static_cast<size_t>(i)] != 0u) ++n;
        }
        return n;
    }

    int reserve_count(const PartyLiveGate& gate) const {
        int n = 0;
        for (int i = 3; i < static_cast<int>(gate.roster.members.size()); ++i) {
            if (gate.roster.members[static_cast<size_t>(i)] != 0u) ++n;
        }
        return n;
    }

    int total_members(const PartyLiveGate& gate) const {
        return active_count(gate) + reserve_count(gate);
    }

    int reserve_tail_slot(const PartyLiveGate& gate) const {
        for (int i = 3; i < static_cast<int>(gate.roster.members.size()); ++i) {
            if (gate.roster.members[static_cast<size_t>(i)] == 0u) return i;
        }
        return -1;
    }

    bool show_reserve_drop_target(const PartyLiveGate& gate) const {
        if (phase_ != SwapPhase::SelectTarget || source_was_empty_active_) return false;
        if (source_slot_ < 0 || source_slot_ >= 3) return false;
        if (!gate.editable() || !gate.roster.members[static_cast<size_t>(source_slot_)]) return false;
        const int tail = reserve_tail_slot(gate);
        if (active_count(gate) <= 1 || tail < 3) return false;
        const formation::Plan probe{gate.epoch, gate.roster, static_cast<unsigned>(source_slot_),
                                    static_cast<unsigned>(tail)};
        return probe.valid();
    }

    // Syncs native result and invalidates staged plans when live epoch, roster, menu, or 20s deadline drifts.
    // Returns true if an active SelectTarget or Review was invalidated on this tick.
    bool sync_live(const PartyLiveGate& gate, formation::Result native_result, double now_sec) {
        if (phase_ == SwapPhase::Pending) {
            if (native_result != formation::Result::Pending && native_result != formation::Result::Idle) {
                result_ = native_result;
                phase_ = SwapPhase::Browse;
                source_slot_ = -1;
                source_was_empty_active_ = false;
                plan_.reset();
                expires_at_sec_ = 0.0;
            }
            return false;
        }

        if (!gate.menu_open && result_ == formation::Result::MenuOpen) {
            result_ = formation::Result::Idle;
        }

        if (phase_ == SwapPhase::SelectTarget) {
            const bool slot_in_range =
                source_slot_ >= 0 && source_slot_ < static_cast<int>(gate.roster.members.size());
            const bool slot_ok =
                slot_in_range &&
                (source_was_empty_active_
                     ? (source_slot_ < 3 && gate.roster.members[static_cast<size_t>(source_slot_)] == 0u &&
                        reserve_count(gate) > 0)
                     : (gate.roster.members[static_cast<size_t>(source_slot_)] != 0u));
            if (!gate.editable() || !slot_ok || gate.epoch != source_epoch_ || gate.roster != source_roster_ ||
                now_sec >= expires_at_sec_) {
                source_slot_ = -1;
                source_was_empty_active_ = false;
                phase_ = SwapPhase::Browse;
                result_ = formation::Result::Refused;
                return true;
            }
            return false;
        }

        if (phase_ == SwapPhase::Review) {
            if (!plan_ || !gate.editable() || plan_->epoch != gate.epoch ||
                plan_->before != gate.roster || now_sec >= expires_at_sec_) {
                plan_.reset();
                source_slot_ = -1;
                source_was_empty_active_ = false;
                expires_at_sec_ = 0.0;
                phase_ = SwapPhase::Browse;
                result_ = formation::Result::Refused;
                return true;
            }
        }
        return false;
    }

    bool stage_join_active(int reserve_slot, const PartyLiveGate& gate, double now_sec) {
        const int act = active_count(gate);
        if (reserve_slot < 3 || act >= 3) {
            result_ = formation::Result::Refused;
            return false;
        }
        return stage_swap(reserve_slot, act, gate, now_sec);
    }

    bool stage_move_reserve(int active_slot, const PartyLiveGate& gate, double now_sec) {
        const int act = active_count(gate);
        const int tail = reserve_tail_slot(gate);
        if (active_slot < 0 || active_slot >= 3 || act <= 1 || tail < 3) {
            result_ = formation::Result::Refused;
            return false;
        }
        return stage_swap(active_slot, tail, gate, now_sec);
    }

    // Checks whether `from_slot` and `to_slot` (two occupied roster slots) can swap directly.
    bool can_pair(int from_slot, int to_slot, const PartyLiveGate& gate) const {
        if (!gate.editable()) return false;
        if (from_slot < 0 || to_slot < 0 || from_slot == to_slot) return false;
        if (from_slot >= static_cast<int>(gate.roster.members.size()) ||
            to_slot >= static_cast<int>(gate.roster.members.size()))
            return false;
        if (!gate.roster.members[static_cast<size_t>(from_slot)] ||
            !gate.roster.members[static_cast<size_t>(to_slot)])
            return false;
        const formation::Plan probe{gate.epoch, gate.roster, static_cast<unsigned>(from_slot),
                                    static_cast<unsigned>(to_slot)};
        return probe.valid();
    }

    // Checks whether the currently selected SelectTarget source can pair with `target`.
    bool can_pair_item(const RosterDisplayItem& target, const PartyLiveGate& gate) const {
        if (phase_ != SwapPhase::SelectTarget || !gate.editable() || source_slot_ < 0) return false;
        if (source_was_empty_active_) {
            // Started on an empty active slot -> can pull any occupied reserve member into the first free active slot.
            if (target.kind != RosterItemKind::ReserveMember || target.roster_slot < 3) return false;
            const int act = active_count(gate);
            if (act >= 3) return false;
            const formation::Plan probe{gate.epoch, gate.roster, static_cast<unsigned>(target.roster_slot),
                                        static_cast<unsigned>(act)};
            return probe.valid();
        }
        const bool src_active = (source_slot_ < 3);
        if (target.kind == RosterItemKind::ReserveDrop) {
            return src_active && show_reserve_drop_target(gate);
        }
        if (target.kind == RosterItemKind::ActiveEmpty) {
            // Reserve member -> fill empty active slot (normalized to first free active slot).
            if (src_active) return false;
            const int act = active_count(gate);
            if (act >= 3) return false;
            const formation::Plan probe{gate.epoch, gate.roster, static_cast<unsigned>(source_slot_),
                                        static_cast<unsigned>(act)};
            return probe.valid();
        }
        // Occupied <-> Occupied (active<->active, active<->reserve, reserve<->reserve).
        return can_pair(source_slot_, target.roster_slot, gate);
    }

    bool start_select_target(int roster_slot, const PartyLiveGate& gate, double now_sec,
                             bool allow_empty_active = false) {
        if (phase_ == SwapPhase::Pending) return false;
        if (gate.menu_open) {
            result_ = formation::Result::MenuOpen;
            return false;
        }
        if (!gate.editable() || roster_slot < 0 ||
            roster_slot >= static_cast<int>(gate.roster.members.size())) {
            result_ = formation::Result::Refused;
            return false;
        }
        const bool occupied = (gate.roster.members[static_cast<size_t>(roster_slot)] != 0u);
        if (!occupied) {
            // Empty active slot: only enter SelectTarget when at least one reserve member can fill it.
            if (!allow_empty_active || roster_slot >= 3 || reserve_count(gate) <= 0) {
                result_ = formation::Result::Refused;
                return false;
            }
        } else {
            // Story-departure solo guardrail: when only 1 member exists in the entire party (1 active, 0 reserve),
            // there is no valid swap or move-to-reserve target; refuse cleanly instead of entering a dead state.
            if (total_members(gate) <= 1) {
                result_ = formation::Result::Refused;
                return false;
            }
        }
        source_slot_ = roster_slot;
        source_was_empty_active_ = !occupied;
        source_epoch_ = gate.epoch;
        source_roster_ = gate.roster;
        expires_at_sec_ = now_sec + kReviewTimeoutSec;
        plan_.reset();
        result_ = formation::Result::Idle;
        phase_ = SwapPhase::SelectTarget;
        return true;
    }

    bool stage_swap(int from_slot, int to_slot, const PartyLiveGate& gate, double now_sec) {
        if (phase_ == SwapPhase::Pending) return false;
        if (gate.menu_open) {
            result_ = formation::Result::MenuOpen;
            return false;
        }
        if (!gate.editable() || from_slot < 0 || to_slot < 0) {
            result_ = formation::Result::Refused;
            return false;
        }
        const formation::Plan candidate{gate.epoch, gate.roster, static_cast<unsigned>(from_slot),
                                        static_cast<unsigned>(to_slot)};
        if (!candidate.valid()) {
            source_slot_ = -1;
            source_was_empty_active_ = false;
            plan_.reset();
            phase_ = SwapPhase::Browse;
            result_ = candidate.locked() ? formation::Result::Locked : formation::Result::Refused;
            return false;
        }
        plan_ = candidate;
        source_slot_ = from_slot;
        source_was_empty_active_ = false;
        expires_at_sec_ = now_sec + kReviewTimeoutSec;
        result_ = formation::Result::Review;
        phase_ = SwapPhase::Review;
        return true;
    }

    // Handles Party-specific confirm / cancel / quick-reserve / promote-leader / review button clicks
    // against a partitioned RosterDisplayItem (ActiveMember, ActiveEmpty, ReserveMember, ReserveDrop).
    // Returns SubmitPlan AT MOST ONCE per confirmed Review; caller executes native submit_formation().
    SwapCommand handle_party_item_action(const shell::ShellInput& in, const PartyLiveGate& gate,
                                         const RosterDisplayItem* focused_item, const ReviewButtons& review_btns) {
        const bool invalidated =
            sync_live(gate, phase_ == SwapPhase::Pending ? formation::Result::Pending : result_, in.now_sec);
        if (invalidated && (in.confirm || in.cancel || in.action_x || in.action_y || in.mouse_click)) {
            return {SwapCommandKind::Consumed, {}};
        }

        if (phase_ == SwapPhase::Pending) {
            // Strictly block repeat submissions and edits while native task is in flight.
            if (in.confirm || in.cancel || in.action_x || in.action_y || in.mouse_click) {
                return {SwapCommandKind::Consumed, {}};
            }
            return {SwapCommandKind::None, {}};
        }

        if (phase_ == SwapPhase::Review) {
            const bool hit_apply = in.mouse_click && in.mouse_in_safe &&
                                   ui::logic::point_in_rect(in.mouse_x, in.mouse_y, review_btns.apply_btn);
            const bool hit_cancel = in.mouse_click && in.mouse_in_safe &&
                                    ui::logic::point_in_rect(in.mouse_x, in.mouse_y, review_btns.cancel_btn);
            if (in.cancel || hit_cancel) {
                plan_.reset();
                source_slot_ = -1;
                source_was_empty_active_ = false;
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Idle;
                phase_ = SwapPhase::Browse;
                return {SwapCommandKind::Consumed, {}};
            }
            if (in.confirm || hit_apply) {
                // Re-verify live invariants right at submit time — expired/drifted plan NEVER submits.
                if (!plan_ || !gate.editable() || plan_->epoch != gate.epoch ||
                    plan_->before != gate.roster || in.now_sec >= expires_at_sec_) {
                    plan_.reset();
                    source_slot_ = -1;
                    source_was_empty_active_ = false;
                    expires_at_sec_ = 0.0;
                    phase_ = SwapPhase::Browse;
                    result_ = formation::Result::Refused;
                    return {SwapCommandKind::Consumed, {}};
                }
                formation::Plan to_submit = *plan_;
                // Clear staged plan immediately and enter Pending so repeat confirms are impossible.
                plan_.reset();
                source_was_empty_active_ = false;
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Pending;
                phase_ = SwapPhase::Pending;
                ++submit_count_;
                return {SwapCommandKind::SubmitPlan, std::move(to_submit)};
            }
            return {SwapCommandKind::None, {}};
        }

        if (phase_ == SwapPhase::SelectTarget) {
            if (in.cancel) {
                source_slot_ = -1;
                source_was_empty_active_ = false;
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Idle;
                phase_ = SwapPhase::Browse;
                return {SwapCommandKind::Consumed, {}};
            }
            if (in.confirm && focused_item) {
                const bool same_source =
                    (focused_item->kind != RosterItemKind::ReserveDrop) &&
                    (focused_item->roster_slot == source_slot_) &&
                    ((focused_item->kind == RosterItemKind::ActiveEmpty) == source_was_empty_active_);
                if (same_source) {
                    // Confirming the same slot cancels source selection cleanly.
                    source_slot_ = -1;
                    source_was_empty_active_ = false;
                    expires_at_sec_ = 0.0;
                    phase_ = SwapPhase::Browse;
                    return {SwapCommandKind::Consumed, {}};
                }
                if (source_was_empty_active_) {
                    if (focused_item->kind == RosterItemKind::ReserveMember) {
                        stage_join_active(focused_item->roster_slot, gate, in.now_sec);
                    } else {
                        result_ = formation::Result::Refused;
                    }
                    return {SwapCommandKind::Consumed, {}};
                }
                if (focused_item->kind == RosterItemKind::ReserveDrop) {
                    stage_move_reserve(source_slot_, gate, in.now_sec);
                    return {SwapCommandKind::Consumed, {}};
                }
                if (focused_item->kind == RosterItemKind::ActiveEmpty) {
                    if (source_slot_ >= 3) {
                        stage_join_active(source_slot_, gate, in.now_sec);
                    } else {
                        result_ = formation::Result::Refused;
                    }
                    return {SwapCommandKind::Consumed, {}};
                }
                // Occupied <-> Occupied swap (active<->active, active<->reserve, reserve<->reserve).
                stage_swap(source_slot_, focused_item->roster_slot, gate, in.now_sec);
                return {SwapCommandKind::Consumed, {}};
            }
            return {SwapCommandKind::None, {}};
        }

        // SwapPhase::Browse (Partitioned official-style rules):
        //   - Any occupied member or empty active slot + [A]: enter SelectTarget (guarded against solo / empty-reserve).
        //   - Active member + [X]: quick Move to Reserve (blocked when active == 1 or leader-locked).
        //   - Non-leader occupied member + [Y]: quick promote to slot 01 Leader.
        if (in.confirm && focused_item) {
            if (!gate.editable()) {
                if (gate.menu_open) result_ = formation::Result::MenuOpen;
                return {SwapCommandKind::Consumed, {}};
            }
            if (focused_item->kind == RosterItemKind::ActiveEmpty) {
                start_select_target(focused_item->roster_slot, gate, in.now_sec, true);
                return {SwapCommandKind::Consumed, {}};
            }
            if (focused_item->kind == RosterItemKind::ActiveMember ||
                focused_item->kind == RosterItemKind::ReserveMember) {
                start_select_target(focused_item->roster_slot, gate, in.now_sec, false);
                return {SwapCommandKind::Consumed, {}};
            }
            return {SwapCommandKind::Consumed, {}};
        }
        if (in.action_x && focused_item && focused_item->kind == RosterItemKind::ActiveMember) {
            if (!gate.editable()) {
                if (gate.menu_open) result_ = formation::Result::MenuOpen;
            } else {
                stage_move_reserve(focused_item->roster_slot, gate, in.now_sec);
            }
            return {SwapCommandKind::Consumed, {}};
        }
        if (in.action_y && focused_item &&
            (focused_item->kind == RosterItemKind::ActiveMember ||
             focused_item->kind == RosterItemKind::ReserveMember) &&
            focused_item->roster_slot > 0) {
            // Quick promote focused member to slot 01 (Leader).
            stage_swap(focused_item->roster_slot, 0, gate, in.now_sec);
            return {SwapCommandKind::Consumed, {}};
        }
        return {SwapCommandKind::None, {}};
    }

    // Convenience overload for raw roster slot (occupied slot or empty active slot 0..2).
    SwapCommand handle_party_action(const shell::ShellInput& in, const PartyLiveGate& gate,
                                    int focused_roster_slot, const ReviewButtons& review_btns) {
        if (focused_roster_slot < 0) {
            return handle_party_item_action(in, gate, nullptr, review_btns);
        }
        RosterDisplayItem item{};
        item.roster_slot = focused_roster_slot;
        const bool occupied =
            focused_roster_slot < static_cast<int>(gate.roster.members.size()) &&
            gate.roster.members[static_cast<size_t>(focused_roster_slot)] != 0u;
        if (focused_roster_slot < 3) {
            item.kind = occupied ? RosterItemKind::ActiveMember : RosterItemKind::ActiveEmpty;
        } else {
            item.kind = occupied ? RosterItemKind::ReserveMember : RosterItemKind::ReserveDrop;
        }
        return handle_party_item_action(in, gate, &item, review_btns);
    }

    // Applies the immediate synchronous return value from xc2::inventory::submit_formation().
    void note_submit_result(formation::Result r) {
        result_ = r;
        if (r != formation::Result::Pending) {
            phase_ = SwapPhase::Browse;
            source_slot_ = -1;
            source_was_empty_active_ = false;
            plan_.reset();
            expires_at_sec_ = 0.0;
        }
    }

private:
    SwapPhase phase_ = SwapPhase::Browse;
    int source_slot_ = -1;
    bool source_was_empty_active_ = false;
    uint64_t source_epoch_ = 0;
    formation::Roster source_roster_{};
    std::optional<formation::Plan> plan_{};
    double expires_at_sec_ = 0.0;
    formation::Result result_ = formation::Result::Idle;
    uint64_t submit_count_ = 0;
};

// Single source of truth for the partitioned Formation roster (fixed 3 active slots + horizontal divider + reserve).
inline PartyRosterLayout build_party_roster_layout(const Rect2D& left_card, float sc, bool compact,
                                                   const shell::PartyViewModel& vm,
                                                   const PartySwapController& swap,
                                                   const PartyLiveGate& gate) {
    PartyRosterLayout out{};
    const float s = sc > 0.01f ? sc : 1.0f;
    const float pad = (compact ? 14.f : 20.f) * s;
    const float inner_x = left_card.x + pad;
    const float inner_w = (std::max)(80.f * s, left_card.w - pad * 2.f);

    if (!vm.valid) return out;

    // 1. Fixed 3 active slots [0..2].
    for (int slot = 0; slot < 3; ++slot) {
        int row_idx = -1;
        for (int i = 0; i < static_cast<int>(vm.rows.size()); ++i) {
            if (vm.rows[static_cast<size_t>(i)].roster_slot == slot) {
                row_idx = i;
                break;
            }
        }
        RosterDisplayItem it{};
        it.kind = (row_idx >= 0) ? RosterItemKind::ActiveMember : RosterItemKind::ActiveEmpty;
        it.roster_slot = slot;
        it.vm_row_index = row_idx;
        out.items.push_back(it);
    }
    out.active_item_count = 3;
    out.reserve_start_index = 3;

    // 2. Reserve members (unlimited, ordered by roster_slot >= 3).
    std::vector<int> reserve_rows;
    for (int i = 0; i < static_cast<int>(vm.rows.size()); ++i) {
        if (vm.rows[static_cast<size_t>(i)].roster_slot >= 3) {
            reserve_rows.push_back(i);
        }
    }
    std::sort(reserve_rows.begin(), reserve_rows.end(), [&](int a, int b) {
        return vm.rows[static_cast<size_t>(a)].roster_slot < vm.rows[static_cast<size_t>(b)].roster_slot;
    });
    for (int idx : reserve_rows) {
        RosterDisplayItem it{};
        it.kind = RosterItemKind::ReserveMember;
        it.roster_slot = vm.rows[static_cast<size_t>(idx)].roster_slot;
        it.vm_row_index = idx;
        out.items.push_back(it);
    }

    // 3. Optional "+ Move to Reserve" drop row at tail of Reserve when an active member is selected & active > 1.
    if (swap.show_reserve_drop_target(gate)) {
        RosterDisplayItem drop{};
        drop.kind = RosterItemKind::ReserveDrop;
        drop.roster_slot = swap.reserve_tail_slot(gate);
        drop.vm_row_index = -1;
        out.items.push_back(drop);
    }

    // 4. Vertical layout: Active section header -> 3 fixed rows -> horizontal divider -> Reserve header -> Reserve rows.
    const int res_items = static_cast<int>(out.items.size()) - out.reserve_start_index;
    const int total_visual_rows = out.active_item_count + (std::max)(1, res_items);
    const float top_y = left_card.y + (compact ? 48.f : 56.f) * s;
    const float sec_hdr_h = (compact ? 20.f : 24.f) * s;
    const float div_block_h = (compact ? 16.f : 22.f) * s;
    const float row_gap = (compact ? 5.f : 7.f) * s;
    const float bottom_y = left_card.y + left_card.h - pad;

    const float overhead = sec_hdr_h * 2.f + div_block_h +
                           row_gap * static_cast<float>((std::max)(0, total_visual_rows - 2));
    const float avail_for_rows = (std::max)(160.f * s, bottom_y - top_y - overhead);
    const float min_row_h = (compact ? 40.f : 50.f) * s;
    const float max_row_h = (compact ? 66.f : 80.f) * s;
    const float row_h = std::clamp(avail_for_rows / static_cast<float>((std::max)(total_visual_rows, 5)),
                                   min_row_h, max_row_h);

    float y = top_y;
    out.active_header = {inner_x, y, inner_w, sec_hdr_h};
    y += sec_hdr_h + 2.f * s;

    for (int i = 0; i < out.active_item_count; ++i) {
        out.items[static_cast<size_t>(i)].rect = {inner_x, y, inner_w, row_h};
        y += row_h + (i + 1 < out.active_item_count ? row_gap : 0.f);
    }

    y += div_block_h * 0.5f;
    out.divider_y = y;
    y += div_block_h * 0.5f;

    out.reserve_header = {inner_x, y, inner_w, sec_hdr_h};
    y += sec_hdr_h + 2.f * s;

    if (res_items == 0) {
        out.reserve_empty_rect = {inner_x, y, inner_w, row_h};
    } else {
        for (int i = out.reserve_start_index; i < static_cast<int>(out.items.size()); ++i) {
            out.items[static_cast<size_t>(i)].rect = {inner_x, y, inner_w, row_h};
            y += row_h + row_gap;
        }
    }
    return out;
}

}  // namespace xc2::alvis::party_ui
