// SPDX-License-Identifier: GPL-3.0-only
//! Round-trip and refusal tests for the ScoreWire USB-MIDI envelope,
//! including the real snapshot and live-event payload shapes.

use super::*;
use serde::{Deserialize, Serialize};

// --- The real payload schemas -------------------------------------------
//
// These mirror the shipping DTOs in the MeloPresto Kernel's `melo-api`
// crate field for field, including `LatticePointDto`'s `nPer`/`nGen` spelling,
// so the envelope is exercised against the bytes it will really carry rather
// than against a synthetic blob. The envelope itself is schema-agnostic; what
// these tests prove is that a real snapshot and a real note event survive
// chunking, reassembly and checksum verification byte for byte.

#[allow(non_snake_case)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
struct LatticePointDto {
    nPer: i32,
    nGen: i32,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
struct SoundingPitchDto {
    frequency_hz: f64,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
struct ExpressionSnapshotDto {
    arousal: f32,
    blue_axis: f32,
    motion_vibrato_intensity: f32,
    tremolo_intensity: f32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
enum ExportEventKindDto {
    NoteStart,
    NoteEnd,
    Expression,
    Snapshot,
    Reset,
    Panic,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
struct ExportEventDto {
    sequence: u64,
    kind: ExportEventKindDto,
    voice_token: Option<u64>,
    lattice: Option<LatticePointDto>,
    sounding_pitch: Option<SoundingPitchDto>,
    strength: Option<f32>,
    expression: Option<ExpressionSnapshotDto>,
    snapshot_revision: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
struct TemperamentFingerprintDto {
    algorithm_version: u16,
    canonical_identity: String,
    sha256: [u8; 32],
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
struct DtDefinitionDto {
    informative_name: String,
    prime_basis: [u8; 5],
    period_monzo: [i32; 5],
    generator_monzo: [i32; 5],
    comma_monzos: Vec<[i32; 5]>,
    subgroup_basis_monzos: Vec<[i32; 5]>,
    canonical_mapping: String,
    prime_limit: u8,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
struct DtTuningDto {
    period_cents: f64,
    generator_cents: f64,
    reference_tone_hz: f64,
    tone_diamond_x: f32,
    tone_diamond_y: f32,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
struct DtSnapshotDto {
    schema_version: u16,
    revision: u64,
    definition: DtDefinitionDto,
    tuning: DtTuningDto,
    fingerprint: TemperamentFingerprintDto,
    effective_sequence: u64,
}

fn sample_snapshot() -> DtSnapshotDto {
    DtSnapshotDto {
        schema_version: 1,
        revision: 42,
        definition: DtDefinitionDto {
            informative_name: "19-tone equal division of the octave".to_owned(),
            prime_basis: [2, 3, 5, 7, 11],
            period_monzo: [1, 0, 0, 0, 0],
            generator_monzo: [-1, 1, 0, 0, 0],
            comma_monzos: vec![[-14, 3, 4, 0, 0], [9, -13, 5, 0, 0]],
            subgroup_basis_monzos: vec![[1, 0, 0, 0, 0], [0, 1, 0, 0, 0], [0, 0, 1, 0, 0]],
            canonical_mapping: "<<1 4 10]]".to_owned(),
            prime_limit: 5,
        },
        tuning: DtTuningDto {
            period_cents: 1200.0,
            generator_cents: 694.736_842_105_263_2,
            reference_tone_hz: 301.25,
            tone_diamond_x: 0.5,
            tone_diamond_y: -0.25,
        },
        fingerprint: TemperamentFingerprintDto {
            algorithm_version: 2,
            canonical_identity: "dt:19edo:2.3.5".to_owned(),
            sha256: [
                0x3b, 0xa1, 0x00, 0x7f, 0xff, 0x80, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde,
                0xf0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc,
                0xdd, 0xee, 0xff, 0x01, 0x02, 0x03,
            ],
        },
        effective_sequence: 7,
    }
}

fn sample_events() -> Vec<ExportEventDto> {
    vec![
        ExportEventDto {
            sequence: 1,
            kind: ExportEventKindDto::NoteStart,
            voice_token: Some(0x0123_4567_89ab_cdef),
            lattice: Some(LatticePointDto { nPer: -1, nGen: 4 }),
            sounding_pitch: Some(SoundingPitchDto {
                frequency_hz: 301.25,
            }),
            strength: Some(0.75),
            expression: Some(ExpressionSnapshotDto {
                arousal: 0.25,
                blue_axis: -0.5,
                motion_vibrato_intensity: 0.0,
                tremolo_intensity: 1.0,
            }),
            snapshot_revision: 42,
        },
        ExportEventDto {
            sequence: 2,
            kind: ExportEventKindDto::NoteEnd,
            voice_token: Some(0x0123_4567_89ab_cdef),
            lattice: None,
            sounding_pitch: None,
            strength: None,
            expression: None,
            snapshot_revision: 42,
        },
    ]
}

/// Feeds every chunk of every message to one reassembler, as a single
/// ordered USB-MIDI endpoint would.
fn round_trip(kind: PayloadKind, message_id: u16, payload: &[u8]) -> Message {
    let messages = encode(kind, message_id, payload).unwrap();
    let mut reassembler = Reassembler::new();
    let mut complete = None;
    for (index, message) in messages.iter().enumerate() {
        assert_eq!(message.first(), Some(&0xF0));
        assert_eq!(message.last(), Some(&0xF7));
        for byte in &message[1..message.len() - 1] {
            assert!(*byte <= 0x7F, "chunk {index} carries an eight-bit byte");
        }
        match reassembler.push(message).unwrap() {
            Some(result) => {
                assert!(complete.is_none(), "completed twice");
                complete = Some(result);
            }
            None => assert!(index + 1 < messages.len(), "completed too late"),
        }
    }
    complete.expect("the final chunk must complete the message")
}

// --- Byte-level shape ---------------------------------------------------

#[test]
fn the_envelope_is_a_private_use_system_exclusive_message() {
    let messages = encode(PayloadKind::Control, 1, b"hello").unwrap();
    let message = &messages[0];
    assert_eq!(message[0], 0xF0);
    assert_eq!(message[1], SYSEX_NON_COMMERCIAL_ID, "0x7D, private use");
    assert_eq!(&message[2..4], &SCOREWIRE_TAG, "'M' 'P'");
    assert_eq!(message[4], FRAMING_VERSION);
    assert_eq!(message[5], 0x03, "Control");
    assert_eq!(*message.last().unwrap(), 0xF7);
}

#[test]
fn the_framing_constants_are_the_ones_the_documentation_publishes() {
    assert_eq!(SYSEX_NON_COMMERCIAL_ID, 0x7D);
    assert_eq!(SCOREWIRE_TAG, [b'M', b'P']);
    assert_eq!(FRAMING_VERSION, 1);
    assert_eq!(MAX_CHUNK_PAYLOAD, 224);
    assert_eq!(MAX_CHUNK_PAYLOAD % 7, 0, "whole seven-byte packing groups");
    assert_eq!(MAX_PAYLOAD, 16 * 1024);
    assert_eq!(MIN_INTER_MESSAGE_GAP, Duration::from_millis(3));
}

#[test]
fn a_full_chunk_packs_to_exactly_two_hundred_and_fifty_six_bytes() {
    let payload = vec![0xFFu8; MAX_CHUNK_PAYLOAD];
    assert_eq!(pack7(&payload).len(), 256);
    let messages = encode(PayloadKind::UmpStream, 0, &payload).unwrap();
    assert_eq!(messages.len(), 1);
    // 15-byte header (F0 included), 256 packed bytes, 5 checksum bytes, F7.
    assert_eq!(messages[0].len(), 15 + 256 + 5 + 1);
}

// --- Seven-bit packing --------------------------------------------------

#[test]
fn packing_round_trips_every_length_and_every_high_bit_pattern() {
    for length in 0..40usize {
        let bytes: Vec<u8> = (0..length).map(|index| (index * 37 + 129) as u8).collect();
        let packed = pack7(&bytes);
        assert!(packed.iter().all(|byte| *byte <= 0x7F));
        assert_eq!(unpack7(&packed, length).unwrap(), bytes, "length {length}");
    }
    let all_high = vec![0x80u8; 7];
    assert_eq!(pack7(&all_high)[0], 0x7F, "seven high bits set");
    assert_eq!(unpack7(&pack7(&all_high), 7).unwrap(), all_high);
}

#[test]
fn unpacking_refuses_a_body_that_disagrees_with_the_declared_length() {
    let packed = pack7(b"abcdefghij");
    assert!(matches!(
        unpack7(&packed, 20),
        Err(FrameError::Malformed(_))
    ));
    assert!(matches!(unpack7(&packed, 3), Err(FrameError::Malformed(_))));
    assert!(matches!(
        unpack7(&[0x80, 0x01], 1),
        Err(FrameError::Malformed(_))
    ));
}

// --- Round trips with the real schemas ----------------------------------

#[test]
fn a_real_snapshot_survives_chunking_and_reassembly() {
    let snapshot = sample_snapshot();
    let json = serde_json::to_vec(&snapshot).unwrap();
    assert!(
        json.len() > MAX_CHUNK_PAYLOAD,
        "the snapshot must exercise the chunked path, not just one chunk"
    );
    let message = round_trip(PayloadKind::SnapshotJson, 11, &json);
    assert_eq!(message.kind, PayloadKind::SnapshotJson);
    assert_eq!(message.message_id, 11);
    assert_eq!(message.payload, json);
    let decoded: DtSnapshotDto = serde_json::from_slice(&message.payload).unwrap();
    assert_eq!(decoded, snapshot);
    assert_eq!(
        decoded.tuning.generator_cents, snapshot.tuning.generator_cents,
        "binary64 tuning must not be rounded by the envelope"
    );
    assert_eq!(decoded.fingerprint.sha256, snapshot.fingerprint.sha256);
}

#[test]
fn real_live_events_survive_the_envelope_including_their_lattice_spelling() {
    for event in sample_events() {
        let json = serde_json::to_vec(&event).unwrap();
        let message = round_trip(PayloadKind::UmpStream, 12, &json);
        let decoded: ExportEventDto = serde_json::from_slice(&message.payload).unwrap();
        assert_eq!(decoded, event);
    }
    let json = serde_json::to_string(&sample_events()[0]).unwrap();
    assert!(json.contains("\"nPer\":-1"), "{json}");
    assert!(json.contains("\"nGen\":4"), "{json}");
}

#[test]
fn a_ump_byte_stream_with_eight_bit_bytes_survives_the_seven_bit_cable() {
    // A SysEx8 snapshot handoff tagged exactly as the shipping protocol tags
    // it, followed by a MIDI 2.0 note-off, carried as opaque bytes.
    let mut stream = Vec::new();
    stream.extend_from_slice(b"\x50\x1e\x01melo-score-sn");
    stream.extend_from_slice(b"\x50\x37\x01apshot-v1\0\0\0\0");
    stream.extend_from_slice(&[0x40, 0x80, 60, 1, 0, 0, 0, 1]);
    assert!(stream.iter().any(|byte| *byte > 0x7F));
    let message = round_trip(PayloadKind::UmpStream, 3, &stream);
    assert_eq!(message.payload, stream);
}

#[test]
fn every_payload_length_up_to_several_chunks_round_trips() {
    for length in [0usize, 1, 7, 8, 223, 224, 225, 447, 448, 449, 1000, 4096] {
        let payload: Vec<u8> = (0..length).map(|index| (index % 251) as u8).collect();
        let message = round_trip(PayloadKind::UmpStream, (length % 16384) as u16, &payload);
        assert_eq!(message.payload, payload, "length {length}");
        assert_eq!(
            encode(PayloadKind::UmpStream, 0, &payload).unwrap().len(),
            chunk_count(length),
            "length {length}"
        );
    }
}

#[test]
fn chunks_arriving_out_of_order_still_reassemble() {
    let payload: Vec<u8> = (0..1000u32).map(|index| (index % 256) as u8).collect();
    let mut messages = encode(PayloadKind::UmpStream, 9, &payload).unwrap();
    assert!(messages.len() >= 4);
    messages.reverse();
    let mut reassembler = Reassembler::new();
    let mut complete = None;
    for message in &messages {
        if let Some(result) = reassembler.push(message).unwrap() {
            complete = Some(result);
        }
    }
    assert_eq!(complete.unwrap().payload, payload);
}

#[test]
fn a_repeated_chunk_is_idempotent() {
    let payload: Vec<u8> = (0..500u32).map(|index| index as u8).collect();
    let messages = encode(PayloadKind::UmpStream, 5, &payload).unwrap();
    let mut reassembler = Reassembler::new();
    for message in &messages[..messages.len() - 1] {
        assert_eq!(reassembler.push(message).unwrap(), None);
        assert_eq!(reassembler.push(message).unwrap(), None, "a retransmit");
    }
    let complete = reassembler
        .push(messages.last().unwrap())
        .unwrap()
        .unwrap();
    assert_eq!(complete.payload, payload);
}

// --- Refusals -----------------------------------------------------------

#[test]
fn another_instruments_system_exclusive_message_is_not_ours() {
    // A Roland identity reply: identifier 0x41, nothing to do with MeloPresto.
    let foreign = [0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7];
    let mut reassembler = Reassembler::new();
    assert_eq!(reassembler.push(&foreign), Err(FrameError::NotMeloPresto));
    // A private-use message from something else that is not MeloPresto.
    let other_private = [0xF0, 0x7D, 0x41, 0x42, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0xF7];
    assert_eq!(
        reassembler.push(&other_private),
        Err(FrameError::NotMeloPresto)
    );
    assert!(!reassembler.in_progress(), "a foreign message changes nothing");
}

#[test]
fn a_future_framing_version_is_reported_rather_than_misread() {
    let mut messages = encode(PayloadKind::UmpStream, 1, b"payload").unwrap();
    messages[0][4] = FRAMING_VERSION + 1;
    let mut reassembler = Reassembler::new();
    assert_eq!(
        reassembler.push(&messages[0]),
        Err(FrameError::UnsupportedVersion(FRAMING_VERSION + 1))
    );
}

#[test]
fn a_corrupted_payload_byte_fails_the_checksum() {
    let payload = b"the exact tuning of one note".to_vec();
    let mut messages = encode(PayloadKind::UmpStream, 2, &payload).unwrap();
    let last = messages[0].len() - 7;
    messages[0][last] ^= 0x01;
    let mut reassembler = Reassembler::new();
    assert_eq!(
        reassembler.push(&messages[0]),
        Err(FrameError::ChecksumMismatch)
    );
    assert!(!reassembler.in_progress(), "a bad message leaves no residue");
}

#[test]
fn a_corrupted_checksum_byte_fails_the_checksum() {
    let mut messages = encode(PayloadKind::UmpStream, 2, b"abc").unwrap();
    let index = messages[0].len() - 2;
    messages[0][index] ^= 0x01;
    assert_eq!(
        Reassembler::new().push(&messages[0]),
        Err(FrameError::ChecksumMismatch)
    );
}

#[test]
fn an_unknown_payload_kind_is_refused() {
    let mut messages = encode(PayloadKind::UmpStream, 1, b"x").unwrap();
    messages[0][5] = 0x7F;
    assert!(matches!(
        Reassembler::new().push(&messages[0]),
        Err(FrameError::Malformed(_))
    ));
}

#[test]
fn an_inconsistent_chunk_count_is_refused() {
    let mut messages = encode(PayloadKind::UmpStream, 1, b"short").unwrap();
    // Claim four chunks for a payload that needs one. The count field is
    // body[9..11], which is message[10..12] once F0 is counted.
    messages[0][10] = 0;
    messages[0][11] = 4;
    assert!(matches!(
        Reassembler::new().push(&messages[0]),
        Err(FrameError::Malformed(_))
    ));
    let mut zero = encode(PayloadKind::UmpStream, 1, b"short").unwrap();
    zero[0][10] = 0;
    zero[0][11] = 0;
    assert!(matches!(
        Reassembler::new().push(&zero[0]),
        Err(FrameError::Malformed(_))
    ));
}

#[test]
fn a_truncated_frame_is_refused() {
    let messages = encode(PayloadKind::UmpStream, 1, b"payload bytes here").unwrap();
    // Cutting only the trailing F7 is not a truncation: the platform MIDI
    // backends differ on whether they keep it, so the decoder accepts both.
    for cut in 2..messages[0].len().min(20) {
        let short = &messages[0][..messages[0].len() - cut];
        assert!(
            Reassembler::new().push(short).is_err(),
            "a frame cut by {cut} bytes must be refused"
        );
    }
}

#[test]
fn a_payload_above_the_frame_ceiling_is_refused_by_the_encoder() {
    let oversize = vec![0u8; MAX_PAYLOAD + 1];
    assert_eq!(
        encode(PayloadKind::UmpStream, 0, &oversize),
        Err(FrameError::TooLarge)
    );
    assert!(encode(PayloadKind::UmpStream, 0, &vec![0u8; MAX_PAYLOAD]).is_ok());
}

#[test]
fn a_declared_length_above_the_frame_ceiling_is_refused_by_the_decoder() {
    let mut messages = encode(PayloadKind::UmpStream, 1, b"small").unwrap();
    // 21-bit length field, set to one byte past the ceiling.
    let declared = (MAX_PAYLOAD + 1) as u32;
    messages[0][12] = ((declared >> 14) & 0x7F) as u8;
    messages[0][13] = ((declared >> 7) & 0x7F) as u8;
    messages[0][14] = (declared & 0x7F) as u8;
    assert_eq!(
        Reassembler::new().push(&messages[0]),
        Err(FrameError::TooLarge)
    );
}

#[test]
fn a_new_message_abandons_an_incomplete_one_instead_of_mixing_chunks() {
    let first: Vec<u8> = vec![1u8; 500];
    let second: Vec<u8> = vec![2u8; 500];
    let first_messages = encode(PayloadKind::UmpStream, 1, &first).unwrap();
    let second_messages = encode(PayloadKind::UmpStream, 2, &second).unwrap();
    let mut reassembler = Reassembler::new();
    assert_eq!(reassembler.push(&first_messages[0]).unwrap(), None);
    let mut complete = None;
    for message in &second_messages {
        if let Some(result) = reassembler.push(message).unwrap() {
            complete = Some(result);
        }
    }
    let complete = complete.unwrap();
    assert_eq!(complete.message_id, 2);
    assert_eq!(complete.payload, second);
    assert_eq!(reassembler.abandoned, 1);
}

#[test]
fn an_identifier_reused_for_a_different_payload_does_not_merge() {
    let first: Vec<u8> = vec![1u8; 500];
    let second: Vec<u8> = vec![2u8; 300];
    let first_messages = encode(PayloadKind::UmpStream, 7, &first).unwrap();
    let second_messages = encode(PayloadKind::UmpStream, 7, &second).unwrap();
    let mut reassembler = Reassembler::new();
    assert_eq!(reassembler.push(&first_messages[0]).unwrap(), None);
    let mut complete = None;
    for message in &second_messages {
        if let Some(result) = reassembler.push(message).unwrap() {
            complete = Some(result);
        }
    }
    assert_eq!(complete.unwrap().payload, second);
}

#[test]
fn delimiters_may_be_present_or_absent_on_the_decoding_side() {
    let messages = encode(PayloadKind::Control, 4, b"ready").unwrap();
    let with_delimiters = &messages[0];
    let without = &with_delimiters[1..with_delimiters.len() - 1];
    assert_eq!(
        Reassembler::new().push(with_delimiters).unwrap(),
        Reassembler::new().push(without).unwrap()
    );
}

#[test]
fn the_checksum_is_the_standard_reflected_crc32() {
    // The canonical check value for CRC-32/ISO-HDLC.
    assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
    assert_eq!(crc32(b""), 0x0000_0000);
}
