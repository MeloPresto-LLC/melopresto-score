# MeloPresto Score

MeloPresto Score is a desktop notation editor for the MeloPresto Music System, built on [MuseScore Studio](https://github.com/musescore/MuseScore). Use it to create and edit native `.meloscore` scores, read and write notation interchange files, and export PDF. This is a developer preview. Get the [notarized Apple silicon or Intel Mac download](https://github.com/MeloPresto-LLC/melopresto-alpha/releases/tag/alpha-2026-12-11-r2), or build from source below.

| Start here | Where to go |
| --- | --- |
| Build Score and try an import or PDF export | [Developer build and verification guide](docs/SCORE-DEVELOPMENT.md) |
| Find Jammer, MeloSinger, MeloPresto DT_Synth, or the format converters | [MeloPresto Alpha repository](https://github.com/MeloPresto-LLC/melopresto-alpha) and [Alpha wiki](https://github.com/MeloPresto-LLC/melopresto-alpha/wiki) |
| Report a Score problem or propose a patch | [Support](SUPPORT.md) and [Contributing](CONTRIBUTING.md) |
| Report a vulnerability privately | [Security](SECURITY.md) |
| Branching, signed tags, and release channels | [Release process](docs/RELEASE.md) |

## Get the code

```sh
git clone --branch melo/main https://github.com/MeloPresto-LLC/melopresto-score.git
cd melopresto-score
```

Score builds against the public MeloPresto Kernel revision in [kernel-pin.json](kernel-pin.json). Follow the [build guide](docs/SCORE-DEVELOPMENT.md) to fetch and verify it.

## Where things live

| Path | Contents |
| --- | --- |
| [src/engraving/melo/](src/engraving/melo/) | Score’s bridge to Core, and staff, pitch-label and tuning integration |
| [src/importexport/](src/importexport/) | File readers, writers and their tests |
| [src/engraving/tests/](src/engraving/tests/) | Engraving and native score regression tests |
| [fonts/melopresto-music/](fonts/melopresto-music/) | MeloPresto Music font materials |
| [tools/melo/](tools/melo/) and [tools/run-tests.sh](tools/run-tests.sh) | Score-specific checks, package tools and an isolated test runner |

## License and upstream

Score is a fork of MuseScore Studio. See [LICENSE.txt](LICENSE.txt); included fonts and third-party components retain their own license notices. Issues specific to this fork belong in [this repository's issues](https://github.com/MeloPresto-LLC/melopresto-score/issues), not in the upstream MuseScore tracker.
