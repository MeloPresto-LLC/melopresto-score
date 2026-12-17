# Physical Jammer link regression tests

Use a Mac whose hostname ends in `.local` and an iPhone on the same LAN.
Use the built-in Score advertisement alone. Keep the invitation out of logs,
screenshots and test reports.

## Discovery with a qualified hostname

1. In MeloPresto™ Score on the Mac, open a copy of
   [the blank staff](../src/engraving/tests/melostaff_data/native-live-melody-blank.mscx).
   Select the first quarter rest on Jimmy, then enable **Real-time (metronome)**.
   Capture the staff with its 16 rests.
2. In two Terminal windows on the Mac, run `dns-sd -B _melopresto-score._tcp`
   and `dns-sd -Q _melopresto-score._tcp.local. PTR`.
3. In Score on the Mac, choose **Tools > MeloPresto™ Jammer link > Pair MeloPresto™ Jammer**.
   For a hostname of `Studio.local`, expect **Studio** in the dialog and in the
   browse results. Expect exactly `Studio._melopresto-score._tcp.local.` in
   the PTR. A PTR alone does not prove that the phone can find Score.
4. In Jammer on the iPhone, choose **MeloPresto™ Score (native MIDI 2.0)**
   under **MIDI destination**. Require the same computer name and all six
   digits from the dialog before tapping **Confirm pairing code**. Fail if
   discovery requires the **Paste invitation…** fallback.

## First authenticated frame and note entry

1. In the pairing dialog on the Mac, double-click the invitation and choose
   **Copy** from the field's context menu. Transfer it to the paired iPhone
   clipboard. In Jammer on the iPhone, tap **Paste**. Require **The selected
   staff is ready.** This acknowledgement requires a successful kernel
   receive, staff match and confirmation.
2. In Jammer on the iPhone, tap **Play**, turn the phone to landscape and
   hold Re₀, Ri₀ and Me₀ separately for about 1.6 seconds each.
3. In Score on the Mac, capture the staff again. Require three successive
   note entries replacing rests. A hold may span multiple tied notes.
   Reconnect with a fresh invitation and check that a new session works.

## Session lifecycle with a test transport and kernel

Exercise the controller's polling loop with the following replies. Count
kernel calls and inspect the handle passed to each receive.

| Input | Expected behavior |
| --- | --- |
| Waiting for authentication | No kernel open or receive |
| First valid frame, open succeeds | One open followed by one receive with the returned positive handle |
| Second frame on that link | One more receive with the same handle and no further open |
| Stop and pair again | Close the old handle once, then open a new session on the next link's first frame |
| Open fails, or returns zero or a negative handle | Show a warning, stop polling, close the transport and make no receive call |

## Check the captured files

In Terminal on the Mac, save the two DNS-SD outputs as `browse.log` and
`ptr.log`. Use the default Jammer layout and the blank fixture above. After
the three presses, save the resulting score as an uncompressed `.mscx`.
From the repository root run

```sh
python3 tools/melo/check_jammer_lan.py "$(hostname)" browse.log ptr.log captured.mscx
```

The check requires a matching browse result and PTR, then counts note onsets
without counting tie continuations. Ri₀ and Me₀ must have distinct native
coordinates even though both map to MIDI pitch 63. Verify the matching code
and staff-ready message on the phone during the test.
