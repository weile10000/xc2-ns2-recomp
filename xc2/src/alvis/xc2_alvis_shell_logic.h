// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable common framework logic for the full-bleed Alvis P5 workspace.
// Covers responsive layout (720p-4K / 16:9 safe zone), 6-section left rail + F2 return,
// single-gold-focus input layering (mouse + pure gamepad), per-page memory preservation,
// stale confirmation expiry, shared scrollable list geometry, and read-only Party ViewModel.
// Zero Vulkan or Guest dependencies.
#pragma once

#include "ui/xc2_codex_progress.h"
#include "ui/xc2_quick_hub_logic.h"
#include "xc2_party_logic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace xc2::alvis::shell {

using Rect2D = ui::logic::Rect2D;

enum class Section : int {
    Party = 0,
    Character = 1,
    FittingRoom = 2,
    Inventory = 3,
    Presets = 4,
    Logos = 5,
};

constexpr int kSectionCount = 6;
constexpr int kRailReturnF2Index = kSectionCount;
constexpr int kRailItemCount = kSectionCount + 1;

enum class FocusZone : int {
    LeftRail = 0,
    Content = 1,
    ModalConfirm = 2,
};

enum class PartyFilter : int {
    All = 0,
    Active = 1,
    Reserve = 2,
};

constexpr int kPartyFilterCount = 3;

struct SectionMeta {
    Section section;
    const char* id;
    const char* label_zh;
    const char* label_en;
    const char* title_zh;
    const char* title_en;
    const char* legacy_module_id;  // non-null while P5-3..5 migration is pending
};

inline constexpr std::array<SectionMeta, kSectionCount> kSections{{
    {Section::Party, "party", "队伍", "Party", "队伍管理", "Party Management", "wardrobe"},
    {Section::Character, "character", "角色", "Character", "角色管理", "Character Management", "wardrobe"},
    {Section::FittingRoom, "fitting", "试衣间", "Fitting", "试衣间", "Fitting Room", "wardrobe"},
    {Section::Inventory, "inventory", "物品", "Items", "物品管理", "Inventory", "alvis_inventory"},
    {Section::Presets, "presets", "预设", "Presets", "预设中心", "Presets", "wardrobe"},
    {Section::Logos, "logos", "Logos", "Logos", "Logos 编辑", "Logos", "alvis"},
}};

inline const SectionMeta& section_meta(Section s) {
    const int idx = std::clamp(static_cast<int>(s), 0, kSectionCount - 1);
    return kSections[static_cast<size_t>(idx)];
}

inline const char* party_filter_label(PartyFilter f, bool english) {
    switch (f) {
        case PartyFilter::Active:  return english ? "Active" : "出战";
        case PartyFilter::Reserve: return english ? "Reserve" : "待命";
        case PartyFilter::All:
        default:                   return english ? "All" : "全部";
    }
}

// ---------------------------------------------------------------------------
// Shared Full-Bleed Layout Geometry (1920x1080 logical canvas, 720p compact)
// ---------------------------------------------------------------------------

struct ShellLayout {
    bool compact = false;
    Rect2D safe{};
    Rect2D left_rail{};
    Rect2D brand_box{};
    std::array<Rect2D, kSectionCount> nav_items{};
    Rect2D lang_btn{};
    Rect2D return_f2_btn{};
    Rect2D header{};
    Rect2D workspace{};
    Rect2D footer{};
};

inline ShellLayout compute_shell_layout(const Rect2D& safe_rect, float sc) {
    ShellLayout L{};
    const float s = sc > 0.01f ? sc : 1.0f;
    L.safe = safe_rect;
    L.compact = safe_rect.h <= 760.f;

    const float rail_w = std::clamp(safe_rect.w * 0.133f, 176.f * s, 268.f * s);
    L.left_rail = {safe_rect.x, safe_rect.y, rail_w, safe_rect.h};

    const float brand_h = (L.compact ? 94.f : 112.f) * s;
    L.brand_box = {L.left_rail.x, L.left_rail.y, L.left_rail.w, brand_h};

    const float nav_top = L.brand_box.y + L.brand_box.h + (L.compact ? 10.f : 18.f) * s;
    const float nav_h = (L.compact ? 50.f : 56.f) * s;
    const float nav_gap = (L.compact ? 6.f : 8.f) * s;
    for (int i = 0; i < kSectionCount; ++i) {
        L.nav_items[static_cast<size_t>(i)] = {
            L.left_rail.x,
            nav_top + static_cast<float>(i) * (nav_h + nav_gap),
            L.left_rail.w,
            nav_h,
        };
    }

    const float rail_pad = 14.f * s;
    const float btn_h = (L.compact ? 38.f : 42.f) * s;
    L.return_f2_btn = {
        L.left_rail.x + rail_pad,
        L.left_rail.y + L.left_rail.h - btn_h - (L.compact ? 12.f : 18.f) * s,
        L.left_rail.w - rail_pad * 2.f,
        btn_h,
    };
    const float lang_h = (L.compact ? 32.f : 36.f) * s;
    L.lang_btn = {
        L.left_rail.x + rail_pad,
        L.return_f2_btn.y - lang_h - (L.compact ? 8.f : 10.f) * s,
        L.left_rail.w - rail_pad * 2.f,
        lang_h,
    };

    const float main_x = L.left_rail.x + L.left_rail.w;
    const float main_w = (std::max)(240.f * s, safe_rect.w - L.left_rail.w);
    const float header_h = (L.compact ? 78.f : 92.f) * s;
    const float footer_h = (L.compact ? 48.f : 56.f) * s;

    L.header = {main_x, safe_rect.y, main_w, header_h};
    L.footer = {main_x, safe_rect.y + safe_rect.h - footer_h, main_w, footer_h};

    const float pad_x = (L.compact ? 18.f : 28.f) * s;
    const float pad_y = (L.compact ? 12.f : 20.f) * s;
    const float ws_y = L.header.y + L.header.h + pad_y;
    const float ws_h = (std::max)(120.f * s, L.footer.y - ws_y - pad_y);
    L.workspace = {main_x + pad_x, ws_y, (std::max)(160.f * s, main_w - pad_x * 2.f), ws_h};
    return L;
}

struct TwoColSplit {
    Rect2D left{};
    Rect2D right{};
};

inline TwoColSplit split_two_col(const Rect2D& area, float left_ratio, float gap) {
    const float r = std::clamp(left_ratio, 0.20f, 0.80f);
    const float g = (std::max)(0.f, gap);
    const float lw = (std::max)(40.f, (area.w - g) * r);
    const float rw = (std::max)(40.f, area.w - g - lw);
    return {{area.x, area.y, lw, area.h}, {area.x + lw + g, area.y, rw, area.h}};
}

struct ThreeColSplit {
    Rect2D left{};
    Rect2D center{};
    Rect2D right{};
};

inline ThreeColSplit split_three_col(const Rect2D& area, float left_ratio, float center_ratio, float gap) {
    const float g = (std::max)(0.f, gap);
    const float usable = (std::max)(120.f, area.w - 2.f * g);
    const float lr = std::clamp(left_ratio, 0.15f, 0.60f);
    const float cr = std::clamp(center_ratio, 0.15f, 0.70f - lr);
    const float lw = usable * lr;
    const float cw = usable * cr;
    const float rw = (std::max)(40.f, usable - lw - cw);
    return {
        {area.x, area.y, lw, area.h},
        {area.x + lw + g, area.y, cw, area.h},
        {area.x + lw + cw + 2.f * g, area.y, rw, area.h},
    };
}

// ---------------------------------------------------------------------------
// Shared High-Density List Geometry (single source of truth for draw + click)
// ---------------------------------------------------------------------------

struct ListMetrics {
    Rect2D viewport{};
    float row_h = 72.f;
    float row_gap = 6.f;
    int visible_rows = 1;

    Rect2D row_rect(int visible_idx) const {
        if (visible_idx < 0 || visible_idx >= visible_rows) return {};
        return {viewport.x, viewport.y + static_cast<float>(visible_idx) * (row_h + row_gap), viewport.w, row_h};
    }

    int hit_row(float px, float py, int scroll_top, int total_rows) const {
        if (!ui::logic::point_in_rect(px, py, viewport) || total_rows <= 0) return -1;
        const float pitch = row_h + row_gap;
        if (pitch <= 0.01f) return -1;
        const int vis = static_cast<int>((py - viewport.y) / pitch);
        if (vis < 0 || vis >= visible_rows) return -1;
        const Rect2D r = row_rect(vis);
        if (!ui::logic::point_in_rect(px, py, r)) return -1;
        const int idx = scroll_top + vis;
        return (idx >= 0 && idx < total_rows) ? idx : -1;
    }
};

inline ListMetrics compute_list_metrics(const Rect2D& viewport, float desired_row_h, float row_gap) {
    ListMetrics m{};
    m.viewport = viewport;
    m.row_h = (std::max)(24.f, desired_row_h);
    m.row_gap = (std::max)(0.f, row_gap);
    const float pitch = m.row_h + m.row_gap;
    m.visible_rows = (std::max)(1, static_cast<int>((viewport.h + m.row_gap) / pitch));
    return m;
}

inline Rect2D compute_filter_pill(const Rect2D& bar, int idx, int count, float sc) {
    if (count <= 0 || idx < 0 || idx >= count) return {};
    const float gap = 8.f * sc;
    const float max_w = 116.f * sc;
    const float w = (std::min)(max_w, (std::max)(56.f * sc, (bar.w - gap * static_cast<float>(count - 1)) / static_cast<float>(count)));
    return {bar.x + static_cast<float>(idx) * (w + gap), bar.y, w, bar.h};
}

// ---------------------------------------------------------------------------
// Per-Page Preserved View Memory & Stale Confirmation Guard
// ---------------------------------------------------------------------------

struct PageMemory {
    int selected = 0;
    int scroll_top = 0;
    int filter = 0;
};

struct PendingConfirm {
    bool active = false;
    std::string title_zh;
    std::string title_en;
    double expires_at_sec = 0.0;
    uint64_t generation = 0;
};

struct ShellInput {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;
    bool cancel = false;
    bool action_x = false;
    bool action_y = false;
    bool action_l = false;
    bool tab_prev = false;
    bool tab_next = false;
    bool mouse_in_safe = false;
    float mouse_x = -1.f;
    float mouse_y = -1.f;
    bool mouse_click = false;
    float mouse_wheel_y = 0.f;
    double now_sec = 0.0;
};

enum class CommandKind : int {
    None = 0,
    Consumed = 1,
    ReturnToF2 = 2,
    ToggleLanguage = 3,
    JumpLegacyModule = 4,
    ConfirmAccepted = 5,
};

struct ShellCommand {
    CommandKind kind = CommandKind::None;
    const char* module_id = nullptr;
};

struct PartyPanelGeometry {
    Rect2D left_card{};
    Rect2D right_card{};
    Rect2D filter_bar{};
    ListMetrics list{};
    Rect2D shortcut_btn{};  // bridge button on non-migrated sections
};

inline PartyPanelGeometry compute_party_geometry(const ShellLayout& L, float sc) {
    PartyPanelGeometry g{};
    const float s = sc > 0.01f ? sc : 1.0f;
    const auto split = split_two_col(L.workspace, 0.53f, (L.compact ? 14.f : 22.f) * s);
    g.left_card = split.left;
    g.right_card = split.right;

    const float pad = (L.compact ? 14.f : 20.f) * s;
    const float filter_h = (L.compact ? 30.f : 34.f) * s;
    g.filter_bar = {g.left_card.x + pad, g.left_card.y + (L.compact ? 48.f : 56.f) * s,
                    (std::max)(80.f * s, g.left_card.w - pad * 2.f), filter_h};

    const float list_y = g.filter_bar.y + g.filter_bar.h + (L.compact ? 12.f : 16.f) * s;
    const float list_h = (std::max)(60.f * s, g.left_card.y + g.left_card.h - list_y - pad);
    g.list = compute_list_metrics({g.left_card.x + pad, list_y, g.filter_bar.w, list_h},
                                  (L.compact ? 70.f : 82.f) * s, (L.compact ? 6.f : 8.f) * s);

    const float btn_w = (std::min)(g.right_card.w - pad * 2.f, 260.f * s);
    const float btn_h = (L.compact ? 38.f : 44.f) * s;
    g.shortcut_btn = {g.right_card.x + pad, g.right_card.y + g.right_card.h - btn_h - pad, btn_w, btn_h};
    return g;
}

class ShellController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    Section active_section() const { return active_; }
    FocusZone focus_zone() const { return focus_; }
    int rail_cursor() const { return rail_cursor_; }
    const PendingConfirm& confirmation() const { return confirm_; }

    PageMemory& page_memory(Section s) {
        return pages_[static_cast<size_t>(std::clamp(static_cast<int>(s), 0, kSectionCount - 1))];
    }
    const PageMemory& page_memory(Section s) const {
        return pages_[static_cast<size_t>(std::clamp(static_cast<int>(s), 0, kSectionCount - 1))];
    }

    bool is_rail_focused(int rail_idx) const {
        return focus_ == FocusZone::LeftRail && rail_cursor_ == rail_idx;
    }

    bool is_content_row_focused(int row_idx) const {
        return focus_ == FocusZone::Content && page_memory(active_).selected == row_idx;
    }

    void set_focus_zone(FocusZone z) { focus_ = z; }

    void arm_confirmation(std::string title_zh, std::string title_en, double now_sec, double timeout_sec = kConfirmTimeoutSec) {
        confirm_.active = true;
        confirm_.title_zh = std::move(title_zh);
        confirm_.title_en = std::move(title_en);
        confirm_.expires_at_sec = now_sec + (std::max)(1.0, timeout_sec);
        ++confirm_.generation;
        focus_ = FocusZone::ModalConfirm;
    }

    void clear_confirmation() {
        if (confirm_.active) {
            confirm_.active = false;
            confirm_.title_zh.clear();
            confirm_.title_en.clear();
            confirm_.expires_at_sec = 0.0;
            if (focus_ == FocusZone::ModalConfirm) {
                focus_ = FocusZone::Content;
            }
        }
    }

    bool tick_expiry(double now_sec) {
        if (confirm_.active && now_sec >= confirm_.expires_at_sec) {
            clear_confirmation();
            return true;
        }
        return false;
    }

    void on_close() {
        // Leaving Alvis always invalidates any pending confirmation while preserving per-page rows & filters.
        clear_confirmation();
    }

    void select_section(Section next) {
        if (next != active_) {
            clear_confirmation();
            active_ = next;
        }
        rail_cursor_ = static_cast<int>(active_);
    }

    void clamp_current_page(int total_rows, int visible_rows, int filter_count) {
        auto& pm = page_memory(active_);
        if (filter_count > 0) {
            pm.filter = std::clamp(pm.filter, 0, filter_count - 1);
        } else {
            pm.filter = 0;
        }
        if (total_rows <= 0) {
            return;
        }
        pm.selected = std::clamp(pm.selected, 0, total_rows - 1);
        pm.scroll_top = ui::logic::adjust_scroll_offset(pm.selected, pm.scroll_top, visible_rows, total_rows);
    }

    ShellCommand handle_input(const ShellInput& in, const ShellLayout& L, const PartyPanelGeometry& G,
                              float sc, int total_rows, int filter_count) {
        tick_expiry(in.now_sec);
        clamp_current_page(total_rows, G.list.visible_rows, filter_count);

        // 1. Modal confirmation gate takes highest priority; never leaks to background lists or rail.
        if (confirm_.active) {
            if (in.cancel) {
                clear_confirmation();
                return {CommandKind::Consumed, nullptr};
            }
            if (in.confirm) {
                if (in.now_sec >= confirm_.expires_at_sec) {
                    clear_confirmation();
                    return {CommandKind::Consumed, nullptr};
                }
                clear_confirmation();
                return {CommandKind::ConfirmAccepted, nullptr};
            }
            return {CommandKind::Consumed, nullptr};
        }

        auto& pm = page_memory(active_);

        // 2. Mouse clicks (explicit hit-testing against shared geometry — zero click-through).
        if (in.mouse_click && in.mouse_in_safe) {
            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, L.return_f2_btn)) {
                clear_confirmation();
                rail_cursor_ = kRailReturnF2Index;
                focus_ = FocusZone::LeftRail;
                return {CommandKind::ReturnToF2, nullptr};
            }
            if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, L.lang_btn)) {
                return {CommandKind::ToggleLanguage, nullptr};
            }
            for (int i = 0; i < kSectionCount; ++i) {
                if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y, L.nav_items[static_cast<size_t>(i)])) {
                    select_section(static_cast<Section>(i));
                    focus_ = FocusZone::LeftRail;
                    return {CommandKind::Consumed, nullptr};
                }
            }
            if (active_ == Section::Party) {
                for (int f = 0; f < filter_count; ++f) {
                    if (ui::logic::point_in_rect(in.mouse_x, in.mouse_y,
                                                 compute_filter_pill(G.filter_bar, f, filter_count, sc))) {
                        pm.filter = f;
                        focus_ = FocusZone::Content;
                        return {CommandKind::Consumed, nullptr};
                    }
                }
                const int hit = G.list.hit_row(in.mouse_x, in.mouse_y, pm.scroll_top, total_rows);
                if (hit >= 0) {
                    pm.selected = hit;
                    pm.scroll_top = ui::logic::adjust_scroll_offset(pm.selected, pm.scroll_top, G.list.visible_rows, total_rows);
                    focus_ = FocusZone::Content;
                    return {CommandKind::Consumed, nullptr};
                }
            } else {
                const auto& meta = section_meta(active_);
                if (meta.legacy_module_id && ui::logic::point_in_rect(in.mouse_x, in.mouse_y, G.shortcut_btn)) {
                    clear_confirmation();
                    focus_ = FocusZone::Content;
                    return {CommandKind::JumpLegacyModule, meta.legacy_module_id};
                }
            }
        }

        // 3. Mouse wheel scrolls ONLY when pointer is inside the active list viewport.
        if (std::fabs(in.mouse_wheel_y) > 0.001f && in.mouse_in_safe && active_ == Section::Party && total_rows > 0 &&
            ui::logic::point_in_rect(in.mouse_x, in.mouse_y, G.list.viewport)) {
            const int step = in.mouse_wheel_y > 0.f ? -1 : 1;
            const int max_top = (std::max)(0, total_rows - G.list.visible_rows);
            pm.scroll_top = std::clamp(pm.scroll_top + step, 0, max_top);
            pm.selected = std::clamp(pm.selected + step, 0, total_rows - 1);
            pm.scroll_top = ui::logic::adjust_scroll_offset(pm.selected, pm.scroll_top, G.list.visible_rows, total_rows);
            focus_ = FocusZone::Content;
            return {CommandKind::Consumed, nullptr};
        }

        // 4. Gamepad / Keyboard directional & button focus routing (Scheme 2 strict lock):
        //    - LeftRail: Up/Down moves along the 6 sections + Return F2; A locks into Content; B returns to F2 top bar.
        //    - Content: D-pad/stick stays strictly locked inside the active section; only B returns to LeftRail.
        if (focus_ == FocusZone::LeftRail) {
            if (in.up) {
                rail_cursor_ = (std::max)(0, rail_cursor_ - 1);
                if (rail_cursor_ < kSectionCount) select_section(static_cast<Section>(rail_cursor_));
                return {CommandKind::Consumed, nullptr};
            }
            if (in.down) {
                rail_cursor_ = (std::min)(kRailItemCount - 1, rail_cursor_ + 1);
                if (rail_cursor_ < kSectionCount) select_section(static_cast<Section>(rail_cursor_));
                return {CommandKind::Consumed, nullptr};
            }
            if (in.confirm) {
                if (rail_cursor_ == kRailReturnF2Index) {
                    clear_confirmation();
                    return {CommandKind::ReturnToF2, nullptr};
                }
                select_section(static_cast<Section>(rail_cursor_));
                focus_ = FocusZone::Content;
                return {CommandKind::Consumed, nullptr};
            }
            if (in.cancel) {
                clear_confirmation();
                return {CommandKind::ReturnToF2, nullptr};
            }
            return {CommandKind::None, nullptr};
        }

        // FocusZone::Content — never escapes back to LeftRail on directional Left; only B returns to LeftRail.
        if (in.cancel) {
            rail_cursor_ = static_cast<int>(active_);
            focus_ = FocusZone::LeftRail;
            return {CommandKind::Consumed, nullptr};
        }
        if (active_ == Section::Party) {
            if (in.action_x && filter_count > 1) {
                pm.filter = (pm.filter + 1) % filter_count;
                return {CommandKind::Consumed, nullptr};
            }
            if (in.up && total_rows > 0) {
                pm.selected = (std::max)(0, pm.selected - 1);
                pm.scroll_top = ui::logic::adjust_scroll_offset(pm.selected, pm.scroll_top, G.list.visible_rows, total_rows);
                return {CommandKind::Consumed, nullptr};
            }
            if (in.down && total_rows > 0) {
                pm.selected = (std::min)(total_rows - 1, pm.selected + 1);
                pm.scroll_top = ui::logic::adjust_scroll_offset(pm.selected, pm.scroll_top, G.list.visible_rows, total_rows);
                return {CommandKind::Consumed, nullptr};
            }
        } else if (in.confirm) {
            const auto& meta = section_meta(active_);
            if (meta.legacy_module_id) {
                clear_confirmation();
                return {CommandKind::JumpLegacyModule, meta.legacy_module_id};
            }
        }

        return {CommandKind::None, nullptr};
    }

private:
    Section active_ = Section::Party;
    FocusZone focus_ = FocusZone::Content;
    int rail_cursor_ = 0;
    std::array<PageMemory, kSectionCount> pages_{};
    PendingConfirm confirm_{};
};

// ---------------------------------------------------------------------------
// Read-Only Party ViewModel (P5-2B deliverable)
// ---------------------------------------------------------------------------

inline const char* driver_name_fallback(uint16_t id, bool english) {
    switch (id) {
        case 1: case 11: return english ? "Rex" : "莱克斯";
        case 2:          return english ? "Nia" : "尼娅";
        case 3: case 10: return english ? "Zeke" : "齐格";
        case 4:          return english ? "Tora" : "虎";
        case 5:          return english ? "Vandham" : "范达姆";
        case 6:          return english ? "Morag" : "梅勒芙";
        case 7: case 9: case 12: return english ? "Jin" : "真";
        case 8:          return english ? "Malos" : "灭";
        case 17:         return english ? "Lora" : "劳拉";
        case 18:         return english ? "Addam" : "阿德尔";
        case 19:         return english ? "Hugo" : "尤格";
        case 20:         return english ? "Jin" : "真";
        case 21:         return english ? "Haze" : "霞";
        case 22:         return english ? "Mythra" : "光";
        case 23:         return english ? "Minoth" : "米诺奇";
        case 24:         return english ? "Brighid" : "迦具土";
        case 25:         return english ? "Aegaeon" : "绵津见";
        default:         return nullptr;
    }
}

inline const char* blade_name_fallback(uint16_t id, bool english) {
    switch (id) {
        case 1001: case 1075: return english ? "Pyra" : "焰";
        case 1002:            return english ? "Mythra" : "光";
        case 1003: case 1074: return english ? "Pneuma" : "灵魂";
        case 1004:            return english ? "Dromarch" : "白虎";
        case 1005:            return english ? "Poppi alpha" : "花JS";
        case 1006:            return english ? "Poppi QT" : "花JK";
        case 1007:            return english ? "Poppi QTpi" : "花JD";
        case 1008:            return english ? "Roc" : "朱雀";
        case 1009: case 1103: return english ? "Brighid" : "迦具土";
        case 1010: case 1076: return english ? "Pandoria" : "彩歌";
        case 1011:            return english ? "Nia" : "尼娅";
        case 1014:            return english ? "Aegaeon" : "绵津见";
        case 1024:            return english ? "Praxis" : "水分";
        case 1025:            return english ? "Theory" : "星织";
        case 1106:            return english ? "Shulk" : "修尔克";
        case 1107:            return english ? "Fiora" : "菲奥伦";
        case 1108: case 1112: return english ? "Corvin" : "神八";
        case 1109:            return english ? "Crossette" : "火花的十字星";
        case 1111:            return english ? "Elma" : "艾尔玛";
        case 1124:            return english ? "Lora" : "劳拉";
        case 1125:            return english ? "Addam" : "阿德尔";
        case 1126:            return english ? "Hugo" : "尤格";
        case 1127:            return english ? "Jin" : "真";
        case 1128:            return english ? "Haze" : "霞";
        case 1129:            return english ? "Mythra" : "光";
        case 1130:            return english ? "Minoth" : "米诺奇";
        case 1131:            return english ? "Brighid" : "迦具土";
        case 1132:            return english ? "Aegaeon" : "绵津见";
        default:              return nullptr;
    }
}

struct PartyMemberRow {
    uint16_t driver_id = 0;
    int roster_slot = 0;  // 0..2 active, 3+ reserve
    bool active = false;
    bool leader = false;
    bool restricted = false;
    uint16_t level = 0;
    int face_cell = -1;
    uint16_t lead_blade_id = 0;
    std::array<uint16_t, 3> blades{};
    std::string name_zh;
    std::string name_en;
    std::array<std::string, 3> blade_zh{};
    std::array<std::string, 3> blade_en{};

    const std::string& display_name(bool english) const { return english ? name_en : name_zh; }
    const std::string& blade_name(size_t i, bool english) const { return english ? blade_en[i] : blade_zh[i]; }
};

struct PartyViewModel {
    bool valid = false;
    bool in_game = false;
    bool is_torna = false;
    bool irregular = false;
    uint32_t chapter = 0;
    bool ng_plus = false;
    uint8_t unlocked_blade_slots = 1;
    std::vector<PartyMemberRow> rows;

    std::vector<int> filtered_indices(PartyFilter filter) const {
        std::vector<int> out;
        out.reserve(rows.size());
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const auto& r = rows[static_cast<size_t>(i)];
            if (filter == PartyFilter::Active && !r.active) continue;
            if (filter == PartyFilter::Reserve && r.active) continue;
            out.push_back(i);
        }
        return out;
    }

    int active_count() const {
        int n = 0;
        for (const auto& r : rows) if (r.active) ++n;
        return n;
    }

    int reserve_count() const {
        int n = 0;
        for (const auto& r : rows) if (!r.active) ++n;
        return n;
    }
};

inline std::string resolve_blade_label(const codex::LiveProgressSnapshot& snap, uint16_t bid, bool english) {
    if (!bid) return english ? "Empty" : "空位";
    if (const char* known = blade_name_fallback(bid, english)) return known;
    for (const auto& cb : snap.live_common_blades) {
        if (cb.id == bid && !cb.name.empty()) return cb.name;
    }
    return (english ? "Blade #" : "异刃 #") + std::to_string(bid);
}

template <typename ResolveBladeFn>
inline PartyViewModel build_party_view_model_with_names(const codex::LiveProgressSnapshot& snap,
                                                        ResolveBladeFn&& resolve_blade) {
    PartyViewModel vm{};
    vm.valid = snap.valid;
    vm.in_game = snap.in_game;
    vm.is_torna = snap.is_torna;
    vm.irregular = snap.roster.irregular;
    vm.chapter = snap.chapter;
    vm.ng_plus = snap.ng_plus;
    vm.unlocked_blade_slots = snap.unlocked_slots ? snap.unlocked_slots : 1u;

    if (!snap.valid) return vm;

    auto push_driver = [&](uint16_t did, int slot_idx) {
        if (!did) return;
        PartyMemberRow row{};
        row.driver_id = did;
        row.roster_slot = slot_idx;
        row.active = slot_idx < 3;
        row.leader = slot_idx == 0;
        row.face_cell = party::driver_face_cell(did);
        if (did < snap.roster.restricted.size()) {
            row.restricted = snap.roster.restricted[did];
        }
        if (const auto it = snap.driver_status.find(did); it != snap.driver_status.end()) {
            row.level = it->second.level;
        }
        if (const char* zh = driver_name_fallback(did, false)) row.name_zh = zh;
        else row.name_zh = "御刃者 #" + std::to_string(did);
        if (const char* en = driver_name_fallback(did, true)) row.name_en = en;
        else row.name_en = "Driver #" + std::to_string(did);

        if (snap.is_torna) {
            if (did < snap.party_slots.size()) {
                row.blades = snap.party_slots[did];
            } else if (const auto it = snap.driver_status.find(did); it != snap.driver_status.end()) {
                row.blades = it->second.blades;
            }
            if (const auto it = snap.driver_status.find(did); it != snap.driver_status.end() && it->second.lead_blade) {
                row.lead_blade_id = it->second.lead_blade;
            } else {
                row.lead_blade_id = row.blades[0];
            }
        } else if (did < snap.roster.gear.size()) {
            const auto& g = snap.roster.gear[did];
            for (size_t b = 0; b < 3; ++b) {
                row.blades[b] = g.blades[b];
            }
            const unsigned lead_idx = snap.roster.normal_lead(did);
            if (lead_idx < g.blades.size()) {
                row.lead_blade_id = g.blades[lead_idx];
            }
        } else if (did < snap.party_slots.size()) {
            row.blades = snap.party_slots[did];
            row.lead_blade_id = row.blades[0];
        }

        // Fall back to party_slots if roster.gear is empty (e.g. title-screen save preview).
        if (!row.blades[0] && !row.blades[1] && !row.blades[2] && did < snap.party_slots.size()) {
            row.blades = snap.party_slots[did];
            if (!row.lead_blade_id) row.lead_blade_id = row.blades[0];
        }

        for (size_t b = 0; b < 3; ++b) {
            row.blade_zh[b] = resolve_blade(row.blades[b], false);
            row.blade_en[b] = resolve_blade(row.blades[b], true);
        }
        vm.rows.push_back(std::move(row));
    };

    bool any_roster = false;
    for (int i = 0; i < static_cast<int>(snap.roster.members.size()); ++i) {
        if (snap.roster.members[static_cast<size_t>(i)] != 0u) {
            any_roster = true;
            push_driver(snap.roster.members[static_cast<size_t>(i)], i);
        }
    }
    if (!any_roster) {
        for (int i = 0; i < static_cast<int>(snap.active_party_drivers.size()); ++i) {
            push_driver(snap.active_party_drivers[static_cast<size_t>(i)], i);
        }
    }
    return vm;
}

inline PartyViewModel build_party_view_model(const codex::LiveProgressSnapshot& snap) {
    return build_party_view_model_with_names(
        snap, [&](uint16_t bid, bool en) { return resolve_blade_label(snap, bid, en); });
}

}  // namespace xc2::alvis::shell
