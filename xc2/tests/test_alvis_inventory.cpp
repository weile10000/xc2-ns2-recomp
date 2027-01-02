// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the actual panel, backed by a synthetic item box and mock native calls.
#include "alvis/xc2_inventory.cpp"
#include "ui/xc2_party_restore_scope.h"
#include <cassert>
#include <thread>

using namespace xc2::inventory;
#pragma comment(lib, "user32.lib")
void nxrt::gfx::CanvasBuildCtx::emit_sdf(const SdfDrawParams &, uint64_t) const {}
void nxrt::gfx::CanvasBuildCtx::measure_text(float size, const char *s, float *w, float *h) const {
    *w = 0;
    for (; *s; ++s)
        if (uint8_t(*s) < 128)
            *w += size * .52f;
        else if (uint8_t(*s) >= 192)
            *w += size;
    *h = size;
}
void nxrt::gfx::CanvasBuildCtx::text(float x, float y, float size, uint32_t, const char *) const {
    assert(x >= 0 && x < 932 && y >= 0 && y + size <= 540);
}
bool xc2::ui::quick_hub_open() {
    return true;
}
void xc2::ui::register_hub_module(HubModuleDesc) {}
void xc2::ui::push_toast(std::string, std::string, uint32_t, float, int32_t) {}
size_t nxrt::cheats::loaded_count() {
    return 0;
}
nxrt::GuestFn nxrt::fn_lookup(uint64_t) {
    return +[](Ctx *) {};
}
void nxrt::logf(LogLevel, const char *, const char *, ...) {}
bool xc2::nav::read_archive_file(const std::string &, std::vector<uint8_t> &) {
    return false;
}
bool xc2::nav::ArchiveTable::load(const std::vector<uint8_t> &, const std::string &) {
    return false;
}
uint32_t xc2::nav::ArchiveTable::number(uint32_t, const char *) const {
    return 0;
}
std::string xc2::nav::ArchiveTable::text(uint32_t, const char *) const {
    return {};
}
static uint32_t mode[3]{};
static uint64_t object = reinterpret_cast<uint64_t>(mode);
static uint32_t data[xc2::arts::Extent / 4 + 1]{};
static auto base = reinterpret_cast<uint8_t *>(data);
static uint32_t mock_guest_stack[64]{};
bool is_mock_stack(uint64_t p) {
    return p >= uint64_t(mock_guest_stack) && p < uint64_t(mock_guest_stack + 64);
}
bool nxrt::mem::is_mapped(uint64_t p, uint64_t) {
    return p == uint64_t(&object) || p == uint64_t(&mode[2]) || p == uint64_t(base) || is_mock_stack(p);
}
constexpr uint32_t stack(unsigned id, unsigned count) {
    return id | (10u << 13) | (count << 19);
}
static uint32_t &word(unsigned i) {
    return data[xc2::codex::kBaseOffItemBox / 4 + i * 3];
}
static uint64_t mb = uint64_t(&object) - 0xf26a78ull;
static unsigned chip_stock = 2, native_changes = 0;
static bool compatible = true, debit = true;
static bool waiting;
static unsigned submitted;
static float drift;
static bool menu, missing_actor;
static unsigned loan_writes;
bool xc2::party::identity_pending(Ctx *, uint64_t, uint64_t ticket) {
    assert(ticket == 0x100000001ull);
    return waiting;
}
bool xc2::party::formation_menu_open(Ctx *, uint64_t) { return menu; }
bool xc2::party::formation_position(Ctx *, uint64_t, std::array<float,3> &pos) {
    if (missing_actor) return false;
    pos = {drift,0,0};
    return true;
}
xc2::formation::Result xc2::party::enqueue_formation(Ctx *, uint64_t, const formation::Plan &p, uint64_t &ticket, std::array<float,3> &position) {
    position = {};
    assert(p.valid());
    ++submitted;
    ticket = p.identity() ? 0x100000001ull : 0; // Zero is a valid task serial.
    return formation::Result::Pending;
}
void nxrt::dispatch_call(Ctx *c, uint64_t fn) {
    const uint64_t rva = fn - mb;
    if (rva == 0x27cc00 || rva == 0x27cba0) {
        assert(c->x[0] == 1004);
        auto &flag = base[xc2::codex::kBaseOffBladeTable + 3*xc2::codex::kBladeSlotStride + 0x89e];
        if (rva == 0x27cc00) {
            assert(c->x[1] == 1 && !flag);
            ++loan_writes;
            flag = 1;
        }
        c->x[0] = flag;
        return;
    }
    if (rva == 0x308480) { c->x[0] = 0; return; }
    if (rva == 0x641520) { c->x[0] = 0; return; }
    if (rva == 0x641640) {
        assert(c->x[0] == 0);
        c->x[0] = waiting;
        return;
    }
    const auto slot = xc2::codex::kBaseOffDrivers + 0x570;
    auto &weapon = data[(xc2::codex::kBaseOffBladeTable + 0x82c) / 4];
    const auto arts_off = xc2::arts::table(1, 1);
    auto &wp = data[arts_off / 4 + 3];
    if (rva == 0x296480) {
        assert(c->x[0] == 1 && c->x[1] == 1 && !c->x[2]);
        c->x[0] = uint64_t(base + arts_off);
        return;
    }
    if (rva == 0x52e6e0) {
        assert(is_mock_stack(c->x[0]) && c->x[1] == 1 && c->x[2] == 1 && !c->x[3] && !c->x[4]);
        auto *ids = reinterpret_cast<uint32_t *>(c->x[0]);
        std::memcpy(ids, base + arts_off, 12);
        for (unsigned id = 4; id <= 7; ++id)
            if (std::find(ids, ids+3, id) == ids+3) ids[3] = id;
        c->x[0] = 4;
        return;
    }
    if (rva == 0x296720) { c->x[0] = wp; return; }
    if (rva == 0x290db0) { c->x[0] = base[xc2::arts::level(c->x[0], c->x[1])]; return; }
    if (rva == 0x296af0) { c->x[0] = 5; return; }
    if (rva == 0x296600) { c->x[0] = 360; return; }
    if (rva == 0x2965c0) {
        assert(c->x[0] == 1 && c->x[1] == 1 && is_mock_stack(c->x[2]) && !c->x[3]);
        std::memcpy(base + arts_off, reinterpret_cast<void *>(c->x[2]), 12);
        ++native_changes;
        return;
    }
    if (rva == 0x33d5e0) {
        assert(c->x[0] == 1 && c->x[1] == 4 && c->x[2] == 2);
        base[xc2::arts::level(1, 4)] = 2;
        if (debit) wp -= 360;
        ++native_changes;
        return;
    }
    if (rva == 0x35e6d0 && c->x[0] == 10001) { c->x[0] = chip_stock; return; }
    if (rva == 0x287810) { c->x[0] = weapon; return; }
    if (rva == 0x287870) { c->x[0] = compatible ? 99 : 0; return; }
    if (rva == 0x360ab0) {
        assert(c->x[0] == 1001 && c->x[1] == 10001);
        ++native_changes;
        if (debit) --chip_stock;
        weapon = 99;
        return;
    }
    if (rva == 0x362d40) { c->x[0] = uint64_t(base + slot); return; }
    if (rva == 0x362ef0) { c->x[0] = compatible; return; }
    if (rva == 0x362da0) {
        assert(c->x[0] == 1 && !c->x[1] && is_mock_stack(c->x[2]));
        auto *buf = reinterpret_cast<const uint8_t *>(c->x[2]);
        uint16_t id;
        std::memcpy(&id, buf + 4, 2);
        assert(id == 40002 && buf[6] == 1);
        ++native_changes;
        float sec = 180;
        std::memcpy(base + slot, &sec, 4);
        std::memcpy(base + slot + 4, buf + 4, 4);
        word(1) -= 1u << 19;
        return;
    }
    if (rva == 0x360b60) {
        // Mock f_7100360b60(driver_id, slot_idx, item_id, &handle)
        const uint32_t did = uint32_t(c->x[0]);
        const uint32_t slot = uint32_t(c->x[1]);
        const uint32_t item = uint32_t(c->x[2]);
        uint32_t h = 0;
        std::memcpy(&h, reinterpret_cast<void *>(c->x[3]), 4);
        assert(did == 1 && slot < 3);
        const size_t drv0 = xc2::codex::kBaseOffDrivers;
        constexpr std::pair<size_t, size_t> offs[3] = {{0x560, 0x564}, {0x568, 0x56c}, {0x2d8, 0x2d4}};
        data[(drv0 + offs[slot].first) / 4] = item ? (h ? h : ((90u + slot) << 6) | 2u) : 0u;
        uint16_t id16 = uint16_t(item);
        std::memcpy(base + drv0 + offs[slot].second, &id16, 2);
        c->x[0] = 1;
        return;
    }
    if (rva == 0x361100) {
        // Mock f_7100361100(blade_id, item_id, slot_idx, &handle)
        const uint32_t bid = uint32_t(c->x[0]);
        const uint32_t item = uint32_t(c->x[1]);
        const uint32_t slot = uint32_t(c->x[2]);
        uint32_t h = 0;
        std::memcpy(&h, reinterpret_cast<void *>(c->x[3]), 4);
        assert(bid == 1001 && slot < 3);
        const size_t bld0 = xc2::codex::kBaseOffBladeTable;
        data[(bld0 + 0x680 + slot * 4) / 4] = item ? (h ? h : ((95u + slot) << 6) | 3u) : 0u;
        uint16_t id16 = uint16_t(item);
        std::memcpy(base + bld0 + 0x678 + slot * 2, &id16, 2);
        c->x[0] = 1;
        return;
    }
    unsigned id = unsigned(c->x[0]) - 40000;
    assert(id && id <= 3);
    auto &w = word(id - 1);
    switch (fn - mb) {
    case 0x35ec20:
        c->x[0] = 10;
        break;
    case 0x35e6d0:
        c->x[0] = (w >> 19) & 1023;
        break;
    case 0x35eb30:
        c->x[0] = !w && c->x[1] <= 10;
        break;
    case 0x35dfc0:
        assert(!w);
        w = stack(id, unsigned(c->x[1]));
        c->x[0] = 1;
        break;
    case 0x35e080:
        assert(w);
        w = 0;
        c->x[0] = 1;
        break;
    default:
        assert(false);
    }
}
static void test_search_pollers() {
    std::array<bool, 256> pressed{};
    bool focused = true;
    auto poll = [&] {
        xc2::ui::RawHubPoll hp{};
        hp.focused = focused;
        hp.pure_view_down = pressed['H'];
        poll_search_keys(hp, [&](int vk) { return pressed[vk]; });
    };
    auto both = [&] {
        poll();
        std::thread(poll).join();
    };
    pressed['H'] = true;
    both();
    xc2::ui::HubInputEvent start{};
    start.toggle_pure_view = true;
    assert(browser.input(start, {}));
    both();
    assert(bridge.input.empty());
    pressed['H'] = false;
    pressed['G'] = true;
    both();
    assert(bridge.input == "g");
    both();
    assert(bridge.input == "g");
    pressed['G'] = false;
    both();
    pressed['G'] = true;
    both();
    pressed.fill(false);
    pressed[VK_BACK] = pressed[VK_SPACE] = pressed['4'] = true;
    both();
    pressed.fill(false);
    pressed[VK_CONTROL] = pressed['V'] = true;
    both();
    assert(bridge.input == "gg\b 4\x16");
    focused = false;
    pressed.fill(false);
    pressed['A'] = true;
    both();
    focused = true;
    both();
    assert(bridge.input == "gg\b 4\x16");
    pressed['A'] = false;
    both();
    pressed['A'] = true;
    both();
    assert(bridge.input.back() == 'a');
    bridge.typing = false;
    bridge.input.clear();
}

int main() {
    test_search_pollers();
    Ctx ctx{};
    ctx.x[31] = uint64_t(mock_guest_stack + 48);
    Browser b;
    int backups = 0;
    bool ok = true;
    bool logos_on = false;
    b.backup = [&] {
        ++backups;
        return ok;
    };
    b.logos_enabled = [&] { return logos_on; };
    for (unsigned i = 1; i <= 3; i++) {
        auto &t = b.db.items[40000 + i];
        t.id = 40000 + i;
        t.name = {"Test", "Test"};
        t.category = 10;
        t.stack = true;
        t.keywords = "test";
    }
    word(0) = stack(1, 99) | 0x80000000u;
    word(1) = stack(2, 3);
    word(3) = 2 | (2u << 13) | (1u << 19) | (1u << 30);
    word(4) = 2 | (2u << 13) | (1u << 19);
    // Populate Driver 1 with Slot 0 (+0x560) and NG+ Slot 2 (+0x2d8) accessories, and Blade 1001 with Aux Core Slot 1 (+0x684).
    const size_t drv0 = xc2::codex::kBaseOffDrivers;
    data[(drv0 + 12) / 4] = (1u << 16) | 1u; // joined, did=1
    base[drv0 + 0x55f] = 3;
    data[(drv0 + 0x560) / 4] = (50u << 6) | 2u;
    data[(drv0 + 0x564) / 4] = 85u;
    data[(drv0 + 0x2d8) / 4] = (51u << 6) | 2u;
    data[(drv0 + 0x2d4) / 4] = 86u;
    const size_t bld0 = xc2::codex::kBaseOffBladeTable;
    data[bld0 / 4] = 1u;
    data[(bld0 + 4) / 4] = (1001u << 16);
    base[bld0 + 0x822] = 2;
    data[(bld0 + 0x684) / 4] = (60u << 6) | 3u;
    uint16_t aux_id = 17005u;
    std::memcpy(base + bld0 + 0x67a, &aux_id, 2);
    auto snap0 = inspect(base);
    auto gear = snap0.stock;
    assert(gear.at(2).copies == 2 && gear.at(2).equipped == 1);
    assert(snap0.equipped_slots.size() == 5); // 3 driver acc slots + 2 blade aux slots
    assert(snap0.equipped_slots[0].item_id == 85 && snap0.equipped_slots[0].serial == 50);
    assert(snap0.equipped_slots[1].item_id == 0);
    assert(snap0.equipped_slots[2].item_id == 86 && snap0.equipped_slots[2].serial == 51);
    assert(snap0.equipped_slots[4].item_id == 17005 && snap0.equipped_slots[4].serial == 60);
    assert(!stackable(2, 2) && !stackable(6, 25001) && !stackable(11, 45002));
    uint64_t visit = 1;
    auto tick = [&](bool safe = true) {
        bridge.next = {};
        sample(&ctx, mb, visit, uint64_t(base), safe, true, logos_on);
        b.tick();
    };
    auto draw = [&] { b.draw({}, {0, 0, 932, 540}, 1); };
    b.open();
    b.q.category = 10;
    tick();
    tick();
    assert(b.rows.size() == 2 && b.cap(40001) == 10);
    // Default read-only mode: mark/start/writes are gated off until Logos enables inventory edits.
    draw();
    b.mark();
    assert(b.marked.empty());
    b.start(false);
    assert(b.stage == Stage::Browse);

    // Pure Alvis QoL Loadout Apply + Undo works even while Logos edits are OFF!
    b.capture_preset(false);
    assert(b.presets.size() == 1 && b.msg == Message::SnapSaved);
    // Simulate player unequipping Driver 1 NG+ Slot 2 (86) and Blade 1001 Slot 1 (17005)
    data[(drv0 + 0x2d8) / 4] = 0;
    data[(drv0 + 0x2d4) / 4] = 0;
    data[(bld0 + 0x684) / 4] = 0;
    uint16_t zero16 = 0;
    std::memcpy(base + bld0 + 0x67a, &zero16, 2);
    // Put 86 and 17005 in ItemBox as owned spare copies so diff finds them available.
    word(5) = 86u | (2u << 13) | (1u << 19);
    data[(xc2::codex::kBaseOffItemBox + 5 * 12 + 8) / 4] = 51u;
    word(6) = 5u | (3u << 13) | (1u << 19);
    data[(xc2::codex::kBaseOffItemBox + 6 * 12 + 8) / 4] = 60u;
    tick();
    b.stage = Stage::Snapshots;
    draw();
    b.start_apply_loadout(false);
    assert(b.stage == Stage::ApplyReview && b.apply_plan.equip_steps.size() == 2);
    draw();
    b.submit_loadout();
    tick();
    assert(b.stage == Stage::Snapshots && b.msg == Message::SnapApplied && b.undo_loadout.has_value());
    assert(data[(drv0 + 0x2d8) / 4] == ((51u << 6) | 2u));
    assert(data[(bld0 + 0x684) / 4] == ((60u << 6) | 3u));
    // Undo loadout swap restores both slots back to empty!
    b.start_apply_loadout(true);
    assert(b.stage == Stage::ApplyReview);
    b.submit_loadout();
    tick();
    assert(b.stage == Stage::Snapshots && b.msg == Message::SnapUndone && !b.undo_loadout.has_value());
    assert(data[(drv0 + 0x2d8) / 4] == 0 && data[(bld0 + 0x684) / 4] == 0);
    b.stage = Stage::Browse;
    backups = 0;

    logos_on = true;
    tick();
    draw();
    b.start(false);
    b.target = 100;
    b.review();
    assert(b.stage == Stage::Edit && b.msg == Message::Full);
    b.target = 4;
    b.review();
    draw();
    b.submit();
    tick();
    assert(word(0) == (stack(1, 4) | 0x80000000u) && backups == 1);
    b.start(true);
    b.submit();
    tick();
    assert(word(0) == (stack(1, 99) | 0x80000000u));
    b.start(false);
    b.target = 0;
    b.review();
    b.submit();
    tick();
    assert(!word(0));
    b.start(true);
    b.submit();
    tick();
    assert(word(0) == stack(1, 99));
    word(0) |= 0x80000000u;
    tick();
    b.marked = {40001, 40002};
    tick();
    tick();
    b.start(false);
    b.target = 5;
    b.fill = false;
    b.review();
    b.submit();
    word(1) = stack(2, 1);
    tick();
    assert(b.msg == Message::Stale && word(0) == (stack(1, 99) | 0x80000000u));
    b.start(false);
    b.target = 5;
    b.fill = false;
    b.review();
    b.submit();
    tick();
    assert(word(1) == stack(2, 5) && (word(0) & 0x80000000u));
    b.q.filter = Filter::Missing;
    b.rebuild();
    tick();
    tick();
    assert(b.id() == 40003);
    b.start(false);
    b.target = 2;
    b.review();
    b.submit();
    tick();
    assert(word(2) == stack(3, 2));
    b.start(true);
    b.submit();
    tick();
    assert(!word(2));
    tick();
    tick();
    ok = false;
    b.start(false);
    b.target = 1;
    b.review();
    b.submit();
    tick();
    assert(!word(2) && b.msg == Message::NoBackup);
    ok = true;
    b.start(false);
    b.target = 1;
    b.review();
    b.submit();
    ++visit;
    tick();
    assert(!word(2) && b.msg == Message::Stale);
    tick(false);
    b.start(false);
    assert(b.stage == Stage::Browse);
    // Turning Logos off clears any pending marks/undo and returns to read-only.
    tick(true);
    b.mark();
    assert(!b.marked.empty());
    logos_on = false;
    tick(true);
    assert(b.marked.empty() && b.undo.lines.empty() && b.stage == Stage::Browse);

    // P4.3 Bulk Clearance Sell works with Logos OFF, protects favorites, erases via 0x35e080 and adds 50% Gold.
    data[0] = 1000u; // initial Gold
    word(1) = stack(2, 4);
    b.db.items[40002].price = 200; // sell unit price = 100 G -> 4 * 100 = +400 G
    b.stars.clear();
    tick(true);
    assert(b.gold == 1000u);
    b.enter_sell_mode();
    assert(b.stage == Stage::SellSelect);
    b.q.filter = Filter::Owned;
    b.rebuild();
    // Favorite protects 40002 from being marked for sale
    b.stars.insert(40002);
    b.index = int(std::find(b.rows.begin(), b.rows.end(), 40002u) - b.rows.begin());
    b.toggle_sell_mark();
    assert(b.sell_marked.empty() && b.msg == Message::Protected);
    b.stars.erase(40002);
    b.toggle_sell_mark();
    assert(b.sell_marked.contains(40002));
    b.review_sell();
    assert(b.stage == Stage::SellReview && b.sell_plan.raw_gold_gain() == 400u);
    b.submit_sell();
    assert(b.stage == Stage::Pending);
    tick(true);
    assert(b.msg == Message::Sold && !word(1) && data[0] == 1400u && b.gold == 1400u);

    status_active(true);
    tick();
    browser.backup = b.backup;
    const auto sp = ctx.x[31];
    const auto slot = drv0 + 0x570;
    word(1) = stack(2, 3);
    using R = ReplaceResult;
    Replacement pouch{status_epoch(), 1, 0, 40002, 3, 0, 40002, 0};
    auto run = [&](Replacement p, R result, bool safe = true) {
        assert(submit_replacement(p) == R::Pending);
        assert(submit_replacement(p) == R::Refused);
        tick(safe);
        assert(replacement_result() == result && ctx.x[31] == sp);
    };
    ok = false;
    assert(submit_replacement(pouch) == R::NoBackup);
    ok = true;
    run(pouch, R::Refused); // locked
    base[slot + 6] = 1;
    compatible = false;
    run(pouch, R::Refused);
    compatible = true;
    run(pouch, R::Refused, false);
    tick();
    assert(submit_replacement(pouch) == R::Pending);
    ++visit;
    tick();
    assert(replacement_result() == R::Refused && native_changes == 0);
    pouch.epoch = status_epoch();
    run(pouch, R::Applied);
    assert(native_changes == 1 && word(1) == stack(2, 2));
    run(pouch, R::Refused); // stale count
    Replacement chip{status_epoch(), 1001, 0, 10001, 2, 77, 99, 1};
    base[bld0 + 0x821] = 1;
    data[(bld0 + 0x82c) / 4] = 77;
    compatible = false;
    run(chip, R::Refused);
    compatible = true;
    chip_stock = 0;
    run(chip, R::Refused);
    chip_stock = 2;
    run(chip, R::Applied);
    assert(chip_stock == 1 && native_changes == 2);
    debit = false;
    chip.count = 1;
    data[(bld0 + 0x82c) / 4] = 77;
    run(chip, R::Mismatch);
    assert(native_changes == 3);
    assert(submit_replacement(chip) == R::Pending);
    status_active(false);
    tick();
    assert(native_changes == 3 && replacement_result() == R::Idle);
    using namespace xc2::arts;
    static_assert(table(1,1) == 0x100 && table(1,26) == 0x2f4 && !table(1,27));
    static_assert(level(1,4) == 0x320 && level(1,640) == Extra + 480);
    static_assert(table(1,33) == Extra + 100 && !table(17,1) && !level(1,771));
    status_active(true);
    tick();
    xc2::arts::Plan change{status_epoch(), 1, 1, 4, 1, 1000, 0, {7,5,4}, 0};
    const auto off = table(1,1);
    std::memcpy(base + off, change.before.data(), 12);
    data[off / 4 + 3] = 1000;
    data[off / 4 + 4] = 1234;
    for (int i = 4; i <= 8; ++i) base[level(1,i)] = 1;
    auto art_run = [&](const xc2::arts::Plan &request, R expected) {
        assert(submit_arts(request) == R::Pending);
        assert(submit_arts(request) == R::Refused);
        tick();
        assert(replacement_result() == expected && ctx.x[31] == sp);
    };
    assert((change.after() == Slots{4,5,7}));
    art_run(change, R::Applied);
    art_run(change, R::Refused);
    change.before = change.after();
    change.art = 8;
    art_run(change, R::Refused); // Not in the native roster
    change.art = 6;
    art_run(change, R::Applied);
    change.before = change.after();
    change.art = 4; // reserve
    change.target = 3;
    change.cost = 350;
    art_run(change, R::Refused);
    change.cost = 360;
    change.wp = MaxWP + 1;
    assert(!change.valid());
    change.wp = 359;
    assert(!change.valid());
    change.wp = 1000;
    change.rank = 5;
    assert(!change.valid());
    change.rank = 1;
    assert(native_changes == 5);
    debit = true;
    art_run(change, R::Applied);
    assert(data[off/4+3] == 640 && data[off/4+4] == 1234 && base[level(1,4)] == 2);
    art_run(change, R::Refused);
    debit = false;
    base[level(1,4)] = 1;
    change.wp = 640;
    art_run(change, R::Mismatch);
    status_active(false);
    // Decode a nonzero padding byte independently of the unlock byte.
    std::vector<uint8_t> bytes(xc2::codex::kBaseOffNgPlus + 1);
    std::memcpy(bytes.data(), base, extent);
    bytes[slot + 8 + 7] = 1;
    const uint16_t tastes[] = {12, 40022, 1, 0, 23, 40033, 0, 1};
    std::memcpy(bytes.data() + bld0 + 0x666, tastes, sizeof(tastes));
    xc2::codex::LiveProgressSnapshot parsed;
    assert(xc2::codex::parse_base_progress(bytes.data(), bytes.size(), parsed, xc2::codex::ProgressSource::Live));
    const auto &slots_read = parsed.driver_status.at(1).pouch;
    assert(slots_read[0].unlocked && slots_read[0].item_id == 40002 && slots_read[0].remaining_sec == 180);
    assert(!slots_read[1].unlocked && parsed.blade_status.at(1001).weapon_type == 1);
    assert(parsed.blade_status.at(1001).wpn_id == 99);
    assert(parsed.driver_status.at(1).art_levels[4] == 2);
    assert(parsed.driver_status.at(1).wp.at(1) == 640);
    assert(!parsed.driver_status.at(1).arts.contains(33));
    bytes.resize(Extent);
    const Slots dlc{690,691,692};
    std::memcpy(bytes.data() + table(1,33), dlc.data(), 12);
    bytes[level(1,690)] = 3;
    assert(xc2::codex::parse_base_progress(bytes.data(), bytes.size(), parsed, xc2::codex::ProgressSource::Live));
    assert(parsed.driver_status.at(1).arts.at(33) == dlc && parsed.driver_status.at(1).art_levels[690] == 3);
    auto &pref = parsed.blade_status.at(1001).preferences;
    assert(pref.categories[0] == 12 && pref.categories[1] == 23);
    assert(pref.items[0] == 40022 && pref.items[1] == 40033);

    // Formation is asynchronous. Guard against stale snapshots, reject re-entry,
    // and keep tracking until retirement even with the drawer closed.
    using F = xc2::formation::Result;
    using namespace xc2::codex;
    status_active(true);
    tick();
    const auto party_off = kBaseOffPartyVanguard;
    auto put = [&](size_t off, uint16_t n) { std::memcpy(base+off, &n, 2); };
    put(kBaseOffScenarioFlag, 4000);
    std::memset(base+party_off, 0, 0x4c);
    std::memset(base+kBaseOffBladeTable, 0, kBladeSlotCount*kBladeSlotStride);
    for (int j = 0; j < 2; ++j) {
        auto d = kBaseOffDrivers + j*kDriverStride;
        put(d+12, 1);
        put(d+14, j+1);
        put(d+16, 0);
        std::memset(base+d+18, 0, 10);
        put(d+18, 1001+j*3);
        auto record = kBaseOffBladeTable + 3*j*kBladeSlotStride;
        put(record, 1);
        put(record+2, 1);
        put(record+4, j+1);
        put(record+6, 1001+j*3);
        put(party_off+6*j, j+1);
        put(party_off+6*j+2, 1+2*j);
    }
    put(party_off+60, 3);
    put(party_off+64, 1);
    const xc2::formation::Plan plan{status_epoch(), read_party(base), 0, 1};
    assert(plan.valid() && plan.before.gear[2].bonded[0] == 1);
    put(kBaseOffBladeTable+4, 2);
    assert(!read_party(base).editable());
    put(kBaseOffBladeTable+4, 1);
    {
        // Restore one member swap then three Arts assignments. The ticket must retire
        // before the first assignment. A changed menu, visit or stale group stops the queue.
        using namespace xc2::party_presets;
        status_active(true,true);
        Slots begin{4,5,6}, end{7,6,4};
        std::memcpy(base+off,begin.data(),12);
        LiveProgressSnapshot live;
        assert(parse_base_progress(base,sizeof(data),live,ProgressSource::Live));
        auto target=capture(live,{},"Party");
        assert(target);
        std::swap(target->members[0],target->members[1]);
        target->leader_id=2;
        target->drivers.front().sets={{1,end}};
        xc2::guide::world::Index db;
        db.arts_by_weapon[{1,1}]={4,5,6,7};
        auto batch=plan_restore(*target,live,db,status_epoch(),false);
        assert(batch.ready() && batch.edits.size()==1 && batch.assignments.size()==3);
        const unsigned edits_before=native_changes;
        const auto wp_before=data[off/4+3];
        ok=false;
        assert(submit_restore(batch).result==F::NoBackup);
        ok=true;
        assert(submit_restore(batch).result==F::Pending);
        menu=true;
        tick();
        assert(restore_progress().result==F::MenuOpen && !submitted);
        menu=false;
        tick();
        assert(submit_restore(batch).result==F::Pending);
        put(kBaseOffScenarioFlag,4001);
        tick();
        assert(restore_progress().result==F::Mismatch && !submitted);
        put(kBaseOffScenarioFlag,4000);
        for (int attempt=0; attempt<3; ++attempt) {
            tick();
            assert(submit_restore(batch).result==F::Pending);
            assert(submit_restore(batch).result==F::Refused);
            tick();
            assert(bridge.tracking && submitted==unsigned(attempt+1));
            waiting=true;
            tick();
            assert(native_changes==edits_before);
            if (!attempt) status_active(false);
            put(party_off,2);
            put(party_off+6,1);
            put(party_off+64,2);
            waiting=false;
            tick();
            if (!attempt) {
                assert(!bridge.tracking && restore_progress().result==F::Refused);
                status_active(true,true);
            } else if (attempt==1) {
                assert(restore_progress().completed==1);
                data[off/4]=7;
                tick();
                assert(restore_progress().result==F::Mismatch && native_changes==edits_before);
                data[off/4]=4;
            } else {
                for (int i=0;i<4;++i) tick();
                assert(restore_progress().result==F::Applied && restore_progress().completed==4);
                assert(native_changes==edits_before+3 && !std::memcmp(base+off,end.data(),12));
                assert(data[off/4+3]==wp_before && base[level(1,4)]==2);
            }
            put(party_off,1);
            put(party_off+6,2);
            put(party_off+64,1);
        }
        // A stale spare must not strip the current accessory. Consumption has a distinct gate.
        tick();
        base[kBaseOffDrivers+0x55f]=3;
        word(12)=87u | (2u<<13) | (1u<<19);
        assert(parse_base_progress(base,sizeof(data),live,ProgressSource::Live));
        auto gear_target=capture(live,{},"gear").value();
        gear_target.equipment={{1,alvis::loadout::SlotKind::Accessory,0,87,0}};
        auto gear_batch=scoped_restore(gear_target,live,db,status_epoch(),false,{false,true});
        assert(gear_batch.ready() && gear_batch.gear.size()==1);
        assert(submit_restore(gear_batch).result==F::Pending);
        word(12)=0;
        tick();
        assert(restore_progress().result==F::Mismatch);
        assert(read_party(base)==live.roster);
        word(12)=87u | (2u<<13) | (1u<<19);
        assert(submit_restore(gear_batch).result==F::Pending);
        tick(); tick();
        assert(restore_progress().result==F::Applied && restore_progress().completed==1);
        put(slot+4,0);
        base[slot+6]=1;
        word(1)=stack(2,3);
        assert(parse_base_progress(base,sizeof(data),live,ProgressSource::Live));
        auto supplies=capture(live,{},"food").value();
        supplies.drivers[0].pouch[0]=40002;
        db.shops.pouch_items[40002]={};
        auto spend=consumables(supplies,live,db,status_epoch(),true,false);
        assert(spend.uses.size()==1);
        assert(submit_restore(spend).result==F::Refused && word(1)==stack(2,3));
        assert(submit_restore(spend,true).result==F::Pending);
        tick(); tick();
        assert(restore_progress().result==F::Applied && word(1)==stack(2,2));
        assert(submit_restore(spend,true).result==F::Pending);
        tick();
        assert(restore_progress().result==F::Mismatch && word(1)==stack(2,2));
        submitted=0;
        status_active(true);
        tick();
    }
    ok = false;
    assert(submit_formation(plan) == F::NoBackup);
    ok = true;
    assert(submit_formation(plan) == F::Pending);
    tick(false);
    assert(formation_result() == F::Refused && !submitted);
    tick();
    assert(submit_formation(plan) == F::Pending);
    put(kBaseOffDrivers+18, 1002);
    tick();
    assert(formation_result() == F::Refused && !submitted);
    put(kBaseOffDrivers+18, 1001);
    tick();
    assert(submit_formation(plan) == F::Pending);
    status_active(false);
    assert(formation_result() == F::Refused && !submitted);
    status_active(true);
    tick();
    assert(submit_formation(plan) == F::Pending);
    tick();
    assert(formation_result() == F::Pending && submitted == 1);
    tick();
    assert(formation_result() == F::Mismatch);
    tick();
    assert(submit_formation(plan) == F::Pending);
    waiting = true;
    tick();
    assert(submit_formation(plan) == F::Refused);
    status_active(false);
    put(party_off, 2);
    put(party_off+6, 1);
    put(party_off+64, 2);
    tick(false);
    assert(formation_result() == F::Pending && bridge.tracking);
    waiting = false;
    tick(false);
    assert(formation_result() == F::Applied && !bridge.tracking && submitted == 2);

    status_active(true);
    tick();
    base[kBaseOffBookSeenBits + 0x8a00/8] |= 1;
    const auto second = kBaseOffDrivers + kDriverStride;
    const auto extra = kBaseOffBladeTable + 111*kBladeSlotStride;
    put(second+22, 1105);
    put(extra, 1);
    put(extra+2, 2);
    put(extra+4, 2);
    put(extra+6, 1105);
    put(0x109940, 0);
    using xc2::formation::Change;
    const xc2::formation::Plan lead{status_epoch(),read_party(base),0,2,Change::LeadBlade,2};
    assert(submit_formation(lead) == F::Pending);
    put(0x109940, 1);
    put(0x1098c8, 1105);
    tick();
    assert(formation_result() == F::Refused && submitted == 2);
    put(0x109940, 0);
    tick();
    assert(submit_formation(lead) == F::Pending);
    tick();
    put(second+16, 2);
    tick();
    assert(formation_result() == F::Applied && submitted == 3);
    tick();
    const xc2::formation::Plan swap{status_epoch(),read_party(base),0,2,Change::SwapBlades,2};
    assert(submit_formation(swap) == F::Pending);
    tick();
    put(second+18, 1105);
    put(second+22, 1004);
    put(second+16, 0);
    tick();
    assert(formation_result() == F::Applied && submitted == 4);
    const auto elma = kBaseOffBladeTable + 117*kBladeSlotStride;
    put(elma, 1);
    put(elma+6, 1111);
    tick();
    const xc2::formation::Plan fill{status_epoch(), read_party(base), 3, 1, Change::EngageLead, 2, 1111};
    assert(submit_formation(fill) == F::Pending);
    put(elma+0x89e, 1);
    tick();
    assert(formation_result() == F::Refused && submitted == 4);
    put(elma+0x89e, 0);
    tick();
    assert(submit_formation(fill) == F::Pending);
    tick();
    put(elma+2, 2);
    put(elma+4, 2);
    put(second+20, 1111);
    put(second+16, 1);
    tick();
    assert(formation_result() == F::Applied && submitted == 5);
    tick();
    const xc2::formation::Plan drop{status_epoch(), read_party(base), 1, 1, Change::Remove, 2};
    menu = true;
    tick();
    const int previous_backups = backups;
    assert(formation_menu_open() && submit_formation(drop) == F::MenuOpen);
    assert(backups == previous_backups && submitted == 5);
    menu = false;
    tick();
    assert(submit_formation(drop) == F::Pending);
    menu = true; // menu opened between confirmation and the next game update
    tick();
    assert(formation_result() == F::MenuOpen && submitted == 5);
    menu = false;
    tick();
    assert(submit_formation(drop) == F::Pending);
    tick();
    put(second+20, 0);
    put(second+16, 2);
    put(elma+4, 0);
    tick();
    assert(formation_result() == F::Mismatch && submitted == 6); // stale free bond
    tick();
    put(elma+2, 0);
    const xc2::formation::Plan again{status_epoch(), read_party(base), 2, 0, Change::LeadBlade, 2};
    assert(submit_formation(again) == F::Pending);
    tick();
    put(second+16, 0);
    drift = 100.f;
    tick();
    assert(formation_result() == F::PositionUnverified && submitted == 7);
    drift = 0;
    tick();
    const xc2::formation::Plan refill{status_epoch(),read_party(base),3,1,Change::EngageLead,2,1111};
    assert(submit_formation(refill) == F::Pending);
    tick();
    put(second+20, 1111);
    put(second+16, 1);
    put(elma+2, 2);
    put(elma+4, 2);
    missing_actor = true;
    tick();
    assert(formation_result() == F::Pending && submitted == 8);
    missing_actor = false;
    tick();
    assert(formation_result() == F::Applied && submitted == 8);
    tick();
    assert(submit_formation(drop) == F::Pending);
    tick();
    put(second+20, 0);
    put(second+16, 2);
    put(elma+2, 0);
    put(elma+4, 0);
    tick();
    assert(formation_result() == F::Applied && submitted == 9);
    tick();
    const auto dromarch = kBaseOffBladeTable + 3*kBladeSlotStride;
    put(dromarch+2, 2);
    put(kBaseOffScenarioFlag, 7060);
    const xc2::formation::Plan guarded{status_epoch(),read_party(base),3,1,Change::Engage,1,1004};
    assert(guarded.check() == xc2::formation::Block::SourceLead);
    assert(submit_formation(guarded) == F::Refused && submitted == 9);
    put(second+16, 0);
    const xc2::formation::Plan loan{status_epoch(),read_party(base),3,1,Change::Engage,1,1004};
    assert(submit_formation(loan) == F::Pending);
    tick();
    tick();
    assert(formation_result() == F::Mismatch && !loan_writes);
    tick();
    assert(submit_formation(loan) == F::Pending);
    tick();
    put(second+22, 0);
    put(kBaseOffDrivers+20, 1004);
    put(dromarch+4, 1);
    missing_actor = true;
    tick();
    assert(formation_result() == F::Pending && loan_writes == 1);
    missing_actor = false;
    tick();
    assert(formation_result() == F::Applied && loan_writes == 1);
    tick();
    const xc2::formation::Plan reclaim{status_epoch(),read_party(base),3,2,Change::Engage,2,1004};
    assert(submit_formation(reclaim) == F::Pending);
    tick();
    put(second+22, 1004);
    put(kBaseOffDrivers+20, 0);
    put(dromarch+4, 2);
    put(dromarch+0x89e, 0);
    tick();
    assert(formation_result() == F::Applied && submitted == 12 && loan_writes == 1);
    tick();
    const auto nia = kBaseOffBladeTable + 10*kBladeSlotStride;
    put(nia+6,1011);
    put(nia+2,1);
    put(party_off,1);
    put(party_off+6,2);
    put(party_off+64,1);
    const xc2::formation::Plan identity{status_epoch(),read_party(base),0,0,Change::NiaBlade,2};
    assert(submit_formation(identity) == F::Pending);
    tick();
    waiting = true;
    tick();
    assert(formation_result() == F::Pending && submitted == 13);
    put(party_off+6,0);
    put(second+12,0);
    put(second+18,0);
    put(second+22,0);
    put(dromarch+4,0);
    put(extra+4,0);
    put(extra+2,0);
    put(nia,1);
    waiting = false;
    tick();
    assert(formation_result() == F::Applied && submitted == 13);
    status_active(false);

    mode[2] = 1;
    tick();
    assert(b.stock->empty());
    b.close();
}
