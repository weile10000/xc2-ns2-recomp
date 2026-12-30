// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include "nxrt/abi.h"
#include "ui/xc2_quick_hub.h"

namespace xc2::inventory {
void init(std::function<bool()> backup, std::function<std::filesystem::path()> preferences,
          std::function<bool()> logos_enabled = [] { return false; });
bool active();
void sample(Ctx *ctx, uint64_t mb, uint64_t visit, uint64_t base, bool safe, bool supported,
            bool logos_enabled = false);
void poll_search(ui::RawHubPoll &hp);

// Fitting Room full-height Gear & Loadouts drawer hooks (reuses Alvis catalog, snapshots & native equip).
void open_gear_drawer();
void close_gear_drawer();
void tick_gear_drawer();
bool input_gear_drawer(const ui::HubInputEvent &e, nxrt::gfx::RectF box, float scale,
                       uint32_t owner_id, bool is_driver);
void draw_gear_drawer(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF box, float scale,
                      float alpha, uint32_t owner_id, bool is_driver, const std::string &owner_name);
} // namespace xc2::inventory
