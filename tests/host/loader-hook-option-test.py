#!/usr/bin/env python3
"""Configure the PPU project-include chain with a host compiler and an isolated SDK layout."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class LoaderOption(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.sdk = self.root / "package"
        shutil.copytree(ROOT / "cmake", self.sdk / "cmake")
        for part in ("hook", "common"):
            path = Path("tools/ps3dk-run") / part
            shutil.copytree(ROOT / path, self.sdk / path)
        self.toolchain = self.sdk / "cmake/ps3-prof-register.cmake"
        (self.root / "app.cpp").write_text("int main() { return 0; }\n")
        (self.root / "CMakeLists.txt").write_text("""cmake_minimum_required(VERSION 3.20)
project(option_test CXX)
if(NOT OMIT_APP)
    add_executable(app app.cpp)
endif()
if(ADD_MODULE)
    add_executable(module app.cpp)
    set_property(TARGET module PROPERTY _ps3dk_prx TRUE)
endif()
""")

    def configure(self, *args, error=None):
        result = subprocess.run(["cmake", "-S", self.root, "-B", self.root / "out", "-G", "Ninja",
                                 f"-DCMAKE_TOOLCHAIN_FILE={self.toolchain}", *args],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if error:
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn(error, result.stdout)
        else:
            self.assertEqual(result.returncode, 0, result.stdout)
            return result.stdout

    def test_switch(self):
        ninja = self.root / "out/build.ninja"
        self.configure()
        self.assertNotIn("ps3dk_run_hook", ninja.read_text())
        self.configure("-DPS3_LOADER_HOOK=ON", "-DADD_MODULE=ON")
        self.assertIn("hook_main_app.cpp", ninja.read_text())
        self.assertNotIn("hook_main_module", ninja.read_text())
        self.configure("-DPS3_LOADER_HOOK=OFF")
        self.assertNotIn("ps3dk_run_hook", ninja.read_text())

    def test_both_paths_once(self):
        legacy = ROOT / "tests/hardware/psgl-sample-boot/run-hook-inject.cmake"
        log = self.configure("-DPS3_LOADER_HOOK=ON", f"-DCMAKE_PROJECT_INCLUDE={legacy}")
        self.assertEqual(log.count("hook linked into app"), 1)

    def test_missing_file_even_after_success(self):
        self.configure("-DPS3_LOADER_HOOK=ON")
        (self.sdk / "tools/ps3dk-run/hook/ps3dk_run_exit.c").unlink()
        self.configure("-DPS3_LOADER_HOOK=ON", error="ps3dk_run_exit.c")
        self.configure("-DPS3_LOADER_HOOK=OFF")

    def test_prx_only_and_explicit_filter(self):
        self.configure("-DPS3_LOADER_HOOK=ON", "-DOMIT_APP=ON", "-DADD_MODULE=ON")
        self.configure("-DPS3DK_RUN_HOOK_TARGETS=module", error="names a PRX module")

    def test_empty_project(self):
        self.configure("-DPS3_LOADER_HOOK=ON", "-DOMIT_APP=ON", error="no executable target")


if __name__ == "__main__":
    unittest.main()
