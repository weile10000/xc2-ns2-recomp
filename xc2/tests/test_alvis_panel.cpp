// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic guest and presenter. No game, save files, renderer or Vulkan device.
#include "alvis/xc2_panel.h"
#include <cassert>
#include <vector>

static std::vector<std::string> labels;
void nxrt::gfx::CanvasBuildCtx::emit_sdf(const SdfDrawParams& p, uint64_t) const {
    assert(p.x >= 0 && p.y >= 0 && p.x+p.w <= 932 && p.y+p.h <= 540);
}
void nxrt::gfx::CanvasBuildCtx::text(float x, float y, float size, uint32_t, const char* line) const {
    assert(x >= 0 && y >= 0 && x < 932 && y+size <= 540);
    labels.emplace_back(line);
}
void nxrt::gfx::CanvasBuildCtx::measure_text(float size, const char* str, float* w, float* h) const {
    *w = 0;
    for (; *str; ++str) {
        const auto ch = static_cast<unsigned char>(*str);
        if (ch < 128) *w += size*.52f;
        else if (ch >= 192) *w += size;
    }
    *h = size;
}

static uint32_t mode[3]{};
static uint64_t mode_ptr = reinterpret_cast<uint64_t>(mode);
static uint32_t wallet[0x10b000 / 4]{};
static size_t cheats = 0;
size_t nxrt::cheats::loaded_count() { return ::cheats; }
bool nxrt::mem::is_mapped(uint64_t p, uint64_t n) {
    return (p == reinterpret_cast<uint64_t>(&mode_ptr) && n == 8) ||
           (p == reinterpret_cast<uint64_t>(&mode[2]) && n == 4) ||
           (p == reinterpret_cast<uint64_t>(wallet) && n <= sizeof wallet);
}

int main() {
    using namespace xc2;
    logos::Panel p;
    uint64_t visit = 1;
    auto tick = [&](bool safe=true) {
        p.sample(reinterpret_cast<uint64_t>(&mode_ptr)-0xf26a78ull, visit,
                 reinterpret_cast<uint64_t>(wallet), safe, {});
    };
    int backups = 0;
    bool ok = true;
    auto send = [&](ui::HubInputEvent e) {
        p.input(e, {0,0,1200,600}, [&] { ++backups; tick(); return ok; });
    };
    auto confirm = [&] { send({.confirm=true}); };
    auto propose = [&] { send({.up=true}); confirm(); };
    auto apply = [&] { propose(); confirm(); tick(); };
    wallet[0] = 50;
    wallet[1] = 123;
    p.open({});
    tick(); apply(); // unsupported build
    p.supported = true;
    mode[2] = 2; tick(); apply(); // unknown mode rejected
    mode[2] = 0; cheats = 1; tick(); apply();
    cheats = 0; tick(false); apply();
    assert(!backups && wallet[0] == 50);
    // Torna mode (mode[2] == 1) edits and undoes gold cleanly with rolling backup.
    mode[2] = 1; tick(); apply();
    assert(backups == 1 && wallet[0] > 50 && wallet[1] == 123);
    send({.action_x=true}); confirm(); tick();
    assert(wallet[0] == 50 && backups == 1);
    mode[2] = 0; backups = 0; tick();
    propose(); send({.cancel=true}); tick();
    assert(!backups && wallet[0] == 50);
    ok = false; apply();
    assert(backups == 1 && wallet[0] == 50);
    ok = true; propose(); confirm();
    assert(wallet[0] == 50);
    tick();
    const auto value = wallet[0];
    assert(value > 50 && wallet[1] == 123 && backups == 2);
    send({.action_x=true}); confirm(); tick();
    assert(wallet[0] == 50 && backups == 2);
    apply();
    const auto spent = --wallet[0];
    tick();
    send({.action_x=true}); confirm(); tick();
    assert(wallet[0] == spent);
    propose(); confirm(); ++visit; tick();
    assert(wallet[0] == spent);
    propose(); confirm(); tick(false); tick();
    assert(wallet[0] == spent);
    propose(); confirm(); p.close(); tick();
    assert(wallet[0] == spent);
    p.open({}); tick();
    auto click = [&](int index) {
        auto b = logos::Panel::button({0,0,1200,600},index);
        send({.mouse_in_safe=true,.mouse_x=b.x+1,.mouse_y=b.y+1,.mouse_click=true});
    };
    click(3); click(4); click(4); tick();
    assert(wallet[0] > spent && wallet[1] == 123);
    assert(!p.inventory_edits.load());
    send({.action_y=true});
    assert(p.inventory_edits.load());
    auto tb = logos::Panel::inventory_toggle_button({0,0,1200,600});
    send({.mouse_in_safe=true,.mouse_x=tb.x+1,.mouse_y=tb.y+1,.mouse_click=true});
    assert(!p.inventory_edits.load());
    for (auto lang : {ui::HubLanguage::Chinese, ui::HubLanguage::English}) {
        ui::hub_language.store(lang);
        labels.clear();
        p.draw({}, {0,0,932,540}, 1);
        assert(std::find(labels.begin(), labels.end(), std::to_string(wallet[0])+" G") != labels.end());
        assert(labels.size() >= 24);
    }
}
