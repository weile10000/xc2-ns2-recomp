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

class PartySwapController {
public:
    static constexpr double kReviewTimeoutSec = 20.0;

    SwapPhase phase() const { return phase_; }
    int source_slot() const { return source_slot_; }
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
            expires_at_sec_ = 0.0;
            phase_ = SwapPhase::Browse;
        }
    }

    // Syncs native result and invalidates staged plans when live epoch, roster, menu, or 20s deadline drifts.
    // Returns true if an active SelectTarget or Review was invalidated on this tick.
    bool sync_live(const PartyLiveGate& gate, formation::Result native_result, double now_sec) {
        if (phase_ == SwapPhase::Pending) {
            if (native_result != formation::Result::Pending && native_result != formation::Result::Idle) {
                result_ = native_result;
                phase_ = SwapPhase::Browse;
                source_slot_ = -1;
                plan_.reset();
                expires_at_sec_ = 0.0;
            }
            return false;
        }

        if (!gate.menu_open && result_ == formation::Result::MenuOpen) {
            result_ = formation::Result::Idle;
        }

        if (phase_ == SwapPhase::SelectTarget) {
            if (!gate.editable() || source_slot_ < 0 ||
                source_slot_ >= static_cast<int>(gate.roster.members.size()) ||
                gate.roster.members[static_cast<size_t>(source_slot_)] == 0u ||
                gate.epoch != source_epoch_ || gate.roster != source_roster_ ||
                now_sec >= expires_at_sec_) {
                source_slot_ = -1;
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
                expires_at_sec_ = 0.0;
                phase_ = SwapPhase::Browse;
                result_ = formation::Result::Refused;
                return true;
            }
        }
        return false;
    }

    int active_count(const PartyLiveGate& gate) const {
        int n = 0;
        for (int i = 0; i < 3; ++i) {
            if (gate.roster.members[static_cast<size_t>(i)] != 0u) ++n;
        }
        return n;
    }

    int reserve_tail_slot(const PartyLiveGate& gate) const {
        for (int i = 3; i < static_cast<int>(gate.roster.members.size()); ++i) {
            if (gate.roster.members[static_cast<size_t>(i)] == 0u) return i;
        }
        return -1;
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

    bool can_pair(int from_slot, int to_slot, const PartyLiveGate& gate) const {
        if (!gate.editable()) return false;
        if (from_slot < 0 || to_slot < 0 || from_slot == to_slot) return false;
        if (from_slot >= static_cast<int>(gate.roster.members.size()) ||
            to_slot >= static_cast<int>(gate.roster.members.size()))
            return false;
        if (!gate.roster.members[static_cast<size_t>(from_slot)] ||
            !gate.roster.members[static_cast<size_t>(to_slot)])
            return false;
        return from_slot < 3 || to_slot < 3;
    }

    bool start_select_target(int roster_slot, const PartyLiveGate& gate, double now_sec) {
        if (phase_ == SwapPhase::Pending) return false;
        if (gate.menu_open) {
            result_ = formation::Result::MenuOpen;
            return false;
        }
        if (!gate.editable() || roster_slot < 0 ||
            roster_slot >= static_cast<int>(gate.roster.members.size()) ||
            !gate.roster.members[static_cast<size_t>(roster_slot)]) {
            result_ = formation::Result::Refused;
            return false;
        }
        source_slot_ = roster_slot;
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
            plan_.reset();
            phase_ = SwapPhase::Browse;
            result_ = candidate.locked() ? formation::Result::Locked : formation::Result::Refused;
            return false;
        }
        plan_ = candidate;
        source_slot_ = from_slot;
        expires_at_sec_ = now_sec + kReviewTimeoutSec;
        result_ = formation::Result::Review;
        phase_ = SwapPhase::Review;
        return true;
    }

    // Handles Party-specific confirm / cancel / promote-leader / review button clicks.
    // Returns SubmitPlan AT MOST ONCE per confirmed Review; caller executes native submit_formation().
    SwapCommand handle_party_action(const shell::ShellInput& in, const PartyLiveGate& gate,
                                    int focused_roster_slot, const ReviewButtons& review_btns) {
        const bool invalidated =
            sync_live(gate, phase_ == SwapPhase::Pending ? formation::Result::Pending : result_, in.now_sec);
        if (invalidated && (in.confirm || in.cancel || in.action_y || in.mouse_click)) {
            return {SwapCommandKind::Consumed, {}};
        }

        if (phase_ == SwapPhase::Pending) {
            // Strictly block repeat submissions and edits while native task is in flight.
            if (in.confirm || in.cancel || in.action_y || in.mouse_click) {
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
                    expires_at_sec_ = 0.0;
                    phase_ = SwapPhase::Browse;
                    result_ = formation::Result::Refused;
                    return {SwapCommandKind::Consumed, {}};
                }
                formation::Plan to_submit = *plan_;
                // Clear staged plan immediately and enter Pending so repeat confirms are impossible.
                plan_.reset();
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
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Idle;
                phase_ = SwapPhase::Browse;
                return {SwapCommandKind::Consumed, {}};
            }
            if (in.confirm && focused_roster_slot >= 0) {
                if (focused_roster_slot == source_slot_) {
                    // Confirming the same slot cancels source selection cleanly.
                    source_slot_ = -1;
                    expires_at_sec_ = 0.0;
                    phase_ = SwapPhase::Browse;
                    return {SwapCommandKind::Consumed, {}};
                }
                stage_swap(source_slot_, focused_roster_slot, gate, in.now_sec);
                return {SwapCommandKind::Consumed, {}};
            }
            return {SwapCommandKind::None, {}};
        }

        // SwapPhase::Browse
        // Rules agreed with player:
        //   - Reserve member + [A]: if active < 3 -> stage Join Active; if active == 3 -> enter swap SelectTarget.
        //   - Active member  + [A]: if active > 1 -> stage Move to Reserve; if active == 1 -> blocked (sole leader).
        //   - Any member     + [X]: manual SelectTarget swap (re-order active slots or 1-for-1 replace).
        //   - Non-leader     + [Y]: promote to slot 01 Leader.
        if (in.confirm && focused_roster_slot >= 0) {
            if (!gate.editable()) {
                if (gate.menu_open) result_ = formation::Result::MenuOpen;
                return {SwapCommandKind::Consumed, {}};
            }
            const int act = active_count(gate);
            if (focused_roster_slot >= 3) {
                if (act < 3) {
                    stage_join_active(focused_roster_slot, gate, in.now_sec);
                } else {
                    start_select_target(focused_roster_slot, gate, in.now_sec);
                }
            } else {
                if (act > 1) {
                    stage_move_reserve(focused_roster_slot, gate, in.now_sec);
                } else {
                    result_ = formation::Result::Refused;
                }
            }
            return {SwapCommandKind::Consumed, {}};
        }
        if (in.action_x && focused_roster_slot >= 0) {
            if (gate.editable()) {
                start_select_target(focused_roster_slot, gate, in.now_sec);
            } else if (gate.menu_open) {
                result_ = formation::Result::MenuOpen;
            }
            return {SwapCommandKind::Consumed, {}};
        }
        if (in.action_y && focused_roster_slot > 0) {
            // Quick promote focused member to slot 01 (Leader).
            stage_swap(focused_roster_slot, 0, gate, in.now_sec);
            return {SwapCommandKind::Consumed, {}};
        }
        return {SwapCommandKind::None, {}};
    }

    // Applies the immediate synchronous return value from xc2::inventory::submit_formation().
    void note_submit_result(formation::Result r) {
        result_ = r;
        if (r != formation::Result::Pending) {
            phase_ = SwapPhase::Browse;
            source_slot_ = -1;
            plan_.reset();
            expires_at_sec_ = 0.0;
        }
    }

private:
    SwapPhase phase_ = SwapPhase::Browse;
    int source_slot_ = -1;
    uint64_t source_epoch_ = 0;
    formation::Roster source_roster_{};
    std::optional<formation::Plan> plan_{};
    double expires_at_sec_ = 0.0;
    formation::Result result_ = formation::Result::Idle;
    uint64_t submit_count_ = 0;
};

}  // namespace xc2::alvis::party_ui
