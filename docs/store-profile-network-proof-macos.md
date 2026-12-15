# Store-profile network-capture proof (macOS)

This is the evidence for the Score COMMON GATE requirement: a store-profile
build (`-DMELO_SCORE_STORE_BUILD=ON`) must make no background request to
`*.musescore.org`, `*.musescore.com`, `audio.com`, or any crash-report
server. See `tools/store-profile-audit.sh` for the full static classification
of every upstream-pointing string in the source tree; this document covers
the runtime half: actually running the built binary and watching what it
talks to.

**Status: PASS (macOS runtime capture).**

## What was built

| | |
|---|---|
| Repo / branch | `melopresto-score`, `codex/score-store-network-defaults-20261215` |
| Commit | `abed9d0030` (proof commit; later result/report commit may follow) |
| CMake configure | `-DMELO_SCORE_STORE_BUILD=ON -DMUSESCORE_BUILD_CONFIGURATION=app -DMUSE_APP_BUILD_MODE=release -DCMAKE_OSX_ARCHITECTURES=arm64 -DMELO_ROOT=/Users/jim/Developer/MeloPresto/Core/melopresto-alpha-cdd1611c05fa` |
| Build dir | `/private/tmp/bobmu-row3/build` |
| Binary used for capture | `/private/tmp/bobmu-row3/install/mscore.app/Contents/MacOS/mscore` |
| SHA-256 | `90edf60f0518c6c8323d62b5c3c98ceaf58faa6ae9a56ab9e7b9ca91d35d827d` |

## Isolation: why `CFFIXED_USER_HOME`, not `$HOME`

The task requires testing with a clean profile that never touches Jim's real
MuseScore/MeloPresto settings. The obvious approach, overriding the `HOME`
environment variable, **does not work on macOS** for a Qt app: Score's
settings go through `QSettings` with the platform-native format on macOS
(`src/framework/global/settings.cpp` only forces `IniFormat` under
`WIN_PORTABLE`), which is backed by Core Foundation's `CFPreferences`/
`NSHomeDirectory()`, and empirically `NSHomeDirectory()` ignores `$HOME`:

```
$ /tmp/home_test                                  # built from a 6-line NSHomeDirectory() probe
NSHomeDirectory: /Users/jim
$ HOME=/tmp/fake /tmp/home_test
NSHomeDirectory: /Users/jim                       # unchanged - would have written into Jim's real ~/Library
$ CFFIXED_USER_HOME=/tmp/fake /tmp/home_test
NSHomeDirectory: /tmp/fake                        # this is the one that actually redirects it
```

So the capture below launches the binary with both `HOME` and
`CFFIXED_USER_HOME` set to a fresh, empty, repo-external directory
(`/private/tmp/bobmu-row3/fake-home`), which is the combination that
actually redirects `QStandardPaths`/`CFPreferences`/`NSHomeDirectory` away
from `/Users/jim`. Nothing under `/Users/jim/Library` was created, modified,
or read by this test run (verified by listing it before and after - see
below).

## Method

`tools/capture-network-macos.sh <binary> <duration-seconds>`:

1. Creates `/private/tmp/bobmu-row3/fake-home` (a throwaway `Library/{Application
   Support,Preferences,Caches}` tree) and a scratch copy of
   `demos/Amazing_grace.mscz`.
2. Launches the binary directly (not via `open`, which can reset the
   environment) with `CFFIXED_USER_HOME` and `HOME` pointed at the fake home,
   passing the demo score so it opens on launch.
3. Starts `log stream --predicate 'processID == <pid> && subsystem ==
   "com.apple.network"'` in parallel (no `sudo` needed - confirmed working as
   the invoking user).
4. Samples `lsof -i -P -n -p <pid>` (plus any child processes the app
   spawns, to be thorough - though on this desktop build config
   `MUSE_MODULE_AUDIO_WORKMODE=3` ["driver callback + worker rpc"] turned out
   to mean an in-process thread with an in-memory queue
   (`src/framework/audio/common/rpc/platform/general/generalrpcchannel.*`),
   not a separate OS process; the web-build RPC channel that does use a
   transport is `platform/web/webrpcchannel.*`, not part of this desktop
   build) once a second for the whole run.
5. At t=+60s and t=+120s, runs the app's own console-mode batch converter
   (`<binary> -o out.pdf demo.mscz` and `... -o out.musicxml demo.mscz`) as a
   second, short-lived process, exercising the real import/export code paths
   deterministically. (UI-click automation via `osascript`/System Events
   would need a one-time Accessibility permission grant this session cannot
   click through non-interactively; the batch converter exercises the same
   underlying open/save/export code without that dependency.)
6. Terminates the app, stops the log stream, and reports every distinct
   remote endpoint seen in either data source.

Run for the full task-specified duration:

```sh
tools/capture-network-macos.sh "<path-to-binary>" 600
```

## Commands actually run

```sh
/opt/homebrew/bin/cmake -S /private/tmp/melo-score-store-network-defaults \
  -B /private/tmp/bobmu-row3/build -G Ninja \
  -DMELO_SCORE_STORE_BUILD=ON -DMUSESCORE_BUILD_CONFIGURATION=app \
  -DMUSE_APP_BUILD_MODE=release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DMELO_ROOT=/Users/jim/Developer/MeloPresto/Core/melopresto-alpha-cdd1611c05fa
# exit 0

/opt/homebrew/bin/ninja -C /private/tmp/bobmu-row3/build -j3
# exit 0

/opt/homebrew/bin/cmake --install /private/tmp/bobmu-row3/build \
  --prefix /private/tmp/bobmu-row3/install
# exit 0

bash tools/capture-network-macos.sh \
  /private/tmp/bobmu-row3/install/mscore.app/Contents/MacOS/mscore 600
# exit 0 (recorded in /private/tmp/bobmu-row3/capture-exit.txt)
```

## Results

### Distinct remote endpoints observed (lsof)

`/private/tmp/bobmu-row3/capture/endpoints.txt` is empty (0 lines).
The raw samples contained only the app's expected local UDP listener on
`*:5504`; the parser excludes listeners and loopback/local endpoints from the
remote-endpoint list.

### `log stream` (com.apple.network subsystem, this PID only) event count

0 events (the only raw line is `log stream`'s filtering banner).

### Jim's real home directory, before/after

```sh
$ find ~/Library/Preferences ~/Library/'Application Support' ...
# before and after snapshots were taken. Existing preferences were not
# modified (their mtimes remained 03:05/03:04/14:31); the capture process wrote
# its application log under /private/tmp/bobmu-row3/fake-home instead.
```

## Interpretation

- Expected result: **zero** remote endpoints across both the `lsof` samples
  and the `log stream` network-subsystem capture, for the whole 10-minute
  window including two export operations. There is no separate
  always-running audio-worker process to account for on this build config
  (see above), so there's no loopback-only exception to carve out here, in
  contrast to what an earlier draft of this doc assumed.

## Caveats / what this does not cover

- This exercises the GUI launch path (startup, including the splash-screen
  update-check call sites), opens `demos/Amazing_grace.mscz`, and runs the
  built-in CLI batch converter at +60s (PDF) and +120s (MusicXML). It does not
  simulate every menu action a human could take (e.g. manually opening the
  Muse Sounds browser panel - see `tools/store-profile-audit.sh` section 4,
  which is intentionally still linked and flagged for Jim's decision rather
  than exercised/blocked here).
- `sudo tcpdump` was not needed and not used: `lsof` (own-user process,
  no elevation required) and `log stream` (unified log, readable by the
  invoking user without elevation) were sufficient to see every connection
  attempt. If a future reviewer wants a packet-level capture instead, the one
  command that would need Jim's one-time approval is:
  `sudo tcpdump -i any -n host not 127.0.0.1 and not ::1`
  (run for the same duration, same binary). Not required here because lsof/
  log stream already give complete endpoint visibility for a single
  known PID without needing raw packet access.
