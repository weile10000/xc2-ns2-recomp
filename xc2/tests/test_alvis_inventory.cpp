// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the actual panel, backed by a synthetic item box and mock native calls.
#include "alvis/xc2_inventory.cpp"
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
static uint32_t data[extent / 4 + 1]{};
static auto base = reinterpret_cast<uint8_t *>(data);
bool nxrt::mem::is_mapped(uint64_t p, uint64_t) {
    return p == uint64_t(&object) || p == uint64_t(&mode[2]) || p == uint64_t(base);
}
constexpr uint32_t stack(unsigned id, unsigned count) {
    return id | (10u << 13) | (count << 19);
}
static uint32_t &word(unsigned i) {
    return data[xc2::codex::kBaseOffItemBox / 4 + i * 3];
}
static uint64_t mb = uint64_t(&object) - 0xf26a78ull;
void nxrt::dispatch_call(Ctx *c, uint64_t fn) {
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
    mode[2] = 1;
    tick();
    assert(b.stock->empty());
    b.close();
}
