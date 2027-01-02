// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include "xc2_replacement.h"
#include "xc2_driver_arts.h"
#include "xc2_party_formation.h"
#include "alvis/inventory.h"
#include "alvis/loadout.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>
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

enum class ReplaceResult { Idle, Pending, Refused, NoBackup, Applied, Mismatch };
void status_active(bool open, bool presets = false);
struct RestoreProgress {
    formation::Result result{};
    size_t completed{};
};
RestoreProgress submit_restore(const party_presets::Restore &plan, bool allow_consumption = false);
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

// Shared read-only gear catalog/stock/equipped snapshot and single-slot swap submit for Alvis P5 Character view.
struct GearCatalogSnapshot {
    bool ready = false;
    bool catalog_ready = false;
    uint64_t epoch = 0;
    std::shared_ptr<const ::alvis::bag::Catalog> catalog;
    std::shared_ptr<const ::alvis::bag::Holdings> stock;
    std::shared_ptr<const std::vector<::alvis::loadout::EquippedSlot>> equipped_slots;
};
GearCatalogSnapshot gear_snapshot();
bool submit_single_gear_slot(uint32_t owner_id, bool is_driver, uint8_t slot_idx, uint32_t target_item_id);
} // namespace xc2::inventory
