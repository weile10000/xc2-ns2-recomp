// SPDX-License-Identifier: GPL-3.0-or-later
// Shared 3D StudioViewport interaction, decluttered controls, Voice Studio drawer,
// Pure View + Zero-HUD, and direct HUD-free PNG screenshot implementation.
#include "ui/xc2_studio_viewport.h"
#include "ui/xc2_codex_shared.h"
#include "ui/xc2_hub_language.h"
#include "ui/xc2_sdf_widgets.h"
#include "nxrt/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace xc2::ui {
namespace {

using Rect = nxrt::gfx::RectF;
using Canvas = nxrt::gfx::CanvasBuildCtx;

constexpr uint32_t kGold  = sdf::kGold;
constexpr uint32_t kCyan  = sdf::kCyan;
constexpr uint32_t kWhite = sdf::kWhite;
constexpr uint32_t kDim   = sdf::kDim;

studio::VoiceMood to_studio_mood(voice::VoiceMood m) {
    switch (m) {
    case voice::VoiceMood::Warm:   return studio::VoiceMood::Warm;
    case voice::VoiceMood::Fierce: return studio::VoiceMood::Fierce;
    case voice::VoiceMood::Shout:  return studio::VoiceMood::Shout;
    case voice::VoiceMood::Wince:  return studio::VoiceMood::Wince;
    case voice::VoiceMood::Neutral:
    default:                       return studio::VoiceMood::None;
    }
}

bool in_rect(const HubInputEvent& e, Rect a) {
    return e.mouse_in_safe && sdf::rect_contains(e.mouse_x, e.mouse_y, a);
}

bool clicked(const HubInputEvent& e, Rect a) {
    return e.mouse_click && in_rect(e, a);
}

}  // namespace

void StudioViewportController::acquire(Owner owner, bool default_anim_bar_expanded) {
    const auto res = session_.claim(owner, default_anim_bar_expanded);
    dragging_ = false;
    panning_ = false;
    // Always enforce subject_only ownership so AlvisShell transparency never leaks into FittingRoom or Codex.
    studio::set_subject_only(owner == Owner::AlvisShell);
    if (res.owner_changed) {
        if (res.should_stop_voice) stop_voice();
        voice_cached_speaker_ = 0;
        voice_cached_menu_ = {};
        cur_voices_ = {};
        voice_scroll_ = 0;
    }
}

void StudioViewportController::release(Owner owner) {
    if (!session_.release(owner)) return;
    dragging_ = false;
    panning_ = false;
    stop_voice();
    voice_cached_speaker_ = 0;
    voice_cached_menu_ = {};
    cur_voices_ = {};
    voice_scroll_ = 0;
    studio::set_subject_only(false);
    studio::set_active(false);
}

void StudioViewportController::set_pure_view(bool enabled) {
    session_.set_pure_view(enabled);
    dragging_ = false;
    panning_ = false;
}

void StudioViewportController::open_drawer(Drawer d) {
    session_.open_drawer(d);
    dragging_ = false;
    panning_ = false;
}

void StudioViewportController::toggle_drawer(Drawer d) {
    session_.toggle_drawer(d);
    dragging_ = false;
    panning_ = false;
}

void StudioViewportController::open_quick_fit_drawer() {
    open_drawer(Drawer::QuickFit);
}

void StudioViewportController::close_quick_fit_drawer() {
    if (session_.drawer == Drawer::QuickFit) {
        session_.close_drawers();
    }
    dragging_ = false;
    panning_ = false;
}

void StudioViewportController::stop_voice() {
    voice::player::stop();
    studio::set_voice_lip_sync(false, 0.f, studio::VoiceMood::None);
    voice_st_.playing = false;
    voice_st_.lip_envelope = 0.f;
    voice_st_.elapsed_sec = 0.f;
}

const voice::VoiceDatabase& StudioViewportController::active_voice_db(bool en) const {
    if (en) {
        return (voice::ui_language() == voice::VoiceUILang::En)
                   ? voice::database()
                   : voice::database_for_lang("en");
    }
    return (voice::ui_language() == voice::VoiceUILang::Zh)
               ? voice::database()
               : voice::database_for_lang("zh_hans");
}

void StudioViewportController::sync_voice(const StudioVoiceMeta& meta, bool owner_active) {
    voice_meta_ = meta;
    const bool en = hub_english();
    if (!owner_active || !meta.valid || meta.speaker_id == 0) {
        if (voice_st_.playing || voice_cached_speaker_ != 0) stop_voice();
        if (session_.drawer == Drawer::Voice) session_.close_drawers();
        voice_cached_speaker_ = 0;
        voice_cached_en_ = en;
        voice_cached_menu_ = {};
        cur_voices_ = {};
        voice_scroll_ = 0;
        return;
    }
    const bool speaker_changed = (meta.speaker_id != voice_cached_speaker_ || meta.menu_voices != voice_cached_menu_);
    const bool lang_changed = (en != voice_cached_en_);
    if (speaker_changed || lang_changed) {
        if (speaker_changed && voice_st_.playing && voice_st_.speaker_id != meta.speaker_id) {
            stop_voice();
        }
        voice_cached_speaker_ = meta.speaker_id;
        voice_cached_en_ = en;
        voice_cached_menu_ = meta.menu_voices;
        if (speaker_changed) voice_scroll_ = 0;
        const auto& db = active_voice_db(en);
        cur_voices_ = voice::curate_speaker_voices(meta.speaker_id, db.cues(), meta.menu_voices,
                                                   [](const std::string&) { return true; });
        if (cur_voices_.empty() && voice::player::has_any_pack()) {
            cur_voices_ = voice::build_pack_only_voices(meta.speaker_id, meta.menu_voices, en,
                                                        [](const std::string& ev) {
                                                            return voice::player::has_event(ev);
                                                        });
        }
        if (cur_voices_.empty() && session_.drawer == Drawer::Voice) {
            session_.close_drawers();
        }
        if (lang_changed && voice_st_.playing && voice_st_.speaker_id == meta.speaker_id) {
            std::string new_sub;
            if (const auto* cue = db.find_cue(voice_st_.event_name.c_str(), 0)) {
                new_sub = !cue->text_full.empty() ? cue->text_full : cue->text_compact;
            } else {
                for (const auto& ln : cur_voices_.all) {
                    if (ln.event_name == voice_st_.event_name) {
                        new_sub = ln.text;
                        break;
                    }
                }
            }
            voice::player::update_display_text(meta.speaker_name, new_sub);
            voice_st_ = voice::player::status();
        }
    }
}

bool StudioViewportController::voice_available() const {
    return voice_meta_.valid && voice_cached_speaker_ != 0 && !cur_voices_.empty();
}

void StudioViewportController::play_voice_line(const voice::CuratedVoiceLine& line) {
    if (!voice_meta_.valid || voice_meta_.speaker_id == 0) return;

    voice::player::ensure_indexed();
    voice::player::PlayRequest req{};
    req.event_name    = line.event_name;
    req.speaker_id    = voice_meta_.speaker_id;
    req.speaker_name  = voice_meta_.speaker_name;
    req.speaker_color = voice_meta_.speaker_color;
    req.subtitle      = line.text;
    req.duration_hint = line.duration_sec;
    req.mood          = line.mood;
    voice::player::play(req);
    voice_st_ = voice::player::status();
    studio::set_voice_lip_sync(voice_st_.playing, voice_st_.lip_envelope, to_studio_mood(voice_st_.mood));

    if (voice_pose_sync_ && line.pose_hint != voice::VoicePoseHint::None) {
        studio::AnimCategory target_cat = studio::AnimCategory::BattleIdle;
        switch (line.pose_hint) {
        case voice::VoicePoseHint::Special:    target_cat = studio::AnimCategory::Special; break;
        case voice::VoicePoseHint::Art:        target_cat = studio::AnimCategory::Art; break;
        case voice::VoicePoseHint::Hit:        target_cat = studio::AnimCategory::Hit; break;
        case voice::VoicePoseHint::BattleIdle:
        default:                               target_cat = studio::AnimCategory::BattleIdle; break;
        }
        const auto st_now = studio::status();
        if (st_now.has_model && (st_now.avail_cats & (1u << static_cast<uint8_t>(target_cat))) != 0) {
            studio::select_anim_category(target_cat);
            studio::set_anim_playing(true);
        }
    }
}

bool StudioViewportController::trigger_screenshot(const std::string& tag) {
    const auto st = studio::status();
    if (!st.has_model) {
        push_toast(tr("模型尚未就绪", "Model not ready"),
                   tr("请等待 3D 模型加载完成后再截图", "Wait for the 3D model to finish loading."));
        return false;
    }
    const std::time_t now = std::time(nullptr);
    std::tm tm_local{};
#ifdef _WIN32
    localtime_s(&tm_local, &now);
#else
    localtime_r(&now, &tm_local);
#endif
    const std::string fname = studio_logic::format_screenshot_filename(
        tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
        tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec, tag, ++shot_seq_);
    const auto full_path = guide::studio_screenshot_dir() / codex::u8_to_path(fname);
    const std::string full_u8 = codex::path_to_u8(full_path);
    if (!studio::request_screenshot(full_u8)) {
        push_toast(tr("截图正在写入中", "Screenshot in progress"),
                   tr("请稍候片刻再试", "Please wait for the current capture to finish."));
        return false;
    }
    return true;
}

void StudioViewportController::tick(Owner owner, float dt_sec, const StudioVoiceMeta& current_voice_meta) {
    studio::ScreenshotResult shot_res{};
    if (studio::take_screenshot_result(shot_res)) {
        std::string disp = shot_res.path;
        std::replace(disp.begin(), disp.end(), '\\', '/');
        if (shot_res.ok) {
            push_toast(tr("已保存纯享无 UI 截图 (PNG)", "Saved Clean Studio PNG"),
                       disp, kGold, 4.5f);
        } else {
            push_toast(tr("截图保存失败", "Screenshot save failed"),
                       disp, sdf::kCoral, 4.0f);
        }
    }

    if (!session_.is_owned_by(owner)) return;

    if (voice_cached_speaker_ != 0 && hub_english() != voice_cached_en_) {
        sync_voice(current_voice_meta, true);
    }
    voice::player::tick();
    voice_st_ = voice::player::status();
    studio::set_voice_lip_sync(voice_st_.playing, voice_st_.lip_envelope, to_studio_mood(voice_st_.mood));
    studio::tick(dt_sec);
    studio::pump_portraits();
}

StudioViewportController::ControlRects StudioViewportController::compute_rects(
    Rect vr, float s, bool has_facial, bool anim_playing, bool voice_avail,
    bool allow_fit, bool no_sub_banner) const {
    ControlRects r{};
    r.s_cached = s;

    // 1. Decluttered single-row top-right pills
    const float bh = 24.f * s;
    const float by = vr.y + 8.f * s;
    const float gap = 4.f * s;
    float rx = vr.x + vr.w - 8.f * s;
    auto push_right = [&](float w_dp) {
        const float w = w_dp * s;
        rx -= w;
        Rect out{rx, by, w, bh};
        rx -= gap;
        return out;
    };

    if (session_.pure_view) {
        r.btn_pure      = push_right(66.f);   // 退出 H
        r.btn_studio    = push_right(68.f);   // 影棚 ▾
        r.btn_pure_hud  = push_right(66.f);   // 净屏 U
        r.btn_pure_shot = push_right(66.f);   // 截屏 P
        if (voice_avail) r.btn_voice = push_right(66.f);
    } else {
        r.btn_pure    = push_right(66.f);     // 纯享 H
        r.btn_studio  = push_right(68.f);     // 影棚 ▾
        r.btn_framing = push_right(58.f);     // 全身 / 特写 (merged toggle)
        if (voice_avail) r.btn_voice = push_right(68.f);
        if (allow_fit)   r.btn_fit   = push_right(82.f);
    }

    // 2. Bottom .mot animation bar (expanded or collapsed chip)
    const float ah = 24.f * s;
    const float ay = vr.y + vr.h - ah - 7.f * s;
    r.anim_expand_pill = {vr.x + 10.f * s, ay, 82.f * s, ah};
    r.anim_bar = {vr.x + 8.f * s, ay, vr.w - 16.f * s, ah};
    {
        float x = r.anim_bar.x + 4.f * s;
        auto take = [&](float w_dp) {
            Rect out{x, ay + 1.f * s, w_dp * s, ah - 2.f * s};
            x += (w_dp + 3.f) * s;
            return out;
        };
        r.anim_play = take(28.f);
        if (studio_logic::show_frame_step_buttons(anim_playing)) {
            r.anim_step_b = take(30.f);
            r.anim_step_f = take(30.f);
        }
        r.anim_prev = take(22.f);
        const float collapse_w = 24.f * s;
        r.anim_collapse = {r.anim_bar.x + r.anim_bar.w - collapse_w - 4.f * s, ay + 1.f * s,
                           collapse_w, ah - 2.f * s};
        const float clip_w_dp = std::min(196.f, std::max(122.f, (vr.w / s) * 0.25f));
        r.anim_clip = take(clip_w_dp);
        r.anim_next = take(22.f);
        const float rem = std::max(140.f * s, (r.anim_collapse.x - 4.f * s) - x);
        const float cw = (rem - 12.f * s) / 5.f;
        for (int i = 0; i < 5; ++i) {
            r.anim_cat[static_cast<size_t>(i)] = {x + i * (cw + 3.f * s), ay + 1.f * s, cw, ah - 2.f * s};
        }
    }

    // 3. Floating subtitle bar (sits just above bottom animation bar / collapsed chip)
    const float sub_h = 48.f * s;
    const float bottom_anchor = session_.anim_bar_expanded ? r.anim_bar.y : (vr.y + vr.h - 10.f * s);
    const float sub_left = session_.anim_bar_expanded ? (vr.x + 10.f * s) : (r.anim_expand_pill.x + r.anim_expand_pill.w + 8.f * s);
    const float sub_w = std::max(240.f * s, (vr.x + vr.w - 10.f * s) - sub_left);
    r.voice_sub_bar = {sub_left, (session_.anim_bar_expanded ? bottom_anchor : r.anim_expand_pill.y + r.anim_expand_pill.h) - sub_h - (session_.anim_bar_expanded ? 6.f * s : 0.f),
                       sub_w, sub_h};
    r.voice_sub_stop = {r.voice_sub_bar.x + r.voice_sub_bar.w - 30.f * s, r.voice_sub_bar.y + 4.f * s, 24.f * s, 18.f * s};

    // 4. Collapsible [影棚 ▾] popover (anchored below top-right controls)
    {
        const float pw = std::min(296.f * s, vr.w * 0.46f);
        const float pad = 9.f * s;
        const float row_h = 24.f * s;
        const float rgap = 6.f * s;
        const int num_rows = has_facial ? 6 : 5;
        const float ph = pad * 2.f + num_rows * row_h + (num_rows - 1) * rgap + 18.f * s;
        const float px = vr.x + vr.w - pw - 8.f * s;
        const float py = by + bh + 6.f * s;
        r.studio_pop = {px, py, pw, ph};

        float cy = py + pad;
        const float iw = pw - pad * 2.f;

        // Row 1: Framing Full / Head / Reset
        const float w3 = (iw - 8.f * s) / 3.f;
        r.pop_full  = {px + pad, cy, w3, row_h};
        r.pop_head  = {px + pad + w3 + 4.f * s, cy, w3, row_h};
        r.pop_reset = {px + pad + 2.f * (w3 + 4.f * s), cy, w3, row_h};
        cy += row_h + rgap;

        // Row 2: Camera Mode (Studio / Confront / Resonance)
        for (int i = 0; i < 3; ++i) {
            r.pop_cam_mode[static_cast<size_t>(i)] = {px + pad + i * (w3 + 4.f * s), cy, w3, row_h};
        }
        cy += row_h + rgap;

        // Row 3: Root Lock / Follow + Anim Bar Show/Hide
        const float w2 = (iw - 4.f * s) / 2.f;
        r.pop_root_lock   = {px + pad, cy, w2, row_h};
        r.pop_anim_toggle = {px + pad + w2 + 4.f * s, cy, w2, row_h};
        cy += row_h + rgap;

        // Row 4 (optional): Micro-Expression selector
        if (has_facial) {
            r.pop_expr = {px + pad, cy, iw, row_h};
            cy += row_h + rgap;
        }

        // Row 5: Studio Theme selector
        r.pop_theme = {px + pad, cy, iw, row_h};
        cy += row_h + rgap;

        // Row 6: Clean PNG screenshot button + directory hint
        r.pop_shot = {px + pad, cy, iw, row_h};
        cy += row_h + 3.f * s;
        r.pop_path_hint = {px + pad, cy, iw, 15.f * s};
    }

    // 5. Voice Studio drawer (anchored below top-right controls)
    {
        const float dw = std::clamp(vr.w * 0.41f, 276.f * s, 360.f * s);
        const float dx = vr.x + vr.w - dw - 8.f * s;
        const float dy = by + bh + 6.f * s;
        const float bot = (voice_st_.playing ? r.voice_sub_bar.y : r.anim_bar.y) - 6.f * s;
        const float dh = std::max(120.f * s, bot - dy);
        r.voice_drawer = {dx, dy, dw, dh};

        const float pad = 7.f * s;
        const float r1y = dy + 6.f * s;
        const float r1h = 22.f * s;
        float tx = dx + pad;
        auto take_top = [&](float w_dp) {
            Rect rr{tx, r1y, w_dp * s, r1h};
            tx += (w_dp + 3.f) * s;
            return rr;
        };
        r.voice_lang_jp   = take_top(38.f);
        r.voice_lang_en   = take_top(38.f);
        r.voice_pose_sync = take_top(66.f);
        r.voice_close     = {dx + dw - pad - 22.f * s, r1y, 22.f * s, r1h};
        r.voice_stop      = {r.voice_close.x - 26.f * s - 3.f * s, r1y, 26.f * s, r1h};
        r.voice_vol_up    = {r.voice_stop.x - 20.f * s - 3.f * s, r1y, 20.f * s, r1h};
        r.voice_vol_down  = {r.voice_vol_up.x - 20.f * s - 2.f * s, r1y, 20.f * s, r1h};

        const float r2y = r1y + r1h + 5.f * s;
        const float r2h = 21.f * s;
        const float tw4 = (dw - 2.f * pad - 9.f * s) / 4.f;
        for (int i = 0; i < 4; ++i) {
            r.voice_tab[static_cast<size_t>(i)] = {dx + pad + i * (tw4 + 3.f * s), r2y, tw4, r2h};
        }

        const float banner_h = no_sub_banner ? 18.f * s : 0.f;
        const float ly = r2y + r2h + 6.f * s + banner_h;
        r.voice_list = {dx + pad, ly, dw - 2.f * pad, std::max(44.f * s, dy + dh - ly - 6.f * s)};
        r.voice_row_pitch = 44.f * s;
        r.voice_visible = std::max(1, static_cast<int>(r.voice_list.h / r.voice_row_pitch));
    }

    return r;
}

Rect StudioViewportController::quick_fit_drawer_rect(Rect vr, float s) const {
    const float fw = std::min(318.f * s, vr.w * 0.48f);
    const float fy = vr.y + 38.f * s;
    const float bot = vr.y + vr.h - 35.f * s;
    return {vr.x + vr.w - fw - 8.f * s, fy, fw, std::min(324.f * s, std::max(180.f * s, bot - fy))};
}

Rect StudioViewportController::quick_fit_button_rect(Rect vr, float s) const {
    const auto st = studio::status();
    const auto w = compute_rects(vr, s, st.has_facial, st.anim_playing, voice_available(), true,
                                 cur_voices_.subtitle_pack_missing);
    return w.btn_fit;
}

StudioViewportInputResult StudioViewportController::handle_input(
    Owner owner, const HubInputEvent& e, Rect vr, float s,
    bool studio_visible, const StudioViewportViewConfig& cfg) {
    StudioViewportInputResult res{};
    if (!session_.is_owned_by(owner)) return res;

    if (!studio_visible) {
        dragging_ = false;
        panning_ = false;
        session_.set_pure_view(false);
        return res;
    }

    if (vr.h > 10.f) {
        studio::set_viewport_aspect(vr.w / vr.h);
    }

    const auto st = studio::status();
    const bool voice_avail = voice_available();
    const bool allow_fit = cfg.allow_quick_fit && !session_.pure_view;
    const ControlRects w = compute_rects(vr, s, st.has_facial, st.anim_playing,
                                         voice_avail, allow_fit, cur_voices_.subtitle_pack_missing);

    // Cancel unwinds Zero-HUD -> active Studio/Voice drawer -> Pure View
    if (e.cancel && session_.drawer != Drawer::QuickFit) {
        if (session_.handle_cancel()) {
            res.consumed = true;
            res.handled_cancel = true;
            return res;
        }
    }

    // Screenshot hotkey [P] works everywhere (including Pure View & Zero-HUD!)
    if (e.take_screenshot) {
        trigger_screenshot(cfg.screenshot_tag);
        res.consumed = true;
        return res;
    }

    // Pure View toggle [H] / L3 tap
    if (e.toggle_pure_view) {
        session_.set_pure_view(!session_.pure_view);
        dragging_ = false;
        panning_ = false;
        res.consumed = true;
        return res;
    }

    // Zero-HUD toggle [U] inside Pure View
    if (session_.pure_view && e.toggle_hud_hide) {
        const bool next_hide = !session_.pure_hud_hidden;
        session_.set_pure_hud_hidden(next_hide);
        if (next_hide) {
            push_toast(tr("已进入无 UI 净屏", "Zero-HUD Pure Mode"),
                       tr("按 [P] 保存无 UI 截图 · 按 [U] 或 [Esc/B] 恢复界面",
                          "Press [P] for clean PNG · [U] or [Esc/B] to restore HUD"),
                       kCyan, 2.6f);
        }
        res.consumed = true;
        return res;
    }

    // In Zero-HUD mode, skip overlay button hit-tests so user has 100% unobstructed orbit/pan/zoom!
    const bool hud_visible = !(session_.pure_view && session_.pure_hud_hidden);

    if (hud_visible) {
        if (allow_fit && (e.action_y || clicked(e, w.btn_fit))) {
            res.open_quick_fit = true;
            res.consumed = true;
            return res;
        }
        if (clicked(e, w.btn_pure)) {
            session_.set_pure_view(!session_.pure_view);
            dragging_ = false;
            panning_ = false;
            res.consumed = true;
            return res;
        }
        if (session_.pure_view && clicked(e, w.btn_pure_hud)) {
            session_.set_pure_hud_hidden(true);
            push_toast(tr("已进入无 UI 净屏", "Zero-HUD Pure Mode"),
                       tr("按 [P] 保存无 UI 截图 · 按 [U] 或 [Esc/B] 恢复界面",
                          "Press [P] for clean PNG · [U] or [Esc/B] to restore HUD"),
                       kCyan, 2.6f);
            res.consumed = true;
            return res;
        }
        if (session_.pure_view && clicked(e, w.btn_pure_shot)) {
            trigger_screenshot(cfg.screenshot_tag);
            res.consumed = true;
            return res;
        }
        if (clicked(e, w.btn_studio)) {
            session_.toggle_drawer(Drawer::StudioSettings);
            dragging_ = false;
            panning_ = false;
            res.consumed = true;
            return res;
        }
        if (!session_.pure_view && clicked(e, w.btn_framing)) {
            const bool is_head = (st.camera_mode == studio::CameraMode::Studio &&
                                  st.preset == studio::CameraPreset::Head);
            studio::set_camera_mode(studio::CameraMode::Studio);
            studio::set_camera_preset(studio_logic::toggle_head_preset_target(is_head)
                                          ? studio::CameraPreset::Head
                                          : studio::CameraPreset::Full);
            res.consumed = true;
            return res;
        }
        if (voice_avail && (e.toggle_voice_drawer ||
                            (cfg.is_character && !session_.pure_view && cfg.allow_quick_fit && e.action_x) ||
                            clicked(e, w.btn_voice))) {
            session_.toggle_drawer(Drawer::Voice);
            if (session_.drawer == Drawer::Voice) {
                voice::player::ensure_indexed();
                voice_st_ = voice::player::status();
            }
            dragging_ = false;
            panning_ = false;
            res.consumed = true;
            return res;
        }
        if (voice_st_.playing && clicked(e, w.voice_sub_stop)) {
            stop_voice();
            res.consumed = true;
            return res;
        }

        // Collapsible [影棚 ▾] popover input
        if (session_.drawer == Drawer::StudioSettings) {
            if (clicked(e, w.pop_full)) {
                studio::set_camera_mode(studio::CameraMode::Studio);
                studio::set_camera_preset(studio::CameraPreset::Full);
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.pop_head)) {
                studio::set_camera_mode(studio::CameraMode::Studio);
                studio::set_camera_preset(studio::CameraPreset::Head);
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.pop_reset)) {
                studio::reset_camera();
                res.consumed = true;
                return res;
            }
            for (int mi = 0; mi < 3; ++mi) {
                if (clicked(e, w.pop_cam_mode[static_cast<size_t>(mi)])) {
                    studio::set_camera_mode(static_cast<studio::CameraMode>(mi));
                    res.consumed = true;
                    return res;
                }
            }
            if (clicked(e, w.pop_root_lock)) {
                studio::toggle_root_lock();
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.pop_anim_toggle)) {
                session_.anim_bar_expanded = !session_.anim_bar_expanded;
                res.consumed = true;
                return res;
            }
            if (st.has_facial) {
                if (clicked(e, w.pop_expr)) {
                    const int dir = (e.mouse_x < w.pop_expr.x + w.pop_expr.w * 0.5f) ? -1 : 1;
                    studio::cycle_expression_mode(dir);
                    res.consumed = true;
                    return res;
                }
                if (e.mouse_pan_click && in_rect(e, w.pop_expr)) {
                    studio::set_expression_mode(studio::ExpressionMode::Auto);
                    res.consumed = true;
                    return res;
                }
                if (std::fabs(e.mouse_wheel_y) > 0.001f && in_rect(e, w.pop_expr)) {
                    studio::cycle_expression_mode(e.mouse_wheel_y < 0.f ? 1 : -1);
                    res.consumed = true;
                    return res;
                }
            }
            if (clicked(e, w.pop_theme)) {
                const int dir = (e.mouse_x < w.pop_theme.x + w.pop_theme.w * 0.5f) ? -1 : 1;
                studio::cycle_studio_theme(dir);
                res.consumed = true;
                return res;
            }
            if (std::fabs(e.mouse_wheel_y) > 0.001f && in_rect(e, w.pop_theme)) {
                studio::cycle_studio_theme(e.mouse_wheel_y < 0.f ? 1 : -1);
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.pop_shot)) {
                trigger_screenshot(cfg.screenshot_tag);
                res.consumed = true;
                return res;
            }
            if (e.mouse_click && in_rect(e, w.studio_pop)) {
                res.consumed = true;
                return res;
            }
            // Clicking anywhere else in the viewport collapses the popover naturally
            if (e.mouse_click && in_rect(e, vr)) {
                session_.close_drawers();
            }
        }

        // Voice Studio drawer input
        if (session_.drawer == Drawer::Voice && voice_avail) {
            if (clicked(e, w.voice_close)) {
                session_.close_drawers();
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.voice_stop)) {
                stop_voice();
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.voice_pose_sync)) {
                voice_pose_sync_ = !voice_pose_sync_;
                res.consumed = true;
                return res;
            }
            auto switch_voice_lang = [&](voice::player::AudioLang target_lang) {
                voice::player::ensure_indexed();
                const auto prev_st = voice::player::status();
                voice::player::set_audio_lang(target_lang);
                voice_st_ = voice::player::status();
                if (prev_st.playing && voice_st_.audio_lang == target_lang && prev_st.audio_lang != target_lang) {
                    for (const auto& ln : cur_voices_.all) {
                        if (ln.event_name == prev_st.event_name) {
                            play_voice_line(ln);
                            break;
                        }
                    }
                }
            };
            if (clicked(e, w.voice_lang_jp)) {
                switch_voice_lang(voice::player::AudioLang::Jp);
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.voice_lang_en)) {
                switch_voice_lang(voice::player::AudioLang::En);
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.voice_vol_down)) {
                voice::player::set_volume(voice::player::volume() - 0.15f);
                voice_st_ = voice::player::status();
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.voice_vol_up)) {
                voice::player::set_volume(voice::player::volume() + 0.15f);
                voice_st_ = voice::player::status();
                res.consumed = true;
                return res;
            }
            for (int fi = 0; fi < 4; ++fi) {
                if (clicked(e, w.voice_tab[static_cast<size_t>(fi)])) {
                    voice_filter_ = static_cast<voice::VoiceFilter>(fi);
                    voice_scroll_ = 0;
                    res.consumed = true;
                    return res;
                }
            }
            const auto& vlist = cur_voices_.indices_for(voice_filter_);
            const int vmax = std::max(0, static_cast<int>(vlist.size()) - w.voice_visible);
            voice_scroll_ = std::clamp(voice_scroll_, 0, vmax);
            if (std::fabs(e.mouse_wheel_y) > 0.001f && in_rect(e, w.voice_drawer)) {
                const int step = (e.mouse_wheel_y < 0.f) ? 2 : -2;
                voice_scroll_ = std::clamp(voice_scroll_ + step, 0, vmax);
                res.consumed = true;
                return res;
            }
            if (e.mouse_click && in_rect(e, w.voice_list)) {
                for (int j = 0; j < w.voice_visible && voice_scroll_ + j < static_cast<int>(vlist.size()); ++j) {
                    if (in_rect(e, w.voice_row(j))) {
                        play_voice_line(cur_voices_.all[vlist[static_cast<size_t>(voice_scroll_ + j)]]);
                        res.consumed = true;
                        return res;
                    }
                }
                res.consumed = true;
                return res;
            }
            if (e.mouse_click && in_rect(e, w.voice_drawer)) {
                res.consumed = true;
                return res;
            }
        }

        // Bottom .mot animation bar (expanded or collapsed chip)
        if (!session_.anim_bar_expanded) {
            if (clicked(e, w.anim_expand_pill)) {
                session_.anim_bar_expanded = true;
                res.consumed = true;
                return res;
            }
        } else {
            if (clicked(e, w.anim_collapse)) {
                session_.anim_bar_expanded = false;
                res.consumed = true;
                return res;
            }
            if (clicked(e, w.anim_play)) { studio::toggle_anim_playing(); res.consumed = true; return res; }
            if (studio_logic::show_frame_step_buttons(st.anim_playing)) {
                if (clicked(e, w.anim_step_b)) { studio::step_anim(-1); res.consumed = true; return res; }
                if (clicked(e, w.anim_step_f)) { studio::step_anim(1);  res.consumed = true; return res; }
            }
            if (clicked(e, w.anim_prev)) { studio::cycle_clip(-1); res.consumed = true; return res; }
            if (clicked(e, w.anim_next)) { studio::cycle_clip(1);  res.consumed = true; return res; }
            for (int c = 0; c < 5; ++c) {
                if (clicked(e, w.anim_cat[static_cast<size_t>(c)])) {
                    studio::select_anim_category(static_cast<studio::AnimCategory>(c));
                    res.consumed = true;
                    return res;
                }
            }
        }
    }

    if (e.reset_view) {
        studio::reset_camera();
        res.consumed = true;
        return res;
    }

    // Gamepad orbit / pan / zoom
    if (std::fabs(e.stick_rx) > 0.001f || std::fabs(e.stick_ry) > 0.001f) {
        studio::orbit(e.stick_rx * 2.5f * e.dt_sec, -e.stick_ry * 1.9f * e.dt_sec);
    }
    if ((session_.pure_view || e.pad_ls_held) &&
        (std::fabs(e.stick_lx) > 0.001f || std::fabs(e.stick_ly) > 0.001f)) {
        studio::pan(e.stick_lx * 1.45f * e.dt_sec, e.stick_ly * 1.45f * e.dt_sec);
    }
    if (e.zoom_in)  studio::zoom(2.8f * e.dt_sec);
    if (e.zoom_out) studio::zoom(-2.8f * e.dt_sec);

    const bool on_controls = hud_visible && (
        (session_.anim_bar_expanded ? in_rect(e, w.anim_bar) : in_rect(e, w.anim_expand_pill)) ||
        in_rect(e, w.btn_pure) || in_rect(e, w.btn_studio) ||
        (!session_.pure_view && in_rect(e, w.btn_framing)) ||
        (session_.pure_view && (in_rect(e, w.btn_pure_hud) || in_rect(e, w.btn_pure_shot))) ||
        (allow_fit && in_rect(e, w.btn_fit)) ||
        (voice_avail && in_rect(e, w.btn_voice)) ||
        (session_.drawer == Drawer::StudioSettings && in_rect(e, w.studio_pop)) ||
        (session_.drawer == Drawer::Voice && voice_avail && in_rect(e, w.voice_drawer)) ||
        (voice_st_.playing && in_rect(e, w.voice_sub_bar)));

    // Mouse Left Drag = Orbit (Double-click = Smooth Reset)
    if (e.mouse_click && in_rect(e, vr) && !on_controls) {
        if (e.now_sec - last_click_sec_ < 0.32f) {
            studio::reset_camera();
            last_click_sec_ = -10.f;
        } else {
            last_click_sec_ = e.now_sec;
        }
        dragging_ = true;
        drag_x_ = e.mouse_x;
        drag_y_ = e.mouse_y;
        res.consumed = true;
        return res;
    }
    if (dragging_) {
        if (!e.mouse_down) {
            dragging_ = false;
        } else if (e.mouse_in_safe) {
            const float dx = e.mouse_x - drag_x_;
            const float dy = e.mouse_y - drag_y_;
            drag_x_ = e.mouse_x;
            drag_y_ = e.mouse_y;
            if (std::fabs(dx) > 0.01f || std::fabs(dy) > 0.01f) {
                studio::orbit(-dx * 0.0085f, dy * 0.0075f);
            }
        }
    }

    // Mouse Right / Middle Drag = Screen-space Pan
    if (e.mouse_pan_click && in_rect(e, vr) && !on_controls) {
        panning_ = true;
        pan_x_ = e.mouse_x;
        pan_y_ = e.mouse_y;
        res.consumed = true;
        return res;
    }
    if (panning_) {
        if (!e.mouse_pan_down) {
            panning_ = false;
        } else if (e.mouse_in_safe && vr.h > 10.f) {
            const float dx = e.mouse_x - pan_x_;
            const float dy = e.mouse_y - pan_y_;
            pan_x_ = e.mouse_x;
            pan_y_ = e.mouse_y;
            if (std::fabs(dx) > 0.01f || std::fabs(dy) > 0.01f) {
                studio::pan(-dx / vr.h, dy / vr.h);
            }
        }
    }

    if (std::fabs(e.mouse_wheel_y) > 0.001f && in_rect(e, vr)) {
        studio::zoom(e.mouse_wheel_y > 0.f ? 1.0f : -1.0f);
        res.consumed = true;
        return res;
    }

    if (session_.pure_view) {
        if (e.left)    { studio::cycle_clip(-1); res.consumed = true; return res; }
        if (e.right)   { studio::cycle_clip(1);  res.consumed = true; return res; }
        if (e.confirm) { studio::toggle_anim_playing(); res.consumed = true; return res; }
        if (cfg.can_cycle_stance && (e.up || e.down)) {
            res.cycle_stance_dir = e.down ? 1 : -1;
        }
        res.consumed = true;
        return res;
    }

    return res;
}

void StudioViewportController::draw(const Canvas& c, Rect vr, float s, float alpha,
                                    const StudioViewportViewConfig& cfg) const {
    const auto st = studio::status();
    const bool voice_avail = voice_available();
    const bool allow_fit = cfg.allow_quick_fit && !session_.pure_view;
    const ControlRects w = compute_rects(vr, s, st.has_facial, st.anim_playing,
                                         voice_avail, allow_fit, cur_voices_.subtitle_pack_missing);

    if (st.tex_handle && st.has_model) {
        nxrt::gfx::SdfDrawParams vp{};
        vp.mode = nxrt::gfx::SdfMode::ChamferTex;
        vp.x = vr.x; vp.y = vr.y; vp.w = vr.w; vp.h = vr.h;
        vp.bevel_px = (session_.pure_view && session_.pure_hud_hidden) ? 0.f : 9.f * s;
        vp.border_px = (session_.pure_view && session_.pure_hud_hidden) ? 0.f : 1.0f * s;
        vp.alpha = alpha;
        vp.fill_rgba0 = 0xFFFFFFFFu;
        vp.fill_rgba1 = 0xFFFFFFFFu;
        vp.border_rgba = 0x5892A858u;
        c.emit_sdf(vp, st.tex_handle);
    } else {
        nxrt::gfx::SdfDrawParams stage{};
        stage.mode = nxrt::gfx::SdfMode::ChamferBox;
        stage.x = vr.x; stage.y = vr.y; stage.w = vr.w; stage.h = vr.h;
        stage.bevel_px = 9.f * s;
        stage.border_px = 1.0f * s;
        stage.alpha = alpha;
        stage.fill_rgba0 = 0x16323EE8u;
        stage.fill_rgba1 = 0x08161EEFu;
        stage.border_rgba = 0x568B9858u;
        c.emit_sdf(stage);
        const char* msg = st.failed
            ? tr("模型读取失败，文字与导航仍可正常使用。", "Model unavailable; text and navigation remain active.")
            : tr("正在解码原生 3D 模型…", "Loading native 3D model…");
        sdf::label(c, vr.x + 24.f * s, vr.y + vr.h * 0.44f, 15.f, kDim, msg, vr.w - 48.f * s);
    }

    // Zero-HUD Pure View: 100% clean unobstructed 3D render!
    if (session_.pure_view && session_.pure_hud_hidden) {
        return;
    }

    // Top-left floating title
    float right_edge = session_.pure_view
                           ? (voice_avail ? w.btn_voice.x : w.btn_pure_shot.x)
                           : (allow_fit ? w.btn_fit.x : (voice_avail ? w.btn_voice.x : w.btn_framing.x));
    const float title_maxw = std::max(120.f * s, right_edge - vr.x - 24.f * s);
    c.text_outlined(vr.x + 14.f * s, vr.y + 8.f * s, 12.5f * s, kCyan, 0x040B14E0u, cfg.header_top.c_str());
    sdf::label(c, vr.x + 14.f * s, vr.y + 24.f * s, session_.pure_view ? 22.f : 19.f,
               kGold, cfg.header_title, title_maxw);

    // Single-row decluttered top-right controls
    const bool studio_open = (session_.drawer == Drawer::StudioSettings);
    const bool studio_custom = (st.camera_mode != studio::CameraMode::Studio) ||
                               (st.has_facial && st.expression_mode != studio::ExpressionMode::Auto) ||
                               (st.theme != studio::StudioTheme::Obsidian) ||
                               (st.root_lock && st.can_root_lock);
    if (session_.pure_view) {
        if (voice_avail) {
            const char* vlbl = voice_st_.playing ? tr("语音·播", "Playing")
                             : (session_.drawer == Drawer::Voice) ? tr("语音·开", "Voice*")
                                                                  : tr("语音 V", "Voice V");
            sdf::mini_pill(c, w.btn_voice, vlbl, session_.drawer == Drawer::Voice || voice_st_.playing, alpha);
        }
        sdf::mini_pill(c, w.btn_pure_shot, tr("截屏 P", "Shot P"), false, alpha, st.has_model);
        sdf::mini_pill(c, w.btn_pure_hud,  tr("净屏 U", "Clean U"), false, alpha);
        sdf::mini_pill(c, w.btn_studio,    studio_open ? tr("影棚·开", "Studio*") : tr("影棚", "Studio"),
                       studio_open || studio_custom, alpha);
        sdf::mini_pill(c, w.btn_pure,      tr("退出 H", "Exit H"), true, alpha);
    } else {
        if (allow_fit) {
            sdf::mini_pill(c, w.btn_fit, tr("试衣 Del/Y", "Fit Del/Y"), cfg.quick_fit_open, alpha);
        }
        if (voice_avail) {
            const char* vlbl = voice_st_.playing ? tr("语音·播", "Playing")
                             : (session_.drawer == Drawer::Voice) ? tr("语音·开", "Voice*")
                                                                  : tr("语音 V", "Voice V");
            sdf::mini_pill(c, w.btn_voice, vlbl, session_.drawer == Drawer::Voice || voice_st_.playing, alpha);
        }
        const bool is_head = (st.camera_mode == studio::CameraMode::Studio &&
                              st.preset == studio::CameraPreset::Head);
        sdf::mini_pill(c, w.btn_framing, is_head ? tr("特写", "Head") : tr("全身", "Full"), is_head, alpha);
        sdf::mini_pill(c, w.btn_studio, studio_open ? tr("影棚·开", "Studio*") : tr("影棚", "Studio"),
                       studio_open || studio_custom, alpha);
        sdf::mini_pill(c, w.btn_pure, tr("纯享 H", "Pure H"), false, alpha);
    }

    // Collapsible [影棚 ▾] popover
    if (studio_open) {
        nxrt::gfx::SdfDrawParams pop{};
        pop.mode = nxrt::gfx::SdfMode::ChamferBox;
        pop.x = w.studio_pop.x; pop.y = w.studio_pop.y;
        pop.w = w.studio_pop.w; pop.h = w.studio_pop.h;
        pop.bevel_px = 8.f * s;
        pop.border_px = 1.0f * s;
        pop.alpha = alpha * 0.96f;
        pop.fill_rgba0 = 0x0C1E2EF2u;
        pop.fill_rgba1 = 0x06111CF6u;
        pop.border_rgba = 0x62C8E499u;
        c.emit_sdf(pop);

        sdf::mini_pill(c, w.pop_full,  tr("全身", "Full"),
                       st.camera_mode == studio::CameraMode::Studio && st.preset == studio::CameraPreset::Full, alpha);
        sdf::mini_pill(c, w.pop_head,  tr("特写", "Head"),
                       st.camera_mode == studio::CameraMode::Studio && st.preset == studio::CameraPreset::Head, alpha);
        sdf::mini_pill(c, w.pop_reset, tr("复位 R", "Reset R"), false, alpha);

        sdf::mini_pill(c, w.pop_cam_mode[0], tr("审视", "Studio"), st.camera_mode == studio::CameraMode::Studio, alpha);
        sdf::mini_pill(c, w.pop_cam_mode[1], tr("对峙", "Confront"), st.camera_mode == studio::CameraMode::Confront, alpha);
        sdf::mini_pill(c, w.pop_cam_mode[2], tr("同调", "Resonance"), st.camera_mode == studio::CameraMode::Resonance, alpha);

        sdf::mini_pill(c, w.pop_root_lock,
                       st.root_lock ? tr("位移·锁根", "Root Lock") : tr("位移·跟拍", "Follow Cam"),
                       st.root_lock && st.can_root_lock, alpha, st.can_root_lock);
        sdf::mini_pill(c, w.pop_anim_toggle,
                       session_.anim_bar_expanded ? tr("动作条·开", "Anim: On") : tr("动作条·收", "Anim: Off"),
                       session_.anim_bar_expanded, alpha);

        if (st.has_facial) {
            const char* expr_lbl =
                (st.expression_mode == studio::ExpressionMode::Smile)    ? tr("‹  神态 · 微笑  ›", "‹  Expr · Smile  ›")
              : (st.expression_mode == studio::ExpressionMode::Fierce)   ? tr("‹  神态 · 凌厉  ›", "‹  Expr · Fierce  ›")
              : (st.expression_mode == studio::ExpressionMode::Shout)    ? tr("‹  神态 · 呐喊  ›", "‹  Expr · Shout  ›")
              : (st.expression_mode == studio::ExpressionMode::Wince)    ? tr("‹  神态 · 皱眉  ›", "‹  Expr · Wince  ›")
              : (st.expression_mode == studio::ExpressionMode::Surprise) ? tr("‹  神态 · 惊讶  ›", "‹  Expr · Surprise  ›")
              : (st.expression_mode == studio::ExpressionMode::Closed)   ? tr("‹  神态 · 闭目  ›", "‹  Expr · Closed  ›")
              : (st.expression_mode == studio::ExpressionMode::Neutral)  ? tr("‹  神态 · 原貌  ›", "‹  Expr · Base  ›")
                                                                         : tr("‹  神态 · 自动  ›", "‹  Expr · Auto  ›");
            sdf::mini_pill(c, w.pop_expr, expr_lbl, st.expression_mode != studio::ExpressionMode::Auto, alpha);
        }

        const char* theme_lbl =
            (st.theme == studio::StudioTheme::Resonance) ? tr("‹  背景 · 同调星渊  ›", "‹  Bg · Starlit Abyss  ›")
          : (st.theme == studio::StudioTheme::CloudSea)  ? tr("‹  背景 · 云海自然  ›", "‹  Bg · Cloud Sea  ›")
          : (st.theme == studio::StudioTheme::Obsidian)  ? tr("‹  背景 · 黑曜灯箱  ›", "‹  Bg · Obsidian Box  ›")
                                                         : tr("‹  背景 · 以太光环  ›", "‹  Bg · Aether Ring  ›");
        sdf::mini_pill(c, w.pop_theme, theme_lbl, st.theme != studio::StudioTheme::Obsidian, alpha);

        sdf::mini_pill(c, w.pop_shot, tr("保存无 UI 纯享截图 PNG (P)", "Save Clean PNG Screenshot (P)"),
                       false, alpha, st.has_model);
        const std::string hint = std::string(tr("保存目录: ", "Folder: ")) + guide::studio_screenshot_display_dir();
        sdf::label(c, w.pop_path_hint.x + 2.f * s, w.pop_path_hint.y + 1.f * s, 9.5f, kDim, hint, w.pop_path_hint.w - 4.f * s);
    }

    // Voice Studio drawer
    if (session_.drawer == Drawer::Voice && voice_avail) {
        const bool en = hub_english();
        nxrt::gfx::SdfDrawParams dp{};
        dp.mode = nxrt::gfx::SdfMode::ChamferBox;
        dp.x = w.voice_drawer.x; dp.y = w.voice_drawer.y;
        dp.w = w.voice_drawer.w; dp.h = w.voice_drawer.h;
        dp.bevel_px = 8.f * s;
        dp.border_px = 1.0f * s;
        dp.alpha = alpha * 0.94f;
        dp.fill_rgba0 = 0x0A1A28E8u;
        dp.fill_rgba1 = 0x06111CEEu;
        dp.border_rgba = 0x5EA8C488u;
        c.emit_sdf(dp);

        const bool jp_on = (voice_st_.audio_lang == voice::player::AudioLang::Jp);
        const bool jp_ok = !voice_st_.indexed || voice_st_.jp_available;
        const bool en_ok = !voice_st_.indexed || voice_st_.en_available;
        sdf::mini_pill(c, w.voice_lang_jp, tr("日配", "JP"), jp_on && jp_ok, alpha, jp_ok);
        sdf::mini_pill(c, w.voice_lang_en, tr("英配", "EN"), !jp_on && en_ok, alpha, en_ok);
        sdf::mini_pill(c, w.voice_pose_sync,
                       voice_pose_sync_ ? tr("联动动作", "Pose On") : tr("保持姿态", "Pose Off"),
                       voice_pose_sync_, alpha);
        sdf::mini_pill(c, w.voice_vol_down, "-", false, alpha, voice_st_.volume > 0.05f);
        sdf::mini_pill(c, w.voice_vol_up,   "+", false, alpha, voice_st_.volume < 0.99f);
        sdf::mini_pill(c, w.voice_stop,     "■", voice_st_.playing, alpha, voice_st_.playing);
        sdf::mini_pill(c, w.voice_close,    "×", false, alpha);

        static constexpr const char* kTabCN[4] = {"精选", "日常", "战斗", "全部"};
        static constexpr const char* kTabEN[4] = {"Best", "Daily", "Btl", "All"};
        for (int fi = 0; fi < 4; ++fi) {
            const auto f = static_cast<voice::VoiceFilter>(fi);
            const size_t cnt = cur_voices_.indices_for(f).size();
            std::string tlbl = std::string(en ? kTabEN[fi] : kTabCN[fi]);
            if (fi == static_cast<int>(voice_filter_)) {
                tlbl += " " + std::to_string(cnt);
            }
            sdf::mini_pill(c, w.voice_tab[static_cast<size_t>(fi)], tlbl,
                           fi == static_cast<int>(voice_filter_), alpha, cnt > 0);
        }

        if (cur_voices_.subtitle_pack_missing) {
            const float by2 = w.voice_tab[0].y + w.voice_tab[0].h + 4.f * s;
            sdf::label(c, w.voice_list.x + 2.f * s, by2, 10.f, kDim,
                       tr("未检测到字幕包 · 纯语音试听（启动器可导入字幕）",
                          "No subtitle pack · Audio-only (import via Launcher)"),
                       w.voice_list.w - 4.f * s);
        }

        const auto& vlist = cur_voices_.indices_for(voice_filter_);
        const int total_v = static_cast<int>(vlist.size());
        const int vbase = std::clamp(voice_scroll_, 0, std::max(0, total_v - w.voice_visible));
        if (total_v == 0) {
            sdf::label(c, w.voice_list.x + 8.f * s, w.voice_list.y + 14.f * s, 12.f, kDim,
                       tr("当前分类暂无台词。", "No lines in this category."), w.voice_list.w - 16.f * s);
        } else {
            for (int j = 0; j < w.voice_visible && vbase + j < total_v; ++j) {
                const auto& ln = cur_voices_.all[vlist[static_cast<size_t>(vbase + j)]];
                const bool is_play = voice_st_.playing && voice_st_.event_name == ln.event_name;
                const Rect rr = w.voice_row(j);

                nxrt::gfx::SdfDrawParams rp{};
                rp.mode = nxrt::gfx::SdfMode::ChamferBox;
                rp.x = rr.x; rp.y = rr.y; rp.w = rr.w; rp.h = rr.h;
                rp.bevel_px = 5.f * s;
                rp.border_px = is_play ? 1.2f * s : 0.8f * s;
                rp.alpha = alpha * 0.92f;
                rp.fill_rgba0 = is_play ? 0x1E455CEEu : 0x0F2435D4u;
                rp.fill_rgba1 = is_play ? 0x133044F0u : 0x0A1A28DCu;
                rp.border_rgba = is_play ? kGold : (ln.is_official_menu ? 0xF5D27A66u : 0x45738C55u);
                c.emit_sdf(rp);

                const char* tag_s = voice::kk_tag_label(ln.kk, ln.is_official_menu, en);
                const uint32_t tag_col = ln.is_official_menu ? kGold
                                       : (ln.primary_group == voice::VoiceFilter::Combat ? 0xFF9682FFu : kCyan);
                sdf::label(c, rr.x + 7.f * s, rr.y + 3.f * s, 10.f, tag_col, tag_s, rr.w * 0.55f);

                char dur_buf[32]{};
                if (ln.duration_sec > 0.05f) {
                    std::snprintf(dur_buf, sizeof dur_buf, "%s%.1fs", is_play ? "▶ " : "", ln.duration_sec);
                } else {
                    std::snprintf(dur_buf, sizeof dur_buf, "%s", is_play ? "▶" : "");
                }
                const float dw_txt = sdf::text_width(c, 10.f * s, dur_buf);
                sdf::label(c, rr.x + rr.w - dw_txt - 8.f * s, rr.y + 3.f * s, 10.f,
                           is_play ? kGold : kDim, dur_buf, dw_txt + 4.f * s);

                auto [l1, l2] = sdf::wrap_two_lines(c, 11.0f, ln.text, rr.w - 14.f * s, en);
                c.text(rr.x + 7.f * s, rr.y + 15.f * s, 11.0f * s, is_play ? kGold : kWhite, l1.c_str());
                if (!l2.empty()) {
                    c.text(rr.x + 7.f * s, rr.y + 26.5f * s, 11.0f * s,
                           is_play ? 0xFBE5A6FFu : 0xC6DCEEFFu, l2.c_str());
                }
            }
            sdf::ScrollbarStyle sb_style{};
            sb_style.mode = nxrt::gfx::SdfMode::ChamferBox;
            sb_style.corner_px = 1.f * s;
            sb_style.min_thumb_h = 20.f * s;
            sb_style.max_thumb_ratio = 1.f;
            sb_style.track_rgba = 0x26445866u;
            sb_style.thumb_rgba0 = 0x70DEEDBBu;
            sb_style.thumb_rgba1 = 0x70DEEDBBu;
            sdf::scrollbar(c, {w.voice_list.x + w.voice_list.w - 3.5f * s, w.voice_list.y, 2.5f * s, w.voice_list.h},
                           w.voice_visible, total_v, vbase, alpha, sb_style);
        }
    }

    // Cinematic floating subtitle bar
    if (voice_st_.playing) {
        const Rect sb = w.voice_sub_bar;
        const uint32_t acc = voice_st_.speaker_color ? voice_st_.speaker_color : kCyan;
        nxrt::gfx::SdfDrawParams sp{};
        sp.mode = nxrt::gfx::SdfMode::ChamferBox;
        sp.x = sb.x; sp.y = sb.y; sp.w = sb.w; sp.h = sb.h;
        sp.bevel_px = 7.f * s;
        sp.border_px = 1.0f * s;
        sp.alpha = alpha * 0.94f;
        sp.fill_rgba0 = 0x091624ECu;
        sp.fill_rgba1 = 0x050E18F2u;
        sp.border_rgba = (acc & 0xFFFFFF00u) | 0x88u;
        c.emit_sdf(sp);

        sdf::fill_bar(c, sb.x + 5.f * s, sb.y + 6.f * s, 3.5f * s, sb.h - 14.f * s, acc, alpha, 1.5f);

        const char* albl = (voice_st_.audio_lang == voice::player::AudioLang::En) ? "[EN]" : "[JP]";
        const std::string hdr = voice_st_.speaker_name + "  " + albl;
        const float hdr_x = sb.x + 15.f * s;
        c.text_outlined(hdr_x, sb.y + 4.f * s, 11.5f * s, acc, 0x040B14E0u, hdr.c_str());

        const float eq_x = hdr_x + sdf::text_width(c, 11.5f * s, hdr) + 10.f * s;
        const float env = std::clamp(voice_st_.lip_envelope, 0.f, 1.f);
        const float eq_base_y = sb.y + 16.f * s;
        const float bars[3] = {
            std::max(2.5f, (3.f + 10.f * env * 0.85f)) * s,
            std::max(2.5f, (3.f + 11.f * env)) * s,
            std::max(2.5f, (3.f + 9.f * env * 0.72f)) * s,
        };
        for (int bi = 0; bi < 3; ++bi) {
            sdf::fill_bar(c, eq_x + bi * 4.5f * s, eq_base_y - bars[bi], 2.6f * s, bars[bi], kGold, alpha);
        }

        char tbuf[48]{};
        std::snprintf(tbuf, sizeof tbuf, "%.1f / %.1fs  ·  %d%%",
                      voice_st_.elapsed_sec, voice_st_.duration_sec,
                      static_cast<int>(voice_st_.volume * 100.f + 0.5f));
        const float tw_t = sdf::text_width(c, 10.5f * s, tbuf);
        sdf::label(c, w.voice_sub_stop.x - tw_t - 8.f * s, sb.y + 5.5f * s, 10.5f, kDim, tbuf, tw_t + 4.f * s);
        sdf::mini_pill(c, w.voice_sub_stop, "■", true, alpha);

        const float sub_maxw = sb.w - 28.f * s;
        std::string sub_disp = voice_st_.subtitle;
        if (cur_voices_.subtitle_pack_missing) {
            sub_disp += tr("  ·  未检测到字幕包（可于启动器导入 voice_subtitles/）",
                           "  ·  No subtitle pack (import voice_subtitles/ for text)");
        }
        auto [sl1, sl2] = sdf::wrap_two_lines(c, 12.8f, sub_disp, sub_maxw, hub_english());
        if (sl2.empty()) {
            c.text_outlined(hdr_x, sb.y + 22.f * s, 13.f * s, kWhite, 0x040B14E0u, sl1.c_str());
        } else {
            c.text_outlined(hdr_x, sb.y + 18.5f * s, 11.5f * s, kWhite, 0x040B14E0u, sl1.c_str());
            c.text_outlined(hdr_x, sb.y + 31.5f * s, 11.5f * s, 0xD8ECF8FFu, 0x040B14E0u, sl2.c_str());
        }

        const float prog = (voice_st_.duration_sec > 0.05f)
                               ? std::clamp(voice_st_.elapsed_sec / voice_st_.duration_sec, 0.f, 1.f)
                               : 0.f;
        const float px0 = sb.x + 8.f * s;
        const float pw = sb.w - 16.f * s;
        const float py0 = sb.y + sb.h - 4.5f * s;
        sdf::fill_bar(c, px0, py0, pw, 2.2f * s, 0x26445866u, alpha);
        if (prog > 0.002f) {
            sdf::fill_bar(c, px0, py0, pw * prog, 2.2f * s, kGold, alpha);
        }
    }

    // Bottom .mot animation bar (or compact collapsed chip)
    if (!session_.anim_bar_expanded) {
        sdf::mini_pill(c, w.anim_expand_pill, tr("动作条 ›", "Anim ›"), false, alpha * 0.92f);
        return;
    }

    sdf::pill(c, w.anim_bar, false, alpha * 0.88f);

    const bool has_clips = st.has_model && st.clip_count > 0;
    sdf::mini_pill(c, w.anim_play, st.anim_playing ? "||" : ">", st.anim_playing, alpha, has_clips);
    if (studio_logic::show_frame_step_buttons(st.anim_playing)) {
        sdf::mini_pill(c, w.anim_step_b, "<1f", false, alpha, has_clips);
        sdf::mini_pill(c, w.anim_step_f, "1f>", false, alpha, has_clips);
    }
    sdf::mini_pill(c, w.anim_prev, "<", false, alpha, has_clips);
    sdf::mini_pill(c, w.anim_next, ">", false, alpha, has_clips);

    char clip_lbl[120]{};
    if (has_clips && st.clip_index >= 0) {
        if (st.clip_stages > 1) {
            std::snprintf(clip_lbl, sizeof clip_lbl, "%s [%u/%u] %.1f/%.1fs",
                          st.clip_name.empty() ? "clip" : st.clip_name.c_str(),
                          static_cast<unsigned>(st.clip_stage_cur + 1u),
                          static_cast<unsigned>(st.clip_stages),
                          st.clip_time, st.clip_duration);
        } else {
            std::snprintf(clip_lbl, sizeof clip_lbl, "%s  %.1f/%.1fs",
                          st.clip_name.empty() ? "clip" : st.clip_name.c_str(),
                          st.clip_time, st.clip_duration);
        }
    } else {
        std::snprintf(clip_lbl, sizeof clip_lbl, "%s", tr("静态姿态", "Static pose"));
    }
    sdf::label(c, w.anim_clip.x + 4.f * s, w.anim_clip.y + 5.f * s, 11.f,
               st.anim_playing ? kGold : kWhite, clip_lbl, w.anim_clip.w - 8.f * s);

    static constexpr const char* kBladeCatCN[5] = {"待机", "战斗", "战技", "必杀", "防/受"};
    static constexpr const char* kBladeCatEN[5] = {"Idle", "Btl",  "Art",  "Spec", "Grd"};
    static constexpr const char* kMonCatCN[5]   = {"待机", "战斗", "战技", "生态", "受击"};
    static constexpr const char* kMonCatEN[5]   = {"Idle", "Btl",  "Art",  "Eco",  "Hit"};
    const bool en = hub_english();
    const char* const* cat_lbls = cfg.is_character ? (en ? kBladeCatEN : kBladeCatCN)
                                                   : (en ? kMonCatEN : kMonCatCN);
    for (int ci = 0; ci < 5; ++ci) {
        const bool avail = has_clips && ((st.avail_cats & (1u << ci)) != 0);
        const bool is_cur = avail && (st.active_cat == ci);
        sdf::mini_pill(c, w.anim_cat[static_cast<size_t>(ci)], cat_lbls[ci], is_cur, alpha, avail);
    }
    sdf::mini_pill(c, w.anim_collapse, "-", false, alpha);
}

StudioViewportController& shared_studio_viewport() {
    static StudioViewportController ctrl;
    return ctrl;
}

}  // namespace xc2::ui
