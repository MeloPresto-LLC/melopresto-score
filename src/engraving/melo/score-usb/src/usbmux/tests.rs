// SPDX-License-Identifier: GPL-3.0-only
//! The usbmuxd client, exercised against a mock daemon that speaks the real
//! property-list protocol, plus deterministic unit tests for every failure
//! classification that depends on an operating-system error code.

use super::*;
use std::net::TcpListener;
use std::sync::atomic::{AtomicU32, Ordering};
use std::thread::{self, JoinHandle};

// --- Mock daemon --------------------------------------------------------

/// How the mock answers each request. One script per scenario, so a test
/// reads as the failure it is about.
#[derive(Debug, Clone)]
struct Script {
    devices: Vec<MuxDevice>,
    pair_record: PairRecordAnswer,
    connect_result: i64,
    /// Sent after a successful Connect, to prove the control socket really
    /// has become a byte tunnel.
    tunnel_greeting: Vec<u8>,
    /// Notifications a `Listen` watcher should receive, in order.
    notifications: Vec<Plist>,
    /// Replies with a header no client should accept.
    corrupt_header: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum PairRecordAnswer {
    Present,
    Absent,
    ResultError(i64),
}

impl Default for Script {
    fn default() -> Self {
        Self {
            devices: vec![MuxDevice {
                device_id: 4,
                serial_number: "00008110-000A1B2C3D4E5F6G".to_owned(),
                connection_type: "USB".to_owned(),
            }],
            pair_record: PairRecordAnswer::Present,
            connect_result: 0,
            tunnel_greeting: b"tunnel".to_vec(),
            notifications: Vec::new(),
            corrupt_header: false,
        }
    }
}

fn device_plist(device: &MuxDevice) -> Plist {
    Plist::dict([
        ("MessageType", Plist::string("Attached")),
        ("DeviceID", Plist::Integer(i64::from(device.device_id))),
        (
            "Properties",
            Plist::dict([
                ("DeviceID", Plist::Integer(i64::from(device.device_id))),
                ("SerialNumber", Plist::string(device.serial_number.clone())),
                (
                    "ConnectionType",
                    Plist::string(device.connection_type.clone()),
                ),
            ]),
        ),
    ])
}

fn result_plist(number: i64) -> Plist {
    Plist::dict([
        ("MessageType", Plist::string("Result")),
        ("Number", Plist::Integer(number)),
    ])
}

struct MockDaemon {
    address: SocketAddr,
    worker: Option<JoinHandle<()>>,
}

impl MockDaemon {
    fn spawn(script: Script) -> Self {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let address = listener.local_addr().unwrap();
        let worker = thread::spawn(move || serve(&listener, &script));
        Self {
            address,
            worker: Some(worker),
        }
    }

    fn endpoint(&self) -> UsbmuxEndpoint {
        UsbmuxEndpoint::Tcp(self.address)
    }
}

impl Drop for MockDaemon {
    fn drop(&mut self) {
        if let Some(worker) = self.worker.take() {
            // A scenario that never connects would leave the mock blocked in
            // accept, so unblock it before joining. Once connected, the
            // client closing its end is what ends the server loop.
            let _ = TcpStream::connect_timeout(&self.address, Duration::from_millis(250));
            let _ = worker.join();
        }
    }
}

fn write_reply(stream: &mut TcpStream, tag: u32, body: &Plist, corrupt: bool) {
    let xml = body.to_xml();
    let length = HEADER_LEN + xml.len();
    let mut message = Vec::with_capacity(length);
    message.extend_from_slice(&(length as u32).to_le_bytes());
    let version: u32 = if corrupt { 99 } else { PLIST_PROTOCOL_VERSION };
    message.extend_from_slice(&version.to_le_bytes());
    message.extend_from_slice(&PLIST_MESSAGE_TYPE.to_le_bytes());
    message.extend_from_slice(&tag.to_le_bytes());
    message.extend_from_slice(xml.as_bytes());
    let _ = stream.write_all(&message);
    let _ = stream.flush();
}

fn read_request(stream: &mut TcpStream) -> Option<(u32, Plist)> {
    let mut header = [0u8; HEADER_LEN];
    stream.read_exact(&mut header).ok()?;
    let length = u32::from_le_bytes([header[0], header[1], header[2], header[3]]) as usize;
    let tag = u32::from_le_bytes([header[12], header[13], header[14], header[15]]);
    assert_eq!(
        u32::from_le_bytes([header[4], header[5], header[6], header[7]]),
        PLIST_PROTOCOL_VERSION,
        "the client must announce the property-list protocol"
    );
    assert_eq!(
        u32::from_le_bytes([header[8], header[9], header[10], header[11]]),
        PLIST_MESSAGE_TYPE
    );
    let mut body = vec![0u8; length - HEADER_LEN];
    stream.read_exact(&mut body).ok()?;
    let text = String::from_utf8(body).ok()?;
    Some((tag, parse_plist(&text).unwrap()))
}

/// Records the port number the client asked for, so a test can assert the
/// byte order on the wire rather than only the helper that produces it.
static LAST_REQUESTED_PORT: AtomicU32 = AtomicU32::new(u32::MAX);

fn serve(listener: &TcpListener, script: &Script) {
    let Ok((mut stream, _)) = listener.accept() else {
        return;
    };
    stream
        .set_read_timeout(Some(Duration::from_secs(5)))
        .unwrap();
    while let Some((tag, request)) = read_request(&mut stream) {
        let message_type = request
            .get("MessageType")
            .and_then(Plist::as_str)
            .unwrap_or_default()
            .to_owned();
        match message_type.as_str() {
            "ListDevices" => {
                let reply = Plist::dict([(
                    "DeviceList",
                    Plist::Array(script.devices.iter().map(device_plist).collect()),
                )]);
                write_reply(&mut stream, tag, &reply, script.corrupt_header);
            }
            "ReadPairRecord" => {
                let reply = match script.pair_record {
                    PairRecordAnswer::Present => Plist::dict([(
                        "PairRecordData",
                        Plist::Data(b"<plist>a real pair record</plist>".to_vec()),
                    )]),
                    PairRecordAnswer::Absent => Plist::dict([("PairRecordData", Plist::Data(vec![]))]),
                    PairRecordAnswer::ResultError(number) => result_plist(number),
                };
                write_reply(&mut stream, tag, &reply, false);
            }
            "Connect" => {
                LAST_REQUESTED_PORT.store(
                    request
                        .get("PortNumber")
                        .and_then(Plist::as_i64)
                        .unwrap_or(-1) as u32,
                    Ordering::SeqCst,
                );
                write_reply(&mut stream, tag, &result_plist(script.connect_result), false);
                if script.connect_result == 0 {
                    // The control socket is now the tunnel.
                    let _ = stream.write_all(&script.tunnel_greeting);
                    let _ = stream.flush();
                    let mut sink = Vec::new();
                    let _ = stream.read_to_end(&mut sink);
                    return;
                }
            }
            "Listen" => {
                write_reply(&mut stream, tag, &result_plist(0), false);
                for notification in &script.notifications {
                    write_reply(&mut stream, 0, notification, false);
                }
                let mut sink = Vec::new();
                let _ = stream.read_to_end(&mut sink);
                return;
            }
            _ => write_reply(&mut stream, tag, &result_plist(1), false),
        }
    }
}

fn options(endpoint: UsbmuxEndpoint) -> ProbeOptions {
    ProbeOptions {
        endpoint,
        port: 50607,
        timeout: Duration::from_secs(5),
        os: HostOs::MacOs,
        linux_iphone_enabled: false,
    }
}

// --- The happy path -----------------------------------------------------

#[test]
fn a_trusted_cabled_iphone_yields_a_byte_tunnel() {
    let daemon = MockDaemon::spawn(Script::default());
    let outcome = probe(&options(daemon.endpoint()));
    match outcome {
        ProbeOutcome::Connected { mut stream, device } => {
            assert_eq!(device.device_id, 4);
            assert_eq!(device.serial_number, "00008110-000A1B2C3D4E5F6G");
            let mut greeting = [0u8; 6];
            stream.read_exact(&mut greeting).unwrap();
            assert_eq!(&greeting, b"tunnel", "the control socket became the tunnel");
        }
        ProbeOutcome::Failed { code, fault } => {
            panic!("expected a tunnel, got {} ({fault})", code.as_str())
        }
    }
}

#[test]
fn the_connect_port_travels_in_network_byte_order() {
    // 50607 = 0xC5AF; on the wire usbmuxd expects 0xAFC5 = 45013.
    assert_eq!(network_byte_order_port(0xC5AF), 0xC5AFu16.to_be());
    if cfg!(target_endian = "little") {
        assert_eq!(network_byte_order_port(0xC5AF), 0xAFC5);
        assert_eq!(network_byte_order_port(27015), 0x8769_u16);
    }
    let daemon = MockDaemon::spawn(Script::default());
    LAST_REQUESTED_PORT.store(u32::MAX, Ordering::SeqCst);
    let outcome = probe(&options(daemon.endpoint()));
    assert!(matches!(outcome, ProbeOutcome::Connected { .. }));
    assert_eq!(
        LAST_REQUESTED_PORT.load(Ordering::SeqCst),
        u32::from(network_byte_order_port(50607)),
        "the port must be byte-swapped exactly as htons would"
    );
}

#[test]
fn listing_devices_separates_a_cable_from_a_wifi_sync_pairing() {
    let mut script = Script::default();
    script.devices = vec![
        MuxDevice {
            device_id: 9,
            serial_number: "network-device".to_owned(),
            connection_type: "Network".to_owned(),
        },
        MuxDevice {
            device_id: 11,
            serial_number: "cabled-device".to_owned(),
            connection_type: "USB".to_owned(),
        },
    ];
    let daemon = MockDaemon::spawn(script);
    let mut session = Usbmux::connect(&daemon.endpoint(), Duration::from_secs(5)).unwrap();
    let devices = session.list_devices().unwrap();
    assert_eq!(devices.len(), 2);
    assert!(!devices[0].is_usb(), "a Wi-Fi sync pairing is not a cable");
    assert!(devices[1].is_usb());
    let usb: Vec<&MuxDevice> = devices.iter().filter(|device| device.is_usb()).collect();
    assert_eq!(usb.len(), 1);
    assert_eq!(usb[0].device_id, 11);
}

// --- Failure classification against the live mock -----------------------

#[test]
fn no_attached_device_is_reported_as_no_cable() {
    let script = Script {
        devices: Vec::new(),
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let ProbeOutcome::Failed { code, fault } = probe(&options(daemon.endpoint())) else {
        panic!("expected a failure");
    };
    assert_eq!(fault, UsbmuxFault::NoDevice);
    assert_eq!(code, DiagnosticCode::UsbmuxCableNotDetected);
}

#[test]
fn a_wifi_only_pairing_is_not_a_cable_either() {
    let script = Script {
        devices: vec![MuxDevice {
            device_id: 3,
            serial_number: "network-only".to_owned(),
            connection_type: "Network".to_owned(),
        }],
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let ProbeOutcome::Failed { code, .. } = probe(&options(daemon.endpoint())) else {
        panic!("expected a failure");
    };
    assert_eq!(code, DiagnosticCode::UsbmuxCableNotDetected);
}

#[test]
fn a_device_without_a_pairing_record_is_reported_as_not_trusted() {
    for answer in [
        PairRecordAnswer::Absent,
        PairRecordAnswer::ResultError(2),
    ] {
        let script = Script {
            pair_record: answer,
            ..Script::default()
        };
        let daemon = MockDaemon::spawn(script);
        let ProbeOutcome::Failed { code, fault } = probe(&options(daemon.endpoint())) else {
            panic!("expected a failure for {answer:?}");
        };
        assert_eq!(fault, UsbmuxFault::DeviceNotTrusted);
        assert_eq!(code, DiagnosticCode::UsbmuxDeviceNotTrusted);
    }
}

#[test]
fn a_refused_port_is_reported_as_jammer_not_listening() {
    let script = Script {
        connect_result: 3,
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let ProbeOutcome::Failed { code, fault } = probe(&options(daemon.endpoint())) else {
        panic!("expected a failure");
    };
    assert_eq!(fault, UsbmuxFault::PortRefused);
    assert_eq!(code, DiagnosticCode::UsbmuxJammerNotListening);
}

#[test]
fn a_refused_protocol_version_is_reported_as_such() {
    let script = Script {
        connect_result: 6,
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let ProbeOutcome::Failed { code, fault } = probe(&options(daemon.endpoint())) else {
        panic!("expected a failure");
    };
    assert_eq!(fault, UsbmuxFault::BadVersion);
    assert_eq!(code, DiagnosticCode::UsbmuxProtocolVersionRefused);
}

#[test]
fn a_reply_with_an_unknown_header_is_refused_rather_than_guessed() {
    let script = Script {
        corrupt_header: true,
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let mut session = Usbmux::connect(&daemon.endpoint(), Duration::from_secs(5)).unwrap();
    assert!(matches!(
        session.list_devices(),
        Err(UsbmuxFault::Protocol(_))
    ));
}

#[test]
fn nothing_listening_on_the_windows_loopback_port_names_the_apple_devices_app() {
    // Bind and immediately drop, so the port is closed and the address is
    // one nothing is listening on.
    let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let address = listener.local_addr().unwrap();
    drop(listener);
    let mut probe_options = options(UsbmuxEndpoint::Tcp(address));
    probe_options.os = HostOs::Windows;
    probe_options.timeout = Duration::from_millis(500);
    let ProbeOutcome::Failed { code, fault } = probe(&probe_options) else {
        panic!("expected a failure");
    };
    assert_eq!(fault, UsbmuxFault::WindowsAppleDevicesMissing);
    assert_eq!(code, DiagnosticCode::UsbmuxWindowsAppleDevicesMissing);
}

// --- The device watcher -------------------------------------------------

#[test]
fn the_watcher_reports_attach_detach_and_trust() {
    let script = Script {
        notifications: vec![
            device_plist(&MuxDevice {
                device_id: 4,
                serial_number: "00008110-000A1B2C3D4E5F6G".to_owned(),
                connection_type: "USB".to_owned(),
            }),
            Plist::dict([
                ("MessageType", Plist::string("Paired")),
                ("DeviceID", Plist::Integer(4)),
            ]),
            Plist::dict([
                ("MessageType", Plist::string("Detached")),
                ("DeviceID", Plist::Integer(4)),
            ]),
        ],
        ..Script::default()
    };
    let daemon = MockDaemon::spawn(script);
    let session = Usbmux::connect(&daemon.endpoint(), Duration::from_secs(5)).unwrap();
    let mut watcher = session.listen().unwrap();
    let mut events = Vec::new();
    while events.len() < 3 {
        match watcher.next_event(Duration::from_secs(5)).unwrap() {
            Some(event) => events.push(event),
            None => panic!("the watcher timed out before the scripted notifications arrived"),
        }
    }
    assert!(matches!(&events[0], DeviceEvent::Attached(device) if device.device_id == 4));
    assert_eq!(events[1], DeviceEvent::Paired(4));
    assert_eq!(events[2], DeviceEvent::Detached(4));
}

#[test]
fn a_quiet_watcher_reports_nothing_rather_than_an_error() {
    let daemon = MockDaemon::spawn(Script {
        notifications: Vec::new(),
        ..Script::default()
    });
    let session = Usbmux::connect(&daemon.endpoint(), Duration::from_secs(5)).unwrap();
    let mut watcher = session.listen().unwrap();
    assert_eq!(watcher.next_event(Duration::from_millis(150)).unwrap(), None);
}

// --- Operating-system error classification ------------------------------

fn tcp_endpoint() -> UsbmuxEndpoint {
    UsbmuxEndpoint::Tcp(SocketAddr::from(([127, 0, 0, 1], USBMUXD_WINDOWS_PORT)))
}

#[test]
fn a_permission_error_is_a_sandbox_denial_on_every_endpoint() {
    let denied = io::Error::from(io::ErrorKind::PermissionDenied);
    assert_eq!(
        UsbmuxFault::from_io(&denied, &tcp_endpoint()),
        UsbmuxFault::SandboxDenied
    );
    assert_eq!(
        UsbmuxFault::SandboxDenied.diagnostic(HostOs::Linux),
        DiagnosticCode::UsbmuxLinuxSandboxBlocked,
        "a Snap or Flatpak denial names the sandbox and /var/run/usbmuxd"
    );
    assert_eq!(
        UsbmuxFault::SandboxDenied.diagnostic(HostOs::MacOs),
        DiagnosticCode::UsbmuxSandboxBlocked
    );
}

#[cfg(unix)]
#[test]
fn a_missing_unix_socket_is_a_missing_service_not_a_refused_connection() {
    let missing = UsbmuxEndpoint::UnixSocket(
        std::env::temp_dir().join(format!("melo-score-no-usbmuxd-{}", std::process::id())),
    );
    let fault = Usbmux::connect(&missing, Duration::from_millis(250)).unwrap_err();
    assert_eq!(fault, UsbmuxFault::DaemonSocketMissing);
    assert_eq!(
        fault.diagnostic(HostOs::Linux),
        DiagnosticCode::UsbmuxLinuxServiceNotRunning
    );
    assert_eq!(
        fault.diagnostic(HostOs::MacOs),
        DiagnosticCode::UsbmuxDaemonNotReachable
    );
}

#[cfg(unix)]
#[test]
fn the_unix_socket_path_is_the_one_both_macos_and_linux_expose() {
    assert_eq!(USBMUXD_SOCKET_PATH, "/var/run/usbmuxd");
    match default_endpoint() {
        UsbmuxEndpoint::UnixSocket(path) => {
            assert_eq!(path, Path::new(USBMUXD_SOCKET_PATH));
        }
        UsbmuxEndpoint::Tcp(_) => panic!("macOS and Linux use the Unix domain socket"),
    }
}

#[cfg(windows)]
#[test]
fn windows_uses_the_apple_mobile_device_service_loopback_port() {
    assert_eq!(USBMUXD_WINDOWS_PORT, 27015);
    match default_endpoint() {
        UsbmuxEndpoint::Tcp(address) => {
            assert!(address.ip().is_loopback());
            assert_eq!(address.port(), USBMUXD_WINDOWS_PORT);
        }
    }
}

/// The complete Unix domain socket path, exercised end to end on the two
/// operating systems that use it.
#[cfg(unix)]
#[test]
fn the_client_speaks_the_same_protocol_over_a_unix_domain_socket() {
    use std::os::unix::net::UnixListener;

    let path = std::env::temp_dir().join(format!(
        "melo-score-usbmuxd-mock-{}-{}",
        std::process::id(),
        line!()
    ));
    // A stale socket from an interrupted run would make bind fail; remove
    // only this test's own path.
    let _ = std::fs::remove_file(&path);
    let listener = UnixListener::bind(&path).unwrap();
    let worker = thread::spawn(move || {
        let Ok((mut stream, _)) = listener.accept() else {
            return;
        };
        stream
            .set_read_timeout(Some(Duration::from_secs(5)))
            .unwrap();
        let mut header = [0u8; HEADER_LEN];
        if stream.read_exact(&mut header).is_err() {
            return;
        }
        let length = u32::from_le_bytes([header[0], header[1], header[2], header[3]]) as usize;
        let tag = u32::from_le_bytes([header[12], header[13], header[14], header[15]]);
        let mut body = vec![0u8; length - HEADER_LEN];
        let _ = stream.read_exact(&mut body);
        let reply = Plist::dict([(
            "DeviceList",
            Plist::Array(vec![device_plist(&MuxDevice {
                device_id: 7,
                serial_number: "unix-socket-device".to_owned(),
                connection_type: "USB".to_owned(),
            })]),
        )]);
        let xml = reply.to_xml();
        let total = HEADER_LEN + xml.len();
        let mut message = Vec::new();
        message.extend_from_slice(&(total as u32).to_le_bytes());
        message.extend_from_slice(&PLIST_PROTOCOL_VERSION.to_le_bytes());
        message.extend_from_slice(&PLIST_MESSAGE_TYPE.to_le_bytes());
        message.extend_from_slice(&tag.to_le_bytes());
        message.extend_from_slice(xml.as_bytes());
        let _ = stream.write_all(&message);
        let _ = stream.flush();
        let mut sink = Vec::new();
        let _ = stream.read_to_end(&mut sink);
    });

    let endpoint = UsbmuxEndpoint::UnixSocket(path.clone());
    let mut session = Usbmux::connect(&endpoint, Duration::from_secs(5)).unwrap();
    let devices = session.list_devices().unwrap();
    assert_eq!(devices.len(), 1);
    assert_eq!(devices[0].serial_number, "unix-socket-device");
    drop(session);
    let _ = worker.join();
    let _ = std::fs::remove_file(&path);
}

// --- Policy -------------------------------------------------------------

#[test]
fn iphone_over_usb_on_linux_says_so_plainly_when_explicitly_disabled() {
    // No mock daemon: the gate answers before any socket is opened, which is
    // itself part of what this test asserts.
    let mut probe_options = options(UsbmuxEndpoint::Tcp(SocketAddr::from((
        [127, 0, 0, 1],
        1,
    ))));
    probe_options.os = HostOs::Linux;
    probe_options.linux_iphone_enabled = false;
    let ProbeOutcome::Failed { code, .. } = probe(&probe_options) else {
        panic!("expected the not-supported-yet answer");
    };
    assert_eq!(code, DiagnosticCode::UsbmuxLinuxIphoneNotSupportedYet);
}

#[test]
fn the_linux_client_works_when_it_is_enabled() {
    let daemon = MockDaemon::spawn(Script::default());
    let mut probe_options = options(daemon.endpoint());
    probe_options.os = HostOs::Linux;
    probe_options.linux_iphone_enabled = true;
    assert!(
        matches!(probe(&probe_options), ProbeOutcome::Connected { .. }),
        "the Linux path is implemented and connects when enabled"
    );
}

#[test]
fn the_defaults_pick_this_operating_systems_endpoint_and_a_bounded_timeout() {
    let defaults = ProbeOptions::default();
    assert_eq!(defaults.endpoint, default_endpoint());
    assert_eq!(defaults.os, HostOs::current());
    assert!(defaults.timeout <= Duration::from_secs(5));
    assert!(defaults.linux_iphone_enabled);
}
