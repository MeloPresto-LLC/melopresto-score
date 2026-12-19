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
