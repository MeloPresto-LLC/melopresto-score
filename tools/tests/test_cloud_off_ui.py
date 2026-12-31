#!/usr/bin/env python3
"""Regression checks ensuring cloud-only UI stays gated when cloud is disabled."""

import re
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def read_repo_file(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def block_containing(text: str, marker: str, lookback: int = 400, lookahead: int = 400) -> str:
    index = text.find(marker)
    if index == -1:
        raise AssertionError(f"Marker not found: {marker!r}")
    start = max(0, index - lookback)
    end = min(len(text), index + len(marker) + lookahead)
    return text[start:end]


class CloudOffUiGateTests(unittest.TestCase):
    def test_scores_page_gates_online_items(self):
        qml = read_repo_file("src/project/qml/MuseScore/Project/ScoresPage.qml")

        online_tab = block_containing(qml, 'navigation.name: "MyOnlineScores"', lookback=250, lookahead=120)
        self.assertIn("visible: scoresPageModel.cloudAvailable", online_tab)
        self.assertIn("enabled: scoresPageModel.cloudAvailable", online_tab)

        score_manager_btn = block_containing(qml, 'navigation.name: "ScoreManager"', lookback=250, lookahead=200)
        self.assertIn("visible: scoresPageModel.cloudAvailable", score_manager_btn)
        self.assertIn("enabled: scoresPageModel.cloudAvailable", score_manager_btn)

        convert_btn = block_containing(qml, 'navigation.name: "ConvertFileToScore"', lookback=200, lookahead=180)
        self.assertIn("visible: scoresPageModel.cloudAvailable", convert_btn)
        self.assertIn("enabled: scoresPageModel.cloudAvailable", convert_btn)

        refresh_btn = block_containing(qml, "id: refreshButton", lookback=40, lookahead=120)
        self.assertIn("visible: scoresPageModel.cloudAvailable && tabBar.currentIndex === 1", refresh_btn)

        self.assertIn('case "myOnlineScores": scoresPageModel.tabIndex = scoresPageModel.cloudAvailable ? 1 : 0', qml)
        self.assertIn("if (!scoresPageModel.cloudAvailable || tabBar.currentIndex === 0)", qml)

    def test_scores_page_model_exposes_cloud_availability_and_null_guards(self):
        header = read_repo_file("src/project/qml/MuseScore/Project/internal/ScoresPage/scorespagemodel.h")
        source = read_repo_file("src/project/qml/MuseScore/Project/internal/ScoresPage/scorespagemodel.cpp")

        self.assertIn("Q_PROPERTY(bool cloudAvailable READ cloudAvailable CONSTANT)", header)
        self.assertIn("muse::cloudModuleEnabled() && museScoreComService() != nullptr", source)

        open_mgr = block_containing(source, "void ScoresPageModel::openScoreManager()", lookback=0, lookahead=220)
        self.assertIn("if (!cloudService)", open_mgr)
        self.assertNotIn("museScoreComService()->scoreManagerUrl()", open_mgr)

        view_online = block_containing(source, "void ScoresPageModel::viewOnline(int scoreId)", lookback=0, lookahead=260)
        self.assertIn("!cloudService", view_online)
        self.assertNotIn("museScoreComService()->downloadScoreInfo", view_online)

    def test_home_and_score_item_menu_gate_cloud_ui(self):
        home_menu = read_repo_file("src/appshell/qml/MuseScore/AppShell/HomePage/HomeMenu.qml")
        account_btn = block_containing(home_menu, "AccountInfoButton {", lookback=0, lookahead=160)
        self.assertIn("visible: api.cloudEnabled", account_btn)
        self.assertIn("enabled: api.cloudEnabled", account_btn)

        home_page = read_repo_file("src/appshell/qml/MuseScore/AppShell/HomePage/HomePage.qml")
        self.assertIn('if (!api.cloudEnabled && name === "account")', home_page)

        item_menu = read_repo_file("src/project/qml/MuseScore/Project/internal/ScoresPage/ScoreItemMenuButton.qml")
        self.assertGreaterEqual(item_menu.count("root.isCloud && api.cloudEnabled"), 3)

    def test_file_menu_and_publish_toolbar_guard_cloud_actions(self):
        app_menu = read_repo_file("src/appshell/qml/MuseScore/AppShell/appmenumodel.cpp")
        for action in ('"file-save-to-cloud"', '"Pu&blish online"', '"file-convert-to-score"'):
            snippet = block_containing(app_menu, action, lookback=120, lookahead=120)
            self.assertIn("#ifdef MUSE_MODULE_CLOUD", snippet, f"{action} must be guarded by MUSE_MODULE_CLOUD")

        publish_tb = read_repo_file("src/appshell/qml/MuseScore/AppShell/PublishPage/publishtoolbarmodel.cpp")
        for action in ('"file-publish"', '"file-share-audio"'):
            snippet = block_containing(publish_tb, action, lookback=160, lookahead=160)
            self.assertIn("#ifdef MUSE_MODULE_CLOUD", snippet, f"{action} must be guarded by MUSE_MODULE_CLOUD")

    def test_macos_release_script_uses_store_build(self):
        script = read_repo_file("tools/release/macos-release.sh")
        self.assertIn("-DMELO_SCORE_STORE_PROFILE=ON", script)
        self.assertIn("-DMELO_SCORE_STORE_BUILD=ON", script)
        self.assertIn("-DMELO_DIRECT_DOWNLOAD_UPDATER=OFF", script)
        self.assertNotIn("-DMELO_SCORE_STORE_PROFILE=OFF", script)
        self.assertNotIn("-DMELO_SCORE_STORE_BUILD=OFF", script)
        self.assertIn("check-store-profile.sh", script)
        self.assertIn("QtNetworkAuth.framework", script)
        self.assertIn("Sparkle.framework", script)

        workflow = read_repo_file(".github/workflows/score-macos-package-candidate.yml")
        self.assertIn("check-store-profile.sh", workflow)
        self.assertIn("check-store-endpoints.py", workflow)
        self.assertIn("store-profile-verified=yes", workflow)

    def test_check_store_endpoints_rejects_cloud_urls_and_allows_unrelated_domains(self):
        checker = ROOT / "tools/lib/check-store-endpoints.py"
        with tempfile.TemporaryDirectory() as tmp:
            clean = Path(tmp) / "clean.bin"
            clean.write_bytes(b"https://masteringmusescore.com/musescore4\x00https://musescore.org/\x00")
            res = subprocess.run(["python3", str(checker), str(clean)], text=True, capture_output=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            for label, payload in (
                ("musescore-ascii", b"https://desktop.musescore.com/editor/v1"),
                ("audio-ascii", b"https://api.audio.com/auth/token"),
                ("musescore-utf16le", "https://musescore.com/my-scores".encode("utf-16le")),
                ("audio-utf16be", "https://audio.com/auth/sign-in".encode("utf-16be")),
            ):
                bad = Path(tmp) / f"{label}.bin"
                bad.write_bytes(b"x" + payload + b"\x00")
                res = subprocess.run(["python3", str(checker), str(bad)], text=True, capture_output=True)
                self.assertEqual(res.returncode, 1, f"{label} should have failed: {res.stdout}")

    def test_qml_api_exposes_cloud_enabled_property(self):
        policy = read_repo_file("src/framework/global/productpolicy.h")
        self.assertRegex(policy, r"inline\s+constexpr\s+bool\s+cloudModuleEnabled\s*\(\)")
        self.assertIn("#ifdef MUSE_MODULE_CLOUD", policy)

        qmlapi_h = read_repo_file("src/framework/ui/view/qmlapi.h")
        self.assertIn("Q_PROPERTY(bool cloudEnabled READ cloudEnabled CONSTANT)", qmlapi_h)

        qmlapi_cpp = read_repo_file("src/framework/ui/view/qmlapi.cpp")
        self.assertIn("return muse::cloudModuleEnabled();", qmlapi_cpp)


if __name__ == "__main__":
    unittest.main()
