# Contributing to MeloPresto™ Score

1. Read the [developer build and verification guide](docs/SCORE-DEVELOPMENT.md). Record the exact Score and Core commits and your platform.
2. Check [existing issues](https://github.com/MeloPresto-LLC/melopresto-score/issues) before starting, and open a new one with the bug report or feature request form if none matches. Send sensitive reports through the [private reporting route](SECURITY.md), not an issue or pull request.
3. Keep a pull request focused and target `melo/main`. Explain the change and include the command or manual steps used to test it and the result. For a score-format or engraving change, include the smallest practical reproducible example. Share input music only when its exact edition or encoding is public domain or CC0; document the source and rights. Fill in the [pull request template](.github/pull_request_template.md), including which issue it closes, if any.
4. Leave generated diagnostics out of commits. Use [the isolated test runner](tools/run-tests.sh) so test output stays under the local build directory.
5. Every commit must be signed off (see DCO below). [`CODEOWNERS`](.github/CODEOWNERS) lists who is automatically requested for review; a pull request needs that review, a passing DCO check, and passing CI before a maintainer merges it.

Release branching, signed tags, and release channels are documented in [`docs/RELEASE.md`](docs/RELEASE.md); contributors do not need that process to open a pull request against `melo/main`.

## Developer Certificate of Origin (DCO)

Every commit in a pull request must be signed off under the [Developer Certificate of Origin, version 1.1](https://developercertificate.org/): by adding a `Signed-off-by` trailer, you certify that you wrote the change or otherwise have the right to submit it under this project's license.

Add the trailer automatically with `git commit --signoff` (or `-s`), using the name and email address you want associated with the contribution:

```
Signed-off-by: Jane Doe <jane@example.com>
```

If you forgot to sign off, amend it with `git commit --amend -s` (for a single commit) or `git rebase --signoff melo/main` (for every commit on your branch), then force-push your branch. The [DCO check](.github/workflows/dco.yml) fails a pull request with an unsigned commit.

Be considerate and follow the [code of conduct](CODE_OF_CONDUCT.md). For upstream project conventions, see the [MuseScore contributor guide](https://github.com/musescore/MuseScore/wiki/Contributing).
