# Quickstart

Ten minutes from a clean clone to the title screen. If a step fails, see [Common failures](#common-failures).

## If you downloaded the release package

The release is a self-contained package: no MSVC, no Python, no .NET, no Zig — nothing to install.

1. Unzip `XC2-package-dist.zip` anywhere (491.7 MB; the game itself is unpacked next to it, about 30 GB).
2. Run `xc2-launcher.exe`.
3. **Game files**: pick the folder that holds `exefs/` and `romfs/`, or press `.nup` and pick a package; then
   press **Use these game files**.
4. **Set up** — 8–15 minutes. It recompiles the game's own code from your dump (537 translation units), links
   it, translates about 12,150 shader programs and collects the few that exist in no file. The step list and the
   log below it move the whole time; a slower machine takes longer, and it is not hung.
5. **Play**. The first launch after that compiles GPU pipelines for about 20 seconds, once per driver.

DLC is picked up from the dump automatically; saves land in `save/` next to the launcher. The launcher's own
program files live in `app/` — the first run moves them there, and an update swaps `app/` as a whole; everything
outside it (`save/`, `mods/`, `shader_cache/`, `build/`, `game/`, `work/`, `setup/`, the `.ini` files) is
yours, and no update touches it. The folder is self-contained in the file sense — setup writes
`exefs`/`romfs`/`dlc` and the launcher writes `save_dir = save`, all relative to it, so moving or renaming
it moves the game, its saves and `app/` together. It still holds your own dump; that is what makes it run.

### Play from Steam Link on Windows

After setup, add `xc2-launcher.exe` to your Steam library as a
[non-Steam game](https://help.steampowered.com/en/faqs/view/4B8B-9697-2338-40EC).
Set the shortcut's **Launch Options** to `--play`. Enable Steam Input and the Steam Overlay for the shortcut,
then open it from your Steam Link library to start XC2 directly. Add `--safe-mode` to those options when you
need to start without mods, for example `--play --safe-mode`. Steam Input remaps the controller for the game.
If inputs happen twice, disable Steam Input for this shortcut.

Everything below is the source path — clone and build it yourself.

## Before you start

| you need | why |
|---|---|
| **your own dump of the 3.0.1 program** (ExeFS + romfs) | nothing is distributed with this repository |
| Windows 10/11 x64, a Vulkan 1.3 GPU, 16 GB of RAM | the runtime renders through Vulkan |
| about 60 GB of free disk | 25.6 GB of romfs, the rest for the build |
| the toolchain | VS Build Tools, LLVM/clang-cl, CMake + Ninja, .NET 10 SDK, Vulkan SDK, Python 3.12, **PowerShell 7** |

Put the tools on `PATH`, or write a script that does and point `XC2_ENV` at it.

## 1. Clone, and get the recompiler

```powershell
git clone https://github.com/weile10000/xc2-ns2-recomp.git
cd xc2-ns2-recomp
git clone https://github.com/drakolordx7/nxrecomp.git third_party/nxrecomp
```

## 2. Drop your dump in place

```
xc2\game\xc2ns301\   main, sdk, subsdk0, subsdk1, subsdk2, subsdk3, rtld, main.npdm
```

The romfs stays wherever you keep it; the launcher reads it from `NXRT_FS_ROMFS`.

## 3. Build the runtime (once)

Two source dependencies first (the graphics shell links an ASTC transcoder):

```powershell
pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1
```

Then the two builds. Pass the compilers explicitly, or a `clang.exe` on `PATH` wins over `clang-cl` and the build
dies on MSVC-only flags.

```powershell
cmake -S third_party/fefw-recomp/runtime -B third_party/fefw-recomp/build/runtime-gfx `
      -G Ninja -DCMAKE_BUILD_TYPE=Release -DNXRT_BUILD_GFX=ON -DNXRT_BUILD_GAMES=OFF -DNXRT_BUILD_TESTS=OFF `
      -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build third_party/fefw-recomp/build/runtime-gfx --target nxrt nxrt_gfx

cmake -S third_party/fefw-recomp/runtime -B third_party/fefw-recomp/build/xc2-game-probe `
      -G Ninja -DCMAKE_BUILD_TYPE=Release -DNXRT_BUILD_GFX=ON -DNXRT_BUILD_GAMES=ON `
      -DNXRT_TEST_GAME=xc2ns2 -DNXRT_BUILD_TESTS=OFF `
      -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build third_party/fefw-recomp/build/xc2-game-probe `
      --target nxrt_game_xc2ns2_core nxrt_game_xc2ns2_data
```

`-DNXRT_BUILD_GAMES=ON` is required for the second configure: without it CMake builds only the built-in test game
and `build-boot.ps1` finds no `nxrt_game_xc2ns2_core.lib`.

## 4. Lift, compile, link

```powershell
.\tools\build\build.ps1 -Exefs xc2\game\xc2ns301 -Run:$false `
    -Modules 'main,sdk,subsdk0,subsdk1,subsdk2,subsdk3,rtld' `
    -LiftDir xc2\build\301\lift -ObjDir xc2\build\301\obj -LibDir xc2\build\301\lib
.\tools\build\build-boot.ps1 -Exefs xc2\game\xc2ns301 -OutDir xc2\build\301\boot `
    -LibDir xc2\build\301\lib -MainLib xc2\build\301\lib\main.lib -Defines XC2_MODULES_7
```

The `link failed` at the end of `build.ps1` is expected: that is the stub link, `build-boot.ps1` does the real one.

## 5. Play

```powershell
.\tools\run\play-301.cmd -60
```

The first launch compiles pipelines: about 22 seconds with no frame, then it never happens again. Logs land in
`work\logs\play-301-<time>.log`.

## Common failures

| symptom | cause |
|---|---|
| `missing module: ...\main` | the dump is not in `xc2\game\xc2ns301\`, or you passed a relative `-Exefs` from another directory |
| `no python` | Python is not on `PATH` and `XC2_PYTHON` is unset |
| `ForEach-Object : ... -Parallel` | you are on Windows PowerShell 5.1; use `pwsh` (PowerShell 7) |
| `missing ...\nxrt_game_xc2ns2_core.lib` | step 3's second `cmake` block was skipped |
| the log has no `hook` lines at all | `xc2/sites/` is missing (it ships with the repository) |
| `ExeFS not found` | same as the first row |
| the window opens and closes | read the log: a missing romfs path (`NXRT_FS_ROMFS`) is the usual cause |
| 30 fps | add `-60`; the default is the game's 30 Hz step |

## Where to go next

- [docs/BUILD.md](BUILD.md) — the full build, including how to rebuild the shader cache
- [docs/COMPATIBILITY.md](COMPATIBILITY.md) — measured frame rates and the known issues
- [docs/TROUBLESHOOTING.md](TROUBLESHOOTING.md) — it builds and runs but the screen is wrong, the driver crashes, or the frame rate is off
- [docs/ENVIRONMENT.md](ENVIRONMENT.md) — the toolchain in detail, and the pitfalls
