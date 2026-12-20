# Score store package candidates

The **Score store package candidates** workflow runs on public hosted Windows
and Linux runners. It reads the same checked-in public Kernel commit as Score
CI, checks out that exact full tree, and records both source revisions with
the checksums. Run it manually after source-only changes; package-related PR
paths run it automatically. This workflow has no store credentials, signing,
promotion, or publishing.

* **Windows:** unsigned x64 MSIX, using the Windows SDK. The manifest uses an
  explicit CI test identity, not a reserved Partner Center identity. The job
  verifies the unpacked manifest and executable. No MSI/EXE fallback.
* **Linux:** amd64 core22 Snap, `strict` confinement and `devel` grade.
  The workflow reuses the existing bundled AppDir layout without creating an
  AppImage or including its direct updater. It runs the staged app and checks
  the metadata from the actual Snap. This does **not** prove snapd interface or
  confinement behavior; that requires an installed-package test.

Download the package and its `SHA256SUMS` and `SOURCES.txt` from the Actions run.
The build graph, staging checks and linked application gate reject upstream
endpoints/modules, FDK AAC and direct updaters. The candidate build disables
the shared AAC-containing audio-export module; the Windows and Linux install
review must record exactly which export choices are available. This does not
change the direct-download macOS configuration or Score's notation/MIDI export
scope. A future split of audio export codecs should re-enable non-AAC formats
only against a passing store build gate.

Before handing a release candidate to any store, verify the Partner Center
identity and approved packaging details, exact corresponding source and
third-party notices, and actual clean installation, upgrade/uninstall, Score
editing/save/reopen/export, and local Jammer pairing on the respective OS.
Run the Windows App Certification Kit on its **installed** approved-identity
candidate; run the Linux test inside snapd strict confinement. CI never
installs a production key or uploads a store release.

## Flatpak candidate (Flathub)

The **Score Flatpak candidate** workflow (`.github/workflows/score-flatpak-candidate.yml`) builds a Flatpak of Score on a public `ubuntu-24.04` runner, from the manifest and metadata under `buildscripts/packaging/store/flatpak/`. It runs on `workflow_dispatch` and on pull requests that touch that directory or the workflow file. Like the Snap and MSIX candidates above, this workflow carries no store credentials, signing keys, or publishing step, and nothing here is submitted to or published on Flathub.

The manifest (`com.melopresto.score.yml`) builds Score with `-DMELO_SCORE_STORE_BUILD=ON` and `-DMUSE_MODULE_AUDIO_EXPORT=OFF`, the same store profile the Snap candidate uses, and runs the same `tools/check-store-profile.sh`, `check-store-linkage.sh` and `check-staged-package.sh` checks. It also passes `-DMUSE_ENABLE_UNIT_TESTS=OFF`, appends `-g0` to the Release C/C++ flags to suppress the SDK's default `-g` debug info during compilation, and caps build parallelism at 2 jobs (`CMAKE_BUILD_PARALLEL_LEVEL=2`, `CARGO_BUILD_JOBS=2`, and `cmake --build build --parallel 2`) so the hosted runner does not exhaust memory or disk building unit test targets or running unbounded parallel unity compilations. It targets the `org.kde.Platform`/`org.kde.Sdk` runtime at version `6.10` — the newest Flathub KDE runtime, matching Score's Qt 6.10.2 floor-to-ceiling range and CI's own Qt version. An earlier draft pinned `6.8`; Flathub flags that branch end-of-life, and CI found its Qt6 package does not ship the `Qt6GuiPrivate` CMake config that `src/framework/dockwindow/thirdparty/KDDockWidgets` needs with `KDDockWidgets_QTQUICK=ON` (forced on by `src/framework/dockwindow/CMakeLists.txt`), so the build failed at configure time; `6.10` was the next thing to try. The pinned MeloPresto Kernel is fetched with the same `tools/kernel/sync-kernel.py` tool and pin file CI already uses, and supplied to the sandboxed build as a local directory source, so the Kernel checkout itself needs no network access inside the build sandbox.

Two known gaps separate this candidate from a Flathub-ready submission:

- The Rust bridge crates (`melo-musescore-bridge`, `melo-score-link`) still run `cargo build --locked` against crates.io at CMake configure time. This candidate allows network access for that one module's build (`--share=network` in the manifest's `build-options`); an actual submission must vendor those dependencies with `flatpak-cargo-generator` and build fully offline.
- `finish-args` carry no broad filesystem permission. Score's file open/save dialogs are expected to go through the KDE runtime's `xdg-desktop-portal` integration; installed-package testing should confirm this before relying on it, and should prefer `--filesystem=xdg-documents:rw` / `--filesystem=xdg-download:rw` over `--filesystem=home` if a gap turns up.

`--share=network` is also requested at runtime, matching the Snap candidate's `network`/`network-bind` plugs, for local MeloPresto Jammer device pairing over the LAN; Flatpak has no LAN-only permission primitive, and the store-profile checks above already verify the built binary contains no `musescore.com` or `audio.com` endpoint regardless of this grant.

`buildscripts/packaging/store/flatpak/validate-flatpak-metadata.sh` checks that the manifest parses and that the app ID is consistent across the manifest, the MetaInfo file, and the desktop file; it runs `desktop-file-validate` and `appstreamcli validate` when those tools are installed and skips them with a clear message otherwise. The workflow runs this check, builds and bundles the Flatpak, lints it with `flatpak-builder-lint` (non-fatal for this candidate), installs the bundle and runs an offscreen `--long-version` smoke test, then uploads the bundle with `SHA256SUMS` and `SOURCES.txt` recording the Score and Kernel revisions. None of this proves the app works once actually installed from Flathub, nor exercises the Flathub review process itself; Flathub submission and installed-package testing remain separate, later steps.

## macOS direct-download package candidate

The **Score macOS package candidate** workflow (`.github/workflows/score-macos-package-candidate.yml`) runs `tools/release/macos-release.sh --unsigned` on a public Apple Silicon runner (`macos-15`). It triggers on pull requests that touch macOS packaging scripts, QML shell files, or the Kernel pin, on pushes to `melo/main`, and on `workflow_dispatch`. It syncs the same pinned public Kernel commit (`tools/kernel/sync-kernel.py sync`), installs Rust and Qt 6.10.2, and runs with no Apple Developer ID identity, no notarization credentials, and no Sparkle EdDSA private key.

After packaging, the workflow verifies the staged `MeloPresto Score.app` bundle directly and inside the read-only mounted DMG: `Contents/Resources/qml_mu/QtQuick/Controls/qmldir` and `libqtquickcontrols2plugin.dylib` exist and are non-empty, core Qt Quick frameworks (`QtQuick`, `QtQml`, `QtQuickControls2`, `QtQuickTemplates2`) are bundled under `Contents/Frameworks`, `Contents/Resources/qt.conf` points QML imports at `Resources/qml_mu`, strict deep `codesign --verify` passes, and `tools/release/check-macos-pairing.sh` confirms the app starts under a network-denied sandbox and loads the bundled Qt Quick Controls plugin. It then uploads the unsigned DMG, zipped app bundle, logs, `SOURCES.txt`, and `SHA256SUMS` as artifact `score-macos-package-candidate`.

This is an unsigned CI candidate, not notarized and not publishable (`app-signing=ADHOC-UNSIGNED`, `publishable=no`). It proves the Release arm64 build, Qt Quick Controls QML deployment, ad-hoc bundle signing, startup plugin loading, and DMG assembly; Developer ID signing, Apple notarization and stapling, Gatekeeper (`spctl`) assessment, and signed Sparkle appcast generation remain separate release steps.
