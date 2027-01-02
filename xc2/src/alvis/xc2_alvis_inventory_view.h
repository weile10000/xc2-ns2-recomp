// SPDX-License-Identifier: GPL-3.0-or-later
// Pure read-only Fusion V1 renderer for Alvis P5-5 Inventory Management & P4.3 Bulk Clearance Sell.
#pragma once

#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_alvis_inventory_logic.h"
#include "alvis/xc2_alvis_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace xc2::alvis::inventory_ui {

struct InventoryViewData {
    const InventoryController* ctrl = nullptr;
    const ::alvis::bag::Catalog* catalog = nullptr;
    const ::alvis::bag::Holdings* stock = nullptr;
    const ::alvis::bag::Selection* favorites = nullptr;
    uint32_t gold = 0;
    bool ready = false;
    bool catalog_ready = false;
    uint64_t epoch = 0;
    int focus_subzone = 0;  // 0=list, 1=top toolbar(0..5), 2=right actions(0..3)
    int sub_cursor = 0;
};

namespace detail {

inline void draw_item_icon(const nxrt::gfx::CanvasBuildCtx& c, const ui::WilayAtlas* item_atlas, float x, float y,
                           float sz, uint32_t cat, uint16_t icon_id, bool english, float alpha) {
    const auto& info = category_info(cat);
    const uint32_t col = info.color;
    const int cell = theme::all_item_cell(cat, icon_id);
    if (theme::draw_all_item_cell(c, item_atlas, cell, {x, y, sz, sz}, alpha, col,
                                  (col & 0xFFFFFF00u) | 0x26u, (col & 0xFFFFFF00u) | 0x12u,
                                  (col & 0xFFFFFF00u) | 0xCCu, sz * 0.22f)) {
        return;
    }
    theme::fill_rect(c, {x, y, sz, sz}, (col & 0xFFFFFF00u) | 0x34u, (col & 0xFFFFFF00u) | 0x18u, alpha,
                     (col & 0xFFFFFF00u) | 0xDDu, sz * 0.22f, 1.1f * c.scale);
    const char* glyph = english ? info.badge_en : info.badge_zh;
    const float fsz = sz * 0.58f;
    float tw = 0.f, th = 0.f;
    c.measure_text(fsz, glyph, &tw, &th);
    c.text(x + (sz - tw) * 0.5f, y + (sz - th) * 0.5f, fsz, theme::with_alpha(col, alpha), glyph);
}

inline void draw_rarity_diamonds(const nxrt::gfx::CanvasBuildCtx& c, float x, float y, float sz, uint32_t rarity,
                                 float alpha) {
    const int stars = rarity >= 2u ? 3 : rarity == 1u ? 2 : 1;
    const uint32_t col = stars == 3 ? theme::kGold : stars == 2 ? theme::kCyan : theme::kDim;
    const float gap = sz * 0.35f;
    for (int i = 0; i < stars; ++i) {
        theme::fill_rect(c, {x + static_cast<float>(i) * (sz + gap), y, sz, sz}, col, (col & 0xFFFFFF00u) | 0xCCu,
                         alpha, 0xFFFFFF99u, sz * 0.45f, 0.8f);
    }
}

inline std::string resolve_wearer_name(const guide::world::Index* db, const codex::LiveProgressSnapshot& live,
                                       uint32_t owner_id, bool en) {
    if (owner_id < 1001) {
        if (const char* n = shell::driver_name_fallback(static_cast<uint16_t>(owner_id), en)) return n;
        return (en ? "Driver #" : "御刃者 #") + std::to_string(owner_id);
    }
    return blades_ui::detail::resolve_blade_name(db, live, static_cast<uint16_t>(owner_id), en);
}

}  // namespace detail

inline void draw_inventory_workspace(const nxrt::gfx::CanvasBuildCtx& c, const Rect2D& workspace, float sc, bool compact,
                                     float alpha, const shell::ShellController& shell_ctrl,
                                     const InventoryViewData& data, const codex::LiveProgressSnapshot& live,
                                     const guide::world::Index* db, double now_sec, bool english,
                                     const ui::WilayAtlas* item_atlas = nullptr) {
    static const InventoryController kDefCtrl{};
    static const ::alvis::bag::Catalog kDefCatalog{};
    static const ::alvis::bag::Holdings kDefStock{};
    static const ::alvis::bag::Selection kDefFavs{};

    const auto& ctrl = data.ctrl ? *data.ctrl : kDefCtrl;
    const auto& catalog = data.catalog ? *data.catalog : kDefCatalog;
    const auto& stock = data.stock ? *data.stock : kDefStock;
    const auto& favs = data.favorites ? *data.favorites : kDefFavs;

    const auto L = compute_inventory_layout(workspace, sc, compact);
    const float pad = (compact ? 12.f : 16.f) * sc;
    const bool content_focus = (shell_ctrl.focus_zone() == shell::FocusZone::Content) && !ctrl.is_modal();
    const int fz = data.focus_subzone;
    const int sc_cur = data.sub_cursor;

    // 1. Top Toolbar: Category | Filter | Sort | Search (Pinyin / Name / Owner) | Clear | Bulk Sell Toggle
    const auto& cat = category_info(ctrl.query().category);
    const std::string cat_lbl = (english ? "Cat: " : "分类：") + std::string(english ? cat.en : cat.zh);
    const std::string flt_lbl = (english ? "Filter: " : "筛选：") + std::string(filter_label(ctrl.query().filter, english));
    const std::string srt_lbl = (english ? "Sort: " : "排序：") + std::string(sort_label(ctrl.query().sort, english));
    theme::draw_pill(c, L.cat_pill, sc, alpha, cat_lbl.c_str(), ctrl.query().category != 0, content_focus && fz == 1 && sc_cur == 0);
    theme::draw_pill(c, L.filter_pill, sc, alpha, flt_lbl.c_str(), ctrl.query().filter != ::alvis::bag::Filter::Owned, content_focus && fz == 1 && sc_cur == 1);
    theme::draw_pill(c, L.sort_pill, sc, alpha, srt_lbl.c_str(), ctrl.query().sort != ::alvis::bag::Sort::Newest, content_focus && fz == 1 && sc_cur == 2);

    // Search box (highlights in cyan/gold while typing Pinyin or keywords)
    if (ctrl.search_typing() || (content_focus && fz == 1 && sc_cur == 3)) {
        theme::draw_gold_focus_box(c, L.search_box, sc, alpha);
    } else {
        theme::fill_rect(c, L.search_box, 0x0A1B32D8u, 0x061224E0u, alpha, theme::kCyanSoft, 6.f * sc, 1.1f * sc);
    }
    const std::string srch_txt =
        ctrl.query().text.empty()
            ? (ctrl.search_typing()
                   ? (english ? "Type name/pinyin/owner..._" : "键入拼音首字母/名称/穿戴者..._")
                   : (english ? "[H] Search name / pinyin / wearer" : "[H] 搜索名称 / 拼音首字母 / 穿戴者"))
            : (ctrl.query().text + (ctrl.search_typing() ? "_" : ""));
    c.text(L.search_box.x + 12.f * sc, L.search_box.y + (L.search_box.h - 14.5f * sc) * 0.5f, 14.5f * sc,
           theme::with_alpha(ctrl.query().text.empty() && !ctrl.search_typing() ? theme::kDim : theme::kWhite, alpha),
           srch_txt.c_str());

    theme::draw_pill(c, L.clear_search_btn, sc, alpha, english ? "Clr" : "清空", false, content_focus && fz == 1 && sc_cur == 4);
    const std::string sell_btn_lbl =
        ctrl.in_sell_flow()
            ? (english ? "Exit Bulk Sell" : "退出批量清仓")
            : (english ? "Bulk Sell (50%)" : "批量清仓卖出");
    theme::draw_pill(c, L.sell_mode_btn, sc, alpha, sell_btn_lbl.c_str(), ctrl.in_sell_flow(),
                     ctrl.phase() == InventoryPhase::SellReview || (content_focus && fz == 1 && sc_cur == 5));

    // 2. Left High-Density Long List
    theme::draw_card(c, L.left_card, sc, alpha, true);
    const auto& rows = ctrl.rows();
    const std::string lhdr =
        (english ? "Items (" : "物品列表（") + std::to_string(rows.size()) + (english ? ")" : "）") +
        (ctrl.in_sell_flow() ? ((english ? " · Marked " : " · 已标清仓 ") + std::to_string(ctrl.sell_marked().size()) + "/64")
                             : "");
    c.text(L.left_card.x + pad, L.left_card.y + pad, 16.f * sc, theme::with_alpha(theme::kWhite, alpha), lhdr.c_str());

    const std::string gold_str = std::to_string(data.gold) + " G";
    float gw = 0.f, gh = 0.f;
    c.measure_text(15.f * sc, gold_str.c_str(), &gw, &gh);
    c.text(L.left_card.x + L.left_card.w - pad - gw, L.left_card.y + pad, 15.f * sc,
           theme::with_alpha(theme::kGoldBright, alpha), gold_str.c_str());

    if (!data.catalog_ready && catalog.empty()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 12.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Loading item catalog..." : "正在加载物品图鉴数据...");
    } else if (rows.empty()) {
        c.text(L.list.viewport.x, L.list.viewport.y + 12.f * sc, 15.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "No items match current category / filter / search." : "当前分类、筛选或搜索条件下无匹配物品。");
    } else {
        for (int vis = 0; vis < L.list.visible_rows; ++vis) {
            const int idx = ctrl.scroll_top() + vis;
            if (idx >= static_cast<int>(rows.size())) break;
            const uint32_t id = rows[static_cast<size_t>(idx)];
            auto it = catalog.find(id);
            if (it == catalog.end()) continue;
            const auto& item = it->second;
            const auto& st = ::alvis::bag::lookup(stock, id);
            const auto r = L.list.row_rect(vis);
            const bool sel = (idx == ctrl.selected());
            const bool gold = sel && content_focus && fz == 0;
            const bool is_fav = favs.contains(id);
            const bool is_sell = ctrl.sell_marked().contains(id);

            if (gold) {
                theme::draw_gold_focus_box(c, r, sc, alpha);
            } else if (is_sell) {
                theme::fill_rect(c, r, 0x3D2B14C0u, 0x24190CC8u, alpha, theme::kAmber, 6.f * sc, 1.2f * sc);
            } else if (sel) {
                theme::draw_cyan_context_box(c, r, sc, alpha);
            } else {
                theme::hline(c, r.x + 6.f * sc, r.y + r.h + 1.5f * sc, r.w - 12.f * sc, 1.f * sc, theme::kHairline, alpha);
            }

            const float badge_sz = (compact ? 26.f : 30.f) * sc;
            detail::draw_item_icon(c, item_atlas, r.x + 8.f * sc, r.y + (r.h - badge_sz) * 0.5f, badge_sz,
                                   item.category, item.icon_id, english, alpha);

            float tx = r.x + 16.f * sc + badge_sz;
            if (is_sell) {
                c.text(tx, r.y + (r.h - 14.f * sc) * 0.5f, 14.f * sc, theme::with_alpha(theme::kAmber, alpha),
                       english ? "[SELL]" : "[卖]");
                tx += (english ? 52.f : 34.f) * sc;
            }
            if (is_fav) {
                c.text(tx, r.y + (r.h - 15.f * sc) * 0.5f, 15.f * sc, theme::with_alpha(theme::kGoldBright, alpha), "★");
                tx += 20.f * sc;
            }

            // Right-aligned quantity / equipped badge
            std::string qty_str = "x" + std::to_string(st.count);
            if (item.gear && st.equipped > 0) {
                qty_str += (english ? " (Eq " : " (装 ") + std::to_string(st.equipped) + ")";
            }
            float qw = 0.f, qh = 0.f;
            c.measure_text(14.f * sc, qty_str.c_str(), &qw, &qh);
            const uint32_t total_copies = st.copies ? st.copies : st.count;
            const bool all_occupied = item.gear && total_copies > 0u && st.equipped >= total_copies;
            c.text(r.x + r.w - 12.f * sc - qw, r.y + (r.h - qh) * 0.5f, 14.f * sc,
                   theme::with_alpha(all_occupied ? theme::kAmber : (st.count > 0 ? theme::kCyan : theme::kDim), alpha),
                   qty_str.c_str());

            const float text_max_w = (std::max)(60.f * sc, (r.x + r.w - 20.f * sc - qw) - tx);
            const std::string name = ui::sdf::truncate_text(
                item.name.get(english), text_max_w,
                [&](const std::string& s) { return ui::sdf::text_width(c, (compact ? 14.5f : 16.f) * sc, s.c_str()); });
            c.text(tx, r.y + (compact ? 4.f : 6.f) * sc, (compact ? 14.5f : 16.f) * sc,
                   theme::with_alpha(gold ? theme::kGoldBright : theme::kWhite, alpha), name.c_str());

            // Compact subtitle: wearer tag (sorted Driver -> Blade ID, Name×2) + effect
            const std::string eff = item.effect.get(english);
            std::string own_tag;
            if (item.gear && !st.owners.empty()) {
                own_tag = (english ? "[Eq: " : "[占: ") +
                          ::alvis::bag::format_owners(
                              st.owners,
                              [&](uint32_t oid) { return detail::resolve_wearer_name(db, live, oid, english); },
                              "·", 3) +
                          "]";
            }
            const float sub_y = r.y + (compact ? 22.f : 25.f) * sc;
            const float sub_px = 12.5f * sc;
            if (!own_tag.empty()) {
                const std::string fit_own = ui::sdf::truncate_text(
                    own_tag, text_max_w, [&](const std::string& s) { return ui::sdf::text_width(c, sub_px, s.c_str()); });
                c.text(tx, sub_y, sub_px,
                       theme::with_alpha(all_occupied ? theme::kAmber : theme::kCyan, alpha), fit_own.c_str());
                if (!eff.empty()) {
                    float ow = 0.f, oh = 0.f;
                    c.measure_text(sub_px, fit_own.c_str(), &ow, &oh);
                    const float rem_w = text_max_w - ow - 8.f * sc;
                    if (rem_w > 40.f * sc) {
                        const std::string fit_eff = ui::sdf::truncate_text(
                            "· " + eff, rem_w,
                            [&](const std::string& s) { return ui::sdf::text_width(c, sub_px, s.c_str()); });
                        c.text(tx + ow + 8.f * sc, sub_y, sub_px, theme::with_alpha(theme::kMuted, alpha),
                               fit_eff.c_str());
                    }
                }
            } else if (!eff.empty()) {
                const std::string fit_eff = ui::sdf::truncate_text(
                    eff, text_max_w, [&](const std::string& s) { return ui::sdf::text_width(c, sub_px, s.c_str()); });
                c.text(tx, sub_y, sub_px, theme::with_alpha(theme::kMuted, alpha), fit_eff.c_str());
            }
        }
    }

    // 3. Right Card: Item Details OR Bulk Clearance Sell Review (50% Gold payout + backup warning)
    theme::draw_card(c, L.right_card, sc, alpha, true);
    const float rx = L.right_card.x + pad;
    const float rw = L.right_card.w - pad * 2.f;

    if (ctrl.phase() == InventoryPhase::SellReview || ctrl.phase() == InventoryPhase::Pending) {
        const auto& sp = ctrl.sell_plan();
        c.text(rx, L.right_card.y + pad, 19.f * sc, theme::with_alpha(theme::kGoldBright, alpha),
               english ? "Bulk Clearance Sell Review (50% Gold)" : "批量清仓卖出复核（原生 50% 金币）");

        char cd_buf[112]{};
        if (ctrl.phase() == InventoryPhase::Pending) {
            std::snprintf(cd_buf, sizeof cd_buf, "%s",
                          english ? "Executing native batch sell & reading back Gold..." : "正在原生结算清仓并回读金币...");
        } else {
            std::snprintf(cd_buf, sizeof cd_buf,
                          english ? "Confirm within %ds · Rolling save backup runs before selling"
                                  : "确认倒计时 %ds · 结算前自动执行滚动存档备份",
                          static_cast<int>(std::ceil(ctrl.remaining_confirm_sec(now_sec))));
        }
        c.text(rx, L.right_card.y + pad + 28.f * sc, 13.5f * sc, theme::with_alpha(theme::kAmber, alpha), cd_buf);

        const uint64_t gain = sp.raw_gold_gain();
        const uint32_t after = sp.gold_after();
        const bool capped = (static_cast<uint64_t>(sp.gold_before) + gain) > ::alvis::bag::SellPlan::kGoldCap;
        const std::string payout = (english ? "Payout: +" : "预计结算：+") + std::to_string(gain) + " G  (" +
                                   std::to_string(sp.gold_before) + " -> " + std::to_string(after) + " G)";
        c.text(rx, L.right_card.y + pad + 54.f * sc, 15.5f * sc, theme::with_alpha(theme::kMint, alpha), payout.c_str());
        if (capped) {
            c.text(rx, L.right_card.y + pad + 78.f * sc, 13.f * sc, theme::with_alpha(theme::kCoral, alpha),
                   english ? "Note: Gold reaches 999,999,999 native cap; excess will not overflow."
                           : "提示：金币将触及原生上限 999,999,999 G，超出部分封顶。");
        } else {
            c.text(rx, L.right_card.y + pad + 78.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
                   english ? "Protected: NoSell, favorites, unsellable categories & equipped copies excluded."
                           : "安全护栏：已自动排除禁售、不可售品类、收藏项与已穿戴装备。");
        }

        theme::fill_rect(c, L.review_list.viewport, 0x08172BD0u, 0x051020D8u, alpha, theme::kHairline, 8.f * sc, 1.0f * sc);
        for (int vis = 0; vis < L.review_list.visible_rows; ++vis) {
            const int idx = ctrl.review_scroll() + vis;
            if (idx >= static_cast<int>(sp.lines.size())) break;
            const auto& ln = sp.lines[static_cast<size_t>(idx)];
            const auto rr = L.review_list.row_rect(vis);
            const std::string nm = catalog.contains(ln.id) ? catalog.at(ln.id).name.get(english)
                                                           : ("#" + std::to_string(ln.id));
            const std::string row_txt = nm + "  x" + std::to_string(ln.qty) + "  @" + std::to_string(ln.unit_price) +
                                        " G  = +" + std::to_string(ln.subtotal()) + " G";
            c.text(rr.x + 10.f * sc, rr.y + 4.f * sc, 13.5f * sc, theme::with_alpha(theme::kWhite, alpha), row_txt.c_str());
        }

        theme::draw_pill(c, L.cancel_sell_btn, sc, alpha, english ? "Cancel [B]" : "取消返回 [B]", false, false);
        theme::draw_pill(c, L.review_sell_btn, sc, alpha, english ? "Confirm Sell [A]" : "确认清仓卖出 [A]", true, true);
        return;
    }

    // Standard item detail panel (Browse or SellSelect)
    const uint32_t sel_id = ctrl.selected_item_id();
    if (sel_id && catalog.contains(sel_id)) {
        const auto& item = catalog.at(sel_id);
        const auto& st = ::alvis::bag::lookup(stock, sel_id);
        const auto& ci = category_info(item.category);
        const auto block = inspect_sell_block(item, st, favs);

        detail::draw_item_icon(c, item_atlas, rx, L.right_card.y + pad, 36.f * sc, item.category, item.icon_id,
                               english, alpha);
        c.text(rx + 44.f * sc, L.right_card.y + pad + 2.f * sc, 20.f * sc, theme::with_alpha(theme::kWhite, alpha),
               item.name.get(english).c_str());
        detail::draw_rarity_diamonds(c, rx + 44.f * sc, L.right_card.y + pad + 30.f * sc, 10.f * sc, item.rarity, alpha);
        c.text(rx + 96.f * sc, L.right_card.y + pad + 28.f * sc, 13.f * sc, theme::with_alpha(theme::kMuted, alpha),
               (std::string(english ? ci.en : ci.zh) + " · #" + std::to_string(item.id)).c_str());

        float y = L.right_card.y + pad + 62.f * sc;
        theme::hline(c, rx, y, rw, 1.f * sc, theme::kHairline, alpha);
        y += 14.f * sc;

        // Holdings & sell price block
        const uint32_t spare = item.gear ? (st.copies > st.equipped ? st.copies - st.equipped : 0u) : st.count;
        const std::string hold_s = (english ? "Owned: " : "持有数量：") + std::to_string(st.count) +
                                   (item.gear ? ((english ? " · Equipped: " : " · 已穿戴：") + std::to_string(st.equipped) +
                                                 (english ? " · Spare: " : " · 闲置：") + std::to_string(spare))
                                              : "");
        c.text(rx, y, 15.f * sc, theme::with_alpha(theme::kWhite, alpha), hold_s.c_str());
        y += 28.f * sc;

        const uint32_t unit = ::alvis::bag::sell_unit_price(item);
        const std::string price_s = (english ? "Buy Price: " : "原生单价：") + std::to_string(item.price) + " G" +
                                    (english ? "   ·   50% Sell: " : "   ·   清仓 50%：") +
                                    (unit ? (std::to_string(unit) + " G") : (english ? "Protected" : "不可售"));
        c.text(rx, y, 14.f * sc, theme::with_alpha(unit ? theme::kGold : theme::kMuted, alpha), price_s.c_str());
        y += 28.f * sc;

        // Sell protection status badge
        c.text(rx, y, 13.5f * sc,
               theme::with_alpha(block == SellBlockReason::Sellable ? theme::kMint : theme::kAmber, alpha),
               sell_block_label(block, english));
        y += 30.f * sc;

        // Effect description
        const std::string eff = item.effect.get(english);
        if (!eff.empty()) {
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha), english ? "Effect" : "物品效果");
            y += 22.f * sc;
            const auto lines = ui::sdf::wrap_two_lines_measured(
                eff, rw, english, [&](const std::string& s) { return ui::sdf::text_width(c, 14.5f * sc, s.c_str()); });
            c.text(rx, y, 14.5f * sc, theme::with_alpha(theme::kWhite, alpha), lines.first.c_str());
            if (!lines.second.empty()) {
                c.text(rx, y + 22.f * sc, 14.5f * sc, theme::with_alpha(theme::kWhite, alpha), lines.second.c_str());
                y += 24.f * sc;
            }
            y += 30.f * sc;
        }

        // Current wearers (for Accessories / Aux Cores, sorted Driver ID -> Blade ID, Name×N)
        if (!st.owners.empty()) {
            const std::string own_s =
                (english ? "Equipped by: " : "当前穿戴者：") +
                ::alvis::bag::format_owners(
                    st.owners, [&](uint32_t oid) { return detail::resolve_wearer_name(db, live, oid, english); },
                    " · ", 12);
            const auto ol = ui::sdf::wrap_two_lines_measured(
                own_s, rw, english,
                [&](const std::string& s) { return ui::sdf::text_width(c, 13.5f * sc, s.c_str()); });
            c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha), ol.first.c_str());
            y += 22.f * sc;
            if (!ol.second.empty()) {
                c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha), ol.second.c_str());
                y += 22.f * sc;
            }
            y += 6.f * sc;
        }

        // Pouch favorites for active party Drivers & engaged Blades (Category 10)
        if (item.category == 10u && db) {
            if (auto pit = db->shops.pouch_items.find(item.id); pit != db->shops.pouch_items.end()) {
                using Match = guide::world::PouchPreferences::Match;
                std::string fav_names, cat_names;
                auto append_match = [&](uint32_t oid, Match m) {
                    if (m == Match::None) return;
                    auto& dst = (m == Match::Item) ? fav_names : cat_names;
                    if (!dst.empty()) dst += english ? ", " : "、";
                    dst += detail::resolve_wearer_name(db, live, oid, english);
                };
                for (uint16_t did : live.active_party_drivers) {
                    if (!did) continue;
                    if (auto dit = db->driver_preferences.find(did); dit != db->driver_preferences.end()) {
                        append_match(did, dit->second.match(pit->second));
                    }
                    if (auto ds = live.driver_status.find(did); ds != live.driver_status.end()) {
                        for (uint16_t bid : ds->second.blades) {
                            if (!bid) continue;
                            Match m = Match::None;
                            if (auto bs = live.blade_status.find(bid); bs != live.blade_status.end()) {
                                m = bs->second.preferences.match(pit->second);
                            }
                            if (m == Match::None && live.is_torna) {
                                const uint16_t hid = codex::torna_blade_to_hero_id(bid);
                                if (hid && db->driver_preferences.contains(hid)) {
                                    m = db->driver_preferences.at(hid).match(pit->second);
                                }
                            }
                            append_match(bid, m);
                        }
                    }
                }
                c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha),
                       english ? "Active Party Pouch Preferences" : "出战队伍喜爱度（御刃者 / 异刃）");
                y += 22.f * sc;
                const std::string fav_line = (english ? "★ Favorite Item: " : "★ 最爱物品：") +
                                             (fav_names.empty() ? "—" : fav_names);
                const std::string cat_line = (english ? "♥ Liked Category: " : "♥ 喜爱品类：") +
                                             (cat_names.empty() ? "—" : cat_names);
                const auto fl = ui::sdf::wrap_two_lines_measured(
                    fav_line, rw, english,
                    [&](const std::string& s) { return ui::sdf::text_width(c, 13.5f * sc, s.c_str()); });
                c.text(rx, y, 13.5f * sc, theme::with_alpha(fav_names.empty() ? theme::kDim : theme::kGoldBright, alpha),
                       fl.first.c_str());
                y += 21.f * sc;
                if (!fl.second.empty()) {
                    c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kGoldBright, alpha), fl.second.c_str());
                    y += 21.f * sc;
                }
                const auto cl = ui::sdf::wrap_two_lines_measured(
                    cat_line, rw, english,
                    [&](const std::string& s) { return ui::sdf::text_width(c, 13.5f * sc, s.c_str()); });
                c.text(rx, y, 13.5f * sc, theme::with_alpha(cat_names.empty() ? theme::kDim : theme::kCyan, alpha),
                       cl.first.c_str());
                y += 21.f * sc;
                if (!cl.second.empty()) {
                    c.text(rx, y, 13.5f * sc, theme::with_alpha(theme::kCyan, alpha), cl.second.c_str());
                    y += 21.f * sc;
                }
            }
        }

        // Bulk sell summary preview when in SellSelect
        if (ctrl.in_sell_flow()) {
            const uint64_t est = ctrl.marked_gold_preview(catalog, stock, favs);
            const std::string est_s = (english ? "Marked " : "已选清仓 ") + std::to_string(ctrl.sell_marked().size()) +
                                      (english ? " lines · Est. +" : " 项 · 预计获得 +") + std::to_string(est) + " G";
            c.text(rx, L.fav_btn.y - 54.f * sc, 14.5f * sc, theme::with_alpha(theme::kGoldBright, alpha), est_s.c_str());
        }
    } else {
        c.text(rx, L.right_card.y + pad, 17.f * sc, theme::with_alpha(theme::kMuted, alpha),
               english ? "Select an item to inspect holdings, wearers & sell eligibility."
                       : "在左侧选择物品查看持有、穿戴归属与清仓资格。");
    }

    // Notice line above bottom action buttons
    if (!ctrl.notice(english).empty()) {
        c.text(rx, L.fav_btn.y - 26.f * sc, 13.f * sc,
               theme::with_alpha(ctrl.notice_warn() ? theme::kAmber : theme::kMint, alpha), ctrl.notice(english).c_str());
    }

    // Bottom action pills on right card
    const bool is_fav = sel_id && favs.contains(sel_id);
    const bool is_marked = sel_id && ctrl.sell_marked().contains(sel_id);
    theme::draw_pill(c, L.fav_btn, sc, alpha,
                     is_fav ? (english ? "Unfavorite [X]" : "取消收藏 [X]") : (english ? "Favorite [X]" : "加入收藏 [X]"),
                     is_fav, content_focus && fz == 2 && sc_cur == 0);
    theme::draw_pill(c, L.mark_sell_btn, sc, alpha,
                     is_marked ? (english ? "Unmark Sell [A]" : "移出清仓 [A]")
                               : (english ? "Mark for Sell [A]" : "标记清仓 [A]"),
                     is_marked, content_focus && fz == 2 && sc_cur == 1);
    theme::draw_pill(c, L.select_all_btn, sc, alpha, english ? "Mark Visible Spare" : "全选当前可售", false,
                     content_focus && fz == 2 && sc_cur == 2);
    const std::string rev_lbl =
        (english ? "Review Sell (" : "复核清仓 (") + std::to_string(ctrl.sell_marked().size()) + ")";
    theme::draw_pill(c, L.review_sell_btn, sc, alpha, rev_lbl.c_str(),
                     !ctrl.sell_marked().empty(),
                     (!ctrl.sell_marked().empty() && ctrl.in_sell_flow()) || (content_focus && fz == 2 && sc_cur == 3));
}

}  // namespace xc2::alvis::inventory_ui
