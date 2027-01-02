// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module registration, lifecycle, and shared frame renderer.
#pragma once

#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_alvis_character_view.h"
#include "alvis/xc2_alvis_inventory_view.h"
#include "alvis/xc2_alvis_logos_view.h"
#include "alvis/xc2_alvis_party_logic.h"
#include "alvis/xc2_alvis_presets_view.h"
#include "alvis/xc2_alvis_shell_logic.h"
#include "nxrt/overlay_canvas.h"
#include "ui/xc2_fitting_room.h"
#include "ui/xc2_guide.h"
#include "ui/xc2_pad_labels.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

#include <functional>
#include <vector>

namespace xc2::alvis {

struct ShellRenderBundle {
    const party_ui::PartySwapController* swap = nullptr;
    const party_ui::PartyLiveGate* party_gate = nullptr;
    const party_ui::PartyImpactSummary* impact = nullptr;
    blades_ui::PartySubTab party_subtab = blades_ui::PartySubTab::Formation;
    const blades_ui::BladeEditController* blade_edit = nullptr;
    const blades_ui::BladeLiveGate* blade_gate = nullptr;
    const codex::LiveProgressSnapshot* live_snap = nullptr;
    const guide::world::Index* codex_db = nullptr;
    const std::vector<guide::blades::Row>* blade_rows = nullptr;
    const std::vector<blades_ui::BladeActionOption>* blade_actions = nullptr;
    const blades_ui::FieldSkillsState* field_state = nullptr;
    const guide::field::Report* field_report = nullptr;
    const std::vector<uint32_t>* field_skill_ids = nullptr;
    const std::vector<guide::FieldLink>* field_links = nullptr;
    const character_ui::CharacterController* char_ctrl = nullptr;
    const character_ui::CharacterViewData* char_data = nullptr;
    const presets_ui::PresetsViewData* presets_data = nullptr;
    const inventory_ui::InventoryViewData* inventory_data = nullptr;
    const logos_ui::LogosViewData* logos_data = nullptr;
    bool fitting_embedded = false;
    bool fitting_pure_view = false;
    std::function<void(const nxrt::gfx::CanvasBuildCtx&, const nxrt::gfx::RectF&, float)> draw_fitting_override;
    uint64_t blade_studio_tex = 0;
    double now_sec = 0.0;
    ui::PadLabelStyle pad_style = ui::PadLabelStyle::Switch;
    int form_subzone = 0;
    int form_sub_cursor = 0;
    int blades_subzone = 0;
    int blades_sub_cursor = 0;
    int field_subzone = 0;
    int field_sub_cursor = 0;
};

// Registers the full-bleed Alvis P5 common framework module ("alvis_shell") with Quick Hub.
// Safe to call once during boot after init_quick_hub(). Does not alter Save Slots or World Codex.
void register_shell_module();

// Releases cached GPU textures (procedural twilight sky) on shutdown.
void shutdown_shell();

// Pure read-only frame renderer shared by the live Quick Hub module and opt-in offscreen verification.
void draw_shell_frame(const nxrt::gfx::CanvasBuildCtx& ctx, const nxrt::gfx::RectF& safe_rect, float alpha,
                      const shell::ShellController& ctrl, const shell::PartyViewModel& party_vm, bool english,
                      const ShellRenderBundle* bundle = nullptr);

}  // namespace xc2::alvis
