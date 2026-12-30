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
} // namespace xc2::inventory
