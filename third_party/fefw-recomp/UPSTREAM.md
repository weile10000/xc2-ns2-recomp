# Provenance, and the sibling line

This directory is a fork of **`Goldoire/fefw-recomp`**, vendored into this project (tracked by the outer
repository, not a git submodule).

That repository is gone, but **the engine did not die with it.** A sibling line is alive and active at
**`metrist38/fefw-recomp`** — same engine, same game (Fire Emblem: Fortune's Weave), GPL-3.0, around 550 stars
and 300+ pull requests as of 2026-11-30. Its repository creation date predates its account, which is what a
transferred repository looks like; whether it descends from `Goldoire` by transfer or by fork, it is the same
code lineage this directory came from.

**We do not track it, and we should not try to.** The two lines share an ancestor and have both moved a long
way since; merging is not a fast-forward and never will be. What we do instead is **port selected improvements**
and record each one in `MODIFICATIONS.md`.

| | |
|---|---|
| this fork descends from | `Goldoire/fefw-recomp`, at a state before **v0.2.0** (0.1-era runtime, 380 source files under `runtime/src`) |
| sibling line | `metrist38/fefw-recomp` — active, larger, NVIDIA-heavy |
| last upstream release we know of | **v0.2.0** (2026-11-13) — `runtime/src` has **394** files |
| v0.2.0 snapshot | **kept outside the repository** (558 files, not worth the tree): `work/ref/fefw-recomp-ref-0.2.0/`, git-ignored |
| v0.2.0 archive | `<downloads>/fefw-recomp src-v0.2.0.zip` — 7,280,826 bytes, SHA-256 `d5199b6be980f3dd936941c043e18a9b0b43a62c1916732d57f1982d9d554242` |
| tag object | `aff2c65c72fd8f448542df27141dae9f84a39077` |
| licence | `LICENSE` and the upstream `LEGAL.md` (kept here) |

## Divergence, measured

Blob-by-blob against `metrist38/fefw-recomp@master`, `runtime/src` only:

| date | identical | different | only here | only there | total here |
|---|---|---|---|---|---|
| **2026-11-30** | **238** | **158** | **29** | **43** | **425** |

238 of 425 files byte-identical is far too many to be coincidence — that is the common ancestor showing
through. The 158 that differ are where both lines have done their own work. **Re-measure this before any
sync attempt**: if the identical count is falling, the lines are drifting apart and porting gets more
expensive; if it is stable or rising, the opposite.

The measurement is cheap — `git ls-tree -r HEAD -- third_party/fefw-recomp/runtime/src` on this side, the
GitHub trees API on theirs, compare blob SHAs. No clone needed.

## Porting, not merging

What has come across so far, all recorded in `MODIFICATIONS.md` with the source commit where known:

- `layout_cache` — a 256-entry direct-mapped table replacing `prog_layout`'s map + mutex (`916068c`)
- `TlCounts<N, Tag>` — per-thread counter blocks instead of one shared `std::atomic` on the hot guest path
- `opt.py` register-localisation experiments (`tregs` / `xregs` / `vregs`) — their `PERF_NOTES.md` section 2
  has the measurements that made `tregs` worth trying, and the reason it ships off by default

Their line is NVIDIA-heavy, so their `nvn` and `gfx` history is worth reading before we debug a green-team
crash from scratch.

## What v0.2.0 has that this fork does not (assessed 2026-11-14, still the useful diff snapshot)

New files: `gfx/nvn/vn_astc_gpu.cpp/.h`, `vn_astc_alpha.cpp`, `vn_bc1.cpp`, `vn_residency.cpp/.h`,
`texture_upload_readiness.h`, `gfx/haptic.cpp`, `gfx/extras/temporal_xess.cpp`, `ffx_files.cpp/.h`,
`gfx/menu_i18n.cpp`, `gfx/render_status.cpp`, `gfx/vk_layer_filter.cpp/.h`.

53 new configuration keys, in four groups:

* **texture / ASTC on the GPU**: `[gfx] astc_gpu, astc_gpu_cache, astc_gpu_cache_read, astc_gpu_ms, astc_gpu_upgrade,
  astc_bc, texture_detail, texture_eco, budget_detail_gib, pageable_memory, pressure_detail_percent, amd_overallocation`,
  `[nvn] astc_gpu_fail_test, astc_gpu_probe, astc_gpu_slow, lean_draws`
* **residency / pool**: `[gfx] residency, residency_dim, residency_percent, residency_idle_s, residency_restore_*`,
  `residency_test_budget_mb`, `[nvn] mirror_hot_copy, pool_mirror_pressure_percent, depth_pool_readiness`
* **replay hot path**: `[nvn] ubo_only_rebind, lean_ab, storage_read_copy, gfx_ssbo_readonly, push_uniforms,
  pipeline_cache_lock, int_fetch_retype`
* **diagnostics / extras**: `[gfx] disable_overwolf_layers, ui_font, ui_language`, `[diag] fail_small_pool_import,
  fail_small_vk_allocation, load_census`, `[test] crash_after_s, crash_kind`, `[dlss] xess_*`, `[fs] romfs_files, mods`

This fork has 31 keys upstream does not have, all diagnostics of ours (`earlyz`, `earlyz_mask`, `earlyz_bit`,
`cull_off_all`, `depth_off_fs`, `gob_switch1`, `barrier_keeps_pass`, `draw_occ`, …) plus `[boot] guest_relinks`.

## Why this file exists

The runtime is never fetched at build time — the vendored copy here is what this build uses, and the v0.2.0
snapshot above is the last state of the line we forked from. The *other* build inputs are fetched: CMake's
`FetchContent` pulls SDL3, Vulkan-Headers, VMA, ImGui and zstd (see `runtime/cmake/gfx_deps.cmake`), and
nxrecomp is cloned into `third_party/nxrecomp` by the user. See `docs/BUILD.md`.

Attribution lives in `LICENSE`, `LEGAL.md`, `THIRD_PARTY_NOTICES.md` and the project README. The directory
name is a vendoring convention, not a claim that this code is somebody else's.
