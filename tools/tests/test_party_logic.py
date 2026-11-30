#!/usr/bin/env python3
"""Compiles and runs the host C++20 unit tests in xc2/tests/test_party_logic.cpp (no game dump required)."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEST_SRC = ROOT / "xc2" / "tests" / "test_party_logic.cpp"


def find_cpp_compiler():
    for name in ("g++", "clang++", "clang-cl", "cl"):
        path = shutil.which(name)
        if path:
            return name, path
    if os.name == "nt":
        prog = os.environ.get("ProgramFiles", r"C:\Program Files")
        for name, exe in (("clang++", "clang++.exe"), ("clang-cl", "clang-cl.exe")):
            cand = Path(prog) / "LLVM" / "bin" / exe
            if cand.is_file():
                return name, str(cand)
    return None, None


class PartyLogicCppTests(unittest.TestCase):
    def test_party_logic_suite(self):
        name, compiler = find_cpp_compiler()
        if not compiler:
            self.skipTest("no host C++ compiler (g++/clang++/clang-cl/cl) on PATH")

        with tempfile.TemporaryDirectory(prefix="xc2_party_test_") as td:
            exe = Path(td) / ("test_party_logic.exe" if os.name == "nt" else "test_party_logic")
            if name in ("clang-cl", "cl"):
                cmd = [compiler, "/nologo", "/std:c++20", "/W4", "/EHsc", str(TEST_SRC), f"/Fe:{exe}"]
            else:
                cmd = [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(TEST_SRC), "-o", str(exe)]

            comp = subprocess.run(cmd, cwd=td, capture_output=True, text=True)
            self.assertEqual(comp.returncode, 0, f"compile failed:\n{comp.stdout}\n{comp.stderr}")

            run = subprocess.run([str(exe)], cwd=td, capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f"test binary failed:\n{run.stdout}\n{run.stderr}")


if __name__ == "__main__":
    unittest.main()
