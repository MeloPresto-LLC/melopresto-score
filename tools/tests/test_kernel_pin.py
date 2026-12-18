# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the Kernel pin against a temporary local Git repository."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


SCORE = Path(__file__).resolve().parents[2]


class KernelPinTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.helper = self.root / "tools/kernel/sync-kernel.py"
        self.helper.parent.mkdir(parents=True)
        shutil.copyfile(SCORE / "tools/kernel/sync-kernel.py", self.helper)
        self.pin = json.loads((SCORE / "kernel-pin.json").read_text())
        self.source = self.root / "source"
        self.source.mkdir()
        self.git("init", "-q", "-b", "main")
        (self.source / "input").write_text("pinned")
        self.git("add", "input")
        self.commit("Initial revision")
        self.pin["sha"] = self.git("rev-parse", "HEAD")
        self.write_pin()
        self.commit("Advance main")
        self.checkout = self.root / "selected Kernel"
        self.env = dict(os.environ, MELO_ROOT=str(self.checkout), GIT_CONFIG_COUNT="1",
                        GIT_CONFIG_KEY_0=f"url.{self.source.as_uri()}.insteadOf",
                        GIT_CONFIG_VALUE_0=f"https://github.com/{self.pin['repository']}.git")

    def git(self, *args):
        return subprocess.check_output(["git", "-C", self.source, *args], text=True).strip()

    def commit(self, message):
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.com",
                 "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-qm", message)

    def write_pin(self):
        (self.root / "kernel-pin.json").write_text(json.dumps(self.pin))

    def run_helper(self, action, expected=0):
        result = subprocess.run([sys.executable, self.helper, action], env=self.env,
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, expected, result.stderr)
        return result.stderr

    def test_sync_uses_commit_and_preserves_edits(self):
        self.run_helper("sync")
        self.assertEqual(subprocess.check_output(["git", "-C", self.checkout, "rev-parse", "HEAD"],
                                                 text=True).strip(), self.pin["sha"])
        self.run_helper("verify")
        (self.checkout / "input").write_text("local edit")
        for action in ("sync", "verify"):
            self.assertIn("tracked changes", self.run_helper(action, 1))
        self.assertEqual((self.checkout / "input").read_text(), "local edit")

    def test_short_pin_rejected_before_fetch(self):
        self.pin["sha"] = self.pin["sha"][:7]
        self.write_pin()
        self.assertIn("40-hex", self.run_helper("sync", 1))
        self.assertFalse(self.checkout.exists())

    def test_release_rejects_mismatch_before_build(self):
        output = self.root / "output"
        before = self.git("rev-parse", "HEAD")
        result = subprocess.run(["bash", SCORE / "tools/release/macos-release.sh",
                                 "--melo-root", self.source, "--output-dir", output],
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("Kernel SHA mismatch", result.stderr)
        self.assertIn(before, result.stderr)
        self.assertEqual(self.git("rev-parse", "HEAD"), before)
        self.assertFalse(output.exists())
