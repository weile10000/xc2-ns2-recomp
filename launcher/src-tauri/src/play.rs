// SPDX-License-Identifier: GPL-3.0-or-later
//! Starts xc2_boot.exe in the run folder, watches it, and reports how it ended. On Linux xc2_boot.exe (a Windows program) runs through a
//! runner: the launcher's `runner` setting, else Steam's own Proton, else umu-run, else wine.

use serde::Serialize;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::Mutex;
use std::time::{Duration, SystemTime};
use tauri::{AppHandle, Emitter, Manager};

/// Files the launcher may open for the player, by name, inside the run folder (the runtime writes the reports next to the log).
pub const REPORT_FILES: [&str; 4] = ["fefw_crash.txt", "fefw_freeze.txt", "fefw_fatal.txt", "fefw.log"];

#[derive(Serialize, Clone, Default)]
pub struct ReportFile {
    pub name: String,
    /// written since this run started
    pub fresh: bool,
}

#[derive(Serialize, Clone)]
pub struct Status {
    /// "idle", "running" or "exited"
    pub state: String,
    pub code: Option<i32>,
    pub crashed: bool,
    pub files: Vec<ReportFile>,
    pub message: String,
}

impl Default for Status {
    fn default() -> Self {
        Status { state: "idle".into(), code: None, crashed: false, files: vec![], message: String::new() }
    }
}

#[derive(Default)]
pub struct PlayState(pub Mutex<Status>);

fn set_status(app: &AppHandle, s: Status) {
    *app.state::<PlayState>().0.lock().unwrap() = s.clone();
    let _ = app.emit("game-status", s);
}

fn report_files(dir: &Path, started: SystemTime) -> Vec<ReportFile> {
    REPORT_FILES
        .iter()
        .filter_map(|n| {
            let md = std::fs::metadata(dir.join(n)).ok()?;
            let fresh = md.modified().map(|m| m + Duration::from_secs(2) >= started).unwrap_or(false);
            Some(ReportFile { name: n.to_string(), fresh })
        })
        .collect()
}

/// The command that starts xc2_boot.exe: the program and its arguments before the exe. On Windows nothing (the exe itself). On Linux
/// `custom` (the runner setting, split into words like a shell does, so `"/path/Proton - Experimental/proton" run` works), else
/// Steam's Proton (in the Steam Linux Runtime, as Steam starts a game), else umu-run, else wine.
pub fn runner(custom: &str) -> Result<Vec<String>, String> {
    if cfg!(windows) {
        return Ok(vec![]);
    }
    let words = words(custom);
    if !words.is_empty() {
        return Ok(words);
    }
    if let Some(w) = steam_proton() {
        return Ok(w);
    }
    for r in ["umu-run", "wine"] {
        if on_path(r) {
            return Ok(vec![r.to_string()]);
        }
    }
    Err("xc2_boot.exe is a Windows program: on Linux it runs through Proton or Wine. Install Steam and its Proton (Library, Tools, Proton Experimental), umu-launcher (umu-run) or \
         Wine, or set the runner in Settings."
        .into())
}

/// The values of `"key" "value"` lines in a Valve KeyValues file (libraryfolders.vdf, toolmanifest.vdf, appmanifest_*.acf).
fn vdf_values(text: &str, key: &str) -> Vec<String> {
    let quoted = format!("\"{key}\"");
    text.lines()
        .filter_map(|l| l.trim().strip_prefix(quoted.as_str()))
        .filter_map(|rest| rest.trim().strip_prefix('"').and_then(|v| v.strip_suffix('"')))
        .map(|v| v.replace("\\\\", "\\"))
        .collect()
}

/// (Steam root, its library folders) from libraryfolders.vdf. None without Steam.
fn steam_libraries() -> Option<(PathBuf, Vec<PathBuf>)> {
    let home = PathBuf::from(std::env::var_os("HOME")?);
    for r in [".local/share/Steam", ".steam/steam", ".steam/root", ".var/app/com.valvesoftware.Steam/.local/share/Steam"] {
        let Ok(root) = std::fs::canonicalize(home.join(r)) else { continue };
        let Ok(text) = std::fs::read_to_string(root.join("steamapps/libraryfolders.vdf")) else { continue };
        let mut libs: Vec<PathBuf> = Vec::new();
        for lib in std::iter::once(root.clone()).chain(vdf_values(&text, "path").into_iter().map(PathBuf::from)) {
            let Ok(lib) = std::fs::canonicalize(lib) else { continue };
            if lib.join("steamapps").is_dir() && !libs.contains(&lib) {
                libs.push(lib);
            }
        }
        return Some((root, libs));
    }
    None
}

/// Proton Experimental, else the newest "Proton N.N" Steam installed. `PROTON_DIR` (a folder with `proton`) overrides it.
fn pick_proton(libs: &[PathBuf]) -> Option<PathBuf> {
    if let Some(p) = std::env::var_os("PROTON_DIR").map(PathBuf::from) {
        return p.join("proton").is_file().then_some(p);
    }
    let rank = |name: &str| -> (u8, Vec<u32>) {
        if name.contains("Experimental") {
            return (2, vec![]);
        }
        let nums: Vec<u32> = name.split(|c: char| !c.is_ascii_digit()).filter_map(|x| x.parse().ok()).collect();
        (u8::from(!nums.is_empty()), nums)
    };
    let mut found: Vec<(String, PathBuf)> = Vec::new();
    for lib in libs {
        let Ok(rd) = std::fs::read_dir(lib.join("steamapps/common")) else { continue };
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().to_string();
            if name.starts_with("Proton") && e.path().join("proton").is_file() {
                found.push((name, e.path()));
            }
        }
    }
    found.into_iter().max_by_key(|(n, _)| rank(n)).map(|(_, p)| p)
}

/// Steam's Proton as runner words: the Steam Linux Runtime's entry point around it when its toolmanifest.vdf asks for one (as Steam
/// starts a game), and STEAM_COMPAT_* set. The prefix is ~/.local/share/fefw-recomp/proton.
fn steam_proton() -> Option<Vec<String>> {
    let (root, libs) = steam_libraries()?;
    let pdir = pick_proton(&libs)?;
    let s = |p: &Path| p.to_string_lossy().into_owned();
    let data = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/share")))?
        .join("xc2-ns2-recomp/proton");
    std::fs::create_dir_all(&data).ok()?;
    let mut w = vec![format!("STEAM_COMPAT_DATA_PATH={}", s(&data)), format!("STEAM_COMPAT_CLIENT_INSTALL_PATH={}", s(&root))];
    let manifest = std::fs::read_to_string(pdir.join("toolmanifest.vdf")).unwrap_or_default();
    if let Some(appid) = vdf_values(&manifest, "require_tool_appid").first() {
        for lib in &libs {
            let acf = std::fs::read_to_string(lib.join(format!("steamapps/appmanifest_{appid}.acf"))).unwrap_or_default();
            let Some(dir) = vdf_values(&acf, "installdir").into_iter().next() else { continue };
            let entry = lib.join("steamapps/common").join(&dir).join("_v2-entry-point");
            if entry.is_file() {
                w.extend([s(&entry), "--verb=waitforexitandrun".into(), "--".into()]);
                break;
            }
        }
    }
    w.extend([s(&pdir.join("proton")), "waitforexitandrun".into()]);
    Some(w)
}

/// Shell-like words: spaces separate them, "..." and '...' group them, a backslash outside quotes takes the next character as is
/// (inside "..." only before " \\ $ `, as in a shell).
fn words(s: &str) -> Vec<String> {
    let (mut out, mut cur, mut any) = (Vec::new(), String::new(), false);
    let mut quote: Option<char> = None;
    let mut it = s.chars();
    while let Some(c) = it.next() {
        match (quote, c) {
            (Some(q), c) if c == q => quote = None,
            (Some('\''), c) => cur.push(c),
            (q, '\\') => {
                match it.next() {
                    Some(n) if q.is_none() || matches!(n, '"' | '\\' | '$' | '`') => cur.push(n),
                    Some(n) => {
                        cur.push('\\');
                        cur.push(n);
                    }
                    None => cur.push('\\'),
                }
                any = true;
            }
            (Some(_), c) => cur.push(c),
            (None, '"' | '\'') => {
                quote = Some(c);
                any = true;
            }
            (None, c) if c.is_whitespace() => {
                if any || !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
                any = false;
            }
            (None, c) => cur.push(c),
        }
    }
    if any || !cur.is_empty() {
        out.push(cur);
    }
    out
}

/// Whether the runner is umu-run, also behind `env [-u NAME] VAR=...`.
fn is_umu(runner: &[String]) -> bool {
    let mut it = runner.iter();
    let mut in_env = false;
    while let Some(w) = it.next() {
        if !in_env && w == "env" {
            in_env = true;
        } else if in_env && (w == "-u" || w == "--unset") {
            it.next(); // the name it unsets
        } else if !(in_env && w.starts_with('-')) && !w.contains('=') {
            return Path::new(w).file_name().is_some_and(|n| n == "umu-run");
        }
    }
    false
}

fn on_path(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|p| std::env::split_paths(&p).any(|d| d.join(name).is_file()))
}

/// `launcher_dir`: the folder the package's upscalers/ is in (the AppImage's folder, not its mount).
/// The switches the setup engine wrote into <install>\launch.env: one KEY=VALUE per line, '#' comments.
pub(crate) fn read_launch_env(dir: &Path) -> Vec<(String, String)> {
    std::fs::read_to_string(dir.join("launch.env"))
        .unwrap_or_default()
        .lines()
        .filter(|l| !l.trim_start().starts_with('#'))
        .filter_map(|l| l.split_once('='))
        .map(|(k, v)| (k.trim().to_string(), v.trim().to_string()))
        .collect()
}

/// Start the package's own xc2_boot.exe: no script, no file outside the install, every path under it. `app` is the payload
/// root (<install>/app): the game itself reads nothing from there - its exe, its DLLs and every file it opens stay in `dir`,
/// the install root - but the runtime DLL it loads is synced out of `app/runtime` first. `NXRT_LAUNCHER_DIR` is set in
/// `start()` and stays the install root, where upscalers/ and fonts/ are.
fn package_command(app: &Path, dir: &Path, exe: &Path, runner_words: &[String]) -> Command {
    refresh_runtime_dll(app, dir);
    let logs = dir.join("work").join("logs");
    let _ = std::fs::create_dir_all(&logs);
    let stamp = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let log = logs.join(format!("play-{stamp}.log"));
    // The preload pack is read before the loose .spv files, so a pack older than a replaced shader hides the
    // replacement: the project deletes it on every launch for that reason (tools/run/play-301.cmd does the same). The .new
    // file is a prefill that was killed before it finished (0.3.1 installs carry a 48.8 MB one): it is never read, and the
    // engine deletes it too, but a player who only presses Play would keep it forever.
    for pack in ["spirv.preload.pack", "spirv.preload.pack.new"] {
        let _ = std::fs::remove_file(dir.join("shader_cache").join(pack));
    }
    let patched_exefs = dir.join("build").join("exefs-patched");
    let exefs = if patched_exefs.join("m3_state.json").is_file() && patched_exefs.join("main").is_file() {
        patched_exefs
    } else {
        dir.join("exefs")
    };
    let mut c = if runner_words.is_empty() {
        Command::new(exe)
    } else {
        let mut c = Command::new(&runner_words[0]);
        c.args(&runner_words[1..]).arg(crate::dump::game_path(exe));
        c
    };
    let game_log = crate::dump::game_path(&log);
    c.current_dir(dir)
        .arg("--exefs")
        .arg(crate::dump::game_path(&exefs))
        .arg("--link")
        .arg("host")
        .arg("--gfx")
        .arg("window")
        .arg("--log")
        .arg(&game_log);
    // The argument alone is not enough: log.cpp resolves the path as NXRT_LOG > [log] path > --log, and an install
    // set up while the template still pinned [log] path = nxrt.log outranks it - every session then overwrote one
    // nxrt.log and work/logs stayed empty (fixed for new installs in 9d1df2b, the ini is never rewritten for old
    // ones). The environment value wins over the file, so the per-session log works on both. --log stays for a
    // runtime that only knows the argument.
    c.env("NXRT_LOG", &game_log);
    for (k, v) in read_launch_env(dir) {
        c.env(k, v);
    }
    // The runtime reads "nxrt.ini" from the working directory, and the working directory is not something the game
    // controls: without this the file's [system] language and every other setting were silently ignored (measured:
    // the ini said zh-Hans, the log said en-US from the Windows fallback).
    c.env("NXRT_INI", crate::dump::game_path(&dir.join("nxrt.ini")));
    // The runtime's own lookup ends up answering AmericanEnglish for [system] language a moment after it read the
    // file correctly (measured 2026-11-18), so the choice is handed over as the environment value, which wins.
    if let Some(lang) = ini_value(dir, "system", "language") {
        c.env("NXRT_SYSTEM_LANGUAGE", lang);
    }
    // launch.env locks NXRT_XC2_FPS=60 and NXRT_NVN_PRESENT_INTERVAL_HZ=60 by default; let [xc2] fps = 0/30 win here.
    let (xc2_fps, present_hz) = fps_env_for_dir(dir);
    c.env("NXRT_XC2_FPS", xc2_fps)
        .env("NXRT_NVN_PRESENT_INTERVAL_HZ", present_hz);
    c.env("NXRT_FS_ROMFS", crate::dump::game_path(&dir.join("game").join("romfs-301")))
        .env("NXRT_FS_SAVE_DIR", crate::dump::game_path(&dir.join("save")))
        .env("NXRT_NVN_SHADER_CACHE", crate::dump::game_path(&dir.join("shader_cache").join("spirv")))
        .env("NXRT_NVN_DUMP_MISSING", crate::dump::game_path(&dir.join("work").join("missing")));
    let dlc = dir.join("game").join("dlc-301");
    if dlc.is_dir() {
        c.env("NXRT_AOC_DIR", crate::dump::game_path(&dlc));
    }
    // The runtime writes its own log file; stderr carries what cannot reach it, and a guest nn::diag::Abort prints its
    // reason there. Discarding it turned a start-up abort into a bare "Stopped abnormally, code 4" with nothing to act
    // on (issue #106) - the same shape the setup's prefill had (issue #122).
    if let Ok(f) = std::fs::File::create(logs.join(format!("play-{stamp}.err.txt"))) {
        c.stderr(f);
    }
    c
}

pub fn start(app: &AppHandle, p: &crate::setup::Paths, launcher_dir: &Path, minimize: bool, runner_setting: &str, safe_mode: bool) -> Result<(), String> {
    if app.state::<PlayState>().0.lock().unwrap().state == "running" {
        return Err("The game is already running.".into());
    }
    let exe = p.exe();
    if !exe.is_file() {
        return Err(format!("xc2_boot.exe was not found at {}. Run Set up first.", crate::dump::fwd(&exe)));
    }
    let package = p.package.is_some();
    let repo = p.repo.clone();
    let runner = runner(runner_setting)?;
    let app2 = app.clone();
    // A package starts the game itself: the switches come from <install>\launch.env (written by the setup engine), every
    // path from the install folder, and nothing is looked up outside it - walking up from the exe for a script is what
    // made Play fail in a package. A checkout keeps its developer script, reached through the checkout the launcher
    // already knows instead of by searching the ancestors of the exe.
    let dir = p.game_dir.clone();
    let payload = p.app.clone();
    let script = (!package).then(|| repo.join("tools").join("run").join("play-301.cmd"));
    let launcher_dir = launcher_dir.to_path_buf();
    set_status(app, Status { state: "running".into(), message: "Starting xc2_boot.exe...".into(), ..Default::default() });
    std::thread::spawn(move || {
        // leading NAME=value words are environment variables, as in a shell (there is none in between here)
        let n = runner.iter().take_while(|w| w.split_once('=').is_some_and(|(k, _)| !k.is_empty() && !k.contains('/'))).count();
        let (assign, words) = runner.split_at(n);
        let fps_flag = if fps_env_for_dir(&dir).1 == "30" { "-30" } else { "-60" };
        let use_script = cfg!(windows) && !package;
        let mut cmd = match (&script, use_script) {
            (Some(script), true) => {
                let mut c = Command::new("cmd.exe");
                c.args(["/d", "/c"]).arg(script).arg(fps_flag);
                c
            }
            _ => package_command(&payload, &dir, &exe, words),
        };
        crate::setup::host_env(&mut cmd);
        if safe_mode {
            // Non-existent path overrides [fs] mods so both fs_romfs.cpp and cheats.cpp skip all mods/cheats without modifying nxrt.ini.
            cmd.env("NXRT_FS_MODS", "__safe_mode_no_mods__");
        }
        cmd.envs(assign.iter().filter_map(|w| w.split_once('=')));
        // Steam's Proton (and umu-run) run in a container that does not see a dump outside the home folder, /mnt and /media (#142)
        if !cfg!(windows) && std::env::var_os("STEAM_COMPAT_MOUNTS").is_none() && !assign.iter().any(|w| w.starts_with("STEAM_COMPAT_MOUNTS=")) {
            let home = std::env::var_os("HOME").map(PathBuf::from);
            if let Some(m) = container_mounts(&ini_dirs(&dir), home.as_deref()) {
                cmd.env("STEAM_COMPAT_MOUNTS", m);
            }
        }
        // umu-run wants a game id (it picks protonfixes for known games from it); "0" is the generic one its README uses
        if is_umu(&runner) && std::env::var_os("GAMEID").is_none() && !assign.iter().any(|w| w.starts_with("GAMEID=")) {
            cmd.env("GAMEID", "0");
        }
        // xc2_boot.exe reads fefw.ini from its working directory: every path comes from there
        cmd.current_dir(&dir);
        // the upscaler DLLs ship next to the launcher (upscalers/fsr, upscalers/streamline), which need not be the run folder
        // (on Linux as xc2_boot.exe sees it under Wine: Z:/...)
        if cfg!(windows) {
            cmd.env("NXRT_LAUNCHER_DIR", &launcher_dir);
        } else {
            cmd.env("NXRT_LAUNCHER_DIR", crate::dump::game_path(&launcher_dir));
        }
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW: no stray console
        }
        let started = SystemTime::now();
        let mut child = match cmd.spawn() {
            Ok(c) => c,
            Err(e) => {
                let what = if runner.is_empty() { String::new() } else { format!(" ({})", runner.join(" ")) };
                set_status(&app2, Status { state: "exited".into(), crashed: true, message: format!("Could not start xc2_boot.exe: {e}{what}"), ..Default::default() });
                return;
            }
        };
        set_status(&app2, Status { state: "running".into(), message: format!("xc2_boot.exe started (process {})", child.id()), ..Default::default() });
        if minimize {
            if let Some(w) = app2.get_webview_window("main") {
                let _ = w.minimize();
            }
        }
        let (code, wait_err) = match child.wait() {
            Ok(s) => (s.code(), None),
            Err(e) => (None, Some(e.to_string())),
        };
        // Every block the game asked for and the cache lacked was written into [nvn] dump_missing. Translate them now:
        // this is the only way a player's cache grows past the archive scan, because those variants are built by the
        // game and exist in no file (measured: the maintainer's cache holds 21,171, the archive yields 12,149).
        if package {
            fill_missing_shaders(&payload, &dir);
        }
        let files = report_files(&dir, started);
        let crash_file = files.iter().any(|f| f.fresh && f.name != "fefw.log");
        let crashed = crash_file || code.map_or(true, |c| c != 0);
        // Code 4 is both the CPU check's exit and the crash handler's: only a fresh fefw_fatal.txt means the processor (#82).
        // fefw_fatal.txt is also written for other problems found before the game starts (the game's files cannot be read, #142):
        // those show its explanation, after its first line
        let fatal_text = files
            .iter()
            .any(|f| f.fresh && f.name == "fefw_fatal.txt")
            .then(|| std::fs::read_to_string(dir.join("fefw_fatal.txt")).unwrap_or_default());
        let cpu_fatal = fatal_text.as_deref().is_some_and(|t| t.is_empty() || t.starts_with("fefw cannot start on this processor"));
        let mut other_fatal = fatal_text.filter(|_| !cpu_fatal).map(|t| fatal_message(&t)).filter(|m| !m.is_empty());
        // a crash report that starts with the cause the game found beforehand (an incomplete dump, #64)
        if other_fatal.is_none() && files.iter().any(|f| f.fresh && f.name == "fefw_crash.txt") {
            other_fatal = likely_cause(&std::fs::read_to_string(dir.join("fefw_crash.txt")).unwrap_or_default());
        }
        let message = match (&wait_err, code) {
            (Some(e), _) => format!("Lost track of xc2_boot.exe: {e}"),
            (None, Some(0)) => "xc2_boot.exe exited normally.".to_string(),
            (None, Some(_)) if other_fatal.is_some() => other_fatal.unwrap_or_default(),
            (None, Some(4)) if cpu_fatal => match crate::cpu::build_variant() {
                // xc2_boot.exe was built for another processor (the folder moved, the processor changed): Set up builds the one for this
                Some(_) => "xc2_boot.exe stopped before the game started: it was built for a processor with features this one lacks (fefw_fatal.txt says which). Run Set up again: it builds the version of the game for this processor.".to_string(),
                None => "xc2_boot.exe stopped before the game started: this processor lacks CMPXCHG16B, SSE4.2 or POPCNT, which the game needs (an Intel Core i3 / i5 / i7 of 2008 or an AMD FX of 2011, or newer). fefw_fatal.txt says which.".to_string(),
            },
            (None, Some(c)) => format!("xc2_boot.exe exited with code {} (0x{:08X}).", c, c as u32),
            (None, None) => "xc2_boot.exe was ended by the system.".to_string(),
        };
        set_status(&app2, Status { state: "exited".into(), code, crashed, files, message });
        if minimize {
            if let Some(w) = app2.get_webview_window("main") {
                let _ = w.unminimize();
                let _ = w.set_focus();
            }
        }
    });
    Ok(())
}

/// Reads a trimmed non-empty key from <install>\nxrt.ini.
fn ini_value(dir: &Path, section: &str, key: &str) -> Option<String> {
    let text = std::fs::read_to_string(dir.join(crate::settings::GAME_INI)).ok()?;
    let val = crate::ini::Ini::parse(&text).get(section, key)?;
    let trimmed = val.trim();
    (!trimmed.is_empty()).then(|| trimmed.to_string())
}

/// Maps [xc2] fps in nxrt.ini to (NXRT_XC2_FPS, NXRT_NVN_PRESENT_INTERVAL_HZ).
pub(crate) fn fps_env_for_dir(dir: &Path) -> (String, String) {
    match ini_value(dir, "xc2", "fps").as_deref() {
        Some("0") | Some("30") => ("0".into(), "30".into()),
        Some(v) => match v.parse::<u32>() {
            Ok(n) if (31..=240).contains(&n) => {
                let s = n.to_string();
                (s.clone(), s)
            }
            _ => ("60".into(), "60".into()),
        },
        None => ("60".into(), "60".into()),
    }
}

/// Translate the shader blocks the game dumped because the cache had none (`[nvn] dump_missing`). Idempotent: blocks
/// already in the cache are skipped, so a second run costs a second. The output goes to `work\logs\fill-cache.log`.
/// Keep the runtime DLL next to the exe in step with the one the package ships in runtime\. An install that had a
/// newer package unzipped over it keeps its old `xc2_rt.dll`, and Set up only writes that copy at the end of its link
/// step, which an already-built install skips - so a fixed runtime could sit unused while every setting it added
/// looked broken (measured 2026-11-18, issue #4: the NVIDIA default never took effect).
fn refresh_runtime_dll(app: &Path, dir: &Path) {
    // the source is the payload's copy (app/runtime in a migrated install); the target stays next to xc2_boot.exe, which
    // is the install root: a DLL is only found beside the exe
    let shipped = app.join("runtime").join("xc2_rt.dll");
    let live = dir.join("xc2_rt.dll");
    let (Ok(a), Ok(b)) = (std::fs::metadata(&shipped), std::fs::metadata(&live)) else {
        return;
    };
    let newer = match (a.modified(), b.modified()) {
        (Ok(ma), Ok(mb)) => ma > mb,
        _ => a.len() != b.len(),
    };
    if newer && a.len() != 0 {
        let _ = std::fs::copy(&shipped, &live);
    }
}

fn fill_missing_shaders(app: &Path, dir: &Path) {
    let missing = dir.join("work").join("missing");
    let some = std::fs::read_dir(&missing)
        .map(|rd| {
            rd.flatten().any(|e| {
                let n = e.file_name().to_string_lossy().to_string();
                n.starts_with("code_") && n.ends_with(".bin")
            })
        })
        .unwrap_or(false);
    if !some {
        return;
    }
    // the tools ship in the payload root (app/tools); the cache they fill stays in the install root (dir/shader_cache)
    let Some(py) = crate::payload_python(app) else {
        return;
    };
    let tool = [app.join("tools").join("shader").join("cache").join("build_cache.py"), app.join("tools").join("shader-cache").join("build_cache.py")]
        .into_iter()
        .find(|p| p.is_file());
    let harness = [app.join("tools").join("spirv_harness").join("spirv_harness.exe"), app.join("tools").join("spirv_harness").join("spirv_harness")]
        .into_iter()
        .find(|p| p.is_file());
    let (Some(tool), Some(harness)) = (tool, harness) else {
        return;
    };
    let logs = dir.join("work").join("logs");
    let _ = std::fs::create_dir_all(&logs);
    let mut c = Command::new(py);
    crate::setup::host_env(&mut c);
    c.arg(tool)
        .arg("--blocks")
        .arg(&missing)
        .arg("--cache")
        .arg(dir.join("shader_cache").join("spirv"))
        .arg("--harness")
        .arg(harness)
        .arg("--no-val")
        .arg("--jobs")
        .arg("4")
        .current_dir(dir);
    if let Ok(f) = std::fs::File::create(logs.join("fill-cache.log")) {
        if let Ok(f2) = f.try_clone() {
            c.stdout(f2);
        }
        c.stderr(f);
    }
    let _ = c.status();
}

/// STEAM_COMPAT_MOUNTS for the folders the game reads (`dirs`, Linux paths) that Steam's container cannot see by itself, or None.
/// Proton 8 and newer run inside the Steam Linux Runtime, which shares only the home folder, /mnt, /media, /run/media and Steam's
/// libraries: a dump in /games or /cracks does not exist inside it, and the game aborts on its first file (#142). Folders inside
/// another one listed are left out; a path holding ':' (the list separator) cannot be passed.
pub fn container_mounts(dirs: &[PathBuf], home: Option<&Path>) -> Option<String> {
    let shared = ["/mnt", "/media", "/run/media"];
    let mut out: Vec<&Path> = vec![];
    for d in dirs {
        let s = d.to_string_lossy();
        if !s.starts_with('/') || s.contains(':') || shared.iter().any(|p| d.starts_with(p)) || home.is_some_and(|h| d.starts_with(h)) {
            continue;
        }
        if !out.iter().any(|k| d.starts_with(k)) {
            out.retain(|k| !k.starts_with(d));
            out.push(d);
        }
    }
    (!out.is_empty()).then(|| out.iter().map(|d| d.to_string_lossy().into_owned()).collect::<Vec<_>>().join(":"))
}

/// The Linux folders fefw.ini in `dir` points the game at ([fs] romfs, exefs, mods, [aoc] dir; Z:/x is /x) and the run folder.
fn ini_dirs(dir: &Path) -> Vec<PathBuf> {
    let ini = crate::ini::Ini::parse(&std::fs::read_to_string(dir.join(crate::settings::GAME_INI)).unwrap_or_default());
    let mut v = vec![dir.to_path_buf()];
    if let Ok(c) = std::fs::canonicalize(dir) {
        v.push(c);
    }
    for (s, k) in [("fs", "romfs"), ("fs", "exefs"), ("fs", "mods"), ("aoc", "dir")] {
        let p = ini.get(s, k).unwrap_or_default().replace('\\', "/");
        let cand = if let Some(rest) = p.strip_prefix("Z:").or_else(|| p.strip_prefix("z:")) {
            Some(PathBuf::from(rest))
        } else if p.starts_with('/') {
            Some(PathBuf::from(&p))
        } else if !p.is_empty() {
            Some(dir.join(&p))
        } else {
            None
        };
        if let Some(c) = cand.and_then(|c| std::fs::canonicalize(c).ok()) {
            v.push(c);
        }
    }
    for sub in ["romfs", "exefs", "game/romfs-301"] {
        if let Ok(c) = std::fs::canonicalize(dir.join(sub)) {
            v.push(c);
        }
    }
    if let Ok(rd) = std::fs::read_dir(dir.join("game/dlc-301")) {
        for e in rd.flatten() {
            if let Ok(c) = std::fs::canonicalize(e.path().join("romfs")) {
                v.push(c);
            }
        }
    }
    v
}

/// "The game stopped: <cause>" from a crash report whose first line is "LIKELY CAUSE: <cause>" (runtime crash_set_hint), else None.
fn likely_cause(report: &str) -> Option<String> {
    let cause = report.lines().next()?.strip_prefix("LIKELY CAUSE: ")?.trim();
    (!cause.is_empty()).then(|| format!("The game stopped: {cause}"))
}

/// The explanation in fefw_fatal.txt: the text after its first line (a heading), on one line.
fn fatal_message(text: &str) -> String {
    let body = text.split_once('\n').map_or(text, |(_, rest)| rest);
    body.split_whitespace().collect::<Vec<_>>().join(" ")
}

pub fn open_with_shell(path: &Path) -> Result<(), String> {
    let mut c = Command::new(if cfg!(windows) { "explorer.exe" } else { "xdg-open" });
    crate::setup::host_env(&mut c);
    #[cfg(windows)]
    {
        // explorer.exe rejects forward slashes (from dump::fwd / launcher.json) and \\?\ prefixes,
        // silently falling back to opening Documents. Always pass a clean backslash Windows path.
        let clean = path.to_string_lossy().replace('/', "\\");
        let clean = clean.strip_prefix(r"\\?\").unwrap_or(&clean);
        c.arg(clean);
    }
    #[cfg(not(windows))]
    {
        c.arg(path);
    }
    c.spawn().map(|_| ()).map_err(|e| format!("Could not open {}: {}", path.display(), e))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fatal_file_gives_its_explanation() {
        let t = "fefw cannot find the game's files.\n\nThe game's files cannot be read:\n  /x/romfs\n\nRun Set up again.\n";
        assert_eq!(fatal_message(t), "The game's files cannot be read: /x/romfs Run Set up again.");
        assert_eq!(fatal_message(""), "");
        assert_eq!(likely_cause("LIKELY CAUSE: the files are incomplete.\n\nHOST EXCEPTION").as_deref(), Some("The game stopped: the files are incomplete."));
        assert_eq!(likely_cause("HOST EXCEPTION 0xC0000005\n"), None);
    }

    #[test]
    fn folders_outside_the_container_are_mounted() {
        let p = |s: &str| PathBuf::from(s);
        let home = p("/home/me");
        let dirs = [p("/home/me/fefw"), p("/cracks/ROMs/FEFW/romfs"), p("/cracks/ROMs/FEFW/exefs"), p("/cracks/ROMs"), p("/mnt/sd/x"), p("/run/media/me/sd")];
        assert_eq!(container_mounts(&dirs, Some(&home)).as_deref(), Some("/cracks/ROMs"));
        assert_eq!(container_mounts(&[p("/home/me/a"), p("/media/b"), p("/a:b")], Some(&home)), None);
        assert_eq!(container_mounts(&[p("/games/r"), p("/srv/d")], None).as_deref(), Some("/games/r:/srv/d"));
    }

    #[test]
    fn a_runner_setting_is_split_into_words() {
        if cfg!(windows) {
            assert!(runner("wine").unwrap().is_empty());
        } else {
            assert_eq!(runner("  env WINEPREFIX=/p  wine ").unwrap(), ["env", "WINEPREFIX=/p", "wine"]);
            assert_eq!(runner(r#""/s/Proton - Experimental/proton" run"#).unwrap(), ["/s/Proton - Experimental/proton", "run"]);
            assert_eq!(runner(r"/a\ b/wine '' x").unwrap(), ["/a b/wine", "", "x"]);
            assert!(is_umu(&words("env GAMEID=1 /usr/bin/umu-run")));
            assert!(is_umu(&words("env -u WINEPREFIX -i umu-run")));
            assert!(is_umu(&words("PROTONPATH=/p umu-run")));
            assert_eq!(words(r#""C:\games" "a\"b""#), [r"C:\games", r#"a"b"#]);
            assert!(!is_umu(&words("wine")));
            let vdf = "\"path\"\t\t\"/mnt/a b\"\n  \"require_tool_appid\" \"1628350\"\n";
            assert_eq!(vdf_values(vdf, "path"), ["/mnt/a b"]);
            assert_eq!(vdf_values(vdf, "require_tool_appid"), ["1628350"]);
        }
    }

    #[test]
    fn refresh_runtime_dll_takes_the_payload_copy() {
        let root = std::env::temp_dir().join(format!("xc2-play-dll-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let app = root.join("app");
        std::fs::create_dir_all(app.join("runtime")).unwrap();
        // the copy beside the exe is the old one; the payload's is newer
        std::fs::write(root.join("xc2_rt.dll"), b"old").unwrap();
        std::thread::sleep(std::time::Duration::from_millis(20));
        std::fs::write(app.join("runtime/xc2_rt.dll"), b"new!").unwrap();
        refresh_runtime_dll(&app, &root);
        assert_eq!(std::fs::read(root.join("xc2_rt.dll")).unwrap(), b"new!", "app/runtime is the source");

        // a runtime/ folder at the root is not the source any more: a newer copy there must not be picked up
        std::fs::create_dir_all(root.join("runtime")).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(20));
        std::fs::write(root.join("runtime/xc2_rt.dll"), b"residue").unwrap();
        refresh_runtime_dll(&app, &root);
        assert_eq!(std::fs::read(root.join("xc2_rt.dll")).unwrap(), b"new!", "the root runtime/ is ignored");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn package_command_drops_a_stale_preload_pack() {
        let root = std::env::temp_dir().join(format!("xc2-play-pack-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("shader_cache")).unwrap();
        std::fs::write(root.join("shader_cache/spirv.preload.pack"), b"pack").unwrap();
        std::fs::write(root.join("shader_cache/spirv.preload.pack.new"), b"a killed prefill").unwrap();
        let app = root.join("app");
        let _ = package_command(&app, &root, &root.join("xc2_boot.exe"), &[]);
        assert!(!root.join("shader_cache/spirv.preload.pack").exists(), "a pack older than a replaced shader hides it");
        assert!(!root.join("shader_cache/spirv.preload.pack.new").exists(), "a killed prefill leaves a 48 MB half file");
        let _ = std::fs::remove_dir_all(&root);
    }
    #[test]
    fn package_command_hands_the_log_path_over_as_an_environment_value() {
        // NXRT_LOG outranks [log] path in log.cpp, and an install set up before 9d1df2b still has that key pinned in
        // its nxrt.ini: without the environment value every session of an old install overwrites one nxrt.log.
        let root = std::env::temp_dir().join(format!("xc2-play-log-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let app = root.join("app");
        let cmd = package_command(&app, &root, &root.join("xc2_boot.exe"), &[]);
        let mut env_log = None;
        for (k, v) in cmd.get_envs() {
            if k.to_string_lossy() == "NXRT_LOG" {
                env_log = v.map(|v| v.to_string_lossy().into_owned());
            }
        }
        let log = env_log.expect("NXRT_LOG must be set beside --log");
        let want = crate::dump::game_path(&root.join("work").join("logs"));
        assert!(log.starts_with(&want), "the session log goes under work/logs: {log}");
        assert!(log.ends_with(".log"), "one file per session: {log}");
        let args: Vec<String> = cmd.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
        let i = args.iter().position(|a| a == "--log").expect("--log stays for a runtime that only knows the argument");
        assert_eq!(args[i + 1], log, "both name the same file");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn package_command_prepends_runner_and_converts_paths() {
        let root = std::env::temp_dir().join(format!("xc2-play-runner-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let app = root.join("app");
        let exe = root.join("xc2_boot.exe");
        let runner_words = vec!["wine64".to_string(), "--flag".to_string()];
        let cmd = package_command(&app, &root, &exe, &runner_words);
        assert_eq!(cmd.get_program().to_string_lossy(), "wine64");
        let args: Vec<String> = cmd.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
        assert_eq!(args[0], "--flag");
        assert_eq!(args[1], crate::dump::game_path(&exe));
        assert!(args.contains(&"--exefs".to_string()));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn ini_fps_maps_to_30_or_60_hz() {
        let dir = std::env::temp_dir().join(format!("xc2-play-fps-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let ini = dir.join(crate::settings::GAME_INI);
        assert_eq!(fps_env_for_dir(&dir), ("60".into(), "60".into()));
        std::fs::write(&ini, "[xc2]\nfps = 0\n").unwrap();
        assert_eq!(fps_env_for_dir(&dir), ("0".into(), "30".into()));
        std::fs::write(&ini, "[xc2]\nfps = 30\n").unwrap();
        assert_eq!(fps_env_for_dir(&dir), ("0".into(), "30".into()));
        std::fs::write(&ini, "[xc2]\nfps = 90\n").unwrap();
        assert_eq!(fps_env_for_dir(&dir), ("90".into(), "90".into()));
        std::fs::write(&ini, "[xc2]\nfps = 120\n").unwrap();
        assert_eq!(fps_env_for_dir(&dir), ("120".into(), "120".into()));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
