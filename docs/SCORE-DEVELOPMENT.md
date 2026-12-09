# Build and test MeloPresto Score

Score uses two checkouts: this repository and the shared Core code in [MeloPresto Alpha](https://github.com/MeloPresto-LLC/melopresto-alpha). Clone both from their public GitHub URLs; no private credential is needed for the verified builds. Point CMake’s `MELO_ROOT` at the Alpha checkout (the directory containing `Libraries/melo`), not at a Rust crate or a URL.

## Reproduce the hosted Apple-silicon macOS check

| Input | Verified revision |
| --- | --- |
| Score candidate | [`64f25618dc0261408ee869fb89fff3ccadc79047`](https://github.com/MeloPresto-LLC/melopresto-score/tree/64f25618dc0261408ee869fb89fff3ccadc79047) |
| Public Core | [`4eb5099961da3f247ce1277272fbcfca41fba444`](https://github.com/MeloPresto-LLC/melopresto-alpha/tree/4eb5099961da3f247ce1277272fbcfca41fba444) |
| Build and smoke checks | [GitHub Actions run 48225264999](https://github.com/MeloPresto-LLC/melopresto-score/actions/runs/48225264999) |

Use Xcode command-line tools, Git, CMake, Ninja, stable Rust with Cargo, and Qt **6.10.2** desktop with Qt 5 Compatibility, Network Authorization, Shader Tools, and WebSockets. Use [the pinned candidate’s macOS guide](https://github.com/MeloPresto-LLC/melopresto-score/blob/64f25618dc0261408ee869fb89fff3ccadc79047/MACOS-BUILD.md) for configure, build and install commands after checking out the two commits above. Its public Alpha option belongs to that candidate; do not assume a branch checkout has it. Open a score and export PDF, or reproduce the run’s MusicXML-to-PDF, MEI-to-native and synthetic MIDI checks. The hosted result applies to this pair of commits; it is not a signed distribution package, a verification of the latest default branch on macOS, or proof that the Narrow Crescent Clef shipped.

## Build the source candidate

For a Score revision that contains `MELO_PUBLIC_ALPHA`, check out the full Core SHA in [the Alpha pin](../.github/alpha-core.sha). Use the macOS prerequisites above, set `MELO_ROOT` to the absolute path of that public checkout, and build in a new directory:

```sh
cmake -S . -B build-alpha -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(qtpaths --query QT_INSTALL_PREFIX)" \
  -DCMAKE_INSTALL_PREFIX="$PWD/install-alpha" -DMELO_PUBLIC_ALPHA=ON \
  -DMUSE_MODULE_VST=ON -DMELO_ROOT="$MELO_ROOT"
cmake --build build-alpha --target mscore translations --parallel 3
cmake --install build-alpha
```

This mode leaves out the bundled AAC encoder, video export that depends on it, and two upstream music/text font families. It does not install or sign a downloadable release. Test the actual installed build against the notation smoke checks above.

## Keep test outputs out of source

Run native test executables through [tools/run-tests.sh](../tools/run-tests.sh). That wrapper gives them a scratch working directory beneath the build folder, so generated screenshots and score comparisons do not appear at the repository root. Test inputs live alongside the responsible test suites. The archival [generated output directory](../test/generated-outputs/) is not an input collection.
