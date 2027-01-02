// SPDX-License-Identifier: GPL-3.0-or-later
#include "alvis/xc2_inventory.h"
#include "alvis/inventory.h"
#include "alvis/loadout.h"
#include "nxrt/cheats.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "ui/xc2_codex_progress.h"
#include "ui/xc2_party_restore.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_sdf_widgets.h"
#include "xc2_game_state.h"
#include "xc2_party_switch.h"
#include "xc2_nav_mesh.h"
#include "ui/xc2_world_codex.h"
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <mutex>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

namespace xc2::inventory {
namespace {
using namespace alvis::bag;
using ui::tr;
using Clock = std::chrono::steady_clock;
using Rect = nxrt::gfx::RectF;
using Table = nav::ArchiveTable;
struct Group {
    uint32_t code, offset;
    const char *cn, *en, *table, *messages;
};
constexpr Group groups[] = {{0, 0, "全部分类", "Categories", "", ""},
                            {2, 0, "饰品", "Accessories", "PcEquip", "pcequip"},
                            {3, 17000, "辅助核心", "Aux cores", "OrbEquip", "orb"},
                            {9, 15000, "未精炼核心", "Unrefined", "Orb", "orb"},
                            {1, 10000, "核心晶片", "Core chips", "PcWpnChip", "pcwpnchip_ms"},
                            {10, 40000, "收纳包", "Pouch", "FavoriteList", "favorite"},
                            {7, 30000, "收藏道具", "Collectibles", "CollectionList", "collection"},
                            {8, 35000, "珍宝", "Treasure", "TresureList", "tresure"},
                            {5, 20000, "气瓶", "Cylinders", "SalvageList", "salvage"},
                            {11, 45000, "核心水晶", "Crystals", "CrystalList", "crystal"},
                            {12, 50000, "增幅器", "Boosters", "BoosterList", "booster"},
                            {6, 25000, "贵重品", "Key items", "PreciousList", "precious"},
                            {14, 26000, "情报", "Information", "InfoList", "info"},
                            {15, 27000, "事件物品", "Events", "EventList", "evt"},
                            {16, 56000, "花 · 职阶", "Role CPU", "HanaRole", "hana_role_ms"},
                            {17, 57000, "花 · 属性", "Element", "HanaAtr", "hana_atr_ms"},
                            {18, 58000, "花 · 武技", "Arts", "HanaArtsEnh", "orb"},
                            {19, 59000, "花 · 必杀技", "Specials", "HanaNArtsSet", "hana_narts_set_ms"},
                            {20, 60000, "花 · 技能", "Skills", "HanaAssist", "orb"}};
const Group &category(uint32_t code) {
    for (auto &g : groups)
        if (g.code == code)
            return g;
    return groups[0];
}
struct CategoryStyle {
    uint32_t color;
    const char *cn, *en;
};
CategoryStyle category_style(uint32_t cat) {
    switch (cat) {
    case 2: return {0xF5D27AFFu, "饰", "A"};
    case 3: return {0x70DEEDFFu, "核", "X"};
    case 9: return {0x4FD1C5FFu, "未", "U"};
    case 1: return {0x60A5FAFFu, "晶", "C"};
    case 10: return {0x7CE8B5FFu, "包", "P"};
    case 7: return {0xA3E635FFu, "藏", "L"};
    case 8: return {0xF5A855FFu, "珍", "T"};
    case 5: return {0x94A3B8FFu, "瓶", "S"};
    case 11: return {0xC084FCFFu, "水", "K"};
    case 12: return {0xFB7185FFu, "增", "B"};
    case 6: return {0xFDE047FFu, "贵", "!"};
    case 14: return {0x38BDF8FFu, "情", "i"};
    case 15: return {0xCBD5E1FFu, "事", "E"};
    case 16:
    case 17:
    case 18:
    case 19:
    case 20: return {0xF472B6FFu, "花", "H"};
    default: return {0x9AB7CEFFu, "物", "?"};
    }
}
void draw_category_icon(const nxrt::gfx::CanvasBuildCtx &c, float x, float y, float sz, uint32_t cat,
                        bool en, float alpha) {
    const auto st = category_style(cat);
    nxrt::gfx::SdfDrawParams p{};
    p.mode = nxrt::gfx::SdfMode::ChamferBox;
    p.x = x;
    p.y = y;
    p.w = sz;
    p.h = sz;
    p.bevel_px = sz * 0.22f;
    p.border_px = 1.1f * c.scale;
    p.alpha = alpha;
    p.fill_rgba0 = (st.color & 0xFFFFFF00u) | 0x30u;
    p.fill_rgba1 = (st.color & 0xFFFFFF00u) | 0x16u;
    p.border_rgba = (st.color & 0xFFFFFF00u) | 0xDDu;
    c.emit_sdf(p);
    const char *glyph = en ? st.en : st.cn;
    const float fsz = sz * 0.62f;
    float tw = 0.f, th = 0.f;
    c.measure_text(fsz, glyph, &tw, &th);
    c.text(x + (sz - tw) * 0.5f, y + (sz - th) * 0.5f, fsz, st.color, glyph);
}
void draw_rarity_icons(const nxrt::gfx::CanvasBuildCtx &c, float x, float y, float sz, uint32_t rarity,
                       float alpha) {
    const int stars = rarity >= 2u ? 3 : rarity == 1u ? 2 : 1;
    const uint32_t col = stars == 3 ? ui::sdf::kGold : stars == 2 ? ui::sdf::kCyan : ui::sdf::kDim;
    const float gap = sz * 0.35f;
    for (int i = 0; i < stars; ++i) {
        nxrt::gfx::SdfDrawParams g{};
        g.mode = nxrt::gfx::SdfMode::ChamferBox;
        g.x = x + i * (sz + gap);
        g.y = y;
        g.w = sz;
        g.h = sz;
        g.bevel_px = sz * 0.48f;
        g.border_px = 0.8f * c.scale;
        g.alpha = alpha;
        g.fill_rgba0 = col;
        g.fill_rgba1 = (col & 0xFFFFFF00u) | 0xCCu;
        g.border_rgba = 0xFFFFFFAAu;
        c.emit_sdf(g);
    }
}
const char *rarity_label(uint32_t rarity) {
    return rarity >= 2u ? tr("史诗", "Legendary")
           : rarity == 1u ? tr("稀有", "Rare")
                          : tr("普通", "Common");
}
bool stackable(uint32_t cat, uint32_t id) {
    return cat == 1 || cat == 5 || cat == 7 || cat == 8 || cat == 9 || cat == 10 || cat == 12 ||
           (cat == 11 && (id == 45001 || (id >= 45011 && id <= 45013)));
}
struct Data {
    Catalog items;
    std::map<uint32_t, Name> owners;
    std::map<uint32_t, std::string> owner_names;
};
std::string initials(const std::string &text) {
    // GB2312 first-level ideographs are ordered by pronunciation. Other
    // characters remain searchable by pasting the full name.
    std::wstring wide(text.size(), 0);
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), int(wide.size()));
    std::string r;
    constexpr int starts[] = {0xb0a1, 0xb0c5, 0xb2c1, 0xb4ee, 0xb6ea, 0xb7a2, 0xb8c1, 0xb9fe,
                              0xbbf7, 0xbfa6, 0xc0ac, 0xc2e8, 0xc4c3, 0xc5b6, 0xc5be, 0xc6da,
                              0xc8bb, 0xc8f6, 0xcbfa, 0xcdda, 0xcef4, 0xd1b9, 0xd4d1};
    for (int i = 0; i < n; i++) {
        char s[2];
        if (wide[i] == L'鲣') {
            r += 'j';
            continue;
        }
        if (WideCharToMultiByte(936, 0, &wide[i], 1, s, 2, nullptr, nullptr) != 2)
            continue;
        int v = (uint8_t(s[0]) << 8) | uint8_t(s[1]);
        if (v >= starts[0] && v <= 0xd7f9)
            r += "abcdefghjklmnopqrstwxyz"[std::upper_bound(std::begin(starts), std::end(starts), v) - starts - 1];
    }
    return r;
}
std::string zh_sort_key(const std::string &utf8) {
    if (utf8.empty())
        return {};
    int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    if (wn <= 0)
        return fold(utf8);
    std::wstring w(wn, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), w.data(), wn);
    int kn = LCMapStringEx(L"zh-CN", LCMAP_SORTKEY | NORM_IGNORECASE, w.data(), wn, nullptr, 0, nullptr, nullptr, 0);
    if (kn <= 0)
        return fold(utf8);
    std::string out(kn, '\0');
    LCMapStringEx(L"zh-CN", LCMAP_SORTKEY | NORM_IGNORECASE, w.data(), wn,
                  reinterpret_cast<LPWSTR>(out.data()), kn, nullptr, nullptr, 0);
    return out;
}
bool has_cjk_or_kana(const std::string &s) {
    for (size_t i = 0; i + 2 < s.size(); ++i) {
        const unsigned char c0 = s[i], c1 = s[i + 1], c2 = s[i + 2];
        if ((c0 & 0xF0u) == 0xE0u && (c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
            const uint32_t cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
            if ((cp >= 0x3040u && cp <= 0x30FFu) || (cp >= 0x4E00u && cp <= 0x9FFFu) ||
                (cp >= 0xFF00u && cp <= 0xFFEFu))
                return true;
        }
    }
    return false;
}
std::string clean(std::string s) {
    for (size_t i = 0; (i = s.find('[', i)) != s.npos;) {
        auto end = s.find(']', i);
        if (end == s.npos)
            break;
        s.erase(i, end - i + 1);
    }
    for (char &c : s)
        if (c == '\n' || c == '\r')
            c = ' ';
    return s;
}
Data load() {
    Data db;
    std::vector<uint8_t> common, cn, en;
    if (!nav::read_archive_file("/bdat/common.bdat", common) ||
        !nav::read_archive_file("/bdat/cn/common_ms.bdat", cn) ||
        !nav::read_archive_file("/bdat/gb/common_ms.bdat", en))
        return db;
    Table enhance, zhEff, enEff;
    enhance.load(common, "BTL_Enhance");
    zhEff.load(cn, "btl_enhance_cap");
    enEff.load(en, "btl_enhance_cap");
    auto effect_caption = [&](uint32_t id, const Table &msg) {
        if (!id || id < enhance.first || id - enhance.first >= enhance.count)
            return std::string{};
        auto row = id - enhance.first, cap = enhance.number(row, "Caption");
        if (!cap || cap < msg.first || cap - msg.first >= msg.count)
            return std::string{};
        return clean(msg.text(cap - msg.first, "name"));
    };
    auto effect = [&](uint32_t id, const Table &msg) {
        if (!id || id < enhance.first || id - enhance.first >= enhance.count)
            return std::string{};
        auto row = id - enhance.first, cap = enhance.number(row, "Caption");
        if (!cap || cap < msg.first || cap - msg.first >= msg.count)
            return std::string{};
        auto s = msg.text(cap - msg.first, "name");
        for (auto key : {"Param1", "Param2"}) {
            auto token = std::string("[ML:Enhance kind=") + key + " ]";
            auto value = guide::world::format_shop_float(guide::world::bdat_read_float(enhance, row, key));
            for (auto at = s.find(token); at != s.npos; at = s.find(token))
                s.replace(at, token.size(), value);
        }
        return clean(s);
    };
    auto read = [&](const std::string &table, const std::string &messages, const Group *group) {
        Table data, zh, gb;
        if (!data.load(common, table))
            return;
        if (!messages.empty()) {
            zh.load(cn, messages);
            gb.load(en, messages);
        }
        for (uint32_t i = 0; i < data.count; i++) {
            uint32_t id = data.first + i, msg = data.number(i, "Name");
            auto name = [&](Table &t) {
                return msg && msg >= t.first && msg - t.first < t.count ? clean(t.text(msg - t.first, "name"))
                                                                        : std::string{};
            };
            Name names{name(zh), name(gb)};
            if (names.cn.empty())
                names.cn = names.en;
            if (!group) {
                if (!names.cn.empty()) {
                    db.owners[id] = names;
                    db.owner_names[id] = fold(names.cn + " " + names.en + " " + initials(names.cn));
                }
                continue;
            }
            if (names.cn.empty())
                continue;
            if (guide::world::shop_is_placeholder_text(names.cn))
                continue;
            if (!names.en.empty() && names.cn == names.en && has_cjk_or_kana(names.en))
                continue;
            if (guide::world::text_has_kana(names.en))
                names.en = (id == 25046u) ? "Fuse Valve" : std::string{};
            auto cat = group->code;
            Item it{id, cat, data.number(i, "Rarity"), data.number(i, "Price"), names};
            if (cat == 2) {
                it.icon_id = static_cast<uint16_t>(data.number(i, "Icon"));
                it.armor_type = static_cast<uint8_t>(data.number(i, "ArmorType"));
                if (it.armor_type == 2u) {
                    const uint32_t fl = data.number(i, "Flag");
                    if (fl == 1024u) it.equip_driver = 17u;
                    else if (fl == 2048u) it.equip_driver = 18u;
                    else if (fl == 4096u) it.equip_driver = 19u;
                }
            } else if (cat == 6 || cat == 7 || cat == 8 || cat == 10 || cat == 12)
                it.icon_id = static_cast<uint16_t>(data.number(i, "Category"));
            else if (cat == 17) it.icon_id = static_cast<uint16_t>(data.number(i, "Atr"));
            it.stack = stackable(cat, id);
            it.gear = cat == 2 || cat == 3 || cat >= 16;
            it.no_sell = data.number(i, "NoSell") != 0;
            it.key_cn = zh_sort_key(names.cn);
            it.key_en = fold(names.en.empty() ? names.cn : names.en);
            it.keywords = fold(names.cn + " " + names.en + " " + initials(names.cn) + " " + std::to_string(id) +
                               " " + group->cn + " " + group->en);
            if (cat == 2 || cat == 3 || cat == 18 || cat == 20) {
                auto ref = data.number(i, cat == 2 ? "Enhance1" : "Enhance");
                it.effect = {effect(ref, zhEff), effect(ref, enEff)};
                if (ref && ref >= enhance.first && ref - enhance.first < enhance.count && !it.effect.cn.empty()) {
                    const auto erow = ref - enhance.first;
                    it.has_effect_value = true;
                    it.effect_value = double(guide::world::bdat_read_float(enhance, erow, "Param1"));
                    const auto cap_cn = effect_caption(ref, zhEff);
                    const auto cap_en = effect_caption(ref, enEff);
                    it.effect_key_cn = zh_sort_key(cap_cn.empty() ? it.effect.cn : cap_cn);
                    it.effect_key_en = fold(cap_en.empty() ? it.effect.en : cap_en);
                }
            } else if (cat == 10) {
                auto trust_val = data.number(i, "TrustPoint");
                auto trust = std::to_string(trust_val);
                auto time = std::to_string(data.number(i, "Time"));
                it.effect = {"信赖度 +" + trust + "   /   " + time + " 分钟",
                             "Trust +" + trust + "   /   " + time + " min"};
                it.has_effect_value = true;
                it.effect_value = double(trust_val);
                it.effect_key_cn = zh_sort_key("收纳包信赖度");
                it.effect_key_en = "pouch trust";
            }
            it.keywords += " " + fold(it.effect.cn + " " + it.effect.en + " " + initials(it.effect.cn));
            db.items.emplace(id, std::move(it));
        }
    };
    for (auto &g : groups)
        if (g.code)
            read(std::string("ITM_") + g.table, *g.messages ? std::string("itm_") + g.messages : "", &g);
    read("ITM_PreciousListIra", "itm_precious", &category(6));
    read("CHR_Dr", "chr_dr_ms", nullptr);
    read("CHR_Bl", "chr_bl_ms", nullptr);
    // CHR_Bl 1124..1132 carry Japanese dummy name "ウツロ" in raw chr_bl_ms; mirror CHR_Dr 17..25 names.
    for (uint32_t k = 0; k < 9u; ++k) {
        if (const auto it = db.owners.find(17u + k); it != db.owners.end()) {
            const uint32_t bid = 1124u + k;
            db.owners[bid] = it->second;
            db.owner_names[bid] = db.owner_names[17u + k];
        }
    }
    return db;
}

struct Slot {
    uint32_t word, meta, serial;
};
static_assert(sizeof(Slot) == codex::kItemSlotStride);
constexpr size_t slots = codex::kItemBoxSlotsBytes / sizeof(Slot);
constexpr size_t extent = codex::kBaseOffItemBox + codex::kItemBoxSlotsBytes;
struct Snapshot {
    Holdings stock;
    std::map<uint32_t, size_t> positions;
    std::vector<alvis::loadout::EquippedSlot> equipped_slots;
    Selection party_owners;
    uint32_t gold = 0;
};
Snapshot inspect(const uint8_t *bytes, const uint8_t *ira = nullptr) {
    Snapshot out;
    auto get = [&](size_t off) {
        uint32_t v;
        std::memcpy(&v, bytes + off, 4);
        return v;
    };
    const uint32_t gval = get(0);
    out.gold = gval <= SellPlan::kGoldCap ? gval : 0u;
    auto get16 = [&](size_t off) {
        uint16_t v;
        std::memcpy(&v, bytes + off, 2);
        return v;
    };
    std::unordered_map<uint32_t, uint32_t> owners;
    if (ira)
        codex::read_ira_equipment(bytes, ira, codex::kIraSaveExtent, out.equipped_slots, &owners);
    else
        codex::read_equipment(bytes, out.equipped_slots, &owners);
    for (size_t i = 0; i < slots; i++) {
        auto off = codex::kBaseOffItemBox + i * sizeof(Slot);
        auto word = get(off), cat = (word >> 13) & 63, lid = word & 8191, count = (word >> 19) & 1023;
        const auto &g = category(cat);
        if (!lid || !count || !g.code)
            continue;
        auto id = g.offset + lid;
        auto &s = out.stock[id];
        s.count += count;
        ++s.copies;
        const uint32_t meta = get(off + 4);
        const uint32_t serial = get(off + 8);
        if (meta > s.latest_meta || (meta == s.latest_meta && serial > s.latest_serial)) {
            s.latest_meta = meta;
            s.latest_serial = serial;
        }
        if (cat == 2 || cat == 3 || cat >= 16)
            s.serials.push_back(serial);
        if (word & (1u << 30)) {
            ++s.equipped;
            auto it = owners.find((serial << 6) | cat);
            if (it != owners.end() && it->second && (cat == 2 || cat == 3))
                s.owners.push_back(it->second);
        }
        out.positions[id] = off;
    }
    // Reconcile equipped_slots against stock when a save-edited ItemBox copy lacks bit 30.
    std::unordered_map<uint32_t, std::vector<uint32_t>> eq_by_item;
    for (const auto &es : out.equipped_slots) {
        if (es.item_id) eq_by_item[es.item_id].push_back(es.owner_id);
    }
    for (const auto &[iid, ows] : eq_by_item) {
        auto sit = out.stock.find(iid);
        if (sit == out.stock.end()) continue;
        auto &s = sit->second;
        const uint32_t wear_n = (std::min<uint32_t>)(s.copies ? s.copies : s.count, static_cast<uint32_t>(ows.size()));
        if (s.equipped < wear_n) s.equipped = wear_n;
        if (s.owners.size() < ows.size()) {
            std::unordered_map<uint32_t, size_t> have, want;
            for (uint32_t ow : s.owners) ++have[ow];
            for (uint32_t ow : ows) ++want[ow];
            for (uint32_t ow : ows) {
                if (have[ow] < want[ow]) {
                    s.owners.push_back(ow);
                    ++have[ow];
                }
            }
        }
    }
    // Always order equipment owners by ascending Driver ID (< 1001) then Blade ID (>= 1001).
    for (auto &[iid, s] : out.stock) {
        if (s.owners.size() > 1) {
            std::sort(s.owners.begin(), s.owners.end());
        }
    }
    // Record active party Drivers and their engaged Blades so loadout displays can prioritize active party.
    if (ira) {
        for (unsigned s = 0; s < 3; ++s) {
            uint16_t v = get16(codex::kBaseOffPartyVanguard + s * codex::kPartySlotStride);
            uint16_t r1 = 0, r2 = 0;
            std::memcpy(&r1, ira + codex::kIraOffPartyRear1 + s * codex::kPartySlotStride, 2);
            std::memcpy(&r2, ira + codex::kIraOffPartyRear2 + s * codex::kPartySlotStride, 2);
            for (uint16_t h : {v, r1, r2}) {
                if (h >= 17u && h <= 19u) out.party_owners.insert(h);
                else if (const uint16_t bid = codex::torna_hero_to_blade_id(h); bid != 0u) out.party_owners.insert(bid);
            }
        }
    } else {
        for (unsigned s = 0; s < 3; ++s) {
            const uint16_t did = get16(codex::kBaseOffPartyVanguard + s * codex::kPartySlotStride);
            if (did && did <= 16) {
                out.party_owners.insert(did);
                const size_t boff = codex::kBaseOffDrivers + size_t(did - 1u) * codex::kDriverStride + codex::kDriverOffBlades;
                for (unsigned b = 0; b < 3; ++b) {
                    const uint16_t bid = get16(boff + b * 2u);
                    if (bid)
                        out.party_owners.insert(bid);
                }
            }
        }
    }
    return out;
}

// Game thread only. Native insert/erase preserves slot bookkeeping. Never
// synthesize a slot or erase by zeroing the quantity bits.
struct Native {
    Ctx *ctx;
    uint64_t mb;
    uint8_t *base;
    uint8_t *ira = nullptr;
    uint32_t call(uint32_t rva, uint32_t id, uint32_t arg = 0) const {
        const auto saved = *ctx;
        ctx->x[0] = id;
        ctx->x[1] = arg;
        nxrt::dispatch_call(ctx, mb + rva);
        uint32_t result = uint32_t(ctx->x[0]);
        *ctx = saved;
        return result;
    }
    // Retail manual-use actions. Never enter either mutator with zero stock:
    // the pouch path may clear a slot and the chip path can still change the weapon.
    ReplaceResult replace(const Replacement &p) const {
        constexpr auto no = ReplaceResult::Refused;
        auto u16 = [&](size_t off) {
            uint16_t v;
            std::memcpy(&v, base + off, 2);
            return v;
        };
        auto available = [&](std::initializer_list<uint32_t> entries) {
            for (auto rva : entries)
                if (!nxrt::fn_lookup(mb + rva)) return false;
            return true;
        };
        if (!p.count || p.count > 999 || !p.owner || p.before == p.after) return no;
        bool applied = false;
        if (p.weapon_type) {
            if (p.item < 10001 || p.item > 10100 || p.weapon_type > 38 || !p.before ||
                !p.after || p.after > 65535 || p.slot || !available({0x287810, 0x287870, 0x360ab0}))
                return no;
            // Match the retail slot mapping; reject the native fallback to slot zero.
            size_t index;
            if ((p.owner >= 1001 && p.owner <= 1013) || (p.owner >= 1197 && p.owner <= 1422))
                index = p.owner - 1001;
            else if (p.owner >= 1014 && p.owner <= 1189)
                index = p.owner - 994;
            else return no;
            const size_t off = codex::kBaseOffBladeTable + index * codex::kBladeSlotStride;
            if (!u16(off) || u16(off + 6) != p.owner || base[off + 0x821] != p.weapon_type ||
                u16(off + 0x82c) != p.before || count(p.item) != p.count ||
                call(0x287810, p.owner) != p.before || call(0x287870, p.owner, p.item) != p.after)
                return no;
            call(0x360ab0, p.owner, p.item);
            applied = u16(off + 0x82c) == p.after && call(0x287810, p.owner) == p.after;
        } else {
            const bool is_ira_drv = (p.owner >= 17u && p.owner <= 25u);
            if ((p.owner > 16 && !is_ira_drv) || (is_ira_drv && !ira) || p.slot >= 3 ||
                p.item < 40001 || p.item > 40500 || p.after != p.item ||
                !available({0x362d40, 0x362ef0, 0x362da0})) return no;
            uint8_t *slot_ptr = nullptr;
            uint16_t joined = 0, stored_id = 0, cur_id = 0;
            if (is_ira_drv) {
                const size_t off = (p.owner - 17u) * codex::kIraDriverStride;
                std::memcpy(&joined, ira + off + 0x20u, 2);
                std::memcpy(&stored_id, ira + off + 0x22u, 2);
                slot_ptr = ira + off + 0x584u + p.slot * 8u;
            } else {
                const size_t off = codex::kBaseOffDrivers + (p.owner - 1u) * codex::kDriverStride;
                std::memcpy(&joined, base + off + 12u, 2);
                std::memcpy(&stored_id, base + off + 14u, 2);
                slot_ptr = base + off + 0x570u + p.slot * 8u;
            }
            std::memcpy(&cur_id, slot_ptr + 4u, 2);
            if (!joined || stored_id != p.owner || !slot_ptr[6] ||
                cur_id != p.before || count(p.item) != p.count) return no;
            const auto saved = *ctx;
            auto invoke = [&](uint32_t fn, uint64_t arg) {
                *ctx = saved;
                ctx->x[0] = p.owner;
                ctx->x[1] = p.slot;
                ctx->x[2] = arg;
                nxrt::dispatch_call(ctx, mb + fn);
                auto result = ctx->x[0];
                *ctx = saved;
                return result;
            };
            // Match the menu: copy the existing 8-byte slot, replace only the ID.
            // Reserve guest stack space above the callee's frame.
            const auto scratch = (saved.x[31] & ~0xfull) - 16;
            if (!nxrt::mem::is_mapped(scratch, 16) ||
                invoke(0x362d40, 0) != reinterpret_cast<uint64_t>(slot_ptr) ||
                !(invoke(0x362ef0, p.item) & 1)) return no;
            auto *buf = reinterpret_cast<uint8_t *>(scratch);
            const uint16_t id = uint16_t(p.item);
            std::memcpy(buf, slot_ptr, 8);
            std::memcpy(buf + 4, &id, 2);
            ctx->x[31] = scratch;
            ctx->x[0] = p.owner;
            ctx->x[1] = p.slot;
            ctx->x[2] = scratch;
            nxrt::dispatch_call(ctx, mb + 0x362da0);
            *ctx = saved;
            float seconds;
            uint16_t after_id = 0;
            std::memcpy(&seconds, slot_ptr, 4);
            std::memcpy(&after_id, slot_ptr + 4u, 2);
            applied = after_id == id && slot_ptr[6] && std::isfinite(seconds) && seconds > 0;
        }
        return applied && count(p.item) == p.count - 1 ? ReplaceResult::Applied : ReplaceResult::Mismatch;
    }
    ReplaceResult replace(const arts::Plan &p) const {
        constexpr auto no = ReplaceResult::Refused;
        if (!p.valid()) return no;
        for (auto fn : {0x296480, 0x52e6e0, 0x290db0, 0x296600, 0x296720, 0x296af0, 0x2965c0, 0x33d5e0})
            if (!nxrt::fn_lookup(mb + fn)) return no;
        const bool is_ira_drv = arts::is_ira_driver(p.owner);
        if (is_ira_drv && (!ira || !nxrt::mem::is_mapped(uint64_t(ira), codex::kIraSaveExtent))) return no;
        uint8_t *art_root = is_ira_drv ? ira : base;
        const auto offset = is_ira_drv ? arts::ira_table(p.owner, p.weapon_type) : arts::table(p.owner, p.weapon_type);
        const auto lv = is_ira_drv ? arts::ira_level(p.owner, p.art) : arts::level(p.owner, p.art);
        if (!is_ira_drv && (offset >= arts::Extra || lv >= arts::Extra) &&
            !nxrt::mem::is_mapped(uint64_t(base), arts::Extent)) return no;
        uint32_t identity{};
        if (is_ira_drv)
            std::memcpy(&identity, ira + (p.owner - 17u) * codex::kIraDriverStride + 0x20u, 4);
        else
            std::memcpy(&identity, base + codex::kBaseOffDrivers + (p.owner - 1) * codex::kDriverStride + 12, 4);
        if (!(identity & 0xffff) || identity >> 16 != p.owner) return no;
        const auto saved = *ctx;
        const auto sp = (saved.x[31] & ~0xfull) - 32;
        if (!nxrt::mem::is_mapped(sp, 32)) return no;
        auto invoke = [&](uint32_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3 = 0) {
            ctx->x[31] = sp;
            ctx->x[0] = x0;
            ctx->x[1] = x1;
            ctx->x[2] = x2;
            ctx->x[3] = x3;
            ctx->x[4] = 0;
            nxrt::dispatch_call(ctx, mb + fn);
            auto result = ctx->x[0];
            *ctx = saved;
            return result;
        };
        auto slots = [&] {
            arts::Slots ids{};
            std::memcpy(ids.data(), art_root + offset, sizeof ids);
            return ids;
        };
        auto wp = [&] { return uint32_t(invoke(0x296720, p.owner, p.weapon_type, 0)); };
        auto rank = [&] { return call(0x290db0, p.owner, p.art); };
        if (invoke(0x296480, p.owner, p.weapon_type, 0) != uint64_t(art_root) + offset ||
            slots() != p.before || wp() != p.wp || art_root[lv] != p.rank || rank() != p.rank) return no;

        // Retail menu roster: three current slots and at most one learned reserve.
        // Rebuild it in guest stack storage so stale or foreign art IDs cannot enter either mutator.
        auto *scratch = reinterpret_cast<void *>(sp);
        std::array<uint32_t, 4> ids{};
        std::memcpy(scratch, ids.data(), sizeof ids);
        const auto count = invoke(0x52e6e0, sp, p.owner, p.weapon_type);
        std::memcpy(ids.data(), scratch, sizeof ids);
        if (count < 3 || count > 4 || !std::equal(p.before.begin(), p.before.end(), ids.begin()) ||
            std::find(ids.begin(), ids.begin() + count, p.art) == ids.begin() + count) return no;
        const auto after = p.after();
        if (p.upgrade()) {
            if (call(0x296af0, p.art) <= p.rank || call(0x296600, p.owner, p.art) != p.cost) return no;
            // The retail action loops up to its target level. Never forward an arbitrary target.
            invoke(0x33d5e0, p.owner, p.art, p.rank + 1);
        } else {
            std::memcpy(scratch, after.data(), sizeof after);
            invoke(0x2965c0, p.owner, p.weapon_type, sp);
        }
        const auto expected = p.rank + unsigned(p.upgrade());
        return slots() == after && art_root[lv] == expected && rank() == expected && wp() == p.wp - p.cost
             ? ReplaceResult::Applied : ReplaceResult::Mismatch;
    }
    uint32_t cap(uint32_t id) const {
        auto v = call(0x35ec20, id);
        return v > 0 && v <= 1023 ? v : 0;
    }
    uint32_t count(uint32_t id) const { return call(0x35e6d0, id); }
    bool ready() const {
        for (auto fn : {0x35ec20, 0x35e6d0, 0x35eb30, 0x35dfc0, 0x35e080})
            if (!nxrt::fn_lookup(mb + fn))
                return false;
        return true;
    }
    bool equip_ready() const {
        return nxrt::fn_lookup(mb + 0x360b60) && nxrt::fn_lookup(mb + 0x361100) &&
               (!ira || nxrt::fn_lookup(mb + 0x3615a0));
    }
    bool call_equip(const alvis::loadout::ApplyStep &step, uint32_t handle) const {
        if (step.kind == alvis::loadout::SlotKind::Charm && step.item_id == 0u) {
            // Retail f_71003615a0 swaps Charms directly (old unequipped automatically); never clear to 0.
            return true;
        }
        const uint64_t scratch = (ctx->x[31] & ~0xfull) - 0x40ull;
        if (!nxrt::mem::is_mapped(scratch, 16))
            return false;
        const auto saved = *ctx;
        uint32_t h = handle;
        std::memcpy(reinterpret_cast<void *>(scratch), &h, 4);
        if (step.kind == alvis::loadout::SlotKind::Accessory) {
            // Retail 3.0.1 f_7100360b60(driver_id, slot_idx, item_id, &handle)
            ctx->x[0] = step.owner_id;
            ctx->x[1] = step.slot_index;
            ctx->x[2] = step.item_id;
            ctx->x[3] = scratch;
            nxrt::dispatch_call(ctx, mb + 0x360b60);
        } else if (step.kind == alvis::loadout::SlotKind::Charm) {
            // Retail 3.0.1 f_71003615a0(driver_id, item_id, &handle)
            ctx->x[0] = step.owner_id;
            ctx->x[1] = step.item_id;
            ctx->x[2] = scratch;
            nxrt::dispatch_call(ctx, mb + 0x3615a0);
        } else {
            // Retail 3.0.1 f_7100361100(blade_id, item_id, slot_idx, &handle)
            ctx->x[0] = step.owner_id;
            ctx->x[1] = step.item_id;
            ctx->x[2] = step.slot_index;
            ctx->x[3] = scratch;
            nxrt::dispatch_call(ctx, mb + 0x361100);
        }
        const bool ok = (ctx->x[0] & 1u) != 0;
        *ctx = saved;
        return ok;
    }
    bool apply_loadout(const alvis::loadout::ApplyPlan &plan) const {
        for (const auto &u : plan.unequip_steps) {
            if (!call_equip(u, 0u))
                return false;
        }
        auto fresh = inspect(base, ira);
        for (const auto &e : plan.equip_steps) {
            // Prefer saved serial if it still exists and is unequipped; otherwise pass 0 so native picks a spare.
            uint32_t handle = 0u;
            if (e.serial) {
                const auto &st = lookup(fresh.stock, e.item_id);
                if (std::find(st.serials.begin(), st.serials.end(), e.serial) != st.serials.end()) {
                    const uint32_t cat = (e.kind == alvis::loadout::SlotKind::AuxCore) ? 3u : 2u;
                    bool already_worn = false;
                    for (const auto &es : fresh.equipped_slots)
                        if (es.item_id == e.item_id && es.serial == e.serial)
                            already_worn = true;
                    if (!already_worn)
                        handle = (e.serial << 6) | cat;
                }
            }
            if (!call_equip(e, handle))
                return false;
            fresh = inspect(base, ira);
        }
        return true;
    }
    bool change(const Line &line, const Snapshot &snap, bool restoring = false) const {
        auto [id, old, n, limit] = line;
        if (count(id) != old)
            return false;
        if (!old || !n) {
            if (!old && restoring && n > cap(id)) {
                // The native add path cannot recreate a previously overfull stack.
                // Ask it to allocate one unit, then restore quantity on its fresh slot.
                if (!(call(0x35eb30, id, 1) & 1u) || !(call(0x35dfc0, id, 1) & 1u))
                    return false;
                auto fresh = inspect(base, ira);
                if (lookup(fresh.stock, id).copies != 1 || lookup(fresh.stock, id).count != 1)
                    return false;
                return change({id, 1, n, limit}, fresh);
            }
            if (!old && !(call(0x35eb30, id, n) & 1u))
                return false;
            if (!(call(n ? 0x35dfc0 : 0x35e080, id, n ? n : old) & 1u))
                return false;
        } else {
            const auto pos = snap.positions.find(id);
            if (pos == snap.positions.end())
                return false;
            std::atomic_ref<uint32_t> slot(*reinterpret_cast<uint32_t *>(base + pos->second));
            uint32_t w = slot.load(), cat = (w >> 13) & 63;
            if (!category(cat).code || category(cat).offset + (w & 8191) != id || ((w >> 19) & 1023) != old ||
                (w & (1u << 30)))
                return false;
            if (!slot.compare_exchange_strong(w, (w & ~(1023u << 19)) | (n << 19)))
                return false;
        }
        return count(id) == n;
    }
    bool sell_batch(const SellPlan &plan, size_t &sold_lines_out, uint64_t &gold_added_out) const {
        sold_lines_out = 0;
        gold_added_out = 0;
        for (const auto &l : plan.lines) {
            const uint32_t cur = count(l.id);
            if (cur != l.before || l.qty == 0 || l.qty > cur)
                break;
            uint32_t removed = 0;
            if (l.gear) {
                for (uint32_t k = 0; k < l.qty; ++k) {
                    if (!(call(0x35e080, l.id, 1) & 1u))
                        break;
                    ++removed;
                }
            } else {
                if (call(0x35e080, l.id, l.qty) & 1u)
                    removed = l.qty;
            }
            const uint32_t after = count(l.id);
            const uint32_t actual = cur > after ? (cur - after) : 0u;
            if (actual > 0)
                gold_added_out += uint64_t(actual) * uint64_t(l.unit_price);
            if (removed != l.qty || actual != l.qty)
                break;
            ++sold_lines_out;
        }
        if (gold_added_out > 0) {
            std::atomic_ref<uint32_t> money(*reinterpret_cast<uint32_t *>(base));
            uint32_t cur = money.load();
            while (cur <= SellPlan::kGoldCap) {
                const uint64_t next64 = uint64_t(cur) + gold_added_out;
                const uint32_t next = next64 > SellPlan::kGoldCap ? SellPlan::kGoldCap : uint32_t(next64);
                if (money.compare_exchange_weak(cur, next))
                    break;
            }
        }
        return sold_lines_out == plan.lines.size();
    }
};

// Cross-thread mailbox. Only value snapshots cross it. The renderer never
// dereferences guest memory and the applet never waits for presentation.
enum class Stage { Browse, Edit, Review, Pending, Snapshots, ApplyReview, SellSelect, SellReview };
enum class Message {
    None,
    Saved,
    Undone,
    Refused,
    Failed,
    NoBackup,
    Stale,
    Full,
    NoUndo,
    MarkLimit,
    Partial,
    Protected,
    SnapSaved,
    SnapDeleted,
    SnapFull,
    SnapApplied,
    SnapUndone,
    Sold,
    SellEmpty
};
enum class Gate { Waiting, Unsupported, NoField, Busy, Conflict, Ready };
struct Bridge {
    std::mutex mu;
    std::atomic<bool> open{false}, gear_open{false}, typing{false}, status_open{false};
    std::optional<std::variant<Replacement, arts::Plan>> replacement;
    ReplaceResult replace_result{};
    std::optional<party_presets::Restore> restore;
    RestoreProgress progress{};
    Clock::time_point restore_until{};
    bool presets_open{};
    void stop_restore(formation::Result reason) {
        if (restore) {
            NXLOG_I("alvis", "preset restore end reason=%d completed=%zu/%zu",
                    int(reason), progress.completed, restore->size());
        }
        restore.reset();
        progress.result = reason;
    }
    void finish_step(formation::Result result) {
        if (!restore) return;
        if (result != formation::Result::Applied) { stop_restore(result); return; }
        ++progress.completed;
        restore_until = Clock::now() + std::chrono::seconds(8);
    }
    std::optional<formation::Plan> lineup;
    std::array<float,3> lineup_position{};
    bool relaxed{}, menu_open{}, marker_checked{};
    Clock::time_point position_until{};
    std::atomic<bool> tracking{false}; // Keep polling an accepted task even after F2 closes.
    uint64_t ticket{};
    formation::Result lineup_result{};
    Clock::time_point lineup_until{};
    Clock::time_point replace_until{};
    std::shared_ptr<const Holdings> stock;
    std::shared_ptr<const std::vector<alvis::loadout::EquippedSlot>> equipped_slots;
    std::shared_ptr<const Selection> party_owners;
    uint32_t gold = 0;
    uint64_t epoch = 0, lastVisit = 0, lastBase = 0;
    Gate gate = Gate::Waiting;
    Selection interest;
    std::map<uint32_t, uint32_t> limits;
    Clock::time_point next{};
    std::optional<Plan> request;
    std::optional<alvis::loadout::ApplyPlan> loadout_request;
    std::optional<SellPlan> sell_request;
    Clock::time_point expires{};
    Message result{};
    bool undo = false;
    bool loadout_undo = false;
    std::string input;
    std::array<bool, 256> held{};
    bool rearm = false;
} bridge;
void update(const Native &native, uint64_t visit, bool safe, bool supported, bool logos_enabled) {
    auto &b = bridge;
    std::unique_lock lock(b.mu, std::try_to_lock);
    if (!lock || (!b.open && !b.gear_open && !b.status_open && !b.tracking))
        return;
    auto now = Clock::now();
    if (!b.restore && !b.lineup && !b.request && !b.loadout_request && !b.sell_request && !b.replacement && now < b.next && visit == b.lastVisit &&
        (!b.lastBase || uint64_t(native.base) == b.lastBase))
        return;
    b.next = now + std::chrono::milliseconds(250);
    uint32_t mode = 0;
    auto obj = supported && visit && native.base ? game::deref_ptr(native.mb + 0xf26a78ull) : 0;
    const bool mode_ok = obj && game::read_guest(obj + 8, mode) &&
                         (mode == 0u || (mode == 1u && native.ira &&
                                         nxrt::mem::is_mapped(uint64_t(native.ira), codex::kIraSaveExtent)));
    const bool is_ira = mode_ok && mode == 1u;
    const bool live = mode_ok && !(uint64_t(native.base) & 3) &&
                      nxrt::mem::is_mapped(uint64_t(native.base), extent);
    auto key = live ? uint64_t(native.base) : 0;
    if (b.lastVisit != visit || b.lastBase != key) {
        ++b.epoch;
        b.lastVisit = visit;
        b.lastBase = key;
    }
    b.gate = !supported                     ? Gate::Unsupported
             : !live                        ? Gate::NoField
             : !safe                        ? Gate::Busy
             : nxrt::cheats::loaded_count() ? Gate::Conflict
             : !native.ready()              ? Gate::Unsupported
                                            : Gate::Ready;
    if (!b.tracking) {
        b.menu_open = b.status_open && live && party::formation_menu_open(native.ctx,native.mb);
        b.relaxed = b.status_open && !b.menu_open && b.gate == Gate::Ready && native.ctx &&
                    nxrt::fn_lookup(native.mb+0x308480) && (native.call(0x308480,0) & 1);
    }
    // Admit at most one operation per sample. An accepted native task keeps its own ticket
    // even when the panel closes. Cancellation removes only the remaining restore queue.
    if (b.restore && !b.lineup) {
        using R = formation::Result;
        auto &work = *b.restore;
        const auto index = b.progress.completed;
        if (!b.presets_open || !b.status_open || !live || b.epoch != work.epoch ||
            b.request || b.sell_request || b.loadout_request || b.replacement || now > b.restore_until) {
            b.stop_restore(R::Refused);
            return;
        }
        if (b.menu_open) { b.stop_restore(R::MenuOpen); return; }
        if (b.gate != Gate::Ready) {
            // Wait transiently for field gate during multi-step restore until b.restore_until expires.
            return;
        }
        codex::LiveProgressSnapshot current;
        size_t length = !is_ira && nxrt::mem::is_mapped(key,arts::Extent) ? arts::Extent : codex::kFormationExtent;
        if (!native.ctx || !nxrt::mem::is_mapped(key,length) ||
            !codex::parse_base_progress(native.base,length,current,codex::ProgressSource::Live,is_ira)) {
            b.stop_restore(R::Mismatch);
            return;
        }
        if (is_ira) {
            codex::parse_ira_progress(native.base,length,native.ira,codex::kIraSaveExtent,current);
        }
        if (!work.matches(current,index)) {
            b.stop_restore(R::Mismatch);
            return;
        }
        if (index == work.size()) { b.stop_restore(R::Applied); return; }
        // Wait for XC2's outer native actor tasks (0x641520) and control-actor respawn from the previous step
        // to settle cleanly before admitting the next step; otherwise enqueue_formation hits R::Busy or
        // R::NoPosition (~25-35ms after step 1 finishes) and aborts mid-restore.
        if (nxrt::fn_lookup(native.mb + 0x641520) && (native.call(0x641520, 0) & 1)) {
            b.gate = Gate::Busy;
            return;
        }
        if (index < work.edits.size() && !work.edits[index].direct()) {
            std::array<float, 3> pos{};
            if (!party::formation_position(native.ctx, native.mb, pos)) {
                b.gate = Gate::Busy;
                return;
            }
        }
        if (!work.gear.empty() && !native.equip_ready()) { b.stop_restore(R::Refused); return; }
        if (!work.uses.empty()) {
            const auto result=native.replace(work.uses[index]);
            b.finish_step(result==ReplaceResult::Applied ? R::Applied :
                          result==ReplaceResult::Mismatch ? R::Mismatch : R::Refused);
            return;
        }
        if (index==work.gear_index()) {
            const auto batch=work.loadout();
            if (!batch.valid(alvis::Title::XC2,b.epoch) || !native.apply_loadout(batch)) {
                b.stop_restore(R::Mismatch);
                return;
            }
            std::vector<party_presets::Slot> slots;
            if (is_ira) codex::read_ira_equipment(native.base, native.ira, codex::kIraSaveExtent, slots);
            else codex::read_equipment(native.base, slots);
            for (auto &[from,to] : work.gear) {
                auto *actual=party_presets::slot_at(slots,to);
                if (!actual || actual->item_id!=to.item_id) { b.stop_restore(R::Mismatch); return; }
            }
            b.finish_step(R::Applied);
            return;
        }
        if (index < work.edits.size()) {
            b.lineup = work.edits[index];
            b.ticket = ~uint64_t{};
            b.lineup_result = R::Pending;
            b.lineup_until = now + std::chrono::seconds(6);
        } else {
            const auto &a = work.assignments[index-work.edits.size()];
            const auto outcome = native.replace(a);
            if (outcome == ReplaceResult::Applied)
                work.expected_arts[{a.owner,a.weapon_type}] = a.after();
            b.finish_step(outcome == ReplaceResult::Applied ? R::Applied :
                          outcome == ReplaceResult::Mismatch ? R::Mismatch : R::Refused);
            return;
        }
    }
    if (b.lineup) {
        using R = formation::Result;
        const auto &p = *b.lineup;
        auto read_live_party = [&]() {
            return is_ira ? codex::read_party_ira(native.base, native.ira, codex::kIraSaveExtent)
                          : codex::read_party(native.base);
        };
        const bool same = live && p.epoch == b.epoch && native.ctx &&
                          nxrt::mem::is_mapped(key, codex::kFormationExtent);
        if (b.tracking) {
            // A missing ticket is meaningful only after successful admission on this visit.
            if (!same) b.lineup_result = R::Mismatch;
            else if (!(p.identity() ? party::identity_pending(native.ctx,native.mb,b.ticket)
                                    : bool(native.call(0x641640,uint32_t(b.ticket)) & 1))) {
                // The slots may already be correct while field actors are still being recreated.
                // Only poll for the actor. Never resubmit a completed party change.
                auto after = read_live_party();
                // The retail menu marks ordinary Rex loans outside the party request.
                // Wait for both endpoints to match, so a rejected task cannot leave a marker.
                if (p.borrowing() && !b.marker_checked && p.matches(after, true)) {
                    b.marker_checked = true;
                    native.call(0x27cc00, p.incoming, 1);
                    after = read_live_party();
                    NXLOG_I("party", "Rex loan id=%u bond=%u marker=%u", unsigned(p.incoming),
                            unsigned(p.input()->bond), native.call(0x27cba0,p.incoming) & 1);
                }
                if (!p.matches(after)) b.lineup_result = R::Mismatch;
                else if (p.change == formation::Change::Members) b.lineup_result = R::Applied;
                else {
                    std::array<float,3> pos{};
                    if (party::formation_position(native.ctx, native.mb, pos)) {
                        float distance2 = 0;
                        for (unsigned i = 0; i < pos.size(); ++i) {
                            const float delta = pos[i] - b.lineup_position[i];
                            distance2 += delta*delta;
                        }
                        NXLOG_I("party", "Blade edit position delta2=%.3f", distance2);
                        b.lineup_result = distance2 <= 25.f ? R::Applied : R::PositionUnverified;
                    } else if (b.position_until == Clock::time_point{}) {
                        b.position_until = now + std::chrono::seconds(2);
                        NXLOG_I("party", "Blade slots verified, waiting for control actor");
                    } else if (now >= b.position_until) b.lineup_result = R::PositionUnverified;
                }
            } else if (now > b.lineup_until) b.lineup_result = R::Mismatch;
        } else {
            const bool ready = same && b.status_open && b.gate == Gate::Ready && now <= b.lineup_until &&
                               !b.request && !b.sell_request && !b.loadout_request && !b.replacement &&
                               (!p.replacing() || p.native_relaxed == b.relaxed) &&
                               read_live_party().same_state(p.before);
            if (b.menu_open) b.lineup_result = R::MenuOpen;
            else if (b.restore && ready && nxrt::fn_lookup(native.mb + 0x641520) &&
                     (native.call(0x641520, 0) & 1)) {
                // Native outer tasks still draining between multi-step restore edits; wait until lineup_until.
                b.lineup_result = R::Pending;
                b.gate = Gate::Busy;
                return;
            } else {
                b.lineup_result = ready ? party::enqueue_formation(native.ctx, native.mb, p, b.ticket,
                                                                   b.lineup_position) : R::Refused;
                if (ready && (b.lineup_result == R::Busy || b.lineup_result == R::NoPosition) &&
                    now < b.lineup_until) {
                    b.lineup_result = R::Pending;
                    b.gate = Gate::Busy;
                    return;
                }
            }
            if (p.direct() && b.lineup_result == R::Applied && !p.matches(read_live_party()))
                b.lineup_result = R::Mismatch;
            if (b.lineup_result == R::Pending) {
                b.tracking = true;
                b.marker_checked = false;
                b.position_until = {};
                b.lineup_until = now + std::chrono::seconds(30);
                NXLOG_I("party", "formation accepted ticket=%llu change=%d driver=%u slots=%u/%u",
                        static_cast<unsigned long long>(b.ticket), int(p.change), p.driver, p.from, p.to);
            }
        }
        b.gate = Gate::Busy;
        if (b.lineup_result != R::Pending) {
            NXLOG_I("party", "formation end ticket=%llu result=%d change=%d driver=%u target=%u incoming=%u",
                    static_cast<unsigned long long>(b.ticket), int(b.lineup_result), int(p.change), p.driver, p.to, unsigned(p.incoming));
            b.finish_step(b.lineup_result);
            b.tracking = false;
            b.lineup.reset();
            b.next = {};
        }
        return;
    }
    b.limits.clear();
    if (b.replacement) {
        const auto p = *b.replacement;
        b.replacement.reset();
        std::visit([&](const auto &plan) {
            const bool valid = b.status_open && b.gate == Gate::Ready && plan.epoch == b.epoch &&
                               now <= b.replace_until && !b.request && !b.sell_request && !b.loadout_request;
            b.replace_result = valid ? native.replace(plan) : ReplaceResult::Refused;
            if constexpr (std::is_same_v<std::decay_t<decltype(plan)>, arts::Plan>) {
                NXLOG_I("alvis", "arts owner=%u type=%u art=%u target=%u rank=%u cost=%u result=%d",
                        plan.owner, plan.weapon_type, plan.art, plan.target, plan.rank, plan.cost, int(b.replace_result));
            } else {
                NXLOG_I("alvis", "status replacement owner=%u item=%u slot=%u result=%d",
                        plan.owner, plan.item, plan.slot, int(b.replace_result));
            }
        }, p);
    }
    if (!b.open && !b.gear_open) return;
    auto snap = live ? inspect(native.base, is_ira ? native.ira : nullptr) : Snapshot{};
    if (b.gate == Gate::Ready)
        for (auto id : b.interest)
            b.limits[id] = native.cap(id);
    if (b.request) {
        auto plan = std::move(*b.request);
        b.request.reset();
        bool valid = logos_enabled && b.gate == Gate::Ready && now <= b.expires &&
                     plan.valid(alvis::Title::XC2, b.epoch, snap.stock);
        if (valid)
            for (auto l : plan.lines) {
                // Re-check the title-specific whitelist on the game thread.
                bool allowed = false;
                for (const auto &g : groups)
                    if (l.id > g.offset && l.id - g.offset <= 1000 && stackable(g.code, l.id)) {
                        allowed = true;
                        break;
                    }
                if (!allowed) {
                    valid = false;
                    break;
                }
                uint32_t cap = native.cap(l.id);
                const auto limit = b.undo ? 1023u : (plan.override_cap && l.before && l.after ? 999u : cap);
                if (!cap || l.after > limit || native.count(l.id) != l.before ||
                    (!l.before && !(native.call(0x35eb30, l.id, b.undo && l.after > cap ? 1u : l.after) & 1u))) {
                    valid = false;
                    break;
                }
            }
        b.result = Message::Stale;
        if (valid) {
            size_t done = 0;
            for (auto &l : plan.lines) {
                const bool ok = native.change(l, snap, b.undo);
                NXLOG_I("alvis", "item %u: %u -> %u, observed %u (%s)", l.id, l.before, l.after, native.count(l.id),
                        ok ? "ok" : "check inventory");
                if (!ok)
                    break;
                ++done;
                if (!l.before || !l.after)
                    snap = inspect(native.base, is_ira ? native.ira : nullptr);
            }
            snap = inspect(native.base, is_ira ? native.ira : nullptr);
            b.result = done == plan.lines.size() ? (b.undo ? Message::Undone : Message::Saved)
                       : done                    ? Message::Partial
                                                 : Message::Failed;
        }
    }
    if (b.loadout_request) {
        auto plan = std::move(*b.loadout_request);
        b.loadout_request.reset();
        const bool valid = b.gate == Gate::Ready && now <= b.expires && native.equip_ready() &&
                           plan.valid(alvis::Title::XC2, b.epoch);
        b.result = Message::Stale;
        if (valid) {
            const bool ok = native.apply_loadout(plan);
            NXLOG_I("alvis", "loadout %s: unequip=%zu equip=%zu (%s)", b.loadout_undo ? "undo" : "apply",
                    plan.unequip_steps.size(), plan.equip_steps.size(), ok ? "ok" : "failed");
            snap = inspect(native.base, is_ira ? native.ira : nullptr);
            b.result = ok ? (b.loadout_undo ? Message::SnapUndone : Message::SnapApplied) : Message::Failed;
        }
    }
    if (b.sell_request) {
        auto plan = std::move(*b.sell_request);
        b.sell_request.reset();
        bool valid = b.gate == Gate::Ready && now <= b.expires && native.ready() &&
                     plan.title == alvis::Title::XC2 && plan.epoch && plan.epoch == b.epoch &&
                     !plan.lines.empty() && plan.lines.size() <= SellPlan::kMaxLines;
        if (valid) {
            Selection seen;
            for (const auto &l : plan.lines) {
                if (!seen.insert(l.id).second || !l.qty || !l.unit_price) {
                    valid = false;
                    break;
                }
                const auto &st = lookup(snap.stock, l.id);
                const uint32_t max_q = l.gear ? (st.copies > st.equipped ? st.copies - st.equipped : 0u) : st.count;
                if (!max_q || st.count != l.before || l.qty > max_q || native.count(l.id) != l.before) {
                    valid = false;
                    break;
                }
            }
        }
        b.result = Message::Stale;
        if (valid) {
            size_t sold_lines = 0;
            uint64_t gold_added = 0;
            const bool ok = native.sell_batch(plan, sold_lines, gold_added);
            NXLOG_I("alvis", "bulk sell: lines=%zu/%zu gold=+%llu (%s)", sold_lines, plan.lines.size(),
                    static_cast<unsigned long long>(gold_added), ok ? "ok" : "partial/failed");
            snap = inspect(native.base, is_ira ? native.ira : nullptr);
            b.result = ok ? Message::Sold : (sold_lines > 0 ? Message::Partial : Message::Failed);
        }
    }
    b.gold = snap.gold;
    if (!b.stock || *b.stock != snap.stock)
        b.stock = std::make_shared<Holdings>(std::move(snap.stock));
    if (!b.equipped_slots || *b.equipped_slots != snap.equipped_slots)
        b.equipped_slots = std::make_shared<std::vector<alvis::loadout::EquippedSlot>>(std::move(snap.equipped_slots));
    if (!b.party_owners || *b.party_owners != snap.party_owners)
        b.party_owners = std::make_shared<Selection>(std::move(snap.party_owners));
}

std::string paste() {
    std::string result;
    if (!OpenClipboard(nullptr))
        return result;
    if (auto handle = GetClipboardData(CF_UNICODETEXT)) {
        if (auto text = static_cast<const wchar_t *>(GlobalLock(handle))) {
            char out[256];
            int len = int(wcsnlen(text, (std::min)(size_t(60), GlobalSize(handle) / sizeof(wchar_t))));
            auto n = WideCharToMultiByte(CP_UTF8, 0, text, len, out, sizeof out, nullptr, nullptr);
            if (n > 0)
                result.assign(out, n);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return result;
}
constexpr int perPage = 10;
struct Layout {
    Rect r;
    Rect at(float x, float y, float w, float h) const { return {r.x + x * r.w, r.y + y * r.h, r.w * w, r.h * h}; }
    Rect tool(int i) const {
        constexpr float edge[] = {0, .195f, .381f, .557f, .835f, 1};
        return at(edge[i], .005f, edge[i + 1] - edge[i] - .008f, .072f);
    }
    Rect row(int i) const { return at(.004f, .152f + i * .073f, .544f, .068f); }
    Rect page(int i) const { return at(.005f + i * .414f, .91f, .13f, .069f); }
    Rect action(int i) const { return at(.582f + (i % 2) * .204f, .56f + (i / 2) * .085f, .194f, .075f); }
};
struct Browser {
    std::future<Data> job;
    Data db;
    bool failed = false;
    Query q;
    Selection stars, marked, sell_marked;
    SellPlan sell_plan;
    uint32_t gold = 0;
    int sell_review_page = 0;
    std::filesystem::path file;
    std::shared_ptr<const Holdings> stock = std::make_shared<Holdings>();
    std::shared_ptr<const std::vector<alvis::loadout::EquippedSlot>> equipped_slots =
        std::make_shared<std::vector<alvis::loadout::EquippedSlot>>();
    std::shared_ptr<const Selection> party_owners = std::make_shared<Selection>();
    std::vector<alvis::loadout::Preset> presets;
    int preset_idx = 0, diff_page = 0;
    alvis::loadout::ApplyPlan apply_plan;
    std::optional<alvis::loadout::Preset> undo_loadout;
    std::optional<alvis::loadout::Preset> pending_undo_loadout;
    bool loadout_reverting = false;
    std::map<uint32_t, uint32_t> limits;
    std::vector<uint32_t> rows;
    int index = 0, group = 0;
    uint64_t epoch = 0;
    Gate gate = Gate::Waiting;
    Message msg{};
    Stage stage{};
    Plan plan, undo;
    Clock::time_point deadline{};
    uint32_t target = 0;
    bool over = false, fill = false, reverting = false;
    int step = 0;
    std::function<bool()> backup;
    std::function<std::filesystem::path()> preferences;
    std::function<bool()> logos_enabled = [] { return false; };
    bool edits_allowed() const { return logos_enabled && logos_enabled(); }
    // Fitting Room Gear & Loadouts drawer UI state (shares catalog, stock, equipped_slots, presets & native apply).
    int drawer_tab = 0;         // 0 = Current Character Gear, 1 = Team Loadouts
    int drawer_pick_slot = -1;  // >= 0 when picking an item for slot_index
    int drawer_pick_scroll = 0;
    int drawer_diff_scroll = 0;
    Sort drawer_pick_sort = Sort::EffectDesc;
    bool drawer_spare_only = false;
    bool drawer_confirm_apply = false;
    bool drawer_confirm_undo = false;
    Clock::time_point drawer_confirm_deadline{};
    uint32_t drawer_last_owner = 0;
    bool drawer_last_is_driver = false;
    uint32_t id() const { return index >= 0 && index < int(rows.size()) ? rows[index] : 0; }
    uint32_t cap(uint32_t key) const {
        auto i = limits.find(key);
        return i == limits.end() ? 0 : i->second;
    }
    bool editable(uint32_t key) const {
        const auto &s = lookup(*stock, key);
        return db.items.contains(key) && db.items.at(key).stack && !s.equipped && s.copies <= 1;
    }
    void rebuild(bool keep = false) {
        auto last = id();
        q.english = ui::hub_english();
        rows = search(db.items, *stock, q, stars, marked, db.owner_names);
        auto found = keep ? std::find(rows.begin(), rows.end(), last) : rows.end();
        index = found != rows.end() ? int(found - rows.begin()) : 0;
    }
    void cancel(Message note = Message::None) {
        stage = Stage::Browse;
        msg = note;
        plan = {};
        fill = over = reverting = false;
    }
    std::filesystem::path loadouts_file() const {
        return file.empty() ? std::filesystem::path{} : (file.parent_path() / "alvis_loadouts.txt");
    }
    void load_presets() {
        presets.clear();
        preset_idx = 0;
        diff_page = 0;
        const auto lf = loadouts_file();
        if (lf.empty())
            return;
        std::ifstream in(lf);
        if (in)
            presets = alvis::loadout::parse_presets(in);
    }
    void save_presets() {
        const auto lf = loadouts_file();
        if (lf.empty())
            return;
        std::error_code ec;
        std::filesystem::create_directories(lf.parent_path(), ec);
        std::ofstream out(lf, std::ios::binary);
        out << alvis::loadout::serialize_presets(presets);
    }
    void capture_preset(bool overwrite_selected) {
        if (!equipped_slots || equipped_slots->empty()) {
            msg = Message::Refused;
            return;
        }
        if (overwrite_selected && !presets.empty() && preset_idx >= 0 && preset_idx < int(presets.size())) {
            presets[preset_idx].slots = *equipped_slots;
            save_presets();
            diff_page = 0;
            msg = Message::SnapSaved;
            return;
        }
        if (presets.size() >= 12) {
            msg = Message::SnapFull;
            return;
        }
        const std::string name = std::string(tr("配装方案 #", "Loadout #")) + std::to_string(presets.size() + 1);
        presets.push_back({name, alvis::Title::XC2, *equipped_slots});
        preset_idx = int(presets.size()) - 1;
        diff_page = 0;
        save_presets();
        msg = Message::SnapSaved;
    }
    void delete_preset() {
        if (presets.empty() || preset_idx < 0 || preset_idx >= int(presets.size()))
            return;
        presets.erase(presets.begin() + preset_idx);
        if (preset_idx >= int(presets.size()))
            preset_idx = presets.empty() ? 0 : int(presets.size()) - 1;
        diff_page = 0;
        save_presets();
        msg = Message::SnapDeleted;
    }
    void open() {
        if (!job.valid() && db.items.empty()) {
            failed = false;
            job = std::async(std::launch::async, load);
        }
        stars.clear();
        std::ifstream in(file);
        for (uint32_t v; in >> v;)
            stars.insert(v);
        load_presets();
        cancel();
        marked.clear();
        undo = {};
        undo_loadout.reset();
        pending_undo_loadout.reset();
        apply_plan = {};
        loadout_reverting = false;
        q = {};
        group = 0;
        epoch = 0;
        stock = std::make_shared<Holdings>();
        equipped_slots = std::make_shared<std::vector<alvis::loadout::EquippedSlot>>();
        limits.clear();
        rows.clear();
        index = 0;
        gate = Gate::Waiting;
        std::lock_guard lock(bridge.mu);
        bridge.input.clear();
        bridge.stock.reset();
        bridge.equipped_slots.reset();
        bridge.next = {};
        bridge.lastVisit = bridge.lastBase = 0;
        bridge.gate = Gate::Waiting;
        bridge.result = {};
        bridge.interest.clear();
        bridge.limits.clear();
        bridge.open = true;
    }
    void close() {
        std::lock_guard lock(bridge.mu);
        bridge.open = false;
        bridge.typing = false;
        bridge.request.reset();
        bridge.loadout_request.reset();
        bridge.input.clear();
    }
    void tick() {
        if (!bridge.open && !bridge.gear_open)
            return;
        bool dirty = q.english != ui::hub_english();
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                db = job.get();
            } catch (...) {
                db = {};
            }
            failed = db.items.empty();
            dirty = true;
        }
        std::string keys;
        Message result{};
        {
            std::lock_guard lock(bridge.mu);
            gate = bridge.gate;
            gold = bridge.gold;
            if (bridge.stock && stock != bridge.stock) {
                stock = bridge.stock;
                dirty = true;
            }
            if (bridge.equipped_slots && equipped_slots != bridge.equipped_slots)
                equipped_slots = bridge.equipped_slots;
            if (bridge.party_owners && party_owners != bridge.party_owners)
                party_owners = bridge.party_owners;
            if (epoch != bridge.epoch) {
                epoch = bridge.epoch;
                undo = {};
                undo_loadout.reset();
                marked.clear();
                sell_marked.clear();
                sell_plan = {};
                dirty = true;
            }
            limits = bridge.limits;
            keys.swap(bridge.input);
            result = std::exchange(bridge.result, Message::None);
        }
        if (!keys.empty()) {
            for (char ch : keys) {
                if (ch == '\b') {
                    if (!q.text.empty()) {
                        auto n = q.text.size() - 1;
                        while (n && (uint8_t(q.text[n]) & 192) == 128)
                            --n;
                        q.text.resize(n);
                    }
                } else if (ch == 22) {
                    auto s = paste();
                    if (!s.empty())
                        q.text = clean(s);
                } else if (q.text.size() < 80)
                    q.text += ch;
            }
            dirty = true;
            index = 0;
        }
        if (dirty) {
            rebuild(keys.empty());
        }
        if (result != Message::None) {
            if (result == Message::SnapApplied || result == Message::SnapUndone) {
                if (result == Message::SnapApplied)
                    undo_loadout = std::move(pending_undo_loadout);
                else
                    undo_loadout.reset();
                pending_undo_loadout.reset();
                apply_plan = {};
                loadout_reverting = false;
                stage = Stage::Snapshots;
                msg = result;
                rebuild(true);
            } else if (result == Message::Sold) {
                sell_marked.clear();
                sell_plan = {};
                stage = Stage::SellSelect;
                msg = result;
                rebuild(true);
            } else {
                undo = {};
                if (result == Message::Saved) {
                    undo = plan;
                    undo.override_cap = true;
                    for (auto &l : undo.lines) {
                        std::swap(l.before, l.after);
                        l.limit = 1023;
                    }
                    marked.clear();
                    rebuild(true);
                }
                if (stage == Stage::ApplyReview || stage == Stage::Snapshots || stage == Stage::Pending) {
                    pending_undo_loadout.reset();
                    apply_plan = {};
                    loadout_reverting = false;
                }
                cancel(result);
            }
        }
        if (stage == Stage::ApplyReview &&
            (gate != Gate::Ready || epoch != apply_plan.epoch || Clock::now() > deadline)) {
            apply_plan = {};
            pending_undo_loadout.reset();
            loadout_reverting = false;
            stage = Stage::Snapshots;
            msg = Message::Stale;
        }
        if (!edits_allowed()) {
            if (!marked.empty() || !undo.lines.empty() || stage == Stage::Edit || stage == Stage::Review ||
                q.filter == Filter::Marked) {
                marked.clear();
                undo = {};
                if (stage == Stage::Edit || stage == Stage::Review)
                    cancel();
                if (q.filter == Filter::Marked)
                    q.filter = Filter::Owned;
                rebuild(true);
            }
        }
        if (!undo.lines.empty() && !undo.valid(alvis::Title::XC2, epoch, *stock))
            undo = {};
        if ((stage == Stage::Edit || stage == Stage::Review) &&
            (gate != Gate::Ready || epoch != plan.epoch || (stage == Stage::Review && Clock::now() > deadline) ||
             std::any_of(plan.lines.begin(), plan.lines.end(),
                         [&](auto l) { return l.before != lookup(*stock, l.id).count; })))
            cancel(Message::Stale);
        Selection interest = marked;
        if (editable(id()))
            interest.insert(id());
        for (auto l : plan.lines)
            interest.insert(l.id);
        std::lock_guard lock(bridge.mu);
        if (bridge.interest != interest) {
            bridge.interest = std::move(interest);
            bridge.next = {};
        }
    }
    void favorite() {
        if (!id())
            return;
        if (!stars.erase(id())) {
            stars.insert(id());
            sell_marked.erase(id()); // Favorited items are strictly protected from bulk sell.
        }
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream f(file);
        for (auto v : stars)
            f << v << '\n';
        f.close();
        if (!f)
            ui::push_toast("Alvis", tr("收藏仅本次有效", "Favorites saved for this session only"));
        rebuild(true);
    }
    void enter_sell_mode() {
        stage = Stage::SellSelect;
        sell_marked.clear();
        sell_plan = {};
        sell_review_page = 0;
        msg = {};
        if (q.filter == Filter::Owned || q.filter == Filter::All || q.filter == Filter::Missing) {
            q.filter = Filter::Spare;
            if (q.sort == Sort::Id)
                q.sort = Sort::EffectAsc;
            rebuild();
            if (rows.empty()) {
                q.filter = Filter::Owned;
                rebuild();
            }
        }
    }
    void toggle_sell_mark() {
        if (!id() || !db.items.contains(id()))
            return;
        if (sell_marked.erase(id())) {
            msg = {};
            return;
        }
        const auto &it = db.items.at(id());
        const auto &st = lookup(*stock, id());
        if (sellable_quantity(it, st, stars) == 0u) {
            msg = Message::Protected;
            return;
        }
        if (sell_marked.size() >= SellPlan::kMaxLines) {
            msg = Message::MarkLimit;
            return;
        }
        sell_marked.insert(id());
        msg = {};
    }
    void select_visible_sellable() {
        size_t added = 0;
        for (uint32_t key : rows) {
            if (sell_marked.size() >= SellPlan::kMaxLines) {
                msg = Message::MarkLimit;
                break;
            }
            if (!db.items.contains(key))
                continue;
            const auto &it = db.items.at(key);
            const auto &st = lookup(*stock, key);
            if (sellable_quantity(it, st, stars) > 0u) {
                if (sell_marked.insert(key).second)
                    ++added;
            }
        }
        if (!added && sell_marked.empty())
            msg = Message::SellEmpty;
    }
    uint64_t sell_marked_gold() const {
        uint64_t sum = 0;
        for (uint32_t key : sell_marked) {
            auto it = db.items.find(key);
            if (it == db.items.end())
                continue;
            const uint32_t qty = sellable_quantity(it->second, lookup(*stock, key), stars);
            sum += uint64_t(qty) * uint64_t(sell_unit_price(it->second));
        }
        return sum;
    }
    void review_sell() {
        if (gate != Gate::Ready)
            return;
        SellPlan p{alvis::Title::XC2, epoch, gold, {}};
        for (uint32_t key : sell_marked) {
            auto it = db.items.find(key);
            if (it == db.items.end())
                continue;
            const auto &item = it->second;
            const auto &st = lookup(*stock, key);
            const uint32_t qty = sellable_quantity(item, st, stars);
            const uint32_t unit = sell_unit_price(item);
            if (qty > 0u && unit > 0u)
                p.lines.push_back({key, st.count, qty, unit, item.gear});
        }
        if (!p.valid(alvis::Title::XC2, epoch, db.items, *stock, stars)) {
            msg = p.lines.empty() ? Message::SellEmpty : Message::Stale;
            return;
        }
        sell_plan = std::move(p);
        sell_review_page = 0;
        deadline = Clock::now() + std::chrono::seconds(20);
        stage = Stage::SellReview;
        msg = {};
    }
    void submit_sell() {
        if (gate != Gate::Ready || Clock::now() > deadline ||
            !sell_plan.valid(alvis::Title::XC2, epoch, db.items, *stock, stars)) {
            stage = Stage::SellSelect;
            sell_plan = {};
            msg = Message::Stale;
            return;
        }
        if (!backup || !backup()) {
            stage = Stage::SellSelect;
            sell_plan = {};
            msg = Message::NoBackup;
            return;
        }
        {
            std::lock_guard lock(bridge.mu);
            bridge.sell_request = sell_plan;
            bridge.expires = Clock::now() + std::chrono::seconds(3);
            bridge.result = Message::None;
            bridge.next = {};
        }
        stage = Stage::Pending;
        msg = {};
    }
    void mark() {
        if (!edits_allowed() || !id())
            return;
        if (!marked.erase(id())) {
            if (!editable(id())) {
                msg = Message::Protected;
                return;
            }
            if (marked.size() >= 32) {
                msg = Message::MarkLimit;
                return;
            }
            marked.insert(id());
        }
        msg = {};
        rebuild(true);
    }
    void start(bool restore) {
        msg = {};
        if (!edits_allowed())
            return;
        if (gate != Gate::Ready) {
            msg = Message::Refused;
            return;
        }
        if (restore) {
            if (undo.lines.empty()) {
                msg = Message::NoUndo;
                return;
            }
            plan = undo;
            reverting = true;
            stage = Stage::Review;
            deadline = Clock::now() + std::chrono::seconds(20);
            return;
        }
        auto ids = marked.empty() ? Selection{id()} : marked;
        plan = {alvis::Title::XC2, epoch};
        for (auto key : ids) {
            if (!editable(key)) {
                cancel(Message::Protected);
                return;
            }
            auto n = lookup(*stock, key).count;
            plan.lines.push_back({key, n, n, 0});
        }
        fill = ids.size() > 1;
        target = plan.lines.front().before;
        over = false;
        step = 0;
        stage = Stage::Edit;
    }
    void review() {
        if (stage != Stage::Edit)
            return;
        Plan preview{alvis::Title::XC2, epoch, {}, over};
        for (auto l : plan.lines) {
            auto limit = cap(l.id);
            if (!limit) {
                msg = Message::Refused;
                return;
            }
            l.limit = over && l.before ? 999 : limit;
            l.after = fill ? limit : target;
            if (l.after == l.before || (fill && l.before > limit))
                continue;
            if (l.after > l.limit) {
                msg = Message::Full;
                return;
            }
            preview.lines.push_back(l);
        }
        if (!preview.valid(alvis::Title::XC2, epoch, *stock)) {
            msg = Message::Refused;
            return;
        }
        plan = std::move(preview);
        stage = Stage::Review;
        msg = {};
        deadline = Clock::now() + std::chrono::seconds(20);
    }
    void start_apply_loadout(bool restore) {
        msg = {};
        if (gate != Gate::Ready) {
            msg = Message::Refused;
            return;
        }
        const alvis::loadout::Preset *target_preset = nullptr;
        if (restore) {
            if (!undo_loadout) {
                msg = Message::NoUndo;
                return;
            }
            target_preset = &*undo_loadout;
        } else {
            if (presets.empty() || preset_idx < 0 || preset_idx >= int(presets.size())) {
                msg = Message::Refused;
                return;
            }
            target_preset = &presets[preset_idx];
        }
        auto p = alvis::loadout::build_apply_plan(alvis::Title::XC2, epoch, *target_preset, *equipped_slots, *stock);
        if (!p.valid(alvis::Title::XC2, epoch)) {
            msg = Message::Refused;
            return;
        }
        apply_plan = std::move(p);
        loadout_reverting = restore;
        if (!restore)
            pending_undo_loadout = alvis::loadout::Preset{"Undo", alvis::Title::XC2, *equipped_slots};
        else
            pending_undo_loadout.reset();
        deadline = Clock::now() + std::chrono::seconds(20);
        stage = Stage::ApplyReview;
    }
    void submit_loadout() {
        if (stage != Stage::ApplyReview || gate != Gate::Ready || Clock::now() > deadline) {
            apply_plan = {};
            pending_undo_loadout.reset();
            stage = Stage::Snapshots;
            msg = Message::Stale;
            return;
        }
        if (!backup()) {
            apply_plan = {};
            pending_undo_loadout.reset();
            stage = Stage::Snapshots;
            msg = Message::NoBackup;
            return;
        }
        std::lock_guard lock(bridge.mu);
        if (bridge.gate != Gate::Ready || Clock::now() > deadline || !apply_plan.valid(alvis::Title::XC2, bridge.epoch)) {
            apply_plan = {};
            pending_undo_loadout.reset();
            stage = Stage::Snapshots;
            msg = Message::Stale;
            return;
        }
        bridge.loadout_request = apply_plan;
        bridge.loadout_undo = loadout_reverting;
        bridge.expires = Clock::now() + std::chrono::seconds(2);
        stage = Stage::Pending;
    }
    void submit() {
        if (stage != Stage::Review || gate != Gate::Ready || Clock::now() > deadline) {
            cancel(Message::Stale);
            return;
        }
        if (!backup()) {
            cancel(Message::NoBackup);
            return;
        }
        std::lock_guard lock(bridge.mu);
        if (bridge.gate != Gate::Ready || !bridge.stock || Clock::now() > deadline ||
            !plan.valid(alvis::Title::XC2, bridge.epoch, *bridge.stock)) {
            cancel(Message::Stale);
            return;
        }
        bridge.request = plan;
        bridge.undo = reverting;
        bridge.expires = Clock::now() + std::chrono::seconds(2);
        stage = Stage::Pending;
    }

    int reviewPage = 0;
    static int amount(int step) { return step == 0 ? 1 : step == 1 ? 10 : 100; }
    bool input(const ui::HubInputEvent &e, Rect area) {
        if (stage == Stage::Pending)
            return true;
        Layout l{area};
        auto hit = [&](Rect b) {
            return e.mouse_click && e.mouse_in_safe && e.mouse_x >= b.x && e.mouse_x < b.x + b.w &&
                   e.mouse_y >= b.y && e.mouse_y < b.y + b.h;
        };
        if (bridge.typing) {
            if (e.confirm || e.cancel || e.mouse_click)
                bridge.typing = false;
            return true;
        }
        int a = -1;
        for (int i = 0; i < 8; i++)
            if (hit(l.action(i)))
                a = i;
        if (stage == Stage::SellReview) {
            const int pages = (std::max)(1, int((sell_plan.lines.size() + 3) / 4));
            if (e.cancel || a == 7) {
                sell_plan = {};
                stage = Stage::SellSelect;
                msg = {};
            } else if (e.confirm || a == 6) {
                submit_sell();
            } else if (e.down || e.right || e.mouse_wheel_y < 0 || a == 5) {
                sell_review_page = (sell_review_page + 1) % pages;
            } else if (e.up || e.left || e.mouse_wheel_y > 0 || a == 4) {
                sell_review_page = sell_review_page ? sell_review_page - 1 : pages - 1;
            }
            return true;
        }
        if (stage == Stage::ApplyReview) {
            if (e.cancel || a == 7) {
                apply_plan = {};
                pending_undo_loadout.reset();
                loadout_reverting = false;
                stage = Stage::Snapshots;
                msg = {};
            } else if (e.confirm || a == 6) {
                submit_loadout();
            }
            return true;
        }
        if (stage == Stage::Snapshots) {
            if (e.cancel || a == 7) {
                stage = Stage::Browse;
                msg = {};
            } else if (a == 0 || e.confirm) {
                start_apply_loadout(false);
            } else if (a == 1 || e.reset_view) {
                start_apply_loadout(true);
            } else if (a == 2) {
                capture_preset(false);
            } else if (a == 3) {
                capture_preset(true);
            } else if (a == 4) {
                delete_preset();
            } else if ((a == 5 || e.down) && !presets.empty()) {
                preset_idx = (preset_idx + 1) % int(presets.size());
                diff_page = 0;
                msg = {};
            } else if (e.up && !presets.empty()) {
                preset_idx = preset_idx ? preset_idx - 1 : int(presets.size()) - 1;
                diff_page = 0;
                msg = {};
            } else if ((a == 6 || e.right || e.mouse_wheel_y < 0) && !presets.empty()) {
                const auto diff = alvis::loadout::diff_preset(presets[preset_idx], *equipped_slots, *stock);
                const int pages = (std::max)(1, int((diff.changes.size() + 3) / 4));
                diff_page = (diff_page + 1) % pages;
            } else if ((e.left || e.mouse_wheel_y > 0) && !presets.empty()) {
                const auto diff = alvis::loadout::diff_preset(presets[preset_idx], *equipped_slots, *stock);
                const int pages = (std::max)(1, int((diff.changes.size() + 3) / 4));
                diff_page = diff_page ? diff_page - 1 : pages - 1;
            }
            return true;
        }
        if (stage == Stage::Review) {
            if (e.cancel || a == 7)
                cancel();
            else if (e.confirm || a == 6)
                submit();
            else if (e.down || e.right || e.mouse_wheel_y < 0 || a == 5)
                reviewPage = (reviewPage + 1) % int((plan.lines.size() + 3) / 4);
            else if (e.up || e.left || e.mouse_wheel_y > 0 || a == 4)
                reviewPage = reviewPage ? reviewPage - 1 : int((plan.lines.size() - 1) / 4);
            return true;
        }
        reviewPage = 0;
        if (stage == Stage::Edit) {
            if (e.cancel || a == 7) {
                cancel();
                return true;
            }
            if (e.confirm || a == 6) {
                review();
                return true;
            }
            if (e.left || e.right || e.action_l || a == 2)
                step = (step + (e.left ? 2 : 1)) % 3;
            if (e.up || a == 1 || e.mouse_wheel_y > 0) {
                fill = false;
                target = (std::min)(999u, target + amount(step));
                msg = {};
            }
            if (e.down || a == 0 || e.mouse_wheel_y < 0) {
                fill = false;
                target -= (std::min)(target, uint32_t(amount(step)));
                msg = {};
            }
            if (e.action_x || a == 3) {
                fill = true;
                msg = {};
            }
            if (e.action_y || a == 4) {
                fill = false;
                target = 0;
                msg = {};
            }
            if (a == 5 || e.reset_view || e.toggle_pure_view) {
                over = !over;
                msg = {};
            }
            return true;
        }
        if (stage == Stage::SellSelect) {
            if (e.cancel || a == 7) {
                sell_marked.clear();
                sell_plan = {};
                stage = Stage::Browse;
                msg = {};
                return true;
            }
            if (hit(l.tool(3)) || e.toggle_pure_view) {
                std::lock_guard lock(bridge.mu);
                bridge.held.fill(false);
                bridge.held['H'] = e.toggle_pure_view;
                bridge.rearm = false;
                bridge.typing = true;
                return true;
            }
            if (hit(l.tool(4))) {
                q = {};
                q.filter = Filter::Spare;
                q.sort = Sort::EffectAsc;
                sell_marked.clear();
                group = 0;
                msg = {};
                rebuild();
                return true;
            }
            if (e.left || e.right || hit(l.tool(0))) {
                group = (group + (e.left ? int(std::size(groups)) - 1 : 1)) % int(std::size(groups));
                q.category = groups[group].code;
                rebuild();
                msg = {};
            }
            if (e.action_y || hit(l.tool(1))) {
                q.filter = Filter((int(q.filter) + 1) % int(Filter::Count));
                if (!edits_allowed() && q.filter == Filter::Marked)
                    q.filter = Filter((int(q.filter) + 1) % int(Filter::Count));
                rebuild();
                msg = {};
            }
            if (hit(l.tool(2)) || e.toggle_hud_hide) {
                q.sort = Sort((int(q.sort) + 1) % int(Sort::Count));
                rebuild(true);
            }
            if (a == 0 || e.action_l || e.confirm)
                toggle_sell_mark();
            if (a == 1)
                select_visible_sellable();
            if (a == 2) {
                sell_marked.clear();
                msg = {};
            }
            if (a == 3 || e.action_x)
                favorite();
            if (a == 4) {
                q.filter = q.filter == Filter::Spare ? Filter::Owned : Filter::Spare;
                rebuild();
                msg = {};
            }
            if (a == 5) {
                q.sort = q.sort == Sort::EffectAsc ? Sort::EffectDesc : Sort::EffectAsc;
                rebuild(true);
                msg = {};
            }
            if (a == 6)
                review_sell();
            if (!rows.empty()) {
                int p = index / perPage * perPage;
                for (int i = 0; i < perPage && p + i < int(rows.size()); i++)
                    if (hit(l.row(i))) {
                        if (index == p + i)
                            toggle_sell_mark();
                        else {
                            index = p + i;
                            msg = {};
                        }
                    }
                int delta = e.up                                                  ? -1
                            : e.down                                              ? 1
                            : e.mouse_wheel_y > 0 || hit(l.page(0)) || e.zoom_out ? -perPage
                            : e.mouse_wheel_y < 0 || hit(l.page(1)) || e.zoom_in  ? perPage
                                                                                  : 0;
                if (delta) {
                    index = std::clamp(index + delta, 0, int(rows.size()) - 1);
                    msg = {};
                }
            }
            return true;
        }
        if (e.cancel)
            return false;
        if (hit(l.tool(3)) || e.toggle_pure_view) {
            std::lock_guard lock(bridge.mu);
            bridge.held.fill(false);
            bridge.held['H'] = e.toggle_pure_view;
            bridge.rearm = false;
            bridge.typing = true;
            return true;
        }
        if (hit(l.tool(4))) {
            q = {};
            marked.clear();
            group = 0;
            msg = {};
            rebuild();
            return true;
        }
        if (e.left || e.right || hit(l.tool(0))) {
            group = (group + (e.left ? int(std::size(groups)) - 1 : 1)) % int(std::size(groups));
            q.category = groups[group].code;
            rebuild();
            msg = {};
        }
        if (e.action_y || hit(l.tool(1))) {
            q.filter = Filter((int(q.filter) + 1) % int(Filter::Count));
            if (!edits_allowed() && q.filter == Filter::Marked)
                q.filter = Filter((int(q.filter) + 1) % int(Filter::Count));
            rebuild();
            msg = {};
        }
        if (hit(l.tool(2)) || e.toggle_hud_hide) {
            q.sort = Sort((int(q.sort) + 1) % int(Sort::Count));
            rebuild(true);
        }
        if (e.action_x || a == 0)
            favorite();
        if (edits_allowed()) {
            if (e.action_l || a == 1)
                mark();
            if (a == 2) {
                marked.clear();
                rebuild(true);
            }
            if (a == 3) {
                q.filter = Filter::Favorites;
                rebuild();
            }
            if (a == 4) {
                q.filter = Filter::Marked;
                rebuild();
            }
            if (a == 5 || e.reset_view)
                start(true);
            if (a == 6 || e.confirm)
                start(false);
            if (a == 7)
                enter_sell_mode();
        } else {
            if (a == 1) {
                q.filter = Filter::Favorites;
                rebuild();
            }
            if (a == 2) {
                q.filter = Filter::Equipped;
                q.category = 0;
                group = 0;
                rebuild();
            }
            if (a == 3) {
                stage = Stage::Snapshots;
                diff_page = 0;
                msg = {};
            }
            if (a == 4) {
                q.filter = q.filter == Filter::All ? Filter::Owned : Filter::All;
                rebuild();
            }
            if (a == 5)
                enter_sell_mode();
        }
        if (!rows.empty()) {
            int p = index / perPage * perPage;
            for (int i = 0; i < perPage && p + i < int(rows.size()); i++)
                if (hit(l.row(i))) {
                    index = p + i;
                    msg = {};
                }
            int delta = e.up                                                  ? -1
                        : e.down                                              ? 1
                        : e.mouse_wheel_y > 0 || hit(l.page(0)) || e.zoom_out ? -perPage
                        : e.mouse_wheel_y < 0 || hit(l.page(1)) || e.zoom_in  ? perPage
                                                                              : 0;
            if (delta) {
                index = std::clamp(index + delta, 0, int(rows.size()) - 1);
                msg = {};
            }
        }
        return true;
    }
    const char *status() const {
        if (failed)
            return tr("物品表读取失败", "Catalog unavailable");
        if (db.items.empty())
            return tr("正在读取物品资料…", "Loading catalog...");
        switch (gate) {
        case Gate::Unsupported:
            return tr("版本或原生函数不支持", "Unsupported game build");
        case Gate::Waiting:
        case Gate::NoField:
            return tr("请进入本篇自由探索", "Enter the base game field");
        case Gate::Busy:
            return tr("当前状态只读", "Read only while busy");
        case Gate::Conflict:
            return tr("运行时金手指开启，只读", "Read only with runtime cheats");
        default:
            break;
        }
        switch (msg) {
        case Message::Saved:
            return tr("已修改并核对数量", "Quantities verified");
        case Message::Undone:
            return tr("已撤销数量修改", "Quantities restored");
        case Message::Refused:
            return tr("请核对上限或更改目标值", "Check limit or change target");
        case Message::Failed:
            return tr("操作失败，请核对背包和备份", "Failed. Check bag and backup");
        case Message::Partial:
            return tr("部分生效，请核对备份", "Partial change. Check backup");
        case Message::NoBackup:
            return tr("备份失败，已取消", "Backup failed. Cancelled");
        case Message::NoUndo:
            return tr("没有可撤销的操作", "No valid undo");
        case Message::Stale:
            return tr("状态已变或超时，已取消", "Expired or changed. Cancelled");
        case Message::Full:
            return tr("超过上限或已有超限堆叠", "Limit exceeded or overfull");
        case Message::MarkLimit:
            return tr("每次最多选择 32 项", "Select up to 32");
        case Message::Protected:
            return tr("保护物品，仅可查看", "Protected item. Read only");
        case Message::SnapSaved:
            return tr("已保存当前装备快照", "Equipment snapshot saved");
        case Message::SnapDeleted:
            return tr("已删除装备快照", "Equipment snapshot deleted");
        case Message::SnapFull:
            return tr("最多保存 12 组装备快照", "Up to 12 snapshots allowed");
        case Message::SnapApplied:
            return tr("已应用装备快照（可随时撤销）", "Loadout applied (undo ready)");
        case Message::SnapUndone:
            return tr("已撤销上一次换装", "Last loadout swap undone");
        case Message::Sold:
            return tr("批量清仓出售完成，金币已入账", "Bulk sell complete, Gold updated");
        case Message::SellEmpty:
            return tr("当前列表没有可出售项（已保护收藏/禁售/装备中）", "No sellable items (favorites/NoSell/worn protected)");
        default:
            return "";
        }
    }
    void draw(const nxrt::gfx::CanvasBuildCtx &c, Rect area, float alpha) const {
        using namespace ui::sdf;
        Layout l{area};
        const bool en = ui::hub_english();
        auto txt = [&](float x, float y, float w, float size, uint32_t col, std::string value) {
            label(c, area.x + x * area.w, area.y + y * area.h, size, col, std::move(value), area.w * w);
        };
        auto n = [](auto v) { return std::to_string(v); };
        auto btn = [&](int i, std::string name, bool accent = false) {
            pill_button(c, l.action(i), name, accent, alpha, 15);
        };
        const char *filters[] = {tr("已持有", "Owned"),          tr("全部物品", "All items"),
                                 tr("未持有", "Missing"),        tr("装备中", "Equipped"),
                                 tr("有闲置装备", "Spare gear"), tr("我的收藏", "Favorites"),
                                 tr("已勾选", "Selected")};
        const char *sorts[] = {tr("从新到旧", "Newest"),     tr("按占用者", "By Owner"),
                               tr("物品编号", "Item ID"),    tr("名称 A-Z", "Name A-Z"),
                               tr("数量降序", "Quantity"),   tr("稀有度", "Rarity"),
                               tr("基础价格", "Base price"), tr("效果 低→高", "Effect ↑"),
                               tr("效果 高→低", "Effect ↓")};
        std::string searchLabel = bridge.typing    ? "> " + q.text + "_"
                                  : q.text.empty() ? tr("搜索  [H]", "Search  [H]")
                                                   : q.text;
        pill_button(c, l.tool(0), en ? groups[group].en : groups[group].cn, group != 0, alpha, 15);
        pill_button(c, l.tool(1), filters[int(q.filter)], q.filter != Filter::Owned, alpha, 15);
        pill_button(c, l.tool(2), sorts[int(q.sort)], false, alpha, 15);
        pill_button(c, l.tool(3), searchLabel, bridge.typing, alpha, 15);
        pill_button(c, l.tool(4), tr("重置筛选", "Reset"), false, alpha, 15);
        const int p = index / perPage * perPage;
        txt(.012f, .098f, .39f, 15, kDim, tr("物品", "Item"));
        txt(.399f, .098f, .14f, 15, kDim, tr("持有 / 装备", "Qty / Worn"));
        if (rows.empty())
            txt(.025f, .2f, .49f, 18, kDim, tr("无匹配结果，试试全部物品", "No matches. Try All items."));
        const bool allow_edit = edits_allowed();
        const bool in_sell = (stage == Stage::SellSelect || stage == Stage::SellReview);
        for (int i = 0; i < perPage && p + i < int(rows.size()); i++) {
            auto key = rows[p + i];
            const auto &item = db.items.at(key);
            auto &s = lookup(*stock, key);
            auto r = l.row(i);
            const bool is_marked = in_sell ? sell_marked.contains(key) : (allow_edit && marked.contains(key));
            if (index == p + i || is_marked)
                pill(c, r, index == p + i, alpha);
            float y = .168f + i * .073f;
            std::string badge = is_marked ? (in_sell ? "$" : "+") : "";
            if (stars.contains(key))
                badge += "★";
            txt(.012f, y, .045f, 15, is_marked && in_sell ? kMint : kGold, badge);
            const float icon_sz = r.h * 0.62f;
            draw_category_icon(c, area.x + area.w * .058f, r.y + (r.h - icon_sz) * 0.5f, icon_sz, item.category, en,
                               alpha);
            txt(.092f, y, .262f, 16, index == p + i ? kGold : s.count ? kWhite : kDim, item.name.get(en));
            const float gem_sz = r.h * 0.28f;
            draw_rarity_icons(c, area.x + area.w * .358f, r.y + (r.h - gem_sz) * 0.5f, gem_sz, item.rarity, alpha);
            txt(.416f, y, .122f, 16, s.equipped ? kMint : kCyan,
                n(s.count) + (item.gear ? " / " + n(s.equipped) : ""));
        }
        pill_button(c, l.page(0), tr("上一页", "Prev"), false, alpha, 15);
        pill_button(c, l.page(1), tr("下一页", "Next"), false, alpha, 15);
        txt(.158f, .925f, .257f, 15, kDim,
            n(rows.empty() ? 0 : p / perPage + 1) + " / " + n((rows.size() + perPage - 1) / perPage) + "    ·    " +
                n(rows.size()) + tr(" 项", " items"));
        flat_panel(c, l.at(.567f, .094f, .43f, .895f), alpha);
        auto info = [&](float y, std::string s, uint32_t color = kWhite, float size = 16.f) {
            txt(.59f, y, .387f, size, color, std::move(s));
        };
        if (stage == Stage::Browse) {
            if (id()) {
                auto &t = db.items.at(id());
                auto &s = lookup(*stock, id());
                auto &g = category(t.category);
                info(.127f, t.name.get(en), kGold, 21);
                info(.193f, t.effect.cn.empty() ? t.name.get(!en) : t.effect.get(en), kDim, 15);
                const float badge_sz = area.h * .044f;
                draw_category_icon(c, area.x + area.w * .59f, area.y + area.h * .252f, badge_sz, t.category, en, alpha);
                txt(.626f, .257f, .22f, 16, kCyan, std::string(en ? g.en : g.cn));
                draw_rarity_icons(c, area.x + area.w * .845f, area.y + area.h * .266f, area.h * .022f, t.rarity, alpha);
                auto maximum = cap(id());
                info(.324f,
                     tr("持有  ", "Owned  ") + n(s.count) +
                         (maximum ? tr("     实际上限  ", "     Limit  ") + n(maximum) : ""),
                     maximum && s.count > maximum ? kCoral : kWhite);
                info(.393f,
                     tr("基础价格  ", "Base price  ") + n(t.price) + " G    " + tr("稀有度  ", "Rarity  ") +
                         rarity_label(t.rarity),
                     kDim, 15);
                std::string detail;
                if (t.gear) {
                    detail = tr("装备中 ", "Worn ") + n(s.equipped) + tr("   闲置 ", "   Spare ") +
                             n(s.copies - s.equipped);
                    for (auto owner : s.owners)
                        detail += "  " + (db.owners.contains(owner) ? db.owners.at(owner).get(en) : "#" + n(owner));
                } else if (maximum && s.count > maximum)
                    detail = tr("已超限，商店可能拒绝购买", "Over limit. Shops may refuse sales.");
                else if (!allow_edit)
                    detail = tr("只读浏览 · 修改请前往 Alvis 开启", "Read only · Enable edits in Alvis");
                else
                    detail = editable(id()) ? tr("LOGOS · 可调整数量", "LOGOS · Editable stack")
                                            : tr("受保护 · 仅查看", "Protected / read only");
                info(.46f, detail, allow_edit && editable(id()) ? kGold : kMint, 15);
            }
            if (allow_edit) {
                btn(0, stars.contains(id()) ? tr("取消收藏", "Unfavorite") : tr("收藏  N", "Favorite  N"));
                btn(1, marked.contains(id()) ? tr("取消勾选", "Unselect") : tr("勾选  L", "Select  L"));
                btn(2, tr("清空勾选", "Deselect all"));
                btn(3, tr("我的收藏", "Favorites"));
                btn(4, tr("已勾选  ", "Selected  ") + n(marked.size()));
                btn(5, tr("撤销  R", "Undo  R"), !undo.lines.empty());
                btn(6,
                    marked.empty() ? tr("调整数量", "Edit quantity")
                                   : tr("批量修改 ", "Batch edit ") + n(marked.size()),
                    true);
                btn(7, tr("清仓出售", "Bulk sell"));
            } else {
                btn(0, stars.contains(id()) ? tr("取消收藏", "Unfavorite") : tr("收藏  N", "Favorite  N"));
                btn(1, tr("我的收藏", "Favorites"));
                btn(2, tr("装备一览", "Equipped"));
                btn(3, tr("装备快照", "Loadouts"), !presets.empty());
                btn(4, q.filter == Filter::All ? tr("只看已持有", "Owned only") : tr("查看全部", "All items"));
                btn(5, tr("清仓出售", "Bulk sell"), gate == Gate::Ready);
            }
        } else if (stage == Stage::SellSelect) {
            info(.123f, tr("批量清仓出售  ", "Bulk Clearance Sell  ") + n(sell_marked.size()) + " / 64", kGold, 20);
            if (id() && db.items.contains(id())) {
                const auto &t = db.items.at(id());
                const auto &s = lookup(*stock, id());
                const uint32_t unit = sell_unit_price(t);
                const uint32_t sqty = sellable_quantity(t, s, stars);
                info(.193f, t.name.get(en), kWhite, 17);
                info(.252f, t.effect.cn.empty() ? t.name.get(!en) : t.effect.get(en), kDim, 14);
                info(.318f,
                     tr("单件卖价 ", "Sell price ") + (unit ? n(unit) + " G" : tr("不可售", "N/A")) +
                         tr("   ·   可售 ", "   ·   Sellable ") + n(sqty),
                     sqty ? kMint : kCoral, 15);
                std::string prot;
                if (stars.contains(id()))
                    prot = tr("★ 已收藏保护（取消收藏才可出售）", "★ Favorited (protected from sale)");
                else if (t.no_sell || !sellable_category(t.category) || !t.price)
                    prot = tr("禁售保护（NoSell / 非可售品类）", "Protected (NoSell / unsellable)");
                else if (t.gear && sqty == 0)
                    prot = tr("已装备保护（无闲置副本可售）", "Equipped protection (no spare copy)");
                else
                    prot = tr("可安全清仓（不触碰已穿戴副本）", "Safe to sell (equipped copies untouched)");
                info(.380f, prot, sqty ? kCyan : kAmber, 14);
            }
            const uint64_t est = sell_marked_gold();
            info(.462f,
                 tr("已选 ", "Selected ") + n(sell_marked.size()) + tr(" 项   ·   预计 +", " items   ·   Est. +") +
                     n(est) + " G",
                 est ? kGold : kDim, 16);
            btn(0, sell_marked.contains(id()) ? tr("取消勾选  L", "Unselect  L") : tr("勾选出售  L", "Select  L"));
            btn(1, tr("全选当前可售", "Select visible"));
            btn(2, tr("清空勾选", "Clear all"));
            btn(3, stars.contains(id()) ? tr("取消收藏", "Unfavorite") : tr("收藏保护  N", "Protect ★  N"));
            btn(4, q.filter == Filter::Spare ? tr("看全部持有", "Show owned") : tr("仅闲置装备", "Spare gear"));
            btn(5, q.sort == Sort::EffectAsc ? tr("效果 高→低", "Effect ↓") : tr("效果 低→高", "Effect ↑"));
            btn(6, tr("预览出售 ", "Preview ") + n(sell_marked.size()), !sell_marked.empty());
            btn(7, tr("返回  B", "Back  B"));
        } else if (stage == Stage::SellReview) {
            const int pages = (std::max)(1, int((sell_plan.lines.size() + 3) / 4));
            const int pg = std::clamp(sell_review_page, 0, pages - 1);
            info(.123f, tr("确认批量清仓出售", "Confirm Bulk Sell"), kGold, 20);
            info(.190f,
                 n(sell_plan.lines.size()) + tr(" 项   ·   +", " items   ·   +") + n(sell_plan.raw_gold_gain()) +
                     " G" + (pages > 1 ? "   " + n(pg + 1) + "/" + n(pages) : ""),
                 kMint, 15);
            for (int i = 0; i < 4 && i + pg * 4 < int(sell_plan.lines.size()); ++i) {
                const auto &sl = sell_plan.lines[i + pg * 4];
                info(.252f + i * .060f,
                     db.items.at(sl.id).name.get(en) + "  ×" + n(sl.qty) + "   +" + n(sl.subtotal()) + " G",
                     kWhite, 14);
            }
            info(.496f,
                 tr("金币：", "Gold: ") + n(sell_plan.gold_before) + " G  →  " + n(sell_plan.gold_after()) + " G",
                 kGold, 15);
            if (pages > 1) {
                btn(4, tr("上一页", "Prev"));
                btn(5, tr("下一页", "Next"));
            }
            btn(6, tr("备份并确认出售", "Back up & sell"), true);
            btn(7, tr("取消  B", "Cancel  B"));
        } else if (stage == Stage::Snapshots) {
            info(.123f,
                 tr("装备快照  ", "Loadouts  ") +
                     (presets.empty() ? "0 / 12"
                                      : n(preset_idx + 1) + " / " + n(presets.size())),
                 kGold, 20);
            if (presets.empty()) {
                info(.20f, tr("尚无装备快照", "No saved loadouts yet"), kWhite, 16);
                info(.27f, tr("点击「保存当前」记录全队饰品与辅助核心", "Save current accessories & aux cores"), kDim, 14);
                info(.34f,
                     tr("当前已解析槽位：", "Live equipped slots: ") +
                         n(equipped_slots ? equipped_slots->size() : 0u),
                     kCyan, 15);
            } else {
                const auto &pr = presets[preset_idx];
                const auto diff = alvis::loadout::diff_preset(pr, *equipped_slots, *stock);
                const int pages = (std::max)(1, int((diff.changes.size() + 3) / 4));
                const int pg = std::clamp(diff_page, 0, pages - 1);
                info(.186f,
                     pr.name + "   ·   " + n(pr.slots.size()) + tr(" 槽位", " slots") +
                         (pages > 1 ? "   " + n(pg + 1) + "/" + n(pages) : ""),
                     kCyan, 15);
                if (diff.changes.empty()) {
                    info(.252f, tr("与当前配装完全一致（无需变更）", "Matches current gear (no changes)"), kMint, 15);
                } else {
                    info(.248f,
                         tr("装+", "Eq+") + n(diff.equip_count) + tr("  卸-", "  Un-") + n(diff.unequip_count) +
                             tr("  换", "  Rep:") + n(diff.replace_count) + tr("  缺", "  Miss:") +
                             n(diff.missing_count) +
                             (diff.conflict_count ? tr("  转", "  Move:") + n(diff.conflict_count) : ""),
                         diff.missing_count ? kCoral : kAmber, 14);
                    auto owner_name = [&](uint32_t oid) {
                        return db.owners.contains(oid) ? db.owners.at(oid).get(en) : "#" + n(oid);
                    };
                    auto item_name = [&](uint32_t iid) {
                        return db.items.contains(iid) ? db.items.at(iid).name.get(en) : "#" + n(iid);
                    };
                    for (int i = 0; i < 4 && i + pg * 4 < int(diff.changes.size()); ++i) {
                        const auto &ch = diff.changes[i + pg * 4];
                        std::string line = owner_name(ch.owner_id) +
                                           (ch.kind == alvis::loadout::SlotKind::Accessory ? tr(" 槽", " S")
                                                                                           : tr(" 核", " C")) +
                                           n(ch.slot_index + 1) + ": ";
                        uint32_t col = kWhite;
                        if (ch.diff == alvis::loadout::DiffKind::Missing) {
                            line += tr("[缺] ", "[Miss] ") + item_name(ch.target_item_id);
                            col = kCoral;
                        } else if (ch.diff == alvis::loadout::DiffKind::Unequip) {
                            line += tr("卸下 ", "Unequip ") + item_name(ch.current_item_id);
                            col = kDim;
                        } else if (ch.diff == alvis::loadout::DiffKind::Equip) {
                            line += "+ " + item_name(ch.target_item_id);
                            col = ch.conflict_owner_id ? kAmber : kMint;
                        } else {
                            line += item_name(ch.current_item_id) + " → " + item_name(ch.target_item_id);
                            col = ch.conflict_owner_id ? kAmber : kWhite;
                        }
                        if (ch.conflict_owner_id)
                            line += " (" + owner_name(ch.conflict_owner_id) + ")";
                        info(.308f + i * .058f, std::move(line), col, 14);
                    }
                }
            }
            btn(0, tr("应用快照", "Apply set"), !presets.empty());
            btn(1, tr("撤销换装  R", "Undo swap  R"), undo_loadout.has_value());
            btn(2, tr("保存当前", "Save current"));
            btn(3, tr("覆盖所选", "Overwrite"));
            btn(4, tr("删除快照", "Delete"));
            btn(5, tr("切换快照", "Next set"));
            btn(6, tr("差异翻页", "Next diff"));
            btn(7, tr("返回", "Back"));
        } else if (stage == Stage::ApplyReview) {
            info(.123f,
                 loadout_reverting ? tr("确认撤销换装", "Undo loadout swap")
                                   : tr("确认一键换装", "Confirm loadout apply"),
                 kGold, 20);
            info(.19f, tr("20 秒内确认 · 换装前自动 Alvis 备份", "Confirm in 20s · Auto Alvis backup"), kCyan, 15);
            info(.27f,
                 tr("卸下 / 释放槽位：", "Unequip / release: ") + n(apply_plan.unequip_steps.size()) +
                     tr(" 项", " slots"),
                 kWhite, 16);
            info(.34f,
                 tr("装备目标槽位：", "Equip target: ") + n(apply_plan.equip_steps.size()) + tr(" 项", " slots"),
                 kMint, 16);
            if (apply_plan.missing_count)
                info(.41f,
                     tr("跳过缺失装备：", "Skipped missing: ") + n(apply_plan.missing_count) +
                         tr(" 项（绝不凭空生成）", " (never forged)"),
                     kCoral, 15);
            else
                info(.41f, tr("所有目标装备均已持有，走原生穿脱路径", "All items owned · Native equip path"), kDim, 15);
            btn(6, tr("备份并换装", "Back up & apply"), true);
            btn(7, tr("取消", "Cancel"));
        } else if (stage == Stage::Edit) {
            info(.13f,
                 plan.lines.size() == 1 ? db.items.at(plan.lines[0].id).name.get(en)
                                        : tr("批量设置  ", "Batch  ") + n(plan.lines.size()),
                 kGold, 20);
            info(.21f,
                 over ? tr("LOGOS · 已有堆叠最高 999", "LOGOS / existing stacks to 999")
                      : tr("正常模式 · 原生持有上限", "Normal / native limits"),
                 over ? kCoral : kMint);
            info(.29f, fill ? tr("补至各自上限", "Fill to limits") : tr("目标数量   ", "Target   ") + n(target),
                 kWhite, 23);
            if (plan.lines.size() == 1) {
                const auto l1 = plan.lines.front();
                info(.39f,
                     tr("当前  ", "Current  ") + n(l1.before) + tr("    原生上限  ", "    Native limit  ") +
                         n(cap(l1.id)),
                     kCyan, 15);
            } else
                info(.39f, tr("补满会跳过已超限的物品", "Fill skips overfull stacks"), kCyan, 14);
            info(.46f, tr("0 会移除物品，新增受原生上限约束", "Zero removes. New stacks use native limits."), kDim,
                 15);
            btn(0, "- " + n(amount(step)));
            btn(1, "+ " + n(amount(step)));
            btn(2, tr("步长  ", "Step  ") + n(amount(step)));
            btn(3, tr("补满", "Fill"), fill);
            btn(4, tr("清零", "Zero"));
            btn(5, over ? tr("切回正常", "Normal") : tr("超限 Logos", "Logos"), over);
            btn(6, tr("预览", "Preview"), true);
            btn(7, tr("取消", "Cancel"));
        } else {
            info(.123f,
                 stage == Stage::Pending ? tr("正在处理", "Applying")
                 : reverting             ? tr("确认撤销", "Undo changes")
                                         : tr("确认修改", "Review changes"),
                 kGold, 20);
            info(
                .19f,
                n(plan.lines.size()) + tr(" 项 · 20 秒内确认", " changes / 20s to confirm") +
                    (plan.lines.size() > 4 ? "   " + n(reviewPage + 1) + "/" + n((plan.lines.size() + 3) / 4) : ""),
                kCyan);
            for (int i = 0; i < 4 && i + reviewPage * 4 < int(plan.lines.size()); i++) {
                auto l1 = plan.lines[i + reviewPage * 4];
                info(.26f + i * .064f, n(l1.before) + " → " + n(l1.after) + "   " + db.items.at(l1.id).name.get(en),
                     kWhite, 15);
            }
            if (plan.lines.size() > 4) {
                btn(4, tr("上一页", "Prev"));
                btn(5, tr("下一页", "Next"));
            }
            btn(6, tr("备份并确认", "Back up & apply"), true);
            btn(7, tr("取消", "Cancel"));
        }
        if (bridge.typing)
            info(.915f, tr("拼音首字母 / 英文 / ID / Ctrl+V", "Initials / English / ID / Ctrl+V"), kCyan, 14);
        else if (*status())
            info(.915f, status(), kAmber, 14);
        else if (stage == Stage::Edit)
            info(.915f,
                 tr("↑↓ 数量  ←→ 步长  N 补满  Del 清零  R 超限", "↑↓ Qty   ←→ Step   N Fill   Del Zero   R Logos"),
                 kDim, 14);
        else if (stage == Stage::Review && plan.lines.size() > 1)
            info(.915f, tr("批量可能部分生效，备份仅含已存进度", "Partial edits possible. Backup is disk only."),
                 kAmber, 14);
        else if (stage == Stage::Snapshots)
            info(.915f, tr("↑↓ 切换快照   ←→ 翻页差异   Enter 应用   R 撤销换装", "↑↓ Preset   ←→ Diff   Enter Apply   R Undo"),
                 kDim, 14);
        else if (stage == Stage::ApplyReview)
            info(.915f, tr("仅调度背包已有装备，走原生穿脱并刷新面板属性", "Uses owned gear only via native equip"),
                 kDim, 14);
        else if (stage == Stage::SellSelect)
            info(.915f, tr("点击行/L 勾选  N 收藏保护  仅售闲置副本且跳过 NoSell", "Click/L mark · N protect ★ · Skips worn & NoSell"),
                 kDim, 14);
        else if (stage == Stage::SellReview)
            info(.915f, tr("执行前自动创建 Alvis 滚动备份，原生移除并按原价 50% 结算", "Auto Alvis backup before selling at 50% base price"),
                 kAmber, 14);
        else if (stage == Stage::Browse)
            info(.915f, tr("可搜名称、效果、装备者和物品 ID", "Search by name, effect, wearer or ID"), kDim, 14);
        else
            info(.915f, tr("备份仅包含已存盘进度", "Backup covers saved progress only"), kDim, 14);
    }

    // ---- Fitting Room Full-Height Gear & Loadouts Drawer ----
    void ensure_drawer_loaded() {
        if (file.empty() && preferences)
            file = preferences();
        if (!job.valid() && db.items.empty()) {
            failed = false;
            job = std::async(std::launch::async, load);
        }
        load_presets();
        drawer_pick_slot = -1;
        drawer_pick_scroll = 0;
        drawer_diff_scroll = 0;
        drawer_confirm_apply = false;
        drawer_confirm_undo = false;
        msg = {};
        std::lock_guard lock(bridge.mu);
        bridge.next = {};
        bridge.gear_open = true;
    }
    std::vector<uint32_t> drawer_pick_items(bool is_driver) const {
        Query pq{};
        pq.category = is_driver ? 2u : 3u;
        pq.filter = drawer_spare_only ? Filter::Spare : Filter::Owned;
        pq.sort = drawer_pick_sort;
        pq.english = ui::hub_english();
        return search(db.items, *stock, pq, stars, {}, db.owner_names);
    }
    std::vector<alvis::loadout::EquippedSlot> slots_for_owner(uint32_t owner_id, bool is_driver) const {
        std::vector<alvis::loadout::EquippedSlot> out;
        if (!equipped_slots || !owner_id)
            return out;
        const auto want = is_driver ? alvis::loadout::SlotKind::Accessory : alvis::loadout::SlotKind::AuxCore;
        for (const auto &es : *equipped_slots)
            if (es.owner_id == owner_id && es.kind == want)
                out.push_back(es);
        std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.slot_index < b.slot_index; });
        return out;
    }
    bool submit_single_slot_swap(uint32_t owner_id, bool is_driver, uint8_t slot_idx, uint32_t target_item_id) {
        if (gate != Gate::Ready || !equipped_slots || !stock || !backup) {
            msg = Message::Refused;
            return false;
        }
        alvis::loadout::Preset one{"Single", alvis::Title::XC2, *equipped_slots};
        const bool is_charm = is_driver && slot_idx == 3u;
        const auto want = is_charm ? alvis::loadout::SlotKind::Charm
                        : is_driver ? alvis::loadout::SlotKind::Accessory
                                    : alvis::loadout::SlotKind::AuxCore;
        const uint8_t eff_slot = is_charm ? 0u : slot_idx;
        bool found = false;
        for (auto &es : one.slots) {
            if (es.owner_id == owner_id && es.kind == want && es.slot_index == eff_slot) {
                es.item_id = target_item_id;
                es.serial = 0u;
                found = true;
                break;
            }
        }
        if (!found)
            one.slots.push_back({owner_id, want, eff_slot, target_item_id, 0u});
        auto p = alvis::loadout::build_apply_plan(alvis::Title::XC2, epoch, one, *equipped_slots, *stock);
        if (!p.valid(alvis::Title::XC2, epoch)) {
            msg = Message::Refused;
            return false;
        }
        if (!backup()) {
            msg = Message::NoBackup;
            return false;
        }
        std::lock_guard lock(bridge.mu);
        if (bridge.gate != Gate::Ready || !p.valid(alvis::Title::XC2, bridge.epoch)) {
            msg = Message::Stale;
            return false;
        }
        pending_undo_loadout = alvis::loadout::Preset{"Undo", alvis::Title::XC2, *equipped_slots};
        bridge.loadout_request = std::move(p);
        bridge.loadout_undo = false;
        bridge.expires = Clock::now() + std::chrono::seconds(2);
        return true;
    }
    bool submit_drawer_preset(bool restore) {
        if (gate != Gate::Ready || !equipped_slots || !stock || !backup) {
            msg = Message::Refused;
            return false;
        }
        const alvis::loadout::Preset *tgt = nullptr;
        if (restore) {
            if (!undo_loadout) {
                msg = Message::NoUndo;
                return false;
            }
            tgt = &*undo_loadout;
        } else {
            if (presets.empty() || preset_idx < 0 || preset_idx >= int(presets.size())) {
                msg = Message::Refused;
                return false;
            }
            tgt = &presets[preset_idx];
        }
        auto p = alvis::loadout::build_apply_plan(alvis::Title::XC2, epoch, *tgt, *equipped_slots, *stock);
        if (!p.valid(alvis::Title::XC2, epoch)) {
            msg = Message::Refused;
            return false;
        }
        if (!backup()) {
            msg = Message::NoBackup;
            return false;
        }
        std::lock_guard lock(bridge.mu);
        if (bridge.gate != Gate::Ready || !p.valid(alvis::Title::XC2, bridge.epoch)) {
            msg = Message::Stale;
            return false;
        }
        if (!restore)
            pending_undo_loadout = alvis::loadout::Preset{"Undo", alvis::Title::XC2, *equipped_slots};
        else
            pending_undo_loadout.reset();
        bridge.loadout_request = std::move(p);
        bridge.loadout_undo = restore;
        bridge.expires = Clock::now() + std::chrono::seconds(2);
        return true;
    }
    struct RosterLine {
        std::string text;
        bool in_party = false;
    };
    std::vector<RosterLine> preset_roster_lines(const alvis::loadout::Preset &pr, bool en) const {
        auto owner_label = [&](uint32_t oid) {
            return db.owners.contains(oid) ? db.owners.at(oid).get(en) : "#" + std::to_string(oid);
        };
        auto item_name = [&](uint32_t iid) {
            return db.items.contains(iid) ? db.items.at(iid).name.get(en) : "#" + std::to_string(iid);
        };
        // Active party Drivers -> Active party Blades -> Reserve Drivers -> Reserve Blades.
        std::map<std::tuple<int, int, uint32_t>, std::vector<std::string>> grouped;
        for (const auto &es : pr.slots) {
            if (!es.item_id)
                continue;
            const bool in_p = party_owners && party_owners->contains(es.owner_id);
            const int party_rank = in_p ? 0 : 1;
            const int kind_rank = es.kind == alvis::loadout::SlotKind::Accessory ? 0 : 1;
            grouped[{party_rank, kind_rank, es.owner_id}].push_back(item_name(es.item_id));
        }
        std::vector<RosterLine> lines;
        for (const auto &[key, names] : grouped) {
            const bool in_p = std::get<0>(key) == 0;
            std::string line = (in_p ? "★ " : std::string(tr("替补 · ", "Bench · "))) +
                               owner_label(std::get<2>(key)) + ": ";
            for (size_t i = 0; i < names.size(); ++i)
                line += (i ? " / " : "") + names[i];
            lines.push_back({std::move(line), in_p});
        }
        return lines;
    }
    bool input_drawer(const ui::HubInputEvent &e, Rect box, float s, uint32_t owner_id, bool is_driver) {
        if (owner_id != drawer_last_owner || is_driver != drawer_last_is_driver) {
            drawer_last_owner = owner_id;
            drawer_last_is_driver = is_driver;
            drawer_pick_slot = -1;
            drawer_pick_scroll = 0;
        }
        if ((drawer_confirm_apply || drawer_confirm_undo) && Clock::now() > drawer_confirm_deadline)
            drawer_confirm_apply = drawer_confirm_undo = false;
        auto hit = [&](Rect b) {
            return e.mouse_click && e.mouse_in_safe && e.mouse_x >= b.x && e.mouse_x < b.x + b.w &&
                   e.mouse_y >= b.y && e.mouse_y < b.y + b.h;
        };
        const float pad = 10.f * s;
        const float iw = box.w - 2.f * pad;
        const Rect close_btn{box.x + box.w - 28.f * s, box.y + 4.f * s, 24.f * s, 22.f * s};
        const float tab_w = (iw - 34.f * s) * 0.5f;
        const Rect tab0{box.x + pad, box.y + 6.f * s, tab_w, 24.f * s};
        const Rect tab1{tab0.x + tab_w + 4.f * s, box.y + 6.f * s, tab_w, 24.f * s};
        if (e.cancel) {
            if (drawer_pick_slot >= 0) {
                drawer_pick_slot = -1;
                return true;
            }
            if (drawer_confirm_apply || drawer_confirm_undo) {
                drawer_confirm_apply = drawer_confirm_undo = false;
                return true;
            }
            return false;
        }
        if (hit(close_btn))
            return false;
        if (hit(tab0)) {
            drawer_tab = 0;
            drawer_pick_slot = -1;
            drawer_confirm_apply = drawer_confirm_undo = false;
            return true;
        }
        if (hit(tab1)) {
            drawer_tab = 1;
            drawer_pick_slot = -1;
            drawer_confirm_apply = drawer_confirm_undo = false;
            return true;
        }
        if (drawer_tab == 0) {
            const auto oslots = slots_for_owner(owner_id, is_driver);
            if (drawer_pick_slot >= 0) {
                const float top = box.y + 38.f * s;
                const Rect back_btn{box.x + pad, top, 78.f * s, 24.f * s};
                const Rect spare_btn{back_btn.x + back_btn.w + 4.f * s, top, 82.f * s, 24.f * s};
                const Rect sort_btn{spare_btn.x + spare_btn.w + 4.f * s, top,
                                    (std::max)(60.f * s, box.x + box.w - pad - (spare_btn.x + spare_btn.w + 4.f * s)),
                                    24.f * s};
                if (hit(back_btn)) {
                    drawer_pick_slot = -1;
                    return true;
                }
                if (hit(spare_btn)) {
                    drawer_spare_only = !drawer_spare_only;
                    drawer_pick_scroll = 0;
                    return true;
                }
                if (hit(sort_btn)) {
                    drawer_pick_sort = drawer_pick_sort == Sort::EffectDesc ? Sort::EffectAsc
                                       : drawer_pick_sort == Sort::EffectAsc ? Sort::Name
                                       : drawer_pick_sort == Sort::Name      ? Sort::Rarity
                                                                             : Sort::EffectDesc;
                    drawer_pick_scroll = 0;
                    return true;
                }
                const auto items = drawer_pick_items(is_driver);
                const float list_top = top + 30.f * s;
                const float list_h = (std::max)(100.f * s, box.y + box.h - list_top - 28.f * s);
                const float row_h = 34.f * s;
                const int vis = (std::max)(1, int(list_h / row_h));
                const int max_scr = (std::max)(0, int(items.size()) - vis);
                if (e.mouse_wheel_y < 0 || e.down)
                    drawer_pick_scroll = (std::min)(max_scr, drawer_pick_scroll + (e.down ? 1 : 3));
                else if (e.mouse_wheel_y > 0 || e.up)
                    drawer_pick_scroll = (std::max)(0, drawer_pick_scroll - (e.up ? 1 : 3));
                drawer_pick_scroll = std::clamp(drawer_pick_scroll, 0, max_scr);
                for (int i = 0; i < vis && drawer_pick_scroll + i < int(items.size()); ++i) {
                    const Rect r{box.x + pad, list_top + i * row_h, iw - 8.f * s, row_h - 3.f * s};
                    if (hit(r)) {
                        submit_single_slot_swap(owner_id, is_driver, uint8_t(drawer_pick_slot),
                                                items[drawer_pick_scroll + i]);
                        drawer_pick_slot = -1;
                        return true;
                    }
                }
                return true;
            }
            const float cards_top = box.y + 62.f * s;
            const float card_h = 74.f * s;
            for (size_t i = 0; i < oslots.size(); ++i) {
                const Rect card{box.x + pad, cards_top + float(i) * (card_h + 8.f * s), iw, card_h};
                const Rect unq{card.x + card.w - 64.f * s, card.y + 8.f * s, 56.f * s, 24.f * s};
                if (oslots[i].item_id && hit(unq)) {
                    submit_single_slot_swap(owner_id, is_driver, oslots[i].slot_index, 0u);
                    return true;
                }
                if (hit(card)) {
                    drawer_pick_slot = oslots[i].slot_index;
                    drawer_pick_scroll = 0;
                    return true;
                }
            }
            return true;
        }
        // Sub-tab 1: Team Loadouts full-height scrollable diff
        const float top = box.y + 38.f * s;
        const Rect prev_btn{box.x + pad, top, 54.f * s, 24.f * s};
        const Rect next_btn{box.x + box.w - pad - 54.f * s, top, 54.f * s, 24.f * s};
        if ((hit(prev_btn) || e.left) && !presets.empty()) {
            preset_idx = preset_idx ? preset_idx - 1 : int(presets.size()) - 1;
            drawer_diff_scroll = 0;
            drawer_confirm_apply = drawer_confirm_undo = false;
            return true;
        }
        if ((hit(next_btn) || e.right) && !presets.empty()) {
            preset_idx = (preset_idx + 1) % int(presets.size());
            drawer_diff_scroll = 0;
            drawer_confirm_apply = drawer_confirm_undo = false;
            return true;
        }
        const float foot_h = 84.f * s;
        const float list_top = top + 52.f * s;
        const float list_h = (std::max)(80.f * s, box.y + box.h - list_top - foot_h);
        const float row_h = 22.f * s;
        const int vis = (std::max)(1, int(list_h / row_h));
        if (!presets.empty() || drawer_confirm_undo) {
            int total_rows = 0;
            if (drawer_confirm_undo && undo_loadout) {
                total_rows = int(alvis::loadout::diff_preset(*undo_loadout, *equipped_slots, *stock).changes.size());
            } else if (drawer_confirm_apply && !presets.empty()) {
                total_rows = int(alvis::loadout::diff_preset(presets[preset_idx], *equipped_slots, *stock).changes.size());
            } else if (!presets.empty()) {
                total_rows = int(preset_roster_lines(presets[preset_idx], ui::hub_english()).size());
            }
            const int max_scr = (std::max)(0, total_rows - vis);
            if (e.mouse_wheel_y < 0 || e.down)
                drawer_diff_scroll = (std::min)(max_scr, drawer_diff_scroll + (e.down ? 1 : 3));
            else if (e.mouse_wheel_y > 0 || e.up)
                drawer_diff_scroll = (std::max)(0, drawer_diff_scroll - (e.up ? 1 : 3));
            drawer_diff_scroll = std::clamp(drawer_diff_scroll, 0, max_scr);
        }
        const float b1y = list_top + list_h + 6.f * s;
        const float bh = 26.f * s;
        const float half = (iw - 6.f * s) * 0.5f;
        const float third = (iw - 10.f * s) / 3.f;
        const Rect apply_btn{box.x + pad, b1y, half, bh};
        const Rect undo_btn{box.x + pad + half + 6.f * s, b1y, half, bh};
        const float b2y = b1y + bh + 5.f * s;
        const Rect save_btn{box.x + pad, b2y, third, bh};
        const Rect over_btn{save_btn.x + third + 5.f * s, b2y, third, bh};
        const Rect del_btn{over_btn.x + third + 5.f * s, b2y, third, bh};
        if (hit(apply_btn) || e.confirm) {
            if (drawer_confirm_apply) {
                drawer_confirm_apply = false;
                drawer_diff_scroll = 0;
                submit_drawer_preset(false);
            } else if (!presets.empty()) {
                drawer_confirm_apply = true;
                drawer_confirm_undo = false;
                drawer_diff_scroll = 0;
                drawer_confirm_deadline = Clock::now() + std::chrono::seconds(20);
            }
            return true;
        }
        if (hit(undo_btn) || e.reset_view) {
            if (drawer_confirm_undo) {
                drawer_confirm_undo = false;
                drawer_diff_scroll = 0;
                submit_drawer_preset(true);
            } else if (undo_loadout.has_value()) {
                drawer_confirm_undo = true;
                drawer_confirm_apply = false;
                drawer_diff_scroll = 0;
                drawer_confirm_deadline = Clock::now() + std::chrono::seconds(20);
            }
            return true;
        }
        if (hit(save_btn)) {
            drawer_confirm_apply = drawer_confirm_undo = false;
            capture_preset(false);
            drawer_diff_scroll = 0;
            return true;
        }
        if (hit(over_btn)) {
            drawer_confirm_apply = drawer_confirm_undo = false;
            capture_preset(true);
            drawer_diff_scroll = 0;
            return true;
        }
        if (hit(del_btn)) {
            drawer_confirm_apply = drawer_confirm_undo = false;
            delete_preset();
            drawer_diff_scroll = 0;
            return true;
        }
        return true;
    }
    void draw_drawer(const nxrt::gfx::CanvasBuildCtx &c, Rect box, float s, float alpha, uint32_t owner_id,
                     bool is_driver, const std::string &owner_name) const {
        using namespace ui::sdf;
        const bool en = ui::hub_english();
        auto n = [](auto v) { return std::to_string(v); };
        flat_panel(c, box, alpha);
        const float pad = 10.f * s;
        const float iw = box.w - 2.f * pad;
        const Rect close_btn{box.x + box.w - 28.f * s, box.y + 4.f * s, 24.f * s, 22.f * s};
        const float tab_w = (iw - 34.f * s) * 0.5f;
        const Rect tab0{box.x + pad, box.y + 6.f * s, tab_w, 24.f * s};
        const Rect tab1{tab0.x + tab_w + 4.f * s, box.y + 6.f * s, tab_w, 24.f * s};
        mini_pill(c, tab0, tr("当前角色装备", "Character Gear"), drawer_tab == 0, alpha);
        mini_pill(c, tab1, tr("全队配装快照", "Team Loadouts"), drawer_tab == 1, alpha);
        mini_pill(c, close_btn, "×", false, alpha);

        auto item_name = [&](uint32_t iid) {
            return db.items.contains(iid) ? db.items.at(iid).name.get(en) : "#" + n(iid);
        };
        auto owner_label = [&](uint32_t oid) {
            return db.owners.contains(oid) ? db.owners.at(oid).get(en) : "#" + n(oid);
        };

        if (drawer_tab == 0) {
            const auto oslots = slots_for_owner(owner_id, is_driver);
            if (drawer_pick_slot >= 0) {
                const float top = box.y + 38.f * s;
                const Rect back_btn{box.x + pad, top, 78.f * s, 24.f * s};
                const Rect spare_btn{back_btn.x + back_btn.w + 4.f * s, top, 82.f * s, 24.f * s};
                const Rect sort_btn{spare_btn.x + spare_btn.w + 4.f * s, top,
                                    (std::max)(60.f * s, box.x + box.w - pad - (spare_btn.x + spare_btn.w + 4.f * s)),
                                    24.f * s};
                mini_pill(c, back_btn, tr("← 返回", "← Back"), false, alpha);
                mini_pill(c, spare_btn, drawer_spare_only ? tr("仅闲置", "Spare") : tr("全部持有", "Owned"),
                          drawer_spare_only, alpha);
                const char *slbl = drawer_pick_sort == Sort::EffectDesc ? tr("效果 高→低", "Effect ↓")
                                   : drawer_pick_sort == Sort::EffectAsc ? tr("效果 低→高", "Effect ↑")
                                   : drawer_pick_sort == Sort::Name      ? tr("名称 A-Z", "Name A-Z")
                                                                         : tr("稀有度", "Rarity");
                mini_pill(c, sort_btn, slbl, false, alpha);

                const auto items = drawer_pick_items(is_driver);
                const float list_top = top + 30.f * s;
                const float list_h = (std::max)(100.f * s, box.y + box.h - list_top - 28.f * s);
                const float row_h = 34.f * s;
                const int vis = (std::max)(1, int(list_h / row_h));
                const int scr = std::clamp(drawer_pick_scroll, 0, (std::max)(0, int(items.size()) - vis));
                if (items.empty()) {
                    label(c, box.x + pad, list_top + 10.f * s, 14.f, kDim,
                          tr("没有可装备的物品", "No matching gear"), iw);
                }
                for (int i = 0; i < vis && scr + i < int(items.size()); ++i) {
                    const uint32_t iid = items[scr + i];
                    const auto &it = db.items.at(iid);
                    const auto &st = lookup(*stock, iid);
                    const Rect r{box.x + pad, list_top + i * row_h, iw - 8.f * s, row_h - 3.f * s};
                    pill(c, r, false, alpha);
                    draw_rarity_icons(c, r.x + 6.f * s, r.y + 7.f * s, 6.f * s, it.rarity, alpha);
                    label(c, r.x + 34.f * s, r.y + 3.f * s, 13.f, kWhite, it.name.get(en), r.w - 84.f * s);
                    if (!it.effect.cn.empty())
                        label(c, r.x + 34.f * s, r.y + 17.f * s, 11.f, kDim, it.effect.get(en), r.w - 84.f * s);
                    const bool has_spare = st.copies > st.equipped;
                    label(c, r.x + r.w - 46.f * s, r.y + 8.f * s, 11.5f, has_spare ? kMint : kAmber,
                          has_spare ? tr("闲置", "Free") : tr("已穿", "Worn"), 42.f * s);
                }
                ScrollbarStyle sb{};
                sb.mode = nxrt::gfx::SdfMode::ChamferBox;
                sb.min_thumb_h = 20.f * s;
                sb.track_rgba = 0x26445866u;
                sb.thumb_rgba0 = 0x70DEEDBBu;
                sb.thumb_rgba1 = 0x70DEEDBBu;
                scrollbar(c, {box.x + box.w - pad - 4.f * s, list_top, 3.f * s, list_h}, vis, int(items.size()), scr,
                          alpha, sb);
                label(c, box.x + pad, box.y + box.h - 22.f * s, 12.f, kCyan,
                      owner_name + (is_driver ? tr(" · 选择饰品槽 ", " · Acc Slot ") : tr(" · 选择核心槽 ", " · Aux Slot ")) +
                          n(drawer_pick_slot + 1),
                      iw);
                return;
            }
            label(c, box.x + pad, box.y + 38.f * s, 15.f, kGold,
                  owner_name + (is_driver ? tr(" · 饰品装备", " · Accessories") : tr(" · 辅助核心", " · Aux Cores")),
                  iw);
            const float cards_top = box.y + 62.f * s;
            const float card_h = 74.f * s;
            if (oslots.empty()) {
                label(c, box.x + pad, cards_top + 6.f * s, 13.5f, kDim,
                      gate != Gate::Ready ? status() : tr("当前角色无可用本篇装备槽位", "No base-game gear slots"),
                      iw);
            }
            for (size_t i = 0; i < oslots.size(); ++i) {
                const auto &es = oslots[i];
                const Rect card{box.x + pad, cards_top + float(i) * (card_h + 8.f * s), iw, card_h};
                pill(c, card, false, alpha);
                const std::string slot_lbl = (is_driver ? tr("饰品槽 ", "Slot ") : tr("核心槽 ", "Core ")) + n(es.slot_index + 1);
                label(c, card.x + 10.f * s, card.y + 8.f * s, 12.5f, kCyan, slot_lbl, 86.f * s);
                if (es.item_id && db.items.contains(es.item_id)) {
                    const auto &it = db.items.at(es.item_id);
                    draw_rarity_icons(c, card.x + 76.f * s, card.y + 11.f * s, 7.f * s, it.rarity, alpha);
                    label(c, card.x + 10.f * s, card.y + 27.f * s, 15.f, kWhite, it.name.get(en), card.w - 20.f * s);
                    label(c, card.x + 10.f * s, card.y + 49.f * s, 12.f, kDim, it.effect.get(en), card.w - 20.f * s);
                    const Rect unq{card.x + card.w - 64.f * s, card.y + 8.f * s, 56.f * s, 24.f * s};
                    mini_pill(c, unq, tr("卸下", "Clear"), false, alpha);
                } else {
                    label(c, card.x + 10.f * s, card.y + 32.f * s, 14.f, kDim, tr("（空槽位 · 点击选装）", "(Empty · Click to equip)"),
                          card.w - 20.f * s);
                }
            }
            const char *st_msg = *status() ? status() : tr("点击任意槽位单槽换装，原生穿脱实时刷新属性", "Click any slot to swap via native equip");
            label(c, box.x + pad, box.y + box.h - 22.f * s, 12.f, *status() ? kAmber : kDim, st_msg, iw);
            return;
        }

        // Sub-tab 1: Team Loadouts full-height scrollable list
        const float top = box.y + 38.f * s;
        const Rect prev_btn{box.x + pad, top, 54.f * s, 24.f * s};
        const Rect next_btn{box.x + box.w - pad - 54.f * s, top, 54.f * s, 24.f * s};
        mini_pill(c, prev_btn, "<", false, alpha, !presets.empty());
        mini_pill(c, next_btn, ">", false, alpha, !presets.empty());
        const std::string hdr = presets.empty()
                                    ? tr("无快照 (0/12)", "No loadouts (0/12)")
                                    : presets[preset_idx].name + "  (" + n(preset_idx + 1) + "/" + n(presets.size()) + ")";
        label(c, prev_btn.x + prev_btn.w + 8.f * s, top + 4.f * s, 14.f, kGold, hdr,
              next_btn.x - (prev_btn.x + prev_btn.w + 14.f * s));

        const float foot_h = 84.f * s;
        const float list_top = top + 52.f * s;
        const float list_h = (std::max)(80.f * s, box.y + box.h - list_top - foot_h);
        const float row_h = 22.f * s;
        const int vis = (std::max)(1, int(list_h / row_h));
        if (!presets.empty() || drawer_confirm_undo) {
            const bool show_diff = (drawer_confirm_apply && !presets.empty()) || (drawer_confirm_undo && undo_loadout);
            const auto &pr = (drawer_confirm_undo && undo_loadout) ? *undo_loadout : presets[preset_idx];
            const auto diff = alvis::loadout::diff_preset(pr, *equipped_slots, *stock);
            if (show_diff) {
                if (diff.changes.empty()) {
                    label(c, box.x + pad, top + 30.f * s, 13.f, kMint,
                          tr("与当前配装一致，无需变动", "Already matches live gear"), iw);
                } else {
                    label(c, box.x + pad, top + 30.f * s, 13.f, diff.missing_count ? kCoral : kAmber,
                          (drawer_confirm_undo ? tr("撤销变动 · 共 ", "Undo diff · ") : tr("换装变动 · 共 ", "Apply diff · ")) +
                              n(diff.changes.size()) + tr(" 项 · 装+", " · Eq+") + n(diff.equip_count) +
                              tr(" 卸-", " Un-") + n(diff.unequip_count) + tr(" 换", " Rep:") + n(diff.replace_count) +
                              tr(" 缺", " Miss:") + n(diff.missing_count),
                          iw);
                    const int scr = std::clamp(drawer_diff_scroll, 0, (std::max)(0, int(diff.changes.size()) - vis));
                    for (int i = 0; i < vis && scr + i < int(diff.changes.size()); ++i) {
                        const auto &ch = diff.changes[scr + i];
                        std::string line = owner_label(ch.owner_id) +
                                           (ch.kind == alvis::loadout::SlotKind::Accessory ? tr(" 槽", " S") : tr(" 核", " C")) +
                                           n(ch.slot_index + 1) + ": ";
                        uint32_t col = kWhite;
                        if (ch.diff == alvis::loadout::DiffKind::Missing) {
                            line += tr("[缺] ", "[Miss] ") + item_name(ch.target_item_id);
                            col = kCoral;
                        } else if (ch.diff == alvis::loadout::DiffKind::Unequip) {
                            line += tr("卸下 ", "Unequip ") + item_name(ch.current_item_id);
                            col = kDim;
                        } else if (ch.diff == alvis::loadout::DiffKind::Equip) {
                            line += "+ " + item_name(ch.target_item_id);
                            col = ch.conflict_owner_id ? kAmber : kMint;
                        } else {
                            line += item_name(ch.current_item_id) + " → " + item_name(ch.target_item_id);
                            col = ch.conflict_owner_id ? kAmber : kWhite;
                        }
                        if (ch.conflict_owner_id)
                            line += " (" + owner_label(ch.conflict_owner_id) + ")";
                        label(c, box.x + pad, list_top + i * row_h, 12.5f, col, std::move(line), iw - 8.f * s);
                    }
                    ScrollbarStyle sb{};
                    sb.mode = nxrt::gfx::SdfMode::ChamferBox;
                    sb.min_thumb_h = 20.f * s;
                    sb.track_rgba = 0x26445866u;
                    sb.thumb_rgba0 = 0x70DEEDBBu;
                    sb.thumb_rgba1 = 0x70DEEDBBu;
                    scrollbar(c, {box.x + box.w - pad - 4.f * s, list_top, 3.f * s, list_h}, vis,
                              int(diff.changes.size()), scr, alpha, sb);
                }
            } else {
                const auto lines = preset_roster_lines(pr, en);
                label(c, box.x + pad, top + 30.f * s, 13.f, diff.changes.empty() ? kMint : kCyan,
                      diff.changes.empty()
                          ? tr("方案配装清单 · 与当前完全一致", "Saved gear · matches current")
                          : tr("方案配装清单 · 与当前有 ", "Saved gear · ") + n(diff.changes.size()) +
                                tr(" 处差异（点应用查看变动）", " diffs (click Apply to preview)"),
                      iw);
                if (lines.empty()) {
                    label(c, box.x + pad, list_top + 6.f * s, 13.f, kDim,
                          tr("（该方案未装备任何饰品或辅助核心）", "(No equipped accessories or aux cores)"), iw);
                } else {
                    const int scr = std::clamp(drawer_diff_scroll, 0, (std::max)(0, int(lines.size()) - vis));
                    for (int i = 0; i < vis && scr + i < int(lines.size()); ++i) {
                        label(c, box.x + pad, list_top + i * row_h, 12.5f,
                              lines[scr + i].in_party ? kWhite : kDim, lines[scr + i].text, iw - 8.f * s);
                    }
                    ScrollbarStyle sb{};
                    sb.mode = nxrt::gfx::SdfMode::ChamferBox;
                    sb.min_thumb_h = 20.f * s;
                    sb.track_rgba = 0x26445866u;
                    sb.thumb_rgba0 = 0x70DEEDBBu;
                    sb.thumb_rgba1 = 0x70DEEDBBu;
                    scrollbar(c, {box.x + box.w - pad - 4.f * s, list_top, 3.f * s, list_h}, vis, int(lines.size()),
                              scr, alpha, sb);
                }
            }
        } else {
            label(c, box.x + pad, list_top + 6.f * s, 13.5f, kDim,
                  tr("点击下方「保存当前」记录全队饰品与辅助核心", "Click Save to capture full party gear"), iw);
        }
        const float b1y = list_top + list_h + 6.f * s;
        const float bh = 26.f * s;
        const float half = (iw - 6.f * s) * 0.5f;
        const float third = (iw - 10.f * s) / 3.f;
        const Rect apply_btn{box.x + pad, b1y, half, bh};
        const Rect undo_btn{box.x + pad + half + 6.f * s, b1y, half, bh};
        const float b2y = b1y + bh + 5.f * s;
        const Rect save_btn{box.x + pad, b2y, third, bh};
        const Rect over_btn{save_btn.x + third + 5.f * s, b2y, third, bh};
        const Rect del_btn{over_btn.x + third + 5.f * s, b2y, third, bh};
        mini_pill(c, apply_btn,
                  drawer_confirm_apply ? tr("再次点击确认换装", "Confirm apply?") : tr("一键应用快照", "Apply loadout"),
                  drawer_confirm_apply || !presets.empty(), alpha, !presets.empty() && gate == Gate::Ready);
        mini_pill(c, undo_btn,
                  drawer_confirm_undo ? tr("确认撤销换装？", "Confirm undo?") : tr("撤销换装", "Undo swap"),
                  drawer_confirm_undo || undo_loadout.has_value(), alpha, undo_loadout.has_value() && gate == Gate::Ready);
        mini_pill(c, save_btn, tr("保存当前", "Save"), false, alpha, gate == Gate::Ready);
        mini_pill(c, over_btn, tr("覆盖所选", "Overwrite"), false, alpha, !presets.empty() && gate == Gate::Ready);
        mini_pill(c, del_btn, tr("删除", "Delete"), false, alpha, !presets.empty());
        const char *fmsg = *status() ? status() : tr("滚轮/↑↓ 浏览全部差异 · 换装前自动 Alvis 备份", "Scroll diff · Auto Alvis backup before apply");
        label(c, box.x + pad, b2y + bh + 4.f * s, 11.5f, *status() ? kAmber : kDim, fmsg, iw);
    }
};
Browser browser;
std::mutex browser_mutex;
} // namespace

bool active() {
    return bridge.open.load() || bridge.gear_open.load() || bridge.status_open.load() || bridge.tracking.load();
}
void sample(Ctx *c, uint64_t mb, uint64_t visit, uint64_t base, bool safe, bool supported, bool logos_enabled,
            uint64_t ira) {
    update({c, mb, reinterpret_cast<uint8_t *>(base), reinterpret_cast<uint8_t *>(ira)}, visit, safe, supported,
           logos_enabled);
}
template <class Down> static void poll_search_keys(ui::RawHubPoll &hp, Down down) {
    if (!bridge.typing)
        return;
    // HID can poll on multiple threads. Serialize sampling and edge detection per search session.
    std::lock_guard lock(bridge.mu);
    if (!bridge.typing)
        return;
    if (!hp.focused || !ui::quick_hub_open()) {
        bridge.rearm = true;
        return;
    }
    std::string keys;
    auto edge = [&](int vk) {
        bool now = down(vk);
        return !std::exchange(bridge.held[vk], now) && now && !bridge.rearm;
    };
    if (edge(VK_BACK))
        keys += '\b';
    if (edge(VK_SPACE))
        keys += ' ';
    hp.enter_down = down(VK_RETURN);
    for (int vk = '0'; vk <= 'Z'; ++vk)
        if ((vk <= '9' || vk >= 'A') && edge(vk)) {
            if (down(VK_CONTROL)) {
                if (vk == 'V')
                    keys += char(22);
            } else
                keys += char(vk >= 'A' ? vk + 32 : vk);
        }
    bridge.rearm = false;
    bridge.input += keys;
    hp.tab_prev_down = hp.tab_next_down = hp.language_down = hp.action_x_down = hp.action_l_down = false;
    hp.pure_view_down = hp.hud_hide_down = hp.screenshot_down = hp.voice_drawer_down = hp.reset_view_down = false;
}
void poll_search(ui::RawHubPoll &hp) {
    poll_search_keys(hp, [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; });
}
void init(std::function<bool()> backup, std::function<std::filesystem::path()> preferences,
          std::function<bool()> logos_enabled) {
    browser.backup = std::move(backup);
    browser.preferences = preferences;
    browser.logos_enabled = std::move(logos_enabled);
    ui::HubModuleDesc d{};
    d.id = "alvis_inventory";
    d.title = "物品管理";
    d.title_en = "Inventory";
    d.order = 91;
    d.hidden = true;  // P5-7: integrated into full-bleed Alvis workspace; keep background tick active.
    d.subtitle = "Alvis   /   背包与装备";
    d.subtitle_en = "Alvis   /   Inventory & equipment";
    d.footer_hint =
        "[←→] 分类  [↑↓] 选择  [H] 搜索  [Del/Y] 筛选  [U] 排序  [N/X] 收藏";
    d.footer_en =
        "[←→] Group   [↑↓] Item   [H] Search   [Del/Y] Filter   [U] Sort   [N/X] Star";
    d.on_open = [preferences] {
        std::lock_guard lock(browser_mutex);
        browser.file = preferences();
        browser.open();
    };
    d.on_close = [] {
        std::lock_guard lock(browser_mutex);
        browser.close();
    };
    d.on_tick = [](float, bool) {
        if (!bridge.open)
            return;
        std::lock_guard lock(browser_mutex);
        browser.tick();
    };
    d.on_input = [](const ui::HubInputEvent &e, const Rect &r, float) {
        std::lock_guard lock(browser_mutex);
        return browser.input(e, r);
    };
    d.on_draw = [](const nxrt::gfx::CanvasBuildCtx &c, const Rect &r, float a) {
        std::lock_guard lock(browser_mutex);
        browser.draw(c, r, a);
    };
    ui::register_hub_module(std::move(d));
}
void status_active(bool open, bool presets) {
    std::lock_guard lock(bridge.mu);
    bridge.presets_open = open && presets;
    if (!bridge.presets_open && bridge.restore) bridge.stop_restore(formation::Result::Refused);
    if (bridge.status_open == open) return;
    bridge.status_open = open;
    if (!open && bridge.lineup && !bridge.tracking) {
        bridge.lineup.reset();
        bridge.lineup_result = formation::Result::Refused;
    }
    bridge.replacement.reset();
    bridge.replace_result = ReplaceResult::Idle;
    bridge.next = {};
    if (open) bridge.gate = Gate::Waiting;
}
uint64_t status_epoch() {
    std::lock_guard lock(bridge.mu);
    return bridge.status_open && !bridge.restore && !bridge.lineup && bridge.gate == Gate::Ready ? bridge.epoch : 0;
}
bool formation_menu_open() {
    std::lock_guard lock(bridge.mu);
    return bridge.status_open && bridge.menu_open;
}
bool blade_relaxed(uint64_t epoch) {
    std::lock_guard lock(bridge.mu);
    return epoch && epoch == bridge.epoch && bridge.relaxed;
}
formation::Result formation_result() {
    std::lock_guard lock(bridge.mu);
    return bridge.lineup_result;
}
RestoreProgress restore_progress() {
    std::lock_guard lock(bridge.mu);
    return bridge.progress;
}
void cancel_restore() {
    std::lock_guard lock(bridge.mu);
    if (bridge.restore) bridge.stop_restore(formation::Result::Refused);
}
RestoreProgress submit_restore(const party_presets::Restore &plan, bool allow_consumption) {
    using R = formation::Result;
    std::lock_guard lock(browser_mutex);
    if (!plan.ready() || status_epoch()!=plan.epoch || formation_menu_open()) return {R::Refused};
    if (!plan.uses.empty()) {
        if (!allow_consumption || plan.size()!=plan.uses.size()) return {R::Refused};
        for (const auto &use : plan.uses) if (use.epoch!=plan.epoch || !use.count) return {R::Refused};
    }
    for (const auto &edit : plan.edits)
        if (edit.epoch!=plan.epoch || edit.identity() || edit.direct() || !edit.valid())
            return {R::Refused};
    for (const auto &a : plan.assignments)
        if (a.epoch!=plan.epoch || a.upgrade() || !a.valid()) return {R::Refused};
    if (!browser.backup || !browser.backup()) return {R::NoBackup};
    std::lock_guard bl(bridge.mu);
    if (!bridge.presets_open || !bridge.status_open || bridge.menu_open || bridge.epoch!=plan.epoch ||
        bridge.gate!=Gate::Ready || bridge.request || bridge.sell_request || bridge.loadout_request ||
        bridge.replacement || bridge.lineup || bridge.restore) return {R::Refused};
    bridge.restore = plan;
    bridge.restore_until = Clock::now() + std::chrono::seconds(8);
    return bridge.progress = {R::Pending,0};
}
formation::Result submit_formation(const formation::Plan &p) {
    using R = formation::Result;
    std::lock_guard lock(browser_mutex);
    if (formation_menu_open()) return R::MenuOpen;
    if (!p.valid() || status_epoch() != p.epoch) return R::Refused;
    if (!browser.backup || !browser.backup()) return R::NoBackup;
    std::lock_guard bl(bridge.mu);
    if (!bridge.status_open || bridge.epoch != p.epoch || bridge.gate != Gate::Ready ||
        bridge.request || bridge.sell_request || bridge.loadout_request || bridge.replacement || bridge.lineup || bridge.restore)
        return R::Refused;
    bridge.lineup = p;
    bridge.ticket = ~uint64_t{};
    bridge.lineup_until = Clock::now() + std::chrono::seconds(2);
    return bridge.lineup_result = R::Pending;
}
ReplaceResult replacement_result() {
    std::lock_guard lock(bridge.mu);
    return bridge.replace_result;
}
template <typename T> static ReplaceResult submit_status(const T &p) {
    std::lock_guard lock(browser_mutex);
    if (!p.epoch || status_epoch() != p.epoch || replacement_result() == ReplaceResult::Pending)
        return ReplaceResult::Refused;
    if (!browser.backup || !browser.backup()) return ReplaceResult::NoBackup;
    std::lock_guard bl(bridge.mu);
    if (!bridge.status_open || bridge.epoch != p.epoch || bridge.gate != Gate::Ready ||
        bridge.request || bridge.sell_request || bridge.loadout_request || bridge.replacement || bridge.lineup || bridge.restore)
        return ReplaceResult::Refused;
    bridge.replacement = p;
    bridge.replace_until = Clock::now() + std::chrono::seconds(2);
    return bridge.replace_result = ReplaceResult::Pending;
}
ReplaceResult submit_replacement(const Replacement &p) { return submit_status(p); }
ReplaceResult submit_arts(const arts::Plan &p) {
    return p.valid() ? submit_status(p) : ReplaceResult::Refused;
}
void open_gear_drawer() {
    std::lock_guard lock(browser_mutex);
    browser.ensure_drawer_loaded();
}
void close_gear_drawer() {
    std::lock_guard lock(browser_mutex);
    std::lock_guard bl(bridge.mu);
    bridge.gear_open = false;
    browser.drawer_pick_slot = -1;
    browser.drawer_confirm_apply = browser.drawer_confirm_undo = false;
}
void tick_gear_drawer() {
    if (!bridge.gear_open.load())
        return;
    std::lock_guard lock(browser_mutex);
    browser.tick();
}
bool input_gear_drawer(const ui::HubInputEvent &e, nxrt::gfx::RectF box, float scale, uint32_t owner_id,
                       bool is_driver) {
    std::lock_guard lock(browser_mutex);
    return browser.input_drawer(e, box, scale, owner_id, is_driver);
}
void draw_gear_drawer(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF box, float scale, float alpha,
                      uint32_t owner_id, bool is_driver, const std::string &owner_name) {
    std::lock_guard lock(browser_mutex);
    browser.draw_drawer(c, box, scale, alpha, owner_id, is_driver, owner_name);
}
GearCatalogSnapshot gear_snapshot() {
    std::lock_guard lock(browser_mutex);
    browser.ensure_drawer_loaded();
    browser.tick();
    GearCatalogSnapshot out{};
    out.ready = (browser.gate == Gate::Ready);
    out.catalog_ready = !browser.db.items.empty();
    out.epoch = browser.epoch;
    if (out.catalog_ready) {
        out.catalog = std::make_shared<const alvis::bag::Catalog>(browser.db.items);
    }
    out.stock = browser.stock;
    out.equipped_slots = browser.equipped_slots;
    return out;
}
bool submit_single_gear_slot(uint32_t owner_id, bool is_driver, uint8_t slot_idx, uint32_t target_item_id) {
    std::lock_guard lock(browser_mutex);
    browser.ensure_drawer_loaded();
    browser.tick();
    return browser.submit_single_slot_swap(owner_id, is_driver, slot_idx, target_item_id);
}

void shell_bag_open(bool active) {
    std::lock_guard lock(browser_mutex);
    if (active) {
        if (browser.preferences) {
            const auto pref = browser.preferences();
            if (pref != browser.file) {
                browser.file = pref;
                browser.stars.clear();
                std::ifstream in(browser.file);
                for (uint32_t v; in >> v;) browser.stars.insert(v);
                browser.load_presets();
            }
        }
        browser.ensure_drawer_loaded();
    } else {
        std::lock_guard bl(bridge.mu);
        bridge.gear_open = false;
        bridge.typing = false;
        bridge.input.clear();
    }
}

ShellBagSnapshot shell_bag_snapshot() {
    std::lock_guard lock(browser_mutex);
    if (browser.preferences) {
        const auto pref = browser.preferences();
        if (pref != browser.file) {
            browser.file = pref;
            browser.stars.clear();
            std::ifstream in(browser.file);
            for (uint32_t v; in >> v;) browser.stars.insert(v);
            browser.load_presets();
        }
    }
    if (!bridge.gear_open.load() && !bridge.open.load()) {
        browser.ensure_drawer_loaded();
    }
    browser.tick();

    ShellBagSnapshot out{};
    out.ready = (browser.gate == Gate::Ready);
    out.catalog_ready = !browser.db.items.empty();
    {
        std::lock_guard bl(bridge.mu);
        out.pending = bridge.sell_request.has_value() || bridge.loadout_request.has_value() || bridge.request.has_value();
    }
    out.epoch = browser.epoch;
    out.gold = browser.gold;
    if (browser.msg == Message::Sold || browser.msg == Message::Saved || browser.msg == Message::SnapApplied) {
        out.last_result = 1;
        browser.msg = Message::None;
    } else if (browser.msg == Message::Undone || browser.msg == Message::SnapUndone) {
        out.last_result = 2;
        browser.msg = Message::None;
    } else if (browser.msg == Message::Failed || browser.msg == Message::Stale || browser.msg == Message::NoBackup ||
               browser.msg == Message::Partial) {
        out.last_result = 3;
        browser.msg = Message::None;
    }
    if (out.catalog_ready) {
        out.catalog = std::make_shared<const alvis::bag::Catalog>(browser.db.items);
    }
    out.stock = browser.stock;
    out.equipped_slots = browser.equipped_slots;
    out.owner_names = browser.db.owner_names;
    out.favorites = browser.stars;
    out.presets = browser.presets;
    out.undo_loadout = browser.undo_loadout;
    out.limits = browser.limits;
    return out;
}

void shell_bag_set_typing(bool typing) {
    std::lock_guard bl(bridge.mu);
    bridge.typing = typing;
    if (typing) bridge.rearm = true;
    else bridge.input.clear();
}

std::string shell_bag_take_keys() {
    std::string raw;
    {
        std::lock_guard bl(bridge.mu);
        raw.swap(bridge.input);
    }
    std::string out;
    for (char ch : raw) {
        if (ch == 22) {
            auto s = paste();
            if (!s.empty()) out += clean(s);
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

void shell_bag_set_interest(const ::alvis::bag::Selection &ids) {
    std::lock_guard bl(bridge.mu);
    if (bridge.interest != ids) {
        bridge.interest = ids;
        bridge.next = {};
    }
}

void shell_bag_toggle_favorite(uint32_t item_id) {
    if (!item_id) return;
    std::lock_guard lock(browser_mutex);
    if (!browser.stars.erase(item_id)) {
        browser.stars.insert(item_id);
        browser.sell_marked.erase(item_id);
    }
    if (!browser.file.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(browser.file.parent_path(), ec);
        std::ofstream f(browser.file);
        for (auto v : browser.stars) f << v << '\n';
    }
}

bool shell_bag_submit_sell(const ::alvis::bag::SellPlan &plan) {
    std::lock_guard lock(browser_mutex);
    if (browser.gate != Gate::Ready || !browser.stock ||
        !plan.valid(alvis::Title::XC2, browser.epoch, browser.db.items, *browser.stock, browser.stars)) {
        return false;
    }
    if (!browser.backup || !browser.backup()) return false;
    std::lock_guard bl(bridge.mu);
    if (bridge.gate != Gate::Ready || bridge.epoch != plan.epoch || bridge.sell_request || bridge.request ||
        bridge.loadout_request || bridge.lineup || bridge.restore) {
        return false;
    }
    bridge.sell_request = plan;
    bridge.expires = Clock::now() + std::chrono::seconds(3);
    bridge.result = Message::None;
    bridge.next = {};
    return true;
}

bool shell_bag_save_loadout(bool overwrite, int idx) {
    std::lock_guard lock(browser_mutex);
    if (!browser.equipped_slots || browser.equipped_slots->empty()) return false;
    if (overwrite) {
        if (idx < 0 || idx >= int(browser.presets.size())) return false;
        browser.preset_idx = idx;
        browser.capture_preset(true);
        return browser.msg == Message::SnapSaved;
    }
    if (browser.presets.size() >= 12) return false;
    browser.capture_preset(false);
    return browser.msg == Message::SnapSaved;
}

bool shell_bag_delete_loadout(int idx) {
    std::lock_guard lock(browser_mutex);
    if (idx < 0 || idx >= int(browser.presets.size())) return false;
    browser.preset_idx = idx;
    browser.delete_preset();
    return browser.msg == Message::SnapDeleted;
}

bool shell_bag_submit_loadout(const ::alvis::loadout::ApplyPlan &plan, bool is_undo,
                              std::optional<::alvis::loadout::Preset> undo_snap) {
    std::lock_guard lock(browser_mutex);
    if (browser.gate != Gate::Ready || !plan.valid(alvis::Title::XC2, browser.epoch)) return false;
    if (!browser.backup || !browser.backup()) return false;
    std::lock_guard bl(bridge.mu);
    if (bridge.gate != Gate::Ready || bridge.epoch != plan.epoch || bridge.loadout_request || bridge.sell_request ||
        bridge.request || bridge.lineup || bridge.restore) {
        return false;
    }
    browser.pending_undo_loadout = std::move(undo_snap);
    browser.loadout_reverting = is_undo;
    bridge.loadout_request = plan;
    bridge.loadout_undo = is_undo;
    bridge.expires = Clock::now() + std::chrono::seconds(3);
    bridge.result = Message::None;
    bridge.next = {};
    return true;
}

bool shell_bag_submit_stack_edit(const ::alvis::bag::Plan &plan, bool is_undo) {
    std::lock_guard lock(browser_mutex);
    if (!browser.edits_allowed() || browser.gate != Gate::Ready || !browser.stock ||
        !plan.valid(alvis::Title::XC2, browser.epoch, *browser.stock)) {
        return false;
    }
    if (!browser.backup || !browser.backup()) return false;
    std::lock_guard bl(bridge.mu);
    if (bridge.gate != Gate::Ready || bridge.epoch != plan.epoch || bridge.request || bridge.sell_request ||
        bridge.loadout_request || bridge.lineup || bridge.restore) {
        return false;
    }
    bridge.request = plan;
    bridge.undo = is_undo;
    bridge.expires = Clock::now() + std::chrono::seconds(3);
    bridge.result = Message::None;
    bridge.next = {};
    return true;
}

bool shell_run_backup() {
    std::function<bool()> fn;
    {
        std::lock_guard lock(browser_mutex);
        fn = browser.backup;
    }
    return fn ? fn() : false;
}

std::filesystem::path shell_save_codex_dir() {
    std::function<std::filesystem::path()> fn;
    {
        std::lock_guard lock(browser_mutex);
        fn = browser.preferences;
    }
    if (!fn) return {};
    const auto p = fn();
    return p.empty() ? std::filesystem::path{} : p.parent_path();
}
} // namespace xc2::inventory
