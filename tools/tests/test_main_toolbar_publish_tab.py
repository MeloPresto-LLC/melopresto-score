#!/usr/bin/env python3
"""Regression checks for the main toolbar print/export tab label (D-077)."""

import subprocess
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
CHECKER = ROOT / ".github/scripts/check_main_toolbar_publish_tab.py"


class MainToolbarPublishTabTests(unittest.TestCase):
    def test_main_toolbar_publish_tab_gate_passes(self):
        result = subprocess.run(
            ["python3", str(CHECKER), "--source"], text=True, capture_output=True
        )
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)

    def test_main_toolbar_publish_tab_gate_self_test_rejects_bad_fixture(self):
        result = subprocess.run(
            ["python3", str(CHECKER), "--self-test"], text=True, capture_output=True
        )
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("self-test passed", result.stdout)

    def test_main_toolbar_publish_tab_gate_rejects_publish_label(self):
        fixture = ROOT / ".github/scripts/fixtures/main_toolbar_publish_tab_bad"
        result = subprocess.run(
            ["python3", str(CHECKER), "--source", "--root", fixture],
            text=True,
            capture_output=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Publish", result.stderr)


if __name__ == "__main__":
    unittest.main()