# MeloPresto™ Score macOS notarization

From the Score repository root, run `python3 tools/kernel/sync-kernel.py sync`
as described in the [build guide](../SCORE-DEVELOPMENT.md). The release script
checks the selected checkout against [kernel-pin.json](../../kernel-pin.json)
before building or signing. Pass `--melo-root DIR` to override `MELO_ROOT`.
The default checkout is `melo-kernel` under Score.

`tools/release/macos-release.sh` runs the whole pipeline in one process:
build, codesign all nested code inside-out with hardened runtime/timestamp/
entitlements, DMG, sign the DMG, `notarytool submit --wait`, staple, validate
with `stapler`/`spctl`, and sign the Sparkle appcast entry. It auto-detects
the Developer ID Application identity from the login keychain via
`security find-identity -v -p codesigning`; pass `--signing-identity` only to
override that. If no identity is found, the script stops cleanly before
notarization and marks the app/DMG `ADHOC-UNSIGNED` — not publishable.

**The script never calls `op` itself and never stores, prints, or uploads
signing secrets.** Every secret it needs comes only from environment
variables, which must be populated before invoking it — in practice by
wrapping the one invocation in `op run --env-file=<refs-file> -- tools/release/macos-release.sh ...`,
where `<refs-file>` contains only `op://` references. Do not put Apple passwords,
private keys, or App Store Connect API key material in this repository, a
shell script, or a GitHub secret.

## Environment variables

| Variable | Purpose |
| --- | --- |
| `MACOS_SIGNING_IDENTITY` | Overrides the auto-detected Developer ID Application identity. |
| `MACOS_NOTARY_KEY_ID` | App Store Connect API Key ID. |
| `MACOS_NOTARY_ISSUER_ID` | App Store Connect API Issuer ID. |
| `MACOS_NOTARY_API_KEY_P8` | Contents of the `.p8` private key (preferred when driven by `op run`). |
| `MACOS_NOTARY_API_KEY_PATH` | Path to a `.p8` file, used only if `MACOS_NOTARY_API_KEY_P8` is unset. |
| `MELO_SPARKLE_SIGN_UPDATE` | Path to Sparkle’s `sign_update` executable if it is outside `PATH`. |
| `MELO_SPARKLE_PRIVATE_KEY` | Sparkle EdDSA private key for signing the appcast entry. |
| `MELO_SPARKLE_KEYCHAIN_ACCOUNT` | Fallback: a local (non-1Password) Sparkle keychain account, if the key above is unset. |

The notarization `.p8` is written to a mode-600 file under a private
`mktemp` directory that is deleted by a subshell `EXIT` trap as soon as notarization
finishes; it is never echoed, logged, or committed. The Sparkle private key
is held only in a shell variable and piped directly into `sign_update`.

## Running it

Set `REFS_FILE` to the path of the references file. The default build and
output directories are `build-macos-release` and `build-macos-release/out`
under Score. Use `--output-dir` to select a fresh directory for another run.

```sh
op run --env-file="$REFS_FILE" -- tools/release/macos-release.sh
```

Confirm `signing-status.txt` in the output directory reports
`app-signing=DEVELOPER-ID:...`, `notarization=ACCEPTED`,
`stapling=STAPLED-VALIDATED`, `appcast-signing=SIGNED-WITH-ENVIRONMENT-KEY`
(or `SIGNED-WITH-KEYCHAIN-ACCOUNT`), `appcast-verified=yes`, and
`publishable=yes`. A release missing any of those is not publishable.

Verification performed by the script itself: `codesign --verify --strict`
on the app, its executable, and the DMG; `stapler validate` on the app and
DMG; `spctl --assess` on the app and DMG (expect "Notarized Developer ID"
once stapled); and a Sparkle `--verify` self-check of the appcast signature
right after signing it.
