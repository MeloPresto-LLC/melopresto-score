# MeloPresto™ Score bundled updater notices

Score is GPL-3.0-only. The direct-download profile may bundle the following
permissively licensed updater components; their source and license notices are
available from the pinned upstream releases. Guido should include both in the
license review and in the corresponding-source record.

| Component | Pinned release | License | Source / release |
| --- | --- | --- | --- |
| Sparkle | 2.11.0 | Sparkle license (MIT-like) | https://github.com/sparkle-project/Sparkle/releases/tag/2.11.0 |
| WinSparkle | 0.9.4 | MIT | https://github.com/vslavik/winsparkle/releases/tag/v0.9.4 |

The download archives are integrity-pinned in
`buildscripts/cmake/SetupDirectDownloadUpdater.cmake`. The profile is opt-in;
store builds do not bundle either component. GPL-3.0-only Score may bundle
these compatible updater libraries. fdk-aac remains in Score and is unrelated
to this updater integration.
