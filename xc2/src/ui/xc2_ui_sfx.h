// SPDX-License-Identifier: GPL-3.0-or-later
// Official XC2 UI Sound Effects bridge (Retail 3.0.1):
//   - Dispatches native Menu SE IDs from MNU_SoundSe (BDAT table 399 -> system.pck "common" bank)
//     via retail 3.0.1 f_710052d7c0(uint32_t se_id) on the guest thread inside GameApplet::update.
//   - Automatically respects XC2's in-game SFX volume slider, master volume, mute & audio device,
//     with zero extra host audio handles or custom ADPCM decoding.
//   - Lock-free coalescing & priority queue: higher-priority cues (Error/Equip/Confirm/Cancel)
//     override rapid Cursor ticks in the same frame, and Cursor is debounced to stay crisp.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

#include "nxrt/abi.h"
#include "nxrt/dispatch.h"

namespace xc2::ui::sfx {

// Verified Retail 3.0.1 MNU_SoundSe row IDs (from 0x52d7c0..0x52db80 disassembly):
enum class Cue : uint8_t {
    None    = 0,
    Confirm = 1,   // 0x52d870 -> common001_play (Decide / Confirm)
    Cursor  = 2,   // 0x52d970 -> common002_play (Cursor Move / Select)
    Tab     = 5,   // 0x52da50 -> common005_play (Tab / Page / Category Switch)
    Cancel  = 6,   // 0x52d9e0 -> common006_play (Cancel / Back)
    Error   = 7,   // 0x52d8e0(2) -> common007_play (Blocked / Error Buzzer)
    Open    = 11,  // 0x52dac0 -> common011_play (Menu / Hub Open)
    Close   = 12,  // 0x52db30 -> common014_play (Menu / Hub Close)
    Equip   = 16,  // 0x52d7c0(16) -> common016_play (Apply / Equip / Commit)
};

namespace detail {

constexpr uint64_t kRvaPlayMenuSe = 0x52d7c0ull;  // playMenuSe(uint32_t mnu_sound_se_id)

inline int cue_priority(Cue c) {
    switch (c) {
        case Cue::Cursor:  return 1;
        case Cue::Tab:     return 2;
        case Cue::Cancel:  return 3;
        case Cue::Confirm: return 4;
        case Cue::Equip:   return 5;
        case Cue::Open:    return 5;
        case Cue::Close:   return 5;
        case Cue::Error:   return 6;
        default:           return 0;
    }
}

struct State {
    std::atomic<uint8_t> pending{0};
    std::atomic<int64_t> last_cursor_ms{0};
    std::atomic<int64_t> last_any_ms{0};
};

inline State& state() {
    static State s;
    return s;
}

inline int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace detail

// Thread-safe, lock-free UI sound request (safe to call from Present / Input / UI threads).
inline void play(Cue cue) {
    if (cue == Cue::None) return;
    auto& s = detail::state();
    const int64_t now = detail::now_ms();
    if (cue == Cue::Cursor) {
        const int64_t prev = s.last_cursor_ms.load(std::memory_order_relaxed);
        if (now - prev < 45) return;
        s.last_cursor_ms.store(now, std::memory_order_relaxed);
    } else {
        const int64_t prev = s.last_any_ms.load(std::memory_order_relaxed);
        if (now - prev < 25) {
            const Cue cur = static_cast<Cue>(s.pending.load(std::memory_order_relaxed));
            if (detail::cue_priority(cue) <= detail::cue_priority(cur)) return;
        }
        s.last_any_ms.store(now, std::memory_order_relaxed);
    }

    uint8_t cur_raw = s.pending.load(std::memory_order_relaxed);
    for (;;) {
        const Cue cur = static_cast<Cue>(cur_raw);
        if (cur != Cue::None && detail::cue_priority(cue) < detail::cue_priority(cur)) {
            return;
        }
        if (s.pending.compare_exchange_weak(cur_raw, static_cast<uint8_t>(cue),
                                            std::memory_order_release, std::memory_order_relaxed)) {
            return;
        }
    }
}

// Guest-thread-only flush (called once per frame from GameApplet::update).
inline void flush_guest(::Ctx* c, uint64_t main_base) {
    if (!c || !main_base) return;
    const uint8_t se_id = detail::state().pending.exchange(0u, std::memory_order_acq_rel);
    if (!se_id) return;
    const uint64_t addr = main_base + detail::kRvaPlayMenuSe;
    if (!nxrt::fn_lookup(addr)) return;
    const ::Ctx saved = *c;
    c->x[0] = static_cast<uint64_t>(se_id);
    nxrt::dispatch_call(c, addr);
    *c = saved;
}

}  // namespace xc2::ui::sfx
