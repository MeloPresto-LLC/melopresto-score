# Score store package candidates

The **Score store package candidates** workflow runs on public hosted Windows
and Linux runners. It reads the same checked-in public Kernel commit as Score
CI, checks out that exact full tree, and records both source revisions with
the checksums. Run it manually after source-only changes; package-related PR
paths run it automatically. This workflow has no store credentials, signing,
promotion, or publishing.

* **Windows:** unsigned x64 MSIX, using the Windows SDK. Hosted CI builds
  default to the CI test identity (`MeloPresto.Score.Candidate` /
  `CN=MeloPresto CI Candidate`); Store submission builds use `-StoreRelease`,
  which defaults to the reserved Partner Center identity (see
  `docs/release/microsoft-store-submission.md`). The job verifies the unpacked
  manifest, display names, version format, executable, clean startup without
  Apple Devices, and WACK when available. No MSI/EXE fallback.
* **Linux:** amd64 core22 Snap, `strict` confinement and `stable` grade, with
  `libasound.so.2` and `/usr/share/alsa` staged so ALSA MIDI works inside the
  confined snap. The AppDir supplies Qt. The `gnome-42-2204` content plug
  supplies the graphics and desktop libraries that linuxdeploy expects on a
  desktop system. On systems without a GPU device, Score defaults to Qt Quick
  software rendering unless the user selected a backend.
  The workflow checks the staged app, inspects the packed metadata and ALSA
  library, then installs the local Snap and runs `--long-version` under snapd
  confinement. A desktop smoke test and hardware checks are still needed.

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

At every rebuild, upload and submission milestone, update the public issue
that owns the release (for example
[#142](https://github.com/MeloPresto-LLC/melopresto-score/issues/142)) with
public information only: no credentials, private paths or private records.

## Flatpak build (Flathub)

The **Score Flatpak build** workflow (`.github/workflows/score-flatpak-candidate.yml`) builds unsigned x86_64 and aarch64 Flatpaks of Score on public `ubuntu-24.04` and `ubuntu-24.04-arm` runners, from the manifest and metadata under `buildscripts/packaging/store/flatpak/`. It runs on `workflow_dispatch` and on pull requests that touch that directory, the workflow file, `kernel-pin.json`, or the Score Rust `Cargo.lock` files. Like the Snap and MSIX jobs above, this workflow carries no store credentials, signing keys, or publishing step, and nothing here is submitted to or published on Flathub.

The manifest (`com.melopresto.score.yml`) builds Score offline with `-DMELO_SCORE_STORE_BUILD=ON` and `-DMUSE_MODULE_AUDIO_EXPORT=OFF`, the same store profile the Snap build uses, and runs the same `tools/check-store-profile.sh`, `check-store-linkage.sh` and `check-staged-package.sh` checks. It also passes `-DMUSE_ENABLE_UNIT_TESTS=OFF`, appends `-g0` to the Release C/C++ flags to suppress the SDK's default `-g` debug info during compilation, and caps build parallelism at 2 jobs (`CMAKE_BUILD_PARALLEL_LEVEL=2`, `CARGO_BUILD_JOBS=2`, and `cmake --build build --parallel 2`) so the hosted runner does not exhaust memory or disk building unit test targets or running unbounded parallel unity compilations. It targets the `org.kde.Platform`/`org.kde.Sdk` runtime at version `6.10` — matching Score's Qt 6.10.2 floor-to-ceiling range and CI's own Qt version; confirm `6.10` is still a supported Flathub runtime at submission time.

Offline Cargo vendoring: before `flatpak-builder` runs, the workflow fetches the pinned MeloPresto Kernel with `tools/kernel/sync-kernel.py sync` and runs `buildscripts/packaging/store/flatpak/generate-cargo-sources.py` against `melo-kernel/Libraries/melo/Cargo.lock`, `src/engraving/melo/score-link/Cargo.lock`, and `src/engraving/melo/score-usb/Cargo.lock` to generate `cargo-sources.json`. `flatpak-builder` fetches those checksum-verified crates into `cargo/vendor` during its download phase, then runs `build-commands` without build-time `--share=network`, with `CARGO_NET_OFFLINE=true` and `CARGO_HOME/config.toml` replacing `crates-io` with `cargo/vendor` so all `--locked` Cargo builds run completely offline.

Runtime `finish-args`:
- `--device=dri` grants GPU rendering access (narrowed from `--device=all`). Score's `src/engraving/melo/score-usb/src/usbmidi.rs` handles only ScoreWire SysEx framing/reassembly; Linux MIDI I/O opens ALSA sequencer through `libasound` (`snd_seq_open` in `src/framework/midi/internal/platform/lin/alsamidiinport.cpp` and `alsamidioutport.cpp`, accessing `/dev/snd/seq`). Flatpak documentation notes that `--socket=pulseaudio` includes access to MIDI and ALSA sound devices in `/dev/snd` where supported by the host runtime; confirm Android USB-MIDI on an installed Flatpak on Linux.
- `--filesystem=/var/run/usbmuxd:ro` bind-mounts the host `usbmuxd` Unix domain socket so Score's `usbmuxd` client (`src/engraving/melo/score-usb/src/usbmux.rs`) can open an iPhone USB tunnel without granting write access to `/var/run`; when absent or blocked, Score shows its named Linux `usbmuxd` diagnostic.
- `--share=network` is requested at runtime for local MeloPresto Jammer pairing over the local network, matching the Snap `network`/`network-bind` plugs; Flatpak has no LAN-only permission primitive, and `tools/check-store-profile.sh` verifies the built binary contains no `musescore.com` or `audio.com` endpoint.
- No broad `--filesystem` permission is granted; Score's Qt file dialogs use the KDE runtime's `xdg-desktop-portal` integration.

`buildscripts/packaging/store/flatpak/validate-flatpak-metadata.sh` verifies manifest YAML, app-ID consistency, `GPL-3.0-only` licensing, absence of preview/candidate wording, `1.0.0` `type="stable"` release metadata, absence of build-time `--share=network` and runtime `--device=all`, licence installation to `/app/share/licenses/com.melopresto.score/`, and runs `desktop-file-validate`, `appstreamcli validate`, and `flatpak-builder-lint` (`manifest` and `appstream`) when installed. The workflow enforces `flatpak-builder-lint` as a fatal step, builds the bundle offline, installs it, runs an offscreen `--long-version` smoke test, and uploads the unsigned bundle with `SHA256SUMS` and `SOURCES.txt`. Flathub submission, Linux screenshot capture, and installed-package testing on Linux hardware remain separate steps.

## macOS direct-download package candidate

The **Score macOS package candidate** workflow (`.github/workflows/score-macos-package-candidate.yml`) runs `tools/release/macos-release.sh --unsigned` on a public Apple Silicon runner (`macos-26`). It triggers on pull requests that touch macOS packaging scripts, QML shell files, or the Kernel pin, on pushes to `melo/main`, and on `workflow_dispatch`. It syncs the same pinned public Kernel commit (`tools/kernel/sync-kernel.py sync`), installs Rust and Qt 6.10.2, and runs with no Apple Developer ID identity, no notarization credentials, and no Sparkle EdDSA private key.

After packaging, the workflow verifies the staged `MeloPresto Score.app` bundle directly and inside the read-only mounted DMG: `Contents/Resources/qml_mu/QtQuick/Controls/qmldir` and `libqtquickcontrols2plugin.dylib` exist and are non-empty, core Qt Quick frameworks (`QtQuick`, `QtQml`, `QtQuickControls2`, `QtQuickTemplates2`) are bundled under `Contents/Frameworks`, `Contents/Resources/qt.conf` points QML imports at `Resources/qml_mu`, strict deep `codesign --verify` passes, and `tools/release/check-macos-pairing.sh` confirms the app starts under a network-denied sandbox and loads the bundled Qt Quick Controls plugin. It then uploads the unsigned DMG, zipped app bundle, logs, `SOURCES.txt`, and `SHA256SUMS` as artifact `score-macos-package-candidate`.

This is an unsigned CI candidate, not notarized and not publishable (`app-signing=ADHOC-UNSIGNED`, `publishable=no`). It proves the Release arm64 build, Qt Quick Controls QML deployment, ad-hoc bundle signing, startup plugin loading, and DMG assembly; Developer ID signing, Apple notarization and stapling, Gatekeeper (`spctl`) assessment, and signed Sparkle appcast generation remain separate release steps.
