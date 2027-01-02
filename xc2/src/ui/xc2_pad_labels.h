// SPDX-License-Identifier: GPL-3.0-or-later
// Lightweight controller-style button labels for QuickHub & Alvis UI hints.
// Matches xc2::prompts::active_prompt_style() (0=Switch, 1=Xbox, 2=PlayStation, 3=Keyboard).
// Zero Guest or Vulkan dependencies (safe for host unit tests).
#pragma once

#include <cstdint>

namespace xc2::ui {

enum class PadLabelStyle : uint8_t {
    Switch = 0,
    Xbox = 1,
    PlayStation = 2,
    Keyboard = 3,
};

struct PadLabels {
    const char* confirm;
    const char* cancel;
    const char* x;
    const char* y;
    const char* l;
    const char* r;
    const char* lr;
    const char* zl;
    const char* zr;
    const char* zlzr;
    const char* l3;
    const char* r3;
    const char* minus;
};

inline const PadLabels& pad_labels(PadLabelStyle style) {
    static constexpr PadLabels kSwitch{
        "A", "B", "X", "Y", "L", "R", "L/R", "ZL", "ZR", "ZL/ZR", "L3", "R3", "-",
    };
    static constexpr PadLabels kXbox{
        "A", "B", "X", "Y", "LB", "RB", "LB/RB", "LT", "RT", "LT/RT", "LS", "RS", "View",
    };
    static constexpr PadLabels kPlayStation{
        "×", "○", "□", "△", "L1", "R1", "L1/R1", "L2", "R2", "L2/R2", "L3", "R3", "Share",
    };
    static constexpr PadLabels kKeyboard{
        "Enter", "Esc", "N", "Del", "Q", "E", "Q/E", "Wheel-", "Wheel+", "Wheel", "H", "R", "L",
    };
    switch (style) {
        case PadLabelStyle::Xbox:        return kXbox;
        case PadLabelStyle::PlayStation: return kPlayStation;
        case PadLabelStyle::Keyboard:    return kKeyboard;
        case PadLabelStyle::Switch:
        default:                         return kSwitch;
    }
}

inline PadLabelStyle pad_label_style_from_int(int v) {
    if (v >= 0 && v <= 3) return static_cast<PadLabelStyle>(v);
    return PadLabelStyle::Switch;
}

}  // namespace xc2::ui
