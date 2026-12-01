# XC2 NS2 Recomp v0.3.4

> **Built out of love. Please support the official release and the future of the Xenoblade series.**

## Which file do I download?

| file | what it is | do I need it? |
|---|---|---|
| `XC2-package-dist-0.3.4.zip` | full player package: `0.3.4` launcher, updated `xc2_rt.dll`, `xc2_setup.py`, full toolchain | **yes** — new installs, manual upgrades, or `v0.2.2+` one-click **About → Updates** |
| `xc2-launcher-0.3.4-src.zip` | launcher source code | no |

*(Exact SHA-256 checksums are in `SHA256SUMS.txt` on the release page.)*

---

## From the community

Many thanks to the contributors who submitted high-quality PRs for rendering stability, performance, high-framerate polish, and setup reliability:

- **NVIDIA `mirror_capture` live-escape & `DEVICE_LOST` fix** ([#145](https://github.com/weile10000/xc2-ns2-recomp/pull/145), by **@gettbitgirl**)  
  Eliminated unintended mid-frame host-pointer chunk imports on `StorageBuffer` bindings, widened cross-stride vertex buffer overlap to 8 MiB, and kept unviewed VAMM chunks disjoint under `mirror_capture` to resolve RTX 40-series `VK_ERROR_DEVICE_LOST`.
- **Query batching, narrower pass barriers & structural `EarlyFragmentTests`** ([#147](https://github.com/weile10000/xc2-ns2-recomp/pull/147), by **@gettbitgirl**)  
  Batched occlusion query reports under `mirror_capture`, narrowed `ensure_pass()` conflict barriers to attachment stages, and enabled structural `EarlyFragmentTests` for light-list shaders.
- **Smooth high-framerate QTE ring interpolation** ([#140](https://github.com/weile10000/xc2-ns2-recomp/pull/140), by **@Hansnmor**)  
  Interpolates the shrinking combat QTE ring at render framerate (controlled by `[gfx] qte_ring_smooth`), making QTE timing smooth at 60 fps and above.
- **Headless shader prefill resilience** ([#159](https://github.com/weile10000/xc2-ns2-recomp/pull/159), by **@jacobswin**)  
  Made headless shader prefill tolerate cold pipeline builds during initial setup instead of aborting early.

---

## 3D Navigation & Guide Ribbon (Recommended)

- **Redesigned 3D Light-Ribbon Guide**: Rebuilt the 3D navigation ribbon shader and terrain-hugging sampling with a new subtle, flowing default theme that stays clear without cluttering the scene. Press **`Shift+F3`** in-game to cycle through ribbon styles — worth turning on and giving it a try.
- **Anti-clipping pathing & vertical links** ([#137](https://github.com/weile10000/xc2-ns2-recomp/issues/137)): Rewrote path funneling and wired climbable (`_climbing`) and elevator (`_elv`) off-mesh links to eliminate corner wall-clipping and multi-level snapping issues.
- **Localized F4 picker & Treasure Chests tab** ([#156](https://github.com/weile10000/xc2-ns2-recomp/issues/156)): Full 9-language UI following the active game language, a new read-only Treasure Chests tab with opened/unopened filtering, and a fix for framerate drops while the picker is open.
- **Launcher quick toggles**: Added matching 3D navigation and display toggles directly in the launcher.

---

## Display, GPU stability & runtime

- **AMD missing world textures & `amdvlk64.dll` crash fix** ([#162](https://github.com/weile10000/xc2-ns2-recomp/issues/162), [#163](https://github.com/weile10000/xc2-ns2-recomp/issues/163)): Added disjoint (`0`-overlap) 32 MiB on-demand VAMM chunk imports, a render-thread deferred-destroy drain & retry on same-VA pool reuse, and a larger ImGui Vulkan descriptor pool (16 → 256), which together prevent the ~5.6 GiB of upfront WDDM shared-memory pinning behind `-1000072003` (`VK_ERROR_INVALID_EXTERNAL_HANDLE`), missing terrain/world textures and the `ImGui` `-2` OOM crash. **The on-demand import is NVIDIA-only by default in this build**: on an RX 6800 XT it made the 4K AV1 DLC film flicker, and the same build with `NXRT_NVN_POOL_CHUNK_UNVIEWED=0` played it cleanly, so AMD and other vendors import those pools whole unless asked (see Known issues).
- **Adaptive ultrawide & 16:10 support**: Added 16:10, 21:9, 24:10, and 32:9 presets in both the F1 menu and launcher. 2D UI stays centered at 16:9, with clean pillarboxing/letterboxing during pre-rendered movies and loading screens.
- **Frame pacing & hardware video decode fallback**: Enabled `[xc2] frame_boundary` pacing by default on retail 3.0.1; added a per-GPU hardware decode fallback ladder with a crash guard (`hwdec.guard`, [#142](https://github.com/weile10000/xc2-ns2-recomp/issues/142), [#152](https://github.com/weile10000/xc2-ns2-recomp/issues/152), [#160](https://github.com/weile10000/xc2-ns2-recomp/issues/160)); read `[nvn] gpl` before prewarm queueing ([#154](https://github.com/weile10000/xc2-ns2-recomp/issues/154)).
- **Crash diagnostics & packaging**: Shipped the runtime linker map alongside `xc2_rt.dll` and generated guest symbol names from the local lift during setup for readable crash stacks.

---

## Installing / upgrading

- **From `v0.3.x` (recommended)**: Open the launcher → **About → Check now → Install update** (or extract `XC2-package-dist-0.3.4.zip` over the existing install folder). User data (`save/`, `mods/`, `nxrt.ini`, `shader_cache/`) is preserved. If a step needs updating, **Play** will offer **Finish upgrade**.
- **Clean install**: Extract `XC2-package-dist-0.3.4.zip` into a new empty folder, run `xc2-launcher.exe`, select your own retail 3.0.1 dump, and click **Set up**.
- **From `v0.2.x`**: A clean install is recommended; use **Play → Import saves** to bring over your saves.

---

## Known issues

- **AMD on-demand VAMM chunking is opt-in** ([#162](https://github.com/weile10000/xc2-ns2-recomp/issues/162), [#163](https://github.com/weile10000/xc2-ns2-recomp/issues/163)) — the `-1000072003` fix is in this build and covered by unit and headless Vulkan tests, but the AMD path stays off by default until the DLC-film flicker is understood (NVIDIA enables it automatically). If you still see missing terrain/world textures or `ImGui` OOM crashes on AMD, set `[nvn] pool_chunk_unviewed = true` in `nxrt.ini` and attach the latest `work/logs/play-*.log`.
- **NVIDIA DLSS black lines** ([#74](https://github.com/weile10000/xc2-ns2-recomp/issues/74)) — caused by NVIDIA App's DLSS model override; clear the override for this executable.
- **90 / 120 fps is experimental** ([#85](https://github.com/weile10000/xc2-ns2-recomp/issues/85)) — 60 fps (with or without frame generation) remains the primary tested target.
- **Supported platforms** — native **Windows 11 x64** is the primary target; **Windows 10 x64** and **Linux / SteamOS (Proton / Wine)** are best-effort.

---

## Credits & legal notice

- **Community** — thank you to everyone submitting PRs, crash reports, logs, and retests.
- **Upstream & references** — **[nxrecomp](https://github.com/drakolordx7/nxrecomp)**, `Goldoire/fefw-recomp` *(upstream removed; vendored fork kept in `third_party/fefw-recomp/`)*, **Ryujinx** (MIT), **[@capibawa](https://github.com/capibawa)** (`nxnative`), **[AksharDP/xc2-recomp](https://github.com/AksharDP/xc2-recomp)**, **[Lichii](https://github.com/zortos293/Lichii)**. Third-party libraries keep their own licences — see `licenses/` and `THIRD_PARTY_NOTICES.md`.
- **Licence** — **GPL-3.0-or-later**. Nothing here grants any rights to Nintendo's game code or assets.
- **Legal** — an independent, non-commercial fan project. Not affiliated with, sponsored by, or endorsed by Nintendo or MONOLITH SOFT. *Xenoblade Chronicles*, *Xenoblade Chronicles 2*, *Nintendo Switch* and *Nintendo Switch 2* are trademarks of Nintendo.

---

# XC2 NS2 重编译 v0.3.4

> **始于热爱，请支持正版，为了《异度神剑》系列的未来。**

## 我该下哪个文件？

| 文件 | 是什么 | 需要吗 |
|---|---|---|
| `XC2-package-dist-0.3.4.zip` | 完整玩家包：`0.3.4` 启动器、新版 `xc2_rt.dll`、`xc2_setup.py` 与完整工具链 | **要** —— 全新安装、手动覆盖升级，或 `v0.2.2+` 启动器内一键更新 |
| `xc2-launcher-0.3.4-src.zip` | 启动器源码 | 不用 |

*（精确 SHA-256 校验值见发布页的 `SHA256SUMS.txt`。）*

---

## 社区贡献（PR）

感谢各位社区贡献者在渲染稳定性、性能优化、高帧率体验与安装流程上提交的高质量 PR：

- **修复 NVIDIA 显存镜像逃逸与设备丢失**（[#145](https://github.com/weile10000/xc2-ns2-recomp/pull/145)，感谢 **@gettbitgirl**）  
  消除 `mirror_capture` 下 StorageBuffer 绑定误触发的帧中主机内存导入，将跨步长顶点缓冲重叠区扩至 8 MiB，并保持非视图 VAMM 分块零重叠，修复 RTX 40 系显卡上的 `VK_ERROR_DEVICE_LOST`。
- **遮挡查询批处理、收窄同步屏障与结构化 `EarlyFragmentTests`**（[#147](https://github.com/weile10000/xc2-ns2-recomp/pull/147)，感谢 **@gettbitgirl**）  
  合并 `mirror_capture` 下的查询回报、将 `ensure_pass()` 冲突屏障收窄至附件阶段，并为光源列表着色器启用结构化 `EarlyFragmentTests`。
- **高帧率 QTE 圆环平滑插值**（[#140](https://github.com/weile10000/xc2-ns2-recomp/pull/140)，感谢 **@Hansnmor**）  
  按渲染帧率对战斗 QTE 收缩圆环进行插值（可通过 `[gfx] qte_ring_smooth` 控制），60fps 及以上帧率下判定提示更顺滑跟手。
- **无头着色器预热冷管线容错**（[#159](https://github.com/weile10000/xc2-ns2-recomp/pull/159)，感谢 **@jacobswin**）  
  使首次安装的无头着色器预热能够容忍冷管线构建，不再过早中断。

---

## 3D 导航与引导线（推荐开启体验）

- **全新 3D 光带引导线**：重写了 3D 导航引导线的着色表现与贴地采样逻辑，默认启用全新流光主题，行进时的方向指引更自然克制、不遮挡画面；游戏中可随时按 **`Shift+F3`** 切换多种引导线样式，推荐打开亲自试试。
- **寻路防穿墙与垂直通行修复**（[#137](https://github.com/weile10000/xc2-ns2-recomp/issues/137)）：重写寻路漏斗算法并接入攀爬（`_climbing`）与电梯（`_elv`）离线连接，修复转角穿墙与多层落差错位。
- **F4 导航面板多语言与宝箱检索**（[#156](https://github.com/weile10000/xc2-ns2-recomp/issues/156)）：面板随游戏语言自动切换（支持 9 种语言），新增只读“宝箱”分页及已开/未开状态筛选，并修复开启面板时的掉帧问题。
- **启动器快捷开关**：在启动器内同步提供 3D 导航与显示相关开关。

---

## 显示、稳定性与运行时修复

- **AMD 显卡纹理缺失与 `amdvlk64.dll` 闪退修复**（[#162](https://github.com/weile10000/xc2-ns2-recomp/issues/162)、[#163](https://github.com/weile10000/xc2-ns2-recomp/issues/163)）：加入零重叠按需 32 MiB VAMM 分块导入、同地址内存池复用时的延迟销毁排空与自动重试，并将 ImGui 描述符池扩容至 256，共同避免启动时一次性钉死约 5.6 GiB 共享主机显存而触发 `-1000072003`（`VK_ERROR_INVALID_EXTERNAL_HANDLE`）地形/场景纹理缺失，以及随后 `ImGui` 报 `-2` OOM 导致的 `amdvlk64.dll` 崩溃。**本版在 AMD 等非 NVIDIA 显卡上默认关闭按需分块导入**：在 RX 6800 XT 上开启时 4K AV1 DLC 影片会闪屏，而同一构建设置 `NXRT_NVN_POOL_CHUNK_UNVIEWED=0` 后播放正常，因此这些显卡改为整块导入（详见「已知问题」）。
- **自适应超宽屏与 16:10 支持**：在 F1 菜单与启动器中新增 16:10、21:9、24:10、32:9 分辨率预设；2D UI 自动保持 16:9 居中，预渲染过场与加载画面自动补黑边。
- **帧步调与视频硬件解码回退**：零售 3.0.1 默认开启帧边界步调（`[xc2] frame_boundary`）；为过场影片硬件解码新增按显卡分级的自动回退阶梯与崩溃守卫（`hwdec.guard`，[#142](https://github.com/weile10000/xc2-ns2-recomp/issues/142)、[#152](https://github.com/weile10000/xc2-ns2-recomp/issues/152)、[#160](https://github.com/weile10000/xc2-ns2-recomp/issues/160)）；提前读取 `[nvn] gpl` 避免预热日志误导（[#154](https://github.com/weile10000/xc2-ns2-recomp/issues/154)）。
- **诊断与打包改进**：随包附带运行时符号表，安装阶段自动生成本地客户机符号名，崩溃报告堆栈更清晰易读。

---

## 安装与升级

- **从 `v0.3.x` 升级（推荐）**：启动器内 **关于 → 立即检查 → 安装更新**（或直接用 `XC2-package-dist-0.3.4.zip` 覆盖解压到原目录）。存档、Mod、`nxrt.ini` 与着色器缓存均会保留；若需要补跑更新步骤，**「游玩」** 按钮会提示 **「完成升级」**。
- **全新安装**：将 `XC2-package-dist-0.3.4.zip` 解压到新的空文件夹，运行 `xc2-launcher.exe`，选择你自己的 3.0.1 正版镜像后点击 **「开始配置」**。
- **从 `v0.2.x` 升级**：建议全新安装，再通过 **游玩 → 导入存档** 迁移进度。

---

## 已知问题

- **AMD 按需 VAMM 分块改为可选开启**（[#162](https://github.com/weile10000/xc2-ns2-recomp/issues/162)、[#163](https://github.com/weile10000/xc2-ns2-recomp/issues/163)）——`-1000072003` 的修复已在本版中并通过单元测试与无头 Vulkan 回归，但 AMD 路径默认关闭，待 DLC 影片闪屏问题查清后再恢复；NVIDIA 仍自动开启。AMD 玩家若仍遇到地形/场景纹理缺失或 `ImGui` OOM 崩溃，可在 `nxrt.ini` 设置 `[nvn] pool_chunk_unviewed = true`，并附上最新 `work/logs/play-*.log`。
- **NVIDIA DLSS 黑线**（[#74](https://github.com/weile10000/xc2-ns2-recomp/issues/74)）——由 NVIDIA App 的 DLSS 模型覆盖引起，请为本程序清除覆盖设置。
- **90 / 120 fps 仍为实验性支持**（[#85](https://github.com/weile10000/xc2-ns2-recomp/issues/85)）——60 fps（含/不含帧生成）仍是主要测试与推荐档位。
- **支持平台**——以原生 **Windows 11 x64** 为主要目标，**Windows 10 x64** 与 **Linux / SteamOS（Proton / Wine）** 为尽力支持。

---

## 致谢与法律声明

- **社区**——感谢所有提交 PR、日志、报错与复测反馈的玩家和开发者。
- **上游与参考项目**——**[nxrecomp](https://github.com/drakolordx7/nxrecomp)**、`Goldoire/fefw-recomp` *（原仓库已下线，派生副本保留于 `third_party/fefw-recomp/`）*、**Ryujinx**（MIT）、**[@capibawa](https://github.com/capibawa)**（`nxnative`）、**[AksharDP/xc2-recomp](https://github.com/AksharDP/xc2-recomp)**、**[Lichii](https://github.com/zortos293/Lichii)**。第三方库保留各自许可证，详见 `licenses/` 与 `THIRD_PARTY_NOTICES.md`。
- **许可证**——**GPL-3.0-or-later**。本项目不授予任何任天堂游戏代码或资源的权利。
- **法律声明**——本项目为独立的非商业同人技术项目，与任天堂或 MONOLITH SOFT 无任何关联、赞助或背书关系。*Xenoblade Chronicles*、*Xenoblade Chronicles 2*、*Nintendo Switch* 与 *Nintendo Switch 2* 为任天堂商标。
