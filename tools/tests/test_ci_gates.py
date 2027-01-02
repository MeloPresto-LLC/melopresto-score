#!/usr/bin/env python3
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


class CiGateTests(unittest.TestCase):
    def test_license_notice_check_passes(self):
        result = subprocess.run(["python3", str(ROOT / "tools/check-score-license-notices.py")], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("fdk-aac", result.stdout)

    def test_license_notice_check_rejects_missing_fdk_notice(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for relative in ("LICENSE.txt", "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/NOTICE", "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/MODULE_LICENSE_FRAUNHOFER", "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/METADATA"):
                path = root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("GNU GENERAL PUBLIC LICENSE\n")
            (root / "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/NOTICE").write_text("FDK AAC Codec\nFraunhofer\n")
            (root / "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/METADATA").write_text("license_note: FDK AAC Fraunhofer\n")
            (root / "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/NOTICE").write_text("missing marker\n")
            result = subprocess.run(["python3", str(ROOT / "tools/check-score-license-notices.py"), "--root", root], text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("NOTICE", result.stderr)

    def test_store_profile_gate_requires_build_dir(self):
        result = subprocess.run([str(ROOT / "tools/check-store-profile.sh")], text=True, capture_output=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn("usage:", result.stderr)

    def test_privacy_policy_url_allowlist_passes(self):
        checker = ROOT / ".github/scripts/check_privacy_policy_url_allowlist.py"
        result = subprocess.run(["python3", str(checker), "--source"], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)

    def test_privacy_policy_url_allowlist_self_test_rejects_bad_fixture(self):
        checker = ROOT / ".github/scripts/check_privacy_policy_url_allowlist.py"
        result = subprocess.run(["python3", str(checker), "--self-test"], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("mismatching fixture failed as required", result.stdout)

    def test_hash_artifacts_has_pass_and_fail_fixture(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "report.txt").write_text("pass\n")
            output = root / "SHA256SUMS"
            result = subprocess.run(["python3", str(ROOT / "tools/hash-artifacts.py"), str(root), "--output", output], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("report.txt", output.read_text())
            empty = root / "empty"
            empty.mkdir()
            result = subprocess.run(["python3", str(ROOT / "tools/hash-artifacts.py"), str(empty), "--output", empty / "SHA256SUMS"], text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
