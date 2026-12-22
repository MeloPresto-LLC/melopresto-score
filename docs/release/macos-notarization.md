# MeloPresto™ Score macOS notarization

From the Score repository root, run `python3 tools/kernel/sync-kernel.py sync`
as described in the [build guide](../SCORE-DEVELOPMENT.md). The release script
checks the selected checkout against [kernel-pin.json](../../kernel-pin.json)
before building or signing. Pass `--melo-root DIR` to override `MELO_ROOT`.
The default checkout is `melo-kernel` under Score.

`tools/release/macos-release.sh` runs the whole pipeline in one process:
build, codesign all nested code inside-out with hardened runtime/timestamp/
entitlements (using `buildscripts/packaging/macOS/preview-entitlements.plist`
without `com.apple.security.get-task-allow` for the QuickLook extension), DMG,
sign the DMG, `notarytool submit --wait`, staple, validate with
`stapler`/`codesign`/`spctl`, and sign the Sparkle appcast entry. It
auto-detects the Developer ID Application identity from the login keychain via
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

## Release gate checks enforced by the script

Confirm `signing-status.txt` in the output directory reports every gate field
as passing:

- `app-signing=DEVELOPER-ID:...`
- `notarization=ACCEPTED`
- `stapling=STAPLED-VALIDATED`
- `codesign-deep-strict=yes`
- `spctl-notarized-developer-id=yes`
- `hardened-runtime=yes`
- `get-task-allow-absent=yes`
- `sparkle-public-ed-key=yes`
- `appcast-signing=SIGNED-WITH-ENVIRONMENT-KEY` (or `SIGNED-WITH-KEYCHAIN-ACCOUNT`)
- `appcast-verified=yes`
- `publishable=yes`

A release missing any of those is not publishable (`publishable=no`).

Specifically, `tools/release/macos-release.sh` verifies all of the following
before setting `publishable=yes`:

1. `codesign -vvv --deep --strict` passes on both `MeloPresto Score.app` and
   the signed DMG (including after stapling).
2. `xcrun stapler validate` passes on both `MeloPresto Score.app` and the DMG.
3. `spctl --assess --type execute -vv` on `MeloPresto Score.app` and
   `spctl --assess --type open --context context:primary-signature -vv` on the
   DMG both succeed and explicitly report `Notarized Developer ID`.
4. Hardened runtime (`flags=...(runtime)`) is enabled on the app bundle, main
   executable, and QuickLook preview extension.
5. `com.apple.security.get-task-allow` is absent from the entitlements of the
   app bundle, main executable, and every nested `.app`, `.xpc`, and `.appex`
   bundle.
6. `SUPublicEDKey` is present in `Contents/Info.plist` and matches the
   committed key in `keys/melopresto-sparkle-ed25519.public`, and `SUFeedURL`
   points at `https://melopresto.com/...`.
7. The Sparkle EdDSA signature in `appcast.xml` passes `sign_update --verify`
   and the enclosure URL matches the release DMG filename under
   `https://melopresto.com/updates/score/`. Once the DMG is published, confirm
   the enclosure URL in `appcast.xml` resolves to the published DMG.

## Offline clean-account first-start Gatekeeper check

Before publishing the notarized DMG, verify that the notarization ticket is
genuinely stapled and works offline on a clean macOS user account:

1. Create a fresh standard macOS user account (or clean macOS test volume) that
   has never opened MeloPresto Score and has no MeloPresto developer
   certificates in its keychain.
2. Transfer the notarized, stapled DMG onto the machine (for example over USB
   media). If the transfer method does not attach a Gatekeeper quarantine
   attribute automatically, simulate a browser download so Gatekeeper runs its
   full first-open check:
   ```sh
   xattr -w com.apple.quarantine "0081;$(printf '%x' "$(date +%s)");Safari;" \
       MeloPresto-Score-<version>-macos-arm64.dmg
   ```
3. **Turn off all networking** on the Mac (turn Wi-Fi off and unplug Ethernet).
4. Double-click the DMG in Finder, copy `MeloPresto Score.app` into
   `/Applications` (or a folder owned by the clean user), and open it from
   Finder.
5. Confirm Gatekeeper accepts the stapled ticket offline without contacting
   Apple's servers and opens MeloPresto Score without a "cannot be verified" or
   "Apple could not verify" block.
6. While still offline, verify Score opens a `.meloscore` file cleanly and
   confirm `SUPublicEDKey` is present in
   `MeloPresto Score.app/Contents/Info.plist`.
