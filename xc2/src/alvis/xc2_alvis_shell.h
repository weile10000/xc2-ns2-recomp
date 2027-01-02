// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module registration, lifecycle, and shared frame renderer.
#pragma once

#include "alvis/xc2_alvis_blades_logic.h"
#include "alvis/xc2_alvis_character_view.h"
#include "alvis/xc2_alvis_party_logic.h"
#include "alvis/xc2_alvis_shell_logic.h"
#include "nxrt/overlay_canvas.h"
#include "ui/xc2_guide.h"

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
    uint64_t blade_studio_tex = 0;
    double now_sec = 0.0;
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
