// SPDX-License-Identifier: GPL-3.0-or-later
// Step 2A Sub-module 1: Modern Multi-Slot Save System for ConduitRT Quick Hub.
// Features:
//   - Direct Native Async Save (triggers XC2 3.0.1 f_710063cbc0(0x16), zero menu popup)
//   - Independent Rolling Auto-Save (5 rolling slots: Post-Battle / Map-Change / Periodic)
//   - Seamless Double-Click Direct Load / Hot-Load (returnTitle -> disk reload -> auto-Continue)
//   - Rich 16:9 clean scene thumbnails (320x180 PNG), localized map name, chapter/NG+, playtime,
//     lead level, active party diamond portraits (face.wilay), 32 manual slots, and slot lock.
// Zero .sav byte mutations; zero sites-main.txt / relift changes; strictly gated by [xc2] ui_conduit.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "ui/xc2_codex_progress.h"

namespace xc2::saves {

struct SaveInitDeps {
    uint64_t main_base = 0;
    // Resolves a live FLD_maplist map_id to a localized Titan/scene name (e.g. "古拉").
    std::function<std::string(uint32_t)> resolve_map_name;
    // Resolves a bf2savefile.sav+0x14 SYS_MapJumpList/EvList row ID to a localized Titan/scene name.
    std::function<std::string(uint32_t)> resolve_mapjump_name;
};

void init(SaveInitDeps deps);
void arm_301(uint64_t main_base, const std::string& main_file);
void shutdown();
// Main-story map for browsing, independent of save/party mutation gates.
uint32_t guide_field_map();
// One atomic snapshot. A new visit to the same map has a different token.
struct CodexField {
    uint64_t token{};
    uint32_t map() const { return static_cast<uint32_t>(token); }
    bool torna() const { return (token >> 32) & 1; }
};
CodexField codex_field();
// Stable across field loads, invalidated by title/load transitions.
uint64_t travel_session();
bool travel_position(uint64_t visit, float &x, float &y, float &z);
struct TravelRequest {
    uint64_t visit = 0;          // live CodexField token
    uint64_t serial = 0;         // monotonic request ID for matching cancellation
    uint32_t target_map = 0;     // FLD_maplist row ID (destination Titan/map)
    uint32_t landmark_row = 0;   // <res>_FLD_LandmarkPop row ID (1-based)
    uint32_t menu_group = 0;     // MNU_MapGroup row ID
    uint32_t jump_id = 0;        // SYS_MapJumpList MAPJUMPID
    uint32_t msg_id = 0;         // fld_landmark MSGID (for native confirm dialog title)
    bool auto_confirm = true;    // Level 1: open native confirm dialog if natively permitted
};
void request_travel_menu(uint64_t visit);
bool request_travel_target(const TravelRequest& req);
uint64_t travel_cancelled_serial();
uint64_t travel_completed_serial();
// Read-only live GfData (in-game) or disk bf2savefile.sav (title screen) progress snapshot for World Codex.
xc2::codex::LiveProgressSnapshot codex_progress_snapshot();
uint64_t codex_progress_rev();

}  // namespace xc2::saves
