# SPDX-License-Identifier: GPL-3.0-only
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "check-test-writes.py"
spec = importlib.util.spec_from_file_location("check_test_writes", SCRIPT)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class CheckTestWrites(unittest.TestCase):
    def run_check(self, code):
        with tempfile.TemporaryDirectory() as folder:
            root, home = Path(folder, "root"), Path(folder, "home")
            root.mkdir()
            home.mkdir()
            (root / "kept.txt").write_text("before")
            command = [sys.executable, "-c", code, str(root), str(home)]
            return check.run(command, str(root), str(home))

    def test_clean_run_passes(self):
        self.assertEqual(self.run_check("pass"), 0)

    def test_runner_reports_are_allowed(self):
        self.assertEqual(self.run_check(
            "import sys, pathlib; d = pathlib.Path(sys.argv[1], 'test-results'); d.mkdir(); (d / 'a.xml').touch()"), 0)

    def test_runner_report_file_is_allowed(self):
        self.assertEqual(self.run_check("import sys, pathlib; pathlib.Path(sys.argv[1], 'test-results').touch()"), 0)

    def test_new_file_in_checkout_fails(self):
        self.assertEqual(self.run_check("import sys, pathlib; pathlib.Path(sys.argv[1], 'out.mscx').touch()"), 1)

    def test_changed_file_in_checkout_fails(self):
        self.assertEqual(self.run_check("import sys, pathlib; pathlib.Path(sys.argv[1], 'kept.txt').write_text('later!!')"), 1)

    def test_new_entry_in_home_fails(self):
        self.assertEqual(self.run_check("import sys, pathlib; pathlib.Path(sys.argv[2], 'out.mscx').touch()"), 1)

    def test_command_status_is_kept(self):
        self.assertEqual(self.run_check("raise SystemExit(7)"), 7)


if __name__ == "__main__":
    unittest.main()
