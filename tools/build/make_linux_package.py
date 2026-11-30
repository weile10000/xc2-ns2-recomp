#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the native Linux release package + AppImage + cross-compiled Windows runtime DLL.

    python3 tools/build/make_linux_package.py
    python3 tools/build/make_linux_package.py --allow-no-ffmpeg

Outputs under <repo>/xc2/build/release/ (all git-ignored):
    XC2-package-dist-<version>-linux-x64/        staged flat package directory
    XC2-package-dist-<version>-linux-x64.tar.gz redistributable archive
    XC2-package-dist-<version>-linux-x64.tar.gz.sha256

Build host prerequisites (checked upfront; only required at build time):
    cargo/rustc, node/npm, dotnet, nasm, clang-cl, lld-link, llvm-lib, llvm-mt,
    llvm-rc, llvm-nm, cmake, ninja, patch, patchelf, xwin, spirv-val, fuse2, gtk/webkit2gtk.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "xc2" / "build" / "release" / "linux-cache"

# Pinned third-party runtime & bundled tool versions
OGG_URL = "https://downloads.xiph.org/releases/ogg/libogg-1.3.5.tar.gz"
OGG_SHA256 = "0eb4b4b9420a0f51db142ba3f9c64b333f826532dc0f48c6410ae51f4799b664"

VORBIS_URL = "https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.gz"
VORBIS_SHA256 = "0e982409a9c3fc82ee06e08205b1355e5c6aa4c36bca58146ef399621b0ce5ab"

LIBVPX_URL = "https://github.com/webmproject/libvpx/archive/refs/tags/v1.16.0.tar.gz"
LIBVPX_SHA256 = "7a479a3c66b9f5d5542a4c6a1b7d3768a983b1e5c14c60a9396edc9b649e015c"

FFMPEG_URLS = [
    (
        "ffmpeg-master-latest-win64-gpl-shared.zip",
        "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl-shared.zip",
    ),
    (
        "ffmpeg-n8.1-latest-win64-gpl-shared-8.1.zip",
        "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-gpl-shared-8.1.zip",
    ),
]

ZIG_URL = "https://ziglang.org/download/0.17.0/zig-x86_64-linux-0.17.0.tar.xz"
ZIG_SHA256 = "1cbe9df9f27e6b78d14ccbca43b6703a404ef79ef1c463de901d7f088d4e2026"

PYTHON_STANDALONE_URL = (
    "https://github.com/astral-sh/python-build-standalone/releases/download/20261124/"
    "cpython-3.13.18%2B20261124-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz"
)
PYTHON_STANDALONE_SHA256 = "b56ceb4fc1d8f0c49b7bd4dc91cd176bad7b86a88b9fc509bae6b10b3ee36692"


def say(msg):
    print(msg, flush=True)


def run(cmd, cwd=None, env=None, check=True, capture=False):
    say("  $ " + " ".join(str(c) for c in cmd))
    res = subprocess.run(
        [str(c) for c in cmd],
        cwd=str(cwd) if cwd else None,
        env=env,
        text=capture,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.STDOUT if capture else None,
    )
    if check and res.returncode != 0:
        if capture and res.stdout:
            print(res.stdout)
        raise RuntimeError(f"command exited {res.returncode}: {cmd[0]}")
    return res


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def download(url, dest, expected_sha256=None):
    dest = Path(dest)
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.is_file():
        if not expected_sha256 or sha256_file(dest) == expected_sha256.lower():
            return dest
        dest.unlink()
    say(f"downloading {url}")
    tmp = dest.with_suffix(dest.suffix + ".part")
    req = urllib.request.Request(url, headers={"User-Agent": "xc2-ns2-recomp-builder/1.0"})
    with urllib.request.urlopen(req, timeout=180) as resp, open(tmp, "wb") as out:
        shutil.copyfileobj(resp, out)
    if expected_sha256:
        got = sha256_file(tmp)
        if got != expected_sha256.lower():
            tmp.unlink(missing_ok=True)
            raise RuntimeError(f"SHA-256 mismatch for {url}: got {got}, expected {expected_sha256}")
    tmp.replace(dest)
    return dest


def extract_archive(archive, dest_dir):
    archive = Path(archive)
    dest_dir = Path(dest_dir)
    if dest_dir.exists():
        shutil.rmtree(dest_dir)
    dest_dir.mkdir(parents=True, exist_ok=True)
    name = archive.name.lower()
    if name.endswith(".zip"):
        with zipfile.ZipFile(archive, "r") as z:
            z.extractall(dest_dir)
    else:
        with tarfile.open(archive, "r:*") as t:
            t.extractall(dest_dir, filter="tar")


def find_single_root(parent):
    kids = [p for p in Path(parent).iterdir() if p.is_dir()]
    return kids[0] if len(kids) == 1 else Path(parent)


def build_env():
    env = os.environ.copy()
    cargo_bin = str(Path.home() / ".cargo" / "bin")
    env["PATH"] = cargo_bin + os.pathsep + env.get("PATH", "")
    # Avoid inheriting AppImage vars if run inside another AppImage shell
    for k in ("APPDIR", "APPIMAGE", "PYTHONHOME"):
        env.pop(k, None)
    return env


def require_tools(env):
    needed = [
        "clang-cl",
        "lld-link",
        "llvm-lib",
        "llvm-mt",
        "llvm-rc",
        "llvm-nm",
        "cmake",
        "ninja",
        "nasm",
        "patch",
        "patchelf",
        "git",
        "dotnet",
        "npm",
        "cargo",
        "xwin",
        "spirv-val",
    ]
    missing = [t for t in needed if not shutil.which(t, path=env.get("PATH"))]
    if missing:
        raise RuntimeError("Missing build-host tool(s): " + ", ".join(missing))


def load_deps_lock():
    data = json.loads((ROOT / "tools" / "setup" / "deps.lock.json").read_text(encoding="utf-8"))
    return {s["name"]: s for s in data.get("sources", [])}


# ---- Stage 0: Third-party sources ----------------------------------------------------------------

def stage_sources(env, skip=False):
    if skip:
        say("\n[Stage 0] skipped (--skip-sources)")
        return
    say("\n[Stage 0] Staging third-party build sources")
    deps = load_deps_lock()
    dl = CACHE / "downloads"

    # 1. nxrecomp (with xc2ns2 profile + patches)
    nx_dst = ROOT / "third_party" / "nxrecomp"
    if not (nx_dst / "recomp" / "include" / "nxrecomp" / "ctx.h").is_file():
        spec = deps["nxrecomp"]
        tgz = download(spec["url"], dl / "nxrecomp.tar.gz", spec["sha256"])
        tmp = CACHE / "tmp_nxrecomp"
        extract_archive(tgz, tmp)
        src_root = find_single_root(tmp)
        if not (src_root / "recomp" / "include" / "nxrecomp" / "ctx.h").is_file():
            src_root = tmp
        if nx_dst.exists():
            shutil.rmtree(nx_dst)
        shutil.copytree(src_root, nx_dst, symlinks=True)
        shutil.rmtree(tmp, ignore_errors=True)
    say(f"  ok    nxrecomp -> {nx_dst}")

    # 2. Ryubing sources -> third_party/fefw-recomp/tools/shaders/third_party/ryubing
    ryu_dst = ROOT / "third_party" / "fefw-recomp" / "tools" / "shaders" / "third_party" / "ryubing"
    if not (ryu_dst / "src" / "Ryujinx.Graphics.Shader" / "Ryujinx.Graphics.Shader.csproj").is_file():
        spec = deps["ryubing"]
        tgz = download(spec["url"], dl / "ryubing.tar.gz", spec["sha256"])
        tmp = CACHE / "tmp_ryubing"
        extract_archive(tgz, tmp)
        ryu_src = find_single_root(tmp)
        if not (ryu_src / "src" / "Ryujinx.Common").is_dir():
            ryu_src = tmp / "ryubing"
        if ryu_dst.exists():
            shutil.rmtree(ryu_dst)
        (ryu_dst / "src").mkdir(parents=True, exist_ok=True)
        for proj in ("Ryujinx.Common", "Spv.Generator", "Ryujinx.Graphics.Shader"):
            shutil.copytree(
                ryu_src / "src" / proj,
                ryu_dst / "src" / proj,
                ignore=shutil.ignore_patterns("obj", "bin"),
            )
        for fname in ("Directory.Build.props", "Directory.Packages.props", "global.json", "nuget.config", "LICENSE.txt"):
            if (ryu_src / fname).is_file():
                shutil.copy2(ryu_src / fname, ryu_dst / fname)
        shutil.rmtree(tmp, ignore_errors=True)
    say(f"  ok    ryubing -> {ryu_dst}")

    # 3. astc-encoder + bc7enc_rdo -> third_party/fefw-recomp/tools/textures/third_party
    tex_tp = ROOT / "third_party" / "fefw-recomp" / "tools" / "textures" / "third_party"
    tex_tp.mkdir(parents=True, exist_ok=True)
    for key, dirname in (("astc-encoder", "astc-encoder"), ("bc7enc_rdo", "bc7enc_rdo")):
        spec = deps[key]
        dst = tex_tp / dirname
        if not dst.exists():
            run(["git", "clone", spec["url"], str(dst)], env=env)
            run(["git", "-C", str(dst), "checkout", spec["ref"]], env=env)
        say(f"  ok    {key} ({spec['ref']}) -> {dst}")


# ---- Stage 1: Cross-compile Windows x64 xc2_rt.dll + media deps ---------------------------------

def _ensure_xwin_case_symlinks(xwin_dir):
    """Add symlinks inside xwin include dirs for any mixed-case #include in xc2/ or third_party/."""
    inc_dirs = [
        xwin_dir / "crt" / "include",
        xwin_dir / "sdk" / "include" / "ucrt",
        xwin_dir / "sdk" / "include" / "um",
        xwin_dir / "sdk" / "include" / "shared",
        xwin_dir / "sdk" / "include" / "winrt",
        xwin_dir / "sdk" / "include" / "cppwinrt",
    ]
    by_low = {}
    for d in inc_dirs:
        if not d.is_dir():
            continue
        for p in d.rglob("*"):
            if p.is_file() or p.is_symlink():
                rel = p.relative_to(d).as_posix()
                by_low.setdefault(rel.lower(), []).append((d, rel, p))

    inc_re = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
    added = 0
    for tree in (ROOT / "xc2", ROOT / "third_party" / "fefw-recomp"):
        if not tree.is_dir():
            continue
        for src in tree.rglob("*"):
            if src.suffix.lower() not in (".c", ".cpp", ".cc", ".h", ".hpp", ".rc"):
                continue
            try:
                txt = src.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue
            for m in inc_re.findall(txt):
                norm = m.replace("\\", "/")
                low = norm.lower()
                if low not in by_low:
                    continue
                if any((d / norm).exists() for d, _, _ in by_low[low]):
                    continue
                d, _, target = by_low[low][0]
                link = d / norm
                link.parent.mkdir(parents=True, exist_ok=True)
                if not link.exists():
                    os.symlink(os.path.relpath(target, link.parent), link)
                    by_low[low].append((d, norm, link))
                    added += 1
    if added:
        say(f"  ok    added {added} case-folding header symlink(s) in {xwin_dir}")


def ensure_xwin(env):
    xwin_dir = CACHE / "xwin"
    if not (xwin_dir / "crt" / "include").is_dir() or not (xwin_dir / "sdk" / "include" / "um").is_dir():
        say("  splatting Windows SDK / CRT with xwin...")
        xwin_cache = CACHE / "xwin-dl"
        xwin_cache.mkdir(parents=True, exist_ok=True)
        run(
            [
                "xwin",
                "--accept-license",
                "--arch",
                "x86_64",
                "--cache-dir",
                str(xwin_cache),
                "splat",
                "--include-debug-libs",
                "--output",
                str(xwin_dir),
            ],
            env=env,
        )
    _ensure_xwin_case_symlinks(xwin_dir)
    env["XWIN_DIR"] = str(xwin_dir)
    say(f"  ok    XWIN_DIR -> {xwin_dir}")
    return xwin_dir


def build_vorbis_static(env, toolchain_file, jobs):
    install = CACHE / "vorbis-install"
    if (install / "lib" / "vorbis.lib").is_file() and (install / "lib" / "ogg.lib").is_file():
        say(f"  ok    ogg.lib + vorbis.lib cached -> {install}")
        return install

    dl = CACHE / "downloads"
    ogg_tgz = download(OGG_URL, dl / "ogg-1.3.5.tar.gz", OGG_SHA256)
    vorbis_tgz = download(VORBIS_URL, dl / "vorbis-1.3.7.tar.gz", VORBIS_SHA256)

    ogg_src_wrap = CACHE / "src" / "ogg"
    extract_archive(ogg_tgz, ogg_src_wrap)
    ogg_src = find_single_root(ogg_src_wrap)
    ogg_bld = CACHE / "build" / "ogg"
    shutil.rmtree(ogg_bld, ignore_errors=True)
    run(
        [
            "cmake",
            "-S",
            str(ogg_src),
            "-B",
            str(ogg_bld),
            "-G",
            "Ninja",
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain_file}",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_SHARED_LIBS=OFF",
            "-DBUILD_TESTING=OFF",
            "-DINSTALL_DOCS=OFF",
            "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
            f"-DCMAKE_INSTALL_PREFIX={install}",
        ],
        env=env,
    )
    run(["cmake", "--build", str(ogg_bld), "--parallel", str(jobs)], env=env)
    run(["cmake", "--install", str(ogg_bld)], env=env)

    vorbis_src_wrap = CACHE / "src" / "vorbis"
    extract_archive(vorbis_tgz, vorbis_src_wrap)
    vorbis_src = find_single_root(vorbis_src_wrap)
    vorbis_bld = CACHE / "build" / "vorbis"
    shutil.rmtree(vorbis_bld, ignore_errors=True)
    run(
        [
            "cmake",
            "-S",
            str(vorbis_src),
            "-B",
            str(vorbis_bld),
            "-G",
            "Ninja",
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain_file}",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_SHARED_LIBS=OFF",
            "-DBUILD_TESTING=OFF",
            "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
            f"-DCMAKE_PREFIX_PATH={install}",
            f"-DOGG_INCLUDE_DIR={install / 'include'}",
            f"-DOGG_LIBRARY={install / 'lib' / 'ogg.lib'}",
            f"-DCMAKE_INSTALL_PREFIX={install}",
        ],
        env=env,
    )
    run(["cmake", "--build", str(vorbis_bld), "--parallel", str(jobs)], env=env)
    run(["cmake", "--install", str(vorbis_bld)], env=env)
    if not (install / "lib" / "vorbis.lib").is_file() or not (install / "lib" / "ogg.lib").is_file():
        raise RuntimeError("ogg/vorbis static build did not produce ogg.lib + vorbis.lib")
    say(f"  ok    ogg.lib + vorbis.lib built -> {install}")
    return install


def build_libvpx_static(env, xwin_dir, jobs):
    install = CACHE / "vpx-install"
    if (install / "lib" / "vpx.lib").is_file() and (install / "include" / "vpx" / "vpx_decoder.h").is_file():
        say(f"  ok    vpx.lib cached -> {install}")
        return install

    dl = CACHE / "downloads"
    vpx_tgz = download(LIBVPX_URL, dl / "libvpx-1.16.0.tar.gz", LIBVPX_SHA256)
    vpx_src_wrap = CACHE / "src" / "libvpx"
    extract_archive(vpx_tgz, vpx_src_wrap)
    vpx_src = find_single_root(vpx_src_wrap)
    vpx_bld = CACHE / "build" / "libvpx"
    shutil.rmtree(vpx_bld, ignore_errors=True)
    vpx_bld.mkdir(parents=True, exist_ok=True)

    cfg_env = env.copy()
    cfg_env["AS"] = "nasm"
    run(
        [
            str(vpx_src / "configure"),
            "--target=x86_64-win64-vs17",
            "--enable-static-msvcrt",
            "--disable-examples",
            "--disable-tools",
            "--disable-docs",
            "--disable-unit-tests",
            "--disable-vp8-encoder",
            "--disable-vp9-encoder",
        ],
        cwd=vpx_bld,
        env=cfg_env,
    )
    # Generate config headers + vpx.vcxproj without invoking MSBuild
    run(["make", "-j1", "vpx_config.h", "vpx_config.asm", "vpx_scale_rtcd.h", "vpx_dsp_rtcd.h", "vp8_rtcd.h", "vp9_rtcd.h", "vpx_version.h", "vpx.vcxproj"], cwd=vpx_bld, env=cfg_env)

    vcxproj = vpx_bld / "vpx.vcxproj"
    if not vcxproj.is_file():
        raise RuntimeError("libvpx configure/make did not generate vpx.vcxproj")

    tree = ET.parse(vcxproj)
    ns = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}
    c_sources = []
    asm_sources = []
    for elem in tree.findall(".//ms:ClCompile", ns):
        inc = elem.attrib.get("Include", "").replace("\\", "/")
        if inc.endswith(".c"):
            c_sources.append(inc)
    for tag in ("YASM", "NASM", "CustomBuild"):
        for elem in tree.findall(f".//ms:{tag}", ns):
            inc = elem.attrib.get("Include", "").replace("\\", "/")
            if inc.endswith(".asm"):
                asm_sources.append(inc)
    if not c_sources:
        raise RuntimeError("vpx.vcxproj listed no C sources")

    xwin_inc = [
        f"-imsvc{xwin_dir / 'crt' / 'include'}",
        f"-imsvc{xwin_dir / 'sdk' / 'include' / 'ucrt'}",
        f"-imsvc{xwin_dir / 'sdk' / 'include' / 'um'}",
        f"-imsvc{xwin_dir / 'sdk' / 'include' / 'shared'}",
    ]
    common_inc = [f"-I{vpx_bld}", f"-I{vpx_src}"]
    obj_root = vpx_bld / "objs"
    obj_root.mkdir(parents=True, exist_ok=True)
    tasks = []
    objs = []

    def resolve_src(rel):
        p1 = vpx_bld / rel
        if p1.is_file():
            return p1
        p2 = vpx_src / rel
        if p2.is_file():
            return p2
        raise FileNotFoundError(f"libvpx source not found: {rel}")

    for rel in c_sources:
        src = resolve_src(rel)
        safe = rel.lstrip("./").replace("/", "__")
        obj = obj_root / (safe + ".obj")
        objs.append(obj)
        low = src.name.lower()
        isa = []
        if "avx512" in low:
            isa = ["-mavx512f", "-mavx512cd", "-mavx512bw", "-mavx512dq", "-mavx512vl"]
        elif "avx2" in low:
            isa = ["-mavx2"]
        elif "_avx" in low:
            isa = ["-mavx"]
        elif "sse4" in low:
            isa = ["-msse4.2"]
        elif "ssse3" in low:
            isa = ["-mssse3"]
        elif "sse3" in low:
            isa = ["-msse3"]
        cmd = [
            "clang-cl",
            "--target=x86_64-pc-windows-msvc",
            "-fms-compatibility-version=19.44",
            "/MT",
            "/O2",
            "/Brepro",
            "/nologo",
            "/W0",
            "-D_CRT_SECURE_NO_WARNINGS",
            *isa,
            *xwin_inc,
            *common_inc,
            "/c",
            str(src),
            f"/Fo{obj}",
        ]
        tasks.append(cmd)

    for rel in asm_sources:
        src = resolve_src(rel)
        safe = rel.lstrip("./").replace("/", "__")
        obj = obj_root / (safe + ".obj")
        objs.append(obj)
        cmd = [
            "nasm",
            "-f",
            "win64",
            "-I" + str(vpx_bld) + "/",
            "-I" + str(vpx_src) + "/",
            "-o",
            str(obj),
            str(src),
        ]
        tasks.append(cmd)

    say(f"  compiling {len(c_sources)} C + {len(asm_sources)} ASM units for vpx.lib ({jobs} jobs)...")

    def run_one(cmd):
        res = subprocess.run(cmd, env=env, capture_output=True, text=True)
        if res.returncode != 0:
            return res.returncode, " ".join(cmd) + "\n" + res.stdout + res.stderr
        return 0, ""

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for rc, err in ex.map(run_one, tasks):
            if rc != 0:
                raise RuntimeError("libvpx compile failed:\n" + err)

    (install / "lib").mkdir(parents=True, exist_ok=True)
    (install / "include" / "vpx").mkdir(parents=True, exist_ok=True)
    vpx_lib = install / "lib" / "vpx.lib"
    vpx_lib.unlink(missing_ok=True)
    rsp = vpx_bld / "vpx_lib.rsp"
    rsp.write_text("\n".join(f'"{o}"' for o in objs) + "\n", encoding="utf-8")
    run(["llvm-lib", "/nologo", f"/OUT:{vpx_lib}", f"@{rsp}"], env=env)
    for h in (vpx_src / "vpx").glob("*.h"):
        shutil.copy2(h, install / "include" / "vpx" / h.name)
    for h in ("vpx_config.h", "vpx_version.h"):
        if (vpx_bld / h).is_file():
            shutil.copy2(vpx_bld / h, install / "include" / "vpx" / h)
    say(f"  ok    vpx.lib built ({vpx_lib.stat().st_size / 1048576:.1f} MB) -> {install}")
    return install


def ensure_ffmpeg(env, allow_no_ffmpeg=False):
    override = env.get("NXRT_FFMPEG_DIR", "").strip()
    if override and Path(override, "lib", "avcodec.lib").is_file():
        say(f"  ok    FFmpeg from NXRT_FFMPEG_DIR -> {override}")
        return Path(override)

    ff_root = CACHE / "ffmpeg"
    if ff_root.is_dir():
        existing = list(ff_root.glob("**/lib/avcodec.lib"))
        if existing:
            found = existing[0].parent.parent
            say(f"  ok    FFmpeg cached -> {found}")
            return found

    if allow_no_ffmpeg:
        say("  skip  FFmpeg (--allow-no-ffmpeg)")
        return None

    dl = CACHE / "downloads"
    last_err = None
    for fname, url in FFMPEG_URLS:
        try:
            z = download(url, dl / fname)
            tmp = CACHE / "ffmpeg"
            extract_archive(z, tmp)
            libs = list(tmp.glob("**/lib/avcodec.lib"))
            if not libs:
                raise RuntimeError(f"FFmpeg zip {fname} contains no lib/avcodec.lib")
            found = libs[0].parent.parent
            say(f"  ok    FFmpeg downloaded -> {found}")
            return found
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"Could not obtain FFmpeg Win64 GPL shared build: {last_err}")


def stage_runtime_dll(env, jobs, allow_no_ffmpeg=False):
    say("\n[Stage 1] Cross-compiling xc2_rt.dll + xc2_rt.lib (Windows x64 MSVC via clang-cl + xwin)")
    xwin_dir = ensure_xwin(env)
    toolchain = ROOT / "tools" / "build" / "cmake" / "xwin-msvc.cmake"
    vorbis_dir = build_vorbis_static(env, toolchain, jobs)
    vpx_dir = build_libvpx_static(env, xwin_dir, jobs)
    ffmpeg_dir = ensure_ffmpeg(env, allow_no_ffmpeg=allow_no_ffmpeg)

    deps_dir = CACHE / "nxrt-deps"
    deps_dir.mkdir(parents=True, exist_ok=True)
    bld = ROOT / "xc2" / "build" / "release" / "dll"
    cfg_cmd = [
        "cmake",
        "-S",
        str(ROOT / "xc2" / "release"),
        "-B",
        str(bld),
        "-G",
        "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DNXRT_DEPS_DIR={deps_dir}",
        f"-DNXRT_VORBIS_ROOT={vorbis_dir}",
        f"-DNXRT_LIBVPX_ROOT={vpx_dir}",
    ]
    if ffmpeg_dir:
        cfg_cmd.append(f"-DNXRT_FFMPEG_DIR={ffmpeg_dir}")
    cfg_res = run(cfg_cmd, env=env, capture=True)
    print(cfg_res.stdout, end="", flush=True)
    if "nxrt: libvpx " not in cfg_res.stdout or "nxrt: libvorbis " not in cfg_res.stdout:
        raise RuntimeError("CMake configure did not detect both libvpx and libvorbis!")
    if ffmpeg_dir and "nxrt: hardware movie decoder from FFmpeg" not in cfg_res.stdout:
        raise RuntimeError("CMake configure did not detect FFmpeg!")
    run(["cmake", "--build", str(bld), "--target", "xc2_rt", "--parallel", str(jobs)], env=env)

    dll = bld / "xc2_rt.dll"
    lib = bld / "xc2_rt.lib"
    if not dll.is_file() or not lib.is_file():
        raise RuntimeError(f"xc2_rt.dll / xc2_rt.lib missing after build in {bld}")
    say(f"  ok    xc2_rt.dll ({dll.stat().st_size / 1048576:.1f} MB) + xc2_rt.lib")
    return dll, lib, ffmpeg_dir


# ---- Stage 2: Native Linux spirv_harness ---------------------------------------------------------

def stage_harness(env):
    say("\n[Stage 2] Publishing native Linux self-contained spirv_harness")
    csproj = ROOT / "third_party" / "fefw-recomp" / "tools" / "shaders" / "harness" / "SpirvHarness.csproj"
    pub = CACHE / "spirv_harness"
    shutil.rmtree(pub, ignore_errors=True)
    run(
        [
            "dotnet",
            "publish",
            str(csproj),
            "-c",
            "Release",
            "-r",
            "linux-x64",
            "--self-contained",
            "true",
            "-p:PublishSingleFile=false",
            "-o",
            str(pub),
        ],
        env=env,
    )
    exe = pub / "spirv_harness"
    if not exe.is_file():
        raise RuntimeError(f"dotnet publish produced no {exe}")
    say(f"  ok    spirv_harness published -> {pub}")
    return pub


# ---- Stage 3: Build AppImage ---------------------------------------------------------------------

def stage_appimage(env, skip=False):
    launcher_dir = ROOT / "launcher"
    bundle_dir = launcher_dir / "src-tauri" / "target" / "release" / "bundle" / "appimage"
    if skip:
        imgs = sorted(bundle_dir.glob("*.AppImage"))
        if imgs:
            say(f"\n[Stage 3] reused AppImage (--skip-appimage): {imgs[-1]}")
            return imgs[-1]
        raise RuntimeError("--skip-appimage set, but no *.AppImage found")

    say("\n[Stage 3] Building xc2-launcher.AppImage")
    app_env = env.copy()
    app_env["NO_STRIP"] = "true"
    app_env["APPIMAGE_EXTRACT_AND_RUN"] = "1"
    run(["npm", "ci"], cwd=launcher_dir, env=app_env)
    run(["npx", "tauri", "build", "--bundles", "appimage"], cwd=launcher_dir, env=app_env)

    imgs = sorted(bundle_dir.glob("*.AppImage"), key=lambda p: p.stat().st_mtime)
    if not imgs:
        raise RuntimeError(f"tauri build produced no .AppImage in {bundle_dir}")
    img = imgs[-1]
    say(f"  ok    AppImage built ({img.stat().st_size / 1048576:.1f} MB) -> {img}")
    return img


# ---- Stage 4: Assemble package tree --------------------------------------------------------------

def copy_spirv_val(out_dir, env):
    src = Path(shutil.which("spirv-val", path=env.get("PATH")) or "")
    if not src.is_file():
        raise RuntimeError("spirv-val not found on PATH")
    dst_dir = out_dir / "tools" / "spirv-val"
    dst_dir.mkdir(parents=True, exist_ok=True)
    dst_bin = dst_dir / "spirv-val"
    shutil.copy2(src, dst_bin)
    os.chmod(dst_bin, 0o755)

    ldd = run(["ldd", str(src)], env=env, capture=True)
    copied_libs = []
    for line in ldd.stdout.splitlines():
        if "=>" not in line:
            continue
        left, right = line.split("=>", 1)
        soname = left.strip()
        target = right.strip().split(" ")[0]
        if "SPIRV-Tools" in soname and target.startswith("/") and Path(target).is_file():
            dst_lib = dst_dir / Path(target).name
            shutil.copy2(target, dst_lib)
            os.chmod(dst_lib, 0o755)
            copied_libs.append(dst_lib)
            # Ensure DT_NEEDED soname symlink exists if different from file name
            need_path = dst_dir / soname
            if not need_path.exists():
                os.symlink(dst_lib.name, need_path)

    run(["patchelf", "--set-rpath", "$ORIGIN", str(dst_bin)], env=env)
    for lib in copied_libs:
        run(["patchelf", "--set-rpath", "$ORIGIN", str(lib)], env=env)

    apache = ROOT / "licenses" / "Apache-2.0.txt"
    if not apache.is_file():
        raise RuntimeError(f"missing {apache}")
    head = (
        "spirv-val - part of SPIRV-Tools, https://github.com/KhronosGroup/SPIRV-Tools\n"
        "Copyright (c) The Khronos Group Inc. Licensed under the Apache License, Version 2.0.\n"
        "Redistributed with its SPIRV-Tools shared library so spirv_harness can validate\n"
        "translated shaders on systems without a Vulkan SDK installed.\n"
        "The full licence text follows.\n\n"
        + "-" * 80
        + "\n\n"
    )
    (dst_dir / "LICENSE.txt").write_text(head + apache.read_text(encoding="utf-8"), encoding="utf-8")
    say(f"  ok    spirv-val + {len(copied_libs)} SPIRV-Tools lib(s) -> {dst_dir}")


def bundle_python(out_dir, env):
    dl = CACHE / "downloads"
    py_tgz = download(PYTHON_STANDALONE_URL, dl / "python-standalone-3.13.18-linux-x64.tar.gz", PYTHON_STANDALONE_SHA256)
    py_dir = out_dir / "tools" / "python"
    tmp = CACHE / "tmp_py"
    extract_archive(py_tgz, tmp)
    src_root = tmp / "python" if (tmp / "python" / "bin").is_dir() else find_single_root(tmp)
    if py_dir.exists():
        shutil.rmtree(py_dir)
    shutil.copytree(src_root, py_dir, symlinks=True)
    shutil.rmtree(tmp, ignore_errors=True)

    py_bin = py_dir / "bin" / "python3"
    if not py_bin.is_file():
        raise RuntimeError(f"relocatable python3 not found at {py_bin}")

    run([str(py_bin), "-m", "pip", "install", "--no-compile", "--no-warn-script-location", "capstone", "lz4", "zstandard"], env=env)

    site_cands = list((py_dir / "lib").glob("python*/site-packages"))
    if not site_cands:
        raise RuntimeError(f"site-packages missing under {py_dir / 'lib'}")
    site = site_cands[0]
    nxsrc = ROOT / "third_party" / "nxrecomp" / "recomp"
    for part in ("nxrecomp", "games"):
        src = nxsrc / part
        if not src.is_dir():
            raise RuntimeError(f"missing {src}")
        dst = site / part
        if dst.exists():
            shutil.rmtree(dst)
        shutil.copytree(src, dst)
    say(f"  ok    bundled Python 3.13 + wheels + nxrecomp -> {py_dir}")


def bundle_zig(out_dir):
    dl = CACHE / "downloads"
    zig_txz = download(ZIG_URL, dl / "zig-x86_64-linux-0.17.0.tar.xz", ZIG_SHA256)
    tmp = CACHE / "tmp_zig"
    extract_archive(zig_txz, tmp)
    src_root = find_single_root(tmp)
    zig_dst = out_dir / "tools" / "build" / "zig"
    if zig_dst.exists():
        shutil.rmtree(zig_dst)
    shutil.copytree(src_root, zig_dst, symlinks=True, ignore=shutil.ignore_patterns("doc"))
    shutil.rmtree(tmp, ignore_errors=True)
    os.chmod(zig_dst / "zig", 0o755)
    say(f"  ok    bundled Zig 0.17.0 -> {zig_dst}")


def assemble_package(env, appimage, dll, lib, ffmpeg_dir, harness_dir):
    conf = json.loads((ROOT / "launcher" / "src-tauri" / "tauri.conf.json").read_text(encoding="utf-8"))
    version = str(conf.get("version", "")).strip()
    if not version:
        raise RuntimeError("tauri.conf.json has no version")

    out_dir = ROOT / "xc2" / "build" / "release" / f"XC2-package-dist-{version}-linux-x64"
    say(f"\n[Stage 4] Assembling flat Linux release package -> {out_dir}")
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Launcher AppImage + metadata
    app_out = out_dir / "xc2-launcher.AppImage"
    shutil.copy2(appimage, app_out)
    os.chmod(app_out, 0o755)
    (out_dir / "PAYLOAD-VERSION").write_text(version + "\n", encoding="ascii")
    shutil.copy2(ROOT / "tools" / "build" / "PACKAGE-README.txt", out_dir / "README.txt")
    notes = sorted((ROOT / "docs").glob("RELEASE-*.md"))
    if notes:
        shutil.copy2(notes[-1], out_dir / "RELEASE-NOTES.md")

    # 2. Runtime DLL + lib + FFmpeg shared DLLs
    rt_dir = out_dir / "runtime"
    rt_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(dll, rt_dir / "xc2_rt.dll")
    shutil.copy2(lib, rt_dir / "xc2_rt.lib")
    lic_dir = out_dir / "licenses"
    lic_dir.mkdir(parents=True, exist_ok=True)
    if ffmpeg_dir:
        ff_copied = 0
        for pat in ("avcodec-*.dll", "avformat-*.dll", "avutil-*.dll", "swresample-*.dll", "swscale-*.dll"):
            for f in (ffmpeg_dir / "bin").glob(pat):
                shutil.copy2(f, rt_dir / f.name)
                ff_copied += 1
        if ff_copied == 0:
            raise RuntimeError(f"no FFmpeg av*/sw* DLLs found in {ffmpeg_dir / 'bin'}")
        if (ffmpeg_dir / "LICENSE.txt").is_file():
            shutil.copy2(ffmpeg_dir / "LICENSE.txt", lic_dir / "FFMPEG-LICENSE.txt")

    # 3. Fonts
    font_src = ROOT / "third_party" / "fefw-recomp" / "runtime" / "assets" / "fonts" / "SourceHanSansSC-Regular.otf"
    if not font_src.is_file():
        raise RuntimeError(f"missing overlay font: {font_src}")
    (out_dir / "fonts").mkdir(parents=True, exist_ok=True)
    shutil.copy2(font_src, out_dir / "fonts" / font_src.name)

    # 4. Bundled tools (Python, Zig, spirv_harness, spirv-val)
    bundle_python(out_dir, env)
    bundle_zig(out_dir)

    har_out = out_dir / "tools" / "spirv_harness"
    shutil.copytree(harness_dir, har_out, ignore=shutil.ignore_patterns("*.pdb"))
    os.chmod(har_out / "spirv_harness", 0o755)
    copy_spirv_val(out_dir, env)

    # 5. Engine + support scripts + lifter inputs
    (out_dir / "engine").mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "tools" / "setup" / "xc2_setup.py", out_dir / "engine" / "xc2_setup.py")
    shutil.copy2(ROOT / "config" / "nxrt.ini.in", out_dir / "engine" / "nxrt.ini.in")

    shutil.copy2(ROOT / "tools" / "report.py", out_dir / "tools" / "report.py")
    sc_out = out_dir / "tools" / "shader-cache"
    sc_out.mkdir(parents=True, exist_ok=True)
    for pyf in (ROOT / "tools" / "shader" / "cache").glob("*.py"):
        shutil.copy2(pyf, sc_out / pyf.name)

    (out_dir / "tools" / "shader").mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "tools" / "shader" / "patch_ds_samplers.py", out_dir / "tools" / "shader" / "patch_ds_samplers.py")
    (out_dir / "tools" / "analysis").mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "tools" / "analysis" / "nup_extract.py", out_dir / "tools" / "analysis" / "nup_extract.py")
    (out_dir / "tools" / "mods").mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "tools" / "mods" / "exefs_patch.py", out_dir / "tools" / "mods" / "exefs_patch.py")

    (out_dir / "xc2" / "sites").mkdir(parents=True, exist_ok=True)
    for sf in (ROOT / "xc2" / "sites").glob("*.txt"):
        shutil.copy2(sf, out_dir / "xc2" / "sites" / sf.name)
    (out_dir / "xc2" / "src").mkdir(parents=True, exist_ok=True)
    for sf in ("xc2_stub.cpp", "xc2_modules.h"):
        shutil.copy2(ROOT / "xc2" / "src" / sf, out_dir / "xc2" / "src" / sf)
    shutil.copytree(
        ROOT / "third_party" / "nxrecomp" / "recomp" / "include",
        out_dir / "third_party" / "nxrecomp" / "recomp" / "include",
    )

    # 6. Licences
    for rel in ("LICENSE", "THIRD_PARTY_NOTICES.md", "licenses/OFL-1.1.txt"):
        s = ROOT / rel
        if s.is_file():
            shutil.copy2(s, lic_dir / s.name)
    bundled_txt = (
        "XC2 NS2 recomp - portable Linux package\n"
        "=======================================\n\n"
        "Run ./xc2-launcher.AppImage. It asks for your own legally dumped copy of the game,\n"
        "recompiles xc2_boot.exe on this PC, and launches it through Proton or Wine.\n\n"
        "Bundled tools:\n"
        "  tools/python         Python 3.13.18 (PSF) with capstone, lz4, zstandard, nxrecomp\n"
        "  tools/spirv_harness  Ryujinx's shader translator (MIT) on self-contained .NET 10\n"
        "  tools/spirv-val      SPIRV-Tools validator (Apache-2.0)\n"
        "  tools/build/zig      Zig 0.17.0 (MIT) + bundled LLVM/lld/libc++ (Apache-2.0 WITH LLVM-exception)\n"
        "  runtime/xc2_rt.dll   this project and the fefw-recomp runtime (GPL-3.0-or-later)\n"
        "  runtime/av*.dll      FFmpeg shared GPL build (GPL-3.0-or-later); see licenses/FFMPEG-LICENSE.txt\n"
    )
    (lic_dir / "BUNDLED_TOOLS.txt").write_text(bundled_txt, encoding="utf-8")

    return out_dir, version


# ---- Stage 5: Verify & archive -------------------------------------------------------------------

def verify_linux_package(out_dir, env, allow_no_ffmpeg=False):
    say(f"\n[Stage 5] Verifying Linux package tree: {out_dir}")
    # 1. update.rs PACKAGE contract + required artifacts
    sentinels = [
        "xc2-launcher.AppImage",
        "runtime/xc2_rt.dll",
        "runtime/xc2_rt.lib",
        "engine/xc2_setup.py",
        "engine/nxrt.ini.in",
        "tools/python/bin/python3",
        "tools/build/zig/zig",
        "tools/spirv_harness/spirv_harness",
        "tools/spirv-val/spirv-val",
        "fonts/SourceHanSansSC-Regular.otf",
        "PAYLOAD-VERSION",
        "README.txt",
    ]
    for rel in sentinels:
        p = out_dir / rel
        if not p.is_file():
            raise RuntimeError(f"Package verification failed: missing {rel}")
    for exe in ("xc2-launcher.AppImage", "tools/python/bin/python3", "tools/build/zig/zig", "tools/spirv_harness/spirv_harness", "tools/spirv-val/spirv-val"):
        if not os.access(out_dir / exe, os.X_OK):
            raise RuntimeError(f"Package verification failed: {exe} is not executable")
    if not allow_no_ffmpeg and not list((out_dir / "runtime").glob("avcodec-*.dll")):
        raise RuntimeError("Package verification failed: missing runtime/avcodec-*.dll")

    # 2. Forbidden leftovers & path leak scan
    forbidden_roots = ("setup_state.tsv", "xc2_boot.exe", "shader_cache", "nup_dump", "exefs", "romfs", "save", "work", "setup.log", "nxrt.ini", "app")
    for name in forbidden_roots:
        if (out_dir / name).exists():
            raise RuntimeError(f"Package verification failed: forbidden install artifact '{name}' in package")
    for f in out_dir.rglob("*"):
        if not f.is_file():
            continue
        rel = f.relative_to(out_dir).as_posix()
        if f.suffix.lower() in (".ilk", ".map", ".dmp") or (f.suffix.lower() == ".pdb" and not rel.startswith("tools/")):
            raise RuntimeError(f"Package verification failed: forbidden debug file '{rel}'")
    home_bytes = str(Path.home()).encode("utf-8")
    dll_bytes = (out_dir / "runtime" / "xc2_rt.dll").read_bytes()
    if home_bytes in dll_bytes:
        raise RuntimeError("Package verification failed: build host $HOME path leaked into runtime/xc2_rt.dll")

    # 3. Smoke tests in clean environment
    clean_env = {"PATH": "/usr/bin:/bin", "HOME": env.get("HOME", "/tmp")}
    py = out_dir / "tools" / "python" / "bin" / "python3"
    run([str(py), "-c", "import capstone, lz4.block, zstandard, nxrecomp; print('py ok')"], env=clean_env)
    run([str(out_dir / "tools" / "spirv-val" / "spirv-val"), "--version"], env=clean_env)
    har_res = run([str(out_dir / "tools" / "spirv_harness" / "spirv_harness"), "--help"], env=clean_env, check=False, capture=True)
    if har_res.returncode not in (0, 2) or "usage: spirv_harness" not in (har_res.stdout or ""):
        raise RuntimeError(f"spirv_harness smoke test failed (rc={har_res.returncode}): {har_res.stdout}")
    say("  ok    spirv_harness usage check")

    # Verify Zig compiles xc2_stub.cpp cleanly and xc2_rt.lib exports what xc2_stub.cpp imports
    zig = out_dir / "tools" / "build" / "zig" / "zig"
    with tempfile.TemporaryDirectory(prefix="xc2-zig-smoke-") as td:
        td_path = Path(td)
        stub_obj = td_path / "xc2_stub.o"
        run(
            [
                str(zig),
                "c++",
                "-target",
                "x86_64-windows-gnu",
                "-std=c++20",
                "-O1",
                f"-I{out_dir / 'third_party' / 'nxrecomp' / 'recomp' / 'include'}",
                f"-I{out_dir / 'xc2' / 'src'}",
                "-c",
                str(out_dir / "xc2" / "src" / "xc2_stub.cpp"),
                "-o",
                str(stub_obj),
            ],
            env=clean_env,
        )
        nm_lib = run(["llvm-nm", "--defined-only", "-g", str(out_dir / "runtime" / "xc2_rt.lib")], env=env, capture=True).stdout
        nm_stub = run(["llvm-nm", "--undefined-only", str(stub_obj)], env=env, capture=True).stdout
        missing_syms = [
            ln.split()[-1]
            for ln in nm_stub.splitlines()
            if "xc2_" in ln and ln.split()[-1] not in nm_lib
        ]
        if missing_syms:
            raise RuntimeError(f"xc2_rt.lib missing symbols imported by xc2_stub.cpp: {missing_syms}")

        # Verify xc2_setup.py --check-manifest --package detects Linux package tools
        res = run(
            [
                str(py),
                str(out_dir / "engine" / "xc2_setup.py"),
                "--check-manifest",
                "--repo",
                str(out_dir),
                "--install",
                str(td_path / "inst"),
                "--package",
            ],
            env=clean_env,
            capture=True,
        )
        manifest = json.loads(res.stdout)
        if manifest.get("mode") != "package":
            raise RuntimeError(f"xc2_setup.py --check-manifest did not report package mode: {manifest}")

    # 4. Pack tar.gz
    tgz = out_dir.parent / f"{out_dir.name}.tar.gz"
    if not tgz.name.endswith("-linux-x64.tar.gz"):
        raise RuntimeError(f"Unexpected archive name: {tgz.name}")
    if tgz.exists():
        tgz.unlink()
    say(f"  packing {tgz.name}...")
    with tarfile.open(tgz, "w:gz", compresslevel=6) as tf:
        for path in sorted(out_dir.rglob("*")):
            rel = path.relative_to(out_dir).as_posix()
            tf.add(path, arcname=rel, recursive=False)
    digest = sha256_file(tgz)
    (out_dir.parent / (tgz.name + ".sha256")).write_text(f"{digest}  {tgz.name}\n", encoding="utf-8")
    say(f"  ok    archive {tgz.name} ({tgz.stat().st_size / 1048576:.1f} MB) sha256={digest}")
    return tgz


def main():
    ap = argparse.ArgumentParser(description="Build the Linux release package (AppImage + Windows runtime DLL).")
    ap.add_argument("--jobs", type=int, default=max(2, (os.cpu_count() or 4) - 1), help="parallel build jobs")
    ap.add_argument("--skip-sources", action="store_true", help="skip Stage 0 third-party source staging")
    ap.add_argument("--skip-appimage", action="store_true", help="reuse an existing AppImage from bundle/appimage")
    ap.add_argument("--allow-no-ffmpeg", action="store_true", help="allow packaging without FFmpeg shared DLLs")
    a = ap.parse_args()

    env = build_env()
    require_tools(env)
    CACHE.mkdir(parents=True, exist_ok=True)

    stage_sources(env, skip=a.skip_sources)
    dll, lib, ffmpeg_dir = stage_runtime_dll(env, a.jobs, allow_no_ffmpeg=a.allow_no_ffmpeg)
    harness_dir = stage_harness(env)
    appimage = stage_appimage(env, skip=a.skip_appimage)
    out_dir, _ = assemble_package(env, appimage, dll, lib, ffmpeg_dir, harness_dir)
    tgz = verify_linux_package(out_dir, env, allow_no_ffmpeg=a.allow_no_ffmpeg)
    say(f"\nLinux package ready: {tgz}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

