# Installed Score: Jammer note-entry smoke test (Windows and Linux)

This is a release QA procedure, not a claim that a store package has passed. Use a clean Windows install or a strictly confined installed Linux Snap and one physical phone at a time. Repeat for both Android and iPhone. Record the Score and Jammer versions, source revisions, package SHA-256s (or store/snap revision if a package file is not available), host/phone OS versions, and exact package channels. Do not use a source-tree binary or an unpacked Snap. Sign off each phone/desktop combination separately.

1. Copy the [blank single-staff fixture](../src/engraving/tests/melostaff_data/native-live-melody-blank.mscx) into an ordinary writable Documents or home directory accessible to the installed app. Keep the fixture unchanged. Open the copy in installed Score, select its first quarter rest, and enable **Real-time (metronome)**.
2. Put the phone and host on the same LAN. In Score, open **Tools → MeloPresto Jammer link → Pair MeloPresto Jammer**. In Jammer select the Score MIDI destination, require discovery of the intended host, compare the six digits on both devices, confirm, and transfer the fresh invitation through the normal Paste flow. Keep invitations out of screenshots, receipts, and logs. Require **The selected staff is ready** before continuing. If discovery, pairing, or staff confirmation fails, record that step as failed; do not relax host protections or use an alternate transport to count a pass.
3. On Jammer, hold and release Re₀, Ri₀, then Me₀ separately. Require three successive visible onsets, with no extra onset after the final release; ties are allowed. Confirm playback ends cleanly with no stuck note. Save a new native `.meloscore` document, quit Score, and reopen that document using the installed app. Confirm it displays and plays the recorded notes.
4. Verify the two enharmonic spellings have distinct native coordinates after a second reopen/save by running the check below. A single MIDI key value is not enough to distinguish Ri₀ from Me₀. Save the receipt outside the Snap sandbox if needed; the checker writes only disposable data adjacent to the capture.

The checker runs on Python 3.9 or later, including the Python 3.9 that ships with macOS.

Windows (PowerShell; use the installed executable or the package's registered executable alias, not a build directory):

```powershell
python tools/melo/check_installed_jammer_capture.py --capture "$HOME/Documents/JammerCapture.meloscore" --score-command "$installedScoreExe"
```

Linux (use the actual installed Snap command name):

```sh
python3 tools/melo/check_installed_jammer_capture.py --capture "$HOME/JammerCapture.meloscore" --score-command snap run melopresto-score
```

The checker independently verifies MIDI keys 62, 63, 63 with lattice coordinates (0,0), (−4,7), and (3,−5), preserves tie continuations, and checks the original capture was not modified. It does not independently prove which package was launched or observe the phone, discovery, pairing, or audio; include the procedure evidence separately. An automated parser test can prove the receipt's note check, never the installed pairing result. Record the 30-minute inactivity/resume and measured live-latency gates separately.
