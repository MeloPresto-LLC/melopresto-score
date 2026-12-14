# Contributing to MeloPresto Score

1. Read the [developer build and verification guide](docs/SCORE-DEVELOPMENT.md). Record the exact Score and Core commits and your platform.
2. Check [MeloPresto Alpha Issues](https://github.com/MeloPresto-LLC/melopresto-alpha/issues) for existing reports before starting. Prefix a new report's title with `Score:`. Send sensitive reports through the [private reporting route](SECURITY.md), not an issue or pull request.
3. Keep a pull request focused and target `melo/main`. Explain the change and include the command or manual steps used to test it and the result. For a score-format or engraving change, include the smallest practical reproducible example. Share input music only when its exact edition or encoding is public domain or CC0; document the source and rights.
4. Leave generated diagnostics out of commits. Use [the isolated test runner](tools/run-tests.sh) so test output stays under the local build directory.

Be considerate and follow the [code of conduct](CODE_OF_CONDUCT.md). For upstream project conventions, see the [MuseScore contributor guide](https://github.com/musescore/MuseScore/wiki/Contributing).
