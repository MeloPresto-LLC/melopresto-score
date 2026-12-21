// SPDX-License-Identifier: GPL-3.0-only
//! The ScoreWire USB-MIDI envelope: MeloPresto payloads inside ordinary
//! 7-bit MIDI 1.0 System Exclusive messages.
//!
//! An Android phone in class-compliant USB-MIDI peripheral mode is seen by
//! CoreMIDI, WinMM and ALSA with no driver install on any of the three
//! desktop operating systems, but the bytes it may carry are 7-bit. This
//! module is the envelope that lets the already-shipping MeloPresto payload
//! — the same MIDI-CI/UMP/SysEx8 byte stream the Wi-Fi link carries — travel
//! inside that envelope unchanged: it is a new transport, not a new protocol.
//!
//! The wire format is specified in `docs/usb-midi-scorewire-framing.md`, and
//! the constants below are the normative source for that document. The
//! Jammer-side encoder lives in the Jammer repository and must match it
//! byte for byte; the round-trip tests at the bottom of this file encode and
//! decode the real `DtSnapshotDto` and `ExportEventDto` payload shapes.

use std::collections::BTreeMap;
use std::time::Duration;

/// System Exclusive identifier 0x7D is reserved by the MIDI specification for
/// non-commercial and private use and is never allocated to a manufacturer,
/// so it cannot collide with a shipping instrument. MeloPresto holds no
/// allocated manufacturer identifier today (the Score link deliberately does
/// not mint one); when one is allocated, raise `FRAMING_VERSION` and accept
/// both identifiers for one release.
pub const SYSEX_NON_COMMERCIAL_ID: u8 = 0x7D;
/// 'M', 'P' — the two bytes that distinguish a MeloPresto message from any
/// other private-use System Exclusive message on the same cable.
pub const SCOREWIRE_TAG: [u8; 2] = [0x4D, 0x50];
/// Bumped only for a change that an older decoder could misread.
pub const FRAMING_VERSION: u8 = 0x01;

/// `F0`, identifier, tag, version, kind, 2 identifier bytes, 2 index bytes,
/// 2 count bytes, 3 length bytes.
const HEADER_LEN: usize = 1 + 1 + 2 + 1 + 1 + 2 + 2 + 2 + 3;
/// Five 7-bit bytes of CRC plus `F7`.
const TRAILER_LEN: usize = 5 + 1;

/// The largest complete payload one message may carry, matching the 16 KiB
/// frame ceiling the Wi-Fi link already enforces.
pub const MAX_PAYLOAD: usize = 16 * 1024;
/// Decoded payload bytes per chunk. 224 is 32 whole seven-byte packing
/// groups, so a chunk never carries a partial group and the packed body is
/// exactly 256 bytes.
pub const MAX_CHUNK_PAYLOAD: usize = 224;
/// Identifiers and counters are 14-bit, carried as two 7-bit bytes.
const MAX_14_BIT: u32 = 0x3FFF;
/// Lengths are 21-bit, carried as three 7-bit bytes.
const MAX_21_BIT: u32 = 0x1F_FFFF;

/// The minimum gap a sender should leave between two MeloPresto messages on
/// a USB-MIDI cable.
///
/// Measured evidence in the Jammer conformance results shows one VST3 bridge
/// collapsing two messages that shared a USB-MIDI packet timestamp, while the
/// same material separated by 3 ms passed within -0.20 cents. Score does not
/// enforce this — a receiver cannot — but it is part of the published
/// framing so the Jammer-side encoder paces to it.
pub const MIN_INTER_MESSAGE_GAP: Duration = Duration::from_millis(3);

/// What a reassembled payload is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PayloadKind {
    /// A MIDI-CI / UMP / SysEx8 byte stream, handed to the same native
    /// session the Wi-Fi link feeds.
    UmpStream,
    /// The one-shot JSON temperament snapshot.
    SnapshotJson,
    /// A transport control message (hello, bye, keepalive).
    Control,
}

impl PayloadKind {
    const fn code(self) -> u8 {
        match self {
            Self::UmpStream => 0x01,
            Self::SnapshotJson => 0x02,
            Self::Control => 0x03,
        }
    }

    const fn from_code(code: u8) -> Option<Self> {
        match code {
            0x01 => Some(Self::UmpStream),
            0x02 => Some(Self::SnapshotJson),
            0x03 => Some(Self::Control),
            _ => None,
        }
    }

    pub const fn as_str(self) -> &'static str {
        match self {
            Self::UmpStream => "UmpStream",
            Self::SnapshotJson => "SnapshotJson",
            Self::Control => "Control",
        }
    }
}

/// A fully reassembled, checksum-verified payload.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Message {
    pub kind: PayloadKind,
    pub message_id: u16,
    pub payload: Vec<u8>,
}

/// Why a System Exclusive message was refused. `NotMeloPresto` is not a
/// fault: other instruments share the cable and their messages are simply
/// not ours.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum FrameError {
    NotMeloPresto,
    UnsupportedVersion(u8),
    Malformed(&'static str),
    ChecksumMismatch,
    TooLarge,
}

impl std::fmt::Display for FrameError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::NotMeloPresto => f.write_str("not a MeloPresto System Exclusive message"),
            Self::UnsupportedVersion(version) => {
                write!(f, "unsupported ScoreWire USB-MIDI framing version {version}")
            }
            Self::Malformed(reason) => write!(f, "malformed ScoreWire USB-MIDI frame: {reason}"),
            Self::ChecksumMismatch => f.write_str("ScoreWire USB-MIDI checksum mismatch"),
            Self::TooLarge => f.write_str("ScoreWire USB-MIDI payload exceeds the frame ceiling"),
        }
    }
}

/// CRC-32 (ISO-HDLC, the reflected `0xEDB88320` polynomial) over the
/// complete payload, repeated in every chunk so a lost or reordered chunk is
/// caught rather than silently delivered.
pub fn crc32(bytes: &[u8]) -> u32 {
    let mut crc: u32 = 0xFFFF_FFFF;
    for byte in bytes {
        crc ^= u32::from(*byte);
        for _ in 0..8 {
            let mask = (crc & 1).wrapping_neg();
            crc = (crc >> 1) ^ (0xEDB8_8320 & mask);
        }
    }
    !crc
}

/// Packs 8-bit bytes into the standard 7-bit System Exclusive form: for each
/// group of up to seven bytes, one byte carrying their high bits (bit 0 is
/// the first byte's high bit), then the seven low-order bytes.
pub fn pack7(bytes: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(bytes.len() + bytes.len().div_ceil(7));
    for group in bytes.chunks(7) {
        let mut high = 0u8;
        for (index, byte) in group.iter().enumerate() {
            high |= (byte >> 7) << index;
        }
        out.push(high);
        for byte in group {
            out.push(byte & 0x7F);
        }
    }
    out
}

/// The inverse of [`pack7`]. `expected` is the decoded byte count, which the
/// frame header carries, so a truncated packed body is detected here rather
/// than producing a short payload.
pub fn unpack7(packed: &[u8], expected: usize) -> Result<Vec<u8>, FrameError> {
    let mut out = Vec::with_capacity(expected);
    let mut position = 0;
    while position < packed.len() && out.len() < expected {
        let high = packed[position];
        if high > 0x7F {
            return Err(FrameError::Malformed("high-bit byte is not 7-bit"));
        }
        position += 1;
        let remaining = expected - out.len();
        let group = remaining.min(7);
        if position + group > packed.len() {
            return Err(FrameError::Malformed("packed body is truncated"));
        }
        for index in 0..group {
            let byte = packed[position + index];
            if byte > 0x7F {
                return Err(FrameError::Malformed("payload byte is not 7-bit"));
            }
            out.push(byte | (((high >> index) & 1) << 7));
        }
        position += group;
    }
    if out.len() != expected {
        return Err(FrameError::Malformed("packed body is shorter than the header"));
    }
    if position != packed.len() {
        return Err(FrameError::Malformed("packed body is longer than the header"));
    }
    Ok(out)
}

fn put_7bit(out: &mut Vec<u8>, value: u32, bytes: usize) {
    for index in (0..bytes).rev() {
        out.push(((value >> (7 * index)) & 0x7F) as u8);
    }
}

fn take_7bit(bytes: &[u8], bytes_count: usize) -> Result<u32, FrameError> {
    let mut value = 0u32;
    for byte in &bytes[..bytes_count] {
        if *byte > 0x7F {
            return Err(FrameError::Malformed("header byte is not 7-bit"));
        }
        value = (value << 7) | u32::from(*byte);
    }
    Ok(value)
}

/// How many chunks a payload of this size needs.
pub fn chunk_count(payload_len: usize) -> usize {
    payload_len.div_ceil(MAX_CHUNK_PAYLOAD).max(1)
}

/// Encodes one payload as a sequence of complete `F0 … F7` System Exclusive
/// messages, ready to be written to a class-compliant USB-MIDI port.
pub fn encode(kind: PayloadKind, message_id: u16, payload: &[u8]) -> Result<Vec<Vec<u8>>, FrameError> {
    if payload.len() > MAX_PAYLOAD {
        return Err(FrameError::TooLarge);
    }
    if u32::from(message_id) > MAX_14_BIT {
        return Err(FrameError::Malformed("message identifier exceeds 14 bits"));
    }
    let total = payload.len() as u32;
    debug_assert!(total <= MAX_21_BIT);
    let checksum = crc32(payload);
    let count = chunk_count(payload.len());
    if count as u32 > MAX_14_BIT {
        return Err(FrameError::TooLarge);
    }
    let mut messages = Vec::with_capacity(count);
    // An empty payload is still one chunk, so a zero-length control message
    // has a place on the wire.
    let groups: Vec<&[u8]> = if payload.is_empty() {
        vec![&[][..]]
    } else {
        payload.chunks(MAX_CHUNK_PAYLOAD).collect()
    };
    for (index, slice) in groups.iter().enumerate() {
        let mut message = Vec::with_capacity(HEADER_LEN + slice.len() + 40 + TRAILER_LEN);
        message.push(0xF0);
        message.push(SYSEX_NON_COMMERCIAL_ID);
        message.extend_from_slice(&SCOREWIRE_TAG);
        message.push(FRAMING_VERSION);
        message.push(kind.code());
        put_7bit(&mut message, u32::from(message_id), 2);
        put_7bit(&mut message, index as u32, 2);
        put_7bit(&mut message, count as u32, 2);
        put_7bit(&mut message, total, 3);
        message.extend_from_slice(&pack7(slice));
        // Five 7-bit bytes hold all 32 checksum bits: the top group carries
        // bits 31..28 and is therefore already within 0x7F.
        put_7bit(&mut message, checksum, 5);
        message.push(0xF7);
        debug_assert!(
            message[1..message.len() - 1].iter().all(|byte| *byte <= 0x7F),
            "every byte between F0 and F7 must be 7-bit"
        );
        messages.push(message);
    }
    Ok(messages)
}

/// The header of one chunk, before its payload is trusted.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ChunkHeader {
    kind: PayloadKind,
    message_id: u16,
    index: u16,
    count: u16,
    total: usize,
    checksum: u32,
}

/// Reassembles chunked MeloPresto messages arriving from one MIDI input.
///
/// The reassembler is deliberately single-message: a new message identifier
/// abandons an incomplete one rather than interleaving, which matches a
/// single ordered USB-MIDI endpoint and keeps the worst-case memory bounded
/// by `MAX_PAYLOAD`.
#[derive(Debug, Default)]
pub struct Reassembler {
    header: Option<ChunkHeader>,
    chunks: BTreeMap<u16, Vec<u8>>,
    /// Counts messages abandoned because a new identifier arrived first.
    pub abandoned: u64,
}

impl Reassembler {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self) {
        self.header = None;
        self.chunks.clear();
    }

    /// True while chunks of a message are still outstanding.
    pub fn in_progress(&self) -> bool {
        self.header.is_some()
    }

    /// Feeds one complete System Exclusive message. `F0` and `F7` may be
    /// present or absent; both shapes occur across the three platform MIDI
    /// backends.
    pub fn push(&mut self, sysex: &[u8]) -> Result<Option<Message>, FrameError> {
        let body = strip_delimiters(sysex);
        let header = parse_header(body)?;
        if header.total > MAX_PAYLOAD {
            return Err(FrameError::TooLarge);
        }
        // Validate the counters before any arithmetic depends on them, so a
        // damaged header can never produce an out-of-range slice.
        if chunk_count(header.total) != header.count as usize {
            return Err(FrameError::Malformed(
                "chunk count disagrees with the payload length",
            ));
        }
        if header.index >= header.count {
            return Err(FrameError::Malformed("chunk index is outside the chunk count"));
        }
        let packed_end = body
            .len()
            .checked_sub(5)
            .filter(|end| *end >= HEADER_LEN - 1)
            .ok_or(FrameError::Malformed("frame is shorter than its header"))?;
        let consumed = MAX_CHUNK_PAYLOAD * usize::from(header.index);
        let chunk_len = (header.total - consumed).min(MAX_CHUNK_PAYLOAD);
        let chunk = unpack7(&body[HEADER_LEN - 1..packed_end], chunk_len)?;

        match self.header {
            Some(current)
                if current.message_id == header.message_id
                    && current.kind == header.kind
                    && current.total == header.total
                    && current.count == header.count
                    && current.checksum == header.checksum => {}
            Some(_) => {
                // A different message started: the previous one will never
                // complete, so drop it rather than mixing chunks.
                self.abandoned += 1;
                self.reset();
                self.header = Some(header);
            }
            None => self.header = Some(header),
        }
        self.chunks.insert(header.index, chunk);

        if self.chunks.len() != header.count as usize {
            return Ok(None);
        }
        let mut payload = Vec::with_capacity(header.total);
        for index in 0..header.count {
            let Some(chunk) = self.chunks.get(&index) else {
                return Ok(None);
            };
            payload.extend_from_slice(chunk);
        }
        self.reset();
        if payload.len() != header.total {
            return Err(FrameError::Malformed("reassembled length disagrees with the header"));
        }
        if crc32(&payload) != header.checksum {
            return Err(FrameError::ChecksumMismatch);
        }
        Ok(Some(Message {
            kind: header.kind,
            message_id: header.message_id,
            payload,
        }))
    }
}

fn strip_delimiters(sysex: &[u8]) -> &[u8] {
    let mut body = sysex;
    if body.first() == Some(&0xF0) {
        body = &body[1..];
    }
    if body.last() == Some(&0xF7) {
        body = &body[..body.len() - 1];
    }
    body
}

fn parse_header(body: &[u8]) -> Result<ChunkHeader, FrameError> {
    // Whose message this is comes first: another instrument's System
    // Exclusive message is reported as foreign, not as a damaged MeloPresto
    // frame, whatever its length.
    if body.len() < 3 || body[0] != SYSEX_NON_COMMERCIAL_ID || body[1..3] != SCOREWIRE_TAG {
        return Err(FrameError::NotMeloPresto);
    }
    // HEADER_LEN counts the F0 that `strip_delimiters` has removed.
    if body.len() < HEADER_LEN - 1 + 5 {
        return Err(FrameError::Malformed("frame is shorter than its header"));
    }
    if body[3] != FRAMING_VERSION {
        return Err(FrameError::UnsupportedVersion(body[3]));
    }
    let kind = PayloadKind::from_code(body[4])
        .ok_or(FrameError::Malformed("unknown payload kind"))?;
    let message_id = take_7bit(&body[5..7], 2)? as u16;
    let index = take_7bit(&body[7..9], 2)? as u16;
    let count = take_7bit(&body[9..11], 2)? as u16;
    if count == 0 {
        return Err(FrameError::Malformed("chunk count is zero"));
    }
    let total = take_7bit(&body[11..14], 3)? as usize;
    let checksum = take_7bit(&body[body.len() - 5..], 5)?;
    Ok(ChunkHeader {
        kind,
        message_id,
        index,
        count,
        total,
        checksum,
    })
}

#[cfg(test)]
mod tests;
