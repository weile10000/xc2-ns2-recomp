// SPDX-License-Identifier: GPL-3.0-or-later
// xc2_boot: the first real runtime harness for Xenoblade Chronicles 2 (Switch 2 Edition).
//
// It does what the console's loader does, in the order the FEFW base documents:
//   1. map the four NSOs (rtld, main, subsdk0, sdk) at the bases the lifter baked into the generated code,
//   2. register the lifted module tables with the runtime (each library carries the ABI version it was built with),
//   3. link: the runtime's linker ([boot] link = host) or the game's own rtld (link = rtld),
//   4. adopt the host main thread as the guest main thread,
//   5. enter rtld at offset 0 with x0 = 0, x1 = the main thread handle.
//
// Graphics is off in this build ([boot] nvn = 0): the goal is the first SVC / host_import, not a frame.
//
//   xc2_boot --exefs DIR [--link host|rtld] [--max-seconds N] [--log FILE]
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <string>

#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/extras.h"
#include "nxrt/render_quality.h"
#include "nxrt/dispatch.h"
#include "nxrt/fiber.h"
#include "nxrt/frame_limiter.h"
#include "nxrt/gauge.h"
#include "nxrt/hooks.h"
#include "nxrt/input.h"
#include "nxrt/input_source.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "nxrt/movie_vdec.h"
#include "nxrt/nxmodule.h"
#include "nxrt/runtime.h"
#include "nxrt/services_api.h"
#include "nxrt/svc.h"
#include "nxrt/gfx.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/nvn.h"
#include "nxrt/nvn_backend.h"
#include "nxrt/platform.h"
#include "nxrt/play.h"

#include <memory>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xc2ns2/xc2ns2_game.h"
#include "xc2_modules.h"
#include "xc2_gfx_enhance.h"
#include "xc2_nav_overlay.h"
#include "xc2_party_overlay.h"
#include "xc2_party_switch.h"
#include "xc2_wardrobe.h"
#include "xc2_prompts.h"
#include "xc2_toon_grad.h"
#include "voice/xc2_voice_overlay.h"

#include "play_types.h"

// ---- the keyboard/mouse scheme the game starts with ---------------------------------------------------------------
// Play mode already feeds the binding engine (src/gfx/play/play_engine.h) from the SDL event pump and merges its
// Switch-pad output into every snapshot, for any game. XC2 had no factory bindings, so the engine had nothing to
// apply and the hardcoded keys in LiveInput below were the only way in. These are the defaults a fresh controls.ini
// is written with, and every one of them can be changed in the F1 page (controls.ini is the file that page edits).
static const char* const kXc2SettingsText = R"INI(
[meta]
defaults_rev = 14

[bindings.all]
# movement: WASD and the arrow keys
W = move_forward
S = move_back
A = move_left
D = move_right
Up = move_forward
Down = move_back
Left = move_left
Right = move_right
# camera by keyboard; the mouse drives the stick separately (see LiveInput)
I = look_up
K = look_down
J = look_left
L = look_right
# attack / confirm (A): E, and the left mouse button the way a PC port does it
E = btn_a
Mouse1 = btn_a
Return = btn_a
# jump / cancel (B)
Space = btn_b
Backspace = btn_b
Escape = btn_b
# lock-on (R): F. It used to be the right mouse button, but that button is the natural cancel in a menu (see [bindings.menu] in the
# settings file), and one button cannot be both without a menu/field context this game did not have.
# the face buttons on the number row; Q/R page the arts palette (ZL/ZR)
1 = btn_y
2 = btn_a
3 = btn_b
4 = btn_x
Q = btn_zl
R = btn_zr
# the shoulders; F is the lock-on above, so the left shoulder sits on G
G = btn_l
F = btn_r
# menu (Tab), map / minus (V); Esc stays cancel (B), which is what people expect. M carries the left-stick click.
Tab = btn_plus
V = btn_minus
M = btn_lstick
# the wheel scrolls up/down; Z/C drive d-pad left/right (blade switch, party commands, menus)
WheelUp = dpad_up
WheelDown = dpad_down
Z = dpad_left
C = dpad_right
# stick clicks (the left one sits on M, see above)
Left Ctrl = btn_rstick
# on-the-fly party leader switch: [ / ] cycle Driver, ; / ' cycle Blade (field)
[ = set_a_1
] = set_a_2
; = set_a_3
' = set_a_4

[bindings.menu]
# Keyboard/mouse only: play mode picks this context from the game's own menu state, and a pad never sees it. One physical key then
# means two things - A/D select in a menu and move in the field, the right button cancels in a menu and does nothing in the field
# (lock-on is F) - and the wheel sends both axes, because a vertical list ignores left/right and a horizontal row ignores up/down.
# Both wheel directions are listed here: a binding of this section replaces the [bindings.all] one for the same input.
WheelUp = dpad_up
WheelUp = dpad_left
WheelDown = dpad_down
WheelDown = dpad_right
A = dpad_left
D = dpad_right
Mouse3 = btn_b

[mouse]
# The mouse drives the camera and its buttons are bound above, so it must not also act as a menu pointer: with
# menu_cursor on, the game's touch path takes the left click before the binding sees it, and Mouse1 = btn_a does
# nothing (issue #69). Set it back to 1 to use the mouse as a pointer in menus.
menu_cursor = 0

[display]
# 16x anisotropic filtering keeps angled ground/distant textures sharp at negligible GPU cost (issue #79).
anisotropy = 16
)INI";

// The `all` layer, not `play`: play mode takes the engine's context from the game table's frame callback, and XC2
// declares no frame-step site, so the context never leaves `menu` - a `play` binding would never apply.
//
// controls.ini files written before those bindings existed carry empty [bindings.*] sections, and an empty section
// means "this file is the whole truth", so the factory text above never reaches them. The additions are what play
// mode appends to such a file (defaults_rev 3 -> 4), keeping the old one as .bak.
static const nxrt::play::GameDefaultAddition kXc2Additions[] = {
    {7, nxrt::play::Ctx::All, "W", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "S", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "A", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "D", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "Up", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "Down", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "Left", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "Right", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "I", nxrt::play::Act::LookUp},
    {7, nxrt::play::Ctx::All, "K", nxrt::play::Act::LookDown},
    {7, nxrt::play::Ctx::All, "J", nxrt::play::Act::LookLeft},
    {7, nxrt::play::Ctx::All, "L", nxrt::play::Act::LookRight},
    {7, nxrt::play::Ctx::All, "E", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Mouse1", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Return", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Space", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Backspace", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Escape", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Mouse3", nxrt::play::Act::BtnR},
    {11, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnLStick},
    {10, nxrt::play::Ctx::All, "WheelUp", nxrt::play::Act::DpadUp},
    {10, nxrt::play::Ctx::All, "WheelDown", nxrt::play::Act::DpadDown},
    {13, nxrt::play::Ctx::All, "Z", nxrt::play::Act::DpadLeft},
    {13, nxrt::play::Ctx::All, "C", nxrt::play::Act::DpadRight},
    {13, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnMinus},
    {9, nxrt::play::Ctx::All, "1", nxrt::play::Act::BtnY},
    {9, nxrt::play::Ctx::All, "2", nxrt::play::Act::BtnA},
    {9, nxrt::play::Ctx::All, "3", nxrt::play::Act::BtnB},
    {9, nxrt::play::Ctx::All, "4", nxrt::play::Act::BtnX},
    {7, nxrt::play::Ctx::All, "Q", nxrt::play::Act::BtnZL},
    {7, nxrt::play::Ctx::All, "R", nxrt::play::Act::BtnZR},
    {7, nxrt::play::Ctx::All, "F", nxrt::play::Act::BtnL},
    {7, nxrt::play::Ctx::All, "G", nxrt::play::Act::BtnR},
    {7, nxrt::play::Ctx::All, "Tab", nxrt::play::Act::BtnPlus},
    {7, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnMinus},
    {8, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnLStick},
    {7, nxrt::play::Ctx::All, "Left Ctrl", nxrt::play::Act::BtnRStick},
    {14, nxrt::play::Ctx::All, "[", nxrt::play::Act::SetA1},
    {14, nxrt::play::Ctx::All, "]", nxrt::play::Act::SetA2},
    {14, nxrt::play::Ctx::All, ";", nxrt::play::Act::SetA3},
    {14, nxrt::play::Ctx::All, "'", nxrt::play::Act::SetA4},
};

// Readable names for the slots the F1 rebind page lists. The settings-file key stays act_info(a).name ("btn_a"); these
// are only what the page shows, so "1 = Y" reads as "Y" and "Mouse3 = R" as "锁定 (R)".
static const nxrt::play::GameActLabel kXc2Labels[] = {
    {nxrt::play::Act::MoveForward, "前进", "移动"},
    {nxrt::play::Act::MoveBack, "后退", "移动"},
    {nxrt::play::Act::MoveLeft, "左移", "移动"},
    {nxrt::play::Act::MoveRight, "右移", "移动"},
    {nxrt::play::Act::LookUp, "视角上", "视角"},
    {nxrt::play::Act::LookDown, "视角下", "视角"},
    {nxrt::play::Act::LookLeft, "视角左", "视角"},
    {nxrt::play::Act::LookRight, "视角右", "视角"},
    {nxrt::play::Act::BtnA, "确认 / 攻击 (A)", "按键"},
    {nxrt::play::Act::BtnB, "取消 / 跳跃 (B)", "按键"},
    {nxrt::play::Act::BtnX, "X", "按键"},
    {nxrt::play::Act::BtnY, "Y", "按键"},
    {nxrt::play::Act::BtnL, "L", "按键"},
    {nxrt::play::Act::BtnR, "锁定 (R)", "按键"},
    {nxrt::play::Act::BtnZL, "ZL (技能盘翻页)", "按键"},
    {nxrt::play::Act::BtnZR, "ZR (技能盘翻页)", "按键"},
    {nxrt::play::Act::BtnPlus, "菜单 (+)", "按键"},
    {nxrt::play::Act::BtnMinus, "地图 (-)", "按键"},
    {nxrt::play::Act::BtnLStick, "左摇杆按下", "按键"},
    {nxrt::play::Act::BtnRStick, "右摇杆按下", "按键"},
    {nxrt::play::Act::DpadUp, "十字键 上", "按键"},
    {nxrt::play::Act::DpadDown, "十字键 下", "按键"},
    {nxrt::play::Act::DpadLeft, "十字键 左", "按键"},
    {nxrt::play::Act::DpadRight, "十字键 右", "按键"},
    {nxrt::play::Act::SetA1, "上一名御刃者 / Prev Driver", "队伍"},
    {nxrt::play::Act::SetA2, "下一名御刃者 / Next Driver", "队伍"},
    {nxrt::play::Act::SetA3, "上一名异刃 / Prev Blade", "队伍"},
    {nxrt::play::Act::SetA4, "下一名异刃 / Next Blade", "队伍"},
};

static const nxrt::play::GameVocabulary& xc2_vocabulary() {
    static const nxrt::play::GameVocabulary v = [] {
        nxrt::play::GameVocabulary g;
        g.labels = kXc2Labels;
        g.label_count = static_cast<unsigned>(sizeof kXc2Labels / sizeof kXc2Labels[0]);
        return g;
    }();
    return v;
}
// Settings a later revision changed, for a controls.ini that still holds the old factory value: the mouse pointer
// (rev 12) was on by default until the keyboard/mouse scheme made it take the left click.
static const nxrt::play::GameDefaultChange kXc2Changes[] = {
    {12, "mouse", "menu_cursor", "1", "0"},
    {13, "display", "anisotropy", "0", "16"},
};

// Title-registered live toggles rendered inside the F1 Gameplay / Extras tab (no XC2-specific UI hardcoded in fefw-recomp).
static const nxrt::play::GameToggle kXc2Toggles[] = {
    {
        "party_sw",
        "xc2",
        "party_switch",
        false,
        "即时切换队伍领袖",
        "Party leader switching",
        "开启：按住 LB + 面按钮（键盘绑定在「控制」页）在大地图与战斗中切换御刃者 / 异刃，并短暂屏蔽被占用的面按钮。"
        "关闭：完全恢复原版输入，避免与使用 LB+A（South）的金手指（如月球跳）冲突。写入 [xc2] party_switch，实时生效。",
        "On: hold LB + face buttons (keyboard binds are on the Controls tab) to cycle Drivers / Blades "
        "in the field and in battle; those face buttons are masked while LB is held. Off: stock input only, "
        "so cheats that use LB+South (e.g. moonjump) are not intercepted. Writes [xc2] party_switch; applies live.",
        "即时切队已开启",
        "Party leader switching on",
        "即时切队已关闭（原版输入）",
        "Party leader switching off (stock input)",
        true,
    },
    {
        "wardrobe",
        "xc2",
        "wardrobe",
        false,
        "衣橱",
        "Wardrobe",
        "开启：在下方为每位御刃者与异刃选择服装，在大地图上立即生效（战斗或过场动画中则在结束后生效）。"
        "纯外观：不会装备或卸下任何物品，也不写入存档。注意：列表包含后期队员与剧情/DLC 服装，仅在可接受剧透和提前解锁时开启。"
        "关闭：服装重新由游戏决定（饰品、辅助核心、「新造型」选项）。写入 [xc2] wardrobe，实时生效。",
        "On: pick each Driver's and Blade's outfit in the rows below; it shows in the field right away (after the "
        "battle or cutscene if one is running). Purely visual: nothing is equipped or removed and the save is not "
        "written. Note: lists late-game party members and story/DLC outfits - only enable if you are okay with "
        "spoilers and early unlocks. Off: outfits follow the game again (accessories, Aux Cores, the New Style "
        "option). Writes [xc2] wardrobe; applies live.",
        "衣橱已开启",
        "Wardrobe on",
        "衣橱已关闭（服装由游戏决定）",
        "Wardrobe off (outfits follow the game)",
        true,
    },
    {
        "draw_dist",
        "xc2",
        "draw_distance",
        false,
        "高画质视距增强（LOD / NPC）",
        "Extended draw distance (LOD / NPCs)",
        "开启：提高地形模型与道具的 LOD 距离（含 360 米防远景过载上限），并提高 NPC/人群/实体的生成与消失距离（[xc2] lod_dist_mult / npc_dist_mult）。"
        "防隐身保护下城镇 NPC 带池保护；写入 [xc2] draw_distance，实时生效。",
        "On: scales model and prop LOD distances (with a 360 m smart cap) and the NPC / crowd / entity spawn and despawn distances ([xc2] lod_dist_mult / npc_dist_mult). "
        "Town NPC pools are guarded; writes [xc2] draw_distance, applies live.",
        "高画质视距增强已开启",
        "Extended draw distance on",
        "高画质视距增强已关闭（原版视距）",
        "Extended draw distance off (stock)",
        true,
    },
};

static const nxrt::play::GameDefaults& xc2_play_defaults() {
    static const nxrt::play::GameDefaults d = [] {
        nxrt::play::GameDefaults g;
        g.settings_text = kXc2SettingsText;
        g.defaults_rev = 14;
        g.additions = kXc2Additions;
        g.addition_count = static_cast<unsigned>(sizeof kXc2Additions / sizeof kXc2Additions[0]);
        g.vocabulary = &xc2_vocabulary();
        g.changes = kXc2Changes;
        g.change_count = static_cast<unsigned>(sizeof kXc2Changes / sizeof kXc2Changes[0]);
        g.toggles = kXc2Toggles;
        g.toggle_count = static_cast<unsigned>(sizeof kXc2Toggles / sizeof kXc2Toggles[0]);
        g.choices = xc2::wardrobe::f1_choices(&g.choice_count);
        return g;
    }();
    return d;
}

static const nxrt::game::Info& xc2_game_info() {
    static const nxrt::game::Info info = [] {
        nxrt::game::Info g = nxrt::games::xc2ns2::core_info();
        g.play_defaults = &xc2_play_defaults();
        return g;
    }();
    return info;
}

// The build the log reports. Both build paths fill this in: tools\build\build-boot.ps1 and xc2\release\CMakeLists.txt
// run `git describe --tags --always --dirty`, so a player's log says which build ran (tag, commit, and whether the
// tree was dirty) instead of a literal that goes stale the moment a release ships.
#ifndef XC2_BUILD_STAMP
#define XC2_BUILD_STAMP "dev"
#endif

extern "C" {
void xc2_opus301_install();    // x2_opus301.cpp: hardware Opus -> the sdk's software OpusDecoder (HANDOVER 90)
void xc2_audio301_install();   // x2_audio301.cpp: nn::audio OutputStream -> the runtime's audio sink (HANDOVER 90)
#ifndef XC2_RT_DLL
// The lifted modules live in the player's exe, not in this DLL: see xc2_modules.h.
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_rtld_abi;
#ifdef XC2_MODULES_7
// The retail 3.0.1 ExeFS carries three more modules (HANDOVER 89): subsdk1 (42 MB, mostly a 34 MB data segment), subsdk2
// (18 MB rodata) and subsdk3. They are linked only when the build passes -Defines XC2_MODULES_7, so the dev/playable exe
// (4 modules) keeps building from the same source.
extern const NxModule nxmod_subsdk1, nxmod_subsdk2, nxmod_subsdk3;
extern const uint32_t nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_subsdk3_abi;
#endif
#endif  // XC2_RT_DLL
}

namespace {

static uint32_t g_main_handle = 0;   // set after main_thread_adopt; the SDK boot-parameter hook needs it

constexpr uint64_t kMainBase = 0x7100000000ull;

// Module bases, filled from the table the exe hands over. File scope because the hook callbacks below are plain
// function pointers and cannot capture anything.
static uint64_t g_main_base = 0, g_sdk_base = 0, g_rtld_base = 0;

// The module table: the exe owns it (it links the lifted libraries) and the DLL is handed it, so a small range
// wrapper lets the loop below read the same in both builds.
struct ModuleTable {
    const ModEntry *first;
    int count;
    const ModEntry *begin() const { return first; }
    const ModEntry *end() const { return first + count; }
};

#ifdef XC2_RT_DLL
static const ModEntry *g_modules = nullptr;
static int g_module_count = 0;
extern "C" __declspec(dllexport) void xc2_rt_set_modules(const ModEntry *mods, int count) {
    g_modules = mods;
    g_module_count = count;
}
static ModuleTable module_table() { return ModuleTable{g_modules, g_module_count}; }
#else
// The console loader's order: rtld first (it is the entry), then main, the subsdks, sdk.
#ifdef XC2_MODULES_7
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"subsdk1", &nxmod_subsdk1, &nxmod_subsdk1_abi},
    {"subsdk2", &nxmod_subsdk2, &nxmod_subsdk2_abi},
    {"subsdk3", &nxmod_subsdk3, &nxmod_subsdk3_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#else
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#endif
static ModuleTable module_table() { return ModuleTable{kModules, int(sizeof(kModules) / sizeof(kModules[0]))}; }
#endif  // XC2_RT_DLL

[[noreturn]] void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    nxrt::log_flush();
    // A start-up failure must not run teardown. By the time die() is reachable the NVN back end is up and the shader
    // preload has six threads running, and their static destructors abort() inside std::exit - so the process died with
    // 0xC0000409 instead of 2 and the line above was the only clue (issue #122: setup reported "prefill crashed
    // (0xC0000409)" and the real reason, "module file not found: <exefs>\\rtld", sat on a stderr the setup discarded).
    std::_Exit(2);
}

bool file_exists(const std::string &p) {
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// SDL3: the pad state (and newly plugged pads) only move when its event queue is pumped, which nothing does for this
// game; the live source pumps it below. No SDL header here, only the two calls that are needed.
extern "C" void SDL_UpdateGamepads(void);

// Nothing pumps SDL's queue for this game, so window and pad events would pile up forever. Pump it from the input
// source on a 5 ms rhythm: it keeps the pad state fresh, opens pads that were plugged in, and makes the close button and
// Alt+F4 work. XC2_NO_SDL_PUMP=1 leaves it alone (then only the keyboard is live).
void pump_platform_events(bool any_pad) {
    static const bool off = std::getenv("XC2_NO_SDL_PUMP") != nullptr;
    if (off) return;
    static std::chrono::steady_clock::time_point next{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + (any_pad ? std::chrono::milliseconds(5) : std::chrono::milliseconds(500));   // discovery can be slow
    nxrt::platform::pump_events(false, 0);
    if (nxrt::platform::quit_requested()) {
        NXLOG_I("input", "window close requested: exiting");
        nxrt::log_flush();
        std::_Exit(0);
    }
}

nxrt::gfx::Renderer *g_renderer = nullptr;   // for the F12 screenshot hotkey

// ---- live input: keyboard and the first gamepad ---------------------------------------------------------------
// The base runtime puts its real input into the hid service from play mode, and play mode pumps the SDL queue on the
// game's main thread - a site XC2 never declares ("the game lists no frame-step sites", docs/FORK-PLAN). So the SDL
// queue is never pumped and its input source never updates: the window shows a game that ignores the keyboard.
// The hid service samples an InputSource every 5 ms from its own thread, so this source reads the state itself:
//   keyboard  Win32 GetAsyncKeyState (thread safe, needs no SDL; only while the window has the focus)
//   gamepad   platform::gamepad_poll (SDL's cached pad state, refreshed here with SDL_UpdateGamepads)
// XC2_PRESS presses stay on top of it, so a scripted run and a human can drive one process. XC2_NO_INPUT=1 turns the
// live part off (a scripted run that must not see the keyboard).
void route_record(const nxrt::hid::InputSnapshot &s);   // XC2_ROUTE_OUT (see "replay routes" below)

class LiveInput final : public nxrt::hid::ManualInputSource {
public:
    void poll(nxrt::hid::InputSnapshot &out) override {
        nxrt::hid::ManualInputSource::poll(out);   // scripted presses / connected pads from the harness
        live(out);
        route_record(out);                         // what the game saw, for XC2_ROUTE_OUT
    }

private:
    static bool down(int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; }
    // A hotkey is polled once per presented frame, so a quick tap can fall between two polls (20-30 fps in the port). The low
    // bit is set when the key went down since the previous call and is cleared by it, which catches that tap.
    static bool tapped(int vk) { return (::GetAsyncKeyState(vk) & 0x0001) != 0; }
    void live(nxrt::hid::InputSnapshot &out);

    unsigned shots = 0;
    int f12_left = 0;              // frames still to write from one F12 press (NXRT_SHOT_BURST)
    std::vector<uint8_t> shot_raw_buf;     // NXRT_SHOT_RAW: the last captured frame, RGBA
    uint32_t shot_raw_w = 0, shot_raw_h = 0;
    bool shot_raw_have = false;
    unsigned shot_raw_idx = 0;
    void write_raw_frame();
    bool f12_was_down = false;
    bool f3_was_down = false;
    bool f11_was_down = false;
};

// Half resolution, raw RGBA, header of two uint32 (w, h): a burst that comes out in order and consecutive.
void LiveInput::write_raw_frame() {
    if (shot_raw_w < 2 || shot_raw_h < 2) return;
    // The capture fills the vector and the dimensions together; anything else means a frame was skipped and the two no
    // longer describe each other. Reading it without this check faulted at once (2026-11-21).
    const size_t want = static_cast<size_t>(shot_raw_w) * shot_raw_h * 4;
    if (shot_raw_buf.size() != want) {
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_E("input", "raw burst: buffer %zu bytes, but %ux%u needs %zu: skipped", shot_raw_buf.size(), shot_raw_w, shot_raw_h, want);
        }
        return;
    }
    const uint32_t w = shot_raw_w / 2, h = shot_raw_h / 2;
    std::vector<uint8_t> half(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* r0 = shot_raw_buf.data() + static_cast<size_t>(2 * y) * shot_raw_w * 4;
        const uint8_t* r1 = r0 + static_cast<size_t>(shot_raw_w) * 4;
        uint8_t* o = half.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x)
            for (int c = 0; c < 4; ++c)
                o[x * 4 + c] = static_cast<uint8_t>((r0[static_cast<size_t>(2 * x) * 4 + c] + r0[static_cast<size_t>(2 * x + 1) * 4 + c] +
                                                     r1[static_cast<size_t>(2 * x) * 4 + c] + r1[static_cast<size_t>(2 * x + 1) * 4 + c]) / 4);
    }
    CreateDirectoryA("shots_raw", nullptr);
    char path[64];
    std::snprintf(path, sizeof path, "shots_raw\\frame_%04u.bin", shot_raw_idx++);
    if (FILE* f = std::fopen(path, "wb")) {
        const uint32_t head[2] = {w, h};
        std::fwrite(head, sizeof head, 1, f);
        std::fwrite(half.data(), 1, half.size(), f);
        std::fclose(f);
    }
}

void LiveInput::live(nxrt::hid::InputSnapshot &out) {
    using namespace nxrt::hid;
    // Apply the PBR master switches ([pbr] lighting / [pbr] world, F1 > Graphics) before any input work, so a headless
    // run applies them too. Edge-triggered, so panel edits between switch changes are kept.
    nxrt::extras::pbr_sync_toggles();
    static const bool off = std::getenv("XC2_NO_INPUT") != nullptr;
    if (off) return;
    int kx = 0, ky = 0, klx = 0, kly = 0;       // keyboard sticks (full deflection)
    uint64_t kb = 0;
    bool mouse_moved = false;                   // the mouse counts moved this poll (for [prompts] style = auto)
    // Keys belong to the window that has the focus. SDL's own focus flag never changes here (nothing pumps its event
    // queue), so ask Win32 for the foreground window: the same answer without needing an event pump.
    const HWND own = static_cast<HWND>(nxrt::platform::native_hwnd());
    const HWND fg = ::GetForegroundWindow();
    const bool focused = own && fg == own;
    const bool menu_blocked = nxrt::play::overlay_blocks_game();
    // [xc2] frame_boundary = 1 gives play mode a frame clock (frame_boundary_tick), which is the only one XC2 has: the game
    // names no frame_update site, so play's own Update hook never runs and stats().frames stays 0. One line two seconds in,
    // so a scripted run shows the period the mouse camera normalises with - the camera itself needs the focus and does not
    // run in one (issue #69).
    {
        // Two lines: 2 s in (still the boot's shader compiles, so it is the pessimistic number) and 8 s later (steady state,
        // the one the normalisation converges on). Then silent.
        static int stage = 0;
        static uint64_t clock0_ns = 0, clock0_frames = 0;
        if (stage < 2) {
            const nxrt::play::FrameClock c = nxrt::play::frame_clock();
            if (c.ns != 0) {
                if (clock0_ns == 0) {
                    clock0_ns = c.ns;
                    clock0_frames = c.frames;
                } else {
                    const uint64_t want = stage == 0 ? 2000000000ull : 8000000000ull;
                    if (c.ns - clock0_ns > want && c.frames > clock0_frames) {
                        const double s = static_cast<double>(c.ns - clock0_ns) * 1e-9;
                        const double ms = s * 1000.0 / static_cast<double>(c.frames - clock0_frames);
                        NXLOG_I("input", "frame clock: %llu frames in %.2f s = %.2f ms per frame (%.1f fps)",
                                static_cast<unsigned long long>(c.frames - clock0_frames), s, ms, 1000.0 / ms);
                        ++stage;
                        clock0_ns = c.ns;
                        clock0_frames = c.frames;
                    }
                }
            }
        }
    }
    // Mouse camera: capture the pointer (relative mode, raw and unaccelerated counts) while the game has the focus and no
    // page is open, and turn the counts into right-stick deflection for this frame. The game's own camera curve runs on top,
    // which is why this drives the stick instead of a yaw angle. [xc2] mouse_capture = 0 leaves the pointer to the game.
    static const bool ini_mouse_cam = nxrt::config_get_bool("xc2", "mouse_capture", true);
    const bool mouse_cam = ini_mouse_cam && nxrt::play::live_pad_config().mouse_camera_capture;
    // The gain is the F1 page's [mouse] stick_scale (controls.ini), read live so its slider needs no restart.
    static const bool mouse_invert_y = nxrt::config_get_bool("xc2", "mouse_invert_y", false);
    static bool mouse_held = false;
    const bool want_mouse = mouse_cam && own != nullptr && focused && !menu_blocked;
    if (want_mouse != mouse_held) {
        mouse_held = want_mouse;
        nxrt::play::set_external_mouse_capture(mouse_held);
        nxrt::platform::set_relative_mouse(mouse_held);
        if (mouse_held) nxrt::input::mouse_delta_take();   // drop whatever piled up before the capture
        NXLOG_I("input", "mouse camera %s", mouse_held ? "on (pointer captured)" : "off");
    }
    // one line the first time a mapped key is down, so a hands-on session can be told from "the keyboard is not seen"
    static bool said_focus = false;
    if (!said_focus && own && (down('W') || down(VK_SPACE) || down(VK_RETURN) || down(VK_ESCAPE) || down('A'))) {
        said_focus = true;
        NXLOG_I("input", "keyboard seen: window %p, foreground %p (%s)", static_cast<void *>(own), static_cast<void *>(fg),
                focused ? "keys go to the game" : "the game does not have the focus: keys are ignored");
    }
    if (focused && !menu_blocked) {
        // The keyboard and mouse buttons are not read here: play mode's binding engine owns them (kXc2SettingsText at the
        // top of this file, rebindable in the F1 page). PlaySource would merge the engine's output itself, but this source
        // replaces PlaySource on purpose (see the set_input_source call below), so ask the engine directly.
        uint64_t eb = 0;
        float blx = 0, bly = 0, brx = 0, bry = 0;
        if (nxrt::play::binding_output(nxrt::FrameLimiter::now_ns(), &eb, &blx, &bly, &brx, &bry)) {
            kb |= eb;
            if (blx != 0.0f || bly != 0.0f) {
                kx += static_cast<int>(std::lround(blx * 32767.0f));
                ky += static_cast<int>(std::lround(bly * 32767.0f));
            }
            if (brx != 0.0f || bry != 0.0f) {
                klx += static_cast<int>(std::lround(brx * 32767.0f));
                kly += static_cast<int>(std::lround(bry * 32767.0f));
            }
        }
        if (mouse_held) {
            // This source is polled every 5 ms but the game samples the pad once a frame (~16.7 ms), so the counts have to
            // outlive the tick that read them: summing them into a decaying accumulator keeps roughly a frame of motion
            // instead of handing the game only the last 5 ms of it (which is what made the camera crawl).
            static double acc_x = 0.0, acc_y = 0.0;
            const nxrt::input::MouseDelta d = nxrt::input::mouse_delta_take();
            if (d.dx != 0.0 || d.dy != 0.0) mouse_moved = true;
            acc_x += d.dx;
            acc_y += d.dy;
            const double full = (std::max)(1.0, static_cast<double>(nxrt::play::live_pad_config().mouse_stick_scale));

            // The game adds "stick * speed" to the camera every frame without a delta time, so a stick fed from a time-based
            // accumulator turns the view faster the higher the frame rate (issue #69: "above 30 fps the view turns faster").
            // Normalise the stick to a 60 Hz frame, the rate the default sensitivity was tuned at, so 30, 60 and 120 fps all turn
            // the same amount for the same mouse movement. The period comes from play mode's frame clock - frame_boundary_tick,
            // one tick per presented frame, the only frame counter XC2 has (stats().frames counts Update hook calls and never
            // moves here) - smoothed, and falls back to 1.0 while it is unknown.
            static uint64_t last_frame = ~0ull;
            static uint64_t last_frame_ns = 0;
            static double frame_s = 1.0 / 60.0;
            const nxrt::play::FrameClock clock = nxrt::play::frame_clock();
            const uint64_t frame = clock.frames;
            const uint64_t now = clock.ns != 0 ? clock.ns : nxrt::FrameLimiter::now_ns();
            if (frame != last_frame) {
                if (last_frame != ~0ull && last_frame_ns != 0 && now > last_frame_ns) {
                    const double measured = static_cast<double>(now - last_frame_ns) * 1e-9;
                    // Ignore stalls (loading, a shader compile) and impossible values: they are not the frame rate.
                    if (measured > 0.002 && measured < 0.2) frame_s = frame_s * 0.8 + measured * 0.2;
                }
                last_frame = frame;
                last_frame_ns = now;
            }
            // The bounds are a guard against a nonsense measurement, not a design choice, so they sit at the edges of what a
            // playable frame rate is: 0.25..3.0 covers 20..240 fps, and 20 is where a scene that slow has other problems. The
            // ceiling was 2.0 (= exactly 30 fps) until an in-game 30 fps run settled at 35.5 ms and saturated it.
            const double frame_scale = std::clamp(frame_s * 60.0, 0.25, 3.0);

            // Counts past full deflection used to be clamped away, which is what "a fast flick stops early" is: keep the excess and
            // hand it out over the next few frames instead (at most two, so a flick never feels like it keeps sliding).
            static double carry_x = 0.0, carry_y = 0.0;
            const double dy = mouse_invert_y ? -acc_y : acc_y;
            const double want_x = acc_x * frame_scale / full + carry_x;
            const double want_y = -dy * frame_scale / full + carry_y;
            const double out_x = std::clamp(want_x, -1.0, 1.0);
            const double out_y = std::clamp(want_y, -1.0, 1.0);
            carry_x = std::clamp(want_x - out_x, -2.0, 2.0);
            carry_y = std::clamp(want_y - out_y, -2.0, 2.0);
            if (out_x != 0.0 || out_y != 0.0) {
                klx += static_cast<int>(std::lround(out_x * 32767.0));
                kly += static_cast<int>(std::lround(out_y * 32767.0));
            }
            // XC2_MOUSE_DEBUG=1: twice a second, what the camera actually got. The instrument for the 30/60/120 fps A/B.
            static const bool mouse_dbg = std::getenv("XC2_MOUSE_DEBUG") != nullptr;
            if (mouse_dbg) {
                static uint64_t said_ns = 0;
                if (now - said_ns > 500000000ull) {
                    said_ns = now;
                    NXLOG_I("input", "mouse: frame %.2f ms scale %.2f counts %.1f,%.1f stick %.2f,%.2f carry %.2f,%.2f",
                            frame_s * 1000.0, frame_scale, acc_x, acc_y, out_x, out_y, carry_x, carry_y);
                }
            }
            acc_x *= 0.55;      // ~10 ms of memory: a frame's worth at 60 fps, and no leftover after a stop
            acc_y *= 0.55;
        }
    }
    if (focused) {
        // F12: write the next presented frame as shots_manual/shot_NNNN.png (RGBA8). Works any time, also mid-cutscene.
        // NXRT_SHOT_BURST=N makes one press take the next N frames: a flicker that lasts a few frames cannot be caught by
        // hand, and a run of consecutive PNGs shows whether a part vanishes, moves or tears.
        static const int shot_burst = [] {
            const char* s = std::getenv("NXRT_SHOT_BURST");
            const int n = s ? std::atoi(s) : 1;
            return n > 0 ? n : 1;
        }();
        // NXRT_SHOT_RAW=1: the burst writes half-resolution raw RGBA instead of PNG. A 1440p PNG takes 200-300 ms to encode
        // and the capture is one slot, so at 60 fps only every tenth frame of a burst survives; raw frames come out in order
        // and consecutive, which is what a flicker that alternates per frame needs.
        static const bool shot_raw = std::getenv("NXRT_SHOT_RAW") != nullptr;
        const bool f12 = down(VK_F12) || tapped(VK_F12);
        if (f12 && !f12_was_down) {
            if (down(VK_SHIFT)) {
                nxrt::extras::pbr_request_diag_pack();
                NXLOG_I("input", "Shift+F12: requested PBR 14-layer diagnostic pack into shots_pbr/");
            } else {
                f12_left = shot_burst;
                shot_raw_have = false;
                shot_raw_idx = 0;
                NXLOG_I("input", "F12: %d frame(s) into %s", shot_burst, shot_raw ? "shots_raw" : "shots_manual");
            }
        }
        f12_was_down = f12;
        const bool f3 = down(VK_F3) || tapped(VK_F3);
        if (f3 && !f3_was_down) {
            if (down(VK_SHIFT)) xc2::nav::cycle_color();
            else                xc2::nav::toggle();
        }
        f3_was_down = f3;
        static bool f4_was_down = false;
        const bool f4 = down(VK_F4) || tapped(VK_F4);
        if (f4 && !f4_was_down) nxrt::play::toggle_picker();
        f4_was_down = f4;
        static bool f5_was_down = false;
        const bool f5 = down(VK_F5) || tapped(VK_F5);
        if (f5 && !f5_was_down) {
            if (down(VK_CONTROL))    xc2::voice::toggle_log();
            else if (down(VK_SHIFT)) xc2::voice::cycle_density();
            else                     xc2::voice::toggle();
        }
        f5_was_down = f5;
        if (xc2::voice::debug_enabled()) {
            static bool f6_was_down = false;
            const bool f6 = down(VK_F6) || tapped(VK_F6);
            if (f6 && !f6_was_down) xc2::voice::trigger_mock(0);
            f6_was_down = f6;
            static bool f7_was_down = false;
            const bool f7 = down(VK_F7) || tapped(VK_F7);
            if (f7 && !f7_was_down) xc2::voice::trigger_mock(1);
            f7_was_down = f7;
            static bool f8_was_down = false;
            const bool f8 = down(VK_F8) || tapped(VK_F8);
            if (f8 && !f8_was_down) xc2::voice::toggle_mock_combat_mode();
            f8_was_down = f8;
        }
        // Rebindable keyboard party-leader cycling (F1 menu: SetA1..SetA4, defaults [ ] ; ').
        // Gated by [xc2] party_switch (F1 > Gameplay toggle) so moonjump-style LB+South cheats are not stolen.
        {
            xc2::party::sync_enabled();
            xc2::gfx_enhance::sync_config();
            static bool party_act_init = false;
            static uint64_t party_act_prev[4] = {};
            static constexpr nxrt::play::Act kPartyActs[4] = {
                nxrt::play::Act::SetA1, nxrt::play::Act::SetA2,
                nxrt::play::Act::SetA3, nxrt::play::Act::SetA4,
            };
            static constexpr xc2::party::CycleMode kPartyModes[4] = {
                xc2::party::CycleMode::PrevDriver, xc2::party::CycleMode::NextDriver,
                xc2::party::CycleMode::PrevBlade,  xc2::party::CycleMode::NextBlade,
            };
            const bool party_on = xc2::party::enabled();
            for (int i = 0; i < 4; ++i) {
                const uint64_t cur = nxrt::play::act_activations(static_cast<int>(kPartyActs[i]));
                if (party_on && party_act_init && !menu_blocked && cur != party_act_prev[i]) {
                    xc2::party::request_cycle(kPartyModes[i]);
                    NXLOG_I("party", "keyboard binding: cycle mode %d requested", static_cast<int>(kPartyModes[i]));
                }
                party_act_prev[i] = cur;
            }
            party_act_init = true;
        }
        if (shot_raw) {
            if (f12_left > 0 && shot_raw_have) {
                write_raw_frame();     // the buffer filled at the end of the previous frame
                --f12_left;
            }
            if (f12_left > 0 && g_renderer) {
                g_renderer->capture_next_frame(&shot_raw_buf, &shot_raw_w, &shot_raw_h);
                shot_raw_have = true;
                if (f12_left == 1) NXLOG_I("input", "F12: %d raw frame(s) written", shot_raw_idx);
            }
        } else if (f12_left > 0 && g_renderer) {
            char path[64];
            std::snprintf(path, sizeof path, "shots_manual\\shot_%04u.png", ++shots);
            CreateDirectoryA("shots_manual", nullptr);
            g_renderer->request_screenshot(path);
            if (--f12_left == 0) NXLOG_I("input", "F12: %u screenshots written", shots);
        }
        // F9 or Ctrl+F11: trace the next presented frame (plain F11 is fullscreen toggle in play mode).
        const bool trace_key = (down(VK_F9) || tapped(VK_F9)) || (down(VK_CONTROL) && (down(VK_F11) || tapped(VK_F11)));
        if (trace_key && !f11_was_down) {
            static const int trace_span = [] {
                const char* s = std::getenv("NXRT_TRACE_SPAN");
                return s ? std::atoi(s) : 0;
            }();
            if (trace_span > 0) {
                nxrt::nvn::backend_trace_frames(trace_span);
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next %d frames", trace_span);
            } else {
                nxrt::nvn::backend_trace_next_frame();
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next frame (render targets -> trace_t<id>_<fmt>.png here)");
            }
        }
        f11_was_down = trace_key;
    } else if (down(VK_F12) || down(VK_F9)) {
        // a hotkey is held but the window does not have the focus: say so once, so a session log can tell it apart from
        // "the hotkey is broken"
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_I("input", "hotkey seen, but the game window is not the foreground window: click the window first");
        }
    }
    // mouse -> touch (HANDOVER 86.14): the 3.0.0 guest ignores the pad's button bits, so the menu can still be driven by clicking
    // it. Left button down = one finger at the pointer, scaled from the window's client area to the 1280x720 touch screen.
    // XC2_NO_TOUCH=1 turns it off.
    static const bool touch_off = std::getenv("XC2_NO_TOUCH") != nullptr;
    if (!touch_off && focused && own && !menu_blocked) {
        POINT pt{};
        RECT rc{};
        if (::GetCursorPos(&pt) && ::ScreenToClient(own, &pt) && ::GetClientRect(own, &rc)) {
            const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
            const bool lmb = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (lmb && cw > 0 && ch > 0) {
                int tx = static_cast<int>(static_cast<long long>(pt.x) * 1280 / cw);
                int ty = static_cast<int>(static_cast<long long>(pt.y) * 720 / ch);
                tx = std::clamp(tx, 0, 1279);
                ty = std::clamp(ty, 0, 719);
                out.touch.count = 1;
                out.touch.fingers[0].id = 0;
                out.touch.fingers[0].x = static_cast<uint32_t>(tx);
                out.touch.fingers[0].y = static_cast<uint32_t>(ty);
                static bool said = false;
                if (!said) {
                    said = true;
                    NXLOG_I("input", "touch: mouse -> touch at %d,%d (client %dx%d)", tx, ty, cw, ch);
                }
            }
        }
    }
    // gamepad: play mode pumps SDL's event queue on the window-owning main thread (play.cpp keyboard_service),
    // which keeps pad discovery and state fresh without cross-thread SDL_PollEvent races.
    const nxrt::play::LivePadConfig pcfg = nxrt::play::live_pad_config();
    int px = 0, py = 0, prx = 0, pry = 0;
    uint64_t pb = 0;
    uint8_t phys_face = 0;   // physical face positions: bit0=south(Xbox A/Sw B), bit1=east(Xbox B/Sw A), bit2=west(Xbox X/Sw Y), bit3=north(Xbox Y/Sw X)
    uint32_t raw_buttons = 0;   // the SDL button mask as the pads report it (XC2_PAD_DEBUG)
    uint32_t raw_unmapped = 0;  // the device's own mask, before SDL's gamepad mapping
    if (nxrt::input::gamepad_count()) {
        // SDL hands a pad that went away and came back a NEW instance id (a power-save drop, a Bluetooth hiccup, the
        // window losing the foreground and getting it again: the log shows "gamepad 3 added ... removed ... gamepad 4
        // added ..."). A cached id nothing answers to means no pad input for the rest of the run, which reads as "the
        // controller stopped working although it is fine", so keep the cached id only while the list still has it.
        nxrt::input::GamepadInfo list[8];
        const size_t n = nxrt::input::gamepad_list(list, 8);
        // Poll EVERY pad and merge the results; never let the first entry of the list veto the rest. Virtual Desktop
        // (and similar software) installs an "XBOX Synthetic Gamepad" that enumerates BEFORE the real pad and answers
        // every poll with zeros - taking list[0] then reads as "the controller is dead" while it is perfectly fine
        // (HANDOVER 40.43). Merging also survives SDL handing a re-attached pad a new instance id.
        static int last_active_kind = -1;
        static bool prev_south = false, prev_east = false;
        static bool south_swap_latch = false, east_swap_latch = false;
        bool any_south = false, any_east = false;
        int fallback_kind = -1;
        bool last_present = false;
        for (size_t i = 0; i < n; ++i) {
            nxrt::platform::GamepadRaw raw;
            if (!nxrt::platform::gamepad_poll(list[i].id, &raw)) continue;
            const int cur_kind = static_cast<int>(list[i].kind);
            if (cur_kind == last_active_kind) last_present = true;
            if (fallback_kind < 0 || (fallback_kind == 0 && cur_kind > 0)) fallback_kind = cur_kind;
            // SDL's gamepad mapping can report axes but no buttons at all (a synthetic pad, or a device it has no mapping for):
            // then the unmapped mask is the only thing left, so fall back to it (HANDOVER 86.11). The bit positions differ:
            // SDL's gamepad order has BACK 4 / START 6 / LB 9 / RB 10 / L3 7 / R3 8, a device's own order is the HID one
            // (LB 4 / RB 5 / BACK 6 / START 7 / L3 8 / R3 9), so the fallback maps by that.
            const uint32_t m = raw.buttons;
            const bool raw_mode = (m == 0 && raw.raw_buttons != 0);
            raw_buttons |= raw_mode ? raw.raw_buttons : m;
            raw_unmapped |= raw.raw_buttons;
            const bool pad_active = (m != 0 || raw.raw_buttons != 0 ||
                                     std::abs(raw.axes[0]) > 6000 || std::abs(raw.axes[1]) > 6000 ||
                                     std::abs(raw.axes[2]) > 6000 || std::abs(raw.axes[3]) > 6000 ||
                                     raw.axes[4] > 8000 || raw.axes[5] > 8000);
            if (pad_active) { last_active_kind = cur_kind; last_present = true; }
            auto has = [&](int bit) { return (m >> bit) & 1u; };
            auto hasr = [&](int bit) { return (raw.raw_buttons >> bit) & 1u; };
            // Context-aware face mapping synchronized with xc2::prompts:
            // - Outside battle on Xbox/PlayStation: South=Confirm(A), East=Cancel(B), North=X, West=Y.
            // - In battle (and always on Switch): positional diamond (East=A/Special, South=B/Bottom Art/QTE, North=X, West=Y).
            // - Legacy [pad] label_abxy = 1 fallback: preserved whenever prompts::tick() is inactive (e.g. headless)
            //   or [prompts] style = switch is explicitly combined with label_abxy = 1, so existing configs never silently lose A=A.
            // Per-button rising-edge latch prevents accidental misfire while holding South/East across battle entry/exit.
            const bool legacy_label_fallback =
                pcfg.label_abxy && (!xc2::prompts::is_active() || pcfg.prompt_style == 0);
            auto map_face = [&](bool south, bool east, bool west, bool north) {
                if (south) phys_face |= 0x1u;
                if (east)  phys_face |= 0x2u;
                if (west)  phys_face |= 0x4u;
                if (north) phys_face |= 0x8u;
                if (south) any_south = true;
                if (east)  any_east = true;
                if (west)  pb |= btn(legacy_label_fallback ? kBtnX : kBtnY);
                if (north) pb |= btn(legacy_label_fallback ? kBtnY : kBtnX);
            };
            if (raw_mode) {
                map_face(hasr(0), hasr(1), hasr(2), hasr(3));
                if (hasr(4)) pb |= btn(kBtnL);
                if (hasr(5)) pb |= btn(kBtnR);
                if (hasr(6)) pb |= btn(kBtnMinus);
                if (hasr(7)) pb |= btn(kBtnPlus);
                if (hasr(8)) pb |= btn(kBtnStickL);
                if (hasr(9)) pb |= btn(kBtnStickR);
                if (hasr(11)) pb |= btn(kBtnUp);
                if (hasr(12)) pb |= btn(kBtnDown);
                if (hasr(13)) pb |= btn(kBtnLeft);
                if (hasr(14)) pb |= btn(kBtnRight);
            } else {
                map_face(has(0), has(1), has(2), has(3));
                if (has(9)) pb |= btn(kBtnL);
                if (has(10)) pb |= btn(kBtnR);
                if (has(6)) pb |= btn(kBtnPlus);
                if (has(4)) pb |= btn(kBtnMinus);
                if (has(7)) pb |= btn(kBtnStickL);
                if (has(8)) pb |= btn(kBtnStickR);
                if (has(11)) pb |= btn(kBtnUp);
                if (has(12)) pb |= btn(kBtnDown);
                if (has(13)) pb |= btn(kBtnLeft);
                if (has(14)) pb |= btn(kBtnRight);
            }
            if (raw.axes[4] > 8000) pb |= btn(kBtnZL);
            if (raw.axes[5] > 8000) pb |= btn(kBtnZR);
            // sticks: keep the largest deflection any pad reports, so a second (silent) pad cannot zero a real one
            if (raw.axes[0] * raw.axes[0] > px * px) px = raw.axes[0];
            { const int v = -raw.axes[1]; if (v * v > py * py) py = v; }   // SDL y is down-positive, hid y is up-positive
            if (raw.axes[2] * raw.axes[2] > prx * prx) prx = raw.axes[2];
            { const int v = -raw.axes[3]; if (v * v > pry * pry) pry = v; }
        }
        const bool legacy_label_fallback =
            pcfg.label_abxy && (!xc2::prompts::is_active() || pcfg.prompt_style == 0);
        const bool want_swap_ab = xc2::prompts::swap_confirm_active() || legacy_label_fallback;
        if (any_south) {
            if (!prev_south) south_swap_latch = want_swap_ab;
            pb |= btn(south_swap_latch ? kBtnA : kBtnB);
        }
        if (any_east) {
            if (!prev_east) east_swap_latch = want_swap_ab;
            pb |= btn(east_swap_latch ? kBtnB : kBtnA);
        }
        prev_south = any_south;
        prev_east = any_east;
        if (!last_present) last_active_kind = -1;
        xc2::prompts::note_pad_kind(last_active_kind >= 0 ? last_active_kind : fallback_kind);
        // What the pad reports, before anything is applied: the F1 calibration shows it and stores the rest position.
        nxrt::play::publish_raw_left_stick(static_cast<float>(px) / 32767.0f, static_cast<float>(py) / 32767.0f);
        // A worn stick rests off zero, and a radial dead zone cannot fix that: it removes the small signal but the axis
        // still leans one way, so "push back" becomes a slow walk (issue #76). Subtract the measured centre first.
        nxrt::play::publish_raw_right_stick(static_cast<float>(prx) / 32767.0f, static_cast<float>(pry) / 32767.0f);
        px = std::clamp(px - pcfg.ls_center_x, -32767, 32767);
        py = std::clamp(py - pcfg.ls_center_y, -32767, 32767);
        prx = std::clamp(prx - pcfg.rs_center_x, -32767, 32767);
        pry = std::clamp(pry - pcfg.rs_center_y, -32767, 32767);
        auto apply_deadzone = [](int &sx, int &sy, float dz, float max_travel) {
            const float fx = static_cast<float>(sx) / 32767.0f;
            const float fy = static_cast<float>(sy) / 32767.0f;
            const float mag = std::sqrt(fx * fx + fy * fy);
            if (mag <= dz || dz >= 0.99f) { sx = 0; sy = 0; return; }
            const float span = (std::max)(0.05f, max_travel - dz);
            const float sc = (std::min)(1.0f, (mag - dz) / span) / mag;
            sx = std::clamp(static_cast<int>(std::lround(fx * sc * 32767.0f)), -32767, 32767);
            sy = std::clamp(static_cast<int>(std::lround(fy * sc * 32767.0f)), -32767, 32767);
        };
        apply_deadzone(px, py, pcfg.stick_deadzone, pcfg.stick_max);
        apply_deadzone(prx, pry, pcfg.right_deadzone, 1.0f);
        if (prx || pry) {
            prx = std::clamp(static_cast<int>(std::lround(static_cast<float>(prx) * pcfg.look_sens)), -32767, 32767);
            pry = std::clamp(static_cast<int>(std::lround(static_cast<float>(pry) * pcfg.look_sens)), -32767, 32767);
            if (pcfg.invert_y) pry = -pry;
        }
    }
    // XC2_PAD_DEBUG: what the pads report BEFORE the mapping, logged when the raw button mask changes (and every 3 s while a
    // pad is deflected). A pad whose sticks move but whose mask stays 0 is an SDL-level problem (mapping/instance), not ours;
    // a non-zero mask that does not reach the game is our mapping. HANDOVER 86.11.
    static const bool pad_dbg = std::getenv("XC2_PAD_DEBUG") != nullptr;
    if (pad_dbg && nxrt::input::gamepad_count()) {
        static uint32_t last_mask = 0xffffffffu;
        static uint64_t last_ns = 0;
        static uint32_t shown = 0;
        const uint64_t now = nxrt::platform::ticks_ns();
        const bool moved = px || py || prx || pry;
        if (raw_buttons != last_mask || (moved && now - last_ns > 3000000000ull)) {
            last_mask = raw_buttons;
            last_ns = now;
            if (shown++ < 400)
                NXLOG_I("input", "pad raw: mask=0x%x (unmapped 0x%x) pads=%zu mapped=0x%llx sticks %d,%d %d,%d",
                        raw_buttons, raw_unmapped, nxrt::input::gamepad_count(), static_cast<unsigned long long>(pb), px, py, prx, pry);
        }
    }
    // XC2_PAD_SWAP=1: diagnostic. Map the four face buttons onto the four direction bits, so "pressing A moves the cursor up"
    // tells a pad that never arrives apart from a guest that ignores bits 0..3 (HANDOVER 86.12).
    // XC2_PAD_ALL=1: diagnostic. Any face button also sets EVERY button bit 0..15, so one press tells "the guest's confirm bit is
    // somewhere in 0..15" apart from "the guest never looks at this field" (HANDOVER 86.13).
    static const bool pad_all = std::getenv("XC2_PAD_ALL") != nullptr;
    if (pad_all && (pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY)))) pb |= 0xffffffull;   // 0..23: buttons and stick directions
    static const bool pad_swap = std::getenv("XC2_PAD_SWAP") != nullptr;
    if (pad_swap) {
        const uint64_t face = pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY));
        if (face & btn(kBtnA)) pb |= btn(kBtnUp);
        if (face & btn(kBtnB)) pb |= btn(kBtnDown);
        if (face & btn(kBtnX)) pb |= btn(kBtnLeft);
        if (face & btn(kBtnY)) pb |= btn(kBtnRight);
    }
    // [prompts] style = auto follows the device used last. The play layer tracks that from its own frame hook, which this game does not
    // have, so it would stay "keyboard" for the whole session once a key had been pressed; report it from here instead.
    {
        static int last = -1;
        const bool pad_now = (pb != 0) || px != 0 || py != 0 || prx != 0 || pry != 0;
        const bool kbm_now = (kb != 0) || mouse_moved;
        const int dev = pad_now ? 2 : (kbm_now ? 1 : last);
        if (dev >= 0 && dev != last) {
            last = dev;
            xc2::prompts::note_last_device(dev);
        }
    }
    const uint64_t b_all = kb | pb;
    const int sx = kx ? kx : px, sy = ky ? ky : py, rx = klx ? klx : prx, ry = kly ? kly : pry;
    // Gamepad chords for 3D Navigation (conflict-free with XC2 field controls and Minus+Plus F1 menu):
    //   ZL + L3 = toggle 3D nav mode (F3)
    //   ZL + R3 = open/close 3D nav destination picker (F4)
    static uint64_t nav_pad_prev = 0;
    static uint64_t nav_pad_mask = 0;
    {
        const uint64_t chord_f3 = btn(kBtnZL) | btn(kBtnStickL);
        const uint64_t chord_f4 = btn(kBtnZL) | btn(kBtnStickR);
        const uint64_t fresh_pb = pb & ~nav_pad_prev;
        if (!menu_blocked && (pb & chord_f3) == chord_f3 && (fresh_pb & chord_f3)) {
            xc2::nav::toggle();
            nav_pad_mask |= chord_f3;
        }
        if ((pb & chord_f4) == chord_f4 && (fresh_pb & chord_f4)) {
            nxrt::play::toggle_picker();
            nav_pad_mask |= chord_f4;
        }
        nav_pad_mask &= pb;
        nav_pad_prev = pb;
    }
    // Gamepad chords for on-the-fly leader switching (LB + physical face buttons):
    //   LB + West  (Xbox X / Switch Y) = previous active Driver
    //   LB + East  (Xbox B / Switch A) = next active Driver
    //   LB + South (Xbox A / Switch B) = previous Blade (field only)
    //   LB + North (Xbox Y / Switch X) = next Blade (field only)
    // While LB is held in-game (not in menus), face buttons are suppressed from reaching the game until released.
    // Off when [xc2] party_switch = false so LB+South reaches the game (e.g. moonjump cheats).
    static xc2::party::ChordState leader_chord;
    {
        xc2::party::sync_enabled();
        const uint64_t all_face = btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY);
        const bool lb_held = (pb & btn(kBtnL)) != 0;
        const bool rb_held = (pb & btn(kBtnR)) != 0;
        const bool party_on = xc2::party::enabled();
        xc2::party::set_pad_modifiers(party_on && lb_held && !menu_blocked, rb_held);
        const bool ready = party_on && !menu_blocked && xc2::party::is_chord_ready();
        const xc2::party::CycleMode trig =
            xc2::party::poll_leader_chord(leader_chord, ready, lb_held, phys_face, pb, all_face);
        if (trig != xc2::party::CycleMode::None) {
            xc2::party::request_cycle(trig);
            NXLOG_I("party", "LB+face chord: cycle mode %d requested", static_cast<int>(trig));
        }
    }
    const uint64_t menu_mask = nxrt::play::note_external_pad(b_all, sx, sy, rx, ry) | nav_pad_mask | leader_chord.pad_mask;
    if (menu_blocked) return;
    const uint64_t b = b_all & ~menu_mask;
    if (!b && !sx && !sy && !rx && !ry) return;
    // player 1 and the handheld entry the service also fills (XC2 asks for both)
    for (uint32_t slot : {0u, 9u}) {
        NpadInput &p = out.npad[slot];
        p.buttons |= b;
        if (sx || sy) { p.left.x = sx; p.left.y = sy; }
        if (rx || ry) { p.right.x = rx; p.right.y = ry; }
    }
}


// ---- replay routes (tools/run/route.ps1) ---------------------------------------------------------------
// A route is the input of one run written down: XC2_ROUTE_OUT=<file> records what the game saw (one line per change,
// milliseconds since the recorder started), XC2_ROUTE=<file> plays it back. Comparing two builds needs the same scene,
// and the same buttons at the same milliseconds is what gets there: two runs of the same XC2_PRESS script landed 4100
// and 736 draws/frame apart on 2026-11-20 (HANDOVER 228).
//
//   +1200 A            press A at 1.2 s
//   -1450 A            release A at 1.45 s
//   L3000 0 32767      left stick to (0, 32767) at 3.0 s, held until the next L/R line
namespace route {
struct Bit { const char *name; uint64_t bit; };
const Bit kBits[] = {{"A", nxrt::hid::btn(nxrt::hid::kBtnA)},     {"B", nxrt::hid::btn(nxrt::hid::kBtnB)},
                     {"X", nxrt::hid::btn(nxrt::hid::kBtnX)},     {"Y", nxrt::hid::btn(nxrt::hid::kBtnY)},
                     {"PLUS", nxrt::hid::btn(nxrt::hid::kBtnPlus)}, {"MINUS", nxrt::hid::btn(nxrt::hid::kBtnMinus)},
                     {"L", nxrt::hid::btn(nxrt::hid::kBtnL)},     {"R", nxrt::hid::btn(nxrt::hid::kBtnR)},
                     {"ZL", nxrt::hid::btn(nxrt::hid::kBtnZL)},   {"ZR", nxrt::hid::btn(nxrt::hid::kBtnZR)},
                     {"DPD", nxrt::hid::btn(nxrt::hid::kBtnDown)}, {"DPU", nxrt::hid::btn(nxrt::hid::kBtnUp)},
                     {"DPL", nxrt::hid::btn(nxrt::hid::kBtnLeft)}, {"DPR", nxrt::hid::btn(nxrt::hid::kBtnRight)}};
struct Rec {
    std::mutex mu;
    FILE *f = nullptr;
    bool init = false;
    std::chrono::steady_clock::time_point t0;
    uint64_t btn = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;
};
Rec &rec() {
    static Rec r;
    return r;
}
// One origin for recording and playback, set when the input source goes live in main: the hid service only samples
// the source once the game asks for input (about 6 s in), so a recorder that started its own clock at the first
// sample wrote +880 for a press scheduled at 7 s, and a playback that started at its thread's start fired 6 s early.
std::chrono::steady_clock::time_point g_route_t0;
long long ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
struct Ev { long long ms = 0; char kind = 'B'; bool down = false; uint64_t bit = 0; int32_t x = 0, y = 0; };
}  // namespace route

void route_record(const nxrt::hid::InputSnapshot &s) {
    static const char *path = [] {
        const char *p = std::getenv("XC2_ROUTE_OUT");
        return (p && *p) ? p : nullptr;
    }();
    if (!path) return;
    route::Rec &r = route::rec();
    std::lock_guard<std::mutex> lk(r.mu);
    const uint64_t buttons = s.npad[0].buttons;
    const int32_t lx = s.npad[0].left.x, ly = s.npad[0].left.y, rx = s.npad[0].right.x, ry = s.npad[0].right.y;
    if (!r.init) {
        r.init = true;
        r.t0 = std::chrono::steady_clock::now();
        r.f = std::fopen(path, "wb");
        if (r.f) std::fprintf(r.f, "# xc2 route v1, recorded by XC2_ROUTE_OUT; play it with XC2_ROUTE\n");
        r.btn = buttons;
        r.lx = lx; r.ly = ly; r.rx = rx; r.ry = ry;
        return;
    }
    if (!r.f) return;
    const long long ms = route::ms_since(route::g_route_t0);
    for (const route::Bit &b : route::kBits)
        if ((buttons ^ r.btn) & b.bit) std::fprintf(r.f, "%c%lld %s\n", (buttons & b.bit) ? '+' : '-', ms, b.name);
    r.btn = buttons;
    if (lx != r.lx || ly != r.ly) { std::fprintf(r.f, "L%lld %d %d\n", ms, lx, ly); r.lx = lx; r.ly = ly; }
    if (rx != r.rx || ry != r.ry) { std::fprintf(r.f, "R%lld %d %d\n", ms, rx, ry); r.rx = rx; r.ry = ry; }
    std::fflush(r.f);   // a route whose run ends with the window closed still has its tail on disk
}

// Reads the file and drives the source on its own thread. Unknown lines are skipped (a route is data, not a program).
static void route_start(const std::shared_ptr<nxrt::hid::ManualInputSource> &src, const char *path) {
    FILE *f = std::fopen(path, "rb");
    if (!f) {
        std::fprintf(stderr, "route: cannot open %s\n", path);
        return;
    }
    std::vector<route::Ev> evs;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == '\r' || *p == '\n') continue;
        route::Ev e;
        if (*p == '+' || *p == '-') {          // a button edge
            e.down = *p == '+';
            char name[32] = {};
            if (std::sscanf(p + 1, "%lld %31s", &e.ms, name) != 2) continue;
            for (const route::Bit &b : route::kBits)
                if (!std::strcmp(b.name, name)) e.bit = b.bit;
            if (!e.bit) continue;
        } else if (*p == 'L' || *p == 'R') {   // a stick position
            e.kind = *p;
            if (std::sscanf(p + 1, "%lld %d %d", &e.ms, &e.x, &e.y) != 3) continue;
        } else {
            continue;
        }
        evs.push_back(e);
    }
    std::fclose(f);
    long long delay = 0;
    if (const char *d = std::getenv("XC2_ROUTE_DELAY")) delay = std::atoll(d);
    std::fprintf(stderr, "route: %zu events from %s, starting at +%lld ms\n", evs.size(), path, delay);
    std::thread([src, evs, delay] {
        const auto start = route::g_route_t0;
        for (const route::Ev &e : evs) {
            std::this_thread::sleep_until(start + std::chrono::milliseconds(delay + e.ms));
            if (e.kind == 'B') {
                if (e.down) src->press(0, e.bit);
                else src->release(0, e.bit);
            } else {
                src->stick(0, e.kind == 'R', e.x, e.y);
            }
        }
    }).detach();
}

}  // namespace

// Model-spawn probe (XC2_MODEL_PROBE=1): log the engine's model creation and resource loading with their raw arguments, and
// for every argument that points into the guest's memory the first bytes as hex text. A model that never appears in the
// frame is either never created (this probe stays silent for it) or created and culled (it shows up here). Answers the
// "did the game even ask for it?" half of HANDOVER 19.9 before anything in the renderer is touched.
static void model_probe_dump(const char *what, int n, Ctx *c) {
    std::fprintf(stderr, "model probe %s #%d:", what, n);
    for (int i = 0; i < 4; ++i) {
        const uint64_t v = c->x[i];
        std::fprintf(stderr, " x%d=0x%llx", i, static_cast<unsigned long long>(v));
        if (v > 0x7000000000ull && v < 0x8000000000ull) {   // a guest pointer: show what it points at
            const uint8_t *p = reinterpret_cast<const uint8_t *>(v);
            char txt[33];
            for (int k = 0; k < 32; ++k) {
                const uint8_t ch = p[k];
                txt[k] = (ch >= 32 && ch < 127) ? static_cast<char>(ch) : '.';
            }
            txt[32] = 0;
            std::fprintf(stderr, " [%s]", txt);
        }
    }
    std::fprintf(stderr, "\n");
}

// Arms the probe: hits the site hooks for ml::Scn::createMdl and the launcher's resource loader, both of which are already
// in build\sites-main.txt (so no re-lift is needed), and prints a running count every second so the log shows WHEN a scene
// created its models.
static void arm_model_probe(uint64_t main_base) {
    static std::atomic<int> n_mdl{0}, n_res{0}, n_alloc{0};
    nxrt::hook_add_entry(main_base + 0x7409ac, [](Ctx *c, uint64_t, void *) -> int {   // ml::Scn::createMdl
        const int n = n_mdl.fetch_add(1) + 1;
        if (n <= 120) model_probe_dump("createMdl", n, c);
        return 0;
    });
    nxrt::hook_add_entry(main_base + 0x1254, [](Ctx *c, uint64_t, void *) -> int {     // apps::FrameworkLauncher::mlthFnLoadResource
        const int n = n_res.fetch_add(1) + 1;
        if (n <= 120) model_probe_dump("loadResource", n, c);
        return 0;
    });
    std::fprintf(stderr, "model probe armed (createMdl 0x7409ac, loadResource 0x1254)\n");
    std::thread([&] {
        for (int t = 1; t <= 600; ++t) {
            Sleep(1000);
            std::fprintf(stderr, "model probe t=%ds: createMdl=%d loadResource=%d\n", t, n_mdl.load(), n_res.load());
        }
    }).detach();
}

// ---- frame rate (HANDOVER 55) -----------------------------------------------------------------------------------------------
// The game steps `interval x vsync period` per frame: the interval is 2 (set at boot, main+0xb75c40) and the period is the 1/60 the
// graphics device's virtual returns, a single float in rodata (0x7100f65a44). One frame therefore advances 1/30 s whatever the present
// rate, so 60 Hz runs the game at 2x and 120 Hz at 4x (the stairs run ends off the platform). [xc2] fps = 60|120 rewrites that float to
// 1 / (2 x fps): the step becomes 1/fps per frame and the game keeps real time. 0 (the default) leaves the game exactly as it is.
// (NS1 does the same through a patch page: frame_rate.c xc2_rate_store, patches-v301.txt set xc2fps. Their build reads the period through
// the virtual every frame; ours has to be checked - if the game caches it at boot, this write lands before the read either way.)
static nxrt::FrameLimiter *g_frame_limiter = nullptr;   // the play-mode limiter: its measured interval is the display time
static std::atomic<float> g_fps_limiter_step{1.0f / 60.0f};
static std::atomic<float> g_fps_game_step{1.0f / 60.0f};
static uint64_t g_fps_main_base = 0;

// Retail 3.0.1 vsync-period virtual override (main+0xba1320, vtable slot +0xc8 at main+0xe62780; zero direct BL callers).
// Separates NS1-style dual words without binary patching:
//   - renderSyncSys limiter (lr = main+0xb8eb4c / 0xb8ebd0) receives exact target step (1/90 gameplay, 1/60 cutscene), never self-locking;
//   - getFrameStep (0xb865bc, 0xb8e540) receives the 5-frame real-time moving average so gameplay/hair/cloth keep 1.0x real time.
static void host_vsync_period_301(::Ctx *c) {
    const uint64_t mb = g_fps_main_base;
    int32_t iv = 1;
    const uint64_t iv_addr = mb + 0xe95460;   // retail 3.0.1 vsync interval (written to 1 at boot by 0x735300)
    if (nxrt::mem::is_mapped(iv_addr, 4)) {
        std::memcpy(&iv, reinterpret_cast<const void *>(iv_addr), 4);
    }
    if (iv <= 0) iv = 2;   // matches cbz w8 -> 2*period in renderSyncSys (0xb8eba0)
    const uint64_t lr = c->x[30];
    const bool is_limiter = (lr == mb + 0xb8eb4c || lr == mb + 0xb8ebd0);
    static std::atomic<uint64_t> seen[8] = {};
    static std::atomic<int> nseen{0};
    bool known = false;
    const int n = nseen.load(std::memory_order_relaxed);
    for (int i = 0; i < n && i < 8; ++i) {
        if (seen[i].load(std::memory_order_relaxed) == lr) { known = true; break; }
    }
    if (!known && n < 8) {
        const int idx = nseen.fetch_add(1, std::memory_order_relaxed);
        if (idx < 8) {
            seen[idx].store(lr, std::memory_order_relaxed);
            NXLOG_I("xc2", "vsync_period(0xba1320): caller lr=0x%llx (main+0x%llx) role=%s iv=%d",
                    static_cast<unsigned long long>(lr), static_cast<unsigned long long>(lr - mb),
                    is_limiter ? "renderSyncSys-limiter" : "game-step", iv);
        }
    }
    const float step = is_limiter ? g_fps_limiter_step.load(std::memory_order_relaxed)
                                  : g_fps_game_step.load(std::memory_order_relaxed);
    c->v[0].u64[0] = 0;
    c->v[0].u64[1] = 0;
    c->v[0].f[0] = step / static_cast<float>(iv);
}

static std::atomic<int64_t> g_teardown_fps{60};
static nxrt::GuestFn g_orig_821b40 = nullptr;
static nxrt::GuestFn g_orig_822570 = nullptr;
static nxrt::GuestFn g_orig_822600 = nullptr;
// DrMdoCtlSeamMpf::checkRead runs many times per frame and f_710082a600 rewrites the streaming distance (40 or 60)
// at the top of every call, so a once-per-frame override only survived the first call and the rest of the frame streamed
// at the vanilla 60 m - which is exactly the "grass stops at 60 m" that survived every slider change. Scale every call
// and count them so the frequency is on record.
static std::atomic<uint32_t> g_mpf_check_calls_this_frame{0};
static std::atomic<uint32_t> g_mpf_check_calls_last{0};
static std::atomic<int> g_mpf_stream_last_load_m{-1};
constexpr uint32_t kMpfOrigAllocSize = 0x2e5a20u;
constexpr uint32_t kMpfOrigPoolBytes = 0x2c0000u;
constexpr uint32_t kMpfExpandedPoolBytes = 0x3000000u;   // 48 MiB (17.5x vanilla; fits under mirror_capture's 64 MiB bind cap)
constexpr uint32_t kMpfExpandedVisListBytes = 0x200000u; // 2 MiB (16x vanilla 128 KiB vis list at mgr+15632)
constexpr float kGrassBladeMaxRadius = 150.0f;   // the contributor's tested limit for 5 m cells
static std::atomic<uint32_t> g_mpf_pool_bytes{kMpfOrigPoolBytes};
static thread_local bool g_tl_mpf_alloc_expanded = false;
// Pool of the live DrMdoCtlMpfAutoMgr: -1 none yet, 0 vanilla, 1 expanded.
static std::atomic<int> g_mpf_pool_live{-1};
static thread_local bool g_tl_seam_subtile_expanded = false;
constexpr uint32_t kSeamSubtileMaxSlots = 256u;
constexpr uint64_t kSeamSubtilePoolBytes = 0x8200ULL;
constexpr uint64_t kSeamSubtileAllocPad = 0x8300ULL;

// Grass is only extended past 1x when the live pool was expanded.
static float grass_scale_for_pool(float grass_dist_scale) {
    const float gs = nxrt::extras::clamp_grass_scale(grass_dist_scale);
    if (gs <= 1.0f || g_mpf_pool_live.load(std::memory_order_relaxed) == 1) return gs;
    static std::atomic<bool> s_logged{false};
    if (!s_logged.exchange(true, std::memory_order_relaxed)) {
        NXLOG_I("xc2-lod", "grass distance %.2fx held at 1.00x: the grass pool was created with [pbr] world off; "
                "it takes effect after the next area load or a restart", gs);
    }
    return 1.0f;
}

static inline float grass_effective_scale(float gs) {
    // Balanced curve: 1.0x -> 1.0x (vanilla), 2.0x -> 2.8x, 2.5x -> 3.7x, 3.0x -> 4.6x, 4.0x -> 6.4x (250..320m)
    return (gs > 1.0f) ? (1.0f + (gs - 1.0f) * 1.8f) : gs;
}

// Scale guest-83's frame-counted 0x27d0 resource-bank teardown (main+0x820200 via 0x821b40/0x822570, and main+0x822600) back to <=60 Hz wall time.
// Main retires consumer nodes at 30 Hz (33.3 ms), while 60 fps teardown waits 4 rendered frames per stage (66.7 ms); above 60 fps,
// unmodified 2/4-frame thresholds finish in <=33.3 ms and unmap active pools during cutscene exit or fast travel.
static bool hold_teardown_counter(uint64_t bank, uint16_t off, uint16_t trigger_minus_one, uint16_t hold_limit, uint16_t& held) {
    if (held < hold_limit) {
        ++held;
        const uint16_t back = static_cast<uint16_t>(trigger_minus_one - 1);
        std::memcpy(reinterpret_cast<void*>(bank + off), &back, 2);
        return true;
    }
    return false;
}

static void handle_teardown_tick(uint64_t bank, bool is_820200) {
    if (!bank || !nxrt::mem::is_mapped(bank, 0x10c0)) return;
    const int64_t cur_fps = g_teardown_fps.load(std::memory_order_relaxed);
    const int64_t scale = (cur_fps > 60) ? ((cur_fps + 59) / 60) : 1;

    struct TeardownHold {
        uint64_t bank = 0;
        uint16_t h4184_3 = 0;
        uint16_t h4182_1 = 0;
        uint16_t h4182_3 = 0;
    };
    static std::mutex mu;
    static std::vector<TeardownHold> holds;
    static std::atomic<bool> logged_once{false};

    uint32_t flags = 0;
    std::memcpy(&flags, reinterpret_cast<const void*>(bank + 4284), 4);
    const bool phase4184 = is_820200 && ((flags & 0x40000u) == 0);
    const bool phase4182 = !is_820200 || ((flags & 0x40000u) != 0 && (flags & 0x8000000u) != 0);
    if (!phase4184 && !phase4182) return;

    std::lock_guard<std::mutex> lk(mu);
    auto it = std::find_if(holds.begin(), holds.end(), [bank](const TeardownHold& e) { return e.bank == bank; });
    if (scale <= 1) {
        if (it != holds.end()) holds.erase(it);
        return;
    }

    const uint16_t extra2 = static_cast<uint16_t>(2 * (scale - 1));
    const uint16_t extra4 = static_cast<uint16_t>(4 * (scale - 1));
    bool held_now = false;
    if (phase4184) {
        uint16_t c4184 = 0;
        std::memcpy(&c4184, reinterpret_cast<const void*>(bank + 4184), 2);
        if (c4184 == 0) {
            if (it != holds.end()) it->h4184_3 = 0;
            return;
        }
        if (c4184 != 3) return;
        if (it == holds.end()) {
            holds.push_back({bank, 0, 0, 0});
            it = holds.end() - 1;
        }
        held_now = hold_teardown_counter(bank, 4184, 3, extra4, it->h4184_3);
    } else {
        uint16_t c4182 = 0;
        std::memcpy(&c4182, reinterpret_cast<const void*>(bank + 4182), 2);
        if (c4182 == 0) {
            if (it != holds.end()) {
                it->h4182_1 = 0;
                it->h4182_3 = 0;
            }
            return;
        }
        if (c4182 == 1) {
            if (it == holds.end()) {
                holds.push_back({bank, 0, 0, 0});
                it = holds.end() - 1;
            }
            held_now = hold_teardown_counter(bank, 4182, 1, extra2, it->h4182_1);
        } else if (c4182 == 3) {
            if (it == holds.end()) {
                holds.push_back({bank, 0, 0, 0});
                it = holds.end() - 1;
            }
            held_now = hold_teardown_counter(bank, 4182, 3, extra2, it->h4182_3);
            if (!held_now) holds.erase(it);
        }
    }
    if (held_now && !logged_once.exchange(true, std::memory_order_relaxed)) {
        NXLOG_I("xc2", "teardown cadence: scaling bank 0x%llx cleanup at %lld fps (%lldx)",
                static_cast<unsigned long long>(bank), static_cast<long long>(cur_fps), static_cast<long long>(scale));
    }
}

// Releases grass chunks the way the game does for chunks that leave the window (flag 0x100, position far
// away) and resets each layer's last generation point, so the next update fills the cells again.
static size_t release_mpf_auto_chunks(uint64_t mpf_auto, bool release_all) {
    if (mpf_auto < 0x10000ull || !nxrt::mem::is_mapped(mpf_auto, 368)) return 0;
    uint64_t auto_hdr = 0, layer_heads = 0;
    std::memcpy(&auto_hdr, reinterpret_cast<const void*>(mpf_auto + 0ULL), 8);
    std::memcpy(&layer_heads, reinterpret_cast<const void*>(mpf_auto + 344ULL), 8);
    if (auto_hdr < 0x10000ull || !nxrt::mem::is_mapped(auto_hdr, 4)) return 0;
    uint32_t layer_cnt = 0;
    std::memcpy(&layer_cnt, reinterpret_cast<const void*>(auto_hdr + 0ULL), 4);
    if (layer_cnt == 0 || layer_cnt > 64) return 0;
    if (layer_heads < 0x10000ull || !nxrt::mem::is_mapped(layer_heads, static_cast<size_t>(layer_cnt) * 8ULL)) return 0;

    const uint32_t zero = 0;
    std::memcpy(reinterpret_cast<void*>(mpf_auto + 132ULL), &zero, 4);

    size_t evicted = 0;
    const uint32_t far_bits = 0xc7c35000u;  // -100000.0f
    for (uint32_t li = 0; li < layer_cnt; ++li) {
        uint64_t chunk = 0;
        std::memcpy(&chunk, reinterpret_cast<const void*>(layer_heads + static_cast<uint64_t>(li) * 8ULL), 8);
        for (int ci = 0; chunk && ci < 8192; ++ci) {
            if (chunk < 0x10000ull || !nxrt::mem::is_mapped(chunk, 72)) break;
            uint64_t next = 0;
            std::memcpy(&next, reinterpret_cast<const void*>(chunk + 40ULL), 8);
            uint16_t inst_cnt = 0, flags = 0;
            std::memcpy(&inst_cnt, reinterpret_cast<const void*>(chunk + 0ULL), 2);
            if (release_all || inst_cnt == 0) {
                std::memcpy(&flags, reinterpret_cast<const void*>(chunk + 2ULL), 2);
                flags = static_cast<uint16_t>(flags | 0x100u);
                std::memcpy(reinterpret_cast<void*>(chunk + 2ULL), &flags, 2);
                std::memcpy(reinterpret_cast<void*>(chunk + 4ULL), &far_bits, 4);
                std::memcpy(reinterpret_cast<void*>(chunk + 12ULL), &far_bits, 4);
                ++evicted;
            }
            if (next == chunk) break;
            chunk = next;
        }
    }
    uint64_t pos_cache = 0;
    std::memcpy(&pos_cache, reinterpret_cast<const void*>(mpf_auto + 192ULL), 8);
    if (release_all && pos_cache >= 0x10000ull && nxrt::mem::is_mapped(pos_cache, layer_cnt * 16ull)) {
        for (uint32_t li = 0; li < layer_cnt; ++li) {   // x, y, z of each layer's last generation point
            const uint64_t p = pos_cache + li * 16ull;
            for (uint64_t axis = 0; axis < 3; ++axis) std::memcpy(reinterpret_cast<void*>(p + axis * 4), &far_bits, 4);
        }
    }
    return evicted;
}

static size_t evict_empty_mpf_auto_chunks(uint64_t mpf_auto) { return release_mpf_auto_chunks(mpf_auto, false); }

static bool is_seam_mpf_subtile_pool_expanded(uint64_t node) {
    if (node < 0x10000ull || !nxrt::mem::is_mapped(node + 0x90ULL, 0x28)) return false;
    uint64_t active_bm = 0, subtile_ptrs = 0;
    std::memcpy(&active_bm, reinterpret_cast<const void*>(node + 0x90ULL), 8);
    std::memcpy(&subtile_ptrs, reinterpret_cast<const void*>(node + 0xb0ULL), 8);
    return active_bm >= 0x10000ull && subtile_ptrs > active_bm;
}

// Grass fade. Each loaded grass resource has a fade block (start, 1/(end-start)) per grass type; the game writes
// it once, when the resource loads. They are recorded at upload so a scale change can rewrite them all at once.
struct GrassFadeTile {
    uint64_t table = 0, buf = 0;   // the type table the upload walks, and the GPU buffer it writes
    float k = 1.0f;                // fade scale the buffer was last written with
};
static std::mutex g_fade_mu;
static std::unordered_map<uint64_t, GrassFadeTile> g_fade_tiles;   // grass resource -> its fade block

static float grass_fade_scale() {
    if (!nxrt::extras::world_lod_enabled()) return 1.0f;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.lod_enable) return 1.0f;
    return grass_effective_scale(grass_scale_for_pool(cfg.grass_dist_scale));
}

// False for entries the game treats as "no fade" (it substitutes 7000-8000 m for those).
static bool scaled_grass_fade(float s0, float s1, float k, float& o0, float& o1) {
    if (!std::isfinite(s0) || !std::isfinite(s1) || s1 <= s0 || s1 > 1000.0f) return false;
    o0 = s0 * k;
    o1 = (std::max)((std::min)(s1 * k, 320.0f), o0 + 1.0f);
    return true;
}

static bool read_grass_fade_tile(uint64_t res, GrassFadeTile& t) {
    auto rd64 = [](uint64_t a, uint64_t& v) {
        if (a < 0x10000ull || !nxrt::mem::is_mapped(a, 8)) return false;
        std::memcpy(&v, reinterpret_cast<const void*>(a), 8);
        return v != 0;
    };
    uint64_t hdr = 0, holder = 0, buf = 0;
    if (res < 0x10000ull || !rd64(res + 16, hdr) || !rd64(res + 144, holder) || !rd64(holder, buf)) return false;
    if (!nxrt::mem::is_mapped(hdr + 16, 8)) return false;
    uint32_t off = 0;
    int32_t count = 0;
    std::memcpy(&off, reinterpret_cast<const void*>(hdr + 16), 4);
    std::memcpy(&count, reinterpret_cast<const void*>(hdr + 20), 4);
    if (count <= 0 || count > 64) return false;
    t.table = hdr + off;
    t.buf = buf;
    return nxrt::mem::is_mapped(t.table, count * 52u) && nxrt::mem::is_mapped(t.buf, count * 56u);
}

static nxrt::GuestFn g_upload_grass_fade = nullptr;   // DrMdoCtlMpf::uploadFadeUbo (f_71007fdba0)

// On a scale change, re-runs the game's own fade upload for each loaded resource the way reqReadMpf does
// ([seam+48] = resource, then the call); the 0x7fdc70 hook applies the scale. Writing the buffer directly
// made the grass flicker.
static void refresh_grass_fade(::Ctx* c, uint64_t seam_all) {
    if (!g_upload_grass_fade || !nxrt::mem::is_mapped(seam_all + 1880, 8)) return;
    const float k = grass_fade_scale();
    uint64_t todo[64];
    unsigned n_todo = 0;
    {
        std::lock_guard<std::mutex> lk(g_fade_mu);
        bool stale = false;
        for (const auto& kv : g_fade_tiles) stale |= kv.second.k != k;
        if (!stale) return;
        // Only resources still held by a seam node ([node+112]) and unchanged since their upload are
        // re-uploaded; the rest may have been freed and are forgotten.
        uint64_t node = 0;
        std::memcpy(&node, reinterpret_cast<const void*>(seam_all + 1880), 8);
        for (int guard = 0; node >= 0x10000ull && guard < 64 && nxrt::mem::is_mapped(node + 112, 8); ++guard) {
            uint64_t res = 0;
            std::memcpy(&res, reinterpret_cast<const void*>(node + 112), 8);
            const auto it = g_fade_tiles.find(res);
            GrassFadeTile now;
            if (it != g_fade_tiles.end() && it->second.k != k && n_todo < 64 && read_grass_fade_tile(res, now) &&
                now.table == it->second.table && now.buf == it->second.buf) {
                todo[n_todo++] = res;
            }
            std::memcpy(&node, reinterpret_cast<const void*>(node + 8), 8);
        }
        for (auto it = g_fade_tiles.begin(); it != g_fade_tiles.end();) {
            if (it->second.k != k && std::find(todo, todo + n_todo, it->first) == todo + n_todo) it = g_fade_tiles.erase(it);
            else ++it;
        }
    }
    if (n_todo == 0) return;
    uint64_t old_res = 0;
    std::memcpy(&old_res, reinterpret_cast<const void*>(seam_all + 48), 8);
    const ::Ctx saved = *c;
    for (unsigned i = 0; i < n_todo; ++i) {
        std::memcpy(reinterpret_cast<void*>(seam_all + 48), &todo[i], 8);
        c->x[0] = seam_all;
        g_upload_grass_fade(c);
        *c = saved;
    }
    std::memcpy(reinterpret_cast<void*>(seam_all + 48), &old_res, 8);
    NXLOG_I("xc2-lod", "grass fade %.2fx applied live: %u resources re-uploaded", k, n_todo);
}

static void apply_seam_mpf_grass_distance(uint64_t seam_all) {
    if (!seam_all) return;
    static std::atomic<bool> s_any_modified_fast{false};
    if (!nxrt::extras::world_lod_enabled() && !s_any_modified_fast.load(std::memory_order_relaxed)) return;
    const auto cfg = nxrt::extras::world_override_live();
    static std::mutex s_mu;
    static std::unordered_map<uint64_t, std::pair<float, float>> s_orig_dist;
    static bool s_any_modified = false;
    static float s_last_logged_gs = -1.0f;
    static bool s_last_logged_en = false;
    static std::chrono::steady_clock::time_point s_last_pool_log{};

    std::lock_guard<std::mutex> lk(s_mu);
    if (!cfg.lod_enable && !s_any_modified) return;
    if (s_orig_dist.size() > 4096) s_orig_dist.clear();

    const float gs = cfg.lod_enable ? grass_scale_for_pool(cfg.grass_dist_scale) : 1.0f;
    const float eff_gs = cfg.lod_enable ? grass_effective_scale(gs) : 1.0f;
    // Cells placed under the old setting are never replaced (a bald ring that lasts until a restart), so a
    // change releases every chunk and the game places them again, as after a fresh load.
    static float s_placed_gs = -1.0f;
    const bool replace_all = s_placed_gs >= 0.0f && gs != s_placed_gs;
    s_placed_gs = gs;
    size_t released = 0;
    auto rd_u64 = [](uint64_t addr, uint64_t& out) -> bool {
        if (addr < 0x10000ull || !nxrt::mem::is_mapped(addr, 8)) return false;
        std::memcpy(&out, reinterpret_cast<const void*>(addr), 8);
        return true;
    };

    uint64_t node = 0;
    if (!rd_u64(seam_all + 1880ULL, node)) return;

    size_t touched = 0;
    size_t touched_auto = 0;
    uint64_t mpf_mgr = 0;
    uint32_t max_subtiles = 0;
    uint32_t total_subtiles = 0;
    uint32_t total_subtile_bytes = 0;
    bool any_expanded = false;
    struct AutoLayerSample {
        uint8_t mode;
        uint8_t density;
        uint8_t sub_mode;
        float orig;
        float target;
        float step;
    };
    std::vector<AutoLayerSample> auto_samples;
    static bool s_auto_logged_once = false;

    auto resolve_orig = [&](uint64_t dist_addr, float& cur_out, float& orig_out) -> bool {
        if (!nxrt::mem::is_mapped(dist_addr, 4)) return false;
        std::memcpy(&cur_out, reinterpret_cast<const void*>(dist_addr), 4);
        if (!std::isfinite(cur_out) || cur_out < 1.0f || cur_out > 800.0f) return false;
        auto it = s_orig_dist.find(dist_addr);
        orig_out = (it == s_orig_dist.end() || std::fabs(cur_out - it->second.second) > 0.05f)
                       ? cur_out
                       : it->second.first;
        return true;
    };
    auto write_scaled_dist = [&](uint64_t dist_addr, float cur, float orig, float target) -> bool {
        const bool modified = std::fabs(cur - target) > 0.01f;
        if (modified) {
            std::memcpy(reinterpret_cast<void*>(dist_addr), &target, 4);
        }
        s_orig_dist[dist_addr] = {orig, target};
        return modified;
    };
    auto scale_cached_dist = [&](uint64_t dist_addr, float max_cap) -> bool {
        float cur = 0.0f, orig = 0.0f;
        if (!resolve_orig(dist_addr, cur, orig)) return false;
        const float target = cfg.lod_enable ? std::clamp(orig * eff_gs, 5.0f, max_cap) : orig;
        write_scaled_dist(dist_addr, cur, orig, target);
        return true;
    };

    for (int n_iter = 0; node && n_iter < 64; ++n_iter) {
        uint64_t mpf_auto = 0, work = 0, trees = 0, next_node = 0;
        int16_t tree_cnt = 0;
        if (!rd_u64(node + 8ULL, next_node)) break;

        if (node >= 0x10000ull && nxrt::mem::is_mapped(node + 88ULL, 24)) {
            uint32_t loaded_st = 0, st_bytes = 0;
            std::memcpy(&loaded_st, reinterpret_cast<const void*>(node + 88ULL), 4);
            std::memcpy(&st_bytes, reinterpret_cast<const void*>(node + 104ULL), 4);
            if (loaded_st <= kSeamSubtileMaxSlots) {
                max_subtiles = (std::max)(max_subtiles, loaded_st);
                total_subtiles += loaded_st;
                if (st_bytes < 0x10000000u) total_subtile_bytes += st_bytes;
            }
            any_expanded |= is_seam_mpf_subtile_pool_expanded(node);
        }

        // Procedural grass carpet (DrMdoCtlMpfAuto): quantize distance to immutable grid step S
        // and never cross between f_71008011a0 (<40m) and f_71008028a0 (>=40m) or bitmask indices underflow.
        uint64_t auto_hdr = 0, auto_layers = 0;
        if (rd_u64(node + 200ULL, mpf_auto) && mpf_auto &&
            rd_u64(mpf_auto + 0ULL, auto_hdr) && auto_hdr && nxrt::mem::is_mapped(auto_hdr, 4) &&
            rd_u64(mpf_auto + 8ULL, auto_layers) && auto_layers) {
            if (!mpf_mgr) rd_u64(mpf_auto + 360ULL, mpf_mgr);
            uint64_t pos_cache = 0;
            rd_u64(mpf_auto + 192ULL, pos_cache);

            uint32_t layer_cnt = 0;
            std::memcpy(&layer_cnt, reinterpret_cast<const void*>(auto_hdr), 4);
            if (layer_cnt > 0 && layer_cnt <= 64) {
                bool node_auto_changed = false;
                for (uint32_t li = 0; li < layer_cnt; ++li) {
                    const uint64_t layer_addr = auto_layers + static_cast<uint64_t>(li) * 12ULL;
                    if (!nxrt::mem::is_mapped(layer_addr, 12)) continue;
                    uint8_t density = 0, mode = 0, sub_mode = 0;
                    std::memcpy(&density, reinterpret_cast<const void*>(layer_addr + 0ULL), 1);
                    std::memcpy(&mode, reinterpret_cast<const void*>(layer_addr + 1ULL), 1);
                    std::memcpy(&sub_mode, reinterpret_cast<const void*>(layer_addr + 5ULL), 1);

                    const uint64_t dist_addr = layer_addr + 8ULL;
                    float cur = 0.0f, orig = 0.0f;
                    if (!resolve_orig(dist_addr, cur, orig)) continue;

                    float step = 0.0f, min_d = 0.0f, max_d = 320.0f;
                    if (mode == 3) {
                        if (sub_mode == 2) {
                            step = 20.0f; min_d = 20.0f; max_d = 320.0f;
                        } else if (sub_mode == 1) {
                            step = 10.0f; min_d = 10.0f; max_d = 320.0f;
                        } else {
                            continue;  // f_7100801d40 hardcodes 50.0f
                        }
                    } else if (density >= 6 && orig >= 40.0f) {
                        step = 10.0f; min_d = 40.0f; max_d = 320.0f;  // f_71008028a0 main grass carpet
                    } else {
                        step = (density <= 2) ? 40.0f : (density <= 5 ? 20.0f : 10.0f);
                        min_d = step;
                        max_d = (density >= 6) ? 30.0f : 320.0f;  // keep within f_71008011a0 (< 40m)
                    }

                    const float raw = std::clamp(orig * eff_gs, min_d, max_d);
                    const float target = cfg.lod_enable
                                             ? std::clamp(std::floor(raw / step) * step, min_d, max_d)
                                             : orig;
                    if (write_scaled_dist(dist_addr, cur, orig, target)) {
                        node_auto_changed = true;
                        if (pos_cache) {
                            const uint64_t px_addr = pos_cache + static_cast<uint64_t>(li) * 16ULL;
                            if (nxrt::mem::is_mapped(px_addr, 12)) {
                                const uint32_t far_bits = 0xc7c35000u;  // -100000.0f
                                std::memcpy(reinterpret_cast<void*>(px_addr + 0ULL), &far_bits, 4);
                                std::memcpy(reinterpret_cast<void*>(px_addr + 4ULL), &far_bits, 4);
                                std::memcpy(reinterpret_cast<void*>(px_addr + 8ULL), &far_bits, 4);
                            }
                        }
                    }
                    ++touched_auto;
                    if (cfg.lod_enable && !s_auto_logged_once && auto_samples.size() < 8) {
                        auto_samples.push_back({mode, density, sub_mode, orig, target, step});
                    }
                }
                if (replace_all) {
                    released += release_mpf_auto_chunks(mpf_auto, true);
                } else if (node_auto_changed) {
                    evict_empty_mpf_auto_chunks(mpf_auto);
                }
            }
        }

        // Hand-placed wildflowers & foliage (DrMdoCtlMpfWork)
        if (rd_u64(node + 208ULL, work) && work &&
            node >= 0x10000ull && nxrt::mem::is_mapped(node + 84ULL, 2) &&
            rd_u64(node + 224ULL, trees) && trees) {
            std::memcpy(&tree_cnt, reinterpret_cast<const void*>(node + 84ULL), 2);
            uint64_t types = 0;
            if (tree_cnt > 0 && tree_cnt <= 64 && rd_u64(work, types) && types) {
                for (int ti = 0; ti < tree_cnt; ++ti) {
                    uint64_t tree = 0;
                    if (!rd_u64(trees + static_cast<uint64_t>(ti) * 8ULL, tree) || !tree) continue;
                    if (!nxrt::mem::is_mapped(tree + 24ULL, 4)) continue;
                    int32_t entry_cnt = 0;
                    std::memcpy(&entry_cnt, reinterpret_cast<const void*>(tree + 24ULL), 4);
                    if (entry_cnt <= 0 || entry_cnt > 512) continue;
                    uint64_t entries = 0;
                    if (!rd_u64(tree + 8ULL, entries) || !entries) continue;

                    for (int ei = 0; ei < entry_cnt; ++ei) {
                        const uint64_t entry_addr = entries + static_cast<uint64_t>(ei) * 32ULL + 28ULL;
                        if (!nxrt::mem::is_mapped(entry_addr, 2)) continue;
                        uint16_t type_idx = 0;
                        std::memcpy(&type_idx, reinterpret_cast<const void*>(entry_addr), 2);
                        if (type_idx > 2048u) continue;
                        const uint64_t dist_addr = types + static_cast<uint64_t>(type_idx) * 24ULL + 12ULL;
                        if (scale_cached_dist(dist_addr, 600.0f)) ++touched;
                    }
                }
            }
        }
        node = next_node;
    }

    if (replace_all) NXLOG_I("xc2-lod", "grass %.2fx: %zu chunks released for re-placement", gs, released);
    const auto now = std::chrono::steady_clock::now();
    const bool param_changed = (cfg.lod_enable != s_last_logged_en) ||
                               (std::fabs(gs - s_last_logged_gs) > 0.02f);
    const bool periodic_due = cfg.lod_enable &&
                              ((now - s_last_pool_log) >= std::chrono::seconds(10));
    if ((touched > 0 || touched_auto > 0) && (param_changed || periodic_due)) {
        s_last_logged_en = cfg.lod_enable;
        s_last_logged_gs = gs;
        s_last_pool_log = now;

        const size_t total_b = g_mpf_pool_bytes.load(std::memory_order_relaxed);
        size_t free_b = 0, max_free = 0, free_blks = 0;
        uint64_t blk = 0, prev_blk = 0;
        if (mpf_mgr && rd_u64(mpf_mgr + 216ULL, blk)) {
            for (int bi = 0; blk && bi < 16384; ++bi) {
                if (blk < 0x10000ull || !nxrt::mem::is_mapped(blk, 48)) break;
                uint32_t sz = 0;
                std::memcpy(&sz, reinterpret_cast<const void*>(blk + 28ULL), 4);
                if (sz > total_b) break;
                free_b += sz;
                max_free = (std::max)(max_free, static_cast<size_t>(sz));
                ++free_blks;
                uint64_t next_blk = 0;
                if (!rd_u64(blk + 40ULL, next_blk) || next_blk == blk || next_blk == prev_blk) break;
                prev_blk = blk;
                blk = next_blk;
            }
        }
        const size_t clamped_free = (std::min)(free_b, total_b);
        const size_t used_b = mpf_mgr ? (total_b - clamped_free) : 0;
        const float pct = 100.0f * static_cast<float>(used_b) / static_cast<float>(total_b);
        const unsigned max_cap = any_expanded ? (kSeamSubtileMaxSlots - 1u) : 10u;
        NXLOG_I("xc2-lod", "MPF grass %s %.2fx (work=%zu, auto=%zu) | pool used=%zu/%zu KiB (%.1f%%, free_blks=%zu, max_free=%zu KiB) | subtiles=%u (max=%u/%u, %u KiB)",
                cfg.lod_enable ? "ON" : "OFF", gs, touched, touched_auto,
                used_b / 1024, total_b / 1024, pct, free_blks, max_free / 1024,
                total_subtiles, max_subtiles, max_cap, total_subtile_bytes / 1024u);
        if (cfg.lod_enable) {
            NXLOG_I("xc2-lod", "seam checkRead calls/frame = %u (the distance override runs on every one of them)",
                    g_mpf_check_calls_last.load(std::memory_order_relaxed));
        }
        // Handover 202: the Mpf tuning page (main+0xe8e000) is where the game keeps the streaming window's numbers -
        // four counts at 0xcbc/0xcc4/0xccc/0xcd4 and two distances at 0xcb4/0xcd0. The window itself is the pointer at
        // [mgr+0x3d18]; DrMdoCtlMpfAutoMgr::init points it at base+0x2e2000, and the next structure starts at
        // base+0x2e3e00, so 7680 bytes are available while f_71008011a0 only addresses four sub-regions inside it
        // (+0 .. +1536, +3072, +4608, +6144). Which number actually binds the window is the open question, so print
        // them instead of guessing; the deltas also confirm the layout on the real build.
        if (cfg.lod_enable && g_main_base && mpf_mgr) {
            const uint64_t page = g_main_base + 0xe8e000ull;
            if (nxrt::mem::is_mapped(page + 0x0cb4ull, 0x24)) {
                float dist_a = 0.0f, dist_b = 0.0f;
                uint32_t cnt1 = 0, cnt2 = 0, cnt3 = 0, cnt4 = 0;
                std::memcpy(&dist_a, reinterpret_cast<const void*>(page + 0x0cb4ull), 4);
                std::memcpy(&cnt1, reinterpret_cast<const void*>(page + 0x0cbcull), 4);
                std::memcpy(&cnt2, reinterpret_cast<const void*>(page + 0x0cc4ull), 4);
                std::memcpy(&cnt3, reinterpret_cast<const void*>(page + 0x0ccbull), 4);
                std::memcpy(&dist_b, reinterpret_cast<const void*>(page + 0x0cd0ull), 4);
                std::memcpy(&cnt4, reinterpret_cast<const void*>(page + 0x0cd4ull), 4);
                uint64_t win_ptr = 0, vis_ptr = 0, alloc_base = 0;
                // DrMdoCtlMpfAutoMgr::init stores the allocator's return value at [mgr+0x3d28] (c_00ae.cpp:10921),
                // not at [mgr+0]; using the wrong slot made the first version of this line print garbage deltas.
                rd_u64(mpf_mgr + 0x3d28ull, alloc_base);
                rd_u64(mpf_mgr + 0x3d18ull, win_ptr);
                rd_u64(mpf_mgr + 0x3d10ull, vis_ptr);
                NXLOG_I("xc2-lod",
                        "Mpf tuning page: dist 0xcb4=%.1f 0xcd0=%.1f | count 0xcbc=%u 0xcc4=%u 0xcd4=%u (0xccc=%u raw)"
                        " | window-base=+0x%llx vis-base=+0x%llx",
                        dist_a, dist_b, cnt1, cnt2, cnt4, cnt3,
                        static_cast<unsigned long long>(win_ptr && alloc_base ? win_ptr - alloc_base : 0ull),
                        static_cast<unsigned long long>(vis_ptr && alloc_base ? vis_ptr - alloc_base : 0ull));
            }
        }
    }
    if (cfg.lod_enable && !auto_samples.empty() && !s_auto_logged_once) {
        s_auto_logged_once = true;
        for (size_t i = 0; i < auto_samples.size(); ++i) {
            const auto& s = auto_samples[i];
            NXLOG_I("xc2-lod", "  auto[%zu]: mode=%u density=%u sub=%u orig=%.1f -> target=%.1f (step=%.0f)",
                    i, static_cast<unsigned>(s.mode), static_cast<unsigned>(s.density),
                    static_cast<unsigned>(s.sub_mode), s.orig, s.target, s.step);
        }
    }
    s_any_modified = cfg.lod_enable;
    s_any_modified_fast.store(cfg.lod_enable, std::memory_order_relaxed);
}

static void wrap_teardown_821b40(::Ctx* c) {
    if (nxrt::extras::world_lod_enabled()) {
        g_mpf_check_calls_last.store(g_mpf_check_calls_this_frame.exchange(0, std::memory_order_relaxed),
                                     std::memory_order_relaxed);
    }
    if (c && c->x[0]) {
        refresh_grass_fade(c, c->x[0]);
        apply_seam_mpf_grass_distance(c->x[0]);
    }
    if (c && g_teardown_fps.load(std::memory_order_relaxed) > 60) handle_teardown_tick(c->x[0], true);
    if (g_orig_821b40) g_orig_821b40(c);
}

static void wrap_teardown_822570(::Ctx* c) {
    if (c) handle_teardown_tick(c->x[0], true);
    if (g_orig_822570) g_orig_822570(c);
}

static void wrap_teardown_822600(::Ctx* c) {
    if (c) handle_teardown_tick(c->x[0], false);
    if (g_orig_822600) g_orig_822600(c);
}

static void arm_seam_grass_hook_301(uint64_t main_base) {
    if (g_orig_821b40) return;
    nxrt::extras::pbr_sync_toggles();
    g_orig_821b40 = nxrt::fn_lookup(main_base + 0x821b40ull);
    g_upload_grass_fade = nxrt::fn_lookup(main_base + 0x7fdba0ull);
    if (g_orig_821b40) {
        nxrt::fn_register(main_base + 0x821b40ull, wrap_teardown_821b40);
    }

    // Break the 40m stream-in / 60m stream-out hysteresis window on DrMdoCtlSeamMpf chunks:
    //  - inline 0x710082a928 (after w25=+40.0f, w26=-40.0f in DrMdoCtlSeamAll::reqReadMpf)
    //  - entry 0x7100892790 (DrMdoCtlSeamMpf::checkRead, right after f_710082a600 refreshes SEAM_MPFMAP_READ_CHECK)
    nxrt::hook_add_inline(main_base + 0x82a928ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_lod_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.lod_enable) return;
        const float gs = grass_scale_for_pool(cfg.grass_dist_scale);
        const float eff_gs = grass_effective_scale(gs);
        const float load_d = std::clamp(40.0f * eff_gs, 40.0f, 360.0f);
        const float neg_load_d = -load_d;
        uint32_t pos_bits = 0, neg_bits = 0;
        std::memcpy(&pos_bits, &load_d, 4);
        std::memcpy(&neg_bits, &neg_load_d, 4);
        c->x[25] = static_cast<uint64_t>(pos_bits);
        c->x[26] = static_cast<uint64_t>(neg_bits);
    });

    nxrt::hook_add_entry(main_base + 0x892790ull, [](::Ctx*, uint64_t, void*) -> int {
        if (!nxrt::extras::world_lod_enabled()) return 0;
        g_mpf_check_calls_this_frame.fetch_add(1, std::memory_order_relaxed);
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.lod_enable) return 0;
        const uint64_t addr = g_main_base + 0x0e8ecd0ull;
        if (!g_main_base || !nxrt::mem::is_mapped(addr, 4)) return 0;
        float orig = 0.0f;
        std::memcpy(&orig, reinterpret_cast<const void*>(addr), 4);
        if (!std::isfinite(orig) || orig < 10.0f || orig > 300.0f) return 0;
        const float gs = grass_scale_for_pool(cfg.grass_dist_scale);
        const float eff_gs = grass_effective_scale(gs);
        const float load_d = std::clamp(40.0f * eff_gs, 40.0f, 360.0f);
        const float unload_d = std::clamp((std::max)(orig * eff_gs, load_d + 40.0f), 40.5f, 400.0f);
        std::memcpy(reinterpret_cast<void*>(addr), &unload_d, 4);
        const int load_m = static_cast<int>(load_d);
        if (g_mpf_stream_last_load_m.exchange(load_m, std::memory_order_relaxed) != load_m) {
            NXLOG_I("xc2-lod", "MPF seam streaming expanded: load=%.0fm unload=%.0fm (orig=%.1fm, gs=%.2fx)",
                    load_d, unload_d, orig, gs);
        }
        return 0;
    });

    // With [pbr] world on: add 48 MiB to the DrMdoCtlMpfAutoMgr grass instance pool and grow the visible list
    // ([mgr+15632]) 128 KiB -> 2 MiB, without disturbing the auxiliary offsets (+0x2e2000/+0x2e3e00).
    nxrt::hook_add_inline(main_base + 0x832528ull, [](::Ctx* c, uint64_t, void*) {
        g_tl_mpf_alloc_expanded = false;
        if (c && static_cast<uint32_t>(c->x[1]) == kMpfOrigAllocSize && nxrt::extras::world_lod_enabled()) {
            c->x[1] = static_cast<uint64_t>(kMpfOrigAllocSize + kMpfExpandedPoolBytes + kMpfExpandedVisListBytes);
            g_tl_mpf_alloc_expanded = true;
        }
    });

    nxrt::hook_add_inline(main_base + 0x832578ull, [](::Ctx* c, uint64_t, void*) {
        const bool expanded = g_tl_mpf_alloc_expanded;
        g_tl_mpf_alloc_expanded = false;
        if (!c || static_cast<uint32_t>(c->x[10]) != kMpfOrigPoolBytes) return;
        // A new manager: vanilla until the redirect below succeeds.
        g_mpf_pool_live.store(0, std::memory_order_relaxed);
        g_mpf_pool_bytes.store(kMpfOrigPoolBytes, std::memory_order_relaxed);
        if (!expanded) return;
        const uint64_t ptr_slot = c->x[19] + 0x3d28ULL;
        if (ptr_slot < 0x10000ull || !nxrt::mem::is_mapped(ptr_slot, 8)) return;
        uint64_t base_ptr = 0;
        std::memcpy(&base_ptr, reinterpret_cast<const void*>(ptr_slot), 8);
        const uint64_t big_pool = base_ptr + kMpfOrigAllocSize;
        const uint64_t big_vis = big_pool + kMpfExpandedPoolBytes;
        if (base_ptr < 0x10000ull ||
            !nxrt::mem::is_mapped(big_pool, kMpfExpandedPoolBytes + kMpfExpandedVisListBytes)) return;
        std::memcpy(reinterpret_cast<void*>(c->x[19] + 0xe8ULL), &big_pool, 8);
        std::memcpy(reinterpret_cast<void*>(c->x[19] + 0x3d10ULL), &big_vis, 8);
        c->x[8] = big_pool;
        c->x[10] = static_cast<uint64_t>(kMpfExpandedPoolBytes);
        g_mpf_pool_bytes.store(kMpfExpandedPoolBytes, std::memory_order_relaxed);
        g_mpf_pool_live.store(1, std::memory_order_relaxed);
        static std::atomic<bool> s_pool_logged{false};
        if (!s_pool_logged.exchange(true, std::memory_order_relaxed)) {
            NXLOG_I("xc2-lod", "DrMdoCtlMpfAutoMgr expanded: pool 2816 -> %u KiB (base=0x%llx), vis_list 128 -> %u KiB (base=0x%llx)",
                    kMpfExpandedPoolBytes / 1024u, static_cast<unsigned long long>(big_pool),
                    kMpfExpandedVisListBytes / 1024u, static_cast<unsigned long long>(big_vis));
        }
    });

    // Grass fade (DrMdoCtlMpf::uploadFadeUbo, after ldp s0,s1): each grass type fades out between s0 and s1 at
    // the stock distance, so extended grass was placed but faded away. Both ends scale with the grass; moving only
    // s1 darkened near grass (handover 202). refresh_grass_fade() updates resources already loaded.
    nxrt::hook_add_inline(main_base + 0x7fdc70ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        const float k = grass_fade_scale();
        if (c->x[22] == 0) {   // first type: remember the resource ([x19+48]) whatever the scale
            uint64_t res = 0;
            GrassFadeTile t;
            if (nxrt::mem::is_mapped(c->x[19] + 48, 8)) std::memcpy(&res, reinterpret_cast<const void*>(c->x[19] + 48), 8);
            if (read_grass_fade_tile(res, t) && t.table == c->x[23]) {
                t.k = k;
                std::lock_guard<std::mutex> lk(g_fade_mu);
                if (g_fade_tiles.size() > 512) g_fade_tiles.clear();
                g_fade_tiles[res] = t;
            }
        }
        float o0 = 0.0f, o1 = 0.0f;
        if (k == 1.0f || !scaled_grass_fade(c->v[0].f[0], c->v[1].f[0], k, o0, o1)) return;
        c->v[0].f[0] = o0;
        c->v[1].f[0] = o1;
    });

    // Grass blades (mode 3, sub-mode 0, 5 m cells): the game hard-codes their radius at 50 m and ignores the
    // layer distance, so they only follow the grass slider here. Sub-modes 1 and 2 use the layer distance.
    nxrt::hook_add_inline(main_base + 0x801e18ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_lod_enabled()) return;
        const uint32_t sub = static_cast<uint32_t>(c->x[5]);
        if (sub == 1u || sub == 2u) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.lod_enable) return;
        const float gs = grass_scale_for_pool(cfg.grass_dist_scale);
        if (gs == 1.0f) return;
        const float r = std::clamp(50.0f * gs, 25.0f, kGrassBladeMaxRadius);
        c->v[8].f[0] = r;
        static std::atomic<int> s_last_r{-1};
        const int r_m = static_cast<int>(r);
        if (s_last_r.exchange(r_m, std::memory_order_relaxed) != r_m) {
            NXLOG_I("xc2-lod", "grass blade radius: 50m -> %.0fm (gs=%.2fx)", r, gs);
        }
    });

    // Expand DrMdoCtlSeamMpf sub-tile slot pool from 10 slots to 256 (max 255 resident)
    // and scale its +-60m sub-tile stream-in/active box (s3 at 0x7100893d18) when [pbr] world is enabled.
    nxrt::hook_add_inline(main_base + 0x892408ull, [](::Ctx* c, uint64_t, void*) {
        g_tl_seam_subtile_expanded = false;
        if (!c || c->x[1] == 0 || c->x[1] >= 0x10000000ULL || !nxrt::extras::world_lod_enabled()) return;
        const uint64_t mpf_hdr = c->x[20];
        if (mpf_hdr < 0x10000ull || !nxrt::mem::is_mapped(mpf_hdr + 0x1cULL, 4)) return;
        int32_t off1c = 0;
        std::memcpy(&off1c, reinterpret_cast<const void*>(mpf_hdr + 0x1cULL), 4);
        if (off1c == 0) return;
        const uint64_t auto_hdr = static_cast<uint64_t>(static_cast<int64_t>(mpf_hdr) + off1c);
        if (auto_hdr < 0x10000ull || !nxrt::mem::is_mapped(auto_hdr + 0x5cULL, 4)) return;
        uint32_t off5c = 0;
        std::memcpy(&off5c, reinterpret_cast<const void*>(auto_hdr + 0x5cULL), 4);
        if (off5c != 0) {
            c->x[1] += kSeamSubtileAllocPad;
            g_tl_seam_subtile_expanded = true;
        }
    });

    nxrt::hook_add_inline(main_base + 0x89263cull, [](::Ctx* c, uint64_t, void*) {
        const bool expanded = g_tl_seam_subtile_expanded;
        g_tl_seam_subtile_expanded = false;
        if (!expanded || !c) return;
        const uint64_t node = c->x[19];
        if (node < 0x10000ull || !nxrt::mem::is_mapped(node + 0x78ULL, 0x50)) return;
        uint64_t orig_ptrs = 0, active_bm = 0;
        uint32_t bm_sz = 0;
        std::memcpy(&active_bm, reinterpret_cast<const void*>(node + 0x90ULL), 8);
        std::memcpy(&bm_sz, reinterpret_cast<const void*>(node + 0xa0ULL), 4);
        std::memcpy(&orig_ptrs, reinterpret_cast<const void*>(node + 0xb0ULL), 8);
        if (orig_ptrs == 0 || active_bm < 0x10000ull || bm_sz == 0 || bm_sz > 0x100000u) return;

        const uint64_t ext_base = (active_bm + static_cast<uint64_t>(bm_sz) + 31ULL) & ~31ULL;
        if (!nxrt::mem::is_mapped(ext_base, kSeamSubtilePoolBytes)) return;
        std::memset(reinterpret_cast<void*>(ext_base), 0, kSeamSubtilePoolBytes);

        const uint64_t structs_ptr = ext_base;
        const uint64_t ptrs_ptr    = ext_base + 0x7000ULL;
        const uint64_t handles_ptr = ext_base + 0x7800ULL;
        const uint64_t ids_ptr     = ext_base + 0x8000ULL;
        for (uint32_t i = 0; i < kSeamSubtileMaxSlots; ++i) {
            const uint64_t p = structs_ptr + static_cast<uint64_t>(i) * 0x70ULL;
            std::memcpy(reinterpret_cast<void*>(ptrs_ptr + static_cast<uint64_t>(i) * 8ULL), &p, 8);
        }
        std::memcpy(reinterpret_cast<void*>(node + 0x98ULL), &ids_ptr, 8);
        std::memcpy(reinterpret_cast<void*>(node + 0xa8ULL), &structs_ptr, 8);
        std::memcpy(reinterpret_cast<void*>(node + 0xb0ULL), &ptrs_ptr, 8);
        std::memcpy(reinterpret_cast<void*>(node + 0xb8ULL), &handles_ptr, 8);

        static std::atomic<bool> s_st_pool_logged{false};
        if (!s_st_pool_logged.exchange(true, std::memory_order_relaxed)) {
            NXLOG_I("xc2-lod", "DrMdoCtlSeamMpf sub-tile pool expanded: 10 -> 255 slots (node=0x%llx, ext=0x%llx)",
                    static_cast<unsigned long long>(node), static_cast<unsigned long long>(ext_base));
        }
    });

    nxrt::hook_add_inline(main_base + 0x893d1cull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_lod_enabled() || !is_seam_mpf_subtile_pool_expanded(c->x[0])) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.lod_enable) return;
        const float orig_r = c->v[3].f[0];
        if (!std::isfinite(orig_r) || orig_r < 5.0f || orig_r > 300.0f) return;
        const float gs = grass_scale_for_pool(cfg.grass_dist_scale);
        const float eff_gs = grass_effective_scale(gs);
        const float step = c->v[4].f[0];
        const float max_safe_r = (std::isfinite(step) && step > 1.0f) ? (std::min)(480.0f, 5.0f * step) : 480.0f;
        const float margin = (gs > 1.01f) ? 40.0f : 0.0f;
        const float new_r = std::clamp(orig_r * eff_gs + margin, 30.0f, (std::max)(orig_r, max_safe_r));
        c->v[3].f[0] = new_r;
        static std::atomic<int> s_last_st_r_m{-1};
        const int rm = static_cast<int>(new_r);
        if (s_last_st_r_m.exchange(rm, std::memory_order_relaxed) != rm) {
            NXLOG_I("xc2-lod", "SeamMpf sub-tile active radius scaled: %.0fm -> %.0fm (grid_step=%.1fm, gs=%.2fx)",
                    orig_r, new_r, step, gs);
        }
    });

    nxrt::hook_add_inline(main_base + 0x893f10ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_lod_enabled() || !is_seam_mpf_subtile_pool_expanded(c->x[0])) return;
        if (static_cast<uint32_t>(c->x[20]) < (kSeamSubtileMaxSlots - 1u)) {
            c->x[20] = 0ULL;
        }
    });

    nxrt::hook_add_entry(main_base + 0x7fedc0ull, [](::Ctx* c, uint64_t, void*) -> int {
        if (c && c->x[0] && nxrt::extras::world_lod_enabled()) {
            evict_empty_mpf_auto_chunks(c->x[0]);
        }
        return 0;
    });

    if (g_orig_821b40) {
        NXLOG_I("xc2-lod", "hooked DrMdoCtlSeamAll::update (0x821b40) + seam streaming (0x82a928/0x892790) + gated 48MB grass pool/2MB vis_list (0x832528/0x832578) + sub-tile pool/box (0x892408/0x89263c/0x893d1c/0x893f10) + pos-cache evict (0x7fedc0) + vanilla color blend + blade radius (0x801e18) + grass fade (0x7fdc70)");
    }
}

static void csm_scale_res(::Ctx* c, int cascade_idx) {
    if (!c) return;
    static std::atomic<bool> s_csm_casc3_dirty{false};
    const bool restore_casc3 = cascade_idx == 2 && s_csm_casc3_dirty.load(std::memory_order_relaxed);
    if (!nxrt::extras::world_csm_enabled() && !restore_casc3) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) {
        if (cascade_idx == 2 && c->x[19] && nxrt::mem::is_mapped(c->x[19] + 0x18d34ull, 4)) {
            uint32_t cur3 = 0;
            std::memcpy(&cur3, reinterpret_cast<const void*>(c->x[19] + 0x18d34ull), 4);
            if (cur3 != 256u) {
                const uint32_t v = 256u;
                std::memcpy(reinterpret_cast<void*>(c->x[19] + 0x18d34ull), &v, 4);
                c->x[23] = 1u;
            }
            s_csm_casc3_dirty.store(false, std::memory_order_relaxed);
        }
        return;
    }
    const uint32_t orig = static_cast<uint32_t>(c->x[8]);
    if (orig < 64u || orig > 2048u) return;
    const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
    uint32_t scaled = static_cast<uint32_t>(std::lround(static_cast<float>(orig) * rs));
    scaled = (scaled + 31u) & ~63u;
    scaled = std::clamp(scaled, 256u, 4096u);
    c->x[8] = scaled;

    if (cascade_idx == 2 && c->x[19] && nxrt::mem::is_mapped(c->x[19] + 0x18d34ull, 4)) {
        uint32_t cur3 = 0;
        std::memcpy(&cur3, reinterpret_cast<const void*>(c->x[19] + 0x18d34ull), 4);
        uint32_t tgt3 = static_cast<uint32_t>(std::lround(256.0f * rs));
        tgt3 = std::clamp((tgt3 + 31u) & ~63u, 256u, 1024u);
        if (cur3 != tgt3) {
            std::memcpy(reinterpret_cast<void*>(c->x[19] + 0x18d34ull), &tgt3, 4);
            c->x[23] = 1u;
        }
        if (tgt3 != 256u) s_csm_casc3_dirty.store(true, std::memory_order_relaxed);
    }

    static std::atomic<uint32_t> s_last_logged_res{0};
    if (cascade_idx == 0 && s_last_logged_res.exchange(scaled, std::memory_order_relaxed) != scaled) {
        NXLOG_I("xc2-csm", "CSM cascade resolution live override: %u -> %u (%.2fx, dist=%.2fx, dbias=%.2fx, nbias=%.2f)",
                orig, scaled, rs, cfg.csm_dist_scale, cfg.csm_depth_bias, cfg.csm_normal_bias);
    }
}

static uint64_t g_csm_main_base = 0;

static void csm_scale_dist(::Ctx* c, int cascade_idx) {
    if (!c || !nxrt::extras::world_csm_enabled()) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) return;
    const float d = c->v[0].f[0];
    if (!std::isfinite(d) || d <= 0.1f || d > 10000.0f) return;
    const float ds = nxrt::extras::clamp_shadow_dist(cfg.csm_dist_scale);
    // C0 (16m) & C1 (80m) take full dist scale to push out near/mid cascade pop-in;
    // C2 (434m) uses gentler half-slope scaling so distant draw calls do not tank FPS.
    const float eff = (cascade_idx == 2) ? (1.0f + (ds - 1.0f) * 0.5f) : ds;
    c->v[0].f[0] = d * eff;
    static std::atomic<int> s_last_range_dm[3] = {-1, -1, -1};   // decimetres, so tiny jitter is not logged
    const int range_dm = static_cast<int>(d * eff * 10.0f);
    if (s_last_range_dm[cascade_idx].exchange(range_dm, std::memory_order_relaxed) != range_dm) {
        NXLOG_I("xc2-csm", "shadow cascade %d range: %.1f m -> %.1f m (%.2fx)", cascade_idx, d, d * eff, ds);
    }
}

static void csm_scale_bias(::Ctx* c, float floor_bias) {
    if (!c || !nxrt::extras::world_csm_enabled()) return;
    const auto cfg = nxrt::extras::world_override_live();
    if (!cfg.csm_enable) return;
    uint32_t bits = static_cast<uint32_t>(c->x[8]);
    float orig_bias = 0.0f;
    std::memcpy(&orig_bias, &bits, 4);
    if (!std::isfinite(orig_bias) || orig_bias <= 0.0f) return;
    const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
    const float ds = nxrt::extras::clamp_shadow_dist(cfg.csm_dist_scale);
    const float bs = std::clamp(cfg.csm_depth_bias, 0.25f, 3.0f);
    const float d32_mul = cfg.csm_d32_depth ? 0.65f : 1.0f;
    const float d32_floor = cfg.csm_d32_depth ? (floor_bias * 0.4f) : floor_bias;
    const float new_bias = (std::max)(d32_floor, orig_bias * (ds / rs) * bs * d32_mul);
    std::memcpy(&bits, &new_bias, 4);
    c->x[8] = bits;
}

static void csm_maybe_resize_char_shadow_rt(::Ctx* c, uint64_t obj, bool enable, float res_scale) {
    if (!c || !obj || !g_csm_main_base) return;
    if (!nxrt::mem::is_mapped(obj + 64ull, 8)) return;
    uint64_t rt = 0;
    std::memcpy(&rt, reinterpret_cast<const void*>(obj + 64ull), 8);
    if (!rt || !nxrt::mem::is_mapped(rt + 2160ull, 12)) return;

    float cur_sz = 0.0f;
    uint16_t sz_enum = 0;
    std::memcpy(&cur_sz, reinterpret_cast<const void*>(rt + 2160ull), 4);
    std::memcpy(&sz_enum, reinterpret_cast<const void*>(rt + 2170ull), 2);
    static constexpr float kVanillaSizeTbl[6] = {128.0f, 256.0f, 512.0f, 1024.0f, 1536.0f, 2048.0f};
    if (sz_enum < 1 || sz_enum > 6) return;
    const float vanilla_sz = kVanillaSizeTbl[sz_enum - 1];
    float target_sz = vanilla_sz;
    if (enable) {
        uint32_t scaled = static_cast<uint32_t>(std::lround(vanilla_sz * nxrt::extras::clamp_shadow_res(res_scale)));
        scaled = std::clamp((scaled + 31u) & ~63u, 256u, 4096u);
        target_sz = static_cast<float>(scaled);
    }
    if (std::fabs(cur_sz - target_sz) < 0.5f) return;

    auto fn_destroy = nxrt::fn_lookup(g_csm_main_base + 0x8df5a0ull);
    auto fn_create = nxrt::fn_lookup(g_csm_main_base + 0x8df5b0ull);
    if (!fn_destroy || !fn_create) return;
    if (!nxrt::mem::is_mapped(g_csm_main_base + 0xe70970ull, 8)) return;
    uint64_t fmt_ptr = 0;
    std::memcpy(&fmt_ptr, reinterpret_cast<const void*>(g_csm_main_base + 0xe70970ull), 8);
    if (!fmt_ptr || !nxrt::mem::is_mapped(fmt_ptr, 4)) return;
    uint32_t fmt = 0;
    std::memcpy(&fmt, reinterpret_cast<const void*>(fmt_ptr), 4);

    ::Ctx saved = *c;
    c->x[0] = rt;
    fn_destroy(c);
    *c = saved;
    c->x[0] = rt;
    c->x[1] = fmt;
    c->x[2] = 0;
    c->x[3] = 0;
    c->v[0].f[0] = target_sz;
    c->v[1].f[0] = target_sz;
    fn_create(c);
    *c = saved;
    std::memcpy(reinterpret_cast<void*>(rt + 2160ull), &target_sz, 4);
    NXLOG_I("xc2-csm", "DrPixlShadowObjDir (character/dynamic shadow) live resize: %.0f -> %.0f", cur_sz, target_sz);
}

static void compute_sim_sun_dir_301(float tod, float azim_offset_deg, float min_pitch_deg, float out_dir[3]) {
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    float t = std::fmod(tod, 1.0f);
    if (t < 0.0f) t += 1.0f;
    const float hour = t * 24.0f;
    const float min_y = std::sin(std::clamp(min_pitch_deg, 10.0f, 75.0f) * kDegToRad);

    auto smoothstep_h = [](float e0, float e1, float x) -> float {
        const float v = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return v * v * (3.0f - 2.0f * v);
    };
    auto eval_day = [&](float h, float& lx, float& ly, float& lz) {
        const float u = std::clamp((h - 5.25f) / 14.0f, 0.0f, 1.0f);
        const float theta = u * 3.14159265f;
        const float tilt = 24.0f * kDegToRad;
        lx = std::cos(theta);
        ly = (std::max)(std::sin(theta) * std::cos(tilt), min_y);
        lz = std::sin(theta) * std::sin(tilt);
    };
    auto eval_night = [&](float h, float& lx, float& ly, float& lz) {
        const float night_h = (h >= 18.75f) ? (h - 18.75f) : (h + 5.25f);
        const float u = std::clamp(night_h / 11.0f, 0.0f, 1.0f);
        const float theta = u * 3.14159265f;
        const float tilt = 32.0f * kDegToRad;
        lx = -std::cos(theta);
        ly = (std::max)(std::sin(theta) * std::cos(tilt), (std::max)(min_y, 0.2588f));
        lz = -std::sin(theta) * std::sin(tilt);
    };

    float lx = 0.0f, ly = 1.0f, lz = 0.0f;
    if (hour >= 5.25f && hour < 5.75f) {
        float nx = 0.0f, ny = 1.0f, nz = 0.0f, dx = 0.0f, dy = 1.0f, dz = 0.0f;
        eval_night(hour, nx, ny, nz);
        eval_day(hour, dx, dy, dz);
        const float w = smoothstep_h(5.25f, 5.75f, hour);
        lx = nx + (dx - nx) * w;
        ly = ny + (dy - ny) * w;
        lz = nz + (dz - nz) * w;
    } else if (hour >= 5.75f && hour < 18.75f) {
        eval_day(hour, lx, ly, lz);
    } else if (hour >= 18.75f && hour < 19.25f) {
        float dx = 0.0f, dy = 1.0f, dz = 0.0f, nx = 0.0f, ny = 1.0f, nz = 0.0f;
        eval_day(hour, dx, dy, dz);
        eval_night(hour, nx, ny, nz);
        const float w = smoothstep_h(18.75f, 19.25f, hour);
        lx = dx + (nx - dx) * w;
        ly = dy + (ny - dy) * w;
        lz = dz + (nz - dz) * w;
    } else {
        eval_night(hour, lx, ly, lz);
    }

    const float base_azim = (143.0f + azim_offset_deg) * kDegToRad;
    const float ca = std::cos(base_azim);
    const float sa = std::sin(base_azim);
    const float rx = lx * ca - lz * sa;
    const float rz = lx * sa + lz * ca;
    const float len = std::sqrt(rx * rx + ly * ly + rz * rz);
    const float inv = (len > 1e-5f) ? (1.0f / len) : 1.0f;
    out_dir[0] = rx * inv;
    out_dir[1] = ly * inv;
    out_dir[2] = rz * inv;
}

static void sample_xc2_light_snapshot_301(uint64_t main_base) {
    if (!nxrt::extras::pbr_lighting_enabled() && !nxrt::extras::pbr_sim_sun_enabled()) return;
    // One-time: the official toon gradient LUTs go from the player's own bf2 archive to the PBR composite (XC2 toon_grad).
    xc2::toon_grad::ensure_loaded();
    auto read_t = [](uint64_t addr, auto& out) -> bool {
        if (addr < 0x10000ull || addr > (UINT64_MAX - sizeof(out))) return false;
        if (!nxrt::mem::is_mapped(addr, sizeof(out))) return false;
        std::memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(out));
        return true;
    };
    {
        float v_mat[16] = {}, vp_mat[16] = {};
        if (read_t(main_base + 0x11a9a60ull, v_mat) && read_t(main_base + 0x11a9ae0ull, vp_mat)) {
            nxrt::extras::pbr_set_camera_matrices(v_mat, vp_mat);
        }
    }
    auto norm3 = [](const float v[3], float out[3], float sign) -> bool {
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
        const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (len < 1e-5f) return false;
        const float inv = sign / len;
        out[0] = v[0] * inv;
        out[1] = v[1] * inv;
        out[2] = v[2] * inv;
        return true;
    };
    auto finite3 = [](const float v[3]) -> bool {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
               std::fabs(v[0]) < 1e6f && std::fabs(v[1]) < 1e6f && std::fabs(v[2]) < 1e6f;
    };

    uint64_t ctx = 0;
    if (!read_t(main_base + 0x11c4090ull, ctx) || !ctx) return;
    uint64_t light_man = 0;
    if (!read_t(ctx + 1456ull, light_man) || !light_man) return;

    // Verify core DrLightMan span is mapped before reading fields.
    if (light_man < 0x10000ull || !nxrt::mem::is_mapped(light_man, 448)) return;

    nxrt::extras::PbrLightSnapshot snap{};

    float sun_travel[3] = {}, sun_col[3] = {}, amb_col[3] = {}, char_travel[3] = {};
    float sun_int = 0.0f;
    int32_t dir_count = 0;
    if (!read_t(light_man + 272ull, sun_travel) ||
        !read_t(light_man + 288ull, sun_col) ||
        !read_t(light_man + 300ull, amb_col) ||
        !read_t(light_man + 336ull, char_travel) ||
        !read_t(light_man + 352ull, sun_int) ||
        !read_t(light_man + 360ull, dir_count)) {
        return;
    }

    if (!norm3(sun_travel, snap.sun_dir_ws, -1.0f)) {
        snap.sun_dir_ws[0] = 0.0f; snap.sun_dir_ws[1] = 1.0f; snap.sun_dir_ws[2] = 0.0f;
    }
    if (finite3(sun_col)) {
        snap.sun_color[0] = (std::max)(0.0f, sun_col[0]);
        snap.sun_color[1] = (std::max)(0.0f, sun_col[1]);
        snap.sun_color[2] = (std::max)(0.0f, sun_col[2]);
    }
    snap.sun_intensity = std::isfinite(sun_int) ? (std::max)(0.0f, sun_int) : 0.0f;

    float tod = -1.0f;
    if (read_t(ctx + 7520ull, tod) && std::isfinite(tod) && tod >= 0.0f && tod <= 2.0f) {
        tod = std::fmod(tod, 1.0f);
        if (tod < 0.0f) tod += 1.0f;
        snap.has_time_of_day = true;
        snap.time_of_day = tod;
    }

    const auto wcfg = nxrt::extras::world_override_live();
    const auto dbg_cfg = nxrt::extras::pbr_debug_live();
    if (dbg_cfg.sim_sun_arc && snap.has_time_of_day) {
        const float min_pitch = wcfg.csm_enable ? wcfg.csm_min_sun_pitch : 12.0f;
        compute_sim_sun_dir_301(snap.time_of_day, dbg_cfg.sim_sun_azim_offset, min_pitch, snap.sun_dir_ws);
        snap.sun_simulated = true;
    }

    if (finite3(amb_col)) {
        snap.ambient_color[0] = (std::max)(0.0f, amb_col[0]);
        snap.ambient_color[1] = (std::max)(0.0f, amb_col[1]);
        snap.ambient_color[2] = (std::max)(0.0f, amb_col[2]);
    }
    if (!norm3(char_travel, snap.char_dir_ws, -1.0f)) {
        snap.char_dir_ws[0] = snap.sun_dir_ws[0];
        snap.char_dir_ws[1] = snap.sun_dir_ws[1];
        snap.char_dir_ws[2] = snap.sun_dir_ws[2];
    }

    if (dir_count >= 2) {
        float sec_col[3] = {}, sec_travel[3] = {};
        if (read_t(light_man + 376ull, sec_col) && read_t(light_man + 416ull, sec_travel) &&
            finite3(sec_col) && norm3(sec_travel, snap.sec_dir_ws, -1.0f)) {
            snap.has_secondary_dir = true;
            snap.sec_color[0] = (std::max)(0.0f, sec_col[0]);
            snap.sec_color[1] = (std::max)(0.0f, sec_col[1]);
            snap.sec_color[2] = (std::max)(0.0f, sec_col[2]);
        }
    }

    float cam_pos[3] = {};
    const bool have_cam = read_t(main_base + 0x11a9b20ull, cam_pos) && finite3(cam_pos);

    auto smoothstep_f = [](float e0, float e1, float x) -> float {
        const float v = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return v * v * (3.0f - 2.0f * v);
    };
    const float sun_luma = 0.2126f * snap.sun_color[0] + 0.7152f * snap.sun_color[1] + 0.0722f * snap.sun_color[2];
    const float raw_sun_weight = smoothstep_f(0.02f, 0.35f, snap.sun_intensity) *
                                 smoothstep_f(0.08f, 0.65f, sun_luma);

    {
        static std::mutex s_smooth_mu;
        static struct {
            bool initialized = false;
            std::chrono::steady_clock::time_point last_tp{};
            bool prev_has_tod = false;
            float prev_tod = 0.0f;
            bool prev_sim = false;
            bool prev_have_cam = false;
            float prev_cam_pos[3] = {};
            float sun_weight = 0.0f;
            float sun_intensity = 0.0f;
            float sun_color[3] = {1.0f, 1.0f, 1.0f};
            float sun_dir_ws[3] = {0.0f, 1.0f, 0.0f};
        } s_smooth;

        const auto now_tp = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lk(s_smooth_mu);
        const float dt = s_smooth.initialized
            ? std::chrono::duration<float>(now_tp - s_smooth.last_tp).count()
            : 0.0f;

        if (s_smooth.initialized && dt < 1e-4f) {
            snap.sun_weight = s_smooth.sun_weight;
            snap.sun_intensity = s_smooth.sun_intensity;
            for (int i = 0; i < 3; ++i) {
                snap.sun_color[i] = s_smooth.sun_color[i];
                snap.sun_dir_ws[i] = s_smooth.sun_dir_ws[i];
            }
        } else {
            bool hard_reset = !s_smooth.initialized || (wcfg.sun_smooth_time <= 0.01f) || (dt > 0.5f);
            if (!hard_reset && have_cam && s_smooth.prev_have_cam) {
                const float dx = cam_pos[0] - s_smooth.prev_cam_pos[0];
                const float dy = cam_pos[1] - s_smooth.prev_cam_pos[1];
                const float dz = cam_pos[2] - s_smooth.prev_cam_pos[2];
                if (dx * dx + dy * dy + dz * dz > 50.0f * 50.0f) {
                    hard_reset = true;
                }
            }

            if (hard_reset) {
                s_smooth.initialized = true;
                s_smooth.sun_weight = raw_sun_weight;
                s_smooth.sun_intensity = snap.sun_intensity;
                for (int i = 0; i < 3; ++i) {
                    s_smooth.sun_color[i] = snap.sun_color[i];
                    s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                }
            } else {
                float tau_w = std::clamp(wcfg.sun_smooth_time, 0.05f, 4.0f);
                float tau_dir = (std::max)(0.25f, tau_w * 0.5f);
                if (snap.has_time_of_day && s_smooth.prev_has_tod) {
                    float tod_delta = std::fabs(snap.time_of_day - s_smooth.prev_tod);
                    if (tod_delta > 0.5f) tod_delta = 1.0f - tod_delta;
                    if (tod_delta > 0.04f || (dt > 1e-4f && (tod_delta / dt) > 0.03f)) {
                        tau_w = (std::min)(tau_w, 0.12f);
                        tau_dir = (std::min)(tau_dir, 0.12f);
                    }
                }
                if (snap.sun_simulated != s_smooth.prev_sim) {
                    tau_w = (std::min)(tau_w, 0.12f);
                    tau_dir = (std::min)(tau_dir, 0.12f);
                }

                const float dt_clamped = std::clamp(dt, 1e-4f, 0.1f);
                const float alpha_w = 1.0f - std::exp(-dt_clamped / tau_w);
                const float alpha_dir = 1.0f - std::exp(-dt_clamped / tau_dir);

                s_smooth.sun_weight += (raw_sun_weight - s_smooth.sun_weight) * alpha_w;
                s_smooth.sun_intensity += (snap.sun_intensity - s_smooth.sun_intensity) * alpha_w;
                for (int i = 0; i < 3; ++i) {
                    s_smooth.sun_color[i] += (snap.sun_color[i] - s_smooth.sun_color[i]) * alpha_w;
                }

                const float dot = s_smooth.sun_dir_ws[0] * snap.sun_dir_ws[0] +
                                  s_smooth.sun_dir_ws[1] * snap.sun_dir_ws[1] +
                                  s_smooth.sun_dir_ws[2] * snap.sun_dir_ws[2];
                if (dot < -0.95f) {
                    for (int i = 0; i < 3; ++i) s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                } else {
                    float bx = s_smooth.sun_dir_ws[0] + (snap.sun_dir_ws[0] - s_smooth.sun_dir_ws[0]) * alpha_dir;
                    float by = s_smooth.sun_dir_ws[1] + (snap.sun_dir_ws[1] - s_smooth.sun_dir_ws[1]) * alpha_dir;
                    float bz = s_smooth.sun_dir_ws[2] + (snap.sun_dir_ws[2] - s_smooth.sun_dir_ws[2]) * alpha_dir;
                    const float blen = std::sqrt(bx * bx + by * by + bz * bz);
                    if (blen > 1e-5f) {
                        const float inv = 1.0f / blen;
                        s_smooth.sun_dir_ws[0] = bx * inv;
                        s_smooth.sun_dir_ws[1] = by * inv;
                        s_smooth.sun_dir_ws[2] = bz * inv;
                    } else {
                        for (int i = 0; i < 3; ++i) s_smooth.sun_dir_ws[i] = snap.sun_dir_ws[i];
                    }
                }
            }

            s_smooth.last_tp = now_tp;
            s_smooth.prev_has_tod = snap.has_time_of_day;
            s_smooth.prev_tod = snap.time_of_day;
            s_smooth.prev_sim = snap.sun_simulated;
            s_smooth.prev_have_cam = have_cam;
            if (have_cam) {
                for (int i = 0; i < 3; ++i) s_smooth.prev_cam_pos[i] = cam_pos[i];
            }

            snap.sun_weight = s_smooth.sun_weight;
            snap.sun_intensity = s_smooth.sun_intensity;
            for (int i = 0; i < 3; ++i) {
                snap.sun_color[i] = s_smooth.sun_color[i];
                snap.sun_dir_ws[i] = s_smooth.sun_dir_ws[i];
            }
        }
    }
    snap.sun_active = (snap.sun_weight > 0.05f);

    struct RankedLight {
        nxrt::extras::PbrPointLight pt;
        float score = 0.0f;
    };
    RankedLight cands[512];
    uint32_t cand_count = 0;

    auto push_candidate = [&](const float pos[3], const float col[3], float rad) {
        if (!finite3(pos) || !finite3(col) || !std::isfinite(rad) || rad <= 0.05f || rad >= 5000.0f) return;
        const float r = (std::max)(0.0f, col[0]);
        const float g = (std::max)(0.0f, col[1]);
        const float b = (std::max)(0.0f, col[2]);
        const float max_c = (std::max)({r, g, b});
        if (max_c <= 1e-4f) return;
        ++snap.visible_point_lights;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        float score = luma * rad;
        if (have_cam) {
            const float dx = pos[0] - cam_pos[0];
            const float dy = pos[1] - cam_pos[1];
            const float dz = pos[2] - cam_pos[2];
            const float dist_sq = dx * dx + dy * dy + dz * dz;
            score = (luma * rad * rad) / (dist_sq + rad * rad + 1.0f);
        }
        if (cand_count < std::size(cands)) {
            RankedLight& rl = cands[cand_count++];
            rl.pt.pos_ws[0] = pos[0];
            rl.pt.pos_ws[1] = pos[1];
            rl.pt.pos_ws[2] = pos[2];
            rl.pt.radius = rad;
            rl.pt.color[0] = r;
            rl.pt.color[1] = g;
            rl.pt.color[2] = b;
            rl.pt.intensity = luma;
            rl.score = score;
        }
    };

    auto sample_tiled_collector = [&]() {
        uint64_t dr_draw = 0, dr_light_pass = 0, pos_collector = 0, tiled = 0;
        if (!read_t(ctx + 128ull, dr_draw) || !dr_draw) return;
        if (!read_t(dr_draw + 24ull, dr_light_pass) || !dr_light_pass) return;
        if (!read_t(dr_light_pass + 80ull, pos_collector) || !pos_collector) return;
        if (!read_t(pos_collector + 32ull, tiled) || tiled < 0x10000ull) return;
        if (!nxrt::mem::is_mapped(tiled, 928)) return;

        int32_t ring_idx = -1;
        if (!read_t(main_base + 0x11c4f40ull, ring_idx) || ring_idx < 0 || ring_idx >= 4) return;

        uint64_t cam_man = 0, cam = 0;
        if (!read_t(ctx + 1448ull, cam_man) || !cam_man) return;
        if (!read_t(cam_man + 16ull, cam) || cam < 0x10000ull) return;
        if (!nxrt::mem::is_mapped(cam, 128)) return;

        float m0[3] = {}, m1[3] = {}, m2[3] = {}, tv[3] = {};
        if (!read_t(cam + 64ull, m0) ||
            !read_t(cam + 80ull, m1) ||
            !read_t(cam + 96ull, m2) ||
            !read_t(cam + 112ull, tv)) {
            return;
        }
        if (!finite3(m0) || !finite3(m1) || !finite3(m2) || !finite3(tv)) return;
        auto len_sq_ok = [](const float v[3]) {
            const float ls = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
            return ls >= 0.5f && ls <= 2.0f;
        };
        if (!len_sq_ok(m0) || !len_sq_ok(m1) || !len_sq_ok(m2)) return;

        auto vs_to_ws = [&](const float v[3], float out[3]) {
            const float dx = v[0] - tv[0];
            const float dy = v[1] - tv[1];
            const float dz = v[2] - tv[2];
            out[0] = dx * m0[0] + dy * m0[1] + dz * m0[2];
            out[1] = dx * m1[0] + dy * m1[1] + dz * m1[2];
            out[2] = dx * m2[0] + dy * m2[1] + dz * m2[2];
        };

        uint32_t pt_count = 0, sp_count = 0;
        if (!read_t(tiled + 232ull, pt_count)) pt_count = 0;
        if (!read_t(tiled + 236ull, sp_count)) sp_count = 0;
        if (pt_count > 256u) pt_count = 256u;
        if (sp_count > 256u) sp_count = 256u;

        uint64_t pt_buf = 0, sp_buf = 0;
        read_t(tiled + 24ull + static_cast<uint64_t>(ring_idx) * 8ull, pt_buf);
        read_t(tiled + 80ull + static_cast<uint64_t>(ring_idx) * 8ull, sp_buf);

        auto ingest_tiled_buf = [&](uint64_t buf, uint32_t count, uint64_t stride) {
            if (buf < 0x10000ull || count == 0) return;
            if (!nxrt::mem::is_mapped(buf, static_cast<size_t>(count) * stride)) return;
            for (uint32_t i = 0; i < count; ++i) {
                const uint64_t entry = buf + static_cast<uint64_t>(i) * stride;
                float col[3] = {}, pos_vs[3] = {}, rad = 0.0f;
                if (!read_t(entry + 0ull, col) ||
                    !read_t(entry + 16ull, pos_vs) ||
                    !read_t(entry + 28ull, rad)) {
                    break;
                }
                ++snap.total_point_lights;
                if (!finite3(pos_vs)) continue;
                float pos[3] = {};
                vs_to_ws(pos_vs, pos);
                push_candidate(pos, col, rad);
            }
        };

        ingest_tiled_buf(pt_buf, pt_count, 48ull);
        ingest_tiled_buf(sp_buf, sp_count, 64ull);
    };

    auto walk_list = [&](uint64_t head_off, uint32_t max_nodes, uint64_t col_off, uint64_t rad_off) {
        uint64_t node = 0;
        if (!read_t(light_man + head_off, node)) return;
        for (uint32_t i = 0; i < max_nodes && node >= 0x10000ull; ++i) {
            if (!nxrt::mem::is_mapped(node, rad_off + 4ull)) break;
            ++snap.total_point_lights;
            uint64_t next = 0;
            uint32_t flags = 0;
            float pos[3] = {}, col[3] = {}, rad = 0.0f;
            if (!read_t(node + 16ull, next) ||
                !read_t(node + 28ull, flags) ||
                !read_t(node + 112ull, pos) ||
                !read_t(node + col_off, col) ||
                !read_t(node + rad_off, rad)) {
                break;
            }
            if ((flags & 0x40800001u) == 0u) {
                push_candidate(pos, col, rad);
            }
            if (next == node) break;
            node = next;
        }
    };

    sample_tiled_collector();
    if (snap.total_point_lights == 0) {
        walk_list(32ull, 256u, 144ull, 156ull);  // DrPointLight list (0xc0 stride)
        walk_list(48ull, 128u, 176ull, 192ull);  // DrSpotLight list (0xf0 stride)
    }

    if (cand_count > nxrt::extras::PbrLightSnapshot::kMaxPointLights) {
        std::partial_sort(cands, cands + nxrt::extras::PbrLightSnapshot::kMaxPointLights, cands + cand_count,
                          [](const RankedLight& a, const RankedLight& b) { return a.score > b.score; });
    } else if (cand_count > 1) {
        std::sort(cands, cands + cand_count,
                  [](const RankedLight& a, const RankedLight& b) { return a.score > b.score; });
    }
    snap.point_light_count = (std::min)(cand_count, nxrt::extras::PbrLightSnapshot::kMaxPointLights);
    for (uint32_t i = 0; i < snap.point_light_count; ++i) {
        snap.point_lights[i] = cands[i].pt;
    }

    snap.valid = true;
    nxrt::extras::pbr_set_light_snapshot(snap);

    static std::mutex s_log_mu;
    static struct {
        bool initialized = false;
        int last_sun_flag = -1;
        bool last_has_sec = false;
        float last_sun_dir[3] = {0.0f, 1.0f, 0.0f};
        float last_sec_dir[3] = {0.0f, 1.0f, 0.0f};
        float last_sun_col[3] = {0.0f, 0.0f, 0.0f};
        int64_t last_log_ms = 0;
    } s_log;

    const int sun_flag = snap.sun_active ? 1 : 0;
    bool should_log = false;
    {
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard<std::mutex> lk(s_log_mu);
        const bool first = !s_log.initialized;
        const bool sun_flipped = (s_log.last_sun_flag != sun_flag);
        const float sun_dot = snap.sun_dir_ws[0] * s_log.last_sun_dir[0] +
                              snap.sun_dir_ws[1] * s_log.last_sun_dir[1] +
                              snap.sun_dir_ws[2] * s_log.last_sun_dir[2];
        const bool sun_dir_changed = (sun_dot < 0.9994f);
        bool sec_dir_changed = (snap.has_secondary_dir != s_log.last_has_sec);
        if (snap.has_secondary_dir && s_log.last_has_sec) {
            const float sec_dot = snap.sec_dir_ws[0] * s_log.last_sec_dir[0] +
                                  snap.sec_dir_ws[1] * s_log.last_sec_dir[1] +
                                  snap.sec_dir_ws[2] * s_log.last_sec_dir[2];
            if (sec_dot < 0.9994f) sec_dir_changed = true;
        }
        const bool col_changed =
            (std::fabs(snap.sun_color[0] - s_log.last_sun_col[0]) > 0.25f) ||
            (std::fabs(snap.sun_color[1] - s_log.last_sun_col[1]) > 0.25f) ||
            (std::fabs(snap.sun_color[2] - s_log.last_sun_col[2]) > 0.25f);
        const int64_t elapsed = now_ms - s_log.last_log_ms;
        if (first || sun_flipped || elapsed >= 10000 ||
            ((sun_dir_changed || sec_dir_changed || col_changed) && elapsed >= 1000)) {
            should_log = true;
            s_log.initialized = true;
            s_log.last_sun_flag = sun_flag;
            s_log.last_has_sec = snap.has_secondary_dir;
            for (int i = 0; i < 3; ++i) {
                s_log.last_sun_dir[i] = snap.sun_dir_ws[i];
                s_log.last_sec_dir[i] = snap.sec_dir_ws[i];
                s_log.last_sun_col[i] = snap.sun_color[i];
            }
            s_log.last_log_ms = now_ms;
        }
    }

    if (should_log) {
        const int tod_mins = snap.has_time_of_day ? (static_cast<int>(snap.time_of_day * 1440.0f) % 1440) : 0;
        const int tod_hh = tod_mins / 60;
        const int tod_mm = tod_mins % 60;
        const float tod_raw = snap.has_time_of_day ? snap.time_of_day : -1.0f;
        const int sim_flag = snap.sun_simulated ? 1 : 0;
        if (snap.has_secondary_dir) {
            NXLOG_I("xc2-light",
                    "snapshot: sun=%d w=%.2f dc=%d tod=%02d:%02d(%.3f) sim=%d dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f "
                    "amb=(%.2f,%.2f,%.2f) chr=(%.2f,%.2f,%.2f) sec=(%.2f,%.2f,%.2f) "
                    "scol=(%.2f,%.2f,%.2f) pts=%u/%u/%u",
                    sun_flag, snap.sun_weight, dir_count, tod_hh, tod_mm, tod_raw, sim_flag,
                    snap.sun_dir_ws[0], snap.sun_dir_ws[1], snap.sun_dir_ws[2],
                    snap.sun_color[0], snap.sun_color[1], snap.sun_color[2], snap.sun_intensity,
                    snap.ambient_color[0], snap.ambient_color[1], snap.ambient_color[2],
                    snap.char_dir_ws[0], snap.char_dir_ws[1], snap.char_dir_ws[2],
                    snap.sec_dir_ws[0], snap.sec_dir_ws[1], snap.sec_dir_ws[2],
                    snap.sec_color[0], snap.sec_color[1], snap.sec_color[2],
                    snap.point_light_count, snap.visible_point_lights, snap.total_point_lights);
        } else {
            NXLOG_I("xc2-light",
                    "snapshot: sun=%d w=%.2f dc=%d tod=%02d:%02d(%.3f) sim=%d dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f "
                    "amb=(%.2f,%.2f,%.2f) chr=(%.2f,%.2f,%.2f) pts=%u/%u/%u",
                    sun_flag, snap.sun_weight, dir_count, tod_hh, tod_mm, tod_raw, sim_flag,
                    snap.sun_dir_ws[0], snap.sun_dir_ws[1], snap.sun_dir_ws[2],
                    snap.sun_color[0], snap.sun_color[1], snap.sun_color[2], snap.sun_intensity,
                    snap.ambient_color[0], snap.ambient_color[1], snap.ambient_color[2],
                    snap.char_dir_ws[0], snap.char_dir_ws[1], snap.char_dir_ws[2],
                    snap.point_light_count, snap.visible_point_lights, snap.total_point_lights);
        }

        uint64_t dl_node = 0;
        if (read_t(light_man + 16ull, dl_node)) {
            for (uint32_t i = 0; i < 6u && dl_node >= 0x10000ull; ++i) {
                if (!nxrt::mem::is_mapped(dl_node, 152ull)) break;
                uint64_t next = 0;
                uint32_t flags = 0;
                float dl_dir[3] = {}, dl_col[3] = {}, dl_int = 0.0f;
                if (!read_t(dl_node + 16ull, next) ||
                    !read_t(dl_node + 28ull, flags) ||
                    !read_t(dl_node + 112ull, dl_dir) ||
                    !read_t(dl_node + 128ull, dl_col) ||
                    !read_t(dl_node + 144ull, dl_int)) {
                    break;
                }
                NXLOG_I("xc2-light",
                        "dir_list[%u]: fl=0x%x dir=(%.2f,%.2f,%.2f) col=(%.2f,%.2f,%.2f) int=%.2f",
                        i, flags, dl_dir[0], dl_dir[1], dl_dir[2],
                        dl_col[0], dl_col[1], dl_col[2], dl_int);
                if (next == dl_node) break;
                dl_node = next;
            }
        }
    }
}

static void arm_csm_shadow_hooks_301(uint64_t main_base) {
    static std::atomic<bool> s_armed{false};
    if (s_armed.exchange(true, std::memory_order_relaxed)) return;
    g_csm_main_base = main_base;

    // Cascade 0/1/2 resolution, split distances (env[908/912/916] = 16/80/434m), and per-cascade depth bias in DrPixlShadowCacheMan::update (0x7100845f20)
    nxrt::hook_add_inline(main_base + 0x846078ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 0); });
    nxrt::hook_add_inline(main_base + 0x846158ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 1); });
    nxrt::hook_add_inline(main_base + 0x846244ull, [](::Ctx* c, uint64_t, void*) { csm_scale_res(c, 2); });

    nxrt::hook_add_inline(main_base + 0x84609cull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 0); });
    nxrt::hook_add_inline(main_base + 0x846180ull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 1); });
    nxrt::hook_add_inline(main_base + 0x84626cull, [](::Ctx* c, uint64_t, void*) { csm_scale_dist(c, 2); });

    nxrt::hook_add_inline(main_base + 0x84610cull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 2.5e-5f); });
    nxrt::hook_add_inline(main_base + 0x8461f8ull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 1.2e-4f); });
    nxrt::hook_add_inline(main_base + 0x8462ccull, [](::Ctx* c, uint64_t, void*) { csm_scale_bias(c, 5.0e-4f); });

    // DrPixlShadowCacheMan::update (0x7100845f20): override baked overhead env[892] shadow pitch with true or simulated sun elevation
    nxrt::hook_add_inline(main_base + 0x8463a8ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_csm_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        const auto dbg = nxrt::extras::pbr_debug_live();
        if (!cfg.csm_enable || (!cfg.csm_true_sun_angle && !dbg.sim_sun_arc)) return;
        const float orig_zenith = c->v[2].f[0];
        float sx = c->v[0].f[0];
        float sz = c->v[1].f[0];
        float sy = 0.0f;
        bool use_sim = false;
        if (dbg.sim_sun_arc) {
            const auto snap = nxrt::extras::pbr_light_snapshot();
            if (snap.valid && snap.sun_simulated) {
                sx = -snap.sun_dir_ws[0];
                sy = -snap.sun_dir_ws[1];
                sz = -snap.sun_dir_ws[2];
                c->v[0].f[0] = sx;
                c->v[1].f[0] = sz;
                use_sim = true;
            }
        }
        if (!use_sim) {
            if (!cfg.csm_true_sun_angle) return;
            const uint64_t sun_ptr = c->x[8];
            if (!sun_ptr || !nxrt::mem::is_mapped(sun_ptr + 272ull, 12)) return;
            std::memcpy(&sy, reinterpret_cast<const void*>(sun_ptr + 276ull), 4);
        }
        if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return;
        const float horiz = std::hypot(sx, sz);
        if (horiz < 1e-4f && std::fabs(sy) < 1e-4f) return;
        const float true_pitch = std::atan2(std::fabs(sy), horiz) * 57.2957795f;
        const float min_p = std::clamp(cfg.csm_min_sun_pitch, 10.0f, 75.0f);
        const float applied = std::clamp(true_pitch, min_p, 85.0f);
        // env[892] is zenith angle (y = -cos(theta), xz = sin(theta)*horiz)
        const float applied_zenith = 90.0f - applied;
        static std::atomic<float> s_last_logged{-999.0f};
        const float prev = s_last_logged.load(std::memory_order_relaxed);
        if (prev < -100.0f || std::fabs(applied - prev) >= 2.0f) {
            s_last_logged.store(applied, std::memory_order_relaxed);
            NXLOG_I("xc2-csm", "shadow pitch override (%s): env_zenith=%.1f deg (elev=%.1f), sun=(%.3f,%.3f,%.3f) true_elev=%.1f deg -> elev=%.1f deg (zenith=%.1f, min=%.0f)",
                    use_sim ? "sim" : "engine", orig_zenith, 90.0f - orig_zenith, sx, sy, sz, true_pitch, applied, applied_zenith, min_p);
        }
        c->v[2].f[0] = applied_zenith;
    });

    // SunShadowMask pass (0x7100841b30): capture CSM cascades 0..2 matrices + keep gDistAlpha[0] in lockstep with csm_char_dist
    nxrt::hook_add_inline(main_base + 0x8422b8ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        const bool want_pbr = nxrt::extras::pbr_lighting_enabled();
        const bool want_csm = nxrt::extras::world_csm_enabled();
        if (!want_pbr && !want_csm) return;
        const uint64_t sman = c->x[23];
        if (want_pbr && sman && nxrt::mem::is_mapped(sman + 0x5c50ull, 0x12830ull - 0x5c50ull)) {
            static constexpr uint64_t kCascBase[3] = {0x5c50ull, 0xc1f0ull, 0x12790ull};
            static constexpr uint64_t kMatOff[3]   = {0x5cb0ull, 0xc250ull, 0x127f0ull};
            static std::atomic<uint64_t> s_csm_serial{0};
            nxrt::extras::PbrCsmSnapshot snap;
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                float hdr[4] = {};
                std::memcpy(hdr, reinterpret_cast<const void*>(sman + kCascBase[i]), sizeof hdr);
                snap.dist[i] = hdr[0];
                snap.bias[i] = hdr[2];
                snap.zdepth[i] = hdr[3];
                std::memcpy(snap.mat[i], reinterpret_cast<const void*>(sman + kMatOff[i]), sizeof(snap.mat[i]));
                if (!std::isfinite(snap.dist[i]) || !std::isfinite(snap.bias[i]) || !std::isfinite(snap.zdepth[i])) {
                    ok = false;
                }
                for (float v : snap.mat[i]) {
                    if (!std::isfinite(v)) ok = false;
                }
            }
            if (ok) {
                snap.valid = true;
                snap.serial = s_csm_serial.fetch_add(1, std::memory_order_relaxed) + 1;
                nxrt::extras::pbr_set_csm_snapshot(snap);
                static bool s_logged_csm_mat = false;
                if (!s_logged_csm_mat) {
                    s_logged_csm_mat = true;
                    const float* m = snap.mat[0];
                    NXLOG_I("xc2-csm",
                            "captured CSM0..2 mats: dist=(%.2f,%.2f,%.2f) bias=(%.6g,%.6g,%.6g) zdepth=(%.1f,%.1f,%.1f) "
                            "gMat1=[%.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f | %.5f,%.5f,%.5f,%.5f]",
                            snap.dist[0], snap.dist[1], snap.dist[2],
                            snap.bias[0], snap.bias[1], snap.bias[2],
                            snap.zdepth[0], snap.zdepth[1], snap.zdepth[2],
                            m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                            m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
                }
            }
        }
        if (!want_csm || !c->x[2]) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.csm_enable) return;
        const float char_scale = std::clamp(cfg.csm_char_dist, 10.0f, 100.0f) / 100.0f;
        if (std::fabs(char_scale - 1.0f) <= 1e-4f) return;
        const uint64_t buf = c->x[2];
        if (!nxrt::mem::is_mapped(buf, 16)) return;
        float vals[4];
        std::memcpy(vals, reinterpret_cast<const void*>(buf), sizeof vals);
        vals[0] *= char_scale;
        vals[1] *= char_scale;
        std::memcpy(reinterpret_cast<void*>(buf), vals, sizeof vals);
    });

    // SunShadowMask pass (0x7100841b30): soften & slow native cloud shadow (shadowCloudSize / shadowCloudStr / shadowCloudScrollSpeed)
    nxrt::hook_add_inline(main_base + 0x8429bcull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[0].f[0];
        if (!std::isfinite(orig) || orig <= 1e-3f) return;
        const float scl = std::clamp(cfg.cloud_shadow_scale, 0.5f, 3.0f);
        c->v[0].f[0] = (std::max)(1.0f, orig * scl);
    });
    nxrt::hook_add_inline(main_base + 0x842a64ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[1].f[0];
        if (!std::isfinite(orig)) return;
        const float mult = std::clamp(cfg.cloud_shadow_strength, 0.0f, 1.5f);
        c->v[1].f[0] = std::clamp(orig * mult, 0.0f, 1.0f);
    });
    nxrt::hook_add_inline(main_base + 0x842a80ull, [](::Ctx* c, uint64_t, void*) {
        if (!c || !nxrt::extras::world_cloud_enabled()) return;
        const auto cfg = nxrt::extras::world_override_live();
        if (!cfg.cloud_shadow_override) return;
        const float orig = c->v[0].f[0];
        if (!std::isfinite(orig)) return;
        const float mult = std::clamp(cfg.cloud_shadow_speed, 0.0f, 2.0f);
        const float applied = orig * mult;
        c->v[0].f[0] = applied;

        static std::mutex s_cloud_log_mu;
        static float s_last_orig = -1.0f;
        static float s_last_mult = -1.0f;
        static float s_last_str = -1.0f;
        static float s_last_scl = -1.0f;
        bool log_now = false;
        {
            std::lock_guard<std::mutex> lk(s_cloud_log_mu);
            if (s_last_orig < 0.0f ||
                std::fabs(orig - s_last_orig) > 0.05f ||
                std::fabs(mult - s_last_mult) > 0.02f ||
                std::fabs(cfg.cloud_shadow_strength - s_last_str) > 0.02f ||
                std::fabs(cfg.cloud_shadow_scale - s_last_scl) > 0.05f) {
                log_now = true;
                s_last_orig = orig;
                s_last_mult = mult;
                s_last_str = cfg.cloud_shadow_strength;
                s_last_scl = cfg.cloud_shadow_scale;
            }
        }
        if (log_now) {
            NXLOG_I("xc2-cloud", "cloud shadow override: speed %.2f -> %.2f (%.2fx), str_mul=%.2fx, scale=%.2fx",
                    orig, applied, mult, cfg.cloud_shadow_strength, cfg.cloud_shadow_scale);
        }
    });

    // DrPixlShadowObjDir::update (0x7100861230): live-resize character/dynamic shadow RT + focus DIRSHW_FARMAX (100m -> csm_char_dist) + bias
    nxrt::hook_add_inline(main_base + 0x861448ull, [](::Ctx* c, uint64_t, void*) {
        if (!c) return;
        // Keep restoring stock values for a while after CSM goes off (several objects, retries).
        static constexpr int kRestoreCalls = 600;
        static std::atomic<int> s_csm_char_restore{0};
        const bool csm_on = nxrt::extras::world_csm_enabled();
        if (!csm_on && s_csm_char_restore.load(std::memory_order_relaxed) <= 0) return;
        const auto cfg = nxrt::extras::world_override_live();
        const uint64_t obj = c->x[20];
        csm_maybe_resize_char_shadow_rt(c, obj, cfg.csm_enable, cfg.csm_res_scale);
        if (!cfg.csm_enable) {
            if (obj && nxrt::mem::is_mapped(obj + 372ull, 4)) {
                const float vanilla_bias = 1.0e-4f;
                std::memcpy(reinterpret_cast<void*>(obj + 372ull), &vanilla_bias, 4);
            }
            s_csm_char_restore.fetch_sub(1, std::memory_order_relaxed);
            return;
        }
        s_csm_char_restore.store(kRestoreCalls, std::memory_order_relaxed);
        const float char_dist = std::clamp(cfg.csm_char_dist, 10.0f, 100.0f);
        const float char_scale = char_dist / 100.0f;
        const float rs = nxrt::extras::clamp_shadow_res(cfg.csm_res_scale);
        const float bs = std::clamp(cfg.csm_depth_bias, 0.25f, 3.0f);
        c->v[3].f[0] = char_dist;
        if (obj && nxrt::mem::is_mapped(obj + 372ull, 4)) {
            const float d32_mul = cfg.csm_d32_depth ? 0.65f : 1.0f;
            const float d32_floor = cfg.csm_d32_depth ? 6.0e-6f : 1.5e-5f;
            const float new_bias = (std::max)(d32_floor, 1.0e-4f * (char_scale / rs) * bs * d32_mul);
            std::memcpy(reinterpret_cast<void*>(obj + 372ull), &new_bias, 4);
        }
    });

    // Sample DrLightMan (sun/moon, ambient, char light, top-8 point/spot lights) on main renderSyncSys (0xb8eaa0)
    // and at deferred light pass entry (0x841120) right after DrEnv + DrLightMan lights are submitted to tiled collector.
    nxrt::hook_add_entry(main_base + 0xb8eaa0ull, [](::Ctx*, uint64_t, void*) -> int {
        if (g_csm_main_base) sample_xc2_light_snapshot_301(g_csm_main_base);
        return 0;
    });
    nxrt::hook_add_entry(main_base + 0x841120ull, [](::Ctx*, uint64_t, void*) -> int {
        if (g_csm_main_base) sample_xc2_light_snapshot_301(g_csm_main_base);
        return 0;
    });

    NXLOG_I("xc2-csm", "hooked CSM res/splits/bias (0x846078..0x8462cc) + true sun pitch (0x8463a8) + gDistAlpha[0] (0x8422b8) + cloud shadow (0x8429bc/a64/a80) + DrPixlShadowObjDir live resize (0x861448) + DrLightMan snapshot (0xb8eaa0, 0x841120)");
}

static void arm_teardown_cadence_301(uint64_t main_base, int64_t fps) {
    if (fps <= 60) return;
    g_teardown_fps.store(fps, std::memory_order_relaxed);
    arm_seam_grass_hook_301(main_base);
    g_orig_822570 = nxrt::fn_lookup(main_base + 0x822570ull);
    g_orig_822600 = nxrt::fn_lookup(main_base + 0x822600ull);
    if (g_orig_822570) nxrt::fn_register(main_base + 0x822570ull, wrap_teardown_822570);
    if (g_orig_822600) nxrt::fn_register(main_base + 0x822600ull, wrap_teardown_822600);
    NXLOG_I("xc2", "teardown cadence: wrapped indirect dispatch 821b40=%d 822570=%d 822600=%d for >60 fps safety (target %lld fps, scale %lldx)",
            g_orig_821b40 != nullptr, g_orig_822570 != nullptr, g_orig_822600 != nullptr,
            static_cast<long long>(fps), static_cast<long long>((fps + 59) / 60));
}

// Retail 3.0.1 manual-exposure ring-buffer clear fix (Issue #113):
// Cutscenes and minigames (e.g. Tiger! Tiger!, Indol cutscenes) lock manual exposure each tick via
// f_710085f420(env, val), which writes `back->ovr = 1` (+12) and `back->val = val` (+16) into the
// write slot `*(env + 1776)`. When the render env-update pass (f_71007e1160 via virtual thunk
// main+0x7b02c0) consumes `front->ovr == 1` (`*(env + 1768)`), it clears BOTH `front->ovr = 0` AND
// `back->ovr = 0` (unlike neighbouring override flags at +268/+388 which only clear `front`). When
// `front != back` in the multi-buffered env ring, clearing `back->ovr` erases the game thread's
// next-frame override for 4 consecutive frames, making exposure oscillate 4 frames locked / 4 frames
// auto-adapting (an 8-frame whole-screen brightness flicker). Preserve `back->ovr = 1` across
// main+0x7b02c0 whenever `front != back` and both were 1 before the call.
static nxrt::GuestFn g_orig_7b02c0 = nullptr;
// How many times the game has asked for manual exposure (f_710085f420, the per-tick lock that writes back->ovr = 1).
// The env-update wrapper only restores the back flag while this keeps moving: a lock that has stopped being written is a
// lock the game has released, and restoring it then pins the exposure at the minigame's value (issue #185).
static std::atomic<uint32_t> g_manual_exposure_writes{0};

static void wrap_env_update_7b02c0(::Ctx* c) {
    uint64_t saved_back[4] = {};
    if (c && c->x[0] && nxrt::mem::is_mapped(c->x[0] + 16, 8)) {
        uint64_t mgr = 0;
        std::memcpy(&mgr, reinterpret_cast<const void*>(c->x[0] + 16), 8);
        if (mgr && nxrt::mem::is_mapped(mgr + 288, 32)) {
            for (int s = 0; s < 4; ++s) {
                uint64_t env = 0;
                std::memcpy(&env, reinterpret_cast<const void*>(mgr + 288 + s * 8), 8);
                if (!env || !nxrt::mem::is_mapped(env + 1768, 16)) continue;
                uint64_t front = 0, back = 0;
                std::memcpy(&front, reinterpret_cast<const void*>(env + 1768), 8);
                std::memcpy(&back, reinterpret_cast<const void*>(env + 1776), 8);
                if (!front || !back || front == back) continue;
                if (!nxrt::mem::is_mapped(front + 12, 1) || !nxrt::mem::is_mapped(back + 12, 1)) continue;
                uint8_t f_ovr = 0, b_ovr = 0;
                std::memcpy(&f_ovr, reinterpret_cast<const void*>(front + 12), 1);
                std::memcpy(&b_ovr, reinterpret_cast<const void*>(back + 12), 1);
                if (f_ovr == 1 && b_ovr == 1) saved_back[s] = back;
            }
        }
    }
    // The trace of "the game still wants manual exposure" is a call count, not a value in the ring: the lock function
    // (main+0x85f420) is called directly from the game's own code, so only a lift-time entry hook sees it (sites-main.txt),
    // and its value (+16) stays at one number for the whole minigame. See #185.
    const uint32_t writes_before = g_manual_exposure_writes.load(std::memory_order_relaxed);
    if (g_orig_7b02c0) g_orig_7b02c0(c);
    // Restore the back flag only while the game is still writing the lock. A lock that stopped being written is one the game
    // has released; restoring it then makes the ring carry it forever and pins the exposure at the minigame's value (#185).
    static std::atomic<uint32_t> last_consume_writes{0};
    const uint32_t seen = last_consume_writes.load(std::memory_order_relaxed);
    if (writes_before == seen) return;
    last_consume_writes.store(writes_before, std::memory_order_relaxed);
    static std::atomic<bool> logged_once{false};
    for (int s = 0; s < 4; ++s) {
        if (!saved_back[s]) continue;
        uint8_t cur = 0;
        std::memcpy(&cur, reinterpret_cast<const void*>(saved_back[s] + 12), 1);
        if (cur == 0) {
            const uint8_t one = 1;
            std::memcpy(reinterpret_cast<void*>(saved_back[s] + 12), &one, 1);
            if (!logged_once.exchange(true, std::memory_order_relaxed)) {
                NXLOG_I("xc2", "manual_exposure: preserved back-buffer override flag against front-consume clear (#113)");
            }
        }
    }
}

static void arm_manual_exposure_ring_fix_301(uint64_t main_base) {
    g_orig_7b02c0 = nxrt::fn_lookup(main_base + 0x7b02c0ull);
    if (g_orig_7b02c0) {
        nxrt::fn_register(main_base + 0x7b02c0ull, wrap_env_update_7b02c0);
        NXLOG_I("xc2", "manual_exposure: wrapped retail 3.0.1 env-update thunk at main+0x7b02c0 (#113)");
    }
    // The game's per-tick manual-exposure lock (f_710085f420): counted so the wrapper can tell a lock that is still being
    // written from one it has already released (issue #185).
    const uint32_t h = nxrt::hook_add_entry(main_base + 0x85f420ull, [](Ctx*, uint64_t, void*) -> int {
        g_manual_exposure_writes.fetch_add(1, std::memory_order_relaxed);
        return 0;
    });
    NXLOG_I("xc2", "manual_exposure: counting the per-tick lock at main+0x85f420 (hook %u)", h);
}

static void arm_frame_rate(uint64_t main_base) {
    const int64_t fps = nxrt::config_get_int("xc2", "fps", 0);
    // [nvn] present_ahead (HANDOVER 61): the guest used to be kept from leading the replay because it rewrote data the GPU was
    // still reading (torn / scrambled parts of the picture). [nvn] mirror_capture gives every submission the buffer bytes of its own
    // submit call and the GPU no longer reads guest memory live, so the guest may lead by one frame: replay and game overlap, which
    // is what holds 60 fps. The capture needs whole-pool copies in video memory, so all three are "auto": the runtime turns the
    // capture on when the copies' budget can hold them (a 16 GB card, not a 12 GB one, an APU or a Steam Deck), and then leads by one
    // frame without A7's per-draw instance snapshots; otherwise all stays as it was (no lead, snapshots on). Settings the player made win.
    // A stamp the log can be checked against: with two ways to build the runtime (this exe or the package's xc2_rt.dll),
    // "which binary ran" decided several tests on 2026-11-21. XC2_BUILD_STAMP is the tag and commit the build came from
    // (see the top of this file); the media model below still needs its own bump whenever film/decode changes.
    NXLOG_I("xc2", "build stamp: %s media (end of stream is a separate output; the placeholder track ends with the picture)",
            XC2_BUILD_STAMP);
    // The NXRT_* switches this run got, one line, so a log says which launch chain produced it. 2026-11-26: a dev
    // profile that had lost NXRT_NVN_EARLYZ_FS=auto looked like a rendering regression in the code, and nothing in the
    // log said the switch was missing. Paths are left out (they are long and say nothing about behaviour).
    {
        std::string switches;
        if (LPCH block = ::GetEnvironmentStringsA()) {
            for (const char* e = block; *e; e += std::strlen(e) + 1) {
                if (std::strncmp(e, "NXRT_", 5) != 0) continue;
                const char* eq = std::strchr(e, '=');
                if (!eq) continue;
                const std::string key(e, static_cast<std::size_t>(eq - e));
                if (key == "NXRT_NVN_SHADER_CACHE" || key == "NXRT_FS_ROMFS" || key == "NXRT_FS_SAVE_DIR" ||
                    key == "NXRT_AOC_DIR" || key == "NXRT_NVN_DUMP_MISSING" || key == "NXRT_INI" ||
                    key == "NXRT_DLSS_HOT_FILE" || key == "NXRT_NVN_SKIP_FS_FILE" || key == "NXRT_NVN_HOT_STATE_FILE")
                    continue;   // paths
                if (!switches.empty()) switches += ' ';
                switches += e;
            }
            ::FreeEnvironmentStringsA(block);
        }
        NXLOG_I("xc2", "launch switches: %s", switches.empty() ? "(none)" : switches.c_str());
    }
    if (!nxrt::config_has("nvn", "mirror_capture")) nxrt::config_set("nvn", "mirror_capture", "auto");
    if (!nxrt::config_has("nvn", "snapshot_instances")) nxrt::config_set("nvn", "snapshot_instances", "auto");
    if (!nxrt::config_has("nvn", "present_ahead")) nxrt::config_set("nvn", "present_ahead", "auto");
    // The effects' particle updates (vertex shaders writing storage) stay in the capture's copy: written back, their whole ranges
    // went over the CPU's next-frame words and the waterfall mist blinked (nvn_replay.cpp, [nvn] mirror_gfx_storage_writeback).
    if (!nxrt::config_has("nvn", "mirror_gfx_storage_writeback")) nxrt::config_set("nvn", "mirror_gfx_storage_writeback", "0");
    if (!nxrt::config_has("nvn", "early_fragment_tests")) nxrt::config_set("nvn", "early_fragment_tests", "early");
    NXLOG_I("xc2", "present_ahead = %s (auto = 1 while [nvn] mirror_capture is on, else 0; [nvn] present_ahead overrides this default)",
            nxrt::config_get_str("nvn", "present_ahead", "").c_str());
    const uint64_t period_addr = main_base + 0xf65a44;      // the 1/60 the vsync-period virtual loads (0x3C888889) on 3.0.0
    float old = 0.0f;
    const bool has_300_slot = nxrt::mem::is_mapped(period_addr, 4) &&
                              (std::memcpy(&old, reinterpret_cast<const void*>(period_addr), 4), std::fabs(old - (1.0f / 60.0f)) <= 1e-4f);
    if (!has_300_slot) {
        arm_seam_grass_hook_301(main_base);
        arm_csm_shadow_hooks_301(main_base);
    }
    if (fps <= 0) return;
    if (!has_300_slot) {
        arm_manual_exposure_ring_fix_301(main_base);
    }
    if (fps <= 0) return;
    if (!has_300_slot) {
        g_fps_main_base = main_base;
        const float init_step = static_cast<float>(1.0 / static_cast<double>(fps));
        g_fps_limiter_step.store(init_step, std::memory_order_relaxed);
        g_fps_game_step.store(init_step, std::memory_order_relaxed);
        nxrt::fn_register(main_base + 0xba1320, host_vsync_period_301);
        arm_teardown_cadence_301(main_base, fps);
        const int64_t cutscene_fps = nxrt::config_get_int("xc2", "cutscene_fps", fps > 60 ? 60 : 0);
        NXLOG_I("xc2", "frame rate: hooked retail 3.0.1 vsync_period virtual at main+0xba1320 (target %lld fps, cutscene %lld fps, step %.2f ms)",
                static_cast<long long>(fps), static_cast<long long>(cutscene_fps), static_cast<double>(init_step) * 1000.0);
        nxrt::set_present_interval_hz(static_cast<double>(fps));
        nxrt::services::viapi::set_display_vsync_hz(static_cast<double>(fps));
        const bool follow = nxrt::config_get_bool("xc2", "fps_follow", true);
        if ((!follow && cutscene_fps <= 0) || !g_frame_limiter) return;
        std::thread([main_base, fps, cutscene_fps, follow] {
            constexpr uint64_t kCutsceneFlagOff = 0xedf1a0ull;
            int64_t cur_fps = fps;
            bool was_rt_cutscene = false;
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                const bool in_movie = nxrt::media::is_movie_playing();
                bool in_rt_cutscene = false;
                const uint64_t flag_addr = main_base + kCutsceneFlagOff;
                if (nxrt::mem::is_mapped(flag_addr, 1)) {
                    uint8_t flag = 0;
                    std::memcpy(&flag, reinterpret_cast<const void *>(flag_addr), 1);
                    in_rt_cutscene = (flag & 1u) != 0;
                    if (in_rt_cutscene != was_rt_cutscene) {
                        was_rt_cutscene = in_rt_cutscene;
                        NXLOG_I("xc2", "real-time cutscene %s (main+0xedf1a0=0x%02x)", in_rt_cutscene ? "starts" : "ends", static_cast<unsigned>(flag));
                    }
                }
                const bool in_cutscene = in_movie || in_rt_cutscene;
                const int64_t want_fps = (in_cutscene && cutscene_fps > 0 && cutscene_fps < fps) ? cutscene_fps : fps;
                if (want_fps != cur_fps) {
                    cur_fps = want_fps;
                    g_teardown_fps.store(cur_fps, std::memory_order_relaxed);
                    nxrt::set_present_interval_hz(static_cast<double>(cur_fps));
                    nxrt::services::viapi::set_display_vsync_hz(static_cast<double>(cur_fps));
                    g_frame_limiter->set_target_fps(static_cast<double>(cur_fps));
                    NXLOG_I("xc2", "frame rate -> %lld fps (%s)", static_cast<long long>(cur_fps),
                            in_movie ? "AV1 movie" : in_rt_cutscene ? "real-time cutscene" : "gameplay");
                }
                const double target = 1.0 / static_cast<double>(cur_fps);
                g_fps_limiter_step.store(static_cast<float>(target), std::memory_order_relaxed);
                double step = target;
                if (follow) {
                    const double recent_ms = g_frame_limiter->recent_mean_ms(5, 250.0);
                    if (recent_ms > 0.0) step = (std::max)(target, recent_ms / 1000.0);
                    step = (std::min)(step, 1.0 / 15.0);
                }
                g_fps_game_step.store(static_cast<float>(step), std::memory_order_relaxed);
            }
        }).detach();
        return;
    }
    // [xc2] fps_interval (default 2): the game's "vsyncs per frame". 2 with period 1/(2 fps) is the shipping arrangement;
    // 1 makes the period 1/fps itself, as the NS1 patch page does (frame_rate.c interval_store), which also changes what
    // the code that counts vsyncs (present requests, lip sync) sees.
    const int64_t nvsync = (std::max)(1LL, nxrt::config_get_int("xc2", "fps_interval", 2));
    const float period = static_cast<float>(1.0 / (static_cast<double>(nvsync) * static_cast<double>(fps)));
    if (!nxrt::mem::protect(period_addr, 4, nxrt::mem::Prot::RW)) {
        NXLOG_W("xc2", "frame rate: cannot make the vsync period writable: the game keeps its own 30 fps step");
        return;
    }
    std::memcpy(reinterpret_cast<void*>(period_addr), &period, 4);
    NXLOG_I("xc2", "frame rate: vsync period %.6f -> %.6f s, %lld vsync(s) a frame, step %.2f ms (target %lld fps)",
            static_cast<double>(old), static_cast<double>(period), static_cast<long long>(nvsync),
            static_cast<double>(period) * static_cast<double>(nvsync) * 1000.0, static_cast<long long>(fps));
    // The game keeps the interval in the render object: [main+0x11c5378] is a pointer, its +0 a 32-bit vsync count (the
    // limiter f_7100722a04 reads it: wait = period x interval x 0.997, interval 0 meaning 2). Written again every 4 ms
    // because the game sets it itself while it boots and when a cutscene starts.
    if (nvsync != 2) {
        const uint64_t holder = main_base + 0x11c5378;
        std::thread([holder, nvsync] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                if (!nxrt::mem::is_mapped(holder, 8)) continue;
                uint64_t obj = 0;
                std::memcpy(&obj, reinterpret_cast<const void*>(holder), 8);
                if (!obj || !nxrt::mem::is_mapped(obj, 4)) continue;
                uint32_t have = 0;
                std::memcpy(&have, reinterpret_cast<const void*>(obj), 4);
                if (have == static_cast<uint32_t>(nvsync)) continue;
                nxrt::mem::protect(obj, 4, nxrt::mem::Prot::RW);
                const uint32_t v = static_cast<uint32_t>(nvsync);
                std::memcpy(reinterpret_cast<void*>(obj), &v, 4);
            }
        }).detach();
    }
    // [xc2] fps_follow (default on): the step follows the *measured* display interval, never below the target - the game's own limiter waits
    // interval x period x 0.997, so a frame that misses the target shows up in the recent average and raises the step: the game keeps real
    // time instead of running slow (NS1's xc2_rate_store does the same with a 5-frame average, at most 1/15 s).
    // Uses lock-free frame_times_recent (last 8 frames, ignoring loading stalls > 250 ms) instead of FrameLimiter::stats() (which locked and
    // sorted an 8192-frame ring 250 times/s), and only re-applies RW protection when the loader actually restored RO on that page.
    if (!nxrt::config_get_bool("xc2", "fps_follow", true) || !g_frame_limiter) return;
    const double target = 1.0 / static_cast<double>(fps);
    std::thread([period_addr, target, nvsync] {
        float last = static_cast<float>(target / static_cast<double>(nvsync));
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            float recent[8];
            const size_t n = nxrt::frame_times_recent(recent, 8);
            if (n < 2) continue;
            double sum = 0.0;
            size_t cnt = 0;
            for (size_t i = 0; i < n; ++i) {
                if (recent[i] > 0.0f && recent[i] < 250.0f) {
                    sum += static_cast<double>(recent[i]);
                    ++cnt;
                }
            }
            if (cnt == 0) continue;
            double step = (std::max)(target, (sum / static_cast<double>(cnt)) / 1000.0);
            step = (std::min)(step, 1.0 / 15.0);
            const float p = static_cast<float>(step / static_cast<double>(nvsync));
            if (std::fabs(p - last) <= 1e-5f) continue;
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(period_addr), &mbi, sizeof mbi) != sizeof mbi || mbi.State != MEM_COMMIT) continue;
            const DWORD prot = mbi.Protect & 0xFF;
            if (prot != PAGE_READWRITE && prot != PAGE_EXECUTE_READWRITE) {
                if (!nxrt::mem::protect(period_addr, 4, nxrt::mem::Prot::RW)) continue;
            }
            std::memcpy(reinterpret_cast<void*>(period_addr), &p, 4);
            last = p;
        }
    }).detach();
}

static int32_t g_boot_win_w = 0;
static int32_t g_boot_win_h = 0;

struct Xc2RenderIntent {
    int64_t mode = 0;
    int64_t rcls = 0;
    int32_t w = 2560;
    int32_t h = 1440;
    bool ultrawide = false;
    int32_t uw_base_w = 0;
    int32_t uw_base_h = 0;
    bool from_quality = false;
    const char* quality_key = "";
};

// Resolve effective XC2 render mode & target dimensions:
// 1. Explicit [xc2] native_res > 0 takes precedence with [xc2] native_w/native_h / [xc2] res_class.
// 2. When [xc2] native_res == 0 (the default), [upscale] render_quality uses the NVN attachment scaling path in
//    nvn_gpu_texture.cpp (quality_scales) together with xc2_lock_render_size() (#47).
static Xc2RenderIntent resolve_xc2_render_intent() {
    static const Xc2RenderIntent resolved = [] {
        Xc2RenderIntent r;
        int32_t am_w = 1920, am_h = 1080;
        const bool have_am_res = [&] {
            const std::string am_res = nxrt::config_get_str("am", "resolution", "");
            const size_t xpos = am_res.find_first_of("xX");
            if (xpos == std::string::npos) return false;
            const int32_t pw = std::atoi(am_res.c_str());
            const int32_t ph = std::atoi(am_res.c_str() + xpos + 1);
            if (pw >= 1280 && ph >= 720 && pw <= 7680 && ph <= 4320) {
                am_w = pw;
                am_h = ph;
                return true;
            }
            return false;
        }();
        int64_t explicit_mode = nxrt::config_get_int("xc2", "native_res", 0);
        int64_t explicit_rcls = nxrt::config_get_int("xc2", "res_class", 0);
        const std::string uw_cfg = nxrt::config_get_str("xc2", "ultrawide", "auto");
        const bool uw_off = (uw_cfg == "off" || uw_cfg == "0" || uw_cfg == "false" || uw_cfg == "OFF" || uw_cfg == "FALSE");
        if (!uw_off && g_boot_win_w >= 1280 && g_boot_win_h >= 720) {
            const double asp = static_cast<double>(g_boot_win_w) / static_cast<double>(g_boot_win_h);
            if (asp > 1.85 || asp < 1.72) {
                double tw = static_cast<double>(g_boot_win_w);
                double th = static_cast<double>(g_boot_win_h);
                if (tw > 3840.0) { th *= 3840.0 / tw; tw = 3840.0; }
                if (th > 2160.0) { tw *= 2160.0 / th; th = 2160.0; }
                int32_t uw_w = std::clamp<int32_t>((static_cast<int32_t>(std::llround(tw)) + 8) & ~15, 640, 3840);
                int32_t uw_h = std::clamp<int32_t>((static_cast<int32_t>(std::llround(th)) + 4) & ~7, 360, 2160);
                r.ultrawide = true;
                r.uw_base_w = uw_w;
                r.uw_base_h = uw_h;
                if (explicit_mode <= 0) explicit_mode = 2;
                explicit_rcls = 4;
            }
        }
        if (explicit_mode > 0) {
            r.mode = explicit_mode;
            r.rcls = explicit_rcls;
            const int32_t def_w = r.ultrawide ? r.uw_base_w : (have_am_res ? am_w : 2560);
            const int32_t def_h = r.ultrawide ? r.uw_base_h : (have_am_res ? am_h : 1440);
            const int64_t cw = nxrt::config_get_int("xc2", "native_w", 0);
            const int64_t ch = nxrt::config_get_int("xc2", "native_h", 0);
            const std::string q_key = nxrt::config_get_str("upscale", "render_quality", "");
            const nxrt::RenderQualityMode* rq = nxrt::render_quality_mode(q_key.c_str());
            if (cw <= 0 && ch <= 0 && explicit_mode == 2 && rq && rq->share > 0.0) {
                // Honor [upscale] render_quality % when native_res=2 has no explicit native_w/native_h override (issue #94).
                // Align to 4 pixels to match XC2's f_710085f090 internal 4-pixel rounding.
                r.w = std::clamp<int32_t>(static_cast<int32_t>(std::llround(static_cast<double>(def_w) * rq->share * 0.25) * 4), 640, def_w);
                r.h = std::clamp<int32_t>(static_cast<int32_t>(std::llround(static_cast<double>(def_h) * rq->share * 0.25) * 4), 360, def_h);
                r.from_quality = true;
                r.quality_key = rq->key;
            } else {
                r.w = cw > 0 ? static_cast<int32_t>(cw) : def_w;
                r.h = ch > 0 ? static_cast<int32_t>(ch) : def_h;
            }
        } else {
            r.rcls = explicit_rcls;
            r.w = am_w;
            r.h = am_h;
        }
        return r;
    }();
    return resolved;
}

// The dynamic-resolution lock: when native_res is off, any render quality but the console's implies it; otherwise [upscale] lock_render_size decides.
static bool xc2_lock_render_size() {
    static const bool on = [] {
        if (resolve_xc2_render_intent().mode > 0) return false;
        const nxrt::RenderQualityMode* m = nxrt::render_quality_mode(nxrt::config_get_str("upscale", "render_quality", "").c_str());
        if (m && m->share > 0.0) return true;
        return nxrt::config_get_bool("upscale", "lock_render_size", false);
    }();
    return on;
}

// True when the upscaler the runtime is actually running keeps no temporal history. Only a spatial upscaler
// needs the game's Halton(2,3) sub-pixel jitter removed: with no accumulation every frame is a resample at a
// different sub-pixel offset, which is the wobbling moire in #94. TAAU / FSR / DLSS consume the jitter and must
// keep it. The answer comes from the runtime's live setting (F1 hot-switches it mid-session), not from the raw
// ini string, so the three mismatches reported in #94 - "spatial" not recognised, a case-sensitive compare, and
// a default that disagreed with the runtime's - cannot come back.
static bool upscaler_is_spatial() {
    std::string up = nxrt::nvn::dlss_live_info().upscaler;
    for (char& ch : up) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return up == "bilinear" || up == "spatial" || up == "nearest" || up == "none";
}

// Render context singleton (returned by main+0x7ccc20 / 0x7ccc30: *(uint64_t*)(main_base + 0x11c4090)).
static uint64_t xc2_render_ctx(uint64_t main_base) {
    const uint64_t slot = main_base + 0x11c4090ULL;
    if (!main_base || !nxrt::mem::is_mapped(slot, 8)) return 0;
    uint64_t ctx = 0;
    std::memcpy(&ctx, reinterpret_cast<const void*>(slot), 8);
    return ctx;
}

// Reads the active view slot index at ctx+0x1d54 (7508). Slot 0 is the main display view (0x71007cf984);
// non-zero slots are secondary offscreen 3D views (0x71007cf9d4, e.g. Poppi's Chapter 2 intro / Blade
// preview RTs whose dimensions scale relative to 1280x720).
static bool ctx_view_index(uint64_t ctx, uint32_t* out_idx) {
    if (!ctx || !nxrt::mem::is_mapped(ctx + 0x1d54ULL, 4)) return false;
    uint32_t idx = 0;
    std::memcpy(&idx, reinterpret_cast<const void*>(ctx + 0x1d54ULL), 4);
    if (out_idx) *out_idx = idx;
    return true;
}

static bool ctx_is_main_view(uint64_t ctx) {
    uint32_t idx = 0;
    if (!ctx_view_index(ctx, &idx)) return true;
    return idx == 0;
}

static bool rtmgr_is_main_view(uint64_t rtmgr) {
    if (!rtmgr || !nxrt::mem::is_mapped(rtmgr + 8, 8)) return true;
    uint64_t ctx = 0;
    std::memcpy(&ctx, reinterpret_cast<const void*>(rtmgr + 8), 8);
    return ctx_is_main_view(ctx);
}

// Checks that the active view slot is 0 and, when available, that obj matches slot 0's per-view object
// at *(ctx + 0x120) (ctx + 288, indexed by view_idx in main+0x7cfc5c / 0x7cfd60).
static bool obj_is_main_view(uint64_t main_base, uint64_t obj) {
    const uint64_t ctx = xc2_render_ctx(main_base);
    if (!ctx_is_main_view(ctx)) return false;
    if (obj && ctx && nxrt::mem::is_mapped(ctx + 0x120ULL, 8)) {
        uint64_t slot0 = 0;
        std::memcpy(&slot0, reinterpret_cast<const void*>(ctx + 0x120ULL), 8);
        if (slot0 && obj != slot0) return false;
    }
    return true;
}

// ---- native resolution & live aspect-ratio switching (3.0.1) ----------------------------------------------------------------
// [xc2] native_res = 0 (off) | 1 (native 100%, DLSS off) | 2 (DLSS/FSR at [xc2] native_w x native_h, used for ultrawide/non-16:9)
// [xc2] native_w / native_h: target 3D render size for native_res=2 (defaults to [am] resolution, fallback 2560x1440)
// [xc2] res_class  = 0 (auto) | 2 (force mode 5: 2560x1440) | 1 (force mode 1: 3840x2160)
// Supports live switching across 16:9 (Path A: NVN attachment scaling) and non-16:9 (Path B: 16:10/21:9/24:10/32:9 via
// engine docked mode 5 rodata patch + ScnObjCam aspect + 1-frame handshake with the NVN render thread to prevent double-scaling).
struct Xc2LiveResState {
    uint64_t main_base = 0;
    bool armed = false;
    bool explicit_native_res_at_boot = false;
    bool explicit_scale_at_boot = false;
    bool mode5_dim_writable = false;

    std::atomic<int64_t> nat_mode{0};
    std::atomic<int64_t> rcls{0};
    std::atomic<int64_t> effective_rcls{0};
    std::atomic<int32_t> nat_w{2560};
    std::atomic<int32_t> nat_h{1440};
    std::atomic<bool> lock_720{false};
    std::atomic<bool> uw_active{false};
    std::atomic<bool> uw_ever_active{false};
    std::atomic<float> uw_aspect{16.0f / 9.0f};
    std::atomic<uint32_t> nat_scale_gen{0};

    std::mutex cam_mu;
    float cam_known_aspects[16] = {};
    int cam_known_count = 0;

    enum class Phase { Idle, WaitNvnBypassForPathB, ApplyPathB, ApplyPathA, WaitGuestRebuildForPathA, WaitSettleForPathA };
    std::mutex req_mu;
    std::atomic<bool> has_pending{false};
    Phase phase = Phase::Idle;
    std::chrono::steady_clock::time_point patha_started{};   // when Path B -> Path A rt_rebuild was observed (settle timer)
    int patha_settle_frames = 0;
    uint64_t wait_nvn_epoch = 0;
    int32_t req_uw_w = 0, req_uw_h = 0;
    int32_t req_nat_w = 0, req_nat_h = 0;
    int req_pathA_h = 1080;
    std::string req_quality_key;
};
static Xc2LiveResState g_xc2_live_res;

static void xc2_note_cam_aspect(float asp) {
    std::lock_guard<std::mutex> lk(g_xc2_live_res.cam_mu);
    for (int i = 0; i < g_xc2_live_res.cam_known_count; ++i) {
        if (std::fabs(g_xc2_live_res.cam_known_aspects[i] - asp) < 0.01f) return;
    }
    if (g_xc2_live_res.cam_known_count < 16) {
        g_xc2_live_res.cam_known_aspects[g_xc2_live_res.cam_known_count++] = asp;
    }
}

static bool xc2_is_known_cam_aspect(float asp) {
    if (asp >= 1.70f && asp <= 1.85f) return true;
    std::lock_guard<std::mutex> lk(g_xc2_live_res.cam_mu);
    for (int i = 0; i < g_xc2_live_res.cam_known_count; ++i) {
        if (std::fabs(g_xc2_live_res.cam_known_aspects[i] - asp) < 0.02f) return true;
    }
    return false;
}

static void xc2_compute_uw_base(int out_w, int out_h, int32_t* uw_w, int32_t* uw_h) {
    double tw = static_cast<double>(out_w);
    double th = static_cast<double>(out_h);
    if (tw > 3840.0) { th *= 3840.0 / tw; tw = 3840.0; }
    if (th > 2160.0) { tw *= 2160.0 / th; th = 2160.0; }
    *uw_w = std::clamp<int32_t>((static_cast<int32_t>(std::llround(tw)) + 8) & ~15, 640, 3840);
    *uw_h = std::clamp<int32_t>((static_cast<int32_t>(std::llround(th)) + 4) & ~7, 360, 2160);
}

static bool xc2_live_res_query(int out_w, int out_h, const char* quality_key, bool /*ultrawide_auto*/) {
    if (!g_xc2_live_res.armed || g_xc2_live_res.explicit_native_res_at_boot || g_xc2_live_res.explicit_scale_at_boot ||
        !g_xc2_live_res.mode5_dim_writable)
        return false;
    if (!nxrt::nvn::render_quality_live_supported()) return false;
    const nxrt::RenderQualityMode* rq = nxrt::render_quality_mode(quality_key);
    if (!rq || rq->share <= 0.0) return false;
    if (out_w < 1280 || out_h < 720 || out_w > 7680 || out_h > 4320) return false;
    return true;
}

static bool xc2_live_res_apply(int out_w, int out_h, const char* quality_key, bool ultrawide_auto) {
    if (!xc2_live_res_query(out_w, out_h, quality_key, ultrawide_auto)) return false;
    const nxrt::RenderQualityMode* rq = nxrt::render_quality_mode(quality_key);
    const double asp = static_cast<double>(out_w) / static_cast<double>(out_h);
    const bool want_uw = ultrawide_auto && (asp > 1.85 || asp < 1.72);
    if (want_uw) {
        int32_t uw_w = 0, uw_h = 0;
        xc2_compute_uw_base(out_w, out_h, &uw_w, &uw_h);
        // Align to 4 pixels to match XC2's f_710085f090 internal 4-pixel rounding.
        const int32_t tw = std::clamp<int32_t>(static_cast<int32_t>(std::llround(static_cast<double>(uw_w) * rq->share * 0.25) * 4), 640, uw_w);
        const int32_t th = std::clamp<int32_t>(static_cast<int32_t>(std::llround(static_cast<double>(uw_h) * rq->share * 0.25) * 4), 360, uw_h);
        std::lock_guard<std::mutex> lk(g_xc2_live_res.req_mu);
        g_xc2_live_res.req_uw_w = uw_w;
        g_xc2_live_res.req_uw_h = uw_h;
        g_xc2_live_res.req_nat_w = tw;
        g_xc2_live_res.req_nat_h = th;
        g_xc2_live_res.req_quality_key = rq->key;
        const bool currently_path_b = (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) == 2 &&
                                       g_xc2_live_res.phase != Xc2LiveResState::Phase::ApplyPathA &&
                                       g_xc2_live_res.phase != Xc2LiveResState::Phase::WaitGuestRebuildForPathA &&
                                       g_xc2_live_res.phase != Xc2LiveResState::Phase::WaitSettleForPathA);
        if (currently_path_b) {
            g_xc2_live_res.phase = Xc2LiveResState::Phase::ApplyPathB;
        } else {
            g_xc2_live_res.wait_nvn_epoch = nxrt::nvn::render_quality_applied_epoch() + 1;
            if (!nxrt::nvn::set_render_quality_bypass_live()) return false;
            g_xc2_live_res.phase = Xc2LiveResState::Phase::WaitNvnBypassForPathB;
        }
        g_xc2_live_res.has_pending.store(true, std::memory_order_release);
        return true;
    }

    // 16:9 Path A (NVN attachment scaling): when ultrawide is turned off on a taller display (e.g. 2560x1600),
    // fit 16:9 height to width (2560 -> 1440p, 1920 -> 1080p); on wider displays (e.g. 3440x1440), keep height.
    int target_h = out_h;
    if (asp < 1.72) target_h = static_cast<int>(std::llround(static_cast<double>(out_w) * 9.0 / 16.0));
    target_h = std::clamp(target_h, 720, 2160);
    std::lock_guard<std::mutex> lk(g_xc2_live_res.req_mu);
    const bool waiting_path_a = (g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitGuestRebuildForPathA ||
                                 g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitSettleForPathA);
    const bool guest_on_path_a = (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) == 0);
    if (guest_on_path_a && !waiting_path_a) {
        g_xc2_live_res.phase = Xc2LiveResState::Phase::Idle;
        g_xc2_live_res.has_pending.store(false, std::memory_order_release);
        g_xc2_live_res.lock_720.store(true, std::memory_order_release);
        return nxrt::nvn::set_render_quality_live(target_h, rq->key);
    }
    g_xc2_live_res.req_pathA_h = target_h;
    g_xc2_live_res.req_quality_key = rq->key;
    if (!waiting_path_a) {
        g_xc2_live_res.phase = Xc2LiveResState::Phase::ApplyPathA;
    }
    g_xc2_live_res.has_pending.store(true, std::memory_order_release);
    return true;
}

static void xc2_tick_live_res_on_guest() {
    if (!g_xc2_live_res.has_pending.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_xc2_live_res.req_mu);
    if (g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitNvnBypassForPathB) {
        if (nxrt::nvn::render_quality_applied_epoch() < g_xc2_live_res.wait_nvn_epoch) return;
        g_xc2_live_res.phase = Xc2LiveResState::Phase::ApplyPathB;
    }
    if (g_xc2_live_res.phase == Xc2LiveResState::Phase::ApplyPathB) {
        const uint64_t dim_addr = g_xc2_live_res.main_base + 0xc346ccULL;
        bool wrote_dims = false;
        if (nxrt::mem::is_mapped(dim_addr, 8)) {
            MEMORY_BASIC_INFORMATION mbi{};
            bool writable = false;
            if (VirtualQuery(reinterpret_cast<const void*>(dim_addr), &mbi, sizeof mbi) == sizeof mbi &&
                mbi.State == MEM_COMMIT) {
                const DWORD prot = mbi.Protect & 0xFF;
                writable = (prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE) ||
                           nxrt::mem::protect(dim_addr, 8, nxrt::mem::Prot::RW);
            }
            if (writable) {
                const uint32_t target_dims[2] = {
                    static_cast<uint32_t>(g_xc2_live_res.req_uw_w),
                    static_cast<uint32_t>(g_xc2_live_res.req_uw_h),
                };
                std::memcpy(reinterpret_cast<void*>(dim_addr), target_dims, 8);
                wrote_dims = true;
            }
        }
        if (!wrote_dims) {
            NXLOG_W("xc2", "live_res: cannot make docked mode 5 rodata writable at 0x%llx; aborting Path B switch",
                    static_cast<unsigned long long>(dim_addr));
            g_xc2_live_res.phase = Xc2LiveResState::Phase::Idle;
            g_xc2_live_res.has_pending.store(false, std::memory_order_release);
            return;
        }
        const float new_asp = static_cast<float>(g_xc2_live_res.req_uw_w) / static_cast<float>(g_xc2_live_res.req_uw_h);
        xc2_note_cam_aspect(new_asp);
        g_xc2_live_res.uw_aspect.store(new_asp, std::memory_order_relaxed);
        g_xc2_live_res.uw_active.store(true, std::memory_order_relaxed);
        g_xc2_live_res.uw_ever_active.store(true, std::memory_order_relaxed);
        g_xc2_live_res.nat_w.store(g_xc2_live_res.req_nat_w, std::memory_order_relaxed);
        g_xc2_live_res.nat_h.store(g_xc2_live_res.req_nat_h, std::memory_order_relaxed);
        g_xc2_live_res.rcls.store(4, std::memory_order_relaxed);
        g_xc2_live_res.effective_rcls.store(2, std::memory_order_relaxed);
        g_xc2_live_res.nat_mode.store(2, std::memory_order_release);
        g_xc2_live_res.nat_scale_gen.fetch_add(1, std::memory_order_release);
        g_xc2_live_res.phase = Xc2LiveResState::Phase::Idle;
        g_xc2_live_res.has_pending.store(false, std::memory_order_release);
        NXLOG_I("xc2", "live_res: switched to engine non-16:9 %dx%d (render %dx%d, aspect %.4f, quality=%s)",
                g_xc2_live_res.req_uw_w, g_xc2_live_res.req_uw_h,
                g_xc2_live_res.req_nat_w, g_xc2_live_res.req_nat_h,
                static_cast<double>(new_asp), g_xc2_live_res.req_quality_key.c_str());
    } else if (g_xc2_live_res.phase == Xc2LiveResState::Phase::ApplyPathA) {
        g_xc2_live_res.uw_aspect.store(16.0f / 9.0f, std::memory_order_relaxed);
        g_xc2_live_res.uw_active.store(false, std::memory_order_relaxed);
        g_xc2_live_res.lock_720.store(true, std::memory_order_relaxed);
        // Explicitly force docked mode 1 (3840x2160 base, 1920x1080 DLSS output, 1280x720 render) via
        // rcls = 1 / effective_rcls = 0 so returning to 16:9 works even when the game booted at 1440p/ultrawide.
        g_xc2_live_res.rcls.store(1, std::memory_order_relaxed);
        g_xc2_live_res.effective_rcls.store(0, std::memory_order_relaxed);
        g_xc2_live_res.nat_mode.store(0, std::memory_order_release);
        g_xc2_live_res.patha_started = std::chrono::steady_clock::now();
        g_xc2_live_res.patha_settle_frames = 0;
        g_xc2_live_res.phase = Xc2LiveResState::Phase::WaitGuestRebuildForPathA;
        NXLOG_I("xc2", "live_res: returning to 16:9 Path A (%dp, quality=%s), waiting for guest rt_rebuild",
                g_xc2_live_res.req_pathA_h, g_xc2_live_res.req_quality_key.c_str());
    } else if (g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitSettleForPathA) {
        // Wait at least 3 ticks and 60 ms after rt_rebuild was entered so f_7100844120 and the dlss_rt
        // mode-1 reconfiguration finish and any in-flight Path B frames drain on nvn-render before arming
        // NVN live scaling. Ticking here (in 0x8d9ce0, called every frame) guarantees completion even though
        // XC2 only invokes rt_rebuild once per resolution change.
        ++g_xc2_live_res.patha_settle_frames;
        const auto settle = std::chrono::steady_clock::now() - g_xc2_live_res.patha_started;
        if (g_xc2_live_res.patha_settle_frames >= 3 && settle >= std::chrono::milliseconds(60)) {
            nxrt::nvn::set_render_quality_live(g_xc2_live_res.req_pathA_h, g_xc2_live_res.req_quality_key.c_str());
            g_xc2_live_res.phase = Xc2LiveResState::Phase::Idle;
            g_xc2_live_res.has_pending.store(false, std::memory_order_release);
            NXLOG_I("xc2", "live_res: guest 16:9 rt_rebuild settled (%d ticks, %lld ms), armed NVN %dp (%s)",
                    g_xc2_live_res.patha_settle_frames,
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(settle).count()),
                    g_xc2_live_res.req_pathA_h, g_xc2_live_res.req_quality_key.c_str());
        }
    }
}

static void arm_native_res(uint64_t main_base) {
    const Xc2RenderIntent ri = resolve_xc2_render_intent();
    g_xc2_live_res.main_base = main_base;
    g_xc2_live_res.armed = true;
    g_xc2_live_res.explicit_native_res_at_boot = (nxrt::config_get_int("xc2", "native_res", 0) > 0);
    g_xc2_live_res.explicit_scale_at_boot = !nxrt::config_get_str("gfx", "render_scale", "").empty() ||
                                            !nxrt::config_get_str("gfx", "output_scale", "").empty();
    g_xc2_live_res.nat_mode.store(ri.mode, std::memory_order_relaxed);
    g_xc2_live_res.rcls.store(ri.rcls, std::memory_order_relaxed);
    g_xc2_live_res.nat_w.store(ri.w, std::memory_order_relaxed);
    g_xc2_live_res.nat_h.store(ri.h, std::memory_order_relaxed);
    g_xc2_live_res.lock_720.store(xc2_lock_render_size(), std::memory_order_relaxed);
    if (ri.ultrawide) {
        const float init_asp = static_cast<float>(ri.uw_base_w) / static_cast<float>(ri.uw_base_h);
        xc2_note_cam_aspect(init_asp);
        g_xc2_live_res.uw_aspect.store(init_asp, std::memory_order_relaxed);
        g_xc2_live_res.uw_active.store(true, std::memory_order_relaxed);
        g_xc2_live_res.uw_ever_active.store(true, std::memory_order_relaxed);
    }

    // Unlock docked mode 5 rodata dimension pair at main+0xc346cc (default 2560x1440) so both start-up and live
    // non-16:9 transitions can update it cleanly.
    const uint64_t dim_addr = main_base + 0xc346ccULL;
    if (nxrt::mem::is_mapped(dim_addr, 8)) {
        uint32_t cur[2] = {};
        std::memcpy(cur, reinterpret_cast<const void*>(dim_addr), 8);
        if (cur[0] == 2560 && cur[1] == 1440) {
            nxrt::mem::protect(dim_addr, 8, nxrt::mem::Prot::RW);
            g_xc2_live_res.mode5_dim_writable = true;
        }
    }
    int64_t effective_rcls = ri.rcls;
    if (ri.rcls == 1) {
        effective_rcls = 0;
    } else if (ri.rcls == 3 || ri.rcls == 4) {
        effective_rcls = 2;
        if (g_xc2_live_res.mode5_dim_writable) {
            const uint32_t target_w = (ri.rcls == 4) ? static_cast<uint32_t>(ri.uw_base_w) : 1920u;
            const uint32_t target_h = (ri.rcls == 4) ? static_cast<uint32_t>(ri.uw_base_h) : 1080u;
            const uint32_t target_dims[2] = {target_w, target_h};
            std::memcpy(reinterpret_cast<void*>(dim_addr), target_dims, 8);
            NXLOG_I("xc2", "native_res: %spatched docked mode 5 base dimensions 2560x1440 -> %ux%u",
                    (ri.rcls == 4) ? "ultrawide " : "", target_w, target_h);
        }
    }
    g_xc2_live_res.effective_rcls.store(effective_rcls, std::memory_order_relaxed);

    // Always attach lightweight RT rebuild logger (logs first 8 calls or size changes) so logs confirm actual 3D resolution.
    nxrt::hook_add_entry(main_base + 0x844120, [](::Ctx* c, uint64_t, void*) -> int {
        static int last_rw = -1, last_rh = -1, last_bw = -1, last_bh = -1, count = 0;
        const int64_t cur_mode = g_xc2_live_res.nat_mode.load(std::memory_order_acquire);
        const int64_t cur_rcls = g_xc2_live_res.rcls.load(std::memory_order_relaxed);
        const int32_t cur_nat_w = g_xc2_live_res.nat_w.load(std::memory_order_relaxed);
        const uint64_t rtmgr = c->x[0];
        int32_t d[4] = {};
        bool have_dims = false;
        bool main_view = true;
        uint32_t view_idx = 0;
        bool main_rt = false;
        if (rtmgr && nxrt::mem::is_mapped(rtmgr + 8, 8)) {
            uint64_t ctx = 0;
            std::memcpy(&ctx, reinterpret_cast<const void*>(rtmgr + 8), 8);
            const bool have_view_idx = ctx_view_index(ctx, &view_idx);
            main_view = !have_view_idx || view_idx == 0;
            if (ctx && nxrt::mem::is_mapped(ctx + 0x5e0, 8)) {
                uint64_t view = 0;
                std::memcpy(&view, reinterpret_cast<const void*>(ctx + 0x5e0), 8);
                if (view && nxrt::mem::is_mapped(view + 0x18, 16)) {
                    std::memcpy(d, reinterpret_cast<const void*>(view + 0x18), 16);
                    have_dims = (d[2] > 0 && d[3] > 0);
                    main_rt = have_dims && main_view;
                    // Clamp dynamic-resolution drops BEFORE updating viewport info or logging rt_rebuild (#55),
                    // so locked 1280x720 runs never report or publish transient 1216x684 / 960x540 rungs.
                    static uint32_t g_env_pin_w = 0, g_env_pin_h = 0;
                    static bool g_env_pin_init = false;
                    if (!g_env_pin_init) {
                        g_env_pin_init = true;
                        if (const char* s = std::getenv("XC2_RENDER_SIZE_PIN")) {
                            unsigned a = 0, b = 0;
                            if (std::sscanf(s, "%ux%u", &a, &b) == 2 && a && b) { g_env_pin_w = a; g_env_pin_h = b; }
                        }
                    }
                    const uint32_t pin_w = g_env_pin_w ? g_env_pin_w : (g_xc2_live_res.lock_720.load(std::memory_order_relaxed) ? 1280u : 0u);
                    const uint32_t pin_h = g_env_pin_h ? g_env_pin_h : (g_xc2_live_res.lock_720.load(std::memory_order_relaxed) ? 720u : 0u);
                    if (main_rt && cur_mode == 0 && pin_w && d[0] > 0 && d[1] > 0 && d[0] <= 1920 && d[1] <= 1080 &&
                        (d[0] < static_cast<int32_t>(pin_w) || d[1] < static_cast<int32_t>(pin_h))) {
                        const uint32_t pinned[2] = {pin_w, pin_h};
                        std::memcpy(reinterpret_cast<void*>(view + 0x18), pinned, 8);
                        d[0] = static_cast<int32_t>(pin_w);
                        d[1] = static_cast<int32_t>(pin_h);
                    }
                    if (main_rt && d[0] > 0 && d[1] > 0) {
                        nxrt::nvn::set_game_viewport_info(static_cast<uint32_t>(d[0]), static_cast<uint32_t>(d[1]),
                                                          static_cast<uint32_t>(d[2]), static_cast<uint32_t>(d[3]),
                                                          cur_rcls >= 2, cur_mode == 1);
                    }
                    // Advance Path B -> Path A handshake to WaitSettleForPathA once rt_rebuild is entered with
                    // 1280x720 render / 3840x2160 base. Before f_7100844120 -> f_710083f280 runs, ensure Path A
                    // uses docked preset 7 (1920x1080 DLSS output) and cannot early-return leaving a stale 2560x1440
                    // (or 8x8) dlss_rt+40 target: when rtmgr+2320 is 7, f_710083f7d0 requires dlss_rt+40 to be exact
                    // base/2 (1920x1080) or it skips copying the 3D scene to the swapchain (black 3D, HUD intact).
                    if (main_rt && cur_mode == 0 && d[2] == 3840 && d[3] == 2160) {
                        bool entering_path_a = false;
                        if (d[0] <= 1288 && d[1] <= 728 &&
                            g_xc2_live_res.has_pending.load(std::memory_order_acquire)) {
                            std::lock_guard<std::mutex> lk(g_xc2_live_res.req_mu);
                            if (g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitGuestRebuildForPathA) {
                                g_xc2_live_res.patha_started = std::chrono::steady_clock::now();
                                g_xc2_live_res.patha_settle_frames = 0;
                                g_xc2_live_res.phase = Xc2LiveResState::Phase::WaitSettleForPathA;
                                entering_path_a = true;
                            }
                        }
                        uint64_t dynres = 0;
                        if (nxrt::mem::is_mapped(ctx + 1520, 8)) {
                            std::memcpy(&dynres, reinterpret_cast<const void*>(ctx + 1520), 8);
                        }
                        if (entering_path_a && dynres && nxrt::mem::is_mapped(dynres + 0x40, 4)) {
                            const uint32_t preset7 = 7;
                            std::memcpy(reinterpret_cast<void*>(dynres + 0x40), &preset7, 4);
                        }
                        uint32_t cur_preset = 0;
                        if (dynres && nxrt::mem::is_mapped(dynres + 0x40, 4)) {
                            std::memcpy(&cur_preset, reinterpret_cast<const void*>(dynres + 0x40), 4);
                        }
                        if (nxrt::mem::is_mapped(rtmgr + 2316, 28)) {
                            uint64_t dlss_rt = 0;
                            std::memcpy(&dlss_rt, reinterpret_cast<const void*>(rtmgr + 2336), 8);
                            if (dlss_rt && nxrt::mem::is_mapped(dlss_rt, 88)) {
                                uint32_t cur_dm = 0, cur_tw = 0, cur_th = 0;
                                std::memcpy(&cur_dm, reinterpret_cast<const void*>(dlss_rt + 28), 4);
                                std::memcpy(&cur_tw, reinterpret_cast<const void*>(dlss_rt + 56), 4);
                                std::memcpy(&cur_th, reinterpret_cast<const void*>(dlss_rt + 60), 4);
                                const bool mismatch_1080 = (cur_preset == 7 && cur_dm == 1 && (cur_tw != 1920u || cur_th != 1080u));
                                if (entering_path_a || mismatch_1080) {
                                    const uint32_t one32 = 1;
                                    const uint32_t zero32 = 0;
                                    const uint8_t one8 = 1;
                                    if (entering_path_a) {
                                        std::memcpy(reinterpret_cast<void*>(rtmgr + 2316), &one32, 4);
                                        std::memcpy(reinterpret_cast<void*>(dlss_rt + 28), &one32, 4);
                                    }
                                    std::memcpy(reinterpret_cast<void*>(dlss_rt + 48), &zero32, 4);
                                    std::memcpy(reinterpret_cast<void*>(dlss_rt + 52), &zero32, 4);
                                    std::memcpy(reinterpret_cast<void*>(dlss_rt + 64), &one8, 1);
                                }
                            }
                        }
                    }
                    if (d[0] != last_rw || d[1] != last_rh || d[2] != last_bw || d[3] != last_bh || count < 3) {
                        last_rw = d[0]; last_rh = d[1]; last_bw = d[2]; last_bh = d[3];
                        ++count;
                        char note[40] = {};
                        if (!main_view) std::snprintf(note, sizeof(note), " (secondary view=%u, ignored)", view_idx);
                        NXLOG_I("xc2", "native_res: rt_rebuild #%d render=%dx%d base=%dx%d w1=%llu%s", count, d[0], d[1], d[2], d[3],
                                static_cast<unsigned long long>(c->x[1]), note);
                    }
                }
            }
        }
        if (main_rt && cur_mode == 2 && rtmgr && nxrt::mem::is_mapped(rtmgr + 0x928, 4)) {
            const float denom = (have_dims && d[2] > 0) ? static_cast<float>(d[2]) : 3840.0f;
            const float s = (std::min)(1.0f, static_cast<float>(cur_nat_w) / denom);
            std::memcpy(reinterpret_cast<void*>(rtmgr + 0x928), &s, 4);
            // Switch dlss_rt+28 to XC2's direct-to-swapchain DLSS/FSR mode (0) with output = base (d[2] x d[3]),
            // so both 1:1 true native (4K/1440p/1080p) AND locked temporal upscaling (e.g. 1440p -> 4K) feed
            // FSR/TAAU cleanly into the full output swapchain without the spatial-blit black-screen bug.
            if (have_dims && d[2] > 0 && d[3] > 0 && nxrt::mem::is_mapped(rtmgr + 2316, 28)) {
                const uint32_t zero32 = 0;
                std::memcpy(reinterpret_cast<void*>(rtmgr + 2316), &zero32, 4);
                uint64_t dlss_rt = 0;
                std::memcpy(&dlss_rt, reinterpret_cast<const void*>(rtmgr + 2336), 8);
                if (dlss_rt && nxrt::mem::is_mapped(dlss_rt, 88)) {
                    uint32_t cur_dm = 0, cur_ow = 0, cur_oh = 0;
                    std::memcpy(&cur_dm, reinterpret_cast<const void*>(dlss_rt + 28), 4);
                    std::memcpy(&cur_ow, reinterpret_cast<const void*>(dlss_rt + 48), 4);
                    std::memcpy(&cur_oh, reinterpret_cast<const void*>(dlss_rt + 52), 4);
                    const uint32_t bw = static_cast<uint32_t>(d[2]);
                    const uint32_t bh = static_cast<uint32_t>(d[3]);
                    if (cur_dm != 0 || cur_ow != bw || cur_oh != bh) {
                        const uint8_t one8 = 1;
                        std::memcpy(reinterpret_cast<void*>(dlss_rt + 28), &zero32, 4);
                        std::memcpy(reinterpret_cast<void*>(dlss_rt + 48), &bw, 4);
                        std::memcpy(reinterpret_cast<void*>(dlss_rt + 52), &bh, 4);
                        std::memcpy(reinterpret_cast<void*>(dlss_rt + 64), &one8, 1);
                    }
                }
            }
        }
        return 0;
    });

    // Always hook display resolution class (0x8d9ce0) so live 16:9 <-> non-16:9 switches tick cleanly once per frame.
    // XC2 3.0.1 docked mode table (c_00a6.cpp:5208-5223): returning 0 selects mode 1 (3840x2160),
    // returning 1 selects mode 4 (3072x1728), returning 2 selects mode 5 (rodata at main+0xc346cc).
    nxrt::hook_add_entry(main_base + 0x8d9ce0, [](::Ctx* c, uint64_t, void*) -> int {
        xc2_tick_live_res_on_guest();
        if (g_xc2_live_res.rcls.load(std::memory_order_acquire) <= 0) return 0;
        c->x[0] = static_cast<uint64_t>(g_xc2_live_res.effective_rcls.load(std::memory_order_relaxed));
        return 1;
    });
    if (ri.rcls > 0) {
        NXLOG_I("xc2", "native_res: display res_class forced to %lld (effective %lld)",
                static_cast<long long>(ri.rcls), static_cast<long long>(effective_rcls));
    }

    // Per-frame hook on getHaltonJitter (0x83f660, x0 = dlss_rt). Installed for every native_res mode:
    // 1) mode 2 only: keep dlss_rt+28 = 0 (direct-to-swapchain output = base) even if f_710084d250 re-sets mode 1/3
    //    on a scene or display transition.
    // 2) always: zero Halton(2,3) sub-pixel projection jitter for spatial upscalers.
    nxrt::hook_add_entry(main_base + 0x83f660, [](::Ctx* c, uint64_t, void*) -> int {
        if (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) == 2) {
            const uint64_t dlss_rt = c->x[0];
            if (dlss_rt && nxrt::mem::is_mapped(dlss_rt, 88)) {
                uint64_t ctx = 0;
                std::memcpy(&ctx, reinterpret_cast<const void*>(dlss_rt), 8);
                if (ctx_is_main_view(ctx) && ctx && nxrt::mem::is_mapped(ctx + 0x5e0, 8)) {
                    uint64_t view = 0;
                    std::memcpy(&view, reinterpret_cast<const void*>(ctx + 0x5e0), 8);
                    if (view && nxrt::mem::is_mapped(view + 40, 8)) {
                        int32_t bw = 0, bh = 0;
                        std::memcpy(&bw, reinterpret_cast<const void*>(view + 40), 4);
                        std::memcpy(&bh, reinterpret_cast<const void*>(view + 44), 4);
                        if (bw > 0 && bh > 0) {
                            uint32_t cur_mode = 0, cur_ow = 0, cur_oh = 0;
                            std::memcpy(&cur_mode, reinterpret_cast<const void*>(dlss_rt + 28), 4);
                            std::memcpy(&cur_ow, reinterpret_cast<const void*>(dlss_rt + 48), 4);
                            std::memcpy(&cur_oh, reinterpret_cast<const void*>(dlss_rt + 52), 4);
                            const uint32_t ubw = static_cast<uint32_t>(bw);
                            const uint32_t ubh = static_cast<uint32_t>(bh);
                            if (cur_mode != 0 || cur_ow != ubw || cur_oh != ubh) {
                                const uint32_t zero32 = 0;
                                const uint8_t one8 = 1;
                                std::memcpy(reinterpret_cast<void*>(dlss_rt + 28), &zero32, 4);
                                std::memcpy(reinterpret_cast<void*>(dlss_rt + 48), &ubw, 4);
                                std::memcpy(reinterpret_cast<void*>(dlss_rt + 52), &ubh, 4);
                                std::memcpy(reinterpret_cast<void*>(dlss_rt + 64), &one8, 1);
                                uint64_t rtmgr = 0;
                                std::memcpy(&rtmgr, reinterpret_cast<const void*>(dlss_rt + 8), 8);
                                if (rtmgr && nxrt::mem::is_mapped(rtmgr + 2316, 4)) {
                                    std::memcpy(reinterpret_cast<void*>(rtmgr + 2316), &zero32, 4);
                                }
                            }
                        }
                    }
                }
            }
        }
        if (upscaler_is_spatial()) {
            const uint64_t out = c->x[8];
            if (out && nxrt::mem::is_mapped(out, 8)) {
                const uint64_t zero = 0;
                std::memcpy(reinterpret_cast<void*>(out), &zero, 8);
            }
            return 1;
        }
        return 0;
    });

    // Mode 1 / Mode 2 hooks are always registered and gate cheaply on g_xc2_live_res.nat_mode so Path A <-> Path B
    // live transitions work without restarting.
    nxrt::hook_add_entry(main_base + 0x84d230, [](::Ctx* c, uint64_t, void*) -> int {
        const int64_t m = g_xc2_live_res.nat_mode.load(std::memory_order_acquire);
        if (m <= 0 || !rtmgr_is_main_view(c->x[0])) return 0;
        c->x[0] = (m == 1) ? 0ULL : 1ULL;
        return 1;
    });
    nxrt::hook_add_entry(main_base + 0x85f090, [](::Ctx* c, uint64_t, void*) -> int {
        const int64_t m = g_xc2_live_res.nat_mode.load(std::memory_order_acquire);
        const uint64_t obj = c->x[0];
        if (m <= 0) {
            // Returning from Path B -> Path A: clear the 2-frame debounce and restore 1280/3840 (0.333334f)
            // scale immediately so Frame N rebuilds straight to 1280x720 / 3840x2160 with zero glitch frames.
            if (g_xc2_live_res.has_pending.load(std::memory_order_acquire) && obj &&
                obj_is_main_view(g_xc2_live_res.main_base, obj)) {
                bool waiting_path_a = false;
                {
                    std::lock_guard<std::mutex> lk(g_xc2_live_res.req_mu);
                    waiting_path_a = (g_xc2_live_res.phase == Xc2LiveResState::Phase::WaitGuestRebuildForPathA);
                }
                if (waiting_path_a) {
                    if (nxrt::mem::is_mapped(obj + 1460, 2)) {
                        const uint16_t zero16 = 0;
                        std::memcpy(reinterpret_cast<void*>(obj + 1460), &zero16, 2);
                    }
                    const float third = 1280.0f / 3840.0f;
                    if (nxrt::mem::is_mapped(obj + 0x584, 8)) {
                        std::memcpy(reinterpret_cast<void*>(obj + 0x584), &third, 4);
                        std::memcpy(reinterpret_cast<void*>(obj + 0x588), &third, 4);
                    }
                    const uint64_t dynres = c->x[1];
                    if (dynres && nxrt::mem::is_mapped(dynres, 0x44)) {
                        const uint32_t zero_w = 0;
                        const uint32_t preset7 = 7;
                        std::memcpy(reinterpret_cast<void*>(dynres + 0x24), &third, 4);
                        std::memcpy(reinterpret_cast<void*>(dynres + 0x28), &third, 4);
                        std::memcpy(reinterpret_cast<void*>(dynres + 0x38), &zero_w, 4);
                        std::memcpy(reinterpret_cast<void*>(dynres + 0x3c), &zero_w, 4);
                        std::memcpy(reinterpret_cast<void*>(dynres + 0x40), &preset7, 4);
                    }
                }
            }
            return 0;
        }
        if (!obj_is_main_view(g_xc2_live_res.main_base, obj)) return 0;
        if (m == 1) {
            c->x[2] = 0;
            return 0;
        }
        const uint64_t dynres = c->x[1];
        const int32_t bw = static_cast<int32_t>(c->x[3]);
        const int32_t bh = static_cast<int32_t>(c->x[4]);
        if (!obj || bw <= 0 || bh <= 0 || !nxrt::mem::is_mapped(obj + 0x57c, 0x40)) return 0;
        // Clear the 2-frame debounce counter [obj+1460] whenever live Path B target size changed so rt_rebuild runs immediately.
        static uint32_t s_last_gen = 0;
        const uint32_t cur_gen = g_xc2_live_res.nat_scale_gen.load(std::memory_order_acquire);
        if (cur_gen != s_last_gen) {
            s_last_gen = cur_gen;
            if (nxrt::mem::is_mapped(obj + 1460, 2)) {
                const uint16_t zero16 = 0;
                std::memcpy(reinterpret_cast<void*>(obj + 1460), &zero16, 2);
            }
        }
        const int32_t tw = (std::min)(bw, g_xc2_live_res.nat_w.load(std::memory_order_relaxed)) & ~1;
        const int32_t th = (std::min)(bh, g_xc2_live_res.nat_h.load(std::memory_order_relaxed)) & ~1;
        const float sx = static_cast<float>(tw) / static_cast<float>(bw);
        const float sy = static_cast<float>(th) / static_cast<float>(bh);
        const uint8_t one_b = 1;
        const float one_f = 1.0f;
        std::memcpy(reinterpret_cast<void*>(obj + 0x57e), &one_b, 1);
        std::memcpy(reinterpret_cast<void*>(obj + 0x584), &sx, 4);
        std::memcpy(reinterpret_cast<void*>(obj + 0x588), &sy, 4);
        std::memcpy(reinterpret_cast<void*>(obj + 0x598), &one_f, 4);
        std::memcpy(reinterpret_cast<void*>(obj + 0x59c), &one_f, 4);
        c->x[2] = 1;
        if (dynres && nxrt::mem::is_mapped(dynres, 0x44)) {
            const uint32_t zero_w = 0;
            const uint32_t preset3 = 3;
            std::memcpy(reinterpret_cast<void*>(dynres + 0x00), &one_b, 1);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x24), &sx, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x28), &sy, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x38), &zero_w, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x3c), &zero_w, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x40), &preset3, 4);
        }
        return 0;
    });
    // Lock dynres::update (0x7b8b30) in mode 2 so heavy scenes never step [dynres+0x38] (0..4).
    nxrt::hook_add_entry(main_base + 0x7b8b30, [](::Ctx* c, uint64_t, void*) -> int {
        if (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) != 2) return 0;
        const uint64_t dynres = c->x[0];
        if (dynres && nxrt::mem::is_mapped(dynres, 0x44)) {
            const uint8_t one_b = 1;
            const uint32_t zero_w = 0;
            const uint32_t preset3 = 3;
            std::memcpy(reinterpret_cast<void*>(dynres + 0x00), &one_b, 1);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x38), &zero_w, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x3c), &zero_w, 4);
            std::memcpy(reinterpret_cast<void*>(dynres + 0x40), &preset3, 4);
        }
        return 1;
    });
    // Ensure nvn_dlss::getPresetInputSize (0x8eab90) returns native_w x native_h in mode 2.
    nxrt::hook_add_entry(main_base + 0x8eab90, [](::Ctx* c, uint64_t, void*) -> int {
        if (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) != 2) return 0;
        const uint64_t out = c->x[1];
        const int32_t bw = static_cast<int32_t>(c->x[3]);
        const int32_t bh = static_cast<int32_t>(c->x[4]);
        if (out && bw > 0 && bh > 0 && ctx_is_main_view(xc2_render_ctx(g_xc2_live_res.main_base)) && nxrt::mem::is_mapped(out, 8)) {
            const int32_t tw = (std::min)(bw, g_xc2_live_res.nat_w.load(std::memory_order_relaxed)) & ~1;
            const int32_t th = (std::min)(bh, g_xc2_live_res.nat_h.load(std::memory_order_relaxed)) & ~1;
            std::memcpy(reinterpret_cast<void*>(out), &tw, 4);
            std::memcpy(reinterpret_cast<void*>(out + 4), &th, 4);
            return 1;
        }
        return 0;
    });
    nxrt::hook_add_entry(main_base + 0x85f3c0, [](::Ctx* c, uint64_t, void*) -> int {
        const int64_t m = g_xc2_live_res.nat_mode.load(std::memory_order_acquire);
        if (m <= 0) return 0;
        const uint64_t obj = c->x[0], pw = c->x[1], ph = c->x[2];
        if (!obj_is_main_view(g_xc2_live_res.main_base, obj)) return 0;
        if (m == 1) {
            if (obj && nxrt::mem::is_mapped(obj + 0x58c, 8)) {
                const float one = 1.0f;
                std::memcpy(reinterpret_cast<void*>(obj + 0x58c), &one, 4);
                std::memcpy(reinterpret_cast<void*>(obj + 0x590), &one, 4);
            }
            return 1;
        }
        if (pw && ph && nxrt::mem::is_mapped(pw, 4) && nxrt::mem::is_mapped(ph, 4)) {
            int32_t bw = 0, bh = 0;
            std::memcpy(&bw, reinterpret_cast<const void*>(pw), 4);
            std::memcpy(&bh, reinterpret_cast<const void*>(ph), 4);
            if (bw <= 0 || bh <= 0) return 0;
            const int32_t tw = (std::min)(bw, g_xc2_live_res.nat_w.load(std::memory_order_relaxed)) & ~1;
            const int32_t th = (std::min)(bh, g_xc2_live_res.nat_h.load(std::memory_order_relaxed)) & ~1;
            std::memcpy(reinterpret_cast<void*>(pw), &tw, 4);
            std::memcpy(reinterpret_cast<void*>(ph), &th, 4);
            // Do not overwrite obj+0x58c/0x590 in mode 2: f_710085f090 already owns those fields (aligned to 4 px)
            // and overwriting them with a raw tw/bw or th/bh float triggers a spurious rt_rebuild every 2 frames
            // whenever th is not a multiple of 4 or sx != sy (thrashing DLSS/FSR network recreation).
        }
        return 1;
    });
    nxrt::hook_add_inline(main_base + 0x7cfc2c, [](::Ctx* c, uint64_t, void*) {
        if (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) != 2) return;
        // s0 was 0.5f; override to native_w / base_w (e.g. 2560/3840 = 0.6667f, or 1.0f at 1:1 native).
        if (!ctx_is_main_view(c->x[19])) return;
        float denom = 3840.0f;
        if (c->x[19] && nxrt::mem::is_mapped(c->x[19] + 1504, 8)) {
            uint64_t view = 0;
            std::memcpy(&view, reinterpret_cast<const void*>(c->x[19] + 1504), 8);
            if (view && nxrt::mem::is_mapped(view + 40, 8)) {
                int32_t bdims[2] = {};
                std::memcpy(bdims, reinterpret_cast<const void*>(view + 40), 8);
                if (bdims[0] > 0) denom = static_cast<float>(bdims[0]);
            }
        }
        c->v[0].f[0] = (std::min)(1.0f, static_cast<float>(g_xc2_live_res.nat_w.load(std::memory_order_relaxed)) / denom);
    });

    // Scale & sharpen separable hexagonal DoF bokeh above 720p (#195). Always armed; no-op when rt_w <= 640 (Path A 720p).
    struct DofBokehSaved {
        uint64_t param_addr = 0;
        uint8_t orig_hlv = 0;
        float orig_pixel = 0.0f;
        bool active = false;
    };
    static thread_local DofBokehSaved g_dof_saved;
    nxrt::hook_add_entry(main_base + 0x859f80, [](::Ctx* c, uint64_t, void*) -> int {
        static std::atomic<bool> logged{false};
        const uint64_t dof_obj = c->x[0];
        if (!dof_obj || !nxrt::mem::is_mapped(dof_obj, 32)) return 0;
        uint64_t render_ctx = 0, rt_ptr = 0;
        std::memcpy(&render_ctx, reinterpret_cast<const void*>(dof_obj + 0), 8);
        std::memcpy(&rt_ptr, reinterpret_cast<const void*>(dof_obj + 24), 8);
        if (!ctx_is_main_view(render_ctx) || !rt_ptr || !nxrt::mem::is_mapped(rt_ptr + 172, 8)) return 0;
        uint32_t rt_w = 0, rt_h = 0;
        std::memcpy(&rt_w, reinterpret_cast<const void*>(rt_ptr + 172), 4);
        std::memcpy(&rt_h, reinterpret_cast<const void*>(rt_ptr + 176), 4);
        if (rt_w <= 640) return 0;
        if (!nxrt::mem::is_mapped(render_ctx + 7508, 4)) return 0;
        int32_t slot = -1;
        std::memcpy(&slot, reinterpret_cast<const void*>(render_ctx + 7508), 4);
        if (slot < 0 || slot >= 8 || !nxrt::mem::is_mapped(render_ctx + (static_cast<uint64_t>(slot) << 3) + 288, 8)) return 0;
        uint64_t x21 = 0;
        std::memcpy(&x21, reinterpret_cast<const void*>(render_ctx + (static_cast<uint64_t>(slot) << 3) + 288), 8);
        if (!x21 || !nxrt::mem::is_mapped(x21 + 538, 16)) return 0;
        uint8_t orig_hlv = 0;
        float orig_pixel = 0.0f;
        std::memcpy(&orig_hlv, reinterpret_cast<const void*>(x21 + 538), 1);
        std::memcpy(&orig_pixel, reinterpret_cast<const void*>(x21 + 544), 4);
        g_dof_saved = {x21, orig_hlv, orig_pixel, true};
        const uint8_t one = 1;
        std::memcpy(reinterpret_cast<void*>(x21 + 538), &one, 1);
        float new_pixel = orig_pixel;
        if (g_xc2_live_res.nat_mode.load(std::memory_order_acquire) == 2) {
            new_pixel = orig_pixel * (640.0f / static_cast<float>(rt_w));
            std::memcpy(reinterpret_cast<void*>(x21 + 544), &new_pixel, 4);
        }
        if (!logged.exchange(true, std::memory_order_relaxed)) {
            NXLOG_I("xc2", "native_res: dof bokeh fix active (rt=%ux%u, hlv=%u->1, pixel=%.2f->%.2f)",
                    rt_w, rt_h, static_cast<unsigned>(orig_hlv), orig_pixel, new_pixel);
        }
        return 0;
    });
    nxrt::hook_add_entry(main_base + 0x85a830, [](::Ctx*, uint64_t, void*) -> int {
        if (g_dof_saved.active) {
            std::memcpy(reinterpret_cast<void*>(g_dof_saved.param_addr + 538), &g_dof_saved.orig_hlv, 1);
            std::memcpy(reinterpret_cast<void*>(g_dof_saved.param_addr + 544), &g_dof_saved.orig_pixel, 4);
            g_dof_saved.active = false;
        }
        return 0;
    });

    // Always hook ScnObjCam::updateViewMatrix (0xbbb0c0) so non-16:9 camera Hor+ aspect can activate and restore to 16:9 live.
    nxrt::hook_add_entry(main_base + 0xbbb0c0, [](::Ctx* c, uint64_t, void*) -> int {
        if (!g_xc2_live_res.uw_ever_active.load(std::memory_order_acquire)) return 0;
        const float want_asp = g_xc2_live_res.uw_active.load(std::memory_order_acquire)
                                   ? g_xc2_live_res.uw_aspect.load(std::memory_order_relaxed)
                                   : (16.0f / 9.0f);
        static float s_last_logged_asp = 16.0f / 9.0f;
        const uint64_t cam = c->x[0];
        if (cam) {
            for (const uint64_t off : {0x80ULL, 0x78ULL}) {
                if (!nxrt::mem::is_mapped(cam + off, 8)) continue;
                uint64_t info = 0;
                std::memcpy(&info, reinterpret_cast<const void*>(cam + off), 8);
                if (!info || !nxrt::mem::is_mapped(info + 0x200, 4)) continue;
                float asp = 0.0f;
                std::memcpy(&asp, reinterpret_cast<const void*>(info + 0x200), 4);
                if (xc2_is_known_cam_aspect(asp) && std::fabs(asp - want_asp) > 1e-4f) {
                    std::memcpy(reinterpret_cast<void*>(info + 0x200), &want_asp, 4);
                    if (std::fabs(want_asp - s_last_logged_asp) > 0.005f) {
                        s_last_logged_asp = want_asp;
                        NXLOG_I("xc2", "ultrawide: patched ScnObjCam aspect %.4f -> %.4f", asp, want_asp);
                    }
                }
            }
        }
        return 0;
    });

    if (ri.mode > 0) {
        if (ri.from_quality) {
            NXLOG_I("xc2", "native_res: armed mode %lld from [upscale] render_quality=%s (target %dx%d, res_class %lld)",
                    static_cast<long long>(ri.mode), ri.quality_key, ri.w, ri.h, static_cast<long long>(ri.rcls));
        } else {
            NXLOG_I("xc2", "native_res: armed mode %lld (target %dx%d)", static_cast<long long>(ri.mode), ri.w, ri.h);
        }
    }
}

// ---- QTE ring render-frame interpolation (retail 3.0.1) ---------------------------------------------------------------------
// Menu/QTE logic (main+0x1492a0 -> 0x3992f0 -> 0x3d1840) runs on the 30 Hz fixed timestep even at 60/90/120 fps, so the
// shrinking QTE ring (POL_ring_v2, shared by Blade Special and Salvaging QTEs) only rebuilds its dynamic polygon vertices at
// 30 Hz (every 2 frames at 60 fps, alternating 2/3 frames at 90 fps). Rather than altering the 30 Hz logic or grading clock,
// this performs exact 1-tick PLL-smoothed visual interpolation of POL_ring_v2's vertices on every render-frame VB submit
// (main+0x920630), reusing the game's own triple-buffered GPU VB rotation.
static void arm_qte_ring_smooth(uint64_t main_base) {
    if (!nxrt::config_get_bool("gfx", "qte_ring_smooth", true)) {
        NXLOG_I("xc2", "qte ring smooth: off ([gfx] qte_ring_smooth = 0)");
        return;
    }
    struct RingTrack {
        uint64_t ring_obj = 0;
        uint64_t gpu_mesh = 0;
        float curr_r = 0.0f;
        float base_r = 0.0f;
        float vel = 0.0f;
        float half_w = 0.0f;
        float r_anchor = 0.0f;
        double t_anchor = 0.0;
        double t_logic = 0.0;
        float last_rendered_r = 0.0f;
        uint32_t vert_count = 0;
        bool active = false;
        uint8_t base_verts[32768];
    };
    struct State {
        uint64_t main_base = 0;
        std::mutex mu;
        RingTrack tracks[8];
        std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
        double now_sec() const {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - epoch).count();
        }
    };
    auto* st = new State();
    st->main_base = main_base;

    // 1) POL_ring_v2::setRadius (main+0x781ee0): track shrinking QTE rings on the 30 Hz logic thread.
    nxrt::hook_add_entry(main_base + 0x781ee0, [](::Ctx* c, uint64_t, void* user) -> int {
        auto* s = static_cast<State*>(user);
        const uint64_t lr = c->x[30];
        const uint64_t mb = s->main_base;
        if (lr != mb + 0x434e10 && lr != mb + 0x4355c4 && lr != mb + 0x4356c8) return 0;
        const uint64_t ring_obj = c->x[0];
        if (!ring_obj) return 0;
        const float new_r = c->v[0].f[0];
        const double t = s->now_sec();

        std::lock_guard<std::mutex> lk(s->mu);
        RingTrack* slot = nullptr;
        for (RingTrack& tr : s->tracks) {
            if (tr.ring_obj == ring_obj) { slot = &tr; break; }
        }
        if (!slot) {
            for (RingTrack& tr : s->tracks) {
                if (tr.ring_obj == 0) { slot = &tr; slot->ring_obj = ring_obj; break; }
            }
        }
        if (!slot) return 0;

        const float dr = new_r - slot->curr_r;
        const double dt_real = t - slot->t_logic;
        if (slot->curr_r > 0.0f && dr < -0.0005f && dr > -0.25f && dt_real > 0.005 && dt_real < 0.12) {
            const float inst_vel = dr * 30.0f;
            const float prev_r = slot->curr_r;
            if (!slot->active) {
                // Exact 1-tick interpolation: start smoothly from prev_r (1.0) without an initial 30 Hz jump.
                slot->vel = inst_vel;
                slot->r_anchor = prev_r;
                slot->t_anchor = t;
                slot->last_rendered_r = prev_r;
                slot->active = true;
            } else {
                const float expected_r = slot->r_anchor + slot->vel * static_cast<float>(t - slot->t_anchor);
                const float err = prev_r - expected_r;
                slot->r_anchor = expected_r + err * 0.15f;
                slot->t_anchor = t;
                slot->vel = (std::fabs(inst_vel - slot->vel) > 0.15f) ? inst_vel : (slot->vel * 0.8f + inst_vel * 0.2f);
            }
            slot->curr_r = new_r;
        } else {
            slot->curr_r = new_r;
            slot->vel = 0.0f;
            slot->r_anchor = new_r;
            slot->t_anchor = t;
            slot->last_rendered_r = new_r;
            slot->active = false;
        }
        slot->t_logic = t;
        return 0;
    }, st);

    // 2) After f_90e520 in POL_ring_v2 upload (main+0x77af20): snapshot 30 Hz base vertices and bind gpu_mesh.
    nxrt::hook_add_inline(main_base + 0x77af20, [](::Ctx* c, uint64_t, void* user) {
        auto* s = static_cast<State*>(user);
        const uint64_t widget = c->x[19];
        if (!widget || !nxrt::mem::is_mapped(widget + 0xc8, 8) || !nxrt::mem::is_mapped(widget + 0x108, 8)) return;
        uint64_t gpu_mesh = 0, ring_obj = 0;
        std::memcpy(&gpu_mesh, reinterpret_cast<const void*>(widget + 0xc8), 8);
        std::memcpy(&ring_obj, reinterpret_cast<const void*>(widget + 0x108), 8);
        if (!gpu_mesh || !ring_obj || !nxrt::mem::is_mapped(ring_obj + 0x50, 16)) return;

        std::lock_guard<std::mutex> lk(s->mu);
        RingTrack* slot = nullptr;
        for (RingTrack& tr : s->tracks) {
            if (tr.ring_obj == ring_obj) { slot = &tr; break; }
        }
        if (!slot) return;

        slot->gpu_mesh = gpu_mesh;
        uint32_t segs = 0;
        float thick_base = 0.0f, thickness = 0.0f, actual_r = 0.0f;
        std::memcpy(&segs, reinterpret_cast<const void*>(ring_obj + 0x50), 4);
        std::memcpy(&thick_base, reinterpret_cast<const void*>(ring_obj + 0x54), 4);
        std::memcpy(&thickness, reinterpret_cast<const void*>(ring_obj + 0x58), 4);
        std::memcpy(&actual_r, reinterpret_cast<const void*>(ring_obj + 0x5c), 4);

        const uint32_t vcnt = segs * 2u;
        const uint64_t wslot_addr = s->main_base + 0xe8f908;
        if (!nxrt::mem::is_mapped(wslot_addr, 4)) return;
        int32_t write_slot = -1;
        std::memcpy(&write_slot, reinterpret_cast<const void*>(wslot_addr), 4);
        if (write_slot < 0 || write_slot > 2) return;

        const uint64_t src_slot_addr = gpu_mesh + 0x530 + static_cast<uint64_t>(write_slot) * 8;
        if (!nxrt::mem::is_mapped(src_slot_addr, 8)) return;
        uint64_t src_ptr = 0;
        std::memcpy(&src_ptr, reinterpret_cast<const void*>(src_slot_addr), 8);
        const uint64_t bytes = static_cast<uint64_t>(vcnt) * 20u;
        if (vcnt == 0 || bytes > sizeof(slot->base_verts) || !src_ptr || !nxrt::mem::is_mapped(src_ptr, bytes)) {
            slot->vert_count = 0;
            return;
        }

        std::memcpy(slot->base_verts, reinterpret_cast<const void*>(src_ptr), bytes);
        slot->vert_count = vcnt;
        slot->base_r = actual_r;
        slot->half_w = thick_base * 0.5f * thickness;
    }, st);

    // 3) UI polygon VB submit (main+0x920630): write smoothly interpolated vertices on every render frame.
    nxrt::hook_add_entry(main_base + 0x920630, [](::Ctx* c, uint64_t, void* user) -> int {
        auto* s = static_cast<State*>(user);
        const uint64_t gpu_mesh = c->x[0];
        if (!gpu_mesh) return 0;

        const uint64_t rslot_ptr_addr = s->main_base + 0xe71740;
        if (!nxrt::mem::is_mapped(rslot_ptr_addr, 8)) return 0;
        uint64_t rslot_ptr = 0;
        std::memcpy(&rslot_ptr, reinterpret_cast<const void*>(rslot_ptr_addr), 8);
        if (!rslot_ptr || !nxrt::mem::is_mapped(rslot_ptr, 4)) return 0;
        int32_t render_slot = -1;
        std::memcpy(&render_slot, reinterpret_cast<const void*>(rslot_ptr), 4);
        if (render_slot < 0 || render_slot > 2) return 0;

        const double t = s->now_sec();
        uint32_t vcnt = 0;
        float r0 = 0.0f, r1 = 0.0f, hw = 0.0f;
        uint8_t local_verts[32768];
        bool should_write = false;

        {
            std::lock_guard<std::mutex> lk(s->mu);
            RingTrack* slot = nullptr;
            for (RingTrack& tr : s->tracks) {
                if (tr.gpu_mesh == gpu_mesh) { slot = &tr; break; }
            }
            if (!slot || !slot->active || slot->vert_count == 0) return 0;

            if (t - slot->t_logic > 0.060) {
                slot->active = false;
                return 0;
            }

            const double dt_anchor = t - slot->t_anchor;
            const double clamped_dt = dt_anchor < 0.0 ? 0.0 : (dt_anchor > 0.055 ? 0.055 : dt_anchor);
            float pred = slot->r_anchor + slot->vel * static_cast<float>(clamped_dt);

            const float min_safe = slot->half_w + 0.02f;
            const float floor_r = slot->curr_r > min_safe ? slot->curr_r : min_safe;
            if (pred < floor_r) pred = floor_r;
            if (pred > slot->last_rendered_r) pred = slot->last_rendered_r;

            r0 = slot->base_r;
            r1 = pred;
            hw = slot->half_w;
            if (r0 - hw <= 0.002f || r0 + hw <= 0.002f) return 0;

            vcnt = slot->vert_count;
            std::memcpy(local_verts, slot->base_verts, static_cast<size_t>(vcnt) * 20u);
            slot->last_rendered_r = r1;
            should_write = true;
        }

        if (!should_write) return 0;

        const uint64_t dst_slot_addr = gpu_mesh + 0x530 + static_cast<uint64_t>(render_slot) * 8;
        if (!nxrt::mem::is_mapped(dst_slot_addr, 8) || !nxrt::mem::is_mapped(gpu_mesh + 0x430, 4)) return 0;
        uint64_t dst_ptr = 0;
        std::memcpy(&dst_ptr, reinterpret_cast<const void*>(dst_slot_addr), 8);
        const uint64_t bytes = static_cast<uint64_t>(vcnt) * 20u;
        if (!dst_ptr || !nxrt::mem::is_mapped(dst_ptr, bytes)) return 0;

        const float scale_out = (r1 + hw) / (r0 + hw);
        const float scale_in = (r1 - hw) / (r0 - hw);
        for (uint32_t i = 0; i < vcnt; ++i) {
            const float sc = (i & 1u) ? scale_in : scale_out;
            uint8_t* v = local_verts + static_cast<size_t>(i) * 20u;
            float xy[2];
            std::memcpy(xy, v, 8);
            xy[0] = 0.5f + (xy[0] - 0.5f) * sc;
            xy[1] = 0.5f + (xy[1] - 0.5f) * sc;
            std::memcpy(v, xy, 8);
        }
        std::memcpy(reinterpret_cast<void*>(dst_ptr), local_verts, bytes);

        uint32_t flags = 0;
        std::memcpy(&flags, reinterpret_cast<const void*>(gpu_mesh + 0x430), 4);
        flags |= (4u << render_slot);
        std::memcpy(reinterpret_cast<void*>(gpu_mesh + 0x430), &flags, 4);
        return 0;
    }, st);

    NXLOG_I("xc2", "qte_ring: 1-tick render-frame interpolation armed (POL_ring_v2)");
}

// ---- delta scan (diagnostic, HANDOVER 57) -----------------------------------------------------------------------------------
// [xc2] delta_scan_at = N (seconds, 0 = off): N seconds after boot, scan the main module's data and bss for floats that look like a frame
// delta (1/60 or 1/30) and log them. Run once at 60 fps and once at 30: an address that holds 0.0167 in one and 0.0333 in the other is a
// per-frame delta the game updates itself - the candidate for the animation clock that still runs at 30 Hz steps at 60 fps.
static void arm_delta_scan(uint64_t main_base) {
    const int64_t at = nxrt::config_get_int("xc2", "delta_scan_at", 0);
    if (at <= 0) return;
    std::thread([main_base, at] {
        std::this_thread::sleep_for(std::chrono::seconds(at));
        const uint64_t data_beg = main_base + 0x1171000, data_end = data_beg + 0x578e8;
        const uint64_t bss_beg = data_end, bss_end = bss_beg + 0x29af8750ull;
        int hits = 0;
        const uint64_t kStep = 0x10000;   // bss pages are committed on use: check every 64 KiB before reading it
        for (uint64_t base = data_beg; base < bss_end && hits < 120; base += kStep) {
            const uint64_t len = (std::min)(kStep, bss_end - base);
            if (!nxrt::mem::is_mapped(base, len)) continue;
            const uint8_t* q = reinterpret_cast<const uint8_t*>(base);
            for (uint64_t i = 0; i + 4 <= len; i += 4) {
                float f;
                std::memcpy(&f, q + i, 4);
                if (!(f > 0.0149f && f < 0.0182f) && !(f > 0.0320f && f < 0.0352f)) continue;
                NXLOG_I("xc2", "delta scan: %s 0x%llx = %.6f", base + i < data_end ? "data" : "bss",
                        static_cast<unsigned long long>(base + i), static_cast<double>(f));
                if (++hits >= 120) break;
            }
        }
        NXLOG_I("xc2", "delta scan done: %d hits", hits);
    }).detach();
}

// ---- period getter probe (diagnostic, HANDOVER 57) ---------------------------------------------------------------------------
// [xc2] period_probe = 1: log who calls the vsync period virtual (main+0x73a8f4) and how often. The callers are the frame-time getter
// (the step) and, through it, everything that consumes the frame delta; the return address names the lifted function to read.
static void arm_period_probe(uint64_t main_base) {
    if (!nxrt::config_get_bool("xc2", "period_probe", false)) return;
    static std::atomic<uint64_t> n{0};
    static std::atomic<uint64_t> seen[64];
    static std::atomic<int> nseen{0};
    nxrt::hook_add_entry(main_base + 0x73a8f4, [](Ctx *c, uint64_t, void *) -> int {
        const uint64_t k = n.fetch_add(1, std::memory_order_relaxed) + 1;
        const uint64_t lr = c->x[30];
        bool known = false;
        for (int i = 0; i < nseen.load(std::memory_order_relaxed); ++i) if (seen[i].load(std::memory_order_relaxed) == lr) { known = true; break; }
        if (!known) {
            const int i = nseen.fetch_add(1, std::memory_order_relaxed);
            if (i < 64) {
                seen[i].store(lr, std::memory_order_relaxed);
                NXLOG_I("xc2", "period getter: new caller lr=0x%llx (call #%llu)", static_cast<unsigned long long>(lr), static_cast<unsigned long long>(k));
            }
        }
        return 0;   // let the lifted function run: this only observes
    });
    std::thread([] {
        uint64_t last = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            const uint64_t c = n.load();
            NXLOG_I("xc2", "period getter: %.1f calls/s, %d distinct callers", static_cast<double>(c - last) / 2.0, nseen.load());
            last = c;
        }
    }).detach();
}

// [xc2] frame_boundary = 1 (default true): drive play-mode frame pacing and low-latency markers
// from retail 3.0.1 ml::DevGraphNx::renderSyncSys (main+0xb8eaa0; 60 Hz, 1:1 with present).
static void arm_frame_boundary(uint64_t main_base) {
    if (!nxrt::config_get_bool("xc2", "frame_boundary", true)) return;
    static std::atomic<bool> first{false};
    const uint32_t h = nxrt::hook_add_entry(main_base + 0xb8eaa0, [](Ctx *c, uint64_t, void *) -> int {
        if (!first.exchange(true, std::memory_order_relaxed)) {
            NXLOG_I("xc2", "frame_boundary: first boundary tick at main+0xb8eaa0 (lr=0x%llx)",
                    static_cast<unsigned long long>(c->x[30]));
        }
        nxrt::play::frame_boundary_tick();
        return 0;
    });
    NXLOG_I("xc2", "frame_boundary = 1: armed at main+0xb8eaa0 (hook %u)", h);
}

// ---- graphics object scan (diagnostic, HANDOVER 57) ---------------------------------------------------------------------------
// [xc2] obj_scan_at = N (seconds, 0 = off): N seconds after boot, follow [main+0x11c5888] (the object whose vtable slot +0x208 is the vsync
// period virtual) and log the floats that are exactly 1.0 in its first 0x4000 bytes - NS1's "graphics step" is a pair of 1.0 floats
// (+0x1c84 x +0x1c88) in that object, and its product is what still runs per frame at 30 Hz steps.
static void arm_obj_scan(uint64_t main_base) {
    const int64_t at = nxrt::config_get_int("xc2", "obj_scan_at", 0);
    if (at <= 0) return;
    std::thread([main_base, at] {
        std::this_thread::sleep_for(std::chrono::seconds(at));
        const uint64_t slot = main_base + 0x11c5000 + 888;
        uint64_t obj = 0;
        std::memcpy(&obj, reinterpret_cast<const void*>(slot), 8);
        NXLOG_I("xc2", "obj scan: [0x%llx] = 0x%llx", static_cast<unsigned long long>(slot), static_cast<unsigned long long>(obj));
        if (!obj || !nxrt::mem::is_mapped(obj, 0x4000)) return;
        const uint8_t* q = reinterpret_cast<const uint8_t*>(obj);
        for (uint32_t off = 0; off + 8 <= 0x4000; off += 4) {
            float a, b;
            std::memcpy(&a, q + off, 4);
            std::memcpy(&b, q + off + 4, 4);
            if (a == 1.0f && b == 1.0f)
                NXLOG_I("xc2", "obj scan: two 1.0 floats at +0x%x and +0x%x", off, off + 4);
        }
        NXLOG_I("xc2", "obj scan done");
    }).detach();
}

// ---- NS1 3.0.0 guest probes (diagnostic, HANDOVER 86) ------------------------------------------------------------------------
// The 2026 NS1 3.0.0 exefs (lift-ns1, HANDOVER 85) dies in DevFileThread once the menu resources have been read:
//   f_71006b3358 -> (indirect, vtable slot 2 of [x19+48]) f_710032d4bc -> f_71006e9f44 -> f_71006e927c -> svcBreak,
// and the guest log shows mlStackTrace 1..12 right before the break. Measured here: f_71006e927c(out, size, align, flag, name,
// line) is the region allocator every mtl::MemManager allocation goes through (f_71006e8f18 = create calls it with the region's
// size and name, f_71006e9f44 = allocate calls it with the request), so the 12-frame trace is printed by the allocator when the
// request does not fit: the last line this hook writes before svcBreak is the request that failed. The addresses are NS1-only: on
// the NS2 build no lifted function carries a site at those offsets, so the hooks never fire. Needs build\sites-main-ns1.txt and a
// lift that passed --sites (see HANDOVER 86).
static void ns1_read_str(uint64_t p, char* out, size_t cap) {
    out[0] = 0;
    if (!p || !nxrt::mem::is_mapped(p, 1)) return;
    const char* s = reinterpret_cast<const char*>(p);
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        const char ch = s[i];
        if (!ch) break;
        out[i] = (ch >= 0x20 && ch < 0x7f) ? ch : '.';
    }
    out[i] = 0;
}

struct Ns1Site {
    const char* tag;
    uint64_t off;
    int cap = 6;
    std::atomic<int> seen{0};
};


// ---- write watch on the dynamic-resolution record (HANDOVER 172, 189) --------------------------------------------------
// The live 3D size is a pair of int32 at [*(this+8)+0x5E0] + 24/+28. The read-point pin (XC2_RENDER_SIZE_PIN) writes that
// pair back just before the frame reads it, so the game's own switch bookkeeping never ran with the new value and the scene
// came out black (HANDOVER 189). This watches the store instead: the page holding the record is made read-only, the first
// write faults, the handler logs the store's host instruction pointer and single-steps the store, and - when a pin is
// configured - clamps what landed in the record. The game's handlers then run with the value the experiment asked for,
// which is exactly the case 189 could not test.
namespace rswatch {

struct Entry {
    uint64_t rip = 0;            // the host instruction that stored (x2_boot.exe + offset; the map file names it)
    uint64_t addr = 0;           // the address the store targeted
    uint32_t before[2] = {0, 0};
    uint32_t after[2] = {0, 0};
};

struct State {
    std::atomic<uint64_t> record{0};    // p: the struct that holds +24/+28
    uint64_t page[2] = {0, 0};
    int pages = 0;
    std::atomic<bool> armed{false};
    std::atomic<uint32_t> arms{0};
    std::atomic<uint32_t> other{0};     // faults on the page that were not the record
    bool pin = false;
    bool pin_checked = false;
    uint32_t pin_w = 0, pin_h = 0;
    std::atomic<uint32_t> head{0};
    Entry ring[32]{};
    bool started = false;
};

State& state() { static State s; return s; }

thread_local bool stepping = false;
thread_local Entry pending{};

bool watched(const State& st, uint64_t addr) {
    for (int i = 0; i < st.pages; ++i)
        if (addr >= st.page[i] && addr < st.page[i] + 0x1000) return true;
    return false;
}

void set_protect(const State& st, DWORD prot) {
    for (int i = 0; i < st.pages; ++i) {
        DWORD old = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(st.page[i]), 0x1000, prot, &old)) {
            MEMORY_BASIC_INFORMATION mbi{};
            VirtualQuery(reinterpret_cast<void*>(st.page[i]), &mbi, sizeof mbi);
            NXLOG_W("rsize", "protect %llx -> %lx failed (state %lx protect %lx, error %lu)",
                    static_cast<unsigned long long>(st.page[i]), prot, mbi.State, mbi.Protect, GetLastError());
        }
    }
}

void push(const Entry& e) {
    State& st = state();
    const uint32_t i = st.head.fetch_add(1) % 32;
    st.ring[i] = e;
}

LONG CALLBACK veh(EXCEPTION_POINTERS* ep) {
    State& st = state();
    if (!st.started) return EXCEPTION_CONTINUE_SEARCH;
    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    if (er->ExceptionCode == EXCEPTION_SINGLE_STEP) {
        if (!stepping) return EXCEPTION_CONTINUE_SEARCH;
        stepping = false;
        ep->ContextRecord->ContextFlags |= CONTEXT_CONTROL;
        ep->ContextRecord->EFlags &= ~0x100u;
        const uint64_t p = st.record.load();
        const void* q = reinterpret_cast<const void*>(p + 24);
        std::memcpy(pending.after, q, 8);
        if (st.pin && pending.after[0] <= 1920 && pending.after[1] <= 1080 &&
            (pending.after[0] < st.pin_w || pending.after[1] < st.pin_h)) {
            const uint32_t clamped[2] = {st.pin_w, st.pin_h};
            std::memcpy(reinterpret_cast<void*>(p + 24), clamped, 8);
            pending.after[0] = st.pin_w;
            pending.after[1] = st.pin_h;
        }
        push(pending);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2 || er->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uint64_t addr = er->ExceptionInformation[1];
    if (!watched(st, addr)) return EXCEPTION_CONTINUE_SEARCH;
    st.armed.store(false);
    set_protect(st, PAGE_READWRITE);
    const uint64_t p = st.record.load();
    if (addr >= p + 24 && addr < p + 32) {
        pending = Entry{};
        pending.rip = reinterpret_cast<uint64_t>(er->ExceptionAddress);
        pending.addr = addr;
        std::memcpy(pending.before, reinterpret_cast<const void*>(p + 24), 8);
        stepping = true;
        ep->ContextRecord->ContextFlags |= CONTEXT_CONTROL;
        ep->ContextRecord->EFlags |= 0x100u;    // trap flag: the store completes, then SINGLE_STEP fires
    } else {
        st.other.fetch_add(1);
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Called from the frame hook once per frame: arm the page again after the previous frame's fault, and print what the last
// writes did. Logging here (not in the handler) keeps the vectored handler out of the logger's locks.
void frame(uint64_t p) {
    State& st = state();
    if (!st.started) {
        st.started = true;
        st.record.store(p);
        for (int i = 0; i < 2; ++i) {
            const uint64_t pg = (p + 24 + i * 4) & ~0xFFFULL;
            if (st.pages == 0 || st.page[st.pages - 1] != pg) {
                if (st.pages < 2) st.page[st.pages++] = pg;
            }
        }
        if (const char* s = std::getenv("XC2_RENDER_SIZE_WRITE_PIN")) {
            unsigned a = 0, b = 0;
            if (std::sscanf(s, "%ux%u", &a, &b) == 2 && a && b) { st.pin = true; st.pin_w = a; st.pin_h = b; }
        }
        AddVectoredExceptionHandler(1, veh);
        NXLOG_I("rsize", "write watch: record %llx, %d page(s), pin %s",
                static_cast<unsigned long long>(p), st.pages,
                st.pin ? "on" : "off");
    }
    static uint32_t printed = 0;
    const uint32_t head = st.head.load();
    while (printed != head) {
        const Entry& e = st.ring[printed % 32];
        ++printed;
        NXLOG_I("rsize", "write %llx at %llx+%llx: %u x %u -> %u x %u%s", static_cast<unsigned long long>(e.addr),
                static_cast<unsigned long long>(reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr))),
                static_cast<unsigned long long>(e.rip), e.before[0], e.before[1], e.after[0], e.after[1],
                st.pin ? " (clamped)" : "");
    }
    // Re-arm every frame, not only after our own fault: something else in the runtime protects heap pages as it needs
    // them (the GPU back end before a texture upload, memory.cpp's page bookkeeping), and a single VirtualProtect there
    // silently undoes ours. Asking on every frame tells us which it is.
    if (st.arms.load() < 20000) {
        MEMORY_BASIC_INFORMATION mbi{};
        VirtualQuery(reinterpret_cast<void*>(st.page[0]), &mbi, sizeof mbi);
        if (!st.armed.load() || mbi.Protect != PAGE_READONLY) {
            if (st.armed.load() && st.other.load() == 0 && !st.pin_checked) {
                st.pin_checked = true;
                NXLOG_I("rsize", "page %llx was %lx, not read-only: something else re-protected it",
                        static_cast<unsigned long long>(st.page[0]), mbi.Protect);
            }
            st.arms.fetch_add(1);
            set_protect(st, PAGE_READONLY);
            st.armed.store(true);
        }
        if (st.arms.load() == 1) {
            MEMORY_BASIC_INFORMATION mbi{};
            VirtualQuery(reinterpret_cast<void*>(st.page[0]), &mbi, sizeof mbi);
            NXLOG_I("rsize", "armed page %llx: state %lx protect %lx", static_cast<unsigned long long>(st.page[0]), mbi.State,
                    mbi.Protect);
            if (std::getenv("XC2_RENDER_SIZE_WATCH_SELFTEST")) {   // does a write we make fault at all?
                const uint64_t q = st.record.load() + 24;
                uint32_t v[2] = {0, 0};
                std::memcpy(v, reinterpret_cast<const void*>(q), 8);
                NXLOG_I("rsize", "selftest: writing %u x %u to %llx", v[0], v[1], static_cast<unsigned long long>(q));
                std::memcpy(reinterpret_cast<void*>(q), v, 8);
                NXLOG_I("rsize", "selftest: write returned");
            }
        }
    }
}


}  // namespace rswatch

static void arm_ns1_probe(uint64_t main_base) {
    // XC2_NS1_PROBE turns on the logging sites; the two memory overrides below have their own switches and run without it.
    static const bool probe = std::getenv("XC2_NS1_PROBE") != nullptr;
    static Ns1Site s_log{"log+stacktrace", 0x6e9f44};
    static Ns1Site s_stack{"mlStackTrace", 0x6e927c};
    static Ns1Site s_virt{"failing-virtual", 0x32d4bc};
    static Ns1Site s_disp{"dispatcher", 0x6b3358};
    static Ns1Site s_caller{"caller", 0x6b1608};
    static Ns1Site s_file{"file-call", 0x6bc000};
    static Ns1Site s_create{"memmgr-create", 0x6e8f18};
    for (Ns1Site* s : {&s_log, &s_stack, &s_virt, &s_disp, &s_caller, &s_file}) {
        if (!probe) break;
        // 0x6e927c is the allocator every region goes through: log every call, so the last line before svcBreak is the request
        // that did not fit. The rest are context only.
        s->cap = (s == &s_stack || s == &s_log) ? 200000 : 6;
        nxrt::hook_add_entry(main_base + s->off, [](Ctx* c, uint64_t addr, void* user) -> int {
            Ns1Site* st = static_cast<Ns1Site*>(user);
            if (st->seen.fetch_add(1) >= st->cap) return 0;
            char s1[96] = {}, s2[96] = {}, s4[96] = {};
            ns1_read_str(c->x[1], s1, sizeof s1);
            ns1_read_str(c->x[2], s2, sizeof s2);
            ns1_read_str(c->x[4], s4, sizeof s4);
            // x0 points at the u32 the allocator reads and writes: its value on entry is the ALLOC_HANDLE (which region),
            // the value on return is the block. Logging it names the region the request went to.
            uint32_t handle = 0;
            if (nxrt::mem::is_mapped(c->x[0], 4)) std::memcpy(&handle, reinterpret_cast<const void*>(c->x[0]), 4);
            // Resolve handle -> the manager object the way the allocator does (handle table at [0x7100b8d328] + 8192/+8208),
            // then dump that object for big requests: its size/used fields are what the failure is about.
            uint64_t region = 0;
            const uint64_t tabp = 0x7100b8d328ull;
            if (nxrt::mem::is_mapped(tabp, 8)) {
                uint64_t base = 0;
                std::memcpy(&base, reinterpret_cast<const void*>(tabp), 8);
                if (base && nxrt::mem::is_mapped(base + 8192, 32)) {
                    uint32_t cnt = 0, mask = 0;
                    std::memcpy(&cnt, reinterpret_cast<const void*>(base + 8192), 4);
                    std::memcpy(&mask, reinterpret_cast<const void*>(base + 8208), 4);
                    if (cnt) {
                        const uint32_t key = handle & mask;
                        const uint64_t ent = base + static_cast<uint64_t>(key % cnt) * 16;
                        uint32_t k = 0;
                        std::memcpy(&k, reinterpret_cast<const void*>(ent + 8), 4);
                        if (k == key) std::memcpy(&region, reinterpret_cast<const void*>(ent), 8);
                    }
                }
            }
            static const uint64_t dump_min = [] {
                const char* v = std::getenv("XC2_NS1_DUMP_MIN");
                return v ? static_cast<uint64_t>(std::strtoull(v, nullptr, 0)) : 0x100000ull;
            }();
            if (region && c->x[1] >= dump_min && nxrt::mem::is_mapped(region, 0x100)) {
                const uint64_t* q = reinterpret_cast<const uint64_t*>(region);
                NXLOG_I("ns1", "  region %llx: +0=%llx +8=%llx +10=%llx +18=%llx +20=%llx +28=%llx +30=%llx +38=%llx +40=%llx +48=%llx +50=%llx +58=%llx +60=%llx +68=%llx +70=%llx +78=%llx +a8=%llx +b0=%llx",
                        static_cast<unsigned long long>(region), static_cast<unsigned long long>(q[0]), static_cast<unsigned long long>(q[1]),
                        static_cast<unsigned long long>(q[2]), static_cast<unsigned long long>(q[3]), static_cast<unsigned long long>(q[4]),
                        static_cast<unsigned long long>(q[5]), static_cast<unsigned long long>(q[6]), static_cast<unsigned long long>(q[7]),
                        static_cast<unsigned long long>(q[8]), static_cast<unsigned long long>(q[9]), static_cast<unsigned long long>(q[10]),
                        static_cast<unsigned long long>(q[11]), static_cast<unsigned long long>(q[12]), static_cast<unsigned long long>(q[13]),
                        static_cast<unsigned long long>(q[14]), static_cast<unsigned long long>(q[15]), static_cast<unsigned long long>(q[21]),
                        static_cast<unsigned long long>(q[22]));
            }
            NXLOG_I("ns1", "%s f_%llx: h=%u x0=%llx x1=%llx[%s] x2=%llx[%s] x3=%llx x4=%llx[%s] x5=%llx lr=%llx", st->tag,
                    static_cast<unsigned long long>(addr & 0xffffffffffULL), handle, static_cast<unsigned long long>(c->x[0]),
                    static_cast<unsigned long long>(c->x[1]), s1, static_cast<unsigned long long>(c->x[2]), s2,
                    static_cast<unsigned long long>(c->x[3]), static_cast<unsigned long long>(c->x[4]), s4,
                    static_cast<unsigned long long>(c->x[5]), static_cast<unsigned long long>(c->x[30]));
            return 0;   // observe only
        }, s);
    }
    // XC2_NS1_BUMP=Name=bytes[,Name=bytes]: raise a compiled-in mtl::MemManager region budget at create time. The NS1 3.0.0
    // build sizes GfFontRsc at 20 MiB (main+0x32d808, mov w1,#0x1400000) and pkg7's fonts need more than that: one 19.3 MB
    // allocation leaves ~1.4 MB, and the next 2.64 MB request is what aborts (HANDOVER 86). x1 is the size, x2 the name.
    struct Bump { std::string name; uint64_t bytes; };
    static std::vector<Bump> bumps;
    if (const char* spec = std::getenv("XC2_NS1_BUMP")) {
        const char* p = spec;
        while (*p) {
            const char* eq = std::strchr(p, '=');
            if (!eq) break;
            const char* end = std::strchr(eq + 1, ',');
            const std::string name(p, static_cast<size_t>(eq - p));
            const uint64_t bytes = std::strtoull(eq + 1, nullptr, 0);
            if (!name.empty() && bytes) bumps.push_back({name, bytes});
            if (!end) break;
            p = end + 1;
        }
    }
    // XC2_NS1_SCALE=<n>: multiply every region budget by n (diagnostic). The compiled budgets fit the NS1 asset set; pkg7's
    // menu/font data needs several times the space (HANDOVER 86). Nested regions scale with their parent, so this stays
    // self-consistent; the root arena has to be raised with XC2_NS1_ROOT_ARENA.
    static const uint64_t scale = [] {
        const char* v = std::getenv("XC2_NS1_SCALE");
        const uint64_t n = v ? std::strtoull(v, nullptr, 0) : 0;
        return n ? n : 1ull;
    }();
    s_create.cap = 200;
    nxrt::hook_add_entry(main_base + s_create.off, [](Ctx* c, uint64_t, void*) -> int {
        char nm[64];
        ns1_read_str(c->x[2], nm, sizeof nm);
        if (probe && s_create.seen.fetch_add(1) < s_create.cap)
            NXLOG_I("ns1", "memmgr-create %s: size 0x%llx = %llu KB", nm, static_cast<unsigned long long>(c->x[1]),
                    static_cast<unsigned long long>(c->x[1] >> 10));
        if (scale > 1 && c->x[1] > 0 && c->x[1] < 0x40000000ull) c->x[1] *= scale;
        for (const Bump& b : bumps) {
            if (b.name != nm) continue;
            NXLOG_W("ns1", "memmgr-create %s: budget 0x%llx -> 0x%llx (XC2_NS1_BUMP)", nm,
                    static_cast<unsigned long long>(c->x[1]), static_cast<unsigned long long>(b.bytes));
            c->x[1] = b.bytes;
            break;
        }
        return 0;   // let the lifted create run with the (possibly raised) size
    }, nullptr);
    // XC2_NS1_ROOT_ARENA=<bytes>: raise the root arena at MemManager::initialize(setup const*). The struct carries three
    // (address, size) pairs plus a u32; the 3.0.0 NS1 build asks for 0x8c400000 = 2244 MiB (main+0x6421b4) and every region is
    // carved out of it, so the compiled budgets only fit the NS1 asset set (HANDOVER 86). x0 = &struct, the root size is at +16.
    // The struct carries three arenas: +16 = 2244 MiB (MLSYSHANDLE), +32 = 216 MiB, +48 = 512 MiB (the GLIB* arena). Regions
    // are carved out of them, so both have to grow together with XC2_NS1_SCALE.
    static const uint64_t arena_scale = [] {
        const char* v = std::getenv("XC2_NS1_ARENA_SCALE");
        const uint64_t n = v ? std::strtoull(v, nullptr, 0) : 0;
        return n ? n : 1ull;
    }();
    static const uint64_t root_arena = [] {
        const char* v = std::getenv("XC2_NS1_ROOT_ARENA");
        return v ? static_cast<uint64_t>(std::strtoull(v, nullptr, 0)) : 0ull;
    }();
    if (arena_scale > 1 || root_arena) {
        nxrt::hook_add_entry(main_base + 0x6e3f34, [](Ctx* c, uint64_t, void*) -> int {
            if (!nxrt::mem::is_mapped(c->x[0], 64)) return 0;
            for (uint64_t off : {16ull, 32ull, 48ull}) {
                uint64_t old = 0;
                std::memcpy(&old, reinterpret_cast<const void*>(c->x[0] + off), 8);
                if (!old) continue;
                uint64_t want = old * arena_scale;
                if (off == 16 && root_arena) want = root_arena;
                std::memcpy(reinterpret_cast<void*>(c->x[0] + off), &want, 8);
                NXLOG_W("ns1", "MemManager::initialize: arena at +0x%llx 0x%llx -> 0x%llx", static_cast<unsigned long long>(off),
                        static_cast<unsigned long long>(old), static_cast<unsigned long long>(want));
            }
            return 0;   // let initialize run with the raised sizes
        }, nullptr);
    }
    // XC2_NS1_NPAD_PROBE=1: what the guest is handed by nn::hid::detail::GetNpadStates (sdk+0x203a4c). An entry hook has no return
    // hook, so it dumps the PREVIOUS call's out buffer; the game calls this every frame, so that is last frame's state. This is the
    // last link of the input chain: shared memory -> SDK -> guest (HANDOVER 86.16).
    if (std::getenv("XC2_NS1_NPAD_PROBE")) {
        // The game's own call: nn::hid::GetNpadState(out, &id) at sdk+0x21406c, ret at sdk+0x2140a4. arg0 is the caller's buffer,
        // so this shows exactly what the guest is handed (HANDOVER 86.17).
        static uint64_t pub_out = 0, pub_lr = 0;
        static uint32_t pub_id = 0, pub_calls = 0, pub_shown = 0;
        nxrt::hook_add_entry(0x750021406cull, [](Ctx* c, uint64_t, void*) -> int {
            pub_out = c->x[0];
            pub_lr = c->x[30];
            pub_id = nxrt::mem::is_mapped(c->x[1], 4) ? *reinterpret_cast<const uint32_t*>(c->x[1]) : 0;
            ++pub_calls;
            return 0;
        }, nullptr);
        nxrt::hook_add_mid(0x75002140a4ull, [](Ctx*, uint64_t, void*) -> int {
            if (!pub_out || !nxrt::mem::is_mapped(pub_out, 40) || pub_shown >= 60) return 0;
            const uint64_t buttons = *reinterpret_cast<const uint64_t*>(pub_out + 8);
            int32_t lx = 0, ly = 0;
            std::memcpy(&lx, reinterpret_cast<const void*>(pub_out + 16), 4);
            std::memcpy(&ly, reinterpret_cast<const void*>(pub_out + 20), 4);
            if (!buttons && !lx && !ly) return 0;
            ++pub_shown;
            NXLOG_I("ns1", "npad pub: buttons=%llx lx=%d ly=%d id=%u calls=%u lr=%llx", static_cast<unsigned long long>(buttons), lx, ly,
                    pub_id, pub_calls, static_cast<unsigned long long>(pub_lr));
            return 0;
        }, nullptr);
        // At the function's ret the out buffer holds the result; [sp+8] is where the prologue saved it.
        nxrt::hook_add_mid(0x7500203cb0ull, [](Ctx* c, uint64_t, void*) -> int {
            static uint32_t shown = 0;
            const uint64_t sp = c->x[31];
            if (!nxrt::mem::is_mapped(sp + 8, 8) || shown >= 80) return 0;
            uint64_t out = 0;
            std::memcpy(&out, reinterpret_cast<const void*>(sp + 8), 8);
            if (!out || !nxrt::mem::is_mapped(out, 40)) return 0;
            const uint64_t sampling = *reinterpret_cast<const uint64_t*>(out);
            const uint64_t buttons = *reinterpret_cast<const uint64_t*>(out + 8);
            int32_t lx = 0, ly = 0;
            std::memcpy(&lx, reinterpret_cast<const void*>(out + 16), 4);
            std::memcpy(&ly, reinterpret_cast<const void*>(out + 20), 4);
            uint32_t attr = 0;
            std::memcpy(&attr, reinterpret_cast<const void*>(out + 32), 4);
            if (!buttons && !lx && !ly) return 0;
            ++shown;
            NXLOG_I("ns1", "npad ret: buttons=%llx sampling=%llu lx=%d ly=%d attr=%x", static_cast<unsigned long long>(buttons),
                    static_cast<unsigned long long>(sampling), lx, ly, attr);
            return 0;
        }, nullptr);
        nxrt::hook_add_entry(0x7500203a4cull, [](Ctx* c, uint64_t, void*) -> int {
            static uint64_t last_out = 0;
            static uint32_t shown = 0, calls = 0;
            ++calls;
            if (last_out && nxrt::mem::is_mapped(last_out, 40) && shown < 60) {
                const uint64_t sampling = *reinterpret_cast<const uint64_t*>(last_out);
                const uint64_t buttons = *reinterpret_cast<const uint64_t*>(last_out + 8);
                int32_t lx = 0, ly = 0;
                std::memcpy(&lx, reinterpret_cast<const void*>(last_out + 16), 4);
                std::memcpy(&ly, reinterpret_cast<const void*>(last_out + 20), 4);
                uint32_t attr = 0;
                std::memcpy(&attr, reinterpret_cast<const void*>(last_out + 32), 4);
                uint32_t id = 0;
                if (nxrt::mem::is_mapped(c->x[3], 4)) std::memcpy(&id, reinterpret_cast<const void*>(c->x[3]), 4);
                if (buttons || lx || ly) {
                    ++shown;
                    NXLOG_I("ns1", "npad out: buttons=%llx sampling=%llu lx=%d ly=%d attr=%x (id %u, count %u, call %u)",
                            static_cast<unsigned long long>(buttons), static_cast<unsigned long long>(sampling), lx, ly, attr, id,
                            static_cast<unsigned>(c->x[2] & 0xffffffffu), calls);
                }
            }
            last_out = c->x[1];
            return 0;
        }, nullptr);
    }
    // XC2_RENDER_SIZE_PROBE=1: where the dynamic resolution actually lives. f_7100844120 (main+0x844120) reads four int32 at
    // [*(this+8) + 0x5E0] + 24..39, converts them to float and hands them to main+0x8442E0, which multiplies them by 1.0 or
    // 0.5 to size the twenty render targets. Those four are the live 3D size - not the lib_nx.ini settings object, which was
    // searched and came up empty (HANDOVER 95.16). Logging them (and, once they match the ladder, writing 1280x720 back) is
    // the host-side equivalent of what the NS1 quality mods do with one branch instruction.
    // Registered for the lock as well as the probe: [upscale] lock_render_size is what the launcher writes, and the hook
    // is the only place the pin can run. With the lock alone the hook stays quiet (no per-frame logging).
    static const bool rs_probe = std::getenv("XC2_RENDER_SIZE_PROBE") != nullptr;   // static: the hook is a plain fn pointer
    static const bool rs_watch = std::getenv("XC2_RENDER_SIZE_WATCH") != nullptr ||
                                 std::getenv("XC2_RENDER_SIZE_WRITE_PIN") != nullptr;
    const bool rs_lock = xc2_lock_render_size();
    if (rs_probe || rs_lock || rs_watch) {
        static int shown = 0;
        static uint32_t last0 = 0xFFFFFFFFu, last1 = 0xFFFFFFFFu;
        nxrt::hook_add_entry(main_base + 0x844120, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t self = c->x[0];
            if (!nxrt::mem::is_mapped(self + 8, 8)) return 0;
            uint64_t obj = 0;
            std::memcpy(&obj, reinterpret_cast<const void*>(self + 8), 8);
            if (!obj || !nxrt::mem::is_mapped(obj + 0x5E0, 8)) return 0;
            uint64_t p = 0;
            std::memcpy(&p, reinterpret_cast<const void*>(obj + 0x5E0), 8);
            if (!p || !nxrt::mem::is_mapped(p + 24, 16)) return 0;
            uint32_t v[4] = {};
            std::memcpy(v, reinterpret_cast<const void*>(p + 24), 16);
            // XC2_RENDER_SIZE_PIN=1280x720: pin the 3D render size instead of only logging it. The ladder only ever goes
            // down from 1280x720 (the console saves time, a desktop does not need to), and this record is what the twenty
            // render targets below are sized from. Pin only while the game is inside the 3D range: the first calls carry
            // the 4K output size, which must not be touched.
            static uint32_t pin_w = 0, pin_h = 0;
            static bool pin_read = false;
            if (!pin_read) {
                pin_read = true;
                if (const char* s = std::getenv("XC2_RENDER_SIZE_PIN")) {
                    unsigned a = 0, b = 0;
                    if (std::sscanf(s, "%ux%u", &a, &b) == 2 && a && b) { pin_w = a; pin_h = b; }
                }
                // The launcher's Picture page writes this: lock the ladder at its top rung (the game's fixed 1280x720).
                if (!pin_w && xc2_lock_render_size()) { pin_w = 1280; pin_h = 720; }
            }
            if (pin_w && v[0] <= 1920 && v[1] <= 1080 && (v[0] < pin_w || v[1] < pin_h)) {
                const uint32_t pinned[2] = {pin_w, pin_h};
                std::memcpy(reinterpret_cast<void*>(p + 24), pinned, 8);
                v[0] = pin_w;
                v[1] = pin_h;
            }
            // XC2_RENDER_SIZE_WATCH=1 (log) or XC2_RENDER_SIZE_WRITE_PIN=WxH (clamp): watch the store that sets the record
            // instead of writing the record back here, so the game's own switch handling runs with the pinned value (189).
            if (rs_watch && v[0] && v[1] && v[0] <= 1920 && v[1] <= 1080) rswatch::frame(p);
            // XC2_TAA_SHARP=2.0: the game's own per-rung TAA sharpening (tmaaSharpness_0..5, found at +0x3114 by
            // matching the lib_nx.ini defaults 0.4/0.6/0.6/0.72/0.8/0.9). Raising all six to one value answers the
            // question the values cannot: is that pass still in the chain when our FSR replaces the DLSS step? Written
            // every call, because the settings object is re-read each frame.
            static float taa_sharp = -1.0f;
            static bool taa_read = false;
            if (!taa_read) {
                taa_read = true;
                if (const char* s = std::getenv("XC2_TAA_SHARP")) taa_sharp = static_cast<float>(std::atof(s));
            }
            if (taa_sharp >= 0.0f && nxrt::mem::is_mapped(obj + 0x3114, 24)) {
                const float six[6] = {taa_sharp, taa_sharp, taa_sharp, taa_sharp, taa_sharp, taa_sharp};
                std::memcpy(reinterpret_cast<void*>(obj + 0x3114), six, sizeof six);
            }
            if (std::getenv("XC2_SETTINGS_DUMP")) {
                static bool dumped = false;
                if (!dumped) {
                    dumped = true;
                    // One contiguous window around the block the value scan pointed at (tmaa +0x3114, AA_Sharpness
                    // +0x3100), printed as offset: value so the keys can be matched by hand against lib_nx.ini order.
                    const uint32_t lo = 0x2F80, hi = 0x3180;
                    if (nxrt::mem::is_mapped(obj + lo, hi - lo)) {
                        for (uint32_t off = lo; off < hi; off += 16) {
                            float f[4];
                            std::memcpy(f, reinterpret_cast<const void*>(obj + off), 16);
                            NXLOG_I("settings", "+0x%04x  %11.6g %11.6g %11.6g %11.6g", off, static_cast<double>(f[0]),
                                    static_cast<double>(f[1]), static_cast<double>(f[2]), static_cast<double>(f[3]));
                        }
                    }
                }
            }
            if (std::getenv("XC2_SETTINGS_SCAN")) {
                static bool scanned = false;
                if (!scanned) {
                    scanned = true;
                    // The lib_nx.ini defaults are known from the archive itself (work/tmp/lib_nx.ini), so the settings
                    // object can be matched by value instead of by disassembling the parser: six consecutive sharpness
                    // rungs, the red_* block, and a few values nothing else uses. Offsets are from the object base.
                    const uint64_t base = obj;
                    const uint32_t span = 0x4000;
                    if (nxrt::mem::is_mapped(base, span)) {
                        std::vector<float> f(span / 4);
                        std::memcpy(f.data(), reinterpret_cast<const void*>(base), span);
                        auto dump = [&](uint32_t off, const char* what) {
                            NXLOG_I("settings", "%s at +0x%x (%.6g)", what, off, static_cast<double>(f[off / 4]));
                        };
                        for (uint32_t off = 0; off + 40 <= span; off += 4) {
                            const float* q = &f[off / 4];
                            if (q[0] == 0.4f && q[1] == 0.6f && q[2] == 0.6f && q[3] == 0.72f && q[4] == 0.8f && q[5] == 0.9f)
                                dump(off, "tmaaSharpness_0..5 run");
                            if (q[0] == 1.0f && q[1] == 1.0f && q[2] == 1.0f && q[3] == 1.0f && q[5] == 1.0f && q[6] == 1.0f &&
                                q[7] == 0.7f && q[8] == 0.7f && q[9] == 97.0f)
                                dump(off, "red_sclX..red_AtRate block");
                        }
                        for (uint32_t off = 0; off + 4 <= span; off += 4) {
                            const float x = f[off / 4];
                            if (x == 80000.0f) dump(off, "cam_far");
                            else if (x == 8.0f) dump(off, "AA_Sharpness");
                            else if (x == 0.75f) dump(off, "ao_blurScale");
                            else if (x == 0.35f) dump(off, "tssaoOutputAO");
                            else if (x == 0.2f) dump(off, "blurStr / godray-ish");
                        }
                    }
                }
            }
            if (rs_probe && (v[0] != last0 || v[1] != last1) && shown < 40) {
                ++shown;
                last0 = v[0];
                last1 = v[1];
                NXLOG_I("rsize", "render size: %u x %u (v2 %u v3 %u) obj %llx +5E0 %llx", v[0], v[1], v[2], v[3],
                        static_cast<unsigned long long>(obj), static_cast<unsigned long long>(p));
            }
            return 0;
        }, nullptr);
    }
    // XC2_NS1_UI_PROBE=1: the UI's own view of the input. f_7100830b18 (main+0x830b18) is a cursor widget update that reads the
    // per-player input word at [this + 160 + idx*4] (idx = *(u32*)(*(u64*)0x7100b8e000+1656)), tests the four direction bits (0xf000)
    // and moves its own cursor state at [this+168]. The pad flags carry A as 0x4 (HANDOVER 86.19), so this shows whether the UI is
    // handed that word at all: never 0x4 while A is down means the copy from the pad entries drops it; 0x4 present means the confirm
    // consumer (elsewhere) is gated.
    if (std::getenv("XC2_NS1_UI_PROBE")) {
        static uint32_t ui_last = 0xFFFFFFFFu, ui_shown = 0, ui_calls = 0;
        nxrt::hook_add_entry(main_base + 0x830b18, [](Ctx* c, uint64_t, void*) -> int {
            ++ui_calls;
            uint32_t idx = 0;
            const uint64_t gp = 0x7100b8e000ull + 1656;
            if (nxrt::mem::is_mapped(gp, 8)) {
                uint64_t p = 0;
                std::memcpy(&p, reinterpret_cast<const void*>(gp), 8);
                if (p && nxrt::mem::is_mapped(p, 4)) std::memcpy(&idx, reinterpret_cast<const void*>(p), 4);
            }
            const uint64_t thisp = c->x[0];
            const uint64_t wa = thisp + 160 + static_cast<uint64_t>(idx) * 4;
            uint32_t word = 0, st = 0;
            if (nxrt::mem::is_mapped(wa, 4)) std::memcpy(&word, reinterpret_cast<const void*>(wa), 4);
            if (nxrt::mem::is_mapped(thisp + 168, 4)) std::memcpy(&st, reinterpret_cast<const void*>(thisp + 168), 4);
            if (word != ui_last && ui_shown < 120) {
                ++ui_shown;
                ui_last = word;
                NXLOG_I("ns1", "ui word: this=%llx idx=%u word=0x%x state+168=0x%x calls=%u", static_cast<unsigned long long>(thisp),
                        idx, word, st, ui_calls);
            }
            return 0;
        }, nullptr);
        static uint32_t pad_last = 0xFFFFFFFFu, pad_shown = 0;
        nxrt::hook_add_entry(main_base + 0x6ac804, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t entry = c->x[1];
            uint32_t flags = 0;
            if (nxrt::mem::is_mapped(entry, 4)) std::memcpy(&flags, reinterpret_cast<const void*>(entry), 4);
            if (flags != pad_last && pad_shown < 80) {
                ++pad_shown;
                pad_last = flags;
                NXLOG_I("ns1", "pad flags: entry=%llx flags=0x%x", static_cast<unsigned long long>(entry), flags);
            }
            return 0;
        }, nullptr);
        NXLOG_W("ns1", "UI input probe armed at main+0x830b18 and main+0x6ac804 (XC2_NS1_UI_PROBE)");
    }
    if (probe) NXLOG_W("ns1", "NS1 guest probes armed at 6 entry sites (XC2_NS1_PROBE)");
}

// ---- NS2 dev build + pkg7: memory budgets (HANDOVER 87.12) -------------------------------------------------------------------
// The NS2 dev build creates its regions with mtl::MemManager::create(handle, size, name, bool, type, align, name2, line)
// (main+0x77ff84, already an entry site in build\sites-main.txt). HANDOVER 84 bumped ONE region through the MenuResource call
// site (midhook 0x6fa790) and the run aborted 0.6 ms later: the region bases are laid out ahead of time, so a single region that
// grows pushes into the next. Scaling EVERY region keeps that layout self-consistent - the trick HANDOVER 86 used on the NS1
// build. initialize() (main+0x77ef28) takes no argument here: the regions are carved from the game heap, so there is no separate
// arena struct to grow.
// XC2_NS2_SCALE_NAMES=GfMenu,MenuResource,... : only these regions are grown (empty: all of them).
// The name the create entry hook saw, per thread, so the return hook can pair it with the handle the call returns.
static thread_local char t_create_name[48];

static bool ns2_scale_name(const char* nm) {
    static const std::string list = [] {
        const char* v = std::getenv("XC2_NS2_SCALE_NAMES");
        return std::string(v ? v : "");
    }();
    if (list.empty()) return true;
    size_t pos = 0;
    while (pos <= list.size()) {
        const size_t comma = list.find(',', pos);
        const size_t end = comma == std::string::npos ? list.size() : comma;
        const std::string frag = list.substr(pos, end - pos);
        if (!frag.empty() && std::strcmp(frag.c_str(), nm) == 0) return true;
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return false;
}

// XC2_NS2_ROOT=MLSYSHANDLE=4096M,MLGRAHANDLE=1G : absolute sizes for the root arenas (K/M/G suffixes; 0 or absent = keep the
// size the game asks for). XC2_NS2_SIZE=<name>=<size>,... does the same for any region (AssetMain=1180M, MenuResource=600M):
// the regions the compiled budgets are too small for, one absolute number each, instead of one multiplier for a whole list.
static uint64_t ns2_env_bytes(const char* env, const char* nm) {
    static const std::string root_list = [] {
        const char* v = std::getenv("XC2_NS2_ROOT");
        return std::string(v ? v : "");
    }();
    static const std::string size_list = [] {
        const char* v = std::getenv("XC2_NS2_SIZE");
        return std::string(v ? v : "");
    }();
    const std::string& list = std::strcmp(env, "XC2_NS2_SIZE") == 0 ? size_list : root_list;
    if (list.empty() || !nm || !nm[0]) return 0;
    size_t pos = 0;
    while (pos <= list.size()) {
        const size_t comma = list.find(',', pos);
        const size_t end = comma == std::string::npos ? list.size() : comma;
        const std::string frag = list.substr(pos, end - pos);
        const size_t eq = frag.find('=');
        if (eq != std::string::npos && frag.compare(0, eq, nm) == 0) {
            const char* v = frag.c_str() + eq + 1;
            char* stop = nullptr;
            uint64_t n = std::strtoull(v, &stop, 0);
            if (stop && (*stop == 'K' || *stop == 'k')) n <<= 10;
            else if (stop && (*stop == 'M' || *stop == 'm')) n <<= 20;
            else if (stop && (*stop == 'G' || *stop == 'g')) n <<= 30;
            return n;
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return 0;
}

// A block of our own for a root arena. The four root arenas are created with
// mtl::MemManager::create(void* block, size, name, bool, type) (main+0x77fc6c) and the game hands in a block it allocated from its
// own heap. Those blocks sit back to back (measured: MLGRAHANDLE 0x780d35f000 + 512 MB = MLSYSHANDLE 0x782d35f000 + 2244 MB =
// MLDEBHANDLE 0x78b975f000 + 216 MB = sdkFileMem 0x78c6f5f000), so a region that grows in place runs into the next one - which is
// why AssetMain x2 moved the crash instead of fixing it (HANDOVER 84.3, 87.12).
//
// The block has to be HEAP memory even though the guest allocator must never hand it out: the engine maps thread stacks out of a
// region with svcMapMemory, and that call refuses a source outside the heap (svc_memory.cpp map_memory: in_heap(src, size, heap_now)).
// A block carved from the section above the guest's grant - the first thing tried - dies there: 20 MapMemory attempts at stack
// addresses, all 0xD401, then svcBreak at 0.44 s (measured). So the heap view itself is grown (nxrt::svc_heap_extend) and the block
// comes from the part above what SetHeapSize granted: heap memory as far as the SVCs are concerned, and invisible to the guest's
// allocator, which owns [kHeapBase, granted) only.
static uint64_t ns2_own_block(uint64_t size, const char* nm) {
    if (!nxrt::mem::heap_exists()) {
        NXLOG_E("ns2", "root %s: no guest heap yet, cannot place a block of our own", nm);
        return 0;
    }
    size = (size + 0xffffull) & ~0xffffull;
    const uint64_t addr = nxrt::svc_heap_extend(size);
    if (!addr) {
        NXLOG_E("ns2", "root %s: the heap cannot grow by %llu MB (heap %llu MB of the %llu MB section)", nm,
                static_cast<unsigned long long>(size >> 20), static_cast<unsigned long long>(nxrt::mem::heap_granted() >> 20),
                static_cast<unsigned long long>(nxrt::mem::heap_reserved() >> 20));
        return 0;
    }
    return addr;
}

static void arm_ns2_mem_probe(uint64_t main_base) {
    static const bool probe = std::getenv("XC2_NS2_PROBE") != nullptr;
    static const uint64_t scale = [] {
        const char* v = std::getenv("XC2_NS2_SCALE");
        const uint64_t n = v ? std::strtoull(v, nullptr, 0) : 0;
        return n ? n : 1ull;
    }();
    static const bool root_set = std::getenv("XC2_NS2_ROOT") != nullptr || std::getenv("XC2_NS2_SIZE") != nullptr ||
                                 std::getenv("XC2_NS2_QUEST_SKIP") != nullptr;
    if (!probe && scale == 1 && !root_set) return;
    static std::atomic<int> shown{0};
    nxrt::hook_add_entry(main_base + 0x77ff84, [](Ctx* c, uint64_t, void*) -> int {
        char nm[48] = {};
        if (nxrt::mem::is_mapped(c->x[2], 1)) {
            for (int i = 0; i < 40; ++i) {
                const char ch = *reinterpret_cast<const char*>(static_cast<uintptr_t>(c->x[2] + i));
                if (!ch) break;
                nm[i] = ch;
            }
        }
        const uint64_t size = c->x[1];
        if (probe) std::memcpy(t_create_name, nm, sizeof t_create_name);
        if (probe && shown.fetch_add(1) < 200)
            NXLOG_I("ns2", "memmgr create %-14s 0x%llx = %llu KB (align 0x%llx)", nm, static_cast<unsigned long long>(size),
                    static_cast<unsigned long long>(size >> 10), static_cast<unsigned long long>(c->x[5]));
        // Scaling EVERY region overflows the arenas that are fixed blocks (GLIBTOP 478 MB lives in MLGRAHANDLE, 512 MB):
        // XC2_NS2_SCALE_NAMES picks the regions to grow. The nested ones must grow together (GfMenu is the parent of
        // MenuResource, HANDOVER 86: 0x500000 + 0x5500000 = 0x5A00000 exactly), and their sum has to stay inside MLSYSHANDLE.
        const uint64_t abs = ns2_env_bytes("XC2_NS2_SIZE", nm);
        if (abs) {
            if (abs != size) NXLOG_W("ns2", "region %-14s %llu MB -> %llu MB (XC2_NS2_SIZE)", nm,
                                     static_cast<unsigned long long>(size >> 20), static_cast<unsigned long long>(abs >> 20));
            c->x[1] = abs;
        } else if (scale > 1 && size > 0 && size < 0x40000000ull && ns2_scale_name(nm)) {
            c->x[1] = size * scale;
        }
        return 0;
    }, nullptr);
    // The other two overloads: create(char const* name) and create(void* block, size, name, bool). The second one takes a fixed
    // memory block, which is how the root region is usually made; it is scaled too, so the children have room.
    nxrt::hook_add_entry(main_base + 0x77f770, [](Ctx* c, uint64_t, void*) -> int {
        char nm[48] = {};
        if (nxrt::mem::is_mapped(c->x[0], 1)) {
            for (int i = 0; i < 40; ++i) {
                const char ch = *reinterpret_cast<const char*>(static_cast<uintptr_t>(c->x[0] + i));
                if (!ch) break;
                nm[i] = ch;
            }
        }
        if (probe) NXLOG_I("ns2", "memmgr create(name) %s", nm);
        return 0;
    }, nullptr);
    nxrt::hook_add_entry(main_base + 0x77fc6c, [](Ctx* c, uint64_t, void*) -> int {
        char nm[48] = {};
        if (nxrt::mem::is_mapped(c->x[2], 1)) {
            for (int i = 0; i < 40; ++i) {
                const char ch = *reinterpret_cast<const char*>(static_cast<uintptr_t>(c->x[2] + i));
                if (!ch) break;
                nm[i] = ch;
            }
        }
        const uint64_t size = c->x[1];
        if (probe) NXLOG_I("ns2", "memmgr create(block) %-14s ptr=0x%llx size=0x%llx = %llu KB", nm,
                           static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(size),
                           static_cast<unsigned long long>(size >> 10));
        // Root arenas: replace (block, size) with a block of our own. Scaling the size in place cannot work here - the blocks are
        // adjacent, so a bigger one runs into its neighbour (HANDOVER 84.3). XC2_NS2_ROOT names the absolute size,
        // XC2_NS2_SCALE * SCALE_NAMES still multiplies (which is how the children are grown: AssetMain x2 needs MLSYSHANDLE x2).
        uint64_t want = ns2_env_bytes("XC2_NS2_ROOT", nm);
        if (!want && scale > 1 && ns2_scale_name(nm)) want = size * scale;
        if (want > size) {
            const uint64_t blk = ns2_own_block(want, nm);
            if (blk) {
                NXLOG_W("ns2", "root %-12s block 0x%llx (%llu MB) -> own block 0x%llx (%llu MB)", nm,
                        static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(size >> 20),
                        static_cast<unsigned long long>(blk), static_cast<unsigned long long>(want >> 20));
                c->x[0] = blk;
                c->x[1] = want;
            } else {
                NXLOG_W("ns2", "root %-12s keeps the game's block of %llu MB (no own block)", nm,
                        static_cast<unsigned long long>(size >> 20));
            }
        } else if (scale > 1 && size > 0 && size < 0x40000000ull && ns2_scale_name(nm)) {
            c->x[1] = size * scale;
        }
        return 0;
    }, nullptr);
    // Which region a big allocation goes to: allocate(ALLOC_HANDLE handle, size, align, bool, name, line) at main+0x781798
    // (an entry site already). Handles are handed out in creation order, so the Nth create in the log is handle N.
    static std::atomic<int> alloc_logs{0};
    nxrt::hook_add_entry(main_base + 0x781798, [](Ctx* c, uint64_t, void*) -> int {
        const uint64_t size = c->x[1];
        if (size >= 0x100000ull && alloc_logs.fetch_add(1) < 200) {
            char nm[32] = {};
            if (nxrt::mem::is_mapped(c->x[4], 1)) {
                for (int i = 0; i < 24; ++i) {
                    const char ch = *reinterpret_cast<const char*>(static_cast<uintptr_t>(c->x[4] + i));
                    if (!ch) break;
                    nm[i] = ch;
                }
            }
            NXLOG_I("ns2", "alloc h=%u size=%llu KB (%s)", static_cast<unsigned>(c->x[0]),
                    static_cast<unsigned long long>(size >> 10), nm);
        }
        return 0;
    }, nullptr);
    // The return of create (main+0x7802e4, the function's only ret): x0 is the handle the new region got. Pairing it with the name
    // the entry hook saved says which region an allocation handle belongs to (the handles are opaque tokens, not indices).
    nxrt::hook_add_mid(main_base + 0x7802e4, [](Ctx* c, uint64_t, void*) -> int {
        if (probe && t_create_name[0])
            NXLOG_I("ns2", "create ret %-14s -> handle 0x%x (%u)", t_create_name, static_cast<unsigned>(c->x[0]),
                    static_cast<unsigned>(c->x[0]));
        return 0;
    }, nullptr);
    // The NS2 dev build cannot hold 3.0.0's order-quest list: gf::GfQuestManager::reqistLinkQuest (main+0x36e594) pushes into a
    // mm::fixed_vector of capacity 16 (entries 0x48 bytes at this+0x4380000, count at this+0x8B80000) and asserts
    // "size() < capacity()" (mm_mtl/fixed_vector.h:227) on the 17th. pkg7's quest data has more than 16 that pass the filters;
    // the same program on pkg0 data never asserts (measured: 40 s clean), so this is the dev build being older than the data, the
    // same wall as HANDOVER 79 (btl WpnType) and 87.18 (sound/*.pck). XC2_NS2_QUEST_SKIP=1 skips the registration once the vector
    // is full instead of aborting - a diagnostic that lets the title applet finish so the NS2 UI/audio/input can be looked at, at
    // the cost of a truncated order-quest list. Every lifted function has an entry hook, so no re-lift is needed.
    if (std::getenv("XC2_NS2_QUEST_SKIP")) {
        static std::atomic<int> skipped{0};
        nxrt::hook_add_entry(main_base + 0x36e594, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t count_at = c->x[0] + 0x8B80000ull;   // movz 0x40000 + movk 0x8b8: movk replaces bits 31..16
            uint64_t n = 0;
            const bool mapped = nxrt::mem::is_mapped(count_at, 8);
            if (mapped) std::memcpy(&n, reinterpret_cast<const void*>(static_cast<uintptr_t>(count_at)), 8);
            static std::atomic<int> calls{0};
            const int call = calls.fetch_add(1);
            if (call < 4)
                NXLOG_I("ns2", "reqistLinkQuest #%d this=0x%llx id=0x%llx mapped=%d n=0x%llx", call,
                        static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(c->x[1]), mapped ? 1 : 0,
                        static_cast<unsigned long long>(n));
            // With pkg7's data the field holds 0x24924924924900ff (the 0x2492 fill pattern with 255 in the low bits); with pkg0
            // data the same address reads 0. Clearing it to 0 only moves the assert 1.7 ms later (the entry's own 16-slot inner
            // vector is uninitialised too), so the diagnostic skips the registrations outright.
            if (n < 16) return 0;                                    // room left: let the game register it
            if (skipped.fetch_add(1) == 0)
                NXLOG_W("ns2", "quest list full (%llu entries): skipping further registrations (XC2_NS2_QUEST_SKIP)", static_cast<unsigned long long>(n));
            return 1;                                                // handled: the function returns without pushing
        }, nullptr);
        NXLOG_W("ns2", "quest registration guard armed at main+0x36e594 (XC2_NS2_QUEST_SKIP)");
    }
    NXLOG_W("ns2", "memory probe armed at mtl::MemManager::create (scale %llu, probe %d, root %s)",
            static_cast<unsigned long long>(scale), probe ? 1 : 0, root_set ? std::getenv("XC2_NS2_ROOT") : "-");
}

// The release split (upstream's fefw_rt.dll / fefw_stub.cpp): the runtime and this boot code live in a DLL and
// the player's exe only hands it the process. Built with XC2_RT_DLL the entry is exported under a C name so the
// stub can find it; without the define this is still the exe entry it always was.
static bool run_shader_prepare(bool interactive, bool force, const std::string& programs_file, bool* cancelled = nullptr) {
    if (cancelled) *cancelled = false;
    nxrt::nvn::ShaderPrepareOptions o;
    o.programs_file = programs_file;
    o.only_if_needed = !force;
    o.force = force;

    std::atomic<uint64_t> done{0}, total{0};
    std::atomic<bool> stop{false}, finished{false};
    std::mutex mu;
    std::condition_variable cv;
    bool ok = false;
    nxrt::nvn::ShaderPrepareResult res;

    auto run_body = [&] {
        std::atomic<uint64_t> next_log{1000};
        o.progress = [&](uint64_t d, uint64_t t) -> bool {
            done.store(d, std::memory_order_relaxed);
            total.store(t, std::memory_order_relaxed);
            nxrt::diag_progress();
            uint64_t m = next_log.load(std::memory_order_relaxed);
            if ((d >= m || (t > 0 && d == t)) && next_log.compare_exchange_strong(m, d + 1000, std::memory_order_relaxed)) {
                NXLOG_I("xc2", "shader prepare: %llu / %llu programs", static_cast<unsigned long long>(d),
                        static_cast<unsigned long long>(t));
                if (!interactive) {
                    std::fprintf(stderr, "shader prepare: %llu / %llu\n", static_cast<unsigned long long>(d),
                                 static_cast<unsigned long long>(t));
                }
            }
            return !stop.load(std::memory_order_relaxed);
        };
        ok = nxrt::nvn::prepare_shaders(o, &res);
        {
            std::lock_guard<std::mutex> lk(mu);
            finished.store(true, std::memory_order_release);
        }
        cv.notify_all();
    };

    if (!interactive) {
        run_body();
    } else {
        std::thread worker(run_body);
        uint64_t shown_done = ~0ull;
        bool title_changed = false;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(5), [&] { return finished.load(std::memory_order_acquire); });
        }
        while (!finished.load(std::memory_order_acquire)) {
            nxrt::diag_progress();
            nxrt::platform::pump_events(false, 0);
            if (nxrt::platform::quit_requested()) stop.store(true, std::memory_order_relaxed);
            const uint64_t d = done.load(std::memory_order_relaxed);
            const uint64_t t = total.load(std::memory_order_relaxed);
            if (t > 0 && d != shown_done) {
                shown_done = d;
                title_changed = true;
                char buf[160];
                const int pct = static_cast<int>(d * 100 / t);
                std::snprintf(buf, sizeof buf, "%s - Preparing Shaders %d%% (%llu / %llu)", nxrt::game::info().title, pct,
                              static_cast<unsigned long long>(d), static_cast<unsigned long long>(t));
                nxrt::platform::set_window_title(buf);
            }
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(100), [&] { return finished.load(std::memory_order_acquire); });
        }
        worker.join();
        if (title_changed) nxrt::platform::set_window_title(nxrt::game::info().title);
    }

    if (cancelled) *cancelled = res.cancelled;
    if (!ok) {
        if (interactive && res.error.rfind("cannot open ", 0) == 0) {
            NXLOG_I("xc2", "shader prepare: skipped (%s)", res.error.c_str());
            return true;
        }
        NXLOG_W("xc2", "shader prepare failed: %s", res.error.c_str());
        if (!interactive) std::fprintf(stderr, "shader prepare failed: %s\n", res.error.c_str());
        return false;
    }
    if (res.already_ready) {
        NXLOG_I("xc2", "shader prepare: cache already up to date (%llu programs)",
                static_cast<unsigned long long>(res.programs));
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: already ready (%llu programs)\n",
                         static_cast<unsigned long long>(res.programs));
        }
    } else {
        NXLOG_I("xc2", "shader prepare: %s (%llu/%llu prepared, %llu parts, %.2f s)",
                res.cancelled ? "cancelled" : "done", static_cast<unsigned long long>(res.prepared),
                static_cast<unsigned long long>(res.programs), static_cast<unsigned long long>(res.parts), res.seconds);
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: %llu/%llu prepared, %llu missing, %llu failed, %llu parts in %.2f s\n",
                         static_cast<unsigned long long>(res.prepared), static_cast<unsigned long long>(res.programs),
                         static_cast<unsigned long long>(res.missing_shaders), static_cast<unsigned long long>(res.failed),
                         static_cast<unsigned long long>(res.parts), res.seconds);
        }
    }
    return !res.cancelled && res.failed == 0;
}

#ifdef XC2_RT_DLL
// The exe half (xc2_stub.cpp) carries the lifted game code and this DLL carries the runtime, so a pair from two builds
// crashes inside the guest with a break and no explanation (issue #71: a v0.2.7-10-g8105737-dirty exe beside a newer
// xc2_rt.dll). Both are compiled with the same XC2_BUILD_STAMP, so the stub can compare them exactly and refuse.
extern "C" __declspec(dllexport) const char* xc2_rt_build_stamp() { return XC2_BUILD_STAMP; }

extern "C" __declspec(dllexport) int xc2_rt_main(int argc, char **argv) {
#else
int main(int argc, char **argv) {
#endif
    std::string exefs;
    std::string link = "host";
    std::string entry_mode = "rtld";
    std::string programs_file;
    bool prepare_only = false;
    bool force_prepare = false;
    uint64_t addr_override = 0;
    const char *logp = "xc2_boot.log";
    for (int i = 1; i < argc; i++) {
        auto arg = [&](const char *n) { return !std::strcmp(argv[i], n) && i + 1 < argc; };
        if (arg("--exefs")) exefs = argv[++i];
        else if (arg("--link")) link = argv[++i];
        else if (arg("--log")) logp = argv[++i];
        else if (arg("--gfx")) ++i;   // parsed again below (window | headless)
        else if (arg("--entry")) entry_mode = argv[++i];
        else if (arg("--addr")) addr_override = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--prepare-shaders")) prepare_only = true;
        else if (!std::strcmp(argv[i], "--force-prepare")) force_prepare = true;
        else if (arg("--programs")) programs_file = argv[++i];
        else die("usage: xc2_boot --exefs DIR [--link host|rtld] [--gfx window|headless] [--prepare-shaders] [--log FILE]");
    }
    if (!prepare_only && exefs.empty()) die("--exefs is required: point it at the ExeFS you dumped from your own copy");
    if (!exefs.empty() && exefs.back() == '\\') exefs.pop_back();

    // The game boundary: the core facts plus the factory bindings above, so play mode's binding engine has something to
    // apply. Before nxrt::init reads the title facts.
    nxrt::game::set_current(&xc2_game_info());

    nxrt::InitOptions opt;
    opt.log_path = logp;
    if (!nxrt::init(opt)) die("runtime start-up failed (address-space layout)");
    // Load play settings BEFORE creating the window, Vulkan device/renderer and NVN back end (nxrt/play.h start-up order),
    // so controls.ini's HDR, low latency, keep_aspect, ASTC quality and windowed size all take effect at boot.
    nxrt::play::load();
    const nxrt::play::DisplayConfig play_disp = nxrt::play::display();
    // ---- graphics: window (default) or headless; the NVN back end replays the game's command lists on Vulkan ----
    const char* gfxmode = "window";
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--gfx") && i + 1 < argc) gfxmode = argv[++i];
    const bool headless = prepare_only || !std::strcmp(gfxmode, "headless");
    std::unique_ptr<nxrt::gfx::Device> gfx_device;
    std::unique_ptr<nxrt::gfx::Renderer> gfx_renderer;
    nxrt::nvn::install();
    bool start_borderless = false;
    bool start_exclusive = false;
    if (!headless) {
        nxrt::platform::init();
        nxrt::platform::WindowDesc wd;
        wd.title = nxrt::game::info().title;
        start_borderless = (play_disp.window_mode == "borderless");
        start_exclusive = (play_disp.window_mode == "exclusive");
        const bool start_fullscreen = start_borderless || start_exclusive;
        int win_w = static_cast<int>(nxrt::config_get_int("gfx", "window_width", 0));
        int win_h = static_cast<int>(nxrt::config_get_int("gfx", "window_height", 0));
        const char* size_src = "[gfx] window_width/height";
        if (!start_fullscreen && (win_w <= 0 || win_h <= 0) && play_disp.width >= 320 && play_disp.height >= 240) {
            win_w = play_disp.width;
            win_h = play_disp.height;
            size_src = "controls.ini";
        }
        if (start_fullscreen || win_w <= 0 || win_h <= 0) {
            win_w = ::GetSystemMetrics(SM_CXSCREEN);
            win_h = ::GetSystemMetrics(SM_CYSCREEN);
            if (win_w < 320 || win_h < 240) { win_w = 1280; win_h = 720; }   // no desktop mode to ask (session 0)
            // Cap default windowed size at 1440p preserving aspect ratio so 4K desktops stay sharp without blowing VRAM at first boot.
            if (!start_fullscreen && win_h > 1440) {
                win_w = (std::max)(320, static_cast<int>(static_cast<long long>(win_w) * 1440 / win_h));
                win_h = 1440;
            }
            size_src = "auto display";
        }
        wd.width = win_w;
        wd.height = win_h;
        g_boot_win_w = win_w;
        g_boot_win_h = win_h;
        NXLOG_I("boot", "window %dx%d (%s, %s)", win_w, win_h, play_disp.window_mode.c_str(), size_src);
        if (!nxrt::platform::create_window(wd)) die("cannot create the window");
        // Paint the window background black immediately and apply a custom local .ico (if present) for the
        // taskbar, Alt+Tab switcher and title bar before entering fullscreen and creating the swapchain.
        if (HWND hwnd = static_cast<HWND>(nxrt::platform::native_hwnd())) {
            ::SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(::GetStockObject(BLACK_BRUSH)));
            const int big_cx = ::GetSystemMetrics(SM_CXICON);
            const int big_cy = ::GetSystemMetrics(SM_CYICON);
            const int sm_cx = ::GetSystemMetrics(SM_CXSMICON);
            const int sm_cy = ::GetSystemMetrics(SM_CYSMICON);
            HINSTANCE hInst = ::GetModuleHandleW(nullptr);
            HICON hBig = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, big_cx, big_cy, LR_DEFAULTCOLOR));
            HICON hSm = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, sm_cx, sm_cy, LR_DEFAULTCOLOR));
            std::string icon_src = (hBig || hSm) ? "embedded PE resource #1" : "";
            if (!hBig && !hSm) {
                static const char* kIconNames[] = {"xc2_icon.ico", "mythra_ns2_301.ico", "mythra_icon.ico"};
                char exe_path[MAX_PATH] = {};
                std::string exe_dir;
                if (::GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
                    exe_dir = exe_path;
                    const size_t sl = exe_dir.find_last_of("\\/");
                    if (sl != std::string::npos) exe_dir.resize(sl + 1);
                    else exe_dir.clear();
                }
                for (const char* nm : kIconNames) {
                    if (file_exists(nm)) { icon_src = nm; break; }
                    if (!exe_dir.empty() && file_exists(exe_dir + nm)) { icon_src = exe_dir + nm; break; }
                }
                if (!icon_src.empty()) {
                    hBig = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, big_cx, big_cy, LR_LOADFROMFILE));
                    hSm = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, sm_cx, sm_cy, LR_LOADFROMFILE));
                }
            }
            if (hBig) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
                ::SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hBig));
            }
            if (hSm) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
                ::SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSm));
            }
            if (!icon_src.empty()) {
                NXLOG_I("boot", "window icon loaded from %s", icon_src.c_str());
            }
            if (HDC hdc = ::GetDC(hwnd)) {
                RECT rc{};
                ::GetClientRect(hwnd, &rc);
                ::FillRect(hdc, &rc, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
                ::ReleaseDC(hwnd, hdc);
            }
        }
    } else {
        const int hw = static_cast<int>(nxrt::config_get_int("gfx", "window_width", 0));
        const int hh = static_cast<int>(nxrt::config_get_int("gfx", "window_height", 0));
        if (hw >= 1280 && hh >= 720) {
            g_boot_win_w = hw;
            g_boot_win_h = hh;
        }
    }
    {
        std::string err;
        nxrt::gfx::DeviceDesc dd;
        dd.headless = headless ? 1 : 0;
        gfx_device = nxrt::gfx::Device::create(dd, &err);
        if (!gfx_device) die("graphics device: %s", err.c_str());
        nxrt::gfx::RendererDesc rd;
        rd.headless_width = 1280; rd.headless_height = 720;
        gfx_renderer = nxrt::gfx::Renderer::create(*gfx_device, rd, &err);
        if (!gfx_renderer) die("renderer: %s", err.c_str());
        // Enter borderless/exclusive fullscreen only after the Vulkan device and initial swapchain exist so Windows
        // display/driver hooks cannot deadlock on an un-pumped borderless HWND before Vulkan enumeration (issue #18).
        if (!headless) {
            if (start_borderless) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Borderless);
            else if (start_exclusive) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Exclusive);
        }
        g_renderer = gfx_renderer.get();   // the F12 hotkey writes the next presented frame through it
        // Use play mode's shared FrameLimiter so the F1 overlay, corner FPS counter, present-mode switches and
        // arm_frame_rate all observe the same presented frames.
        nxrt::FrameLimiter *frame_limiter = nxrt::play::limiter();
        g_frame_limiter = frame_limiter;
        const Xc2RenderIntent ri = resolve_xc2_render_intent();
        if (ri.mode > 0 && !nxrt::config_has("gfx", "render_scale") && !nxrt::config_has("gfx", "output_scale")) {
            nxrt::gfx::tuning().game_handles_render_quality.store(true, std::memory_order_relaxed);
        }
        nxrt::nvn::BackendDesc bd;
        bd.device = gfx_device.get();
        bd.renderer = gfx_renderer.get();
        bd.limiter = frame_limiter;
        bd.keep_aspect = play_disp.keep_aspect;
        if (!nxrt::nvn::install_backend(bd)) die("NVN back end failed to start (see the log)");
        if (prepare_only) {
            const bool ok = run_shader_prepare(false, force_prepare, programs_file);
            nxrt::nvn::shutdown_backend();
            gfx_renderer.reset();
            gfx_device.reset();
            nxrt::shutdown();
            return ok ? 0 : 1;
        }
        if (!headless && nxrt::config_get_bool("nvn", "auto_prepare", true)) {
            bool prep_cancelled = false;
            run_shader_prepare(true, force_prepare, programs_file, &prep_cancelled);
            if (prep_cancelled || nxrt::platform::quit_requested()) {
                nxrt::nvn::shutdown_backend();
                gfx_renderer.reset();
                gfx_device.reset();
                if (!headless) nxrt::platform::shutdown();
                nxrt::shutdown();
                return 0;
            }
        }
        nxrt::play::StartOptions po;
        po.device = gfx_device.get();
        po.renderer = gfx_renderer.get();
        po.window = !headless;
        po.overlay = !headless;
        po.external_frame_boundary = nxrt::config_get_bool("xc2", "frame_boundary", true);
        nxrt::play::start(po);
        if (!headless) {
            xc2::nav::init(kMainBase);
            xc2::prompts::set_main_base(kMainBase);
            xc2::voice::init(kMainBase);
            nxrt::play::set_hud_callback([](const nxrt::gfx::HudCanvas& c) {
                xc2::nav::draw(c);
                xc2::voice::draw(c);
                xc2::party::draw_overlay(c);
                xc2::prompts::tick();
            });
            nxrt::play::set_picker(xc2::nav::make_picker_callbacks());
            nxrt::play::set_live_resolution_query(xc2_live_res_query);
            nxrt::play::set_live_resolution_callback(xc2_live_res_apply);
        }
    }
    // Input: the hid service reads this source every 5 ms. It is live (keyboard + first gamepad, see LiveInput above)
    // and carries the scripted XC2_PRESS presses on top, so a run can be driven by a script, by a human, or both.
    // Must be set after play::start, which installs its own source.
    auto input_src = std::make_shared<LiveInput>();
    {
        nxrt::hid::InputSnapshot snap{};
        snap.npad[0].connected = true;
        snap.npad[0].style = nxrt::hid::NpadStyle::FullKey;
        snap.npad[9].connected = true;                     // handheld slot: keep it a valid pad too
        snap.npad[9].style = nxrt::hid::NpadStyle::Handheld;
        input_src->set(snap);
        route::g_route_t0 = std::chrono::steady_clock::now();   // the origin XC2_ROUTE_OUT and XC2_ROUTE share
        nxrt::hid::set_input_source(input_src);
        std::fprintf(stderr,
                     "input: live keyboard/gamepad on (WASD or arrows = move, IJKL = camera, Space/Enter = A, "
                     "Backspace/Esc = B, U = X, O = Y, Q = L, E = R, 1/2 = ZL/ZR, Tab or + = PLUS, - = MINUS, "
                     "Shift/Ctrl = stick clicks, F12 = screenshot into shots_manual\\\\); XC2_NO_INPUT=1 turns it off\n");
    }
    if (const char* press = std::getenv("XC2_PRESS")) {
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;   // presses land in the live source too
        std::thread([src, spec = std::string(press)] {
            // A button press at <t> is held 120 ms. A stick deflection (RSU/RSD/RSL/RSR/LSU/...) takes "<t>+<seconds>": held that
            // long and then centred. Without a window focus nothing can be driven by the keyboard, so this is how a run tilts the
            // camera on its own (a bug that only shows at a camera angle has to be reproducible in a scripted run).
            struct Ev { uint64_t at_ms; uint64_t btn; int stick; int32_t x, y; double hold_ms; };
            std::vector<Ev> evs;
            size_t i = 0;
            while (i < spec.size()) {
                size_t j = spec.find_first_of(",; ", i);
                if (j == std::string::npos) j = spec.size();
                std::string item = spec.substr(i, j - i);
                i = j + 1;
                if (item.empty()) continue;
                const size_t at = item.find_first_of("@#");
                if (at == std::string::npos) continue;
                const std::string name = item.substr(0, at);
                const double when = std::atof(item.c_str() + at + 1);
                double hold = 0.12;
                if (const size_t plus = item.find('+', at); plus != std::string::npos) hold = std::atof(item.c_str() + plus + 1);
                const uint64_t ms = static_cast<uint64_t>(when * (item[at] == '@' ? 1000.0 : 16.0));
                uint64_t bit = ~0ull;
                int stick = -1;
                int32_t sx = 0, sy = 0;
                if (name == "RSU") { stick = 1; sy = 32767; }
                else if (name == "RSD") { stick = 1; sy = -32767; }
                else if (name == "RSL") { stick = 1; sx = -32767; }
                else if (name == "RSR") { stick = 1; sx = 32767; }
                else if (name == "LSU") { stick = 0; sy = 32767; }
                else if (name == "LSD") { stick = 0; sy = -32767; }
                else if (name == "LSL") { stick = 0; sx = -32767; }
                else if (name == "LSR") { stick = 0; sx = 32767; }
                else if (name == "A") bit = nxrt::hid::btn(nxrt::hid::kBtnA);
                else if (name == "B") bit = nxrt::hid::btn(nxrt::hid::kBtnB);
                else if (name == "X") bit = nxrt::hid::btn(nxrt::hid::kBtnX);
                else if (name == "Y") bit = nxrt::hid::btn(nxrt::hid::kBtnY);
                else if (name == "PLUS") bit = nxrt::hid::btn(nxrt::hid::kBtnPlus);
                else if (name == "MINUS") bit = nxrt::hid::btn(nxrt::hid::kBtnMinus);
                else if (name == "L") bit = nxrt::hid::btn(nxrt::hid::kBtnL);
                else if (name == "R") bit = nxrt::hid::btn(nxrt::hid::kBtnR);
                else if (name == "ZL") bit = nxrt::hid::btn(nxrt::hid::kBtnZL);
                else if (name == "ZR") bit = nxrt::hid::btn(nxrt::hid::kBtnZR);
                else if (name == "DPD") bit = nxrt::hid::btn(nxrt::hid::kBtnDown);
                else if (name == "DPU") bit = nxrt::hid::btn(nxrt::hid::kBtnUp);
                else if (name == "DPL") bit = nxrt::hid::btn(nxrt::hid::kBtnLeft);
                else if (name == "DPR") bit = nxrt::hid::btn(nxrt::hid::kBtnRight);
                if (bit != ~0ull) evs.push_back({ms, bit, -1, 0, 0, hold * 1000.0});
                else if (stick >= 0) evs.push_back({ms, 0, stick, sx, sy, hold * 1000.0});
            }
            std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.at_ms < b.at_ms; });
            const auto start = std::chrono::steady_clock::now();
            for (const Ev& e : evs) {
                std::this_thread::sleep_until(start + std::chrono::milliseconds(e.at_ms));
                if (e.stick < 0) {
                    src->press(0, e.btn);
                    std::this_thread::sleep_for(std::chrono::milliseconds(120));
                    src->release(0, e.btn);
                    std::fprintf(stderr, "input: pressed button 0x%llx at %llu ms\n", (unsigned long long)e.btn,
                                 (unsigned long long)e.at_ms);
                } else {
                    src->stick(0, e.stick == 1, e.x, e.y);
                    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(e.hold_ms)));
                    src->stick(0, e.stick == 1, 0, 0);
                    std::fprintf(stderr, "input: %s stick (%d,%d) held %.0f ms at %llu ms\n", e.stick == 1 ? "right" : "left",
                                 e.x, e.y, e.hold_ms, (unsigned long long)e.at_ms);
                }
            }
        }).detach();
        std::fprintf(stderr, "scripted input armed: %s\n", press);
    }
    if (const char *route = std::getenv("XC2_ROUTE")) {   // a recorded run replayed (tools/run/route.ps1)
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;
        route_start(src, route);
    }
    nxrt::config_set("boot", "link", link.c_str());
    // The guest rtld relocates the images itself; when we skip it (host link + direct entry) the host's relocation must stay.
    nxrt::config_set("boot", "guest_relinks", (link == "host" && entry_mode == "rtld" && !addr_override) ? "1" : "0");
    nxrt::config_set("process", "program_id", "0x0100E95004038000");
    // The "Switch 2 Edition" runs the Switch 1 graphics stack (NVN 3.5.0, Maxwell shaders), so its GPU memory
    // keeps Tegra X1 GOB order: with the Switch 2 order every block-linear texture is scrambled (the 16^3 colour
    // LUT came out green and turned the whole scene cyan - HANDOVER section 15).
    nxrt::config_set("nvn", "gob_switch1", "1");
    // Pacing. The game steps its logic 30 times a second but presents as fast as the host runs (48.9 fps here), so an animated layer
    // (the cloud sea) is sampled at 30 Hz and shown at 48.9 Hz: the cadence never divides, and the eye reads that as judder. The
    // console paces such a title by its present interval; XC2 never asks for one, so [nvn] present_interval_hz supplies the rate and
    // the frame limiter (above) holds it. NXRT_NVN_PRESENT_INTERVAL_HZ=0 turns pacing off, =60 asks for 60.
    if (!nxrt::config_has("nvn", "present_interval_hz")) nxrt::config_set("nvn", "present_interval_hz", "30");
    nxrt::config_set("system", "language", "AmericanEnglish");   // Monolith dev_setting refuses the zh-Hans the host reports
    // The game's own languages (an older launch.env listed American English, which crashes the Event Theater); env wins over config_set.
    _putenv_s("NXRT_TITLE_SUPPORTED_LANGUAGES", "Japanese,BritishEnglish,French,German,Italian,Spanish,Chinese,Taiwanese,Korean,SimplifiedChinese,TraditionalChinese");
    nxrt::config_set("system", "region", "USA");
    // F11 (see LiveInput) traces the next frame; with this default the trace also writes every sampled texture's prepared
    // bytes next to the render target dumps (texdump_f11\t<id>.bin/.txt/.raw), so a hands-on bug report carries its own
    // textures. NXRT_NVN_TRACE_DUMP_TEX overrides the folder; "off" / "-" / an empty value turns the texture dump off (a multi-frame
    // trace would otherwise write tens of thousands of images).
    if (const char *dump_env = std::getenv("NXRT_NVN_TRACE_DUMP_TEX")) {
        const bool off = !*dump_env || !std::strcmp(dump_env, "off") || !std::strcmp(dump_env, "-");
        if (off) nxrt::config_set("nvn", "trace_dump_tex", "");
    } else {
        nxrt::config_set("nvn", "trace_dump_tex", "texdump_f11");
    }

    // 1+2. map and register
    for (const ModEntry &g : module_table()) {
        const std::string path = exefs + "\\" + g.file;
        if (!file_exists(path)) die("module file not found: %s", path.c_str());
        nxrt::LoadOptions lo;
        lo.name = g.file;
        lo.base = g.nx->base;
        std::string err;
        nxrt::Module *m = nxrt::module_load_nso_file(path.c_str(), lo, &err);
        if (!m) die("cannot load %s: %s", path.c_str(), err.c_str());
        if (m->base() != g.nx->base) die("module %s mapped at 0x%llx, lifted for 0x%llx", g.file,
                                         static_cast<unsigned long long>(m->base()), static_cast<unsigned long long>(g.nx->base));
        const nxrt::RegResult r = nxrt::nxmodule_register(m, g.nx, *g.abi);
        if (!r.ok()) die("lifted module %s refused: %s", g.file, r.message.c_str());
        NXLOG_I("boot", "module %s at 0x%llx", g.file, static_cast<unsigned long long>(m->base()));
    }

    // In the DLL build the lifted modules come from the exe, so ask the table rather than naming nxmod_*.
    const auto module_base = [&](const char *name) -> uint64_t {
        for (const ModEntry &g : module_table())
            if (!std::strcmp(g.file, name)) return g.nx->base;
        die("the module table handed to the runtime has no %s", name);
    };
    const uint64_t main_base = module_base("main");
    g_main_base = main_base;
    g_sdk_base = module_base("sdk");
    g_rtld_base = module_base("rtld");

    // Model-spawn probe (XC2_MODEL_PROBE=1): "did the engine ever create this model?", logged with its arguments. Works
    // without a re-lift: both site addresses are already in build\sites-main.txt (HANDOVER 19.9, step P3).
    if (std::getenv("XC2_MODEL_PROBE")) arm_model_probe(main_base);
    arm_frame_rate(main_base);
    arm_native_res(main_base);
    xc2::party::arm_301(main_base);
    xc2::wardrobe::arm_301(main_base);
    xc2::gfx_enhance::arm_301(main_base);
    arm_qte_ring_smooth(main_base);
    // XC2_BUMP_MENU_RESOURCE=<bytes>: raise the compiled-in MenuResource budget (HANDOVER 84, DIAGNOSTIC). The 3.0.0 content
    // needs more than the 76,800 KB this build was built with, and the 64 region budgets use only 5,440 MiB of the 10,642 MiB
    // heap, so there is ~5.1 GiB of slack. The midhook sits on the bl that creates the region: x1 is the size.
    if (const char* v = std::getenv("XC2_BUMP_MENU_RESOURCE")) {
        const uint64_t bytes = std::strtoull(v, nullptr, 0);
        if (bytes) {
            nxrt::hook_add_mid(main_base + 0x6fa790, [](Ctx* c, uint64_t, void* u) -> int {
                static bool logged = false;
                const uint64_t want = reinterpret_cast<uint64_t>(u);
                if (!logged) {
                    logged = true;
                    NXLOG_W("dbg", "MenuResource budget 0x%llx -> 0x%llx (diagnostic, XC2_BUMP_MENU_RESOURCE)",
                            static_cast<unsigned long long>(c->x[1]), static_cast<unsigned long long>(want));
                }
                c->x[1] = want;
                return 0;
            }, reinterpret_cast<void*>(bytes));
        }
    }
    arm_delta_scan(main_base);
    arm_period_probe(main_base);
    arm_frame_boundary(main_base);
    arm_obj_scan(main_base);
    arm_ns1_probe(main_base);
    arm_ns2_mem_probe(main_base);

    // Bring-up probe (XC2_TRACE_LAUNCHER=1): which apps::FrameworkLauncher work function runs each frame. The engine draws a
    // frame with no geometry; this tells a standby (waiting for the applet/user) apart from a scene that failed to build.
    // An entry hook only fires where the lifter emitted nx_hook_entry, so these addresses must also be in build\sites-main.txt
    // (`entryhook 7100000658` ...) and main re-lifted; until then every counter stays 0.
    // Addresses are main-relative (tools/analysis/symat.py resolves them from .dynsym; the old
    // work/symresolve.py is archived under work/_archive/tools-20261112/ and needs lz4).
    if (std::getenv("XC2_TRACE_LAUNCHER")) {
        struct Site { const char* name; uint64_t off; unsigned* n; };
        static Site sites[] = {
            {"FW::update", 0x658, new unsigned(0)},          {"Scn::createMdl", 0x7409ac, new unsigned(0)},
            {"MT::update", 0x7570d4, new unsigned(0)},       {"MT::tail", 0x75731c, new unsigned(0)},
            {"MT::sleep", 0x756ef4, new unsigned(0)},        {"MT::switchThread", 0x756728, new unsigned(0)},
            {"MT::switchMain", 0x756720, new unsigned(0)},   {"MT::setupThread", 0x7564cc, new unsigned(0)},
            {"TLapp::initialize", 0x142c50, new unsigned(0)}, {"TLapp::update", 0x142cf0, new unsigned(0)},
            {"TLapp::execute", 0x1427b8, new unsigned(0)},   {"TLapp::nowLoading", 0x1420a0, new unsigned(0)},
            {"TLmain::create", 0x142f44, new unsigned(0)},   {"TLmain::update", 0x1439f4, new unsigned(0)},
            {"App::wkRender", 0x1fc4, new unsigned(0)},      {"App::wkUpdate", 0x1fc0, new unsigned(0)},
        };
        for (Site& s : sites) {
            nxrt::hook_add_entry(main_base + s.off, [](Ctx*, uint64_t, void* user) -> int {
                ++*static_cast<unsigned*>(user);
                return 0;
            }, s.n);
        }
        // ml::MicroThread::update(MLTHG*): which groups the frame loop actually pumps. The build microthread sleeps in a
        // group; a group that is never updated parks every microthread in it for good.
        static uint64_t g_groups[8] = {};
        static int g_group_n = 0;
        static uint64_t g_mt_this = 0, g_mt_group = 0;
        nxrt::hook_add_entry(main_base + 0x7570d4, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t g = c->x[1];
            g_mt_this = c->x[0];
            g_mt_group = g;
            for (int i = 0; i < g_group_n; i++)
                if (g_groups[i] == g) return 0;
            if (g_group_n < 8) g_groups[g_group_n++] = g;
            return 0;
        });
        // ml::MicroThread::createHandle(MLTHG*, unsigned int): the groups microthreads are actually created in.
        static uint64_t g_handles[8] = {};
        static int g_handle_n = 0;
        nxrt::hook_add_entry(main_base + 0x756908, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t g = c->x[0];
            for (int i = 0; i < g_handle_n; i++)
                if (g_handles[i] == g) return 0;
            if (g_handle_n < 8) g_handles[g_handle_n++] = g;
            return 0;
        });
        // Was the sleeping microthread ever released (removed from its group) or destroyed?
        static unsigned g_rel = 0, g_dst = 0;
        nxrt::hook_add_entry(main_base + 0x756bdc, [](Ctx*, uint64_t, void*) -> int { ++g_rel; return 0; });
        nxrt::hook_add_entry(main_base + 0x756614, [](Ctx*, uint64_t, void*) -> int { ++g_dst; return 0; });
        // XC2_TRACE_MEMMGR=1: log the big requests into mtl::MemManager (HANDOVER 80/81). pkg7 dies because
        // FileHandleTh::setReadBuffer asks a 320 KB region for up to 1.79 MB, so the interesting datum is which ALLOC_HANDLE
        // (which named region) the request goes to and how big it is. mtl::MemManager::allocate(ALLOC_HANDLE handle, size,
        // align, bool, name, line): x0 points at the handle word, x1 = size, x2 = align.
        if (std::getenv("XC2_TRACE_MEMMGR")) {
            nxrt::hook_add_entry(main_base + 0x781798, [](Ctx* c, uint64_t, void*) -> int {
                static std::atomic<int> n{0};
                const uint64_t hp = c->x[0];
                const uint64_t size = c->x[1], align = c->x[2];
                const bool okp = hp > 0x7000000000ull && hp < 0x8000000000ull;
                const uint32_t id = okp ? *reinterpret_cast<const uint32_t*>(hp) : 0u;
                if (size >= 0x100000 && n.fetch_add(1) < 2000)   // >= 1 MiB: the 512 KiB read buffers would drown it
                    NXLOG_I("dbg", "mtl::MemManager::allocate(handle %u, size 0x%llx = %llu KB, align 0x%llx, from 0x%llx)", id,
                            static_cast<unsigned long long>(size), static_cast<unsigned long long>(size >> 10),
                            static_cast<unsigned long long>(align), static_cast<unsigned long long>(c->x[30] & 0xffffffffffULL));
                return 0;
            });
            // Every region the game creates, with its name: mtl::MemManager::create(void*/HANDLE, size, char const* name, bool)
            // keeps the size in x1 and the name in x2, so base and pkg7 can be compared region by region.
            for (uint64_t a : {main_base + 0x77fc6c, main_base + 0x77ff84}) {
                nxrt::hook_add_entry(a, [](Ctx* c, uint64_t, void*) -> int {
                    const uint64_t size = c->x[1];
                    const uint64_t np = c->x[2];
                    const char* nm = (np > 0x7000000000ull && np < 0x8000000000ull) ? reinterpret_cast<const char*>(np) : "?";
                    NXLOG_I("dbg", "mtl::MemManager::create(%s) size 0x%llx = %llu KB  from 0x%llx", nm, static_cast<unsigned long long>(size),
                            static_cast<unsigned long long>(size >> 10), static_cast<unsigned long long>(c->x[30] & 0xffffffffffULL));
                    return 0;
                });
            }
        }
        // NXRT_DEBUG_ENTRY=0x71002a0000[,0x...]: log the arguments of the first calls of those entry-hooked functions.
        // Used to see what the resource manager is asked for (HANDOVER 77: pkg7 asserts on a table index of 526).
        if (const char* list = std::getenv("NXRT_DEBUG_ENTRY")) {
            for (const char* p = list; *p;) {
                char* end = nullptr;
                const unsigned long long a = std::strtoull(p, &end, 0);
                if (end == p) break;
                p = (*end == ',') ? end + 1 : end;
                if (!a) continue;
                nxrt::hook_add_entry(a, [](Ctx* c, uint64_t addr, void*) -> int {
                    static std::atomic<int> n{0};
                    if (n.fetch_add(1) < 64)
                        NXLOG_I("dbg", "entry f_%llx: x0=%llx x1=%llx x2=%llx x3=%llx lr=%llx", static_cast<unsigned long long>(addr & 0xffffffffffULL),
                                static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(c->x[1]),
                                static_cast<unsigned long long>(c->x[2]), static_cast<unsigned long long>(c->x[3]),
                                static_cast<unsigned long long>(c->x[30]));
                    return 0;
                });
            }
        }
        // XC2_SKIP_MT_SLEEP=1: make ml::MicroThread::sleep a no-op. Experiment only: if the launcher's build thread then
        // reaches the applet, the microthread scheduler is the blocker; it does not prove the rest of the boot is right.
        if (std::getenv("XC2_SKIP_MT_SLEEP")) {
            nxrt::hook_add_entry(main_base + 0x756ef4, [](Ctx* c, uint64_t, void*) -> int {
                c->x[0] = 0;
                return 1;   // handled: the lifted function returns at once
            });
            std::fprintf(stderr, "microthread sleep bypassed (XC2_SKIP_MT_SLEEP)\n");
        }
        // switchThread: after the "current fiber" call (x0 = its result, x19 = the target fiber) and at the bail target.
        static unsigned g_sw_bail = 0;
        static uint64_t g_sw_curfib = 0, g_sw_tgt = 0;
        nxrt::hook_add_mid(main_base + 0x75680c, [](Ctx* c, uint64_t, void*) -> int {
            g_sw_curfib = c->x[0];
            g_sw_tgt = c->x[19];
            return 0;
        });
        nxrt::hook_add_mid(main_base + 0x756824, [](Ctx*, uint64_t, void*) -> int { ++g_sw_bail; return 0; });
        // ml::MicroThreadNx::switchThread(MTHREAD* cur, MTHREAD* next): what update() picked. x1 = cur, x2 = next.
        static uint64_t g_sw_last = 0, g_sw_cur = 0;
        static unsigned g_sw_n = 0;
        nxrt::hook_add_entry(main_base + 0x756728, [](Ctx* c, uint64_t, void*) -> int {
            g_sw_cur = c->x[1];
            g_sw_last = c->x[2];
            ++g_sw_n;
            return 0;
        });
        // ml::MicroThreadNx::setupThread(MTHREAD*, entry): x1 is the MTHREAD the launcher's build thread lives in.
        // Watching its fields over time tells whether the sleep counter ever expires and whether the state changes.
        static uint64_t g_mt = 0;
        nxrt::hook_add_entry(main_base + 0x7564cc, [](Ctx* c, uint64_t, void*) -> int {
            if (!g_mt) g_mt = c->x[1];
            return 0;
        });
        // ml::MicroThread::createThread(MLTHG* group, entry, arg): the group the launcher's build thread is created in.
        static uint64_t g_cthreads[8] = {};
        static int g_cthread_n = 0;
        nxrt::hook_add_entry(main_base + 0x75749c, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t g = c->x[1];   // member function: x0 = this (the manager), x1 = the MLTHG* group
            for (int i = 0; i < g_cthread_n; i++)
                if (g_cthreads[i] == g) return 0;
            if (g_cthread_n < 8) g_cthreads[g_cthread_n++] = g;
            return 0;
        });
        // midhook inside ml::MicroThread::update (update+0x128, site `midhook 71007571fc`): x27 = the MTHREAD under
        // test, [x27+0x28] = sleep frames left, [sp+12] = elapsed time. Shows why a sleeping microthread is not picked.
        nxrt::hook_add_mid(main_base + 0x7571fc, [](Ctx* c, uint64_t, void*) -> int {
            static int n = 0;
            if (n++ < 40) {
                const uint64_t mt = c->x[27];
                const bool ok = mt > 0x7000000000ull && mt < 0x8000000000ull;
                const uint32_t frames = ok ? *reinterpret_cast<uint32_t*>(mt + 0x28) : 0;
                const float elapsed = *reinterpret_cast<float*>(c->x[31] + 12);
                std::fprintf(stderr, "mt scan #%d: mt=0x%llx frames=%u elapsed=%.6f\n", n, (unsigned long long)mt, frames,
                             static_cast<double>(elapsed));
            }
            return 0;
        });
        std::fprintf(stderr, "launcher probe armed (%zu sites)\n", sizeof(sites) / sizeof(sites[0]));
        std::thread([sites = &sites] {
            for (int t = 1; t <= 60; t++) {
                Sleep(1000);
                std::fprintf(stderr, "launcher probe t=%ds:", t);
                for (auto& s : *sites) std::fprintf(stderr, " %s=%u", s.name, *s.n);
                std::fprintf(stderr, "\n");
                if (t == 8 || t == 16) {   // where every guest fiber is suspended (LR = the guest address it resumes at)
                    std::fprintf(stderr, "group probe: %d distinct MicroThread::update group(s):", g_group_n);
                    for (int i = 0; i < g_group_n; i++) std::fprintf(stderr, " 0x%llx", (unsigned long long)g_groups[i]);
                    std::fprintf(stderr, "\n");
                    // The gate update() checks before it scans for a ready microthread: [head+8] (0 = no scan at all).
                    if (g_mt_this > 0x7000000000ull && g_mt_this < 0x8000000000ull && g_mt_group < 8) {
                        const uint64_t head = *reinterpret_cast<uint64_t*>(g_mt_this + g_mt_group * 8 + 8);
                        std::fprintf(stderr, "group probe: this=0x%llx group=%llu head=0x%llx",
                                     (unsigned long long)g_mt_this, (unsigned long long)g_mt_group, (unsigned long long)head);
                        if (head > 0x7000000000ull && head < 0x8000000000ull)
                            std::fprintf(stderr, " [head+8]=%u [head+537]=%u",
                                         *reinterpret_cast<uint32_t*>(head + 8), *reinterpret_cast<uint8_t*>(head + 537));
                        std::fprintf(stderr, "\n");
                    }
                    std::fprintf(stderr, "group probe: createHandle groups:");
                    for (int i = 0; i < g_handle_n; i++) std::fprintf(stderr, " 0x%llx", (unsigned long long)g_handles[i]);
                    std::fprintf(stderr, " | releaseThread=%u destroyThread=%u", g_rel, g_dst);
                    std::fprintf(stderr, " | createThread groups:");
                    for (int i = 0; i < g_cthread_n; i++) std::fprintf(stderr, " 0x%llx", (unsigned long long)g_cthreads[i]);
                    if (g_mt > 0x7000000000ull && g_mt < 0x8000000000ull) {
                        std::fprintf(stderr, " | mt=0x%llx state=%u sleep=%u bool=%u stamp=%llx [0x38]=%llx",
                                     (unsigned long long)g_mt, *reinterpret_cast<uint32_t*>(g_mt),
                                     *reinterpret_cast<uint32_t*>(g_mt + 0x28), *reinterpret_cast<uint8_t*>(g_mt + 0x2d),
                                     (unsigned long long)*reinterpret_cast<uint64_t*>(g_mt + 0x20),
                                     (unsigned long long)*reinterpret_cast<uint64_t*>(g_mt + 0x38));
                        std::fprintf(stderr, " fiber=[mt+0x10]=0x%llx", (unsigned long long)*reinterpret_cast<uint64_t*>(g_mt + 0x10));
                        const uint64_t fib = *reinterpret_cast<uint64_t*>(g_mt + 0x10);
                        if (fib > 0x7000000000ull && fib < 0x8000000000ull)
                            std::fprintf(stderr, " [fiber+0x60]=%u [fiber+0x64]=%u", *reinterpret_cast<uint32_t*>(fib + 0x60),
                                         *reinterpret_cast<uint32_t*>(fib + 0x64));
                    }
                    if (g_mt_this > 0x7000000000ull && g_mt_this < 0x8000000000ull) {
                        const uint64_t cur = *reinterpret_cast<uint64_t*>(g_mt_this + 704);   // current group head
                        std::fprintf(stderr, " | cur_group=0x%llx", (unsigned long long)cur);
                        std::fprintf(stderr, " | switchThread n=%u cur=0x%llx next=0x%llx", g_sw_n, (unsigned long long)g_sw_cur,
                                     (unsigned long long)g_sw_last);
                        std::fprintf(stderr, " tgt=0x%llx curfib=0x%llx bail=%u", (unsigned long long)g_sw_tgt,
                                     (unsigned long long)g_sw_curfib, g_sw_bail);
                        if (cur > 0x7000000000ull && cur < 0x8000000000ull)
                            std::fprintf(stderr, " next=[cur+1648]=0x%llx", (unsigned long long)*reinterpret_cast<uint64_t*>(cur + 1648));
                        const uint64_t vt = *reinterpret_cast<uint64_t*>(g_mt_this);
                        std::fprintf(stderr, " | manager vtable=0x%llx slots:", (unsigned long long)vt);
                        for (int i = 0; i < 6; i++)
                            std::fprintf(stderr, " [%d]=0x%llx", i, (unsigned long long)*reinterpret_cast<uint64_t*>(vt + i * 8));
                    }
                    if (g_mt_this > 0x7000000000ull && g_mt_this < 0x8000000000ull) {
                        std::fprintf(stderr, " | manager[+8..+32]:");
                        for (int i = 0; i < 4; i++)
                            std::fprintf(stderr, " 0x%llx", (unsigned long long)*reinterpret_cast<uint64_t*>(g_mt_this + 8 + i * 8));
                        std::fprintf(stderr, "\n");
                        for (int i = 0; i < 2; i++) {   // both groups: the run queue and its count
                            const uint64_t h = *reinterpret_cast<uint64_t*>(g_mt_this + 8 + i * 8);
                            if (h < 0x7000000000ull || h >= 0x8000000000ull) continue;
                            std::fprintf(stderr, "group probe:   group %d head=0x%llx [+8]=%u [+537]=%u [+528]=0x%llx",
                                         i, (unsigned long long)h, *reinterpret_cast<uint32_t*>(h + 8),
                                         *reinterpret_cast<uint8_t*>(h + 537), (unsigned long long)*reinterpret_cast<uint64_t*>(h + 528));
                            const uint64_t first = *reinterpret_cast<uint64_t*>(h + 528);
                            if (first > 0x7000000000ull && first < 0x8000000000ull)
                                std::fprintf(stderr, " first->[+0x28]=%u", *reinterpret_cast<uint32_t*>(first + 0x28));
                            std::fprintf(stderr, "\n");
                        }
                    }
                    nxrt::fiber_dump([](void*, uint64_t guest, uint64_t fn, uint64_t lr, uint64_t sp, int state) {
                        std::fprintf(stderr, "fiber probe: fiber 0x%llx entry 0x%llx state %d resume 0x%llx sp 0x%llx\n",
                                     (unsigned long long)guest, (unsigned long long)fn, state,
                                     (unsigned long long)lr, (unsigned long long)sp);
                    }, nullptr);
                }
            }
        }).detach();
    }

    // Debug: log the arguments of Monolith's allocator (the site is compiled in by --sites build\sites-main.txt).
    nxrt::hook_add_entry(g_sdk_base + 0x8f514, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "heap impl: SetHeapSize(out=0x%llx size=0x%llx)\n", (unsigned long long)c->x[1], (unsigned long long)c->x[2]);
        return 0;
    });
    nxrt::hook_add_mid(g_sdk_base + 0x8f52c, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "heap impl: svcSetHeapSize result=0x%x\n", static_cast<uint32_t>(c->x[0]));
        return 0;
    });    nxrt::hook_add_entry(g_sdk_base + 0x8e514, [](Ctx*, uint64_t, void*) -> int {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_sdk_base + 0x92ccf0)) = g_main_handle;
        std::fprintf(stderr, "boot: boot-parameter hook wrote g_OsBootParamter[0] = 0x%x\\n", g_main_handle);
        return 0;
    });
    // XC2_301_BOOTPARAM=1 (HANDOVER 89): the retail 3.0.1 sdk keeps the main thread's handle in a boot parameter block. Its
    // thread manager ctor (sdk+0x170030, an entry site in build\sites-sdk.txt) reads *(*(sdk+0xe75408)) as that handle, and the
    // block's first word is 0 on our loader path, so every handle comparison degenerates: GetThreadPriority(0)/GetThreadId(0)
    // fail, and once 0 is answered with the calling thread,
    // nn::os::detail::InternalCriticalSectionImplByHorizon::IsLockedByCurrentThread() says "locked by me" and
    // nn::diag::detail::AbortImpl runs (measured: the abort predicate resolves through import slot 0xe7cba0). Writing the handle
    // main_thread_adopt gave the main thread into the block before the ctor reads it makes both correct.
    if (std::getenv("XC2_301_BOOTPARAM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x170030, [](Ctx*, uint64_t, void*) -> int {
            const uint64_t pptr = g_sdk_base + 0xe75408;
            uint64_t block = 0;
            if (nxrt::mem::is_mapped(pptr, 8))
                std::memcpy(&block, reinterpret_cast<const void*>(static_cast<uintptr_t>(pptr)), 8);
            if (block && nxrt::mem::is_mapped(block, 4)) {
                std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(block)), &g_main_handle, 4);
                static std::atomic<int> n{0};
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "3.0.1 boot parameter block 0x%llx: main thread handle 0x%x written",
                            static_cast<unsigned long long>(block), g_main_handle);
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "3.0.1 boot parameter hook armed at sdk+0x170030 (XC2_301_BOOTPARAM)");
    }
    // XC2_301_VAMM=1 (HANDOVER 90): the retail sdk's virtual address memory manager is enabled (GetInfo(16)
    // SystemResourceSize is non-zero), but nothing in this ExeFS calls nn::os::detail::VammManager::InitializeIfEnabled: it is
    // exported for other modules and no module here imports it, so VammManager::AllocateAddressRegion (sdk+0x16dcc0) reads the
    // address-space allocator at manager+0x40 == null and the game ends up memsetting the null region it got back (host AV).
    // Call the initializer once, right before the first AllocateAddressRegion, with the manager that call was handed - what
    // nn::os::Initialize does on the console. The whole register context is put back afterwards.
    if (std::getenv("XC2_301_VAMM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x16dcc0, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t mgr = c->x[0];
            uint64_t inited = 0;
            if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                std::memcpy(&inited, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
            {
                static std::atomic<int> n{0};
                if (n.fetch_add(1) < 4)
                    NXLOG_I("boot", "VammManager::AllocateAddressRegion(mgr 0x%llx, out 0x%llx, size 0x%llx), +0x40 = 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(c->x[1]),
                            static_cast<unsigned long long>(c->x[2]), static_cast<unsigned long long>(inited));
            }
            if (!inited) {
                static std::atomic<int> n{0};
                const Ctx saved = *c;
                c->x[0] = mgr;
                nxrt::dispatch_call(c, g_sdk_base + 0x16daa0);
                *c = saved;
                uint64_t after = 0;
                if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                    std::memcpy(&after, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "VammManager 0x%llx: InitializeIfEnabled called, +0x40 0x%llx -> 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(inited),
                            static_cast<unsigned long long>(after));
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "VAMM init hook armed at sdk+0x16dcc0 (XC2_301_VAMM)");
    }
    // rtld 0x1470: flag-setting helper (writes 1 at rtld+0x3000, returns to its caller). Handled in the host.
    nxrt::hook_add_entry(g_rtld_base + 0x1470, [](Ctx*, uint64_t, void*) -> int {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_rtld_base + 0x3000)) = 1;
        std::fprintf(stderr, "rtld: flag helper -> [rtld+0x3000] = 1\n");
        return 1;
    });    nxrt::hook_add_entry(main_base + 0x77ef28, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "MM: initialize(this=0x%llx)\n", (unsigned long long)c->x[0]); return 0; });
    nxrt::hook_add_entry(main_base + 0x77f770, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "MM: create(name=0x%llx)\n", (unsigned long long)c->x[0]); return 0; });
    nxrt::hook_add_entry(main_base + 0x77ff84, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "MM: create(h=0x%x size=0x%llx name=0x%llx type=0x%llx)\n",
                     static_cast<uint32_t>(c->x[0]), (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[5]); return 0; });
    nxrt::hook_add_entry(main_base + 0x77fc6c, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "MM: create x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx x4=0x%llx x5=0x%llx\n",
                     (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
                     (unsigned long long)c->x[3], (unsigned long long)c->x[4], (unsigned long long)c->x[5]); return 0; });
    nxrt::hook_add_entry(main_base + 0x77fb44, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "MM: Region::initialize x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx x4=0x%llx x5=0x%llx\n",
                     (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
                     (unsigned long long)c->x[3], (unsigned long long)c->x[4], (unsigned long long)c->x[5]); return 0; });    nxrt::hook_add_entry(0x7100781798ull, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "ml alloc: x0=%llx x1=%llx x2=%llx x3=%llx x4=%llx lr=%llx\n",
                     (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
                     (unsigned long long)c->x[3], (unsigned long long)c->x[4], (unsigned long long)c->x[30]);
        return 0;
    });
    // XC2_301_OPUS=1: the hardware Opus decoder replaced by the SDK's own software one (x2_opus301.cpp, HANDOVER 90).
    if (std::getenv("XC2_301_OPUS")) xc2_opus301_install();
    if (std::getenv("XC2_301_AUDIO")) xc2_audio301_install();
    // The game reaches NVN only through `nvnBootstrapLoader` (an sdk export): force it to the host NVN shell.
    nxrt::module_override_symbol("nvnBootstrapLoader");
    if (const uint64_t def = nxrt::nxmodule_find_export("nvnBootstrapLoader"))
        if (nxrt::HleFn fn = nxrt::hle_lookup("nvnBootstrapLoader")) nxrt::fn_register(def, fn);

    // 3. link
    if (link == "host") {
        if (!nxrt::module_link_all()) die("linking the modules failed (see the log)");
    } else {
        nxrt::module_protect_all();
    }

    // 4. the guest main thread (main.npdm: 1 MiB, priority 44, core 0)
    const uint64_t stack = static_cast<uint64_t>(nxrt::config_get_int("boot", "main_stack_kb", 1024)) << 10;
    const uint32_t h = nxrt::kernel::main_thread_adopt(stack, "main");
    if (!h) die("cannot create the main thread");
    Ctx *ctx = nxrt::kernel::current_ctx();

    // 5. The console path enters rtld at 0x7700000000; the experiments below skip rtld.
    uint64_t entry = entry_mode == "main" ? (main_base + 0x69fb7c) : module_base("rtld");
    if (addr_override) entry = addr_override;
    g_main_handle = h;   // the SDK boot-parameter hook (ThreadManagerImplByHorizon) needs it
    uint64_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    if (entry_mode == "start") {
        // What the console loader does after relocation: run main's DT_INIT (the C++ constructors), then
        // nn::init::Start(0, main thread handle, nnMain, UserExceptionHandler).
        entry = module_base("sdk") + 0x68668;             // nn::init::Start
        a1 = h;
        a2 = main_base + 0x69fb7c;                  // nnMain
        a3 = module_base("sdk") + 0x8fea4;                // nn::os::detail::UserExceptionHandler
    }
    if (!nxrt::fn_lookup(entry)) die("the lifted module has no function at 0x%llx", (unsigned long long)entry);
    ctx->x[0] = a0;
    ctx->x[1] = a1;
    ctx->x[2] = a2;
    ctx->x[3] = a3;
    ctx->x[30] = 0;
    NXLOG_I("boot", "entering guest at 0x%llx (x1 = main thread handle 0x%x)", static_cast<unsigned long long>(entry), h);    nxrt::dispatch_call(ctx, entry);
    NXLOG_I("boot", "the entry function returned (x0 = 0x%llx)", static_cast<unsigned long long>(ctx->x[0]));
    nxrt::kernel::main_thread_release();
    xc2::prompts::shutdown();
    nxrt::shutdown();
    return static_cast<int>(ctx->x[0] & 0xff);
}



























