// SPDX-License-Identifier: GPL-3.0-only
use super::*;

#[test]
fn panic_returns_the_c_failure_value() {
    assert!(ffi::<*mut c_char>(|| panic!("arm")).is_null());
    assert_eq!(ffi::<i32>(|| panic!("send")), 0);
    ffi::<()>(|| panic!("close"));
    assert_eq!(ffi(|| 1), 1);
}

#[test]
fn every_length_prefix_obeys_the_command_limit() {
    for length in 0..=u16::MAX {
        let mut reader = CommandReader::new();
        let header = length.to_be_bytes();
        let result = reader.read(&mut &header[..]);
        match usize::from(length) {
            0 => assert!(result.unwrap().is_none()),
            1..=MAX_COMMAND => {
                assert!(
                    matches!(result, Err(LinkError::Io(e)) if e.kind() == io::ErrorKind::UnexpectedEof)
                );
                assert_eq!(reader.used, 2);
            }
            _ => assert!(matches!(result, Err(LinkError::Protocol(_)))),
        }
    }
}

// A nonblocking plaintext source that pauses at the end of each chunk.
struct Chunk<'a>(&'a [u8]);

impl Read for Chunk<'_> {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if self.0.is_empty() {
            return Err(io::ErrorKind::WouldBlock.into());
        }
        self.0.read(out)
    }
}

#[test]
fn every_split_reassembles_one_command_and_leaves_the_next_header() {
    let mut seed = 0x1234_5678u32;
    let mut reader = CommandReader::new();
    for length in 1..=MAX_COMMAND {
        let mut wire = (length as u16).to_be_bytes().to_vec();
        for _ in 0..length {
            seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
            wire.push((seed >> 24) as u8);
        }
        wire.extend([0, 0]);
        for split in 0..length + 2 {
            let (first, rest) = wire.split_at(split);
            assert!(
                matches!(reader.read(&mut Chunk(first)), Err(LinkError::Io(e)) if would_block(&e))
            );
            assert_eq!(reader.used, split);
            let mut rest = Chunk(rest);
            assert_eq!(
                reader.read(&mut rest).unwrap().unwrap(),
                wire[2..length + 2]
            );
            assert_eq!(rest.0, [0, 0]);
            assert!(reader.read(&mut rest).unwrap().is_none());
            assert_eq!(reader.used, 0);
        }
    }
}

#[test]
fn only_a_complete_matching_secret_passes() {
    let secret = [42; SECRET_BYTES];
    for index in 0..SECRET_BYTES {
        assert!(check_secret(&mut &secret[..index], &secret).is_err());
        let mut changed = secret;
        changed[index] ^= 1;
        assert!(check_secret(&mut &changed[..], &secret).is_err());
    }
    check_secret(&mut &secret[..], &secret).unwrap();
}

#[test]
fn pairing_io_refuses_an_expired_attempt() {
    let (_host, mut jammer) = paired_link();
    let mut io = PairingIo {
        socket: &mut jammer.sock,
        deadline: Instant::now(),
    };
    assert_eq!(
        io.read(&mut [0]).unwrap_err().kind(),
        io::ErrorKind::TimedOut
    );
    assert_eq!(io.write(&[0]).unwrap_err().kind(), io::ErrorKind::TimedOut);
}

#[test]
fn dropping_a_paired_stream_reports_a_peer_disconnect() {
    let (mut host, jammer) = paired_link();
    drop(jammer);
    let deadline = Instant::now() + Duration::from_secs(3);
    loop {
        assert!(Instant::now() < deadline);
        let reply = host.poll();
        if reply["state"] == "waiting" {
            thread::yield_now();
            continue;
        }
        assert_eq!(reply["state"], "error");
        assert_eq!(reply["peer_disconnected"], true);
        assert!(host.session.is_none());
        break;
    }
}

#[test]
fn coalesced_commands_are_delivered_in_order_before_a_size_error() {
    let (mut host, mut jammer) = paired_link();
    jammer.write_all(&[0, 1, 7, 0, 0, 0, 1, 9, 1, 1]).unwrap();
    jammer.flush().unwrap();
    let deadline = Instant::now() + Duration::from_secs(3);
    let mut frames = Vec::new();
    loop {
        assert!(Instant::now() < deadline);
        let reply = host.poll();
        match reply["state"].as_str().unwrap() {
            "waiting" => thread::yield_now(),
            "frame" => frames.push(reply["bytes"].clone()),
            "error" => {
                assert!(reply["message"].as_str().unwrap().contains("oversized"));
                assert_eq!(reply["peer_disconnected"], false);
                break;
            }
            _ => panic!("unexpected link state"),
        }
    }
    assert_eq!(frames, [json!([7]), json!([9])]);
    assert!(host.session.is_none());
}

#[test]
fn queued_replies_have_byte_and_frame_limits() {
    let (mut host, _jammer) = paired_link();
    let session = host.session.as_mut().unwrap();
    for _ in 0..MAX_QUEUED_FRAMES {
        session.queue(&[1]).unwrap();
    }
    assert!(session.queue(&[1]).is_err());
    assert_eq!(session.send.len(), MAX_QUEUED_FRAMES);
    session.send.clear();
    for _ in 0..4 {
        session.queue(&[1; MAX_FRAME - 2]).unwrap();
    }
    assert!(session.queue(&[1]).is_err());
    assert_eq!(
        session.send.iter().map(Vec::len).sum::<usize>(),
        MAX_QUEUED_BYTES
    );
}
