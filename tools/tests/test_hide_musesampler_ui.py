#!/usr/bin/env python3
"""Regression checks that MuseSampler diagnostics stay hidden in MeloPresto Score."""

import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
CHECKER = ROOT / "tools/check-musesampler-hidden.py"


def read_repo_file(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


class HideMuseSamplerUiTests(unittest.TestCase):
    def test_musesampler_hidden_gate_passes(self):
        result = subprocess.run(["python3", str(CHECKER)], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)

    def test_musesampler_hidden_gate_rejects_missing_store_profile_switch(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for relative in (
                "MeloScoreStoreProfile.cmake",
                "tools/release/macos-release.sh",
                "src/appshell/qml/MuseScore/AppShell/appmenumodel.cpp",
            ):
                path = root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(read_repo_file(relative), encoding="utf-8")
            profile = root / "MeloScoreStoreProfile.cmake"
            profile.write_text(
                profile.read_text(encoding="utf-8").replace(
                    "set(MUSE_MODULE_MUSESAMPLER OFF CACHE BOOL \"Build the MuseSampler module\" FORCE)",
                    "",
                ),
                encoding="utf-8",
            )
            result = subprocess.run(
                ["python3", str(CHECKER), "--root", root], text=True, capture_output=True
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("MUSE_MODULE_MUSESAMPLER", result.stderr)

    def test_macos_release_disables_musesampler_module(self):
        script = read_repo_file("tools/release/macos-release.sh")
        self.assertIn("-DMUSE_MODULE_MUSESAMPLER=OFF", script)

    def test_musesampler_shortcuts_only_register_with_module(self):
        cmake = read_repo_file("src/framework/musesampler/CMakeLists.txt")
        self.assertIn("muse_create_module(muse_musesampler", cmake)
        parent = read_repo_file("src/framework/CMakeLists.txt")
        self.assertRegex(parent, r"if \(MUSE_MODULE_MUSESAMPLER\)")


if __name__ == "__main__":
    unittest.main()