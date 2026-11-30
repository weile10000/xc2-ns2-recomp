#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""issue #92 phase 2: the install-time app/ layout.

The release zip stays flat - the 0.3.1 launcher refuses any package without runtime/xc2_rt.dll, engine/xc2_setup.py
and tools/python/python.exe at the top - so app/ is built by the engine on the first run instead. These tests pin the
move down: only the five payload folders move, fonts/ licenses/ and the shader cache never do, a failed move rolls
back to the flat layout, and a package whose payload went missing is reported as broken instead of as a checkout.
The second half pins the version record that keeps a hand-unpacked zip from being ignored: PAYLOAD-VERSION at the
package root, <app>/.payload inside the install, and the rule that a run which finds app/ already there never
overwrites the version a previous zip recorded.
"""
import datetime
import importlib.util
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SETUP = ROOT / "tools" / "setup" / "xc2_setup.py"

# The five folders a release package carries, in migration order, and the sentinels package_tools() looks for.
# tools/ and runtime/ are last on purpose: they carry the sentinels, so package_tools(app) can only turn true on the
# final rename and a half-finished migration never looks finished.
PAYLOAD = ("engine", "xc2", "third_party", "tools", "runtime")
MARKER = ".migrating"
# #92 phase 2, the second gap: the version make-package writes at the package root, and the record the migration
# leaves in app/. Both are part of the contract with the launcher, so the tests read them as files, not as objects.
VERSION_FILE = "PAYLOAD-VERSION"
PAYLOAD_MARKER = ".payload"
SENTINELS = ("tools/python/python.exe", "tools/build/zig/zig.exe", "runtime/xc2_rt.lib")
# Everything that belongs to the player or to the runtime's own search path: it must stay at the root (§2).
STAY_AT_ROOT = ("fonts", "licenses", "upscalers", "voice_subtitles", "save", "mods", "game", "build", "shader_cache")


def load_setup():
    spec = importlib.util.spec_from_file_location("xc2_setup", SETUP)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def tree(root):
    """Every file under root as {relative posix path: bytes}, so a test can prove a subtree did not change."""
    root = pathlib.Path(root)
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in sorted(root.rglob("*")) if p.is_file()}


def make_flat_package(base):
    """A release zip exactly as it is unpacked today: five payload folders plus the player-side root."""
    base = pathlib.Path(base)
    for rel in SENTINELS:
        p = base / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"sentinel")
    for name in PAYLOAD:
        (base / name).mkdir(parents=True, exist_ok=True)
        (base / name / ("payload-%s.txt" % name)).write_text(name, encoding="utf-8")
    for name in STAY_AT_ROOT:
        (base / name).mkdir(parents=True, exist_ok=True)
    spirv = base / "shader_cache" / "spirv"
    spirv.mkdir(parents=True, exist_ok=True)
    (spirv / "results.tsv").write_text("hash\tresources\n0001\tr\n", encoding="utf-8")
    (spirv / "0001.spv").write_bytes(b"\x03\x02\x23\x07")
    (base / "shader_cache" / "programs.bin").write_bytes(b"programs")
    (base / "shader_cache" / "spirv.preload.pack").write_bytes(b"pack")
    (base / "fonts" / "font.ttf").write_bytes(b"font")
    (base / "licenses" / "LICENSE").write_text("gpl-3.0", encoding="utf-8")
    (base / "save" / "slot1.sav").write_bytes(b"save")
    (base / "xc2-launcher.exe").write_bytes(b"MZ-launcher")
    (base / "xc2_boot.exe").write_bytes(b"MZ-boot")
    (base / "xc2_rt.dll").write_bytes(b"MZ-runtime")
    (base / "README.txt").write_text("readme", encoding="utf-8")
    (base / "nxrt.ini").write_text("[nvn]\n", encoding="utf-8")
    return base


class FakeRunner:
    dry = False

    def __init__(self):
        self.logs = []

    def log(self, msg):
        self.logs.append(msg)


class AppLayoutTests(unittest.TestCase):
    def setUp(self):
        self.setup = load_setup()
        self.td = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.td.name)
        self.root = make_flat_package(self.base / "install")

    def tearDown(self):
        self.td.cleanup()

    # ---- the move itself -----------------------------------------------------------------------------------------
    def test_flat_package_moves_only_the_five_payload_folders_into_app(self):
        payload = self.setup.ensure_app_layout(self.root)

        self.assertEqual(payload, self.root / "app")
        self.assertIsNotNone(self.setup.package_tools(payload), "the payload must be usable in app/")
        for name in PAYLOAD:
            self.assertTrue((payload / name).is_dir(), "%s must be inside app/" % name)
            self.assertFalse((self.root / name).exists(), "%s must be gone from the root" % name)

    def test_player_data_and_the_shader_cache_never_move(self):
        cache_before = tree(self.root / "shader_cache")
        fonts_before = tree(self.root / "fonts")
        licenses_before = tree(self.root / "licenses")

        payload = self.setup.ensure_app_layout(self.root)

        for name in STAY_AT_ROOT:
            self.assertTrue((self.root / name).is_dir(), "%s must stay at the root" % name)
        self.assertEqual(tree(self.root / "shader_cache"), cache_before, "the shader cache is never touched")
        self.assertEqual(tree(self.root / "fonts"), fonts_before)
        self.assertEqual(tree(self.root / "licenses"), licenses_before)
        self.assertTrue((self.root / "xc2-launcher.exe").is_file())
        self.assertTrue((self.root / "xc2_boot.exe").is_file())
        self.assertTrue((self.root / "xc2_rt.dll").is_file(), "the DLL the exe loads stays beside the exe")
        self.assertTrue((self.root / "nxrt.ini").is_file())
        self.assertEqual(list(payload.rglob("*.spv")), [], "no .spv may end up in app/")

    def test_migration_is_idempotent(self):
        first = self.setup.ensure_app_layout(self.root)
        snapshot = tree(self.root)

        second = self.setup.ensure_app_layout(self.root)

        self.assertEqual(second, first)
        self.assertEqual(tree(self.root), snapshot, "a second run must move nothing")

    def test_migration_skips_a_junction(self):
        """A junction is never renamed: exefs/ and romfs/ are junctions, and os.replace on one would move the link."""
        orig = self.setup._is_reparse_point
        self.setup._is_reparse_point = lambda p: pathlib.Path(p).name == "xc2"
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup._is_reparse_point = orig

        self.assertEqual(payload, self.root / "app")
        self.assertTrue((self.root / "xc2").is_dir(), "a junction-looking folder stays where it is")
        for name in ("runtime", "tools", "engine", "third_party"):
            self.assertTrue((payload / name).is_dir(), name)

    def test_an_already_migrated_tree_is_not_migrated_twice(self):
        """A second run (or a launcher that already did it) finds app/ and moves nothing."""
        app = self.root / "app"
        app.mkdir()
        for name in PAYLOAD:
            (self.root / name).rename(app / name)
        before = tree(self.root)

        payload = self.setup.ensure_app_layout(self.root)

        self.assertEqual(payload, app)
        self.assertEqual(tree(self.root), before)

    # ---- an interrupted migration ---------------------------------------------------------------------------------
    def _interrupt_migration(self, names):
        """Simulate a run killed after moving `names`: those folders are in app/ and the marker is still there."""
        app = self.root / "app"
        app.mkdir(exist_ok=True)
        for name in names:
            (self.root / name).rename(app / name)
        (app / MARKER).write_text(json.dumps({"moved": list(names), "started": "2026-11-29T00:00:00+00:00"}),
                                  encoding="utf-8")
        return app

    def test_an_interrupted_migration_is_finished(self):
        # the exact shape a killed run leaves: marker present, part of the payload already in app/, the rest still
        # at the root, and package_tools(app) still false
        app = self._interrupt_migration(["engine", "xc2"])
        self.assertTrue((app / MARKER).is_file())
        self.assertTrue((app / "engine").is_dir() and (app / "xc2").is_dir())
        for name in ("third_party", "tools", "runtime"):
            self.assertTrue((self.root / name).is_dir(), name)
        self.assertIsNone(self.setup.package_tools(app), "a half-migrated payload is not a payload")

        payload = self.setup.ensure_app_layout(self.root)

        self.assertEqual(payload, app)
        self.assertIsNotNone(self.setup.package_tools(app))
        for name in PAYLOAD:
            self.assertTrue((app / name).is_dir(), name)
            self.assertFalse((self.root / name).exists(), name)
        self.assertFalse((app / MARKER).exists(), "a finished migration drops its marker")

    def test_a_finished_migration_only_needs_the_marker_dropped(self):
        """The run was killed between the verification and the marker removal: nothing left to move."""
        app = self._interrupt_migration(list(PAYLOAD))
        before = tree(self.root)
        before.pop("app/" + MARKER, None)   # dropping the marker is exactly what this run has to do

        payload = self.setup.ensure_app_layout(self.root)

        self.assertEqual(payload, app)
        self.assertFalse((app / MARKER).exists())
        after = tree(self.root)
        after.pop("app/" + PAYLOAD_MARKER, None)   # the version record this run adds, pinned in PayloadVersionTests
        self.assertEqual(after, before, "nothing may move twice")
        self.assertTrue((app / PAYLOAD_MARKER).is_file(), "the run that finished the migration records the version")

    def test_an_interrupted_migration_that_fails_again_keeps_the_marker(self):
        app = self._interrupt_migration(["engine", "xc2"])
        real = self.setup._move_payload_dir
        self.setup._move_payload_dir = lambda src, dst: (_ for _ in ()).throw(OSError("simulated sharing violation"))
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup._move_payload_dir = real

        self.assertEqual(payload, self.root)
        self.assertTrue((app / MARKER).is_file(), "the marker survives a failed resume")
        self.assertTrue((app / "engine").is_dir(), "what the earlier run moved stays where it is")
        self.assertTrue((app / "xc2").is_dir())
        for name in ("third_party", "tools", "runtime"):
            self.assertTrue((self.root / name).is_dir(), "%s is still at the root" % name)
        self.assertIsNotNone(self.setup.package_tools(self.root),
                             "the flat half is still a usable package, so the install keeps working")

    def test_a_half_migrated_checkout_without_a_marker_is_left_alone(self):
        """Without the marker a split tree is not guessed at: a checkout whose app/ holds a few folders must not have
        its own tools/ moved in, or the checkout is destroyed."""
        checkout = self.base / "checkout"
        for name in ("tools", "xc2", "third_party", "docs"):
            (checkout / name).mkdir(parents=True)
        (checkout / "tools" / "build.ps1").write_text("write-host", encoding="utf-8")
        (checkout / "app" / "engine").mkdir(parents=True)   # a stray, payload-less app/
        before = tree(checkout)

        payload = self.setup.ensure_app_layout(checkout)

        self.assertEqual(payload, checkout)
        self.assertEqual(tree(checkout), before, "nothing in a checkout is ever moved")

    def test_package_tools_cannot_be_true_before_the_last_rename(self):
        order = self.setup.package_payload_dirs()
        self.assertEqual(order[-2:], ["tools", "runtime"], "tools/ and runtime/ carry the three sentinels")
        app = self.root / "app"
        app.mkdir()
        for i, name in enumerate(order[:-1]):
            (self.root / name).rename(app / name)
            self.assertIsNone(self.setup.package_tools(app),
                              "after moving %s the payload must still look incomplete" % ", ".join(order[:i + 1]))

    # ---- rollback ------------------------------------------------------------------------------------------------
    def test_a_failed_move_rolls_everything_back(self):
        real = self.setup._move_payload_dir
        calls = []

        def flaky(src, dst):
            calls.append(pathlib.Path(src).name)
            if len(calls) == 3:
                raise OSError("simulated sharing violation")
            return real(src, dst)

        self.setup._move_payload_dir = flaky
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup._move_payload_dir = real

        self.assertEqual(payload, self.root, "a failed migration must return the flat root")
        for name in PAYLOAD:
            self.assertTrue((self.root / name).is_dir(), "%s must be back at the root" % name)
        app = self.root / "app"
        self.assertEqual([p.name for p in app.iterdir()], [MARKER],
                         "the marker stays so the next run finishes the move; no payload is left in app/")
        self.assertIsNotNone(self.setup.package_tools(self.root), "the install still works in the flat layout")

    def test_a_payload_that_is_not_usable_after_the_move_is_rolled_back(self):
        real = self.setup.package_tools
        self.setup.package_tools = lambda p: None if pathlib.Path(p).name == "app" else real(p)
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup.package_tools = real

        self.assertEqual(payload, self.root)
        for name in PAYLOAD:
            self.assertTrue((self.root / name).is_dir(), name)
        self.assertTrue((self.root / "app" / MARKER).is_file(), "a failed migration keeps its marker")
        self.assertEqual([p.name for p in (self.root / "app").iterdir()], [MARKER])

    def test_a_migration_that_cannot_record_progress_does_not_start(self):
        real = self.setup._write_layout_marker
        self.setup._write_layout_marker = lambda *a, **kw: False
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup._write_layout_marker = real

        self.assertEqual(payload, self.root)
        for name in PAYLOAD:
            self.assertTrue((self.root / name).is_dir(), name)
        self.assertFalse((self.root / "app").exists(),
                         "an unrecorded migration is one that can be interrupted without a trace")

    def test_a_checkout_is_left_alone(self):
        checkout = self.base / "checkout"
        for name in ("tools", "xc2", "third_party", "docs", "launcher", "licenses"):
            (checkout / name).mkdir(parents=True)
        (checkout / "tools" / "build.ps1").write_text("write-host", encoding="utf-8")
        (checkout / "AGENTS.md").write_text("# rules", encoding="utf-8")
        before = tree(checkout)

        payload = self.setup.ensure_app_layout(checkout)

        self.assertEqual(payload, checkout)
        self.assertFalse((checkout / "app").exists(), "a checkout has no payload to move")
        self.assertEqual(tree(checkout), before)

    # ---- hardening -----------------------------------------------------------------------------------------------
    def test_broken_package_payload_is_reported_as_broken_package(self):
        payload = self.setup.ensure_app_layout(self.root)
        shutil.rmtree(payload / "tools" / "python")

        res = self.setup.check_package_manifest(payload, self.root, cpu_var="x86_64+cx16+fma")

        self.assertEqual(res["mode"], "broken-package")
        self.assertFalse(res["ok"])
        self.assertTrue(res["upgrade_needed"])
        self.assertEqual(res["stale_steps"], ["done"])
        self.assertEqual(res["reason"], "the package payload is incomplete")

    def test_broken_package_payload_through_the_cli(self):
        payload = self.setup.ensure_app_layout(self.root)
        shutil.rmtree(payload / "tools" / "python")

        proc = subprocess.run(
            [sys.executable, str(SETUP), "--check-manifest",
             "--repo", str(payload), "--install", str(self.root), "--cpu", "x86_64+cx16+fma"],
            capture_output=True, text=True,
        )

        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertEqual(parsed["mode"], "broken-package")
        self.assertFalse(parsed["ok"])

    def test_check_manifest_accepts_the_root_and_the_app_folder(self):
        res_flat = self.setup.check_package_manifest(self.root, self.root, cpu_var="x86_64+cx16+fma")
        self.assertEqual(res_flat["mode"], "package", "a flat package root is the payload")

        payload = self.setup.ensure_app_layout(self.root)
        res_app = self.setup.check_package_manifest(payload, self.root, cpu_var="x86_64+cx16+fma")
        res_root = self.setup.check_package_manifest(self.root, self.root, cpu_var="x86_64+cx16+fma")

        self.assertEqual(res_app["mode"], "package")
        self.assertEqual(res_root["mode"], "package", "<root> must resolve to <root>/app for a migrated install")
        self.assertEqual(res_root["stale_steps"], res_app["stale_steps"])

    def test_check_manifest_never_migrates(self):
        res = self.setup.check_package_manifest(self.root, self.root, cpu_var="x86_64+cx16+fma")
        self.assertEqual(res["mode"], "package")
        self.assertFalse((self.root / "app").exists(), "--check-manifest is a query: it must not move anything")

    def test_payload_root_of_trusts_an_app_folder(self):
        self.assertEqual(self.setup.payload_root_of(self.root), self.root, "a flat package root is the payload")
        payload = self.setup.ensure_app_layout(self.root)
        self.assertEqual(self.setup.payload_root_of(self.root), payload)
        shutil.rmtree(payload / "tools" / "python")
        self.assertEqual(self.setup.payload_root_of(self.root), payload,
                         "a damaged app/ is still the payload root: it has to fail as broken-package")

    def test_check_manifest_sees_a_damaged_app_payload_through_the_root(self):
        """The launcher passes <root> as --repo, so a damaged app/ must not come back as a healthy checkout."""
        payload = self.setup.ensure_app_layout(self.root)

        good = subprocess.run(
            [sys.executable, str(SETUP), "--check-manifest",
             "--repo", str(self.root), "--install", str(self.root), "--cpu", "x86_64+cx16+fma"],
            capture_output=True, text=True,
        )
        self.assertEqual(good.returncode, 0, good.stdout + good.stderr)
        self.assertEqual(json.loads(good.stdout)["mode"], "package")

        shutil.rmtree(payload / "tools" / "python")      # what an antivirus or a player does

        bad = subprocess.run(
            [sys.executable, str(SETUP), "--check-manifest",
             "--repo", str(self.root), "--install", str(self.root), "--cpu", "x86_64+cx16+fma"],
            capture_output=True, text=True,
        )
        self.assertEqual(bad.returncode, 0, bad.stdout + bad.stderr)
        parsed = json.loads(bad.stdout)
        self.assertEqual(parsed["mode"], "broken-package", "an app/ that lost files is not a checkout")
        self.assertFalse(parsed["ok"])
        self.assertTrue(parsed["upgrade_needed"])
        self.assertEqual(parsed["stale_steps"], ["done"])

    def test_a_rolled_back_migration_still_reports_package_mode(self):
        """A failed migration leaves <root>/app/.migrating next to a complete flat root: that install still runs."""
        real = self.setup._move_payload_dir
        self.setup._move_payload_dir = lambda src, dst: (_ for _ in ()).throw(OSError("simulated lock"))
        try:
            self.assertEqual(self.setup.ensure_app_layout(self.root), self.root)
        finally:
            self.setup._move_payload_dir = real
        self.assertTrue((self.root / "app" / MARKER).is_file())

        res = self.setup.check_package_manifest(self.root, self.root, cpu_var="x86_64+cx16+fma")

        self.assertEqual(res["mode"], "package", "the flat root is still the payload; app/ only holds the marker")

    def test_main_refuses_an_app_folder_without_a_payload(self):
        app = self.root / "app"
        (app / "tools").mkdir(parents=True)

        proc = subprocess.run(
            [sys.executable, str(SETUP), "--repo", str(app), "--install", str(self.root),
             "--nup", str(self.base / "missing.nup")],
            capture_output=True, text=True,
        )

        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertIn("the package payload is incomplete", proc.stdout)

    def test_main_refuses_a_flat_package_that_lost_its_payload(self):
        shutil.rmtree(self.root / "tools" / "python")

        proc = subprocess.run(
            [sys.executable, str(SETUP), "--package", "--repo", str(self.root), "--install", str(self.root),
             "--nup", str(self.base / "missing.nup")],
            capture_output=True, text=True,
        )

        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertIn("the package payload is incomplete", proc.stdout)

    # ---- the interpreter a migrated install spawns ---------------------------------------------------------------
    def test_resolve_python_prefers_the_payload_interpreter(self):
        payload = self.setup.ensure_app_layout(self.root)
        self.assertEqual(self.setup.resolve_python(payload),
                         payload / "tools" / "python" / "python.exe")

    def test_resolve_python_falls_back_when_the_payload_has_none(self):
        empty = self.base / "empty"
        empty.mkdir()
        stale = str(self.root / "gone" / "python.exe")   # what the launcher exports before the move, then moved away
        orig = os.environ.get("XC2_PYTHON")
        try:
            os.environ["XC2_PYTHON"] = stale
            self.assertEqual(self.setup.resolve_python(empty), pathlib.Path(sys.executable),
                             "a path that no longer exists must not be used to spawn anything")
            real = self.root / "tools" / "python" / "python.exe"
            os.environ["XC2_PYTHON"] = str(real)
            self.assertEqual(self.setup.resolve_python(empty), real)
        finally:
            if orig is None:
                os.environ.pop("XC2_PYTHON", None)
            else:
                os.environ["XC2_PYTHON"] = orig

    def test_ingest_spawns_the_migrated_interpreter(self):
        """issue #92 phase 2: after the move <root>/tools/python/python.exe is gone, so ingest must not spawn it.

        The launcher (and new-test-install.ps1) exports XC2_PYTHON=<root>/tools/python/python.exe, and the process
        that ran the migration was started from that path: both are dead once tools/ moved into app/. This is the
        process the restart hands over to - the parent only migrates, the child runs the steps.
        """
        payload = self.setup.ensure_app_layout(self.root)
        (payload / "tools" / "analysis").mkdir(parents=True, exist_ok=True)
        (payload / "tools" / "analysis" / "nup_extract.py").write_text("raise SystemExit(0)\n", encoding="utf-8")
        nup = self.base / "fake.nup"
        nup.write_bytes(b"not really a nup")
        env = dict(os.environ)
        env["XC2_PYTHON"] = str(self.root / "tools" / "python" / "python.exe")

        proc = subprocess.run(
            [sys.executable, str(SETUP), "--repo", str(payload), "--install", str(self.root),
             "--nup", str(nup), "--skip", "doctor,lift,link,shaders,done"],
            capture_output=True, text=True, env=env,
        )

        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("stopped at ingest", proc.stdout)
        spawned = [line for line in proc.stdout.splitlines() if "failed to start" in line]
        self.assertTrue(spawned, "the sentinel python.exe is not a real interpreter: the spawn must be attempted")
        # The log redacts %USERPROFILE%, so match the tail: it has to be app/tools/python, not the moved-away root one.
        self.assertIn(os.path.join("app", "tools", "python", "python.exe"), spawned[0])
        self.assertNotIn(os.path.join("install", "tools", "python", "python.exe"), spawned[0],
                         "ingest must spawn the interpreter that exists after the migration")

    # ---- restarting after the move ---------------------------------------------------------------------------------
    def _run_main(self, argv, child_rc=0, child_error=None):
        """Call main() with a patched sys.argv and a patched subprocess.call; returns (rc, the child commands)."""
        calls = []
        real_call = self.setup.subprocess.call

        def fake_call(cmd, *a, **kw):
            calls.append(list(cmd))
            if child_error is not None:
                raise child_error
            return child_rc

        self.setup.subprocess.call = fake_call
        old_argv = sys.argv
        sys.argv = ["xc2_setup.py"] + list(argv)
        try:
            rc = self.setup.main()
        finally:
            sys.argv = old_argv
            self.setup.subprocess.call = real_call
        return rc, calls

    def test_main_restarts_from_the_migrated_payload(self):
        """The run that migrates cannot continue: its own interpreter's sys.path points into the moved folder."""
        root = self.root.resolve()
        app = root / "app"
        argv = ["--repo", str(self.root), "--install", str(self.root),
                "--exefs", str(self.base / "exefs"),
                "--skip", "doctor,ingest,lift,link,shaders,done"]

        rc, calls = self._run_main(argv)

        self.assertEqual(rc, 0)
        self.assertEqual(len(calls), 1, "a run that migrated hands over exactly once")
        cmd = calls[0]
        self.assertEqual(pathlib.Path(cmd[0]), app / "tools" / "python" / "python.exe",
                         "the child must run the interpreter that exists after the move")
        self.assertEqual(pathlib.Path(cmd[1]), app / "engine" / "xc2_setup.py",
                         "and the engine script that exists after the move, not sys.argv[0]")
        self.assertEqual(cmd[2:], ["--repo", str(app), "--install", str(root),
                                   "--exefs", str(self.base / "exefs"),
                                   "--skip", "doctor,ingest,lift,link,shaders,done"],
                         "every other argument is passed through untouched")
        self.assertTrue((app / "tools" / "python" / "python.exe").is_file())

    def test_main_does_not_restart_when_nothing_moved(self):
        app = self.setup.ensure_app_layout(self.root)     # already migrated, as the launcher leaves it
        argv = ["--repo", str(app), "--install", str(self.root),
                "--exefs", str(self.base / "exefs"),
                "--skip", "doctor,ingest,lift,link,shaders,done"]

        rc, calls = self._run_main(argv)

        self.assertEqual(rc, 0)
        self.assertEqual(calls, [], "nothing moved, so there is nothing to restart for")

    def test_main_passes_the_child_exit_code_through(self):
        argv = ["--repo", str(self.root), "--install", str(self.root),
                "--exefs", str(self.base / "exefs"),
                "--skip", "doctor,ingest,lift,link,shaders,done"]

        rc, calls = self._run_main(argv, child_rc=1)

        self.assertEqual(len(calls), 1)
        self.assertEqual(rc, 1, "the caller must see the setup's own failure code, not the parent's")

    def test_main_reports_an_interpreter_it_cannot_start(self):
        argv = ["--repo", str(self.root), "--install", str(self.root),
                "--exefs", str(self.base / "exefs"),
                "--skip", "doctor,ingest,lift,link,shaders,done"]

        rc, calls = self._run_main(argv, child_error=OSError("no such interpreter"))

        self.assertEqual(len(calls), 1)
        self.assertEqual(rc, 2, "a missing interpreter is a hard failure, never a silent success")

    def test_restart_argv_rewrites_both_repo_forms(self):
        self.assertEqual(self.setup._restart_argv(["--repo", "old", "--install", "i"], "new"),
                         ["--repo", "new", "--install", "i"])
        self.assertEqual(self.setup._restart_argv(["--repo=old", "--install", "i"], "new"),
                         ["--repo=new", "--install", "i"])

    def test_a_dry_run_does_not_migrate(self):
        r = FakeRunner()
        r.dry = True

        payload = self.setup.ensure_app_layout(self.root, r)

        self.assertEqual(payload, self.root)
        for name in PAYLOAD:
            self.assertTrue((self.root / name).is_dir(), "%s must not move in a dry run" % name)
        self.assertFalse((self.root / "app").exists())
        self.assertTrue(any("dry run" in line for line in r.logs), r.logs)

    # ---- --migrate-layout -----------------------------------------------------------------------------------------
    def _migrate(self, repo):
        return subprocess.run([sys.executable, str(SETUP), "--migrate-layout", "--repo", str(repo)],
                              capture_output=True, text=True)

    def test_migrate_layout_cli_moves_a_flat_package_and_is_idempotent(self):
        proc = self._migrate(self.root)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertTrue(parsed["ok"])
        self.assertEqual(parsed["moved"], self.setup.package_payload_dirs())
        self.assertEqual(pathlib.Path(parsed["app"]).resolve(), (self.root / "app").resolve())
        self.assertEqual(parsed["repo"], str(self.root), "repo is echoed exactly as the caller passed it")

        again = self._migrate(self.root)
        self.assertEqual(again.returncode, 0, again.stdout + again.stderr)
        parsed_again = json.loads(again.stdout)
        self.assertTrue(parsed_again["ok"])
        self.assertEqual(parsed_again["moved"], [], "the second run has nothing left to move")
        self.assertFalse((self.root / "app" / MARKER).exists())

    def test_migrate_layout_cli_echoes_the_repo_verbatim(self):
        """The launcher keeps its own state on the path it passed, so the answer must not rewrite it."""
        raw = str(self.root) + os.sep

        proc = subprocess.run([sys.executable, str(SETUP), "--migrate-layout", "--repo", raw],
                              capture_output=True, text=True)

        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertEqual(parsed["repo"], raw, "no resolve(): the caller gets back what it handed in")
        self.assertEqual(pathlib.Path(parsed["app"]).resolve(), (self.root / "app").resolve())

    def test_migrate_layout_cli_refuses_a_checkout(self):
        checkout = self.base / "checkout"
        for name in ("tools", "xc2", "third_party"):
            (checkout / name).mkdir(parents=True)

        proc = self._migrate(checkout)

        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertFalse(parsed["ok"])
        self.assertEqual(parsed["moved"], [])
        self.assertIn("not a release package", parsed["reason"])
        self.assertIn("migrate-layout: not a release package", proc.stderr,
                      "the reason also goes to stderr for a human watching the console")
        self.assertFalse((checkout / "app").exists())

    def test_migrate_layout_cli_reports_a_migration_that_did_not_finish(self):
        # app/ as a file: the migration cannot even create the folder, so the package stays flat and the answer says so.
        (self.root / "app").write_text("not a directory", encoding="utf-8")

        proc = self._migrate(self.root)

        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertFalse(parsed["ok"])
        self.assertEqual(parsed["moved"], [])
        self.assertIn("did not finish", parsed["reason"])
        self.assertIn("migrate-layout:", proc.stderr)
        for name in PAYLOAD:
            self.assertTrue((self.root / name).is_dir(), name)

    # ---- the preload pack -----------------------------------------------------------------------------------------
    def test_drop_preload_pack_removes_the_half_written_new_file(self):
        spirv = self.root / "shader_cache" / "spirv"
        pack = spirv.parent / "spirv.preload.pack"
        half = spirv.parent / "spirv.preload.pack.new"
        half.write_bytes(b"48.8 MB of half-written pack")

        removed = self.setup.drop_preload_pack(FakeRunner(), spirv)

        self.assertFalse(pack.exists())
        self.assertFalse(half.exists(), "a .new is renamed over the pack at the next start, so it shadows too")
        self.assertEqual(sorted(removed), ["spirv.preload.pack", "spirv.preload.pack.new"])
        self.assertTrue((spirv / "0001.spv").is_file(), "the cache itself is never touched")
        self.assertTrue((spirv / "results.tsv").is_file())

# ---- the payload version marker (#92 phase 2, the silent old program) --------------------------------------------
class PayloadVersionTests(unittest.TestCase):
    """The zip a player unpacks by hand over an existing install: app/ is not replaced, so the old program keeps
    running and nothing says so. PAYLOAD-VERSION at the package root plus <app>/.payload are what let a launcher
    tell which of the two is newer - and what makes it safe to replace the older one."""

    def setUp(self):
        self.setup = load_setup()
        self.td = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.td.name)
        self.root = make_flat_package(self.base / "install")

    def tearDown(self):
        self.td.cleanup()

    def put_version(self, text):
        (self.root / VERSION_FILE).write_text(text, encoding="ascii")

    def marker_of(self, app):
        return json.loads((pathlib.Path(app) / PAYLOAD_MARKER).read_text(encoding="utf-8"))

    # ---- reading the package's own version -----------------------------------------------------------------------
    def test_read_package_version_returns_the_line_trimmed(self):
        self.put_version("0.3.1\n")
        self.assertEqual(self.setup.read_package_version(self.root), "0.3.1")

    def test_read_package_version_trims_spaces_and_crlf(self):
        self.put_version("  0.3.1 \r\n")
        self.assertEqual(self.setup.read_package_version(self.root), "0.3.1")

    def test_read_package_version_keeps_unknown_and_a_prerelease_tail(self):
        """The reader does not judge: "unknown" is a real answer, and 1.2.3-beta is the launcher's to compare."""
        self.put_version("unknown")
        self.assertEqual(self.setup.read_package_version(self.root), "unknown")
        self.put_version("1.2.3-beta\r\n")
        self.assertEqual(self.setup.read_package_version(self.root), "1.2.3-beta")

    def test_read_package_version_is_none_when_there_is_no_file(self):
        self.assertIsNone(self.setup.read_package_version(self.root))
        self.assertIsNone(self.setup.read_package_version(self.base / "nowhere"))

    def test_read_package_version_is_none_for_an_empty_or_blank_file(self):
        for text in ("", "\n", " \r\n\t"):
            self.put_version(text)
            self.assertIsNone(self.setup.read_package_version(self.root), repr(text))

    def test_read_package_version_is_none_when_the_file_cannot_be_read(self):
        (self.root / VERSION_FILE).mkdir()      # a folder where a file belongs: unreadable, and not fatal
        self.assertIsNone(self.setup.read_package_version(self.root))

    # ---- what the migration records -------------------------------------------------------------------------------
    def test_migration_records_the_package_version(self):
        self.put_version("0.3.1\n")

        app = self.setup.ensure_app_layout(self.root)

        self.assertEqual(app, self.root / "app")
        data = self.marker_of(app)
        self.assertEqual(set(data), {"version", "written", "from"}, "the contract has exactly these three keys")
        self.assertEqual(data["version"], "0.3.1")
        self.assertEqual(data["from"], "flat")
        self.assertIsNotNone(datetime.datetime.fromisoformat(data["written"]), "written is an ISO 8601 stamp")
        self.assertTrue((self.root / VERSION_FILE).is_file(), "the version file stays at the package root")
        self.assertFalse((app / VERSION_FILE).exists(), "it is not one of the five folders that move")

    def test_migration_records_unknown_without_a_version_file(self):
        """A package built before this feature: still migrates, and says so instead of claiming a version."""
        app = self.setup.ensure_app_layout(self.root)
        self.assertEqual(self.marker_of(app)["version"], "unknown")

    def test_migration_records_unknown_for_a_blank_version_file(self):
        self.put_version("\n")
        app = self.setup.ensure_app_layout(self.root)
        self.assertEqual(self.marker_of(app)["version"], "unknown")

    def test_a_second_run_never_overwrites_the_recorded_version(self):
        """An upgraded install's root still holds the version of the zip unpacked last, which is the older one."""
        self.put_version("0.3.1")
        app = self.setup.ensure_app_layout(self.root)
        first = (app / PAYLOAD_MARKER).read_bytes()

        self.put_version("0.2.0")      # what the older flat zip left at the root
        again = self.setup.ensure_app_layout(self.root)

        self.assertEqual(again, app)
        self.assertEqual((app / PAYLOAD_MARKER).read_bytes(), first,
                         "the run that finds app/ already migrated must not stamp the root's older version over it")

    def test_a_resumed_migration_records_the_version(self):
        """A killed run leaves .migrating behind: finishing it is still a migration, so it records the version."""
        app = self.root / "app"
        app.mkdir()
        for name in ("engine", "xc2"):
            (self.root / name).rename(app / name)
        (app / MARKER).write_text(json.dumps({"moved": ["engine", "xc2"]}), encoding="utf-8")
        self.put_version("0.4.0")

        payload = self.setup.ensure_app_layout(self.root)

        self.assertEqual(payload, app)
        self.assertEqual(self.marker_of(app)["version"], "0.4.0")
        self.assertFalse((app / MARKER).exists())

    def test_a_rolled_back_migration_records_no_version(self):
        real = self.setup._move_payload_dir
        self.setup._move_payload_dir = lambda src, dst: (_ for _ in ()).throw(OSError("simulated lock"))
        try:
            self.assertEqual(self.setup.ensure_app_layout(self.root), self.root)
        finally:
            self.setup._move_payload_dir = real

        self.assertFalse((self.root / "app" / PAYLOAD_MARKER).exists(),
                         "a migration that did not happen must not claim a version")
        self.assertIsNone(self.setup.PAYLOAD_MARKER_WRITTEN)

    # ---- a marker that cannot be written -------------------------------------------------------------------------
    def test_write_payload_marker_does_not_raise_when_app_cannot_be_written(self):
        target = self.base / "not-a-folder"
        target.write_text("a file, not a folder", encoding="utf-8")

        result = self.setup.write_payload_marker(target, "0.3.1", "flat")     # must not raise

        self.assertIsNone(result)
        self.assertFalse((target / PAYLOAD_MARKER).exists())

    def test_write_payload_marker_logs_a_failure_and_leaves_no_half_file(self):
        app = self.root / "app"
        app.mkdir()
        r = FakeRunner()
        real = self.setup.os.replace
        self.setup.os.replace = lambda *a, **kw: (_ for _ in ()).throw(PermissionError("held by a scanner"))
        try:
            result = self.setup.write_payload_marker(app, "0.3.1", "flat", r)
        finally:
            self.setup.os.replace = real

        self.assertIsNone(result)
        self.assertEqual(list(app.iterdir()), [],
                         "the .tmp is removed, so a failed write cannot look like a written marker")
        self.assertTrue(any("cannot record the payload version" in line for line in r.logs), r.logs)

    def test_a_marker_that_cannot_be_written_does_not_undo_the_migration(self):
        """A missing marker costs one needless replace next time - never the install."""
        real = self.setup.write_payload_marker
        self.setup.write_payload_marker = lambda *a, **kw: None
        try:
            payload = self.setup.ensure_app_layout(self.root)
        finally:
            self.setup.write_payload_marker = real

        self.assertEqual(payload, self.root / "app")
        self.assertIsNotNone(self.setup.package_tools(payload))
        self.assertFalse((payload / PAYLOAD_MARKER).exists())
        self.assertIsNone(self.setup.PAYLOAD_MARKER_WRITTEN)

    # ---- --migrate-layout reports the version it wrote ------------------------------------------------------------
    def migrate(self, repo):
        return subprocess.run([sys.executable, str(SETUP), "--migrate-layout", "--repo", str(repo)],
                              capture_output=True, text=True)

    def test_migrate_layout_json_carries_the_version_it_wrote(self):
        self.put_version("0.3.1\n")

        proc = self.migrate(self.root)

        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        parsed = json.loads(proc.stdout)
        self.assertEqual(parsed["version"], "0.3.1")
        self.assertEqual(self.marker_of(self.root / "app")["version"], "0.3.1",
                         "the JSON and the file must agree: the launcher reads both")

    def test_migrate_layout_json_carries_unknown_without_a_version_file(self):
        proc = self.migrate(self.root)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertEqual(json.loads(proc.stdout)["version"], "unknown")

    def test_migrate_layout_json_is_null_on_a_second_run_and_keeps_the_marker(self):
        self.put_version("0.3.1")
        self.assertEqual(self.migrate(self.root).returncode, 0)
        first = (self.root / "app" / PAYLOAD_MARKER).read_bytes()

        again = self.migrate(self.root)

        self.assertEqual(again.returncode, 0, again.stdout + again.stderr)
        parsed = json.loads(again.stdout)
        self.assertIn("version", parsed, "the field is always there, even when this run wrote nothing")
        self.assertIsNone(parsed["version"], "a run that migrated nothing recorded nothing")
        self.assertEqual((self.root / "app" / PAYLOAD_MARKER).read_bytes(), first)

    def test_migrate_layout_json_is_null_when_it_cannot_migrate(self):
        checkout = self.base / "checkout"
        for name in ("tools", "xc2", "third_party"):
            (checkout / name).mkdir(parents=True)

        proc = self.migrate(checkout)

        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertIsNone(json.loads(proc.stdout)["version"])


class MovedInstallTest(unittest.TestCase):
    """Issue #95: renaming the install folder left the exefs/romfs junctions pointing at the old absolute path.

    mklink /J stores an absolute target, so after a rename link.exists() is False (the target is gone) while the
    reparse point itself is still there. The old code therefore tried to create the junction again, mklink failed
    because the path existed, and setup reported "could not link exefs" - an install that had only been renamed
    could not be repaired by running it again.
    """

    def setUp(self):
        self.setup = load_setup()
        self.dir = pathlib.Path(tempfile.mkdtemp())

        class Reporter:
            dry = False

            def log(self, msg):
                pass

            def note_progress(self, msg):
                pass

        self.reporter = Reporter()

    @staticmethod
    def make_dump(base):
        base = pathlib.Path(base)
        (base / "dump").mkdir(parents=True)
        (base / "dump" / "main").write_bytes(b"NSO0")
        return base

    def test_junction_is_repaired_after_the_folder_is_renamed(self):
        install = self.make_dump(self.dir / "install")
        self.assertEqual(self.setup.junction(install / "exefs", install / "dump", self.reporter), 0)
        self.assertTrue((install / "exefs" / "main").is_file())

        moved = self.dir / "renamed"
        install.rename(moved)
        self.assertFalse((moved / "exefs" / "main").is_file(), "the junction should be dangling after the rename")

        self.assertEqual(self.setup.junction(moved / "exefs", moved / "dump", self.reporter), 0)
        self.assertTrue((moved / "exefs" / "main").is_file(), "setup must relink, not fail")

    def test_a_real_folder_is_left_alone(self):
        install = self.make_dump(self.dir / "install")
        real = install / "exefs"
        real.mkdir()
        (real / "main").write_bytes(b"hand-placed")
        self.assertEqual(self.setup.junction(real, install / "dump", self.reporter), 0)
        self.assertEqual((real / "main").read_bytes(), b"hand-placed")


class LinuxPayloadHelpersTest(unittest.TestCase):
    def setUp(self):
        self.setup = load_setup()
        self.dir = pathlib.Path(tempfile.mkdtemp())

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_package_tools_accepts_linux_binaries(self):
        root = self.dir / "pkg"
        py = root / "tools" / "python" / "bin" / "python3"
        zig = root / "tools" / "build" / "zig" / "zig"
        lib = root / "runtime" / "xc2_rt.lib"
        harness = root / "tools" / "spirv_harness" / "spirv_harness"
        val = root / "tools" / "spirv-val" / "spirv-val"
        for f in (py, zig, lib, harness, val):
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(b"ok")
        got = self.setup.package_tools(root)
        self.assertEqual(got, (py, zig, lib))
        self.assertEqual(self.setup.payload_harness_path(root), harness)
        self.assertEqual(self.setup.payload_spirv_val_path(root), val)

    @unittest.skipIf(sys.platform == "win32", "POSIX Wine Z: path mapping test")
    def test_win_path_and_ini_path_value_preserve_symlinks(self):
        install = self.dir / "install"
        ext = self.dir / "external_romfs"
        install.mkdir()
        ext.mkdir()
        os.symlink(str(ext), str(install / "romfs"))
        self.assertEqual(self.setup.ini_path_value(install / "romfs", install), "romfs")
        self.assertEqual(self.setup.win_path("/opt/xc2/main"), r"Z:\opt\xc2\main")
        self.assertEqual(self.setup.ini_path_value("/opt/xc2/exefs", install), r"Z:\opt\xc2\exefs")

    @unittest.skipIf(sys.platform == "win32", "POSIX runner parsing test")
    def test_resolve_windows_runner_splits_env_and_quoted_cmd(self):
        cmd, env = self.setup.resolve_windows_runner('PROTON_LOG=1 "/opt/Proton Experimental/proton" waitforexitandrun')
        self.assertEqual(env, {"PROTON_LOG": "1"})
        self.assertEqual(cmd, ["/opt/Proton Experimental/proton", "waitforexitandrun"])


if __name__ == "__main__":
    unittest.main()
