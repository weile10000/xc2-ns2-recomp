"""Host-only tests of the shared Alvis editor and XC2 adapter."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cpp_env import ensure_msvc_env

ROOT = Path(__file__).resolve().parents[2]


class AlvisTests(unittest.TestCase):
    def test_editor(self):
        self.build_and_run("test_alvis")

    @unittest.skipUnless(os.name == "nt", "XC2 runtime headers require Windows")
    def test_panel(self):
        self.build_and_run("test_alvis_panel")

    @unittest.skipUnless(os.name == "nt", "XC2 runtime headers require Windows")
    def test_inventory(self):
        self.build_and_run("test_alvis_inventory")

    def test_shell_logic(self):
        self.build_and_run("test_alvis_shell_logic")

    def test_party_logic(self):
        self.build_and_run("test_alvis_party_logic")

    def test_blades_logic(self):
        self.build_and_run("test_alvis_blades_logic")

    def test_character_logic(self):
        self.build_and_run("test_alvis_character_logic")

    def test_presets_logic(self):
        self.build_and_run("test_alvis_presets_logic")

    def test_inventory_logic(self):
        self.build_and_run("test_alvis_inventory_logic")

    def test_logos_logic(self):
        self.build_and_run("test_alvis_logos_logic")

    def build_and_run(self, name):
        if os.name == "nt":
            ensure_msvc_env()
        names = ("clang-cl", "cl", "clang++", "g++") if os.name == "nt" else ("g++", "clang++")
        compiler = next((shutil.which(c) for c in names if shutil.which(c)), None)
        if not compiler:
            self.skipTest("C++20 compiler unavailable")
        src = ROOT / "xc2" / "tests" / (name + ".cpp")
        includes = ["-I" + str(ROOT / d) for d in (
            "xc2/src", "third_party/fefw-recomp/runtime/include", "third_party/nxrecomp/recomp/include")]
        with tempfile.TemporaryDirectory(prefix="alvis_") as tmp:
            exe = Path(tmp) / (name + (".exe" if os.name == "nt" else ""))
            if Path(compiler).stem.lower() in ("clang-cl", "cl"):
                opts = ["/nologo", "/std:c++20", "/EHsc", "/utf-8", "/Fe:" + str(exe)]
            else:
                opts = ["-std=c++20", "-o", str(exe)]
            subprocess.run([compiler, *opts, *includes, str(src)], cwd=tmp, check=True)
            subprocess.run([str(exe)], cwd=tmp, check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
