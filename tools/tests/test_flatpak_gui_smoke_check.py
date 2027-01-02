# SPDX-License-Identifier: GPL-3.0-only
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / ".github/scripts/flatpak_gui_smoke_check.py"


class FlatpakGuiSmokeCheckTests(unittest.TestCase):
    def run_checker(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            ["python3", str(SCRIPT), *args],
            cwd=ROOT,
            text=True,
            capture_output=True,
            check=False,
        )

    def test_self_test_passes(self):
        proc = self.run_checker("--self-test")
        self.assertEqual(proc.returncode, 0, proc.stderr or proc.stdout)

    def test_qml_failure_fixture_rejected(self):
        log = ROOT / ".github/scripts/fixtures/flatpak_gui_smoke/qml_failure.log"
        proc = self.run_checker("--log", str(log), "--exit-code", "124")
        self.assertNotEqual(proc.returncode, 0)


if __name__ == "__main__":
    unittest.main()