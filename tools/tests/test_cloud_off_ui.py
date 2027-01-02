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
        account_btn = block_containing(home_menu, 'source: "CloudAccountButton.qml"', lookback=120, lookahead=20)
        self.assertIn("active: api.cloudEnabled", account_btn)
        self.assertIn("visible: active", account_btn)

        home_page = read_repo_file("src/appshell/qml/MuseScore/AppShell/HomePage/HomePage.qml")
        self.assertIn('if (!api.cloudEnabled && name === "account")', home_page)

        item_menu = read_repo_file("src/project/qml/MuseScore/Project/internal/ScoresPage/ScoreItemMenuButton.qml")
        self.assertGreaterEqual(item_menu.count("root.isCloud && api.cloudEnabled"), 3)

    def test_save_and_publish_preferences_gate_cloud_sections(self):
        page = read_repo_file("src/preferences/qml/MuseScore/Preferences/SaveAndPublishPreferencesPage.qml")
        self.assertIn("active: api.cloudEnabled", page)
        self.assertIn('setSource("internal/CloudSaveSections.qml"', page)
        # Local save preferences stay available.
        self.assertIn("AutoSaveSection {", page)
        self.assertIn('navigation.name: "MeloSaveWarning"', page)

    def test_cloud_qml_is_not_built_without_the_cloud_module(self):
        modules = {
            "src/preferences/qml/MuseScore/Preferences": (
                "CloudSaveSections", "SaveToCloudSection", "PublishMuseScoreComSection"),
            "src/project/qml/MuseScore/Project": (
                "AlsoShareAudioComDialog", "AskSaveLocationTypeDialog", "SaveToCloudDialog", "ProjectUploadedDialog",
                "UploadProgressDialog", "DeleteCloudScoreDialog", "ConvertFileToScoreDialog",
                "ConvertFileProcessingDialog", "SelectFilePage", "SaveLocationOption", "CloudScoreIndicatorButton",
                "OnlineScoresView", "ReviewScoreQualityPanel"),
            "src/appshell/qml/MuseScore/AppShell": ("CloudAccountButton", "CloudAccountPage", "CloudReviewPanel"),
        }
        for module, names in modules.items():
            cmake = read_repo_file(f"{module}/CMakeLists.txt")
            guarded = "".join(re.findall(r"if \(MUSE_MODULE_CLOUD\)\n(.*?)endif\(\)", cmake, re.DOTALL))
            for name in names:
                self.assertIn(f"{name}.qml", guarded, name)
                self.assertEqual(cmake.count(f"{name}.qml"), guarded.count(f"{name}.qml"), name)

        # No built QML outside the cloud-only files may import the cloud module.
        cloud_only = {name for names in modules.values() for name in names}
        for path in (ROOT / "src").rglob("*.qml"):
            relative = path.relative_to(ROOT).as_posix()
            if relative.startswith(("src/framework/cloud/", "src/framework/stubs/cloud/")):
                continue
            if "import Muse.Cloud" in path.read_text(encoding="utf-8"):
                self.assertIn(path.stem, cloud_only, relative)

        # Nor may they name a cloud-only type or folder: QML would then fail to load at run time.
        cloud_folders = ("internal/ConvertFileToScore", "internal/SaveToCloud")
        guarded_types = set(cloud_only)
        for folder in cloud_folders:
            guarded_types.update(p.stem for p in (ROOT / "src/project/qml/MuseScore/Project" / folder).glob("*.qml"))
        use = re.compile(r"^\s*(?:" + "|".join(sorted(guarded_types)) + r")\s*\{|^import \"(?:"
                         + "|".join(cloud_folders) + r")\"", re.MULTILINE)
        for path in (ROOT / "src").rglob("*.qml"):
            relative = path.relative_to(ROOT).as_posix()
            if relative.startswith("src/framework/") or path.stem in guarded_types:
                continue
            self.assertIsNone(use.search(path.read_text(encoding="utf-8")), relative)

        # The placeholder cloud QML module (CloudScoresView and account stubs) is not built.
        self.assertNotIn("add_subdirectory", read_repo_file("src/framework/stubs/cloud/CMakeLists.txt"))

    def test_shortcuts_list_omits_cloud_actions(self):
        # The Shortcuts list is built from the registered UI actions.
        actions = read_repo_file("src/project/internal/projectuiactions.cpp")
        body = actions[actions.index("ProjectUiActions::actionsList() const"):].split("\n}\n", 1)[0]
        self.assertIn("if (muse::cloudModuleEnabled())", body)
        for code in ("file-save-to-cloud", "file-publish", "file-share-audio", "file-convert-to-score"):
            self.assertIn(f'action.code != "{code}"', body)

    def test_online_sounds_are_hidden_without_the_cloud_module(self):
        model = read_repo_file("src/preferences/qml/MuseScore/Preferences/audiomidipreferencesmodel.cpp")
        body = model[model.index("AudioMidiPreferencesModel::onlineSoundsSectionVisible() const"):].split("\n}\n", 1)[0]
        self.assertIn("return muse::cloudModuleEnabled();", body)
        self.assertNotIn("return true;", body)

        menu = read_repo_file("src/appshell/qml/MuseScore/AppShell/appmenumodel.cpp")
        self.assertIn("if (muse::cloudModuleEnabled() && isMuseSamplerModuleAdded()) {\n"
                      '        helpItems << makeMenuItem("clear-online-sounds-cache");', menu)
        self.assertEqual(menu.count('"clear-online-sounds-cache"'), 1)

        # The Shortcuts list is built from the registered UI actions.
        actions = read_repo_file("src/playback/internal/playbackuiactions.cpp")
        body = actions[actions.index("PlaybackUiActions::actionsList() const"):].split("\n}\n", 1)[0]
        gated = body.split("if (muse::cloudModuleEnabled()) {", 1)[1].split("}", 1)[0]
        self.assertIn("s_onlineSoundsActions.cbegin()", gated)

    def test_about_omits_the_upstream_privacy_line_without_the_cloud_module(self):
        dialog = read_repo_file("src/appshell/qml/MuseScore/AppShell/AboutDialog.qml")
        label = dialog[:dialog.index("See our <a href=")].rsplit("StyledTextLabel {", 1)[1]
        self.assertIn("visible: api.cloudEnabled", label)
        # Attribution and copyright stay.
        self.assertIn("Based on <a href=\\\"https://musescore.org\\\">MuseScore Studio</a>.", dialog)
        self.assertIn("Copyright © 1999-2026 MuseScore Limited and others.", dialog)

    def test_privacy_policy_links_open_our_own_policy(self):
        policy = read_repo_file("src/framework/global/productpolicy.h")
        self.assertIn('PRIVACY_POLICY_URL = "https://www.melopresto.com/privacy/";', policy)

        # Both implementations: builds without the update module use the stub.
        for relative, name in (
            ("src/framework/update/internal/updateconfiguration.cpp", "UpdateConfiguration"),
            ("src/framework/stubs/update/updateconfigurationstub.cpp", "UpdateConfigurationStub"),
        ):
            source = read_repo_file(relative)
            body = source[source.index(f"{name}::museScorePrivacyPolicyUrl() const"):].split("\n}\n", 1)[0]
            self.assertRegex(body, r"return (muse::)?PRIVACY_POLICY_URL;", relative)

        # No source builds the upstream desktop privacy-policy address.
        for path in (ROOT / "src").rglob("*"):
            if path.suffix in (".cpp", ".h", ".qml", ".cfg", ".mm"):
                text = path.read_text(encoding="utf-8", errors="replace")
                self.assertNotIn("desktop-privacy-policy", text, path.relative_to(ROOT).as_posix())

    def test_musehub_api_compiled_out_when_cloud_is_off(self):
        source = read_repo_file("src/musesounds/internal/musesoundsconfiguration.cpp")
        guarded = re.findall(
            r"#if defined\(MELO_SCORE_STORE_BUILD\) \|\| !defined\(MUSE_MODULE_CLOUD\)\n.*?#else\n(.*?)#endif",
            source, re.DOTALL)
        total = len(re.findall(r"customers-api(?:-dev)?\.musehub\.com", source))
        inside = sum(len(re.findall(r"customers-api(?:-dev)?\.musehub\.com", block)) for block in guarded)
        self.assertEqual(total, 3)
        self.assertEqual(inside, total)

    def test_file_menu_and_publish_toolbar_guard_cloud_actions(self):
        app_menu = read_repo_file("src/appshell/qml/MuseScore/AppShell/appmenumodel.cpp")
        for action in ('"file-save-to-cloud"', '"Pu&blish online"', '"file-convert-to-score"'):
            snippet = block_containing(app_menu, action, lookback=120, lookahead=120)
            self.assertIn("#ifdef MUSE_MODULE_CLOUD", snippet, f"{action} must be guarded by MUSE_MODULE_CLOUD")

        publish_tb = read_repo_file("src/appshell/qml/MuseScore/AppShell/PublishPage/publishtoolbarmodel.cpp")
        for action in ('"file-publish"', '"file-share-audio"'):
            snippet = block_containing(publish_tb, action, lookback=160, lookahead=160)
            self.assertIn("#ifdef MUSE_MODULE_CLOUD", snippet, f"{action} must be guarded by MUSE_MODULE_CLOUD")

    def test_macos_release_keeps_sparkle_and_disables_cloud(self):
        script = read_repo_file("tools/release/macos-release.sh")
        self.assertIn("-DMELO_SCORE_STORE_PROFILE=OFF", script)
        self.assertIn("-DMELO_SCORE_STORE_BUILD=OFF", script)
        self.assertIn("-DMELO_DIRECT_DOWNLOAD_UPDATER=ON", script)
        self.assertIn("-DMUSE_MODULE_CLOUD=OFF", script)
        self.assertIn("-DMUSE_MODULE_CLOUD_MUSESCORECOM=OFF", script)
        self.assertNotIn("-DMELO_SCORE_STORE_PROFILE=ON", script)
        self.assertNotIn("-DMELO_SCORE_STORE_BUILD=ON", script)
        self.assertNotIn("-DMELO_DIRECT_DOWNLOAD_UPDATER=OFF", script)
        self.assertIn("verify_sparkle_public_key", script)
        self.assertIn("verify_cloud_off_bundle", script)
        self.assertIn("cloud-off-verified=$CLOUD_OFF_VERIFIED", script)
        self.assertIn("check-store-endpoints.py", script)
        self.assertIn("QtNetworkAuth.framework", script)
        self.assertIn("Sparkle.framework", script)
        self.assertIn("https://melopresto.com/updates/score/${VERSION}.html", script)

        workflow = read_repo_file(".github/workflows/score-macos-package-candidate.yml")
        self.assertIn("cloud-off-verified=yes", workflow)
        self.assertIn("sparkle-public-ed-key=yes", workflow)
        self.assertIn("test -d \"$contents/Frameworks/Sparkle.framework\"", workflow)
        self.assertIn("test -d \"$dmg_app/Contents/Frameworks/Sparkle.framework\"", workflow)
        self.assertIn("test ! -e \"$contents/Frameworks/QtNetworkAuth.framework\"", workflow)
        self.assertIn("test ! -e \"$dmg_app/Contents/Frameworks/QtNetworkAuth.framework\"", workflow)
        self.assertIn("check-store-endpoints.py", workflow)

    def test_cloud_off_guards_exclude_network_auth_and_redirect_urls(self):
        setup_qt = read_repo_file("buildscripts/cmake/SetupQt6.cmake")
        network_auth = block_containing(setup_qt, "NetworkAuth", lookback=80, lookahead=80)
        self.assertIn("if (MUSE_MODULE_CLOUD)", network_auth)

        for rel in (
            "src/appshell/qml/MuseScore/AppShell/welcomedialogmodel.cpp",
            "src/project/internal/opensaveprojectscenario.cpp",
            "src/project/internal/projectconfiguration.cpp",
        ):
            text = read_repo_file(rel)
            self.assertIn("#if defined(MELO_SCORE_STORE_BUILD) || !defined(MUSE_MODULE_CLOUD)", text, rel)
            self.assertNotIn("#ifdef MELO_SCORE_STORE_BUILD", text, rel)

    def test_endpoint_check_wired_into_all_four_packages(self):
        macos_wf = read_repo_file(".github/workflows/score-macos-package-candidate.yml")
        self.assertIn("check-store-endpoints.py", macos_wf)

        flatpak_wf = read_repo_file(".github/workflows/score-flatpak-candidate.yml")
        self.assertIn("check-store-endpoints.py", flatpak_wf)
        self.assertIn("NetworkAuth", flatpak_wf)

        msix_script = read_repo_file("buildscripts/packaging/store/package-msix.ps1")
        self.assertIn("check-store-endpoints.py", msix_script)
        self.assertIn("NetworkAuth", msix_script)

        snap_script = read_repo_file("buildscripts/packaging/store/package-snap.sh")
        self.assertIn("check-store-endpoints.py", snap_script)
        self.assertIn("NetworkAuth", snap_script)

    def test_scores_page_model_missing_service_unit_test_registered(self):
        cmake = read_repo_file("src/project/qml/MuseScore/Project/tests/CMakeLists.txt")
        self.assertIn("scorespagemodel_tests.cpp", cmake)

        test_cpp = read_repo_file("src/project/qml/MuseScore/Project/tests/scorespagemodel_tests.cpp")
        self.assertIn("MissingCloudService_OpenScoreManagerDoesNotCrashOrOpenUrl", test_cpp)
        self.assertIn("m_model.openScoreManager()", test_cpp)
        self.assertIn("ASSERT_EQ(m_model.museScoreComService(), nullptr)", test_cpp)

    def test_score_version_consistency(self):
        version = read_repo_file("MELOPRESTO_VERSION").strip()
        self.assertRegex(version, r"^\d+\.\d+\.\d+$")
        app_cmake = read_repo_file("src/app/CMakeLists.txt")
        self.assertIn("set(MACOSX_BUNDLE_BUNDLE_VERSION ${MELO_SCORE_APP_VERSION})", app_cmake)
        template = read_repo_file("buildscripts/packaging/store/flatpak/com.melopresto.score.metainfo.xml.in")
        self.assertIn('version="@MELO_SCORE_APP_VERSION@" type="stable"', template)
        generated = subprocess.run(
            ["python3", str(ROOT / "buildscripts/packaging/store/flatpak/generate-metainfo.py")],
            text=True,
            capture_output=True,
        )
        self.assertEqual(generated.returncode, 0, generated.stdout + generated.stderr)
        metainfo = read_repo_file("buildscripts/packaging/store/flatpak/com.melopresto.score.metainfo.xml")
        self.assertIn(f'version="{version}" type="stable"', metainfo)

    def test_check_store_endpoints_rejects_cloud_urls_and_markers(self):
        checker = ROOT / "tools/lib/check-store-endpoints.py"
        with tempfile.TemporaryDirectory() as tmp:
            clean_dir = Path(tmp) / "clean_pkg"
            clean_dir.mkdir()
            (clean_dir / "empty.bin").write_bytes(b"")
            (clean_dir / "clean.bin").write_bytes(
                b"https://masteringmusescore.com/musescore4\x00https://musescore.org/\x00https://www.musehub.com/\x00"
            )
            res = subprocess.run(["python3", str(checker), str(clean_dir)], text=True, capture_output=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            for label, payload in (
                ("musescore-ascii", b"https://desktop.musescore.com/editor/v1"),
                ("audio-ascii", b"https://api.audio.com/auth/token"),
                ("musescore-utf16le", "https://musescore.com/my-scores".encode("utf-16le")),
                ("audio-utf16be", "https://audio.com/auth/sign-in".encode("utf-16be")),
                ("bare-api-musescore", b"desktop.musescore.com"),
                ("bare-api-audio", "api.audio.com".encode("utf-16le")),
                ("oauth-marker", b"OAuthHttpServerReplyHandler"),
                ("musehub-api", b"https://customers-api.musehub.com/graphql/v3"),
                ("musehub-api-dev", "https://customers-api-dev.musehub.com/graphql/v3".encode("utf-16le")),
            ):
                bad_dir = Path(tmp) / label
                bad_dir.mkdir()
                (bad_dir / "app.bin").write_bytes(b"x" + payload + b"\x00")
                res = subprocess.run(["python3", str(checker), str(bad_dir)], text=True, capture_output=True)
                self.assertEqual(res.returncode, 1, f"{label} should have failed: {res.stdout}")

    def test_qml_api_exposes_cloud_enabled_property(self):
        policy = read_repo_file("src/framework/global/productpolicy.h")
        self.assertRegex(policy, r"inline\s+constexpr\s+bool\s+cloudModuleEnabled\s*\(\)")
        self.assertIn("#ifdef MUSE_MODULE_CLOUD", policy)

        qmlapi_h = read_repo_file("src/framework/ui/view/qmlapi.h")
        self.assertIn("Q_PROPERTY(bool cloudEnabled READ cloudEnabled CONSTANT)", qmlapi_h)

        qmlapi_cpp = read_repo_file("src/framework/ui/view/qmlapi.cpp")
        self.assertIn("return muse::cloudModuleEnabled();", qmlapi_cpp)


class ProductNameAndVersionTests(unittest.TestCase):
    def test_interface_text_shows_the_applications_own_name(self):
        languages = read_repo_file("src/framework/languages/internal/languagesservice.cpp")
        self.assertIn("new AppNameTranslator(AppNameTranslator::Mode::Fallback, qApp)", languages)
        self.assertIn("QTranslator* translator = new AppNameTranslator();", languages)
        self.assertNotIn("new QTranslator", languages)

        translator = read_repo_file("src/framework/languages/internal/appnametranslator.h")
        block = translator[translator.index("UPSTREAM_REFERENCES[] = {"):].split("};", 1)[0]
        references = re.findall(r'"([^"]*)"', block)
        # Only attribution and the version of MuseScore Studio that wrote a file keep the upstream name.
        self.assertEqual(references, [
            "Based on ", "newer version of MuseScore Studio", "different version of MuseScore Studio",
            "MuseScore Studio version", "MuseScore Studio revision"])

        # The General page, Shortcuts list and About menu item go through the translator.
        for relative, source in (
            ("src/preferences/qml/MuseScore/Preferences/internal/WelcomeDialogSection.qml",
             'qsTrc("preferences", "Show welcome screen when MuseScore Studio launches")'),
            ("src/appshell/internal/applicationuiactions.cpp",
             'TranslatableString("action", "&About MuseScore Studio…")'),
        ):
            self.assertIn(source, read_repo_file(relative))

    def test_no_untranslatable_literal_names_the_application_musescore_studio(self):
        for relative in (
            "src/braille/internal/notationbraille.cpp",
            "src/importexport/imagesexport/internal/pdfwriter.cpp",
            "src/importexport/imagesexport/internal/svggenerator.cpp",
        ):
            code = [line for line in read_repo_file(relative).splitlines()
                    if not line.lstrip().startswith(("*", "//", "/*"))]
            self.assertEqual([line for line in code if re.search(r'"[^"]*MuseScore Studio', line)], [], relative)

    def test_long_version_reports_the_product_version(self):
        source = read_repo_file("src/app/internal/commandlineparser.cpp")
        body = source[source.index("void CommandLineParser::printLongVersion() const"):].split("\n}\n", 1)[0]
        self.assertEqual(body.count("melo::appVersion()"), 2)
        # Neither the upstream base name nor its version appears in the output.
        self.assertNotIn("BaseApplication::appVersion()", body)
        self.assertNotIn("MuseScore", body)
        self.assertIn("Music Score Editor; Version %s", body)

    def test_release_builds_report_their_source_revision(self):
        source = read_repo_file("src/app/internal/commandlineparser.cpp")
        body = source[source.index("void CommandLineParser::printLongVersion() const"):].split("\n}\n", 1)[0]
        self.assertEqual(body.count("melo::appRevision()"), 2)

        with tempfile.TemporaryDirectory() as tmp:
            # Run the configuration fragment on its own against a small repository.
            repo = Path(tmp) / "repo"
            repo.mkdir()
            git = ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@example.com",
                   "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null"]
            for args in (["init", "-q"], ["commit", "-q", "--allow-empty", "--no-verify", "-m", "t"]):
                subprocess.run(git + args, check=True, capture_output=True)
            head = subprocess.run(git + ["rev-parse", "--short=10", "HEAD"], check=True,
                                  capture_output=True, text=True).stdout.strip()
            script = Path(tmp) / "revision.cmake"
            script.write_text(
                f'set(PROJECT_SOURCE_DIR "{repo.as_posix()}")\n'
                f'include("{(ROOT / "buildscripts/cmake/TryUseLocalRevision.cmake").as_posix()}")\n'
                'message("revision=[${MUSESCORE_REVISION}]")\n', encoding="utf-8")

            def revision(mode, passed=""):
                run = subprocess.run(
                    ["cmake", f"-DMUSE_APP_BUILD_MODE={mode}", f"-DMUSESCORE_REVISION={passed}", "-P", str(script)],
                    check=True, capture_output=True, text=True)
                return run.stderr.strip()

            self.assertEqual(revision("release"), f"revision=[{head}]")
            self.assertEqual(revision("release", "abc1234"), "revision=[abc1234]")
            self.assertEqual(revision("dev"), "revision=[]")

        flatpak = read_repo_file(".github/workflows/score-flatpak-candidate.yml")
        self.assertIn("> local_build_revision.env", flatpak)

    def test_copied_revision_says_development_only_in_development_builds(self):
        model = read_repo_file("src/appshell/qml/MuseScore/AppShell/aboutmodel.cpp")
        body = model[model.index("void AboutModel::copyRevisionToClipboard() const"):].split("\n}\n", 1)[0]
        self.assertNotIn("%7 development", body)
        self.assertIn('(isStableRelease() ? QString() : QStringLiteral(" development"))', body)

    def test_about_dialog_is_sized_to_its_content(self):
        dialog = read_repo_file("src/appshell/qml/MuseScore/AppShell/AboutDialog.qml")
        self.assertRegex(dialog, r"contentHeight: content\.y \+ content\.implicitHeight")
        self.assertIn("StyledFlickable {", dialog)
        # The licence notice is never truncated, and the button is outside the scrolled text.
        self.assertNotIn("maximumLineCount", dialog)
        self.assertLess(dialog.index("GNU General Public License version 3</a>"), dialog.index("id: buttons"))

    def test_update_check_section_is_hidden_without_the_update_module(self):
        page = read_repo_file("src/preferences/qml/MuseScore/Preferences/GeneralPreferencesPage.qml")
        section = page[page.index("AutomaticUpdateSection {"):].split("\n\n", 1)[0]
        self.assertIn("visible: preferencesModel.isUpdateModuleEnabled()", section)
        model = read_repo_file("src/preferences/qml/MuseScore/Preferences/generalpreferencesmodel.cpp")
        body = model[model.index("GeneralPreferencesModel::isUpdateModuleEnabled() const"):].split("\n}\n", 1)[0]
        self.assertIn("#ifdef MUSE_MODULE_UPDATE\n    return true;\n#else\n    return false;", body)

    def test_save_preferences_page_has_no_cloud_title_or_icon_without_the_cloud_module(self):
        source = read_repo_file("src/preferences/qml/MuseScore/Preferences/preferencesmodel.cpp")
        cloud_off = source[source.index('"Save & publish"'):].split("#else\n", 1)[1].split("#endif", 1)[0]
        self.assertIn('QT_TRANSLATE_NOOP("preferences", "Save"), IconCode::Code::SAVE', cloud_off)
        self.assertNotIn("CLOUD", cloud_off)


if __name__ == "__main__":
    unittest.main()
