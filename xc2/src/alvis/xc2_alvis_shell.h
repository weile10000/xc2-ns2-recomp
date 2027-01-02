// SPDX-License-Identifier: GPL-3.0-or-later
// Full-bleed Alvis P5 workspace module registration, lifecycle, and shared frame renderer.
#pragma once

#include "alvis/xc2_alvis_party_logic.h"
#include "alvis/xc2_alvis_shell_logic.h"
#include "nxrt/overlay_canvas.h"

namespace xc2::alvis {

// Registers the full-bleed Alvis P5 common framework module ("alvis_shell") with Quick Hub.
// Safe to call once during boot after init_quick_hub(). Does not alter Save Slots or World Codex.
void register_shell_module();

// Releases cached GPU textures (procedural twilight sky) on shutdown.
void shutdown_shell();

// Pure read-only frame renderer shared by the live Quick Hub module and opt-in offscreen verification.
void draw_shell_frame(const nxrt::gfx::CanvasBuildCtx& ctx, const nxrt::gfx::RectF& safe_rect, float alpha,
                      const shell::ShellController& ctrl, const shell::PartyViewModel& party_vm, bool english,
                      const party_ui::PartySwapController* swap = nullptr,
                      const party_ui::PartyLiveGate* gate = nullptr,
                      const party_ui::PartyImpactSummary* impact = nullptr, double now_sec = 0.0);

}  // namespace xc2::alvis
