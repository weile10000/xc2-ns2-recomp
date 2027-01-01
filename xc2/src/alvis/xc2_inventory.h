// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include "xc2_driver_arts.h"
#include "xc2_party_formation.h"
#include <filesystem>
#include <functional>
#include "nxrt/abi.h"
#include "ui/xc2_quick_hub.h"

namespace xc2::party_presets { struct Restore; }
namespace xc2::inventory {
void init(std::function<bool()> backup, std::function<std::filesystem::path()> preferences,
          std::function<bool()> logos_enabled = [] { return false; });
bool active();
void sample(Ctx *ctx, uint64_t mb, uint64_t visit, uint64_t base, bool safe, bool supported,
            bool logos_enabled = false);
void poll_search(ui::RawHubPoll &hp);

// Immutable preview. The game thread verifies every field again before consuming one item.
struct Replacement {
    uint64_t epoch{};
    uint32_t owner{}, slot{}, item{}, count{}, before{}, after{}, weapon_type{};
    bool operator==(const Replacement &) const = default;
};
enum class ReplaceResult { Idle, Pending, Refused, NoBackup, Applied, Mismatch };
void status_active(bool open, bool presets = false);
struct RestoreProgress {
    formation::Result result{};
    size_t completed{};
};
RestoreProgress submit_restore(const party_presets::Restore &plan);
RestoreProgress restore_progress();
void cancel_restore();
uint64_t status_epoch();
bool formation_menu_open();
bool blade_relaxed(uint64_t epoch);
ReplaceResult submit_replacement(const Replacement &plan);
ReplaceResult submit_arts(const arts::Plan &plan);
ReplaceResult replacement_result();
formation::Result submit_formation(const formation::Plan &plan);
formation::Result formation_result();

// Fitting Room full-height Gear & Loadouts drawer hooks (reuses Alvis catalog, snapshots & native equip).
void open_gear_drawer();
void close_gear_drawer();
void tick_gear_drawer();
bool input_gear_drawer(const ui::HubInputEvent &e, nxrt::gfx::RectF box, float scale,
                       uint32_t owner_id, bool is_driver);
void draw_gear_drawer(const nxrt::gfx::CanvasBuildCtx &c, nxrt::gfx::RectF box, float scale,
                      float alpha, uint32_t owner_id, bool is_driver, const std::string &owner_name);
} // namespace xc2::inventory
