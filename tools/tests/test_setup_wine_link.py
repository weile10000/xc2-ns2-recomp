#!/usr/bin/env python3
"""Unit tests for the Wine/Proton zig -cc1 + lld-link fallback in tools/setup/xc2_setup.py."""

import importlib.util
import pathlib
import tempfile
import time
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]

ZIG_017_CRT_FILES = (
    "crt2.obj",
    "compiler_rt.lib",
    "kernel32.lib",
    "libmingw32.lib",
    "api-ms-win-crt-conio-l1-1-0.lib",
    "api-ms-win-crt-convert-l1-1-0.lib",
    "api-ms-win-crt-environment-l1-1-0.lib",
    "api-ms-win-crt-filesystem-l1-1-0.lib",
    "api-ms-win-crt-heap-l1-1-0.lib",
    "api-ms-win-crt-locale-l1-1-0.lib",
    "api-ms-win-crt-math-l1-1-0.lib",
    "api-ms-win-crt-multibyte-l1-1-0.lib",
    "api-ms-win-crt-private-l1-1-0.lib",
    "api-ms-win-crt-process-l1-1-0.lib",
    "api-ms-win-crt-runtime-l1-1-0.lib",
    "api-ms-win-crt-stdio-l1-1-0.lib",
    "api-ms-win-crt-string-l1-1-0.lib",
    "api-ms-win-crt-time-l1-1-0.lib",
    "api-ms-win-crt-utility-l1-1-0.lib",
)


def load_setup():
    spec = importlib.util.spec_from_file_location("xc2_setup", ROOT / "tools" / "setup" / "xc2_setup.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class WineLinkFallbackTest(unittest.TestCase):
    def setUp(self):
        self.setup = load_setup()
        self.tmp = pathlib.Path(tempfile.mkdtemp(prefix="xc2-wine-test-"))
        self.zig_dir = self.tmp / "zig"
        self.zig_dir.mkdir(parents=True)
        self.zig = self.zig_dir / "zig.exe"
        self.zig.write_bytes(b"MZ")

    def tearDown(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_zig_prebuilt_crt_missing_or_empty(self):
        self.assertIsNone(self.setup._zig_prebuilt_crt(self.zig))
        crt = self.zig_dir / "crt"
        crt.mkdir()
        (crt / "README.txt").write_text("ignore", encoding="utf-8")
        (crt / "ucrtbase.def").write_text("EXPORTS\n", encoding="utf-8")
        self.assertIsNone(self.setup._zig_prebuilt_crt(self.zig))
        # Missing crt2 object is incomplete.
        (crt / "kernel32.lib").write_bytes(b"k32")
        self.assertIsNone(self.setup._zig_prebuilt_crt(self.zig))
        # crt2 object without any CRT/import archive is also incomplete.
        (crt / "kernel32.lib").unlink()
        (crt / "crt2.obj").write_bytes(b"crt2")
        self.assertIsNone(self.setup._zig_prebuilt_crt(self.zig))

    def test_zig_prebuilt_crt_orders_objects_before_archives(self):
        crt = self.zig_dir / "crt"
        crt.mkdir()
        for name in (*ZIG_017_CRT_FILES, "ignore.txt"):
            (crt / name).write_bytes(b"x")
        got = self.setup._zig_prebuilt_crt(self.zig)
        expected = ["crt2.obj"] + sorted(n for n in ZIG_017_CRT_FILES if n != "crt2.obj")
        self.assertEqual([p.name for p in got], expected)

    def test_cc1_base_flags_cpu_features_and_isystem(self):
        fma_flags = self.setup._cc1_base_flags(self.zig, "x86_64+cx16+fma")
        self.assertIn("-cc1", fma_flags)
        self.assertIn("x86_64-w64-windows-gnu", fma_flags)
        self.assertIn("-DNX_INLINE_INDIRECT", fma_flags)
        self.assertIn("+cx16", fma_flags)
        self.assertIn("+fma", fma_flags)
        self.assertNotIn("+sse4_2", fma_flags)
        self.assertIn(str(self.zig_dir / "lib" / "libcxx" / "include"), fma_flags)

        sse_flags = self.setup._cc1_base_flags(self.zig, "x86_64+cx16+sse4_2+popcnt")
        self.assertIn("+cx16", sse_flags)
        self.assertIn("+sse4.2", sse_flags)
        self.assertIn("+popcnt", sse_flags)
        self.assertNotIn("+sse4_2", sse_flags)

    def test_running_under_wine_false_on_non_nt(self):
        with mock.patch.object(self.setup.os, "name", "posix"):
            self.assertFalse(self.setup._running_under_wine())

    def _prepare_link_tree(self, with_crt=True):
        repo = self.tmp / "repo"
        install = self.tmp / "install"
        (repo / "xc2" / "src").mkdir(parents=True)
        (repo / "xc2" / "src" / "xc2_stub.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (repo / "third_party" / "nxrecomp" / "recomp" / "include" / "nxrecomp").mkdir(parents=True)
        (repo / "third_party" / "nxrecomp" / "recomp" / "include" / "nxrecomp" / "cxx.h").write_text("", encoding="utf-8")

        rtdir = install / "runtime"
        rtdir.mkdir(parents=True)
        rtlib = rtdir / "xc2_rt.lib"
        rtlib.write_bytes(b"rtlib")

        (install / "build" / "lift" / "rtld").mkdir(parents=True)
        src = install / "build" / "lift" / "rtld" / "c_0000.cpp"
        src.write_text("void f() {}\n", encoding="utf-8")
        time.sleep(0.02)
        (install / "build" / "obj-zig" / "rtld").mkdir(parents=True)
        (install / "build" / "obj-zig" / "rtld" / "c_0000.o").write_bytes(b"obj")

        if with_crt:
            crt = self.zig_dir / "crt"
            crt.mkdir(exist_ok=True)
            for name in ZIG_017_CRT_FILES:
                (crt / name).write_bytes(b"crt")
        return repo, install, rtlib

    def test_step_link_package_uses_lld_link_under_wine_with_crt(self):
        repo, install, rtlib = self._prepare_link_tree(with_crt=True)
        cmds = []

        class FakeRunner:
            dry = True
            def step(self, name): return 0.0
            def end_step(self, name, started, ok, note=""): return ok
            def log(self, line): pass
            def note_progress(self, detail, percent=None): pass
            def run(self, argv, cwd=None, env=None, on_line=None):
                cmds.append([str(a) for a in argv])
                return 0

        with mock.patch.object(self.setup, "_running_under_wine", return_value=True), \
             mock.patch.object(self.setup, "cpu_variant", return_value="x86_64+cx16+fma"):
            ok = self.setup.step_link_package(FakeRunner(), repo, install, self.zig, rtlib, jobs=2)

        self.assertTrue(ok)
        self.assertEqual(len(cmds), 2)
        self.assertIn("-cc1", cmds[0])
        self.assertIn("-DXC2_MODULES_7", cmds[0])
        link_cmd = cmds[1]
        self.assertEqual(link_cmd[1:3], ["lld-link", "-lldmingw"])
        crt_pos = [i for i, tok in enumerate(link_cmd) if tok.endswith("crt2.obj")][0]
        for lib_name in ("api-ms-win-crt-runtime-l1-1-0.lib", "compiler_rt.lib", "kernel32.lib", "libmingw32.lib"):
            lib_pos = [i for i, tok in enumerate(link_cmd) if tok.endswith(lib_name)][0]
            self.assertLess(crt_pos, lib_pos)

    def test_step_link_package_uses_zig_cpp_when_not_under_wine(self):
        repo, install, rtlib = self._prepare_link_tree(with_crt=True)
        cmds = []

        class FakeRunner:
            dry = True
            def step(self, name): return 0.0
            def end_step(self, name, started, ok, note=""): return ok
            def log(self, line): pass
            def note_progress(self, detail, percent=None): pass
            def run(self, argv, cwd=None, env=None, on_line=None):
                cmds.append([str(a) for a in argv])
                return 0

        with mock.patch.object(self.setup, "_running_under_wine", return_value=False), \
             mock.patch.object(self.setup, "cpu_variant", return_value="x86_64+cx16+fma"):
            ok = self.setup.step_link_package(FakeRunner(), repo, install, self.zig, rtlib, jobs=2)

        self.assertTrue(ok)
        self.assertEqual(len(cmds), 1)
        self.assertEqual(cmds[0][1], "c++")


if __name__ == "__main__":
    unittest.main()
