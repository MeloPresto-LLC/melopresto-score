# Build MeloPresto Score on macOS

MeloPresto Score is the MeloPresto notation fork of MuseScore Studio. Building
the Alpha needs two matching source revisions: **Score** and **MeloPresto
Core**. Get both exact commit IDs from the Alpha release notes or the build
receipt for the download you are reproducing. A branch name such as
`melo/main` is not a release pin.

## What you need

- An Apple-silicon Mac for the Alpha build described here.
- Xcode command-line tools, Git, CMake, Ninja, a stable Rust toolchain with
  Cargo, and Qt **6.10.2** for macOS. Install the Qt desktop development
  kit, including 5 Compatibility, Network Authorization, Shader Tools and
  WebSockets. The
  [MuseScore developer setup](https://github.com/musescore/MuseScore/wiki/Set-up-developer-environment)
  covers upstream dependencies.
- Internet access on the first build for public dependencies and the
  soundfont. You don't need a GitHub account, a private Core token, or
  a developer-specific directory layout when both sources are public.

## Build and run

Clone Score and the public Core repository using the URLs listed in the
Alpha release notes. Check out the two pinned commits from those notes.
Point CMake at the root of the matching Core checkout (the directory
containing `Libraries/melo`), not the GitHub URL or the Rust crate itself.

```sh
# Run from the Score checkout. Replace these two paths with yours.
CORE_DIR="/absolute/path/to/melopresto-alpha"
QT_DIR="/absolute/path/to/Qt/6.10.2/macos"

cmake -S . -B build-alpha-mac -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$QT_DIR" \
  -DMELO_PUBLIC_ALPHA=ON \
  -DMUSE_MODULE_VST=ON \
  -DCMAKE_INSTALL_PREFIX="$PWD/install-alpha-mac" \
  -DMELO_ROOT="$CORE_DIR"
cmake --build build-alpha-mac --target mscore translations --parallel 6
cmake --install build-alpha-mac

# Confirm the built executable starts.
./install-alpha-mac/mscore.app/Contents/MacOS/mscore --long-version
```

**Keep `MUSE_MODULE_VST=ON`** to build actual VST3 hosting; the upstream
default can compile a stub. CMake fetches the upstream VST3 SDK by default.
When reproducing the build with an already verified copy of that same SDK,
pass `-DMUSE_MODULE_VST_VST3_SDK_PATH=/absolute/path/to/vst3sdk`.

Use a fresh build and install directory for a public Alpha.
`MELO_PUBLIC_ALPHA=ON` excludes the unverified Finale font resources and
the FDK-AAC encoder and its AAC export option. It also disables video export,
which normally needs AAC for its soundtrack. WAV, MP3, OGG and FLAC exports,
live playback, and the score/PDF/MusicXML/MEI paths remain enabled.

CMake builds and links Core's Rust bridge, then installs the receiver
profiles that Score uses when it opens compatible synth plug-ins. If you
switch to another Core checkout, explicitly pass its new `-DMELO_ROOT`
or use a fresh build directory; changing only an environment variable
will not change a configured build's cached selection.

For a smoke test, launch the app, open a score, and export it to PDF,
MusicXML, and MEI. Compare only outputs from the same Score and Core
revisions. This procedure builds a **local development app**, not a
signed, notarized, self-contained download for other Macs. The Alpha
download should have its own package checksum and links to the exact
matching Score and Core source revisions.

## Alpha verification on GitHub

The **Check: MeloPresto Score Alpha (macOS)** workflow runs only when
manually dispatched. Give it the exact reviewed public Core commit ID, not
a branch or a tag. The workflow checks out that public commit without a
private-Core credential, builds and installs into the runner only, and checks
a PDF export and a MeloPresto MEI import. It does not publish, sign, or
notarize an app, create a release or tag, or merge changes.

Once an Alpha Core revision is approved for release, the Score release
revision should include a one-line `.github/alpha-core.sha` with the full
public Core commit ID. Both manual check workflows reject a different SHA
when that file exists. Until then, no fixed release pin is claimed.
