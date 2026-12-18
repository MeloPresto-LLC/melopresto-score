# Release process

This is the single source of truth for how MeloPresto™ Score branches,
tags, and publishes releases. The MeloPresto Kernel and SDK have their own
release process in [`MeloPresto-LLC/melopresto`](https://github.com/MeloPresto-LLC/melopresto);
Score pins an exact Kernel commit in [kernel-pin.json](../kernel-pin.json)
(see the [build guide](SCORE-DEVELOPMENT.md)), so a Score release is always
traceable to one specific Kernel revision regardless of which Kernel branch
is currently active.

## Branching

- **`melo/main`** is active development. Every merged pull request lands
  here first.
- **`melo/release/1.0`** is the first supported release branch, cut from
  `melo/main` for the initial store and direct-download release. Only
  fixes a maintainer backports from `melo/main` — crash fixes, store
  rejections, security fixes — land on a release branch, each through its
  own pull request. Release branches are not rebased and do not receive
  new features.
- A new `melo/release/<major>.<minor>` branch is cut only when the
  previous one stops receiving fixes (a new minor line supersedes it) or a
  breaking change forces a new major line. Until `melo/release/1.1` exists,
  `melo/release/1.0` is the only supported release branch.

## Versioning and tags

Score follows [SemVer 2.0.0](https://semver.org/). [`MELOPRESTO_VERSION`](../MELOPRESTO_VERSION)
holds Score's own `major.minor.patch`; [`MUSIC_SYSTEM_VERSION`](../MUSIC_SYSTEM_VERSION)
holds the Music System `major.minor` that Score's build must match against
the pinned Kernel, enforced in CI by
[`music-system-version.yml`](../.github/workflows/music-system-version.yml).

Score also carries upstream MuseScore's own bare `vX.Y.Z` tags (for example
`v4.7.8`), created by [`deploy.yml`](../.github/workflows/deploy.yml) /
[`make_tag_name.sh`](../buildscripts/ci/release/make_tag_name.sh). Those
track which upstream MuseScore version was merged into `melo/main` — they
are an upstream-tracking mechanism, not a MeloPresto Score release, and
this document does not change them. MeloPresto Score's own releases use a
separate, `score/`-prefixed namespace so the two never collide:

- **Release tags** are annotated, signed Git tags of the form
  `score/v<major>.<minor>.<patch>` (e.g. `score/v1.0.0`), created with
  `git tag -s score/vX.Y.Z -m "..."` from a commit on a
  `melo/release/<major>.<minor>` branch. The signature is how anyone — a
  contributor, a store review team, or CI — verifies a tag was cut by an
  authorized maintainer and not forged or altered after the fact; verify
  locally with `git tag -v score/vX.Y.Z` or check GitHub's "Verified" badge
  on the tag.
- **Prerelease tags** add a SemVer prerelease suffix,
  `score/v<major>.<minor>.<patch>-rc.<n>` (e.g. `score/v1.0.0-rc.1`), for
  release-candidate builds cut from a `melo/release/<major>.<minor>` branch
  before it is declared stable.
- **Store-submission tags** record the build actually submitted to a given
  store using SemVer build metadata,
  `score/v<major>.<minor>.<patch>+<platform>.<build>`. Score's store
  channels are Snap (`+snap.<n>`, e.g. `score/v1.0.0+snap.3`) and the
  Microsoft Store (`+msstore.<n>`, e.g. `score/v1.0.0+msstore.2`) — see
  [`MeloScoreStoreProfile.cmake`](../MeloScoreStoreProfile.cmake) and
  [direct-download vs. store builds](release/direct-download-updates.md).
  Build metadata does not affect version precedence; it exists so a
  specific store submission can be traced back to an exact commit even when
  a store requires several build-number bumps against the same marketing
  version. The notarized direct-download macOS/Windows builds (see
  [macOS notarization](release/macos-notarization.md) and
  [direct-download updates](release/direct-download-updates.md)) are not a
  store channel and do not get a build-metadata suffix — the plain release
  or prerelease tag is the one they ship under.

## GitHub Release channels

Every `score/v*` release tag gets a GitHub Release, published in exactly
one channel:

- **`stable`** — a release-tag (`score/v<major>.<minor>.<patch>`, no
  prerelease suffix) GitHub Release, published with "Set as the latest
  release" checked and "prerelease" unchecked. This is what store listings
  and the direct-download appcast ([direct-download updates](release/direct-download-updates.md))
  track as the shipping version.
- **`prerelease`** — a prerelease-tag GitHub Release (`-rc.<n>` suffix), or
  a store-submission tag awaiting store review, published with GitHub's
  "prerelease" flag checked. Prereleases never carry the "latest release"
  marker.

**"Last stable build" per platform** means: the most recent `stable`
channel GitHub Release, together with — for a store platform — the most
recent store-submission tag for that platform whose
`major.minor.patch` matches that stable release. Evaluated per platform
(macOS direct-download, Windows direct-download, Snap, Microsoft Store)
independently, since store review and notarization timelines differ.

## Fork-safe CI

No workflow in [`.github/workflows/`](../.github/workflows/) uses
`pull_request_target`. Every workflow that triggers on plain `pull_request`
(`ci-gates.yml`, `music-system-version.yml`, `check_codestyle.yml`, and the
new `dco.yml`) declares top-level `permissions: contents: read` (or
narrower) and references no `secrets.*` context, so a pull request from an
external fork cannot exfiltrate a secret through CI. Workflows that do
reference secrets (the platform `build_*.yml` jobs, translation sync, S3
and release-info updates) trigger only on `workflow_dispatch`,
`workflow_call`, or `issues`, never on `pull_request` — several of them
carry an explicit `# melopresto-score: no pull_request trigger` comment
recording why. Any new workflow that needs a secret must keep that same
shape: gate the secret-using step behind `workflow_dispatch` or a `push` to
a release branch, never behind a fork-triggerable `pull_request` event.

## Branch protection

As of this document, `melo/main` has no branch protection rule or ruleset
configured. Enabling it is a repository-settings action for a maintainer
with admin access, not a code change: for example, requiring the
`dco`, `ci-gates`, and `music-system-version` checks, and requiring a
reviewer (see [CODEOWNERS](../.github/CODEOWNERS)), before merging to
`melo/main` and to `melo/release/*` branches.
