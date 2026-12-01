Xenoblade Chronicles 2 - Switch 2 Edition (3.0.1), static recompilation for Windows
==============================================================================

Release 0.1.4 - what changed in this version is in RELEASE-NOTES.md next to this
file (English and Chinese).

This folder is the *player package*. It contains no game files: the executable is
built on your machine from your own dump, and the shaders are translated from it.

Start here
----------
1. Run  xc2-launcher.exe
2. "Game files": pick the folder that holds exefs/ and romfs/, or press .nup and
   pick a package you made; then press "Use these game files".
3. Press "Set up". It takes 8-15 minutes (537 translation units, then about
   12,150 shader programs). The step list and the log move the whole time; it is
   not hung.
4. Press "Play".

What is in here
---------------
The first time you run the launcher it moves the program files it came with into
app/ and leaves everything else where it is. That is the layout from then on:
program files in app/, your own files at the root.

  app/tools/python            Python with the lifter inside (nothing to install)
  app/tools/build/zig         the cross compiler that builds the game
  app/tools/spirv_harness     translates the game's shaders (self-contained)
  app/tools/spirv-val         validates every translated shader
  app/tools/shader-cache      archive scan and cache builder
  app/tools/cxxfilt           demangles the game's symbol names for a crash report
  app/tools/report.py         packs the log and the settings into a report zip
  app/runtime/                the recompiler runtime (NVN/NVN2 -> Vulkan)
  app/engine/                 the setup engine (xc2_setup.py) and the shader chain
  app/xc2/                    the module lists and the stub sources the lift reads
  app/third_party/            the recompiler's headers

  xc2-launcher.exe            the launcher: game files, set up, play, settings
  xc2_boot.exe                built by Set up (the recompiled game)
  fonts/                      the face the launcher and the overlay draw with
  licenses/                   our licence and every third-party one, per tool

An update replaces app/ as a whole, and swaps the launcher, README.txt,
RELEASE-NOTES.md, fonts/ and licenses/ one file at a time. Nothing else is
written, moved or deleted: your save, your mods, your shader cache and your dump
stay exactly where they are. That is what app/ is for: an upgrade cannot cost you
a save.

Update through the launcher. If you unpack a newer zip on top of this folder
instead, the launcher notices it on the next start - it compares the package's
PAYLOAD-VERSION with the marker inside app/ - and replaces app/ with the new
files. Unpacking the same version again just clears the leftover copy away.

xc2_rt.dll, xc2_rt.map and the five FFmpeg DLLs also sit at the root, beside
xc2_boot.exe: Windows loads them from the game's own folder, so Set up copies
them out of app/runtime. xc2_boot.names joins them, written by Set up from your
own copy of the game (those symbol names are the game's, so they are never
shipped). Leave all of them there. xc2_rt.map is the runtime's symbol
table: it turns "xc2_rt.dll+0x1a2b" in a crash report into a function name, and
the runtime ignores a map that does not belong to the DLL it shipped with.

What is new in 0.1.4
--------------------
  The film decoders run on the GPU: FFmpeg + D3D11VA ships in app/runtime/ and the
  4K AV1 openings play at 30 fps where the CPU managed 8-17. A GPU without a
  hardware AV1 decoder falls back to the CPU decoders by itself.

  HDR is off by default: the film overlay has no HDR10 encode yet, so cutscenes
  came out green on an HDR display. Settings -> Video turns it back on.

  A pad answers the Switch positions - B bottom, A right, Y left, X top, where
  the game draws its Arts. Settings -> Pad switches to the letters instead.

  Cutscene sound has its own XAudio2 voice now, so CGs have sound and lip sync.

  A folder that was already set up keeps its xc2_boot.exe, and Set up copies the
  runtime DLLs beside it anyway: upgrading over an older install used to leave the
  film decoders out, and the game then failed to start (0xC0000135).
  See RELEASE-NOTES.md for the full list.

The other file on the release page
----------------------------------
  XC2-package-dist-0.1.4.zip  THIS: what you download to play
  xc2-launcher-0.1.4-src.zip  the launcher's C++/Rust/JS source, for people who
                              want to read or build the launcher. You do NOT need
                              it to play.

If something goes wrong
-----------------------
Run this and attach the zip it prints to the issue:

  app\tools\python\python.exe app\tools\report.py

It starts the game once with the diagnostics on, then packs the log, the
validation output and your settings into work\reports\report-<stamp>.zip.
No PowerShell 7, no .NET: the Python in app\tools\python runs it.

Your own files
--------------
An update never reads, moves or deletes anything in this list.

  save/                       your save data
  shader_cache/               translated shaders (rebuilt from your dump)
  build/                      what Set up generates: the lift, the objects, the
                              patched exefs, the install manifest
  mods/                       mods, in the emulator layout
  game/                       your dump, where you pointed the launcher
  exefs/ romfs/               the links Set up makes to it
  work/                       scratch: reports, prefill logs
  work/logs/                  play logs, one per session
  setup/                      the setup's own state and logs
  nxrt.ini controls.ini       the runtime settings and your pad mapping
  nxrt.log                    the runtime log of the last session
  setup.log                   the log of the last Set up

Every path here is relative to this folder, so the whole thing can be moved or
renamed and the game still finds its saves.
