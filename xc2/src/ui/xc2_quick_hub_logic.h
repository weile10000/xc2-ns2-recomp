// SPDX-License-Identifier: GPL-3.0-or-later
// Pure host-testable logic for ConduitRT Quick Hub (navigation, repeat, scroll, 21:9 hit-testing, Toast queue).
// Zero Guest or Vulkan dependencies.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xc2::ui::logic {

struct Rect2D {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
};

inline bool point_in_rect(float px, float py, const Rect2D& r) {
    return r.w > 0.f && r.h > 0.f && px >= r.x && px <= (r.x + r.w) && py >= r.y && py <= (r.y + r.h);
}

// Converts normalized window client coordinates [0..1] into canvas pixels and rejects clicks outside
// the centered 16:9 safe zone (e.g. 21:9/32:9 letterbox margins).
inline bool map_mouse_in_safe_rect(float nx, float ny, float vp_w, float vp_h, const Rect2D& safe_rect,
                                   float* out_x, float* out_y) {
    if (nx < 0.f || nx > 1.f || ny < 0.f || ny > 1.f || vp_w <= 0.f || vp_h <= 0.f) return false;
    const float px = nx * vp_w;
    const float py = ny * vp_h;
    if (!point_in_rect(px, py, safe_rect)) return false;
    if (out_x) *out_x = px;
    if (out_y) *out_y = py;
    return true;
}

// Wraps an index into [0, count) safely.
inline int wrap_index(int idx, int count) {
    if (count <= 0) return 0;
    int m = idx % count;
    if (m < 0) m += count;
    return m;
}

// Keeps `selected` visible inside a scrolling viewport of `visible_rows` items.
inline int adjust_scroll_offset(int selected, int current_offset, int visible_rows, int total_rows) {
    if (total_rows <= 0 || visible_rows <= 0 || total_rows <= visible_rows) return 0;
    int off = std::clamp(current_offset, 0, total_rows - visible_rows);
    int sel = std::clamp(selected, 0, total_rows - 1);
    if (sel < off) off = sel;
    if (sel >= off + visible_rows) off = sel - visible_rows + 1;
    return std::clamp(off, 0, total_rows - visible_rows);
}

// Hysteresis + key-repeat helper for D-Pad / Keyboard / Left-Stick navigation.
struct DirectionalRepeater {
    static constexpr float kInitialDelay = 0.34f;
    static constexpr float kRepeatPeriod = 0.095f;

    bool held = false;
    float hold_time = 0.f;
    float repeat_acc = 0.f;

    bool update(bool down_now, float dt_sec) {
        if (!down_now) {
            held = false;
            hold_time = 0.f;
            repeat_acc = 0.f;
            return false;
        }
        if (!held) {
            held = true;
            hold_time = 0.f;
            repeat_acc = 0.f;
            return true;  // immediate rising edge
        }
        const float dt = std::clamp(dt_sec, 0.f, 0.1f);
        hold_time += dt;
        if (hold_time < kInitialDelay) return false;
        repeat_acc += dt;
        if (repeat_acc >= kRepeatPeriod) {
            repeat_acc -= kRepeatPeriod;
            return true;
        }
        return false;
    }

    void reset() {
        held = false;
        hold_time = 0.f;
        repeat_acc = 0.f;
    }
};

// Stick axis hysteresis (-1, 0, +1) preventing chatter near deadzone boundaries.
struct StickAxisGate {
    static constexpr int16_t kEngage = 16384;
    static constexpr int16_t kRelease = 10000;
    int state = 0;

    int update(int16_t val) {
        if (state == 0) {
            if (val >= kEngage) state = 1;
            else if (val <= -kEngage) state = -1;
        } else if (state > 0) {
            if (val < kRelease) state = (val <= -kEngage) ? -1 : 0;
        } else {
            if (val > -kRelease) state = (val >= kEngage) ? 1 : 0;
        }
        return state;
    }

    void reset() { state = 0; }
};

struct ToastItem {
    uint64_t id = 0;
    std::string title;
    std::string subtitle;
    uint32_t accent_rgba = 0x62E2F5FFu;
    int32_t face_cell = -1;  // optional cell index in /menu/image/face.wilay (-1 = none)
    float duration = 3.2f;
    float age = 0.f;

    float alpha() const {
        if (age <= 0.f || duration <= 0.f) return 0.f;
        constexpr float kFadeIn = 0.18f;
        constexpr float kFadeOut = 0.35f;
        float a = 1.f;
        if (age < kFadeIn) a = age / kFadeIn;
        const float rem = duration - age;
        if (rem < kFadeOut) a = (std::min)(a, (std::max)(0.f, rem / kFadeOut));
        return std::clamp(a, 0.f, 1.f);
    }

    float slide_t() const {
        constexpr float kSlide = 0.22f;
        const float u = std::clamp(age / kSlide, 0.f, 1.f);
        // Cubic ease-out
        const float inv = 1.f - u;
        return 1.f - inv * inv * inv;
    }
};

class ToastQueue {
public:
    static constexpr size_t kMaxVisible = 3;

    uint64_t push(std::string title, std::string subtitle, uint32_t accent_rgba = 0x62E2F5FFu,
                  float duration_sec = 3.2f, int32_t face_cell = -1) {
        ToastItem item;
        item.id = ++next_id_;
        item.title = std::move(title);
        item.subtitle = std::move(subtitle);
        item.accent_rgba = accent_rgba;
        item.duration = std::clamp(duration_sec, 0.8f, 12.0f);
        item.face_cell = face_cell;
        item.age = 0.001f;
        items_.push_back(std::move(item));
        while (items_.size() > kMaxVisible) {
            items_.erase(items_.begin());
        }
        return items_.back().id;
    }

    void tick(float dt_sec) {
        const float dt = std::clamp(dt_sec, 0.f, 0.1f);
        for (auto& it : items_) it.age += dt;
        items_.erase(std::remove_if(items_.begin(), items_.end(),
                                    [](const ToastItem& it) { return it.age >= it.duration; }),
                     items_.end());
    }

    void clear() { items_.clear(); }
    bool empty() const { return items_.empty(); }
    const std::vector<ToastItem>& items() const { return items_; }

private:
    uint64_t next_id_ = 0;
    std::vector<ToastItem> items_;
};

// Computes Quick Hub shell layout rectangles inside safe_rect (16:9 centered).
struct HubLayout {
    Rect2D panel;
    Rect2D header;
    Rect2D tab_bar;
    Rect2D body;
    Rect2D footer;
};

inline HubLayout compute_hub_layout(const Rect2D& safe_rect, float sc, float open_t, bool expanded = false) {
    HubLayout L{};
    float w = 0.f;
    float h = 0.f;
    if (expanded) {
        const float margin_x = 18.f * sc;
        const float margin_y = 14.f * sc;
        w = (std::max)(320.f * sc, safe_rect.w - margin_x * 2.f);
        h = (std::max)(240.f * sc, safe_rect.h - margin_y * 2.f);
    } else {
        const float margin_x = 40.f * sc;
        const float margin_y = 36.f * sc;
        w = (std::min)(safe_rect.w - margin_x * 2.f, 980.f * sc);
        h = (std::min)(safe_rect.h - margin_y * 2.f, 700.f * sc);
    }
    const float slide = (1.f - open_t) * 24.f * sc;
    L.panel = {
        safe_rect.x + (safe_rect.w - w) * 0.5f,
        safe_rect.y + (safe_rect.h - h) * 0.5f + slide,
        w,
        h,
    };
    const float pad = 24.f * sc;
    const float inner_x = L.panel.x + pad;
    const float inner_w = L.panel.w - 2.f * pad;
    L.header = {inner_x, L.panel.y + 18.f * sc, inner_w, 38.f * sc};
    L.tab_bar = {inner_x, L.header.y + L.header.h + 8.f * sc, inner_w, 34.f * sc};
    L.footer = {inner_x, L.panel.y + L.panel.h - 36.f * sc, inner_w, 22.f * sc};
    const float body_y = L.tab_bar.y + L.tab_bar.h + 16.f * sc;
    const float body_h = (std::max)(80.f * sc, L.footer.y - body_y - 10.f * sc);
    L.body = {inner_x, body_y, inner_w, body_h};
    return L;
}

inline constexpr std::array<float, 3> kHubTextScales = {1.00f, 1.15f, 1.30f};

inline float clamp_hub_text_scale(float s) {
    if (!std::isfinite(s) || s <= 0.f) return 1.00f;
    return std::clamp(s, 0.85f, 1.40f);
}

inline float next_hub_text_scale(float cur) {
    const float c = clamp_hub_text_scale(cur);
    for (float preset : kHubTextScales) {
        if (preset > c + 0.02f) return preset;
    }
    return kHubTextScales.front();
}

inline int hub_text_scale_percent(float s) {
    return static_cast<int>(std::lround(clamp_hub_text_scale(s) * 100.f));
}

inline Rect2D language_button(const Rect2D& bar, bool english, float sc) {
    return {bar.x + bar.w - (english ? 66.f : 136.f) * sc, bar.y, 66.f * sc, bar.h};
}

// Right-aligned global F2/Alvis font-size toggle placed cleanly before "[G / R3] 中文 EN".
inline Rect2D font_scale_button(const Rect2D& bar, float sc) {
    return {bar.x + bar.w - 294.f * sc, bar.y, 84.f * sc, bar.h};
}

// Right-aligned Standard/Fullscreen-Expand toggle placed cleanly to the left of the font-size toggle.
inline Rect2D expand_button(const Rect2D& bar, float sc) {
    return {bar.x + bar.w - 376.f * sc, bar.y, 74.f * sc, bar.h};
}

inline Rect2D compute_tab_rect(const Rect2D& tab_bar, int idx, int count, float sc) {
    if (count <= 0 || idx < 0 || idx >= count) return {};
    const float gap = 8.f * sc;
    const float max_tab_w = 210.f * sc;
    // Reserve right-hand controls ("[展开/还原]" + "[字 100%]" + "[G / R3]" + "中文" + "EN") so tabs never overlap them.
    const float right_reserve = 388.f * sc;
    const float usable_w = (std::max)(80.f * sc, tab_bar.w - right_reserve);
    const float avail = usable_w - gap * static_cast<float>(count - 1);
    const float tab_w = (std::min)(max_tab_w, (std::max)(72.f * sc, avail / static_cast<float>(count)));
    return {tab_bar.x + static_cast<float>(idx) * (tab_w + gap), tab_bar.y, tab_w, tab_bar.h};
}

}  // namespace xc2::ui::logic
