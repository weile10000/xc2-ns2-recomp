// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-3B logic: Blade management (slots, candidates, filters, all special P2-B3/B4/C gates,
// anti-stale ModelRequestGate), Combat Synergy summary (unknown != zero), and Field Skills + Codex links.
// Zero Vulkan or Guest dependencies.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/xc2_alvis_party_logic.h"
#include "ui/xc2_blade_roster.h"
#include "ui/xc2_field_skills.h"
#include "ui/xc2_party_synergy.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace xc2::alvis::blades_ui {

using Rect2D = shell::Rect2D;

enum class PartySubTab : int {
    Formation = 0,
    Blades = 1,
    Synergy = 2,
    FieldSkills = 3,
};

constexpr int kPartySubTabCount = 4;

inline const char* party_subtab_label(PartySubTab t, bool en) {
    switch (t) {
        case PartySubTab::Formation:   return en ? "Formation" : "编成";
        case PartySubTab::Blades:      return en ? "Blades" : "异刃";
        case PartySubTab::Synergy:     return en ? "Synergy" : "协同";
        case PartySubTab::FieldSkills: return en ? "Field Skills" : "场技";
        default:                       return "";
    }
}

inline Rect2D compute_subtab_pill(const Rect2D& workspace, int idx, float sc, bool compact) {
    const float w = (compact ? 96.f : 114.f) * sc;
    const float h = (compact ? 28.f : 32.f) * sc;
    const float gap = 8.f * sc;
    return {workspace.x + static_cast<float>(idx) * (w + gap), workspace.y, w, h};
}

inline Rect2D party_subtab_body(const Rect2D& workspace, float sc, bool compact) {
    const float bar_h = (compact ? 36.f : 42.f) * sc;
    return {workspace.x, workspace.y + bar_h, workspace.w, (std::max)(100.f * sc, workspace.h - bar_h)};
}

// ---------------------------------------------------------------------------
// Anti-Stale Debounced Model Request Gate (prevents wrong-model flicker on fast scroll)
// ---------------------------------------------------------------------------

struct ModelRequestTicket {
    uint16_t blade_id = 0;
    uint64_t generation = 0;
    bool valid() const { return blade_id != 0u && generation != 0u; }
};

class ModelRequestGate {
public:
    static constexpr double kSettleSec = 0.18;

    void on_selection_changed(uint16_t blade_id, bool locked, double now_sec, bool immediate = false) {
        if (blade_id == desired_blade_ && locked == desired_locked_) return;
        desired_blade_ = blade_id;
        desired_locked_ = locked;
        settle_until_sec_ = immediate ? now_sec : (now_sec + kSettleSec);
        ++generation_;
        // Immediately invalidate any previously matching ready model so an old Blade never impersonates the new one.
        if (active_.blade_id != desired_blade_ || desired_locked_) {
            active_ = {};
        }
    }

    // Returns a fresh ticket ONLY once selection has settled and is unlocked.
    std::optional<ModelRequestTicket> poll_request(double now_sec) {
        if (!desired_blade_ || desired_locked_) return std::nullopt;
        if (now_sec < settle_until_sec_) return std::nullopt;
        if (requested_.blade_id == desired_blade_ && requested_.generation == generation_) return std::nullopt;
        requested_ = {desired_blade_, generation_};
        return requested_;
    }

    // Accepts a completed render texture ONLY if both blade_id and generation still match current selection.
    bool accept_ready(uint16_t blade_id, uint64_t generation) {
        if (!blade_id || desired_locked_) return false;
        if (blade_id != desired_blade_ || generation != generation_) return false;
        active_ = {blade_id, generation};
        return true;
    }

    bool ready_matches_current() const {
        return !desired_locked_ && desired_blade_ != 0u &&
               active_.blade_id == desired_blade_ && active_.generation == generation_;
    }

    uint16_t desired_blade() const { return desired_blade_; }
    uint64_t generation() const { return generation_; }
    ModelRequestTicket active_ticket() const { return active_; }

    void reset() {
        desired_blade_ = 0;
        desired_locked_ = false;
        settle_until_sec_ = 0.0;
        active_ = {};
        requested_ = {};
        ++generation_;
    }

private:
    uint16_t desired_blade_ = 0;
    bool desired_locked_ = false;
    double settle_until_sec_ = 0.0;
    uint64_t generation_ = 0;
    ModelRequestTicket requested_{};
    ModelRequestTicket active_{};
};

// ---------------------------------------------------------------------------
// Blade Status / Restriction Labels & Action Planning (preserves all P2-B3/B4/C gates)
// ---------------------------------------------------------------------------

inline std::string resolve_blade_name(const guide::world::Index* db, const codex::LiveProgressSnapshot& snap,
                                      uint16_t bid, bool en) {
    if (!bid) return en ? "Empty" : "空位";
    // CHR_Bl 1124..1132 carry Japanese dummy name "ウツロ" in raw chr_bl_ms; always use localized Torna names.
    if (bid >= 1124u && bid <= 1132u) {
        if (const char* known = shell::blade_name_fallback(bid, en)) return known;
    }
    if (bid >= 1197u) {
        if (db) {
            for (const auto& cb : snap.live_common_blades) {
                if (cb.id == bid && cb.name_id) {
                    if (const auto it = db->common_blade_names.find(cb.name_id); it != db->common_blade_names.end()) {
                        const auto& txt = it->second.get(en);
                        if (!txt.empty()) return txt;
                    }
                    break;
                }
            }
        }
        return shell::resolve_blade_label(snap, bid, en);
    }
    if (db) {
        if (const auto it = db->blade_names.find(bid); it != db->blade_names.end()) {
            const auto& txt = it->second.get(en);
            if (!txt.empty()) return txt;
        }
        for (const auto& b : db->showcase.blades) {
            if (b.id == bid) {
                const auto& txt = b.name.get(en);
                if (!txt.empty()) return txt;
            }
        }
    }
    return shell::resolve_blade_label(snap, bid, en);
}

inline const char* blade_state_label(guide::blades::State st, bool en) {
    using S = guide::blades::State;
    switch (st) {
        case S::Equipped:  return en ? "Engaged" : "已装备";
        case S::Linked:    return en ? "Linked Form" : "联动形态";
        case S::Candidate: return en ? "Available" : "可装备";
        case S::Cross:     return en ? "Borrowable" : "可借用";
        case S::Transfer:  return en ? "Transfer" : "可转移";
        case S::Reclaim:   return en ? "Reclaimable" : "可收回";
        case S::Busy:      return en ? "In Use" : "使用中";
        case S::Merc:      return en ? "On Merc" : "派遣中";
        case S::Away:      return en ? "Unavailable" : "暂离中";
        case S::Poppi:     return en ? "Tora Only" : "仅限虎";
        case S::Bond:      return en ? "Other Bond" : "他人调谐";
        case S::RexStory:  return en ? "Story Locked" : "剧情未解";
        case S::Nia:       return en ? "Nia Identity" : "尼娅身份";
        case S::Special:   return en ? "Special" : "特殊锁定";
        case S::Unbound:   return en ? "Unbound" : "未调谐";
        default:           return en ? "Unknown" : "未知";
    }
}

inline const char* block_reason_label(formation::Block b, bool en) {
    using B = formation::Block;
    switch (b) {
        case B::None:         return en ? "Ready" : "可执行";
        case B::LockedSlot:   return en ? "Slot not unlocked yet" : "该槽位尚未解锁";
        case B::Special:      return en ? "Protected special Blade slot" : "特殊异刃槽位受保护";
        case B::Story:        return en ? "Locked by story progression" : "当前剧情进度限制";
        case B::Last:         return en ? "Cannot remove Driver's last Blade" : "不能卸下御刃者最后一把异刃";
        case B::Bond:         return en ? "Bonded to another Driver" : "归属其他御刃者调谐";
        case B::Unavailable:  return en ? "Blade unavailable or on Merc Mission" : "异刃暂不可用或派遣中";
        case B::SourceLead:   return en ? "Currently leading on source Driver" : "原持有者正在首发该异刃";
        case B::SourceLast:   return en ? "Source Driver's last Blade" : "为原持有者最后一把异刃";
        case B::Awakening:    return en ? "Requires Master Driver story window" : "需满足大师御刃者剧情条件";
        case B::DualNia:      return en ? "Dual-Nia state blocked for safety" : "检测到双尼娅状态，已安全拦截";
        case B::Dromarch:     return en ? "Dromarch must be available for Nia" : "需白虎处于可回归尼娅状态";
        case B::Leader:       return en ? "Cannot convert active Leader Nia" : "尼娅为队长时不能转为异刃";
        case B::NoProtocol:   return en ? "No Overdrive Protocol remaining" : "没有剩余超频道具";
        case B::Equipped:     return en ? "Disengage Blade before Overdrive" : "超频前请先卸下或归还该异刃";
        case B::MasterDriver: return en ? "Rex can borrow directly without Overdrive" : "莱克斯当前可直接借用，无需超频";
        default:              return en ? "Action unavailable in current state" : "当前状态不可执行此操作";
    }
}

inline const char* blade_action_label(const formation::Plan& p, bool en) {
    using C = formation::Change;
    if (p.change == C::Recall)    return en ? "Recall Merc Team" : "撤销派遣";
    if (p.change == C::Overdrive) return en ? "Overdrive Protocol" : "超频转移";
    if (p.change == C::Aegis)     return p.before.aegis_form ? (en ? "Switch to Pyra" : "切换为焰")
                                                             : (en ? "Switch to Mythra" : "切换为光");
    if (p.change == C::Linked)    return en ? "Switch Linked Form" : "切换联动形态";
    if (p.change == C::NiaBlade)  return en ? "Convert to Blade" : "转为异刃";
    if (p.change == C::NiaDriver) return en ? "Return as Driver" : "转为御刃者";
    const bool lead = (p.change == C::EngageLead);
    if (p.borrowing()) return lead ? (en ? "Borrow as Lead" : "借用并首发") : (en ? "Borrow" : "借用");
    if (p.source() && !formation::free_engage(p.incoming))
        return lead ? (en ? "Reclaim as Lead" : "收回并首发") : (en ? "Reclaim" : "收回");
    if (p.source()) return lead ? (en ? "Transfer as Lead" : "转移并首发") : (en ? "Transfer" : "转移绑定");
    if (p.binding()) return lead ? (en ? "Engage as Lead" : "绑定并首发") : (en ? "Engage" : "绑定");
    if (p.change == C::Remove) return p.returning(p.to) ? (en ? "Return to Idle" : "归还闲置") : (en ? "Disengage" : "卸下");
    if (p.change == C::SwapBlades) return en ? "Swap Slots" : "交换槽位";
    return en ? "Set Lead" : "设为首发";
}

struct BladeActionOption {
    formation::Plan plan{};
    bool needs_slot_pick = false;
    bool enabled = false;
    formation::Block block = formation::Block::None;
};

struct BladeLiveGate {
    bool in_game = false;
    bool is_torna = false;
    bool menu_open = false;
    uint64_t epoch = 0;
    bool native_relaxed = false;
    formation::Roster roster{};

    bool editable() const {
        return in_game && !is_torna && !menu_open && epoch != 0 && roster.editable();
    }
};

// Collects every legal & gated action for the currently selected Blade on `driver_id`,
// faithfully preserving all P2-B3/B4/C specialized gates.
inline std::vector<BladeActionOption> collect_blade_actions(const BladeLiveGate& gate, uint16_t driver_id,
                                                            const guide::blades::Row& row) {
    std::vector<BladeActionOption> out;
    if (!driver_id || driver_id >= gate.roster.gear.size()) return out;
    const auto& party = gate.roster;
    const auto& g = party.gear[driver_id];

    unsigned slot = 3;
    for (unsigned i = 0; i < 3; ++i) {
        if (g.blades[i] == row.id) { slot = i; break; }
    }
    const bool engage = row.candidate();
    const bool aegis = (driver_id == 1 && (row.id == 1001 || row.id == 1002) && party.pyra_slot() < 3);
    if (aegis) slot = party.pyra_slot();
    const bool linked = (slot < 3 && (row.id == 1113 || row.id == 1114));
    const bool nia = (driver_id == 2) || (driver_id == 1 && row.id == 1011 && !party.nia_present());
    const auto* entry = party.record(row.id);
    const bool recall = entry && party.dispatched(entry->id);
    const bool overdrive = entry && !recall && entry->bond && entry->bond != driver_id &&
                           party.protocol_target(entry->id, driver_id);

    auto push_action = [&](formation::Change ch, bool pick_slot, bool has_incoming) {
        formation::Plan p{gate.epoch, party,
                          ch == formation::Change::LeadBlade ? party.normal_lead(driver_id) : slot,
                          pick_slot ? 0u : slot, ch, driver_id,
                          static_cast<uint16_t>(has_incoming ? row.id : 0u), gate.native_relaxed};
        if (pick_slot) {
            while (p.to < 2u && !p.valid()) ++p.to;
        }
        const auto blk = p.check();
        out.push_back({p, pick_slot, gate.editable() && p.valid(), blk});
    };

    if (engage) {
        push_action(formation::Change::Engage, true, true);
        push_action(formation::Change::EngageLead, true, true);
    } else if (slot < 3) {
        push_action(formation::Change::LeadBlade, false, false);
        push_action(formation::Change::SwapBlades, true, false);
        push_action(formation::Change::Remove, false, false);
    }
    if (aegis) push_action(formation::Change::Aegis, false, false);
    if (linked) push_action(formation::Change::Linked, false, false);
    if (recall) push_action(formation::Change::Recall, false, true);
    if (overdrive) push_action(formation::Change::Overdrive, false, true);
    if (nia) push_action(driver_id == 2 ? formation::Change::NiaBlade : formation::Change::NiaDriver, false, false);
    return out;
}

enum class BladeEditPhase : int {
    Browse = 0,
    PickSlot = 1,
    Review = 2,
    Pending = 3,
};

enum class BladeCommandKind : int {
    None = 0,
    Consumed = 1,
    SubmitPlan = 2,
};

struct BladeCommand {
    BladeCommandKind kind = BladeCommandKind::None;
    formation::Plan plan{};
};

class BladeEditController {
public:
    static constexpr double kReviewTimeoutSec = 20.0;

    BladeEditPhase phase() const { return phase_; }
    uint16_t active_driver() const { return driver_id_; }
    int selected_row() const { return selected_row_; }
    int scroll_top() const { return scroll_top_; }
    int action_cursor() const { return action_cursor_; }
    unsigned slot_cursor() const { return slot_cursor_; }
    const guide::blades::Filter& filter() const { return filter_; }
    guide::blades::Filter& filter_mut() { return filter_; }
    const std::optional<formation::Plan>& staged_plan() const { return plan_; }
    formation::Result last_result() const { return result_; }
    uint64_t submit_count() const { return submit_count_; }
    ModelRequestGate& model_gate() { return model_gate_; }
    const ModelRequestGate& model_gate() const { return model_gate_; }

    bool is_pending() const { return phase_ == BladeEditPhase::Pending; }
    bool is_modal() const { return phase_ != BladeEditPhase::Browse; }

    int remaining_seconds(double now_sec) const {
        if ((phase_ != BladeEditPhase::PickSlot && phase_ != BladeEditPhase::Review) || !plan_) return 0;
        const double rem = expires_at_sec_ - now_sec;
        return rem > 0.0 ? static_cast<int>(std::ceil(rem)) : 0;
    }

    void set_driver(uint16_t did) {
        if (did != driver_id_) {
            on_leave_page();
            driver_id_ = did;
            selected_row_ = 0;
            scroll_top_ = 0;
            action_cursor_ = 0;
            model_gate_.reset();
        }
    }

    void set_selection(int row, int total, int visible_rows, uint16_t blade_id, bool locked, double now_sec) {
        if (total <= 0) {
            selected_row_ = 0;
            scroll_top_ = 0;
            action_cursor_ = 0;
            return;
        }
        selected_row_ = std::clamp(row, 0, total - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_row_, scroll_top_, visible_rows, total);
        model_gate_.on_selection_changed(blade_id, locked, now_sec);
    }

    void cycle_scope() {
        filter_.scope = static_cast<uint8_t>((filter_.scope + 1u) % 4u);
        selected_row_ = 0;
        scroll_top_ = 0;
        action_cursor_ = 0;
    }

    void cycle_role() {
        filter_.role = static_cast<uint8_t>((filter_.role + 1u) % 4u);
        selected_row_ = 0;
        scroll_top_ = 0;
    }

    void cycle_element() {
        filter_.element = static_cast<uint8_t>((filter_.element + 1u) % 9u);
        selected_row_ = 0;
        scroll_top_ = 0;
    }

    void on_leave_page() {
        if (phase_ == BladeEditPhase::PickSlot || phase_ == BladeEditPhase::Review) {
            plan_.reset();
            expires_at_sec_ = 0.0;
            phase_ = BladeEditPhase::Browse;
        }
    }

    bool sync_live(const BladeLiveGate& gate, formation::Result native_res, double now_sec) {
        if (phase_ == BladeEditPhase::Pending) {
            if (native_res != formation::Result::Pending && native_res != formation::Result::Idle) {
                result_ = native_res;
                phase_ = BladeEditPhase::Browse;
                plan_.reset();
                expires_at_sec_ = 0.0;
            }
            return false;
        }
        if (!gate.menu_open && result_ == formation::Result::MenuOpen) {
            result_ = formation::Result::Idle;
        }
        if (phase_ == BladeEditPhase::PickSlot || phase_ == BladeEditPhase::Review) {
            if (!plan_ || !gate.editable() || plan_->epoch != gate.epoch ||
                plan_->before != gate.roster || plan_->native_relaxed != gate.native_relaxed ||
                now_sec >= expires_at_sec_) {
                plan_.reset();
                expires_at_sec_ = 0.0;
                phase_ = BladeEditPhase::Browse;
                result_ = formation::Result::Refused;
                return true;
            }
        }
        return false;
    }

    bool begin_action(const BladeActionOption& opt, double now_sec) {
        if (phase_ == BladeEditPhase::Pending || !opt.enabled || !opt.plan.valid()) return false;
        plan_ = opt.plan;
        slot_cursor_ = opt.plan.to;
        expires_at_sec_ = now_sec + kReviewTimeoutSec;
        if (opt.needs_slot_pick) {
            phase_ = BladeEditPhase::PickSlot;
            result_ = formation::Result::Idle;
        } else {
            phase_ = BladeEditPhase::Review;
            result_ = formation::Result::Review;
        }
        return true;
    }

    BladeCommand handle_modal_input(const shell::ShellInput& in, const BladeLiveGate& gate,
                                    const party_ui::ReviewButtons& review_btns) {
        const bool invalidated =
            sync_live(gate, phase_ == BladeEditPhase::Pending ? formation::Result::Pending : result_, in.now_sec);
        if (invalidated && (in.confirm || in.cancel || in.mouse_click)) {
            return {BladeCommandKind::Consumed, {}};
        }

        if (phase_ == BladeEditPhase::Pending) {
            if (in.confirm || in.cancel || in.mouse_click) return {BladeCommandKind::Consumed, {}};
            return {BladeCommandKind::None, {}};
        }

        if (phase_ == BladeEditPhase::PickSlot && plan_) {
            if (in.cancel) {
                plan_.reset();
                expires_at_sec_ = 0.0;
                phase_ = BladeEditPhase::Browse;
                return {BladeCommandKind::Consumed, {}};
            }
            if (in.up || in.down || in.left || in.right) {
                const int dir = (in.down || in.right) ? 1 : 2;
                for (int n = 0; n < 3; ++n) {
                    slot_cursor_ = (slot_cursor_ + static_cast<unsigned>(dir)) % 3u;
                    auto cand = *plan_;
                    cand.to = slot_cursor_;
                    if (cand.valid()) break;
                }
                return {BladeCommandKind::Consumed, {}};
            }
            if (in.confirm) {
                auto cand = *plan_;
                cand.to = slot_cursor_;
                if (cand.valid()) {
                    plan_ = cand;
                    phase_ = BladeEditPhase::Review;
                    result_ = formation::Result::Review;
                    expires_at_sec_ = in.now_sec + kReviewTimeoutSec;
                }
                return {BladeCommandKind::Consumed, {}};
            }
            return {BladeCommandKind::Consumed, {}};
        }

        if (phase_ == BladeEditPhase::Review && plan_) {
            const bool hit_apply = in.mouse_click && in.mouse_in_safe &&
                                   ui::logic::point_in_rect(in.mouse_x, in.mouse_y, review_btns.apply_btn);
            const bool hit_cancel = in.mouse_click && in.mouse_in_safe &&
                                    ui::logic::point_in_rect(in.mouse_x, in.mouse_y, review_btns.cancel_btn);
            if (in.cancel || hit_cancel) {
                plan_.reset();
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Idle;
                phase_ = BladeEditPhase::Browse;
                return {BladeCommandKind::Consumed, {}};
            }
            if (in.confirm || hit_apply) {
                if (!gate.editable() || plan_->epoch != gate.epoch || plan_->before != gate.roster ||
                    plan_->native_relaxed != gate.native_relaxed || in.now_sec >= expires_at_sec_) {
                    plan_.reset();
                    expires_at_sec_ = 0.0;
                    phase_ = BladeEditPhase::Browse;
                    result_ = formation::Result::Refused;
                    return {BladeCommandKind::Consumed, {}};
                }
                formation::Plan to_submit = *plan_;
                plan_.reset();
                expires_at_sec_ = 0.0;
                result_ = formation::Result::Pending;
                phase_ = BladeEditPhase::Pending;
                ++submit_count_;
                return {BladeCommandKind::SubmitPlan, std::move(to_submit)};
            }
            return {BladeCommandKind::Consumed, {}};
        }
        return {BladeCommandKind::None, {}};
    }

    void note_submit_result(formation::Result r) {
        result_ = r;
        if (r != formation::Result::Pending) {
            phase_ = BladeEditPhase::Browse;
            plan_.reset();
            expires_at_sec_ = 0.0;
        }
    }

    void cycle_action_cursor(int count) {
        if (count <= 0) { action_cursor_ = 0; return; }
        action_cursor_ = (action_cursor_ + 1) % count;
    }

    void set_action_cursor(int idx, int count) {
        action_cursor_ = count > 0 ? std::clamp(idx, 0, count - 1) : 0;
    }

private:
    BladeEditPhase phase_ = BladeEditPhase::Browse;
    uint16_t driver_id_ = 1;
    int selected_row_ = 0;
    int scroll_top_ = 0;
    int action_cursor_ = 0;
    unsigned slot_cursor_ = 0;
    guide::blades::Filter filter_{};
    std::optional<formation::Plan> plan_{};
    double expires_at_sec_ = 0.0;
    formation::Result result_ = formation::Result::Idle;
    uint64_t submit_count_ = 0;
    ModelRequestGate model_gate_{};
};

// ---------------------------------------------------------------------------
// Field Skills View State (preserves mode, selected skill & Codex link return context)
// ---------------------------------------------------------------------------

enum class FieldFilterMode : int {
    Owned = 0,
    OwnedGaps = 1,
    AllChecks = 2,
};

struct FieldSkillsState {
    FieldFilterMode mode = FieldFilterMode::Owned;
    int selected_row = 0;
    int scroll_top = 0;
    bool showing_links = false;
    int link_cursor = 0;
    int link_scroll = 0;
    bool jump_failed = false;

    void cycle_mode() {
        mode = static_cast<FieldFilterMode>((static_cast<int>(mode) + 1) % 3);
        selected_row = 0;
        scroll_top = 0;
        showing_links = false;
        link_cursor = 0;
        link_scroll = 0;
        jump_failed = false;
    }
};

inline std::vector<uint32_t> collect_field_skill_ids(const guide::field::Report& report, FieldFilterMode mode) {
    std::vector<uint32_t> ids;
    for (const auto& [id, skill] : report.skills) {
        if (mode == FieldFilterMode::AllChecks ||
            (!skill.sources.empty() && (mode == FieldFilterMode::Owned || skill.gap()))) {
            ids.push_back(id);
        }
    }
    return ids;
}

}  // namespace xc2::alvis::blades_ui
