# MeloPresto™ Score macOS notarization (Jim-only)

The release-candidate script can produce an ad-hoc, explicitly unsigned DMG
for local verification. That artifact is not publishable. Only Jim runs the
Apple signing and notarization commands below, using credentials already held
in his login keychain or 1Password. Do not put Apple passwords, private keys,
or App Store Connect API key material in this repository, a shell script, or a
GitHub secret.

## Signed build

On Jim's Mac, choose the Developer ID Application identity from the login
keychain and pass its visible identity name to the pipeline:

```sh
tools/release/macos-release.sh \
  --signing-identity "Developer ID Application: <company name> (<team ID>)"
```

Confirm that `signing-status.txt` says `app-signing=DEVELOPER-ID:...` and that
the Sparkle appcast status is signed. A release with an ad-hoc signature or an
unsigned appcast must not be published.

## Notarize and staple

Jim should create a temporary ZIP of the exact signed app, then use a
keychain-backed notarytool profile. The profile name is not a password:

```sh
APP="/private/tmp/bobmu-macrc/out/MeloPresto Score.app"
APP_ZIP="/private/tmp/bobmu-macrc/out/MeloPresto-Score-1.0.0-macos-arm64.app.zip"
NOTARY_PROFILE="<Jim's notarytool keychain profile>"

ditto -c -k --keepParent "$APP" "$APP_ZIP"
xcrun notarytool submit "$APP_ZIP" --keychain-profile "$NOTARY_PROFILE" --wait
xcrun stapler staple "$APP"
xcrun stapler validate "$APP"
```

After stapling the app, Jim must recreate the DMG from that exact app bundle,
then submit and staple the DMG if Apple requests a separately notarized disk
image:

```sh
DMG="/private/tmp/bobmu-macrc/out/MeloPresto-Score-1.0.0-macos-arm64.dmg"
xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY_PROFILE" --wait
xcrun stapler staple "$DMG"
xcrun stapler validate "$DMG"
spctl --assess --type open --context context:primary-signature -vv "$APP"
```

Only after Jim verifies the stapled app and DMG should the final DMG be
signed into the Sparkle appcast. The private EdDSA key remains in the
`melopresto-score` keychain item or the 1Password item documented in
`docs/release/direct-download-updates.md`; the pipeline reads it only through
`MELO_SPARKLE_PRIVATE_KEY` or that keychain account.
