// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable P5-5 Inventory Management & default-enabled P4.3 Bulk Clearance Sell logic:
//   - High-density scrollable long list across all 19 XC2 categories
//   - Filter (Owned / All / Missing / Equipped / Spare / Favorites / Marked for Sell)
//   - Sort (Id / Pinyin Name / Quantity / Rarity / Price / Effect Asc / Effect Desc)
//   - Pinyin initials / bilingual text / wearer-name search
//   - Favorites (auto-protects from clearance sell)
//   - P4.3 Bulk Clearance Sell (enabled by default without Logos gate; strictly blocks NoSell,
//     unsellable categories, favorites, and equipped gear; native 50% Gold payout + 999,999,999 cap
//     + 20s confirmation timeout & epoch drift guard)
// Zero Vulkan or Guest dependencies.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/inventory.h"
#include "alvis/xc2_alvis_shell_logic.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xc2::alvis::inventory_ui {

using Rect2D = shell::Rect2D;

struct CategoryInfo {
    uint32_t code;
    const char* zh;
    const char* en;
    const char* badge_zh;
    const char* badge_en;
    uint32_t color;
};

inline constexpr std::array<CategoryInfo, 19> kCategories{{
    {0,  "全部分类",   "All Items",    "全", "A", 0x5CE8FFFFu},
    {2,  "饰品",       "Accessories",  "饰", "A", 0xF5D27AFFu},
    {3,  "辅助核心",   "Aux Cores",    "核", "X", 0x70DEEDFFu},
    {9,  "未精炼核心", "Unrefined",    "未", "U", 0x4FD1C5FFu},
    {1,  "核心晶片",   "Core Chips",   "晶", "C", 0x60A5FAFFu},
    {10, "收纳包",     "Pouch",        "包", "P", 0x7CE8B5FFu},
    {7,  "收藏道具",   "Collectibles", "藏", "L", 0xA3E635FFu},
    {8,  "珍宝",       "Treasure",     "珍", "T", 0xF5A855FFu},
    {5,  "气瓶",       "Cylinders",    "瓶", "S", 0x94A3B8FFu},
    {11, "核心水晶",   "Crystals",     "水", "K", 0xC084FCFFu},
    {12, "增幅器",     "Boosters",     "增", "B", 0xFB7185FFu},
    {6,  "贵重品",     "Key Items",    "贵", "!", 0xFDE047FFu},
    {14, "情报",       "Info",         "情", "i", 0x38BDF8FFu},
    {15, "事件物品",   "Events",       "事", "E", 0xCBD5E1FFu},
    {16, "花·职阶",    "Role CPU",     "花", "H", 0xF472B6FFu},
    {17, "花·属性",    "Element",      "花", "H", 0xF472B6FFu},
    {18, "花·武技",    "Arts",         "花", "H", 0xF472B6FFu},
    {19, "花·必杀技",  "Specials",     "花", "H", 0xF472B6FFu},
    {20, "花·技能",    "Skills",       "花", "H", 0xF472B6FFu},
}};

inline const CategoryInfo& category_info(uint32_t code) {
    for (const auto& c : kCategories) {
        if (c.code == code) return c;
    }
    return kCategories[0];
}

inline const char* filter_label(::alvis::bag::Filter f, bool en) {
    using F = ::alvis::bag::Filter;
    switch (f) {
        case F::Owned:     return en ? "Owned" : "仅持有";
        case F::All:       return en ? "All" : "全部图鉴";
        case F::Missing:   return en ? "Missing" : "未持有";
        case F::Equipped:  return en ? "Equipped" : "已穿戴";
        case F::Spare:     return en ? "Spare" : "仅闲置";
        case F::Favorites: return en ? "Favorites" : "已收藏";
        case F::Marked:    return en ? "Sell Queue" : "待清仓";
        default:           return en ? "Owned" : "仅持有";
    }
}

inline const char* sort_label(::alvis::bag::Sort s, bool en) {
    using S = ::alvis::bag::Sort;
    switch (s) {
        case S::Newest:     return en ? "Newest" : "从新到旧";
        case S::Owner:      return en ? "By Owner" : "按占用者";
        case S::Id:         return en ? "ID" : "编号";
        case S::Name:       return en ? "Name / Pinyin" : "名称拼音";
        case S::Quantity:   return en ? "Qty" : "数量";
        case S::Rarity:     return en ? "Rarity" : "稀有度";
        case S::Price:      return en ? "Price" : "价格";
        case S::EffectAsc:  return en ? "Effect Asc" : "效果升序";
        case S::EffectDesc: return en ? "Effect Desc" : "效果降序";
        default:            return en ? "Newest" : "从新到旧";
    }
}

enum class SellBlockReason : uint8_t {
    Sellable = 0,
    ZeroStock = 1,
    Favorited = 2,
    NoSellFlag = 3,
    UnsellableCategory = 4,
    ZeroPrice = 5,
    AllEquipped = 6,
};

inline SellBlockReason inspect_sell_block(const ::alvis::bag::Item& item, const ::alvis::bag::Stock& st,
                                          const ::alvis::bag::Selection& favorites) {
    if (!st.count) return SellBlockReason::ZeroStock;
    if (favorites.contains(item.id)) return SellBlockReason::Favorited;
    if (item.no_sell) return SellBlockReason::NoSellFlag;
    if (!::alvis::bag::sellable_category(item.category)) return SellBlockReason::UnsellableCategory;
    if (!item.price) return SellBlockReason::ZeroPrice;
    if (item.gear && st.copies <= st.equipped) return SellBlockReason::AllEquipped;
    return SellBlockReason::Sellable;
}

inline const char* sell_block_label(SellBlockReason r, bool en) {
    switch (r) {
        case SellBlockReason::Sellable:           return en ? "Sellable (50% native Gold)" : "可卖出（原生 50% 金币）";
        case SellBlockReason::ZeroStock:          return en ? "Not owned" : "当前未持有";
        case SellBlockReason::Favorited:          return en ? "Blocked: Favorited item protected" : "已拦截：收藏保护中";
        case SellBlockReason::NoSellFlag:         return en ? "Blocked: Native NoSell flag" : "已拦截：原生禁售物品（NoSell）";
        case SellBlockReason::UnsellableCategory: return en ? "Blocked: Non-sellable category" : "已拦截：不可售品类";
        case SellBlockReason::ZeroPrice:          return en ? "Blocked: Zero native value" : "已拦截：原生价值为 0";
        case SellBlockReason::AllEquipped:        return en ? "Blocked: All copies currently equipped" : "已拦截：全部副本已穿戴";
    }
    return "";
}

// ---------------------------------------------------------------------------
// Shared Two-Column Layout Geometry for Inventory
// ---------------------------------------------------------------------------

struct InventoryLayout {
    Rect2D toolbar{};
    Rect2D cat_pill{};
    Rect2D filter_pill{};
    Rect2D sort_pill{};
    Rect2D search_box{};
    Rect2D clear_search_btn{};
    Rect2D sell_mode_btn{};
    Rect2D left_card{};
    Rect2D right_card{};
    shell::ListMetrics list{};
    // Right card action buttons
    Rect2D fav_btn{};
    Rect2D mark_sell_btn{};
    Rect2D select_all_btn{};
    Rect2D review_sell_btn{};
    Rect2D cancel_sell_btn{};
    shell::ListMetrics review_list{};
};

inline InventoryLayout compute_inventory_layout(const Rect2D& workspace, float sc, bool compact) {
    InventoryLayout L{};
    const float s = sc > 0.01f ? sc : 1.0f;
    const float tb_h = (compact ? 36.f : 42.f) * s;
    L.toolbar = {workspace.x, workspace.y, workspace.w, tb_h};

    const float gap = 8.f * s;
    const float cat_w = (compact ? 142.f : 168.f) * s;
    const float flt_w = (compact ? 120.f : 142.f) * s;
    const float srt_w = (compact ? 126.f : 150.f) * s;
    const float sell_w = (compact ? 148.f : 176.f) * s;
    const float clr_w = (compact ? 54.f : 64.f) * s;
    const float srch_w = (std::max)(120.f * s, workspace.w - cat_w - flt_w - srt_w - sell_w - clr_w - gap * 5.f);

    float x = workspace.x;
    L.cat_pill = {x, workspace.y, cat_w, tb_h}; x += cat_w + gap;
    L.filter_pill = {x, workspace.y, flt_w, tb_h}; x += flt_w + gap;
    L.sort_pill = {x, workspace.y, srt_w, tb_h}; x += srt_w + gap;
    L.search_box = {x, workspace.y, srch_w, tb_h}; x += srch_w + gap;
    L.clear_search_btn = {x, workspace.y, clr_w, tb_h}; x += clr_w + gap;
    L.sell_mode_btn = {x, workspace.y, sell_w, tb_h};

    const float body_y = workspace.y + tb_h + (compact ? 10.f : 14.f) * s;
    const float body_h = (std::max)(120.f * s, workspace.y + workspace.h - body_y);
    const auto split = shell::split_two_col({workspace.x, body_y, workspace.w, body_h}, 0.59f, (compact ? 14.f : 18.f) * s);
    L.left_card = split.left;
    L.right_card = split.right;

    const float pad = (compact ? 12.f : 16.f) * s;
    const float hdr_h = (compact ? 30.f : 34.f) * s;
    L.list = shell::compute_list_metrics(
        {L.left_card.x + pad, L.left_card.y + pad + hdr_h, L.left_card.w - pad * 2.f,
         (std::max)(60.f * s, L.left_card.h - pad * 2.f - hdr_h)},
        (compact ? 40.f : 46.f) * s, 4.f * s);

    const float btn_h = (compact ? 34.f : 38.f) * s;
    const float rw = L.right_card.w - pad * 2.f;
    const float half = (rw - 8.f * s) * 0.5f;
    const float row2_y = L.right_card.y + L.right_card.h - pad - btn_h;
    const float row1_y = row2_y - btn_h - 8.f * s;
    L.fav_btn         = {L.right_card.x + pad, row1_y, half, btn_h};
    L.mark_sell_btn   = {L.right_card.x + pad + half + 8.f * s, row1_y, half, btn_h};
    L.select_all_btn  = {L.right_card.x + pad, row2_y, half, btn_h};
    L.review_sell_btn = {L.right_card.x + pad + half + 8.f * s, row2_y, half, btn_h};
    L.cancel_sell_btn = L.select_all_btn;

    const float rev_y = L.right_card.y + (compact ? 124.f : 146.f) * s;
    const float rev_h = (std::max)(56.f * s, row1_y - rev_y - 10.f * s);
    L.review_list = shell::compute_list_metrics({L.right_card.x + pad, rev_y, rw, rev_h},
                                                (compact ? 28.f : 32.f) * s, 4.f * s);
    return L;
}

// ---------------------------------------------------------------------------
// Inventory Controller (High-Density Browser + Default-Enabled P4.3 Bulk Sell)
// ---------------------------------------------------------------------------

enum class InventoryPhase : uint8_t {
    Browse = 0,
    SellSelect = 1,
    SellReview = 2,
    Pending = 3,
};

enum class InventoryCommandKind : uint8_t {
    None = 0,
    Consumed = 1,
    ToggleFavorite = 2,
    SubmitBulkSell = 3,
};

struct InventoryCommand {
    InventoryCommandKind kind = InventoryCommandKind::None;
    uint32_t item_id = 0;
    ::alvis::bag::SellPlan sell_plan{};
};

class InventoryController {
public:
    static constexpr double kConfirmTimeoutSec = 20.0;

    InventoryPhase phase() const { return phase_; }
    bool is_modal() const { return phase_ == InventoryPhase::SellReview || phase_ == InventoryPhase::Pending; }
    bool in_sell_flow() const { return phase_ != InventoryPhase::Browse; }
    bool search_typing() const { return search_typing_; }
    int category_index() const { return cat_index_; }
    const ::alvis::bag::Query& query() const { return query_; }
    const std::vector<uint32_t>& rows() const { return rows_; }
    int selected() const { return selected_; }
    int scroll_top() const { return scroll_top_; }
    int review_scroll() const { return review_scroll_; }
    const ::alvis::bag::Selection& sell_marked() const { return sell_marked_; }
    const ::alvis::bag::SellPlan& sell_plan() const { return sell_plan_; }
    const std::string& notice(bool en) const { return en ? notice_en_ : notice_zh_; }
    bool notice_warn() const { return notice_warn_; }

    uint32_t selected_item_id() const {
        return (selected_ >= 0 && selected_ < static_cast<int>(rows_.size()))
                   ? rows_[static_cast<size_t>(selected_)]
                   : 0u;
    }

    double remaining_confirm_sec(double now_sec) const {
        if (phase_ != InventoryPhase::SellReview) return 0.0;
        return (std::max)(0.0, expires_at_sec_ - now_sec);
    }

    void set_notice(std::string zh, std::string en, bool warn = false) {
        notice_zh_ = std::move(zh);
        notice_en_ = std::move(en);
        notice_warn_ = warn;
    }

    void set_search_typing(bool on) { search_typing_ = on; }

    void set_search_text(std::string text) {
        query_.text = std::move(text);
        selected_ = 0;
        scroll_top_ = 0;
    }

    bool apply_search_keys(const std::string& keys) {
        if (keys.empty()) return false;
        for (char ch : keys) {
            if (ch == '\b') {
                if (!query_.text.empty()) {
                    size_t n = query_.text.size() - 1;
                    while (n > 0 && (static_cast<uint8_t>(query_.text[n]) & 0xC0u) == 0x80u) --n;
                    query_.text.resize(n);
                }
            } else if (static_cast<unsigned char>(ch) >= 0x20u && query_.text.size() < 64) {
                query_.text.push_back(ch);
            }
        }
        selected_ = 0;
        scroll_top_ = 0;
        return true;
    }

    void cycle_category(int step) {
        const int n = static_cast<int>(kCategories.size());
        cat_index_ = ((cat_index_ + step) % n + n) % n;
        query_.category = kCategories[static_cast<size_t>(cat_index_)].code;
        selected_ = 0;
        scroll_top_ = 0;
    }

    void set_category_code(uint32_t code) {
        for (int i = 0; i < static_cast<int>(kCategories.size()); ++i) {
            if (kCategories[static_cast<size_t>(i)].code == code) {
                cat_index_ = i;
                query_.category = code;
                selected_ = 0;
                scroll_top_ = 0;
                return;
            }
        }
    }

    void cycle_filter() {
        const int next = (static_cast<int>(query_.filter) + 1) % static_cast<int>(::alvis::bag::Filter::Count);
        set_filter(static_cast<::alvis::bag::Filter>(next));
    }

    void set_filter(::alvis::bag::Filter f) {
        query_.filter = f;
        if (f == ::alvis::bag::Filter::Equipped && query_.sort == ::alvis::bag::Sort::Newest) {
            query_.sort = ::alvis::bag::Sort::Owner;
        }
        selected_ = 0;
        scroll_top_ = 0;
    }

    void cycle_sort() {
        const int next = (static_cast<int>(query_.sort) + 1) % static_cast<int>(::alvis::bag::Sort::Count);
        query_.sort = static_cast<::alvis::bag::Sort>(next);
        selected_ = 0;
        scroll_top_ = 0;
    }

    void set_sort(::alvis::bag::Sort s) {
        query_.sort = s;
        selected_ = 0;
        scroll_top_ = 0;
    }

    void rebuild(const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                 const ::alvis::bag::Selection& favorites, const std::map<uint32_t, std::string>& owner_names,
                 bool english, int visible_rows, bool keep_selection = true) {
        const uint32_t prev_id = keep_selection ? selected_item_id() : 0u;
        query_.english = english;
        // Strip any favorited items out of sell_marked immediately (favorites are permanently protected).
        for (auto it = sell_marked_.begin(); it != sell_marked_.end();) {
            if (favorites.contains(*it)) it = sell_marked_.erase(it);
            else ++it;
        }
        rows_ = ::alvis::bag::search(catalog, stock, query_, favorites, sell_marked_, owner_names);
        if (rows_.empty()) {
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
        if (prev_id) {
            auto found = std::find(rows_.begin(), rows_.end(), prev_id);
            selected_ = (found != rows_.end()) ? static_cast<int>(found - rows_.begin()) : 0;
        } else {
            selected_ = std::clamp(selected_, 0, static_cast<int>(rows_.size()) - 1);
        }
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_, scroll_top_, (std::max)(1, visible_rows),
                                                      static_cast<int>(rows_.size()));
    }

    void select_row(int idx, int visible_rows) {
        if (rows_.empty()) {
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
        selected_ = std::clamp(idx, 0, static_cast<int>(rows_.size()) - 1);
        scroll_top_ = ui::logic::adjust_scroll_offset(selected_, scroll_top_, (std::max)(1, visible_rows),
                                                      static_cast<int>(rows_.size()));
    }

    void scroll_review(int delta, int visible_rows) {
        const int max_top = (std::max)(0, static_cast<int>(sell_plan_.lines.size()) - (std::max)(1, visible_rows));
        review_scroll_ = std::clamp(review_scroll_ + delta, 0, max_top);
    }

    // Default-enabled P4.3 Bulk Clearance Sell entry (requires NO Logos permission!).
    void enter_sell_mode(const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                         const ::alvis::bag::Selection& favorites,
                         const std::map<uint32_t, std::string>& owner_names, bool english, int visible_rows) {
        phase_ = InventoryPhase::SellSelect;
        sell_marked_.clear();
        sell_plan_ = {};
        review_scroll_ = 0;
        search_typing_ = false;
        if (query_.filter == ::alvis::bag::Filter::Owned || query_.filter == ::alvis::bag::Filter::All ||
            query_.filter == ::alvis::bag::Filter::Missing) {
            query_.filter = ::alvis::bag::Filter::Spare;
            if (query_.sort == ::alvis::bag::Sort::Newest || query_.sort == ::alvis::bag::Sort::Id)
                query_.sort = ::alvis::bag::Sort::EffectAsc;
            rebuild(catalog, stock, favorites, owner_names, english, visible_rows, false);
            if (rows_.empty()) {
                query_.filter = ::alvis::bag::Filter::Owned;
                rebuild(catalog, stock, favorites, owner_names, english, visible_rows, false);
            }
        }
        set_notice("已进入批量清仓模式：自动拦截禁售、收藏、不可售品类与已穿戴装备",
                   "Bulk sell mode: NoSell, favorites, unsellable categories & equipped gear are protected.", false);
    }

    void exit_sell_mode() {
        phase_ = InventoryPhase::Browse;
        sell_marked_.clear();
        sell_plan_ = {};
        review_scroll_ = 0;
        expires_at_sec_ = 0.0;
    }

    bool toggle_sell_mark(uint32_t item_id, const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                          const ::alvis::bag::Selection& favorites) {
        if (!item_id || !catalog.contains(item_id)) return false;
        if (sell_marked_.erase(item_id)) {
            notice_zh_.clear();
            notice_en_.clear();
            return true;
        }
        const auto& item = catalog.at(item_id);
        const auto& st = ::alvis::bag::lookup(stock, item_id);
        const auto reason = inspect_sell_block(item, st, favorites);
        if (reason != SellBlockReason::Sellable) {
            set_notice(sell_block_label(reason, false), sell_block_label(reason, true), true);
            return false;
        }
        if (sell_marked_.size() >= ::alvis::bag::SellPlan::kMaxLines) {
            set_notice("单次批量清仓最多选择 64 种物品", "Bulk sell supports at most 64 item lines per batch.", true);
            return false;
        }
        sell_marked_.insert(item_id);
        if (phase_ == InventoryPhase::Browse) phase_ = InventoryPhase::SellSelect;
        notice_zh_.clear();
        notice_en_.clear();
        return true;
    }

    size_t select_all_visible_sellable(const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                                       const ::alvis::bag::Selection& favorites) {
        size_t added = 0;
        for (uint32_t id : rows_) {
            if (sell_marked_.size() >= ::alvis::bag::SellPlan::kMaxLines) {
                set_notice("已达单批 64 种清仓上限", "Reached 64-line bulk sell batch limit.", true);
                break;
            }
            auto it = catalog.find(id);
            if (it == catalog.end()) continue;
            if (::alvis::bag::sellable_quantity(it->second, ::alvis::bag::lookup(stock, id), favorites) > 0u) {
                if (sell_marked_.insert(id).second) ++added;
            }
        }
        if (added > 0) {
            phase_ = InventoryPhase::SellSelect;
            set_notice("已勾选 " + std::to_string(added) + " 项可清仓物品（已自动跳过受保护项）",
                       "Marked " + std::to_string(added) + " sellable items (protected items skipped).", false);
        } else if (sell_marked_.empty()) {
            set_notice("当前筛选结果中没有可安全清仓的物品", "No sellable unprotected items in current view.", true);
        }
        return added;
    }

    uint64_t marked_gold_preview(const ::alvis::bag::Catalog& catalog, const ::alvis::bag::Holdings& stock,
                                 const ::alvis::bag::Selection& favorites) const {
        uint64_t sum = 0;
        for (uint32_t id : sell_marked_) {
            auto it = catalog.find(id);
            if (it == catalog.end()) continue;
            const uint32_t qty = ::alvis::bag::sellable_quantity(it->second, ::alvis::bag::lookup(stock, id), favorites);
            sum += static_cast<uint64_t>(qty) * static_cast<uint64_t>(::alvis::bag::sell_unit_price(it->second));
        }
        return sum;
    }

    bool begin_sell_review(uint64_t epoch, bool ready, uint32_t gold_before, const ::alvis::bag::Catalog& catalog,
                           const ::alvis::bag::Holdings& stock, const ::alvis::bag::Selection& favorites,
                           double now_sec) {
        if (!ready || !epoch) {
            set_notice("需进入实时大地图可编辑状态后方可清仓卖出", "Requires editable live field to sell.", true);
            return false;
        }
        ::alvis::bag::SellPlan p{::alvis::Title::XC2, epoch, gold_before, {}};
        for (uint32_t id : sell_marked_) {
            auto it = catalog.find(id);
            if (it == catalog.end()) continue;
            const auto& item = it->second;
            const auto& st = ::alvis::bag::lookup(stock, id);
            const uint32_t qty = ::alvis::bag::sellable_quantity(item, st, favorites);
            const uint32_t unit = ::alvis::bag::sell_unit_price(item);
            if (qty > 0u && unit > 0u) {
                p.lines.push_back({id, st.count, qty, unit, item.gear});
            }
        }
        if (!p.valid(::alvis::Title::XC2, epoch, catalog, stock, favorites)) {
            set_notice(p.lines.empty() ? "未勾选任何可卖出物品" : "库存状态变化，请重新勾选",
                       p.lines.empty() ? "No sellable items marked." : "Inventory state changed; re-mark items.", true);
            return false;
        }
        sell_plan_ = std::move(p);
        review_scroll_ = 0;
        expires_at_sec_ = now_sec + kConfirmTimeoutSec;
        phase_ = InventoryPhase::SellReview;
        notice_zh_.clear();
        notice_en_.clear();
        return true;
    }

    InventoryCommand confirm_sell(uint64_t epoch, bool ready, const ::alvis::bag::Catalog& catalog,
                                  const ::alvis::bag::Holdings& stock, const ::alvis::bag::Selection& favorites,
                                  double now_sec) {
        if (phase_ != InventoryPhase::SellReview) return {InventoryCommandKind::None, 0, {}};
        if (!ready || !epoch || now_sec > expires_at_sec_ ||
            !sell_plan_.valid(::alvis::Title::XC2, epoch, catalog, stock, favorites)) {
            phase_ = InventoryPhase::SellSelect;
            sell_plan_ = {};
            set_notice("状态已变化或 20 秒复核已超时，未执行卖出",
                       "State changed or 20s review expired; nothing sold.", true);
            return {InventoryCommandKind::Consumed, 0, {}};
        }
        InventoryCommand cmd{};
        cmd.kind = InventoryCommandKind::SubmitBulkSell;
        cmd.sell_plan = sell_plan_;
        phase_ = InventoryPhase::Pending;
        return cmd;
    }

    void sync_live(uint64_t epoch, bool ready, bool pending_in_bridge, const ::alvis::bag::Catalog& catalog,
                   const ::alvis::bag::Holdings& stock, const ::alvis::bag::Selection& favorites, double now_sec) {
        if (last_epoch_ != 0 && epoch != last_epoch_) {
            sell_marked_.clear();
            sell_plan_ = {};
            if (phase_ == InventoryPhase::SellReview) phase_ = InventoryPhase::SellSelect;
        }
        last_epoch_ = epoch;

        if (phase_ == InventoryPhase::Pending && !pending_in_bridge) {
            sell_marked_.clear();
            sell_plan_ = {};
            phase_ = InventoryPhase::SellSelect;
        }
        if (phase_ == InventoryPhase::SellReview &&
            (!ready || !epoch || now_sec > expires_at_sec_ ||
             !sell_plan_.valid(::alvis::Title::XC2, epoch, catalog, stock, favorites))) {
            sell_plan_ = {};
            phase_ = InventoryPhase::SellSelect;
            set_notice("复核超时或库存变动，已自动取消清仓确认", "Review expired or stock changed; sell cancelled.", true);
        }
    }

    void on_leave_section() {
        search_typing_ = false;
        if (phase_ == InventoryPhase::SellReview) {
            sell_plan_ = {};
            phase_ = InventoryPhase::SellSelect;
        }
    }

private:
    InventoryPhase phase_ = InventoryPhase::Browse;
    int cat_index_ = 0;
    ::alvis::bag::Query query_{};
    bool search_typing_ = false;
    std::vector<uint32_t> rows_;
    int selected_ = 0;
    int scroll_top_ = 0;
    int review_scroll_ = 0;
    ::alvis::bag::Selection sell_marked_;
    ::alvis::bag::SellPlan sell_plan_{};
    double expires_at_sec_ = 0.0;
    uint64_t last_epoch_ = 0;
    std::string notice_zh_;
    std::string notice_en_;
    bool notice_warn_ = false;
};

}  // namespace xc2::alvis::inventory_ui
