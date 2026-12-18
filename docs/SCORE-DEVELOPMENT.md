# Build and test MeloPresto Score

Score uses the public [MeloPresto Kernel](https://github.com/MeloPresto-LLC/melopresto).
The [Kernel pin](../kernel-pin.json) records the repository, source branch and full commit
for this Score revision. CI, local Release builds and macOS packaging use that commit.

## Get the Kernel

From the Score repository root, run these commands with Git and Python 3 installed.

```sh
export MELO_ROOT="$PWD/melo-kernel"
python3 tools/kernel/sync-kernel.py sync
```

The [helper](../tools/kernel/sync-kernel.py) fetches the exact commit, checks it out
with a detached HEAD and verifies it. No GitHub account is needed. The default
directory is `melo-kernel` under Score. To keep the checkout elsewhere, set
`MELO_ROOT` to an absolute path before running the helper. Use a dedicated directory.
Run `sync` again when the pin changes.

To check an existing checkout offline without switching revisions, run
`python3 tools/kernel/sync-kernel.py verify`. A different HEAD or changes to
tracked Kernel files stop a Release build. Save any local work before syncing.
Use a Debug build to develop against local Kernel edits.

## Build on macOS

Install Xcode command-line tools, CMake, Ninja, stable Rust with Cargo, and Qt
**6.10.2** desktop with Qt 5 Compatibility, Network Authorization, Shader Tools,
and WebSockets. In the same shell, run the following commands.

```sh
cmake -S . -B build-alpha -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(qtpaths --query QT_INSTALL_PREFIX)" \
  -DCMAKE_INSTALL_PREFIX="$PWD/install-alpha" -DMELO_PUBLIC_ALPHA=ON \
  -DMUSE_MODULE_VST=ON -DMELO_ROOT="$MELO_ROOT"
cmake --build build-alpha --target MuseScoreStudio translations --parallel 3
cmake --install build-alpha
```

This mode omits two upstream font families. MP4 export requires a compatible local
FFmpeg installation. Test the installed build by importing a score and exporting PDF.
For signed packages, follow the [macOS release guide](release/macos-notarization.md).

## Earlier macOS checks

The [Intel Mac Narrow Clef job](https://github.com/MeloPresto-LLC/melopresto-score/actions/runs/48289351301/job/148252412075)
built and installed an earlier Score revision, exported MusicXML to PDF, imported
Melo-MEI and MIDI, and passed both Narrow Clef checks before the runner disconnected
during cleanup. The [merged Score source](https://github.com/MeloPresto-LLC/melopresto-score/tree/9797977da2053ee499459fe2ea78ba0d99e2e0ea)
and job log provide historical context. The [earlier Apple silicon build](https://github.com/MeloPresto-LLC/melopresto-score/actions/runs/48225264999)
predates the Narrow Clef checks.

## Keep test outputs out of source

Run native test executables through [tools/run-tests.sh](../tools/run-tests.sh). That wrapper gives them a scratch working directory beneath the build folder, so generated screenshots and score comparisons do not appear at the repository root. Test inputs live alongside the responsible test suites. The archival [generated output directory](../test/generated-outputs/) is not an input collection.
