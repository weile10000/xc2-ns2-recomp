// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xc2::guide {
void init();

enum class FieldLinkKind { Blade, Quest, Material };
struct FieldLink {
    FieldLinkKind kind;
    uint32_t id;
    size_t site = size_t(-1);
};
std::vector<FieldLink> visible_field_links(uint32_t skill);

// Cross-module navigation hooks (e.g., from Fitting Room [Status] Affinity drawer into World Codex).
bool jump_to_monster(size_t entry_idx, bool auto_travel = false);
bool jump_to_material(uint32_t item_id, size_t site = size_t(-1));
bool jump_to_pouch(uint32_t item_id);
bool jump_to_talk(uint32_t talk_id);
bool jump_to_quest(uint32_t quest_id);
bool jump_to_blade_affinity(uint32_t blade_id);
} // namespace xc2::guide
