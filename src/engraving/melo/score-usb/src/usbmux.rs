// SPDX-License-Identifier: GPL-3.0-only
//! A usbmuxd client: the Score side of the iPhone USB tunnel.
//!
//! MeloPresto Jammer on an iPhone listens on `127.0.0.1:<port>` inside the
//! phone — an ordinary loopback socket, no private interface. Score reaches
//! that port over the USB cable through the operating system's usbmuxd
//! service and then speaks the *unchanged* shipping protocol over it: the
//! same TLS 1.3 session, the same pinned certificate and pairing secret, the
//! same MIDI-CI/UMP/SysEx8 payload the Wi-Fi link carries. Only how the
//! socket is obtained changes.
//!
//! Where the service lives differs per operating system:
//!
//! | OS | Endpoint | Provided by |
//! |---|---|---|
//! | macOS | `/var/run/usbmuxd` | built in |
//! | Linux | `/var/run/usbmuxd` | the distribution's `usbmuxd` package |
//! | Windows | `127.0.0.1:27015` | the Apple Mobile Device Service, installed by the Microsoft Store "Apple Devices" app |
//!
//! Every way this can fail is classified into a named diagnostic rather than
//! a generic error, because the user has to be told which of those three
//! rows went wrong.

use crate::diagnostics::{DiagnosticCode, HostOs};
use crate::plist::{parse as parse_plist, Plist};
use std::io::{self, Read, Write};
use std::net::{SocketAddr, TcpStream};
#[cfg(unix)]
use std::path::{Path, PathBuf};
use std::time::Duration;

#[cfg(unix)]
use std::os::unix::net::UnixStream;

/// The Unix domain socket macOS and Linux expose usbmuxd on.
pub const USBMUXD_SOCKET_PATH: &str = "/var/run/usbmuxd";
/// The loopback port the Apple Mobile Device Service listens on under
/// Windows. Nothing listens here on a machine that has never had the
/// Microsoft Store "Apple Devices" app (or iTunes) installed, which is
/// exactly the condition the Windows diagnostic reports.
pub const USBMUXD_WINDOWS_PORT: u16 = 27015;

/// Header version 1 selects usbmuxd's property-list protocol.
const PLIST_PROTOCOL_VERSION: u32 = 1;
/// Message type 8 is "the body is a property list".
const PLIST_MESSAGE_TYPE: u32 = 8;
const HEADER_LEN: usize = 16;
/// A reply is a small property list. Anything larger is a protocol fault,
/// not a reply this client should try to buffer.
const MAX_REPLY: usize = 1 << 20;

/// Identifies Score to usbmuxd. The daemon logs it and some builds reject a
/// client that sends none.
const CLIENT_VERSION: &str = "MeloPresto Score usbmuxd client 1.0";
const PROGRAM_NAME: &str = "MeloPresto Score";
/// `libusbmuxd` sends 3; the daemon uses it to decide whether it may send
/// the newer `Paired` device notification.
const LIBUSBMUXD_VERSION: i64 = 3;

/// usbmuxd's own result codes, as returned in a `Result` message.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MuxResult {
    Ok,
    BadCommand,
    BadDevice,
    ConnectionRefused,
    BadVersion,
    Unknown(i64),
}

impl MuxResult {
    fn from_number(number: i64) -> Self {
        match number {
            0 => Self::Ok,
            1 => Self::BadCommand,
            2 => Self::BadDevice,
            3 => Self::ConnectionRefused,
            6 => Self::BadVersion,
            other => Self::Unknown(other),
        }
    }
}

/// Everything that can go wrong between Score and an iPhone over USB, named
/// precisely enough to choose the right sentence for the user.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum UsbmuxFault {
    /// No socket at `/var/run/usbmuxd`: the service is not installed or not
    /// running on this macOS or Linux machine.
    DaemonSocketMissing,
    /// Nothing is listening on `127.0.0.1:27015`: the Apple Mobile Device
    /// Service is absent, which means the "Apple Devices" app is not
    /// installed on this Windows machine.
    WindowsAppleDevicesMissing,
    /// The socket exists but this process may not open it — a sandbox
    /// (Flatpak, Snap, or an App Sandbox build) or a file mode refused it.
    SandboxDenied,
    /// The service answered but reported no attached device.
    NoDevice,
    /// A device is attached but has no pairing record: the user has not
    /// tapped Trust on the phone yet.
    DeviceNotTrusted,
    /// The device is attached and trusted, but nothing is listening on the
    /// requested port inside the phone — Jammer is not in USB mode.
    PortRefused,
    /// The service refused this client's protocol version.
    BadVersion,
    /// The service answered with something this client does not understand.
    Protocol(String),
    /// Any other operating-system level failure, kept verbatim for the log.
    Io(String),
}

impl UsbmuxFault {
    fn from_io(error: &io::Error, endpoint: &UsbmuxEndpoint) -> Self {
        match error.kind() {
            io::ErrorKind::NotFound => match endpoint {
                UsbmuxEndpoint::Tcp(_) => Self::WindowsAppleDevicesMissing,
                #[cfg(unix)]
                UsbmuxEndpoint::UnixSocket(_) => Self::DaemonSocketMissing,
            },
            io::ErrorKind::PermissionDenied => Self::SandboxDenied,
            io::ErrorKind::ConnectionRefused => match endpoint {
                UsbmuxEndpoint::Tcp(_) => Self::WindowsAppleDevicesMissing,
                #[cfg(unix)]
                UsbmuxEndpoint::UnixSocket(_) => Self::DaemonSocketMissing,
            },
            _ => Self::Io(error.to_string()),
        }
    }

    /// The sentence Score shows for this fault on this operating system.
    pub fn diagnostic(&self, os: HostOs) -> DiagnosticCode {
        match self {
            Self::DaemonSocketMissing => match os {
                HostOs::Linux => DiagnosticCode::UsbmuxLinuxServiceNotRunning,
                _ => DiagnosticCode::UsbmuxDaemonNotReachable,
            },
            Self::WindowsAppleDevicesMissing => match os {
                HostOs::Windows => DiagnosticCode::UsbmuxWindowsAppleDevicesMissing,
                _ => DiagnosticCode::UsbmuxDaemonNotReachable,
            },
            Self::SandboxDenied => match os {
                HostOs::Linux => DiagnosticCode::UsbmuxLinuxSandboxBlocked,
                _ => DiagnosticCode::UsbmuxSandboxBlocked,
            },
            // usbmuxd cannot tell a charge-only cable from no cable: a cable
            // with no data lines enumerates no device at all. Score reports
            // the honest superset here; the charge-only sentence is reserved
            // for the Jammer side, which can see that the phone is charging.
            Self::NoDevice => DiagnosticCode::UsbmuxCableNotDetected,
            Self::DeviceNotTrusted => DiagnosticCode::UsbmuxDeviceNotTrusted,
            Self::PortRefused => DiagnosticCode::UsbmuxJammerNotListening,
            Self::BadVersion => DiagnosticCode::UsbmuxProtocolVersionRefused,
            Self::Protocol(_) | Self::Io(_) => DiagnosticCode::UsbmuxDaemonNotReachable,
        }
    }
}

impl std::fmt::Display for UsbmuxFault {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::DaemonSocketMissing => write!(f, "no usbmuxd socket at {USBMUXD_SOCKET_PATH}"),
            Self::WindowsAppleDevicesMissing => write!(
                f,
                "nothing is listening on 127.0.0.1:{USBMUXD_WINDOWS_PORT}"
            ),
            Self::SandboxDenied => f.write_str("the sandbox refused the usbmuxd socket"),
            Self::NoDevice => f.write_str("usbmuxd reports no attached device"),
            Self::DeviceNotTrusted => f.write_str("the device has no pairing record"),
            Self::PortRefused => f.write_str("the device refused the requested port"),
            Self::BadVersion => f.write_str("usbmuxd refused this protocol version"),
            Self::Protocol(message) => write!(f, "usbmuxd protocol: {message}"),
            Self::Io(message) => write!(f, "usbmuxd socket: {message}"),
        }
    }
}

/// Where this operating system exposes usbmuxd.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum UsbmuxEndpoint {
    #[cfg(unix)]
    UnixSocket(PathBuf),
    Tcp(SocketAddr),
}

/// The endpoint for the operating system Score is running on: a Unix domain
/// socket on macOS and Linux, loopback TCP on Windows.
pub fn default_endpoint() -> UsbmuxEndpoint {
    #[cfg(windows)]
    {
        UsbmuxEndpoint::Tcp(SocketAddr::from(([127, 0, 0, 1], USBMUXD_WINDOWS_PORT)))
    }
    #[cfg(not(windows))]
    {
        UsbmuxEndpoint::UnixSocket(PathBuf::from(USBMUXD_SOCKET_PATH))
    }
}

/// Either kind of connected socket, so the protocol code is written once.
#[derive(Debug)]
pub enum MuxStream {
    #[cfg(unix)]
    Unix(UnixStream),
    Tcp(TcpStream),
}

impl MuxStream {
    /// Clears both timeouts, so the TLS endpoint that adopts the tunnel
    /// starts from a socket with its own policy rather than this client's.
    fn clear_timeouts(&self) -> io::Result<()> {
        match self {
            #[cfg(unix)]
            Self::Unix(stream) => {
                stream.set_read_timeout(None)?;
                stream.set_write_timeout(None)
            }
            Self::Tcp(stream) => {
                stream.set_read_timeout(None)?;
                stream.set_write_timeout(None)
            }
        }
    }

    fn set_timeouts(&self, timeout: Duration) -> io::Result<()> {
        match self {
            #[cfg(unix)]
            Self::Unix(stream) => {
                stream.set_read_timeout(Some(timeout))?;
                stream.set_write_timeout(Some(timeout))
            }
            Self::Tcp(stream) => {
                stream.set_read_timeout(Some(timeout))?;
                stream.set_write_timeout(Some(timeout))
            }
        }
    }

    /// True when the tunnel is backed by a Unix domain socket (`/var/run/usbmuxd`),
    /// false when it is backed by a TCP socket (`127.0.0.1:27015` on Windows or a
    /// TCP mock endpoint). Callers pass this alongside the raw handle so the TLS
    /// endpoint knows which socket type to adopt and whether `TCP_NODELAY` applies.
    pub fn is_unix(&self) -> bool {
        match self {
            #[cfg(unix)]
            Self::Unix(_) => true,
            Self::Tcp(_) => false,
        }
    }

    /// Hands the connected tunnel to the TLS endpoint, which adopts it as a
    /// plain socket. On Unix this is the file descriptor; on Windows it is
    /// the socket handle. Ownership transfers to the caller, which is why
    /// this consumes the stream.
    #[cfg(unix)]
    pub fn into_raw_handle(self) -> i64 {
        use std::os::unix::io::IntoRawFd;
        match self {
            Self::Unix(stream) => i64::from(stream.into_raw_fd()),
            Self::Tcp(stream) => i64::from(stream.into_raw_fd()),
        }
    }

    #[cfg(windows)]
    pub fn into_raw_handle(self) -> i64 {
        use std::os::windows::io::IntoRawSocket;
        match self {
            Self::Tcp(stream) => stream.into_raw_socket() as i64,
        }
    }
}

impl Read for MuxStream {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        match self {
            #[cfg(unix)]
            Self::Unix(stream) => stream.read(buffer),
            Self::Tcp(stream) => stream.read(buffer),
        }
    }
}

impl Write for MuxStream {
    fn write(&mut self, buffer: &[u8]) -> io::Result<usize> {
        match self {
            #[cfg(unix)]
            Self::Unix(stream) => stream.write(buffer),
            Self::Tcp(stream) => stream.write(buffer),
        }
    }

    fn flush(&mut self) -> io::Result<()> {
        match self {
            #[cfg(unix)]
            Self::Unix(stream) => stream.flush(),
            Self::Tcp(stream) => stream.flush(),
        }
    }
}

/// One device usbmuxd knows about.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MuxDevice {
    pub device_id: u32,
    pub serial_number: String,
    /// "USB" or "Network". Only a USB attachment is a cable.
    pub connection_type: String,
}

impl MuxDevice {
    pub fn is_usb(&self) -> bool {
        // An iPhone paired over Wi-Fi sync also appears here, as "Network".
        // That is not a cable and must never satisfy a USB selection.
        self.connection_type.eq_ignore_ascii_case("USB")
    }
}

/// What a device watcher saw.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DeviceEvent {
    Attached(MuxDevice),
    Detached(u32),
    /// The user tapped Trust while Score was watching.
    Paired(u32),
}

/// Converts a port to the byte order usbmuxd expects in `PortNumber`.
///
/// `libusbmuxd` writes `htons(port)` into the property list and the daemon
/// reads it back with `ntohs`. Both run on the same machine, so reproducing
/// `htons` exactly — a byte swap on a little-endian host, the identity on a
/// big-endian one — is the portable formulation, and `u16::to_be` is
/// precisely that.
pub fn network_byte_order_port(port: u16) -> u16 {
    port.to_be()
}

/// A connected, authenticated-by-nothing control session with usbmuxd.
#[derive(Debug)]
pub struct Usbmux {
    stream: MuxStream,
    endpoint: UsbmuxEndpoint,
    tag: u32,
}

impl Usbmux {
    /// Opens the control session. Every failure here is a packaging or setup
    /// condition the user must be told about by name.
    pub fn connect(endpoint: &UsbmuxEndpoint, timeout: Duration) -> Result<Self, UsbmuxFault> {
        let stream = match endpoint {
            #[cfg(unix)]
            UsbmuxEndpoint::UnixSocket(path) => {
                // A missing socket is reported as missing rather than as a
                // connect failure, so macOS and Linux get their own sentence.
                if !socket_exists(path) {
                    return Err(UsbmuxFault::DaemonSocketMissing);
                }
                MuxStream::Unix(
                    UnixStream::connect(path)
                        .map_err(|error| UsbmuxFault::from_io(&error, endpoint))?,
                )
            }
            UsbmuxEndpoint::Tcp(address) => MuxStream::Tcp(
                TcpStream::connect_timeout(address, timeout)
                    .map_err(|error| UsbmuxFault::from_io(&error, endpoint))?,
            ),
        };
        stream
            .set_timeouts(timeout)
            .map_err(|error| UsbmuxFault::Io(error.to_string()))?;
        Ok(Self {
            stream,
            endpoint: endpoint.clone(),
            tag: 1,
        })
    }

    fn next_tag(&mut self) -> u32 {
        let tag = self.tag;
        self.tag = self.tag.wrapping_add(1).max(1);
        tag
    }

    fn write_message(&mut self, tag: u32, body: &Plist) -> Result<(), UsbmuxFault> {
        let xml = body.to_xml();
        let length = HEADER_LEN + xml.len();
        let mut message = Vec::with_capacity(length);
        message.extend_from_slice(&(length as u32).to_le_bytes());
        message.extend_from_slice(&PLIST_PROTOCOL_VERSION.to_le_bytes());
        message.extend_from_slice(&PLIST_MESSAGE_TYPE.to_le_bytes());
        message.extend_from_slice(&tag.to_le_bytes());
        message.extend_from_slice(xml.as_bytes());
        self.stream
            .write_all(&message)
            .and_then(|()| self.stream.flush())
            .map_err(|error| UsbmuxFault::from_io(&error, &self.endpoint))
    }

    fn read_message(&mut self) -> Result<(u32, Plist), UsbmuxFault> {
        let mut header = [0u8; HEADER_LEN];
        self.stream
            .read_exact(&mut header)
            .map_err(|error| UsbmuxFault::from_io(&error, &self.endpoint))?;
        let length = u32::from_le_bytes([header[0], header[1], header[2], header[3]]) as usize;
        let version = u32::from_le_bytes([header[4], header[5], header[6], header[7]]);
        let message = u32::from_le_bytes([header[8], header[9], header[10], header[11]]);
        let tag = u32::from_le_bytes([header[12], header[13], header[14], header[15]]);
        if version != PLIST_PROTOCOL_VERSION || message != PLIST_MESSAGE_TYPE {
            return Err(UsbmuxFault::Protocol(format!(
                "unexpected header version {version} and message type {message}"
            )));
        }
        if length < HEADER_LEN || length > MAX_REPLY {
            return Err(UsbmuxFault::Protocol(format!("reply length {length}")));
        }
        let mut body = vec![0u8; length - HEADER_LEN];
        self.stream
            .read_exact(&mut body)
            .map_err(|error| UsbmuxFault::from_io(&error, &self.endpoint))?;
        let text = String::from_utf8(body)
            .map_err(|_| UsbmuxFault::Protocol("reply is not UTF-8".into()))?;
        let plist = parse_plist(&text).map_err(UsbmuxFault::Protocol)?;
        Ok((tag, plist))
    }

    /// Sends a request and reads the reply with the matching tag, skipping
    /// any asynchronous notification that arrives in between.
    fn request(&mut self, body: Plist) -> Result<Plist, UsbmuxFault> {
        let tag = self.next_tag();
        self.write_message(tag, &body)?;
        for _ in 0..8 {
            let (reply_tag, reply) = self.read_message()?;
            if reply_tag == tag || reply_tag == 0 {
                return Ok(reply);
            }
        }
        Err(UsbmuxFault::Protocol(
            "usbmuxd never answered the request tag".into(),
        ))
    }

    fn base_request(message_type: &'static str) -> Vec<(&'static str, Plist)> {
        vec![
            ("MessageType", Plist::string(message_type)),
            ("ClientVersionString", Plist::string(CLIENT_VERSION)),
            ("ProgName", Plist::string(PROGRAM_NAME)),
            ("kLibUSBMuxVersion", Plist::Integer(LIBUSBMUXD_VERSION)),
        ]
    }

    /// Every device usbmuxd currently knows about, cabled or not.
    pub fn list_devices(&mut self) -> Result<Vec<MuxDevice>, UsbmuxFault> {
        let reply = self.request(Plist::dict(Self::base_request("ListDevices")))?;
        if let Some(fault) = result_fault(&reply) {
            return Err(fault);
        }
        let Some(list) = reply.get("DeviceList").and_then(Plist::as_array) else {
            return Err(UsbmuxFault::Protocol(
                "ListDevices reply carries no DeviceList".into(),
            ));
        };
        Ok(list.iter().filter_map(parse_device).collect())
    }

    /// True when the phone has a pairing record on this computer, which is
    /// what "the user tapped Trust" means to usbmuxd. A device with no
    /// record is attached but unusable, and that is a different sentence
    /// from "no cable".
    pub fn has_pair_record(&mut self, serial_number: &str) -> Result<bool, UsbmuxFault> {
        let mut entries = Self::base_request("ReadPairRecord");
        entries.push(("PairRecordID", Plist::string(serial_number)));
        let reply = self.request(Plist::dict(entries))?;
        // usbmuxd answers an unknown record with a non-zero result rather
        // than an empty record, so both shapes mean "not trusted yet".
        match reply.get("Number").and_then(Plist::as_i64).map(MuxResult::from_number) {
            Some(MuxResult::BadVersion) => return Err(UsbmuxFault::BadVersion),
            Some(MuxResult::Ok) | None => {}
            Some(_) => return Ok(false),
        }
        Ok(reply
            .get("PairRecordData")
            .and_then(Plist::as_data)
            .is_some_and(|data| !data.is_empty()))
    }

    /// Opens the tunnel to a port inside the device. On success the control
    /// socket *becomes* the tunnel, which is why this consumes the session.
    pub fn connect_device(mut self, device_id: u32, port: u16) -> Result<MuxStream, UsbmuxFault> {
        let mut entries = Self::base_request("Connect");
        entries.push(("DeviceID", Plist::Integer(i64::from(device_id))));
        entries.push((
            "PortNumber",
            Plist::Integer(i64::from(network_byte_order_port(port))),
        ));
        let reply = self.request(Plist::dict(entries))?;
        if let Some(fault) = result_fault(&reply) {
            return Err(fault);
        }
        // The tunnel inherits no timeout: the TLS endpoint above sets its own.
        self.stream
            .clear_timeouts()
            .map_err(|error| UsbmuxFault::Io(error.to_string()))?;
        Ok(self.stream)
    }

    /// Turns the control session into an attach/detach watcher. usbmuxd
    /// pushes notifications on this socket until it is closed.
    pub fn listen(mut self) -> Result<Watcher, UsbmuxFault> {
        let reply = self.request(Plist::dict(Self::base_request("Listen")))?;
        if let Some(fault) = result_fault(&reply) {
            return Err(fault);
        }
        Ok(Watcher {
            session: self,
        })
    }
}

/// Pushes device attach and detach notifications as they happen, so a cable
/// drop is noticed immediately rather than on the next poll.
#[derive(Debug)]
pub struct Watcher {
    session: Usbmux,
}

impl Watcher {
    /// Waits up to `timeout` for the next notification. `Ok(None)` means the
    /// wait elapsed with nothing happening, which is the normal quiet case.
    pub fn next_event(&mut self, timeout: Duration) -> Result<Option<DeviceEvent>, UsbmuxFault> {
        self.session
            .stream
            .set_timeouts(timeout)
            .map_err(|error| UsbmuxFault::Io(error.to_string()))?;
        match self.session.read_message() {
            Ok((_, message)) => Ok(parse_event(&message)),
            Err(UsbmuxFault::Io(message))
                if message.contains("timed out")
                    || message.contains("Resource temporarily unavailable")
                    || message.contains("would block") =>
            {
                Ok(None)
            }
            Err(fault) => Err(fault),
        }
    }
}

fn parse_event(message: &Plist) -> Option<DeviceEvent> {
    match message.get("MessageType").and_then(Plist::as_str)? {
        "Attached" => parse_device(message).map(DeviceEvent::Attached),
        "Detached" => message
            .get("DeviceID")
            .and_then(Plist::as_i64)
            .map(|id| DeviceEvent::Detached(id as u32)),
        "Paired" => message
            .get("DeviceID")
            .and_then(Plist::as_i64)
            .map(|id| DeviceEvent::Paired(id as u32)),
        _ => None,
    }
}

fn parse_device(entry: &Plist) -> Option<MuxDevice> {
    let device_id = entry.get("DeviceID").and_then(Plist::as_i64)? as u32;
    let properties = entry.get("Properties");
    let serial_number = properties
        .and_then(|properties| properties.get("SerialNumber"))
        .and_then(Plist::as_str)
        .unwrap_or_default()
        .to_owned();
    let connection_type = properties
        .and_then(|properties| properties.get("ConnectionType"))
        .and_then(Plist::as_str)
        .unwrap_or("USB")
        .to_owned();
    Some(MuxDevice {
        device_id,
        serial_number,
        connection_type,
    })
}

fn result_fault(reply: &Plist) -> Option<UsbmuxFault> {
    if reply.get("MessageType").and_then(Plist::as_str) != Some("Result") {
        return None;
    }
    let number = reply.get("Number").and_then(Plist::as_i64)?;
    match MuxResult::from_number(number) {
        MuxResult::Ok => None,
        MuxResult::ConnectionRefused => Some(UsbmuxFault::PortRefused),
        MuxResult::BadDevice => Some(UsbmuxFault::NoDevice),
        MuxResult::BadVersion => Some(UsbmuxFault::BadVersion),
        MuxResult::BadCommand => Some(UsbmuxFault::Protocol(
            "usbmuxd refused the command".to_owned(),
        )),
        MuxResult::Unknown(other) => Some(UsbmuxFault::Protocol(format!(
            "usbmuxd result {other}"
        ))),
    }
}

#[cfg(unix)]
fn socket_exists(path: &Path) -> bool {
    path.exists()
}

/// What Score asks for when it tries the USB tunnel.
#[derive(Debug, Clone)]
pub struct ProbeOptions {
    pub endpoint: UsbmuxEndpoint,
    /// The loopback port Jammer listens on inside the phone.
    pub port: u16,
    pub timeout: Duration,
    pub os: HostOs,
    /// iPhone over USB on Linux is the lowest-priority cell in the approved
    /// plan and is not claimed as shipping. The client below is complete and
    /// tested; this flag is what decides whether Score offers it or tells
    /// the user plainly that it is not supported yet.
    pub linux_iphone_enabled: bool,
}

impl Default for ProbeOptions {
    fn default() -> Self {
        Self {
            endpoint: default_endpoint(),
            port: 0,
            timeout: Duration::from_secs(3),
            os: HostOs::current(),
            linux_iphone_enabled: false,
        }
    }
}

/// The outcome of one attempt to reach Jammer through usbmuxd.
#[derive(Debug)]
pub enum ProbeOutcome {
    /// A tunnel to the phone's loopback port, ready for the TLS endpoint.
    Connected { stream: MuxStream, device: MuxDevice },
    /// Why it did not work, in the user's words and in the log's.
    Failed {
        code: DiagnosticCode,
        fault: UsbmuxFault,
    },
}

/// Lists devices, checks the pairing record, and opens the tunnel — the
/// whole sequence, classified.
pub fn probe(options: &ProbeOptions) -> ProbeOutcome {
    if options.os == HostOs::Linux && !options.linux_iphone_enabled {
        return ProbeOutcome::Failed {
            code: DiagnosticCode::UsbmuxLinuxIphoneNotSupportedYet,
            fault: UsbmuxFault::Protocol("iPhone over USB is not enabled on Linux".into()),
        };
    }
    let failed = |fault: UsbmuxFault| ProbeOutcome::Failed {
        code: fault.diagnostic(options.os),
        fault,
    };
    let mut session = match Usbmux::connect(&options.endpoint, options.timeout) {
        Ok(session) => session,
        Err(fault) => return failed(fault),
    };
    let devices = match session.list_devices() {
        Ok(devices) => devices,
        Err(fault) => return failed(fault),
    };
    let Some(device) = devices.into_iter().find(MuxDevice::is_usb) else {
        return failed(UsbmuxFault::NoDevice);
    };
    match session.has_pair_record(&device.serial_number) {
        Ok(true) => {}
        Ok(false) => return failed(UsbmuxFault::DeviceNotTrusted),
        Err(fault) => return failed(fault),
    }
    match session.connect_device(device.device_id, options.port) {
        Ok(stream) => ProbeOutcome::Connected { stream, device },
        Err(fault) => return failed(fault),
    }
}

#[cfg(test)]
mod tests;
