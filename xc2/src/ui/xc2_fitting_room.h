// SPDX-License-Identifier: GPL-3.0-or-later
// Shared Fitting Room core (try-on draft, preview cancel, 8-slot team presets, natural-only
// wardrobe_unlocks, unified apply via GameActions) shared by World Codex Quick Fitting drawer
// and the peer Standalone Fitting Room Quick Hub module ("wardrobe", order 30).
#pragma once

#include "studio/xc2_model_studio.h"
#include "ui/xc2_codex_shared.h"
#include "ui/xc2_fitting.h"
#include "ui/xc2_quick_hub.h"
#include "ui/xc2_studio_viewport.h"
#include "ui/xc2_studio_viewport_logic.h"

#include <cstdint>
#include <string>

namespace xc2::guide {

enum class FittingTargetKind : uint8_t {
    Driver = 0,
    Blade = 1,
    CommonBlade = 2,
    LiveCommonBlade = 3,
};

struct FittingTarget {
    FittingTargetKind kind = FittingTargetKind::Blade;
    size_t entry_index = 0;  // index into drivers, blades, common_blades, or live_common_blades
    bool valid = false;

    bool is_driver() const { return kind == FittingTargetKind::Driver; }
    bool is_common() const { return kind == FittingTargetKind::CommonBlade || kind == FittingTargetKind::LiveCommonBlade; }
    bool is_live_common() const { return kind == FittingTargetKind::LiveCommonBlade; }

    static FittingTarget driver(size_t idx) { return {FittingTargetKind::Driver, idx, true}; }
    static FittingTarget blade(size_t idx) { return {FittingTargetKind::Blade, idx, true}; }
    static FittingTarget common_blade(size_t idx) { return {FittingTargetKind::CommonBlade, idx, true}; }
    static FittingTarget live_common_blade(size_t idx) { return {FittingTargetKind::LiveCommonBlade, idx, true}; }
};

// Single shared try-on & multi-character pending-team-plan logic used by BOTH
// Codex Quick Fitting and Standalone Fitting Room.
struct FittingSession {
    static constexpr const char *kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

    FittingTarget target{};
    fitting::TeamDraft team_draft{};         // multi-character Applied vs Staged Draft
    ui::studio_logic::FittingDraft draft{};  // active character's synced preview indices
    studio::WeaponStance stance = studio::WeaponStance::Drawn;
    studio::WeaponStance saved_stance = studio::WeaponStance::Drawn;

    bool cross_type_weapons = false;  // F1 parity: allow cross-type weapon transmog (with clipping warning)
    int slot = 0;                     // 0..7 persistent preset slot
    int focus = 0;                    // 0..10 keyboard/gamepad focus in quick drawer
    int pending = -1;                 // two-step confirm action id
    bool editing_name = false;
    int letter = 0;
    std::string edit_name;
    std::string fit_key;
    std::string notice;
    bool notice_warn = false;

    const world::DriverEntry *driver_entry(const CodexStore &store) const;
    const world::BladeEntry *blade_entry(const CodexStore &store) const;
    bool target_is_torna(const CodexStore &store) const;
    uint32_t target_weapon_blade_id(const CodexStore &store) const;
    uint8_t target_weapon_type(const CodexStore &store) const;
    fitting::wt::TransmogSlot target_default_weapon(const CodexStore &store) const;

    bool outfit_capable(const CodexStore &store) const;
    bool weapon_capable(const CodexStore &store) const;
    bool current_weapon_is_cross_type(const CodexStore &store) const;
    const std::vector<world::OutfitVariant> &looks(const CodexStore &store) const;
    fitting::Options options(const CodexStore &store, bool natural = false) const;
    int find_weapon(const CodexStore &store, fitting::wt::TransmogSlot s) const;
    bool valid_team(const CodexStore &store, const codex::TeamLook &look) const;
    codex::TeamLook capture_team(const CodexStore &store) const;
    bool save_book(CodexStore &store, const codex::LookBook &book);

    // Starts a fresh session from live Applied F1 config and focuses `tgt`.
    void begin_for(CodexStore &store, FittingTarget tgt, int initial_outfit, studio::WeaponStance initial_stance);

    // Switches active character WITHOUT discarding multi-character staged edits in `team_draft`.
    void focus_target(const CodexStore &store, FittingTarget tgt, studio::WeaponStance keep_stance);

    // Syncs `draft` indices for the currently focused target from `team_draft.desired`.
    void sync_draft_for_target(const CodexStore &store);

    // Previews a TeamLook (loads into multi-char draft when `into_draft` is true).
    void preview_team(const CodexStore &store, const codex::TeamLook &look, bool into_draft = false, int preset_slot = -1);

    // Cancels ALL unapplied staged edits and restores live Applied baseline.
    void cancel_preview();

    void set_outfit_pick(const CodexStore &store, int outfit_idx, bool is_game);
    void set_weapon_pick(const CodexStore &store, int weapon_idx);
    void set_weapon_slot(const CodexStore &store, fitting::wt::TransmogSlot sl);
    void step_outfit(const CodexStore &store, int dir);
    void step_weapon(const CodexStore &store, int dir);
    void cycle_stance(int dir);

    // F1 parity helpers (stage into `team_draft` for single-confirmation batch apply).
    bool lock_own_weapon(const CodexStore &store);
    bool lock_all_unique_weapons(const CodexStore &store);
    bool restore_character_stock(const CodexStore &store);
    bool restore_all_stock(const CodexStore &store);
    bool discard_draft(const CodexStore &store);

    // Presets and individual edits share one staged transaction.
    void apply(CodexStore &store);

    // Shared action dispatcher (0=outfit, 1=weapon, 2=apply pending team, 3=discard draft/reload F1,
    // 4=slot, 5=load slot to draft, 7=save applied look to slot,
    // 8=rename slot, 9=delete slot, 10=toggle cross-type, 11=lock own weapon,
    // 12=lock all unique weapons, 13=restore char stock, 14=restore all stock).
    // Returns true if the 3D preview model should be refreshed.
    bool perform_action(CodexStore &store, int id, int dir);

    // Builds the 3D studio ModelRequest reflecting the current try-on outfit, weapon skin, and stance.
    studio::ModelRequest build_request(const CodexStore &store,
                                       const world::WeaponEntry *chip_preview = nullptr) const;

    // Compact Quick Fitting overlay drawer (used by World Codex).
    // Returns true if `cancel` or close button requested closing the drawer.
    bool input_quick_drawer(CodexStore &store, const ui::HubInputEvent &e,
                            nxrt::gfx::RectF drawer_box, nxrt::gfx::RectF fit_btn,
                            float s, bool &out_request_model_sync);
    void draw_quick_drawer(const CodexStore &store, const nxrt::gfx::CanvasBuildCtx &c,
                           nxrt::gfx::RectF drawer_box, float s, float alpha) const;
};

// Registers the peer Standalone Fitting Room Quick Hub module ("wardrobe", order 30).
void register_fitting_room_module();

// Lightweight handoff & read-only summary for Alvis P5 Character / Fitting Room / Presets coordination.
struct FittingRoomSummary {
    bool loaded = false;
    bool draft_dirty = false;
    int pending_draft_count = 0;
    int active_transmog_count = 0;
    uint16_t focused_char_id = 0;
    bool focused_is_driver = true;
};

void focus_fitting_room_target(uint16_t char_id, bool is_driver);
FittingRoomSummary fitting_room_summary();

// Direct zero-hop embedding inside Alvis full-bleed workspace (hides duplicate legacy Status/Gear
// drawer buttons, preserves TeamDraft across section switches, and hands off StudioViewport cleanly).
void open_embedded_fitting_room(bool open, uint16_t focus_char_id = 0, bool is_driver = true,
                                bool discard_draft_on_close = false);
void tick_embedded_fitting_room(float dt_sec);
bool input_embedded_fitting_room(const ui::HubInputEvent &e, nxrt::gfx::RectF rect, float scale,
                                 bool *out_consumed_cancel = nullptr);
void draw_embedded_fitting_room(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF rect, float alpha);
bool embedded_fitting_room_pure_view();
bool take_embedded_character_jump(uint16_t &out_char_id, bool &out_is_driver);

}  // namespace xc2::guide
