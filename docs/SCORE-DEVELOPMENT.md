# Build and test MeloPresto Score

Score uses two checkouts: this repository and the shared Core code in [MeloPresto Alpha](https://github.com/MeloPresto-LLC/melopresto-alpha). Clone both from their public GitHub URLs; no private credential is needed for the verified builds. Point CMake’s `MELO_ROOT` at the Alpha checkout (the directory containing `Libraries/melo`), not at a Rust crate or a URL.

## Reproduce the hosted Intel Mac Narrow Clef check

| Input | Revision |
| --- | --- |
| Score, public merged revision | [`9797977da2053ee499459fe2ea78ba0d99e2e0ea`](https://github.com/MeloPresto-LLC/melopresto-score/tree/9797977da2053ee499459fe2ea78ba0d99e2e0ea) |
| Public Alpha Core | [`cdd1611c05fa2feffbf45584bdad97c6ae7397ca`](https://github.com/MeloPresto-LLC/melopresto-alpha/tree/cdd1611c05fa2feffbf45584bdad97c6ae7397ca) |
| Build and smoke checks | [GitHub Actions job 148252412075](https://github.com/MeloPresto-LLC/melopresto-score/actions/runs/48289351301/job/148252412075) |

Check out those two revisions and follow the build steps below. The job built and installed Score, exported a MusicXML score to PDF, imported Melo-MEI and a four-note MIDI example, and passed both Narrow Clef checks, including partial staff closures. GitHub marked the job failed after the runner disconnected during cleanup; the build and all listed checks had already passed. The tested commit was [`d931702`](https://github.com/MeloPresto-LLC/melopresto-score/commit/d931702c41cb155bcc095b6bddc9be4539a78ed2); the merged revision above has the identical Git tree.

Use Xcode command-line tools, Git, CMake, Ninja, stable Rust with Cargo, and Qt **6.10.2** desktop with Qt 5 Compatibility, Network Authorization, Shader Tools, and WebSockets. The earlier [Apple silicon build](https://github.com/MeloPresto-LLC/melopresto-score/actions/runs/48225264999) used an older Score revision and does not verify the Narrow Clef. These checks do not produce a signed installer.

## Build from source

For a Score revision that contains `MELO_PUBLIC_ALPHA`, check out the full Core SHA in [the Alpha pin](../.github/alpha-core.sha). Use the macOS prerequisites above, set `MELO_ROOT` to the absolute path of that public checkout, and build in a new directory:

```sh
cmake -S . -B build-alpha -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(qtpaths --query QT_INSTALL_PREFIX)" \
  -DCMAKE_INSTALL_PREFIX="$PWD/install-alpha" -DMELO_PUBLIC_ALPHA=ON \
  -DMUSE_MODULE_VST=ON -DMELO_ROOT="$MELO_ROOT"
cmake --build build-alpha --target mscore translations --parallel 3
cmake --install build-alpha
```

This mode leaves out two upstream music/text font families. AAC audio and MP4 video export are available; MP4 uses a compatible local FFmpeg installation, which Score does not bundle. A manual installation is not a signed downloadable release. Test the installed build by importing a score and exporting PDF. If you use the current branch rather than the pinned pair above, record the Score and Core revisions you built.

## Keep test outputs out of source

Run native test executables through [tools/run-tests.sh](../tools/run-tests.sh). That wrapper gives them a scratch working directory beneath the build folder, so generated screenshots and score comparisons do not appear at the repository root. Test inputs live alongside the responsible test suites. The archival [generated output directory](../test/generated-outputs/) is not an input collection.

