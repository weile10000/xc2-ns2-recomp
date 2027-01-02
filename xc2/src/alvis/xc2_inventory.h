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
            bool logos_enabled = false, uint64_t ira = 0);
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

// Narrow shared bridge for Alvis P5 Presets / Inventory / Logos sections (reuses single catalog,
// rolling disk backup, native queues, favorites & loadout persistence without duplicating state).
struct ShellBagSnapshot {
    bool ready = false;
    bool catalog_ready = false;
    bool pending = false;
    uint64_t epoch = 0;
    uint32_t gold = 0;
    int last_result = 0;  // 0=None, 1=Applied/Sold/Saved, 2=Undone, 3=Failed/Stale
    std::shared_ptr<const ::alvis::bag::Catalog> catalog;
    std::shared_ptr<const ::alvis::bag::Holdings> stock;
    std::shared_ptr<const std::vector<::alvis::loadout::EquippedSlot>> equipped_slots;
    std::map<uint32_t, std::string> owner_names;
    ::alvis::bag::Selection favorites;
    std::vector<::alvis::loadout::Preset> presets;
    std::optional<::alvis::loadout::Preset> undo_loadout;
    std::map<uint32_t, uint32_t> limits;
};

void shell_bag_open(bool active);
ShellBagSnapshot shell_bag_snapshot();
void shell_bag_set_typing(bool typing);
std::string shell_bag_take_keys();
void shell_bag_set_interest(const ::alvis::bag::Selection &ids);
void shell_bag_toggle_favorite(uint32_t item_id);
bool shell_bag_submit_sell(const ::alvis::bag::SellPlan &plan);
bool shell_bag_save_loadout(bool overwrite, int idx);
bool shell_bag_delete_loadout(int idx);
bool shell_bag_submit_loadout(const ::alvis::loadout::ApplyPlan &plan, bool is_undo,
                              std::optional<::alvis::loadout::Preset> undo_snap);
bool shell_bag_submit_stack_edit(const ::alvis::bag::Plan &plan, bool is_undo);
bool shell_run_backup();
std::filesystem::path shell_save_codex_dir();
} // namespace xc2::inventory
