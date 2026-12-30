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
};
struct Stock {
    uint32_t count{}, equipped{}, copies{};
    std::vector<uint32_t> owners;
    std::vector<uint32_t> serials;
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
enum class Sort { Id, Name, Quantity, Rarity, Price, EffectAsc, EffectDesc, Count };
struct Query {
    uint32_t category{};
    Filter filter{};
    Sort sort{};
    std::string text;
    bool english{};
};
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
} // namespace alvis::bag
