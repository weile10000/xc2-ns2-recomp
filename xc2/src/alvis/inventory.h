// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "editor.h"
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace alvis::bag {
struct Name {
    std::string cn, en;
    const std::string &get(bool english) const { return english && !en.empty() ? en : cn; }
};
struct Item {
    uint32_t id{}, category{}, rarity{}, price{};
    Name name;
    std::string keywords;
    bool stack{}, gear{};
    Name effect;
    std::string key_cn, key_en;
    std::string effect_key_cn, effect_key_en;
    double effect_value{};
    bool has_effect_value{};
    bool no_sell{};
    uint16_t icon_id{};       // BDAT native subtype/icon index (PcEquip.Icon, FavoriteList/CollectionList/etc. Category, HanaAtr.Atr)
    uint8_t armor_type{};     // ITM_PcEquip ArmorType (0=normal accessory, 2=Torna Vanguard Charm/Weapon Attachment)
    uint16_t equip_driver{};  // Torna Charm exclusive driver: 17=Lora (Flag 1024), 18=Addam (2048), 19=Hugo (4096), 0=any
};
struct Stock {
    uint32_t count{}, equipped{}, copies{};
    std::vector<uint32_t> owners;
    std::vector<uint32_t> serials;
    uint32_t latest_meta{}, latest_serial{};
    bool operator==(const Stock &) const = default;
};
using Catalog = std::map<uint32_t, Item>;
using Holdings = std::map<uint32_t, Stock>;
using Selection = std::set<uint32_t>;

inline const Stock &lookup(const Holdings &bag, uint32_t id) {
    static const Stock empty{};
    auto it = bag.find(id);
    return it == bag.end() ? empty : it->second;
}
inline std::string fold(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}
enum class Filter { Owned, All, Missing, Equipped, Spare, Favorites, Marked, Count };
enum class Sort { Newest, Owner, Id, Name, Quantity, Rarity, Price, EffectAsc, EffectDesc, Count };
struct Query {
    uint32_t category{};
    Filter filter{};
    Sort sort = Sort::Newest;
    std::string text;
    bool english{};
};
inline std::vector<uint32_t> sorted_owners(const Stock &s) {
    auto out = s.owners;
    std::sort(out.begin(), out.end());
    return out;
}
// Formats owner IDs in ascending Driver-ID (< 1001) then Blade-ID (>= 1001) order,
// consolidating duplicate copies worn by the same character as "<Name>×<N>".
template <typename Resolver>
inline std::string format_owners(const std::vector<uint32_t> &owners, Resolver &&resolve,
                                 const char *sep = " · ", size_t max_entries = 8) {
    if (owners.empty()) return {};
    std::vector<uint32_t> sorted = owners;
    std::sort(sorted.begin(), sorted.end());
    std::string out;
    size_t shown = 0;
    size_t hidden = 0;
    for (size_t i = 0; i < sorted.size();) {
        const uint32_t oid = sorted[i];
        size_t j = i + 1;
        while (j < sorted.size() && sorted[j] == oid) ++j;
        const size_t cnt = j - i;
        i = j;
        if (shown < max_entries) {
            if (!out.empty()) out += sep;
            out += resolve(oid);
            if (cnt > 1) {
                out += "\xC3\x97" + std::to_string(cnt);
            }
            ++shown;
        } else {
            ++hidden;
        }
    }
    if (hidden > 0) {
        out += " +" + std::to_string(hidden);
    }
    return out;
}
inline int compare_name(const Item &l, const Item &r, bool english) {
    const auto &kl = english ? l.key_en : l.key_cn;
    const auto &kr = english ? r.key_en : r.key_cn;
    if (!kl.empty() && !kr.empty() && kl != kr)
        return kl < kr ? -1 : 1;
    const auto nl = fold(l.name.get(english));
    const auto nr = fold(r.name.get(english));
    if (nl != nr)
        return nl < nr ? -1 : 1;
    return l.id < r.id ? -1 : l.id > r.id ? 1 : 0;
}
inline std::vector<uint32_t> search(const Catalog &db, const Holdings &bag, const Query &q,
                                    const Selection &favorites, const Selection &marked,
                                    const std::map<uint32_t, std::string> &owner_names = {}) {
    std::vector<uint32_t> out;
    auto needle = fold(q.text);
    for (const auto &[id, item] : db) {
        if (q.category && item.category != q.category)
            continue;
        auto &stock = lookup(bag, id);
        if (q.filter == Filter::Owned && !stock.count)
            continue;
        if (q.filter == Filter::Missing && stock.count)
            continue;
        if (q.filter == Filter::Equipped && !stock.equipped)
            continue;
        if (q.filter == Filter::Spare && (!stock.count || stock.copies <= stock.equipped || !item.gear))
            continue;
        if (q.filter == Filter::Favorites && !favorites.contains(id))
            continue;
        if (q.filter == Filter::Marked && !marked.contains(id))
            continue;
        if (!needle.empty() && item.keywords.find(needle) == std::string::npos &&
            std::none_of(stock.owners.begin(), stock.owners.end(), [&](auto owner) {
                auto it = owner_names.find(owner);
                return it != owner_names.end() && it->second.find(needle) != std::string::npos;
            }))
            continue;
        out.push_back(id);
    }
    if (q.sort != Sort::Id)
        std::stable_sort(out.begin(), out.end(), [&](auto a, auto b) {
            const auto &l = db.at(a);
            const auto &r = db.at(b);
            if (q.sort == Sort::Newest) {
                const auto &sa = lookup(bag, a);
                const auto &sb = lookup(bag, b);
                if ((sa.count > 0u) != (sb.count > 0u))
                    return sa.count > 0u;
                if (sa.latest_meta != sb.latest_meta)
                    return sa.latest_meta > sb.latest_meta;
                if (sa.latest_serial != sb.latest_serial)
                    return sa.latest_serial > sb.latest_serial;
                return compare_name(l, r, q.english) < 0;
            }
            if (q.sort == Sort::Owner) {
                const auto oa = sorted_owners(lookup(bag, a));
                const auto ob = sorted_owners(lookup(bag, b));
                if (oa.empty() != ob.empty())
                    return !oa.empty();
                if (oa != ob)
                    return oa < ob;
                return compare_name(l, r, q.english) < 0;
            }
            if (q.sort == Sort::Quantity) {
                const auto ca = lookup(bag, a).count;
                const auto cb = lookup(bag, b).count;
                return ca != cb ? ca > cb : compare_name(l, r, q.english) < 0;
            }
            if (q.sort == Sort::Name)
                return compare_name(l, r, q.english) < 0;
            if (q.sort == Sort::Price)
                return l.price != r.price ? l.price > r.price : compare_name(l, r, q.english) < 0;
            if (q.sort == Sort::Rarity)
                return l.rarity != r.rarity ? l.rarity > r.rarity : compare_name(l, r, q.english) < 0;
            if (q.sort == Sort::EffectAsc || q.sort == Sort::EffectDesc) {
                if (l.has_effect_value != r.has_effect_value)
                    return l.has_effect_value;
                if (l.has_effect_value) {
                    const auto &gl = q.english ? l.effect_key_en : l.effect_key_cn;
                    const auto &gr = q.english ? r.effect_key_en : r.effect_key_cn;
                    if (gl != gr)
                        return gl < gr;
                    if (l.effect_value != r.effect_value)
                        return q.sort == Sort::EffectAsc ? l.effect_value < r.effect_value
                                                         : l.effect_value > r.effect_value;
                }
                return compare_name(l, r, q.english) < 0;
            }
            return compare_name(l, r, q.english) < 0;
        });
    return out;
}

struct Line {
    uint32_t id, before, after, limit;
};
struct Plan {
    Title title{};
    uint64_t epoch{};
    std::vector<Line> lines;
    bool override_cap{};
    bool valid(Title game, uint64_t visit, const Holdings &stock) const {
        if (title != game || !epoch || visit != epoch || lines.empty() || lines.size() > 32)
            return false;
        Selection seen;
        for (auto &l : lines) {
            auto &s = lookup(stock, l.id);
            if (!seen.insert(l.id).second || s.equipped || s.copies > 1 || s.count != l.before ||
                l.before == l.after || !l.limit || l.after > l.limit)
                return false;
        }
        return true;
    }
};

// P4.3 Bulk Clearance Sell: legitimate QoL selling at native 50% price, strictly protecting
// NoSell items, non-sellable categories, favorited items, and currently equipped gear.
inline bool sellable_category(uint32_t cat) {
    // Exclude Key Items (6), Core Crystals (11), Info (14), Events (15), Poppi parts (16..20).
    return cat == 1 || cat == 2 || cat == 3 || cat == 5 || cat == 7 || cat == 8 || cat == 9 || cat == 10 || cat == 12;
}
inline uint32_t sell_unit_price(const Item &it) {
    if (it.no_sell || !it.price || !sellable_category(it.category))
        return 0u;
    return (std::max<uint32_t>)(1u, it.price / 2u);
}
inline uint32_t sellable_quantity(const Item &it, const Stock &st, const Selection &favorites) {
    if (!st.count || favorites.contains(it.id) || sell_unit_price(it) == 0u)
        return 0u;
    if (it.gear)
        return st.copies > st.equipped ? (st.copies - st.equipped) : 0u;
    return st.count;
}

struct SellLine {
    uint32_t id{}, before{}, qty{}, unit_price{};
    bool gear{};
    uint64_t subtotal() const { return uint64_t(qty) * uint64_t(unit_price); }
};
struct SellPlan {
    static constexpr size_t kMaxLines = 64u;
    static constexpr uint32_t kGoldCap = 999999999u;
    Title title{};
    uint64_t epoch{};
    uint32_t gold_before{};
    std::vector<SellLine> lines;

    uint64_t raw_gold_gain() const {
        uint64_t sum = 0;
        for (const auto &l : lines)
            sum += l.subtotal();
        return sum;
    }
    uint32_t gold_after() const {
        const uint64_t total = uint64_t(gold_before) + raw_gold_gain();
        return total > kGoldCap ? kGoldCap : uint32_t(total);
    }
    bool valid(Title game, uint64_t visit, const Catalog &db, const Holdings &stock,
               const Selection &favorites) const {
        if (title != game || !epoch || visit != epoch || lines.empty() || lines.size() > kMaxLines)
            return false;
        Selection seen;
        for (const auto &l : lines) {
            if (!seen.insert(l.id).second || !l.qty)
                return false;
            auto it = db.find(l.id);
            if (it == db.end())
                return false;
            const auto &item = it->second;
            const auto &st = lookup(stock, l.id);
            const uint32_t max_q = sellable_quantity(item, st, favorites);
            const uint32_t unit = sell_unit_price(item);
            if (!max_q || !unit || l.unit_price != unit || l.gear != item.gear || st.count != l.before ||
                l.qty > max_q)
                return false;
        }
        return true;
    }
};
} // namespace alvis::bag
