// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "alvis/editor.h"
#include "nxrt/cheats.h"
#include "saves/xc2_save_slots_logic.h"
#include "ui/xc2_codex_progress.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_sdf_widgets.h"
#include "xc2_game_state.h"
#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>

namespace xc2::logos {
inline constexpr ::alvis::Spec gold{::alvis::Title::XC2, ::alvis::Field::Currency, 999999999u};

inline bool supported_main(const std::string& file) {
    constexpr unsigned char expected[] = {0x8b,0xef,0x68,0xed,0x1e,0xeb,0xc2,0x4b,0xf7,0x27,
                                         0x80,0x40,0xe6,0x3b,0x83,0xf6,0xe4,0x17,0xe2,0xe2};
    std::ifstream in(saves::logic::u8_to_path(file), std::ios::binary);
    unsigned char id[sizeof expected]{};
    return in.seekg(0x40).read(reinterpret_cast<char*>(id), sizeof id) &&
           std::equal(std::begin(id), std::end(id), std::begin(expected));
}

using Clock = std::chrono::steady_clock;
using Rect = nxrt::gfx::RectF;
using ::alvis::Result;
using ui::tr;
enum class Gate { Unsupported, NoField, Busy, Cheats, Ready };
struct View {
    ::alvis::Sample live{gold,0,0,false};
    uint32_t chapter = 0, party = 0, chips = 0, pouch = 0;
    bool progress = false;
    saves::logic::SavePreview disk{};
    Gate gate = Gate::Unsupported;
    uint32_t target = 0;
    int digit = 5;
    ::alvis::Editor editor;
    Clock::time_point deadline{};
    bool backup_failed = false;
};
class Panel {
    std::mutex mu;
    View v;
    // Object identity is tracked only on the guest thread.
    uint64_t last_object = 0, last_visit = 0, generation = 0;
public:
    std::atomic<bool> active{false};
    std::atomic<bool> supported{false}; // set before the applet hook is installed
    std::atomic<bool> inventory_edits{false}; // session toggle: unlocks Logos editing inside Inventory tab

    struct Snapshot {
        ::alvis::Sample live{gold, 0, 0, false};
        uint32_t chapter = 0, party = 0, chips = 0, pouch = 0;
        bool progress = false;
        saves::logic::SavePreview disk{};
        Gate gate = Gate::Unsupported;
        uint32_t target = 0;
        int digit = 5;
        ::alvis::Result status = ::alvis::Result::Idle;
        bool has_plan = false;
        uint32_t plan_target = 0;
        bool plan_undo = false;
        bool has_inverse = false;
        bool backup_failed = false;
        double remaining_sec = 0.0;
    };

    Snapshot snapshot() {
        std::lock_guard lock(mu);
        Snapshot out{};
        out.live = v.live;
        out.chapter = v.chapter;
        out.party = v.party;
        out.chips = v.chips;
        out.pouch = v.pouch;
        out.progress = v.progress;
        out.disk = v.disk;
        out.gate = v.gate;
        out.target = v.target;
        out.digit = v.digit;
        out.status = v.editor.status();
        if (const auto& p = v.editor.plan()) {
            out.has_plan = true;
            out.plan_target = p->target;
            out.plan_undo = p->undo;
            const auto rem = std::chrono::duration<double>(v.deadline - Clock::now()).count();
            out.remaining_sec = rem > 0.0 ? rem : 0.0;
        }
        out.has_inverse = v.editor.inverse().has_value();
        out.backup_failed = v.backup_failed;
        return out;
    }

    void step_digit(int delta) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return;
        v.digit = ((v.digit + delta) % 9 + 9) % 9;
    }

    void set_digit(int d) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return;
        v.digit = std::clamp(d, 0, 8);
    }

    void set_target(uint32_t value) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return;
        v.target = (std::min)(gold.maximum, value);
        v.editor.cancel();
        v.backup_failed = false;
    }

    void add_target(int64_t delta) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return;
        const int64_t raw = static_cast<int64_t>(v.target) + delta;
        v.target = static_cast<uint32_t>(std::clamp<int64_t>(raw, 0, static_cast<int64_t>(gold.maximum)));
        v.editor.cancel();
        v.backup_failed = false;
    }

    void reset_target() {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return;
        v.target = (std::min)(gold.maximum, v.live.value);
        v.editor.cancel();
        v.backup_failed = false;
    }

    void adjust_digit(int delta) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable || !delta) return;
        uint32_t step = 1;
        for (int i = v.digit; i < 8; ++i) step *= 10;
        if (delta > 0) {
            v.target = (std::min)(gold.maximum, v.target + step);
        } else {
            v.target = v.target - (std::min)(step, v.target);
        }
        v.editor.cancel();
        v.backup_failed = false;
    }

    bool preview_edit(bool undo) {
        std::lock_guard lock(mu);
        if (!active || v.editor.plan() || v.editor.status() == Result::Pending || !v.live.writable) return false;
        const auto& inv = v.editor.inverse();
        if (undo && !inv) return false;
        const uint32_t desired = undo ? inv->target : v.target;
        if (v.editor.preview(v.live, desired, undo)) {
            v.backup_failed = false;
            v.deadline = Clock::now() + std::chrono::seconds(15);
            return true;
        }
        return false;
    }

    template <class Backup>
    bool confirm_edit(Backup backup) {
        std::unique_lock lock(mu);
        if (!active || !v.editor.plan() || v.editor.status() == Result::Pending) return false;
        if (Clock::now() > v.deadline) {
            v.editor.cancel();
            return false;
        }
        const bool undo = v.editor.plan()->undo;
        lock.unlock();
        const bool ok = undo || backup();
        lock.lock();
        if (!ok) {
            v.editor.cancel();
            v.backup_failed = true;
            return false;
        }
        if (v.editor.plan() && Clock::now() <= v.deadline) {
            v.editor.confirm();
            v.deadline = Clock::now() + std::chrono::seconds(1);
            return true;
        }
        return false;
    }

    void cancel_edit() {
        std::lock_guard lock(mu);
        v.editor.cancel();
    }

    void open(const saves::logic::SavePreview& disk) {
        std::lock_guard lock(mu);
        v = {};
        v.disk = disk;
        active.store(true);
    }
    void close() {
        std::lock_guard lock(mu);
        active.store(false);
        v = {};
    }
    // Called by the existing GameApplet chain only. No guest pointers reach the UI.
    void sample(uint64_t mb, uint64_t visit, uint64_t base, bool safe,
                const codex::LiveProgressSnapshot& progress) {
        std::lock_guard lock(mu);
        if (!active.load()) return;
        uint32_t value = 0, mode = 0;
        const auto obj = supported && visit && base ? game::deref_ptr(mb + 0xf26a78ull) : 0;
        const bool valid = obj && game::read_guest(obj + 8, mode) && mode == 0 &&
            !(base & 3u) && nxrt::mem::is_mapped(base, 0x10b000u) &&
            game::read_guest(base, value) && value <= gold.maximum;
        if (!valid) base = 0;
        if (base != last_object || visit != last_visit) ++generation;
        last_object = base;
        last_visit = visit;
        v.gate = !supported ? Gate::Unsupported : !valid ? Gate::NoField :
                 !safe ? Gate::Busy : nxrt::cheats::loaded_count() ? Gate::Cheats : Gate::Ready;
        v.progress = valid && progress.valid && progress.in_game && !progress.is_torna;
        if (v.progress) {
            v.chapter = progress.chapter;
            v.party = static_cast<uint32_t>(progress.active_party_drivers.size());
            v.chips = static_cast<uint32_t>(progress.owned_chips.size());
            v.pouch = static_cast<uint32_t>(progress.owned_pouch.size());
        }
        const auto epoch = valid ? generation : 0;
        if (epoch != v.live.epoch || value != v.live.value) v.target = value;
        v.live = {gold, epoch, value, v.gate == Gate::Ready};
        auto now = v.live;
        if (v.editor.plan() && Clock::now() > v.deadline) now.writable = false;
        v.editor.tick(now, [&](uint32_t before, uint32_t after) {
            auto& word = *reinterpret_cast<uint32_t*>(base);
            std::atomic_ref<uint32_t> balance(word);
            if (!balance.compare_exchange_strong(before, after)) return false;
            v.live.value = v.target = balance.load();
            return v.live.value == after;
        });
    }
    static Rect button(Rect r, int i) {
        return {r.x + r.w * (.04f + .155f * i), r.y + r.h * .66f, r.w * .145f, r.h * .095f};
    }
    static Rect inventory_toggle_button(Rect r) {
        return {r.x + r.w * .60f, r.y + r.h * .315f, r.w * .36f, r.h * .072f};
    }
    template<class Backup>
    bool input(const ui::HubInputEvent& e, Rect r, Backup backup) {
        std::unique_lock lock(mu);
        if (!active || v.editor.status() == Result::Pending) return false;
        int hit = -1;
        bool hit_inv_toggle = false;
        if (e.mouse_click && e.mouse_in_safe) {
            for (int i = 0; i < 6; ++i) {
                const auto b = button(r,i);
                if (e.mouse_x >= b.x && e.mouse_x < b.x+b.w && e.mouse_y >= b.y && e.mouse_y < b.y+b.h) hit = i;
            }
            const auto tb = inventory_toggle_button(r);
            if (e.mouse_x >= tb.x && e.mouse_x < tb.x + tb.w && e.mouse_y >= tb.y && e.mouse_y < tb.y + tb.h)
                hit_inv_toggle = true;
        }
        if (v.editor.plan()) {
            if (e.cancel || hit == 5) { v.editor.cancel(); return true; }
            if (e.confirm || hit == 4) {
                if (Clock::now() > v.deadline) { v.editor.cancel(); return true; }
                // Never hold the panel lock across disk I/O. Guest ticks keep
                // invalidating stale previews while the backup is running.
                const bool undo = v.editor.plan()->undo;
                lock.unlock();
                const bool ok = undo || backup();
                lock.lock();
                if (!ok) { v.editor.cancel(); v.backup_failed = true; }
                else if (v.editor.plan() && Clock::now() <= v.deadline) {
                    v.editor.confirm();
                    v.deadline = Clock::now() + std::chrono::seconds(1);
                }
            }
            return true;
        }
        if (hit_inv_toggle || e.action_y) {
            inventory_edits.store(!inventory_edits.load());
            return true;
        }
        if (!v.live.writable || e.cancel) return false;
        if (e.left || hit == 0) v.digit = (v.digit + 8) % 9;
        if (e.right || hit == 1) v.digit = (v.digit + 1) % 9;
        const bool plus = e.up || hit == 3 || e.mouse_wheel_y > 0;
        const bool minus = e.down || hit == 2 || e.mouse_wheel_y < 0;
        if (plus || minus) {
            uint32_t step = 1;
            for (int i = v.digit; i < 8; ++i) step *= 10;
            v.target = plus ? (std::min)(gold.maximum, v.target + step) :
                       v.target - (std::min)(step, v.target);
            v.editor.cancel();
            v.backup_failed = false;
        }
        const bool undo = e.action_x || hit == 5;
        const auto& inverse = v.editor.inverse();
        if ((undo && inverse) || e.confirm || hit == 4) {
            if (v.editor.preview(v.live, undo && inverse ? inverse->target : v.target, undo)) {
                v.backup_failed = false;
                v.deadline = Clock::now() + std::chrono::seconds(15);
            }
        }
        return true;
    }

    void draw(const nxrt::gfx::CanvasBuildCtx& c, Rect r, float alpha) {
        View s;
        { std::lock_guard lock(mu); s = v; }
        using namespace ui::sdf;
        const auto& plan = s.editor.plan();
        auto label_at = [&](float x, float y, float width, float size, uint32_t color, std::string text) {
            label(c,r.x+x*r.w,r.y+y*r.h,size,color,std::move(text),width*r.w);
        };
        auto number = [](uint32_t n) { return std::to_string(n); };
        for (int i = 0; i < 2; ++i) {
            const float x = .04f + i*.47f;
            flat_panel(c,{r.x+x*r.w,r.y+.025f*r.h,.45f*r.w,.265f*r.h},alpha);
            const bool valid = i ? s.disk.base_header_valid : s.live.epoch != 0;
            label_at(x+.018f,.05f,.41f,17,kCyan,i ? tr("本篇存档 · 打开时","BASE SAVE / AT OPEN") : tr("本篇 · 实时","BASE GAME / LIVE"));
            label_at(x+.018f,.108f,.41f,30,kWhite,valid ? number(i ? s.disk.gold : s.live.value)+" G" : "--");
            std::string info = "--";
            if (i && valid) info = tr("章节 ","Chapter ") + number(s.disk.chapter) + "   /   Lv. " + number(s.disk.lead_level);
            if (!i && s.progress) info = tr("章节 ","Chapter ") + number(s.chapter) + tr("    队员 ","    Party ") + number(s.party)
                + tr("    晶片种类 ","    Chips ") + number(s.chips) + tr("    收纳包种类 ","    Pouch ") + number(s.pouch);
            label_at(x+.018f,.212f,.41f,16,kDim,info);
        }
        label_at(.04f,.34f,.54f,19,kGold,plan && plan->undo ? tr("LOGOS   /   撤销金额","LOGOS   /   RESTORE BALANCE") :
                 tr("LOGOS   /   目标金额","LOGOS   /   TARGET BALANCE"));
        const bool inv_on = inventory_edits.load();
        pill_button(c, inventory_toggle_button(r),
                    inv_on ? tr("物品修改：已开启 [Y]", "Item edits: ON [Y]")
                           : tr("物品修改：只读 [Y]", "Item edits: OFF [Y]"),
                    inv_on, alpha, 15);
        const auto digits = number(1000000000u + (plan ? plan->target : s.target)).substr(1);
        for (int i = 0; i < 9; ++i)
            pill_button(c,{r.x+r.w*(.04f+i*.103f),r.y+r.h*.41f,r.w*.094f,r.h*.12f},
                        digits.substr(i,1),!plan && i==s.digit,alpha,26);
        const char* msg = tr("调整金额后预览修改","Adjust the balance to preview a change");
        switch (s.editor.status()) {
        case Result::Confirm: msg = tr("请再次确认。15 秒内有效。","Confirm again within 15 seconds."); break;
        case Result::Pending: msg = tr("等待游戏更新","Waiting for game update"); break;
        case Result::Applied: msg = tr("已修改实时金额","Live balance updated"); break;
        case Result::Restored: msg = tr("已撤销实时修改","Live change undone"); break;
        case Result::Expired: msg = tr("状态已变化或超时，请重新预览","State changed or timed out. Preview again."); break;
        case Result::Failed: msg = tr("写入或回读失败，请核对余额","Update or verification failed. Check balance."); break;
        default: break;
        }
        if (s.backup_failed) msg = tr("备份失败，修改已取消","Backup failed. Change cancelled.");
        if (s.gate == Gate::Unsupported) msg = tr("需要受支持的 3.0.1 版本","Requires supported 3.0.1 build");
        if (s.gate == Gate::NoField) msg = tr("请进入本篇自由探索","Enter the base game field");
        if (s.gate == Gate::Busy) msg = tr("战斗、事件、传送或存读档期间只读","Read only during battle, events, travel or save/load");
        if (s.gate == Gate::Cheats) msg = tr("请先关闭运行时金手指，避免重复写入","Disable runtime cheats to avoid conflicting writes");
        label_at(.04f,.565f,.92f,18,s.live.writable ? kWhite : kAmber,msg);
        const char* names[] = {tr("左移","Left"),tr("右移","Right"),"-","+",plan ? tr("确认","Confirm") : tr("预览","Preview"),
                               plan ? tr("取消","Cancel") : tr("撤销","Undo")};
        for (int i=0;i<6;++i) {
            const bool enabled = s.live.writable && (plan ? i>=4 : i!=5 || s.editor.inverse().has_value());
            pill_button(c,button(r,i),names[i],enabled && i==4,enabled ? alpha : alpha*.35f,17);
        }
        label_at(.04f,.81f,.92f,17,kAmber,tr("修改前备份磁盘存档。自动保存可能记录修改，备份不含未保存的游戏进度。",
            "Backs up the disk save before applying. Autosave may persist edits. Unsaved play is not backed up."));
        label_at(.04f,.88f,.92f,16,kDim,tr("仅可在本页撤销上一次修改。余额变化、切图或离开本页后失效。",
            "Undo only the last edit on this tab. Spending, changing areas or leaving the tab clears undo."));
    }
};
inline Panel panel;
} // namespace xc2::logos
