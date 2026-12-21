<!-- SPDX-License-Identifier: GPL-3.0-only -->
# ScoreWire USB-MIDI SysEx On-Wire Framing Specification

This document specifies the normative 7-bit MIDI 1.0 System Exclusive (SysEx) framing used to carry MeloPresto Jammer-to-Score payloads over a class-compliant USB-MIDI connection (Android `android.media.midi.MidiManager` peripheral mode -> macOS CoreMIDI, Windows WinMM, Linux ALSA).

The normative reference implementation on the Score side lives in [`src/engraving/melo/score-usb/src/usbmidi.rs`](../src/engraving/melo/score-usb/src/usbmidi.rs). The Android Jammer encoder in the Jammer repository must match this wire format byte for byte.

---

## 1. Design Goals

- **Zero desktop drivers**: ordinary 7-bit MIDI 1.0 `F0 ... F7` SysEx messages pass through macOS CoreMIDI, Windows WinMM (`usbaudio2.sys`), and Linux ALSA (`snd-usb-audio`) without any driver install or OS utility.
- **Unchanged application payloads**: carries the same MIDI-CI / UMP / SysEx8 stream and JSON temperament snapshot (`DtSnapshotDto`) and live event (`ExportEventDto`) schemas already shipped over the Wi-Fi TLS link.
- **Safe coexistence on shared MIDI ports**: non-MeloPresto SysEx messages on the same port are identified by prefix and ignored without error.
- **Integrity and bounded memory**: every chunk carries the full payload's CRC-32 and length; a single-message reassembler bounds memory to `MAX_PAYLOAD` (16 KiB).

---

## 2. Constants and Limits

| Constant | Value | Meaning |
|---|---|---|
| `SYSEX_NON_COMMERCIAL_ID` | `0x7D` | MIDI 1.0 non-commercial / private-use SysEx identifier |
| `SCOREWIRE_TAG` | `0x4D 0x50` (`"MP"`) | 2-byte MeloPresto ScoreWire tag |
| `FRAMING_VERSION` | `0x01` | Wire format version (bumped on incompatible changes) |
| `MAX_PAYLOAD` | `16384` (16 KiB) | Maximum decoded payload length per message |
| `MAX_CHUNK_PAYLOAD` | `224` bytes | Maximum decoded payload bytes per SysEx chunk (`32 * 7` bytes -> exactly `256` packed 7-bit bytes) |
| `MIN_INTER_MESSAGE_GAP` | `3 ms` | Minimum sender spacing between consecutive USB-MIDI messages |

### Sender Pacing (`MIN_INTER_MESSAGE_GAP`)

Conformance testing on physical Android USB-MIDI devices observed host MIDI bridges collapsing consecutive messages that share a zero-delta USB-MIDI timestamp, while a 3 ms inter-message spacing passed within `-0.20` cents. The Android Jammer encoder should pace consecutive ScoreWire SysEx chunks by at least `3 ms`. Receivers do not enforce spacing.

---

## 3. Chunk Frame Layout

Every complete payload is split into `chunk_count = max(1, ceil(total_len / 224))` chunks (an empty 0-byte payload produces 1 chunk with an empty packed body). Each chunk is transmitted as one complete MIDI 1.0 SysEx message:

```text
Byte offset   Size   Field                  Encoding / Notes
-----------   ----   --------------------   -------------------------------------------
0             1      SysEx Start            0xF0
1             1      Manufacturer ID        0x7D (non-commercial / private use)
2..3          2      ScoreWire Tag          0x4D, 0x50 ("MP")
4             1      Framing Version        0x01
5             1      Payload Kind           0x01 = UmpStream, 0x02 = SnapshotJson, 0x03 = Control
6..7          2      Message ID             14-bit big-endian (two 7-bit bytes: [id>>7, id&0x7F])
8..9          2      Chunk Index            14-bit big-endian, 0-based (0 .. chunk_count - 1)
10..11        2      Chunk Count            14-bit big-endian (>= 1, must equal max(1, ceil(total_len / 224)))
12..14        3      Total Payload Length   21-bit big-endian (three 7-bit bytes, <= 16384)
15..15+P-1    P      Packed Chunk Body      7-bit packed bytes of this chunk's slice (see §4)
15+P..19+P    5      CRC-32                 32-bit ISO-HDLC CRC over the FULL unchunked payload (five 7-bit big-endian bytes)
20+P          1      SysEx End              0xF7
```

Every byte between `0xF0` and `0xF7` MUST have bit 7 cleared (`<= 0x7F`).

### Multi-Byte 7-Bit Integer Encoding (`put_7bit` / `take_7bit`)

An unsigned integer `value` encoded into `N` 7-bit bytes is written big-endian, 7 bits per byte:

```text
byte[i] = (value >> (7 * (N - 1 - i))) & 0x7F   for i = 0 .. N-1
```

For the 32-bit CRC-32 encoded into `N = 5` bytes:
- `byte[0] = (crc >> 28) & 0x0F` (top 4 bits, always `<= 0x0F`)
- `byte[1] = (crc >> 21) & 0x7F`
- `byte[2] = (crc >> 14) & 0x7F`
- `byte[3] = (crc >> 7)  & 0x7F`
- `byte[4] =  crc        & 0x7F`

---

## 4. 7-Bit Payload Packing (`pack7` / `unpack7`)

Raw 8-bit payload slices are packed in groups of up to 7 bytes (standard MIDI 7-bit bit-packing):

1. For each group `g[0..k]` (`1 <= k <= 7`):
   - Emit 1 high-bit byte `H` where bit `j` (`0 <= j < k`) is `(g[j] >> 7) & 1`, and unused upper bits are `0`.
   - Emit `k` low-order bytes `g[j] & 0x7F` for `j = 0 .. k-1`.
2. When unpacking, the expected decoded byte count for chunk `index` is:
   ```text
   chunk_len = min(MAX_CHUNK_PAYLOAD, total_len - index * MAX_CHUNK_PAYLOAD)
   ```
   A packed body that is shorter or longer than needed to decode `chunk_len` bytes, or contains any byte `> 0x7F`, MUST be rejected as `Malformed`.

Maximum single-chunk size on the wire: `15 (header) + 256 (packed 224 bytes) + 6 (CRC + F7) = 277 bytes`.

---

## 5. Checksum (CRC-32)

Standard ISO-HDLC CRC-32 (reflected polynomial `0xEDB88320`, initial value `0xFFFFFFFF`, final XOR `0xFFFFFFFF`) computed over the **complete reassembled 8-bit payload** (not per chunk).

The same 32-bit CRC is repeated in every chunk's trailer so mismatched or corrupted chunks from different messages are detected immediately.

---

## 6. Payload Kinds and Real Schemas

| Kind Code | Name | Purpose |
|---|---|---|
| `0x01` | `UmpStream` | MIDI-CI / UMP / SysEx8 byte stream delivered into Score's native `native_score_receive` bridge (identical to the Wi-Fi link) |
| `0x02` | `SnapshotJson` | UTF-8 JSON `DtSnapshotDto` temperament snapshot |
| `0x03` | `Control` | Transport control message (e.g. `hello`, `bye`, keepalive) |

### `DtSnapshotDto` Schema (`SnapshotJson` or SysEx8 `melo-score-snapshot-v1\0`)

```json
{
  "schema_version": 1,
  "revision": 1,
  "definition": {
    "informative_name": "Meantone",
    "prime_basis": [2, 3, 5, 7, 11],
    "period_monzo": [1, 0, 0, 0, 0],
    "generator_monzo": [0, 1, 0, 0, 0],
    "comma_monzos": [[-4, 4, -1, 0, 0]],
    "subgroup_basis_monzos": [[1, 0, 0, 0, 0], [0, 1, 0, 0, 0], [0, 0, 1, 0, 0]],
    "canonical_mapping": "12-edo",
    "prime_limit": 5
  },
  "tuning": {
    "period_cents": 1200.0,
    "generator_cents": 696.5784284662087,
    "reference_tone_hz": 440.0,
    "tone_diamond_x": 0.0,
    "tone_diamond_y": 0.0
  },
  "fingerprint": {
    "algorithm_version": 1,
    "canonical_identity": "meantone-5-limit",
    "sha256": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
  },
  "effective_sequence": 1
}
```

### `ExportEventDto` Schema (live note and expression events)

```json
{
  "sequence": 42,
  "kind": "NoteStart",
  "voice_token": 7,
  "lattice": { "nPer": 0, "nGen": 1 },
  "sounding_pitch": { "frequency_hz": 659.2551138257398 },
  "strength": 0.85,
  "expression": { "arousal": 0.5, "blue_axis": 0.0 },
  "snapshot_revision": 1
}
```

---

## 7. Receiver Reassembly Rules

1. **Delimiter tolerance**: Receivers strip leading `0xF0` and trailing `0xF7` if present; both delimited and stripped buffers are accepted.
2. **Foreign SysEx passthrough**: If the stripped body is shorter than 3 bytes or does not begin with `7D 4D 50`, classify as `NotMeloPresto` and ignore without modifying in-progress reassembly state or raising a user-visible error.
3. **Validation before allocation**: Verify `version == 0x01`, known `kind`, `total_len <= MAX_PAYLOAD`, `count == max(1, ceil(total_len / 224))`, and `index < count` before unpacking.
4. **Single-message bounded reassembly**: If a valid chunk arrives with a different `(message_id, kind, total_len, count, checksum)` than an incomplete message already in progress, abandon the incomplete message (incrementing `abandoned`) and start reassembling the new one.
5. **Completion**: Once all `0 .. count - 1` chunks are present, concatenate in index order, verify `payload.len() == total_len`, and verify `crc32(payload) == checksum`. Reset reassembler state before returning the completed `Message`.

---

## 8. Worked Test Vector

Input:
- `kind = Control (0x03)`
- `message_id = 1`
- `payload = b"hi\x80"` (`[0x68, 0x69, 0x80]`, length `3`)

Derived values:
- `chunk_index = 0`, `chunk_count = 1`, `total_len = 3`
- `pack7([0x68, 0x69, 0x80])`:
  - `high = (0 << 0) | (0 << 1) | (1 << 2) = 0x04`
  - `low = [0x68, 0x69, 0x00]`
  - packed bytes: `04 68 69 00`
- `crc32([0x68, 0x69, 0x80])` -> 5 seven-bit big-endian bytes

Wire frame:
```text
F0 7D 4D 50 01 03 00 01 00 00 00 01 00 00 03  04 68 69 00  <5-byte CRC-32>  F7
```

Platform MIDI backends (`CoreMidiInPort`, `WinMidiInPort`, `AlsaMidiInPort`) accumulate raw SysEx bytes (or UMP SysEx7 packets on macOS 11+ CoreMIDI) via `SysExAccumulator` and emit complete `F0 ... F7` messages on `IMidiInPort::sysExReceived()`.
