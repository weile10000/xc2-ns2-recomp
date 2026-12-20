// SPDX-License-Identifier: GPL-3.0-or-later
#include "play/xc2_play_defaults.h"

#include <vector>

#include "nxrt/game.h"
#include "play_types.h"
#include "xc2ns2/xc2ns2_game.h"

#include "xc2_gfx_enhance.h"
#include "xc2_wardrobe.h"
#include "xc2_weapon_transmog.h"

namespace xc2::play {
namespace {

// ---- the keyboard/mouse scheme the game starts with ---------------------------------------------------------------
// Play mode already feeds the binding engine (src/gfx/play/play_engine.h) from the SDL event pump and merges its
// Switch-pad output into every snapshot, for any game. XC2 had no factory bindings, so the engine had nothing to
// apply and the hardcoded keys in LiveInput below were the only way in. These are the defaults a fresh controls.ini
// is written with, and every one of them can be changed in the F1 page (controls.ini is the file that page edits).
const char* const kXc2SettingsText = R"INI(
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
const nxrt::play::GameDefaultAddition kXc2Additions[] = {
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
const nxrt::play::GameActLabel kXc2Labels[] = {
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

const nxrt::play::GameVocabulary& xc2_vocabulary() {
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
const nxrt::play::GameDefaultChange kXc2Changes[] = {
    {12, "mouse", "menu_cursor", "1", "0"},
    {13, "display", "anisotropy", "0", "16"},
};

// Title-registered live toggles rendered inside the F1 Gameplay / Extras tab (no XC2-specific UI hardcoded in fefw-recomp).
const nxrt::play::GameToggle kXc2Toggles[] = {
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
        "dual_aegis",
        "xc2",
        "dual_aegis",
        false,
        "光焰同屏（探索伴随）",
        "Dual Aegis (Pyra & Mythra together)",
        "开启：大地图探索时同时唤醒雷克斯未出战的另一位天之圣杯（焰 / 光），通过原生 9 槽编队与防撞墙错峰轨迹伴随跑动；"
        "进战斗、过场动画、打开主菜单、快速传送或切换光焰时自动干净退场，不改动存档与战力。写入 [xc2] dual_aegis，实时生效。",
        "On: brings out Rex's inactive Aegis form (Pyra / Mythra) as a field companion during exploration using native 9-slot formation "
        "and staggered anti-wall-clip trail following; cleanly leaves on battle, cutscenes, main menu, fast-travel, or form swap with zero "
        "save or combat impact. Writes [xc2] dual_aegis; applies live.",
        "光焰同屏已开启",
        "Dual Aegis field companion on",
        "光焰同屏已关闭",
        "Dual Aegis field companion off",
        true,
    },
    {
        "xpbd_phys",
        "xc2",
        "xpbd_physics",
        false,
        "XPBD 骨骼物理（发丝与布料）",
        "XPBD Hair & Cloth Physics",
        "开启：对当前队伍角色的发丝、披风与飘带启用 4 子步世界空间 XPBD 骨骼物理，联动角色奔跑惯性、原生实时风场与 5 组身体/双肩防穿模胶囊体，"
        "并自动静音重叠的原生弹簧骨；过场动画期间平滑淡出恢复原版手 K 动画。写入 [xc2] xpbd_physics，实时生效。",
        "On: enables 4-substep world-space XPBD skeleton physics for party hair, mantles, and ribbons driven by movement inertia, live WindManager gusts, "
        "per-material chain tuning, and 5 body/shoulder/head collision capsules while muting overlapping native spring bones; smoothly fades out during cutscenes. "
        "Writes [xc2] xpbd_physics; applies live.",
        "XPBD 骨骼物理已开启",
        "XPBD hair & cloth physics on",
        "XPBD 骨骼物理已关闭（原版弹簧骨）",
        "XPBD hair & cloth physics off (stock dynamics)",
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
        "wpn_transmog",
        "xc2",
        "weapon_transmog",
        false,
        "武器幻化（双栏自选）",
        "Weapon Transmog",
        "开启：在下方展开全部异刃与武器外观选择面板（支持锁定本刃初始外观与跨类自由幻化）。"
        "纯外观：不改动任何核心芯片、RomFS 文件或存档；数据实时读取自本地游戏内存。"
        "修改后在大地图探索状态下自动刷新 3D 武器模型（也可点击面板内的立即刷新按钮）。写入 [xc2] weapon_transmog，实时生效。",
        "On: expands a dual-pane Blade & weapon skin selector below (supports locking default Blade weapons and free/cross-type skins). "
        "Purely visual: leaves Core Chips, RomFS, and saves untouched; catalog reads live from local BDAT tables. "
        "3D weapons refresh automatically in the field (or via the Refresh button inside the panel). Writes [xc2] weapon_transmog; applies live.",
        "武器幻化已开启",
        "Weapon Transmog on",
        "武器幻化已关闭（跟随核心芯片）",
        "Weapon Transmog off (follow Core Chips)",
        true,
        xc2::weapon_transmog::draw_f1_ui,
    },
};

const nxrt::play::GameDefaults& xc2_play_defaults() {
    static std::vector<nxrt::play::GameChoice> combined_choices;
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
        unsigned wardrobe_count = 0, draw_count = 0;
        const nxrt::play::GameChoice* wardrobe_choices = xc2::wardrobe::f1_choices(&wardrobe_count);
        const nxrt::play::GameChoice* draw_choices = xc2::gfx_enhance::f1_choices(&draw_count);
        combined_choices.clear();
        combined_choices.reserve(wardrobe_count + draw_count);
        if (wardrobe_choices) combined_choices.insert(combined_choices.end(), wardrobe_choices, wardrobe_choices + wardrobe_count);
        if (draw_choices) combined_choices.insert(combined_choices.end(), draw_choices, draw_choices + draw_count);
        g.choices = combined_choices.empty() ? nullptr : combined_choices.data();
        g.choice_count = static_cast<unsigned>(combined_choices.size());
        return g;
    }();
    return d;
}

}  // namespace

const nxrt::game::Info& game_info() {
    static const nxrt::game::Info info = [] {
        nxrt::game::Info g = nxrt::games::xc2ns2::core_info();
        g.play_defaults = &xc2_play_defaults();
        return g;
    }();
    return info;
}

}  // namespace xc2::play
