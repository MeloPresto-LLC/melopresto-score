# Direct-download updates for MeloPresto™ Score

The direct-download macOS and Windows builds share this appcast:

`https://melopresto.com/updates/score/appcast.xml`

Sparkle on macOS and WinSparkle 0.9.4 on Windows verify EdDSA signatures with
the same public key. The private key is never stored in this repository, CI, or
a GitHub secret. Signing is performed on Jim's Mac with the login-keychain item
account `melopresto-score`; the backup is in the 1Password item
`Sparkle EdDSA update-signing key (MeloPresto Score)`.

## Release procedure

1. Build, sign, notarize, and staple the direct-download `.zip` or `.dmg` on
   Jim's Mac. The archive must be the exact artifact users will download.
2. Run `tools/make-appcast.sh <signed-notarized-zip-or-dmg> <version>
   <releasenotes-url>`. The script calls Sparkle's `sign_update` with
   `--account melopresto-score` and updates the platform enclosure in the
   shared appcast. Run it once for the macOS archive and once for the Windows
   archive of the same version.
3. Verify the generated appcast and artifacts locally, then publish the
   appcast and the referenced archives under
   `https://melopresto.com/updates/score/`.

Kosi/BobMu must publish the exact `appcast.xml` generated in the release
archive directory, plus both signed release archives, at the URL above. The
separate website-repository change is outside this task.

## Rollback

To roll back a bad release, remove its platform enclosure from the working
appcast, restore the previous signed archive entry, and republish the complete
appcast. Do not edit an existing signed enclosure or release note URL without
regenerating its EdDSA signature. If the archive itself is compromised, remove
it from the server and publish the last known-good appcast immediately.

The standard Sparkle permission prompt leaves automatic checks under the
user's control; product wording must describe this as checking for updates on
“your computer”. There is no beta channel: appcast items must not contain a
`sparkle:channel` element. The direct-download profile's only expected network
endpoint is `melopresto.com`; it must never contact `musescore.org` or
`musescore.com`.

The direct-download macOS plist intentionally omits `SUEnableAutomaticChecks`.
That is Sparkle's documented default for showing its first-launch permission
prompt; setting the key would bypass that user choice. `SUVerifyUpdateBeforeExtraction`
is enabled in the same direct-download-only plist block.

Store builds use `MeloScoreStoreProfile.cmake`; Snap and MSIX packaging must
pass `-DMELO_SCORE_STORE_PROFILE=ON`. Those builds contain no updater code and
use the store's own update mechanism.
