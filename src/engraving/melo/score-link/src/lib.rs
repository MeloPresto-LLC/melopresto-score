// SPDX-License-Identifier: GPL-3.0-only
//! Score's authenticated endpoint for the Jammer link.
//!
//! The link has its own versioned, length-delimited framing. It deliberately
//! does not allocate a MIDI manufacturer identity: MIDI-CI remains inside the
//! already-shipped native note/session bridge, while this transport owns the
//! endpoint authentication, protocol version and frame boundaries.

use mdns_sd::{ServiceDaemon, ServiceInfo};
use rcgen::generate_simple_self_signed;
use ring::digest::{digest, SHA256};
use rustls::pki_types::{CertificateDer, PrivateKeyDer, PrivatePkcs8KeyDer};
use rustls::{ServerConfig, ServerConnection};
use serde_json::{json, Value};
use std::collections::{HashMap, VecDeque};
use std::ffi::{c_char, CStr, CString};
use std::io::{self, Read, Write};
use std::net::{IpAddr, SocketAddr, TcpListener, TcpStream};
#[cfg(unix)]
use std::os::unix::net::UnixStream;
use std::sync::{Arc, Mutex, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use subtle::ConstantTimeEq;
use zeroize::Zeroizing;

// The link's own protocol version, independent of the MeloPresto(TM) Music
// System major.minor and of the ALPN string below: Jammer's discovery
// filter and its manual-invitation decoder both require this to read 1.
pub const LINK_PROTOCOL_VERSION: u16 = 1;
const ALPN: &[u8] = b"melopresto-score/2";
const TLS_NAME: &str = "score-pairing.invalid";
const SECRET_BYTES: usize = 32;
/// Wire magic prefix for the plaintext USB invitation preamble sent on the
/// `usbmuxd` stream immediately before the TLS 1.3 server handshake.
const USB_INVITATION_PREAMBLE_MAGIC: [u8; 4] = *b"MPUI";
const USB_INVITATION_PREAMBLE_VERSION: u8 = 0x01;
const USB_INVITATION_PREAMBLE_HEADER_LEN: usize = 9;
const USB_INVITATION_PREAMBLE_MAX_LEN: usize = 65_536;
const MAX_FRAME: usize = 16 * 1024;
// Match the UMP command limit enforced by the controller and Jammer.
const MAX_COMMAND: usize = 256;
const MAX_QUEUED_FRAMES: usize = 64;
const MAX_QUEUED_BYTES: usize = 64 * 1024;
const PAIRING_WINDOW: Duration = Duration::from_secs(5 * 60);
const APP_IDLE: Duration = Duration::from_secs(30 * 60);
const HEARTBEAT: Duration = Duration::from_secs(2);
const PEER_TIMEOUT: Duration = Duration::from_secs(8);
const TOO_OLD_PROTOCOL: &str =
    "The Jammer uses an older private link protocol. Update MeloPresto™ Jammer.";

/// Bonjour/NSD service type Jammer browses for (`ScoreBonjourDiscovery`,
/// `ScoreBonjourBrowser`). Discovery only ever advertises display metadata;
/// the pinned TLS certificate and pairing secret in the invitation remain
/// the actual authentication, so nothing secret travels in the TXT record.
const DISCOVERY_SERVICE_TYPE: &str = "_melopresto-score._tcp.local.";
const PAIRING_CODE_MODULUS: u32 = 1_000_000;

/// A 6-digit, human-comparable fingerprint of Score's self-signed identity
/// for this pairing window, safe to broadcast: it reveals nothing an
/// eavesdropper could not already see in the TLS certificate itself, and it
/// lets the user confirm they picked the right computer on the Jammer's
/// discovered-device list before pairing with it.
fn pairing_code(certificate_der: &[u8]) -> String {
    let hash = digest(&SHA256, certificate_der);
    let bytes = hash.as_ref();
    let value = u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
    format!("{:06}", value % PAIRING_CODE_MODULUS)
}

fn would_block(error: &io::Error) -> bool {
    error.kind() == io::ErrorKind::WouldBlock || error.raw_os_error() == Some(35)
}

fn tls_handshake_message(error: io::Error) -> String {
    let text = error.to_string();
    if text.contains("known protocol") || text.contains("application protocol") {
        TOO_OLD_PROTOCOL.into()
    } else {
        format!("TLS handshake: {text}")
    }
}

#[derive(Debug)]
enum LinkError {
    Io(io::Error),
    Protocol(&'static str),
}

impl From<io::Error> for LinkError {
    fn from(value: io::Error) -> Self {
        Self::Io(value)
    }
}

impl std::fmt::Display for LinkError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Io(error) => write!(f, "{error}"),
            Self::Protocol(message) => f.write_str(message),
        }
    }
}

// Leave subsequent commands in rustls until the caller consumes this one.
struct CommandReader {
    bytes: [u8; 2 + MAX_COMMAND],
    used: usize,
}

impl CommandReader {
    fn new() -> Self {
        Self {
            bytes: [0; 2 + MAX_COMMAND],
            used: 0,
        }
    }

    // None means a heartbeat. WouldBlock preserves a partial header or body.
    fn read(&mut self, plain: &mut impl Read) -> Result<Option<Vec<u8>>, LinkError> {
        loop {
            let end = if self.used < 2 {
                2
            } else {
                let length = usize::from(u16::from_be_bytes([self.bytes[0], self.bytes[1]]));
                if length > MAX_COMMAND {
                    return Err(LinkError::Protocol(
                        "Jammer sent an oversized Score command",
                    ));
                }
                if self.used == length + 2 {
                    self.used = 0;
                    return Ok((length != 0).then(|| self.bytes[2..2 + length].to_vec()));
                }
                length + 2
            };
            let count = plain.read(&mut self.bytes[self.used..end])?;
            if count == 0 {
                return Err(LinkError::Io(io::ErrorKind::UnexpectedEof.into()));
            }
            self.used += count;
        }
    }
}

/// Either kind of connected socket: a LAN/loopback TCP stream or a Unix
/// domain stream from `/var/run/usbmuxd`. Both carry the exact same TLS 1.3
/// session; only TCP sockets accept `TCP_NODELAY`.
enum LinkStream {
    Tcp(TcpStream),
    #[cfg(unix)]
    Unix(UnixStream),
}

impl LinkStream {
    fn set_nodelay_if_tcp(&self) -> io::Result<()> {
        match self {
            Self::Tcp(stream) => stream.set_nodelay(true),
            #[cfg(unix)]
            Self::Unix(_) => Ok(()),
        }
    }

    fn set_nonblocking(&self, nonblocking: bool) -> io::Result<()> {
        match self {
            Self::Tcp(stream) => stream.set_nonblocking(nonblocking),
            #[cfg(unix)]
            Self::Unix(stream) => stream.set_nonblocking(nonblocking),
        }
    }

    fn set_read_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        match self {
            Self::Tcp(stream) => stream.set_read_timeout(timeout),
            #[cfg(unix)]
            Self::Unix(stream) => stream.set_read_timeout(timeout),
        }
    }

    fn set_write_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        match self {
            Self::Tcp(stream) => stream.set_write_timeout(timeout),
            #[cfg(unix)]
            Self::Unix(stream) => stream.set_write_timeout(timeout),
        }
    }

    fn local_addr_or_loopback(&self) -> SocketAddr {
        match self {
            Self::Tcp(stream) => stream
                .local_addr()
                .unwrap_or_else(|_| SocketAddr::from(([127, 0, 0, 1], 0))),
            #[cfg(unix)]
            Self::Unix(_) => SocketAddr::from(([127, 0, 0, 1], 0)),
        }
    }

    /// Adopts an already-connected raw socket handle returned by `usbmux_probe`.
    /// Ownership transfers to the returned `LinkStream`.
    unsafe fn from_raw_handle(handle: i64, is_unix: bool) -> Result<Self, String> {
        if handle < 0 {
            return Err("invalid Score USB socket handle".into());
        }
        #[cfg(unix)]
        {
            use std::os::unix::io::FromRawFd;
            let fd = i32::try_from(handle)
                .map_err(|_| "Score USB socket descriptor is out of range".to_owned())?;
            if is_unix {
                Ok(Self::Unix(unsafe { UnixStream::from_raw_fd(fd) }))
            } else {
                Ok(Self::Tcp(unsafe { TcpStream::from_raw_fd(fd) }))
            }
        }
        #[cfg(windows)]
        {
            use std::os::windows::io::FromRawSocket;
            if is_unix {
                return Err("Unix domain sockets are not supported on Windows".into());
            }
            Ok(Self::Tcp(unsafe {
                TcpStream::from_raw_socket(handle as u64)
            }))
        }
    }
}

impl Read for LinkStream {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        match self {
            Self::Tcp(stream) => stream.read(buffer),
            #[cfg(unix)]
            Self::Unix(stream) => stream.read(buffer),
        }
    }
}

impl Write for LinkStream {
    fn write(&mut self, buffer: &[u8]) -> io::Result<usize> {
        match self {
            Self::Tcp(stream) => stream.write(buffer),
            #[cfg(unix)]
            Self::Unix(stream) => stream.write(buffer),
        }
    }

    fn flush(&mut self) -> io::Result<()> {
        match self {
            Self::Tcp(stream) => stream.flush(),
            #[cfg(unix)]
            Self::Unix(stream) => stream.flush(),
        }
    }
}

trait TimeoutStream: Read + Write {
    fn set_read_timeout(&self, timeout: Option<Duration>) -> io::Result<()>;
    fn set_write_timeout(&self, timeout: Option<Duration>) -> io::Result<()>;
}

impl TimeoutStream for TcpStream {
    fn set_read_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        TcpStream::set_read_timeout(self, timeout)
    }

    fn set_write_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        TcpStream::set_write_timeout(self, timeout)
    }
}

impl TimeoutStream for LinkStream {
    fn set_read_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        LinkStream::set_read_timeout(self, timeout)
    }

    fn set_write_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        LinkStream::set_write_timeout(self, timeout)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum LinkTransport {
    Wifi,
    Usb,
}

struct Session {
    socket: LinkStream,
    tls: ServerConnection,
    receive: CommandReader,
    send: VecDeque<Vec<u8>>,
    last_activity: Instant,
    last_peer: Instant,
    last_output: Instant,
    failed: bool,
}

impl Session {
    fn queue(&mut self, frame: &[u8]) -> Result<(), LinkError> {
        if frame.is_empty() || frame.len() > MAX_FRAME {
            return Err(LinkError::Protocol("invalid private Score frame size"));
        }
        if self.send.len() >= MAX_QUEUED_FRAMES
            || self.send.iter().map(Vec::len).sum::<usize>() + frame.len() + 2 > MAX_QUEUED_BYTES
        {
            return Err(LinkError::Protocol("Score reply queue full"));
        }
        let mut encoded = Vec::with_capacity(frame.len() + 2);
        encoded.extend_from_slice(&(frame.len() as u16).to_be_bytes());
        encoded.extend_from_slice(frame);
        self.send.push_back(encoded);
        self.last_activity = Instant::now();
        Ok(())
    }

    fn flush(&mut self, now: Instant) -> Result<(), LinkError> {
        if self.send.is_empty() && now.saturating_duration_since(self.last_output) >= HEARTBEAT {
            self.send.push_back(vec![0, 0]);
        }
        if !self.send.is_empty() {
            self.last_output = now;
        }
        for _ in 0..8 {
            if !self.tls.wants_write() {
                let Some(frame) = self.send.pop_front() else {
                    break;
                };
                if let Err(error) = self.tls.writer().write_all(&frame) {
                    if would_block(&error) {
                        return Ok(());
                    }
                    return Err(error.into());
                }
            }
            if self.tls.wants_write() {
                match self.tls.write_tls(&mut self.socket) {
                    Ok(0) => return Err(LinkError::Io(io::ErrorKind::WriteZero.into())),
                    Ok(_) => {}
                    Err(error) if would_block(&error) => break,
                    Err(error) => return Err(error.into()),
                }
            }
        }
        Ok(())
    }

    fn poll(&mut self) -> Result<Option<Vec<u8>>, LinkError> {
        let now = Instant::now();
        if now.saturating_duration_since(self.last_activity) >= APP_IDLE {
            return Err(LinkError::Protocol(
                "Jammer link closed after 30 minutes without application activity",
            ));
        }
        if now.saturating_duration_since(self.last_peer) >= PEER_TIMEOUT {
            return Err(LinkError::Protocol(
                "Jammer stopped responding on the private Score link",
            ));
        }
        self.flush(now)?;
        for _ in 0..4 {
            match self.receive.read(&mut self.tls.reader()) {
                Ok(frame) => {
                    self.last_peer = now;
                    if frame.is_some() {
                        self.last_activity = now;
                    }
                    return Ok(frame);
                }
                Err(LinkError::Io(error)) if would_block(&error) => {}
                Err(error) => return Err(error),
            }
            match self.tls.read_tls(&mut self.socket) {
                Ok(0) => return Err(LinkError::Io(io::ErrorKind::UnexpectedEof.into())),
                Ok(_) => {
                    self.tls
                        .process_new_packets()
                        .map_err(|_| LinkError::Protocol("Jammer sent invalid encrypted data"))?;
                }
                Err(error) if would_block(&error) => break,
                Err(error) => return Err(error.into()),
            }
        }
        Ok(None)
    }
}

struct Attempt {
    worker: JoinHandle<Result<Session, String>>,
}

struct Host {
    transport: LinkTransport,
    listener: Option<TcpListener>,
    /// A socket that is already connected, handed over by the USB transport
    /// instead of accepted from a listener. The TLS roles are unchanged:
    /// Score is still the TLS server and still owns the pinned certificate
    /// and the pairing secret, even though over USB it is Score that dialled
    /// the phone rather than the other way round.
    pending_socket: Option<LinkStream>,
    /// Length-prefixed `MPUI` v1 preamble carrying Score's freshly generated
    /// USB invitation JSON, written on the `usbmuxd` stream immediately
    /// before the TLS 1.3 server handshake begins.
    usb_invitation_preamble: Option<Zeroizing<Vec<u8>>>,
    config: Arc<ServerConfig>,
    secret: Zeroizing<[u8; SECRET_BYTES]>,
    expires: Instant,
    attempt: Option<Attempt>,
    session: Option<Session>,
    error: Option<String>,
    closed: bool,
    bound_address: SocketAddr,
    pairing_code: String,
    mdns: Option<ServiceDaemon>,
    mdns_fullname: Option<String>,
}

fn crypto_provider() -> Arc<rustls::crypto::CryptoProvider> {
    #[allow(deprecated)]
    Arc::new(rustls::crypto::ring::default_provider())
}

/// One pairing identity: the self-signed certificate Jammer pins and the
/// shared secret it must prove. Both transports mint this the same way, so
/// the USB tunnel is the shipping pairing protocol with a different socket
/// underneath it and nothing else changed.
fn make_identity() -> Result<(ServerConfig, Zeroizing<[u8; SECRET_BYTES]>, Vec<u8>), String> {
    let identity = generate_simple_self_signed(vec![TLS_NAME.to_owned()])
        .map_err(|error| error.to_string())?;
    let mut secret = Zeroizing::new([0u8; SECRET_BYTES]);
    crypto_provider()
        .secure_random
        .fill(secret.as_mut())
        .map_err(|_| "OS randomness unavailable".to_owned())?;
    let certificate = identity.cert.der().to_vec();
    let key = PrivateKeyDer::Pkcs8(PrivatePkcs8KeyDer::from(
        identity.signing_key.serialize_der(),
    ));
    let mut config = ServerConfig::builder_with_provider(crypto_provider())
        .with_protocol_versions(&[&rustls::version::TLS13])
        .map_err(|error| error.to_string())?
        .with_no_client_auth()
        .with_single_cert(vec![CertificateDer::from(certificate.clone())], key)
        .map_err(|error| error.to_string())?;
    config.alpn_protocols = vec![ALPN.to_vec()];
    config.send_tls13_tickets = 0;
    Ok((config, secret, certificate))
}

fn encode_usb_invitation_preamble(payload: &[u8]) -> Result<Vec<u8>, String> {
    if payload.is_empty() || payload.len() > USB_INVITATION_PREAMBLE_MAX_LEN {
        return Err("USB invitation preamble payload length is out of range".into());
    }
    let mut framed = Vec::with_capacity(USB_INVITATION_PREAMBLE_HEADER_LEN + payload.len());
    framed.extend_from_slice(&USB_INVITATION_PREAMBLE_MAGIC);
    framed.push(USB_INVITATION_PREAMBLE_VERSION);
    framed.extend_from_slice(&(payload.len() as u32).to_be_bytes());
    framed.extend_from_slice(payload);
    Ok(framed)
}

fn make_host(address: SocketAddr) -> Result<(Host, Value), String> {
    if address.ip().is_unspecified() || address.ip().is_multicast() || address.port() != 0 {
        return Err("Score must bind to one selected interface with an ephemeral port".into());
    }
    let (config, secret, certificate) = make_identity()?;
    let listener = TcpListener::bind(address).map_err(|error| error.to_string())?;
    listener
        .set_nonblocking(true)
        .map_err(|error| error.to_string())?;
    let bound = listener.local_addr().map_err(|error| error.to_string())?;
    let expires = Instant::now() + PAIRING_WINDOW;
    let code = pairing_code(&certificate);
    let invitation = json!({
        "version": LINK_PROTOCOL_VERSION,
        "transport": "wifi",
        "host": bound.to_string(),
        "certificate_der": certificate,
        "pairing_secret": secret.as_ref().to_vec(),
        "pairing_code": code,
    });
    Ok((
        Host {
            transport: LinkTransport::Wifi,
            listener: Some(listener),
            pending_socket: None,
            usb_invitation_preamble: None,
            config: Arc::new(config),
            secret,
            expires,
            attempt: None,
            session: None,
            error: None,
            closed: false,
            bound_address: bound,
            pairing_code: code,
            mdns: None,
            mdns_fullname: None,
        },
        invitation,
    ))
}

/// Builds a pairing host around a socket the USB transport has already
/// connected, for the usbmuxd tunnel to an iPhone.
///
/// Over USB the TCP roles invert — Score dials the phone's loopback port
/// through usbmuxd instead of being dialled — but the TLS roles do not:
/// Score remains the TLS server, mints the same per-window self-signed
/// certificate, and still requires the 32-byte pairing secret before a
/// single application byte is accepted. There is no Bonjour advertisement,
/// because usbmuxd's own device enumeration is the discovery, and no
/// listener, because nothing may dial Score over USB.
fn make_usb_host(
    socket: LinkStream,
    jammer_port: u16,
    generator_cents: f64,
    period_cents: f64,
    reference_frequency_hz: f64,
) -> Result<(Host, Value), String> {
    if jammer_port == 0 {
        return Err("Score needs the Jammer loopback port for the USB tunnel".into());
    }
    let (config, secret, certificate) = make_identity()?;
    socket
        .set_nodelay_if_tcp()
        .map_err(|error| format!("socket nodelay: {error}"))?;
    let bound = socket.local_addr_or_loopback();
    let expires = Instant::now() + PAIRING_WINDOW;
    let code = pairing_code(&certificate);
    let staff_tuning = json!({
        "generator_cents": generator_cents,
        "period_cents": period_cents,
        "reference_frequency_hz": reference_frequency_hz,
    });
    // Exact schema parsed by Jammer's `Destination::from_usb_invitation_json`:
    // version, certificate_der, pairing_secret, pairing_code, and staff_tuning
    // (no LAN `host` or `transport` keys).
    let wire_invitation = json!({
        "version": LINK_PROTOCOL_VERSION,
        "certificate_der": certificate,
        "pairing_secret": secret.as_ref().to_vec(),
        "pairing_code": code,
        "staff_tuning": staff_tuning,
    });
    let wire_payload = serde_json::to_vec(&wire_invitation)
        .map_err(|error| format!("USB invitation encode: {error}"))?;
    let preamble = Zeroizing::new(encode_usb_invitation_preamble(&wire_payload)?);
    let invitation = json!({
        "version": LINK_PROTOCOL_VERSION,
        "transport": "usb",
        // The address Jammer listens on inside the phone, which is where
        // usbmuxd tunnelled this socket to.
        "host": format!("127.0.0.1:{jammer_port}"),
        "certificate_der": certificate,
        "pairing_secret": secret.as_ref().to_vec(),
        "pairing_code": code,
        "staff_tuning": staff_tuning,
    });
    Ok((
        Host {
            transport: LinkTransport::Usb,
            listener: None,
            pending_socket: Some(socket),
            usb_invitation_preamble: Some(preamble),
            config: Arc::new(config),
            secret,
            expires,
            attempt: None,
            session: None,
            error: None,
            closed: false,
            bound_address: bound,
            pairing_code: code,
            mdns: None,
            mdns_fullname: None,
        },
        invitation,
    ))
}

/// Starts (or restarts) the Bonjour/NSD advertisement Jammer's
/// `ScoreBonjourDiscovery`/`ScoreBonjourBrowser` browse for, so the Jammer
/// finds the user's own computer instead of needing a hard-coded host. The
/// TXT record carries only display metadata (name, link protocol version,
/// pairing-code fingerprint); the certificate and pairing secret that
/// actually authenticate the connection never leave the invitation.
fn advertise(host: &mut Host, device_name: &str) -> Result<(), String> {
    if host.transport == LinkTransport::Usb {
        return Err("USB Jammer links do not advertise over Bonjour".into());
    }
    unadvertise(host);
    let daemon = ServiceDaemon::new().map_err(|error| error.to_string())?;
    // Jammer already browses for this 16-byte label. mdns-sd otherwise
    // rejects it asynchronously (after register() has reported success).
    daemon
        .set_service_name_len_max("melopresto-score".len() as u8)
        .map_err(|error| error.to_string())?;
    let ip = host.bound_address.ip().to_string();
    // The SRV/A-record target is a DNS label, unlike the user-visible
    // instance name and the "n" TXT field below: it must not carry spaces,
    // apostrophes or other characters a strict mDNS stack could reject.
    let host_label: String = device_name
        .chars()
        .map(|c| if c.is_ascii_alphanumeric() { c } else { '-' })
        .collect();
    let host_name = format!("{host_label}.{DISCOVERY_SERVICE_TYPE}");
    let properties: &[(&str, &str)] = &[
        ("n", device_name),
        ("pv", "1"),
        ("pc", host.pairing_code.as_str()),
    ];
    let service = ServiceInfo::new(
        DISCOVERY_SERVICE_TYPE,
        device_name,
        &host_name,
        ip.as_str(),
        host.bound_address.port(),
        properties,
    )
    .map_err(|error| error.to_string())?;
    let fullname = service.get_fullname().to_string();
    daemon.register(service).map_err(|error| error.to_string())?;
    host.mdns = Some(daemon);
    host.mdns_fullname = Some(fullname);
    Ok(())
}

fn unadvertise(host: &mut Host) {
    if let Some(daemon) = host.mdns.take() {
        if let Some(fullname) = host.mdns_fullname.take() {
            let _ = daemon.unregister(&fullname);
        }
        let _ = daemon.shutdown();
    }
}

// A single deadline covers all TLS and secret I/O, including partial reads.
struct PairingIo<'a, S: TimeoutStream> {
    socket: &'a mut S,
    deadline: Instant,
}

impl<S: TimeoutStream> PairingIo<'_, S> {
    fn remaining(&self) -> io::Result<Duration> {
        let remaining = self.deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(io::ErrorKind::TimedOut.into());
        }
        Ok(remaining)
    }
}

impl<S: TimeoutStream> Read for PairingIo<'_, S> {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        self.socket.set_read_timeout(Some(self.remaining()?))?;
        self.socket.read(buffer)
    }
}

impl<S: TimeoutStream> Write for PairingIo<'_, S> {
    fn write(&mut self, buffer: &[u8]) -> io::Result<usize> {
        self.socket.set_write_timeout(Some(self.remaining()?))?;
        self.socket.write(buffer)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.socket.flush()
    }
}

fn check_secret(reader: &mut impl Read, secret: &[u8; SECRET_BYTES]) -> Result<(), String> {
    let mut offered = Zeroizing::new([0u8; SECRET_BYTES]);
    reader
        .read_exact(&mut *offered)
        .map_err(|error| format!("pairing secret read: {error}"))?;
    if !bool::from(offered.ct_eq(secret)) {
        return Err("The Jammer pairing invitation was refused".into());
    }
    Ok(())
}

fn accept_session(
    mut socket: LinkStream,
    config: Arc<ServerConfig>,
    secret: [u8; SECRET_BYTES],
    expires: Instant,
    usb_preamble: Option<Zeroizing<Vec<u8>>>,
) -> Result<Session, String> {
    socket
        .set_nodelay_if_tcp()
        .map_err(|error| format!("socket nodelay: {error}"))?;
    let handshake_timeout = if usb_preamble.is_some() {
        Duration::from_secs(5)
    } else {
        Duration::from_secs(3)
    };
    let deadline = expires.min(Instant::now() + handshake_timeout);
    let mut io = PairingIo {
        socket: &mut socket,
        deadline,
    };
    if let Some(preamble) = usb_preamble {
        io.write_all(&preamble)
            .map_err(|error| format!("USB invitation preamble write: {error}"))?;
        io.flush()
            .map_err(|error| format!("USB invitation preamble flush: {error}"))?;
    }
    let mut tls = ServerConnection::new(config).map_err(|error| format!("TLS setup: {error}"))?;
    while tls.is_handshaking() {
        if Instant::now() >= deadline {
            return Err("The Score pairing window expired".into());
        }
        tls.complete_io(&mut io)
            .map_err(tls_handshake_message)?;
    }
    if tls.alpn_protocol() != Some(ALPN) {
        return Err(TOO_OLD_PROTOCOL.into());
    }
    {
        let mut stream = rustls::Stream::new(&mut tls, &mut io);
        check_secret(&mut stream, &secret)?;
        if Instant::now() >= deadline {
            return Err("The Score pairing window expired".into());
        }
        stream
            .write_all(&[1])
            .map_err(|error| format!("pairing acknowledgement write: {error}"))?;
        stream
            .flush()
            .map_err(|error| format!("pairing acknowledgement flush: {error}"))?;
    }
    socket
        .set_nonblocking(true)
        .map_err(|error| format!("socket nonblocking: {error}"))?;
    let now = Instant::now();
    Ok(Session {
        socket,
        tls,
        receive: CommandReader::new(),
        send: VecDeque::new(),
        last_activity: now,
        last_peer: now,
        last_output: now,
        failed: false,
    })
}

impl Host {
    fn poll(&mut self) -> Value {
        if self.closed {
            return json!({"state":"closed"});
        }
        if let Some(attempt) = &self.attempt {
            if !attempt.worker.is_finished() {
                return json!({"state":"waiting"});
            }
        }
        if let Some(attempt) = self.attempt.take() {
            match attempt.worker.join() {
                Ok(Ok(session)) => {
                    self.listener = None;
                    self.session = Some(session);
                }
                Ok(Err(error)) => {
                    self.error = Some(error);
                }
                Err(_) => self.error = Some("The Score pairing worker stopped unexpectedly".into()),
            }
        }
        if let Some(error) = self.error.take() {
            return json!({"state":"error","message":error,"protocol_version":LINK_PROTOCOL_VERSION});
        }
        if let Some(session) = &mut self.session {
            match session.poll() {
                Ok(Some(frame)) => return json!({"state":"frame","bytes":frame}),
                Ok(None) => return json!({"state":"waiting"}),
                Err(error) => {
                    session.failed = true;
                    self.session = None;
                    // Keep a peer disconnect distinct from protocol, idle and pairing failures.
                    let peer_disconnected = matches!(&error, LinkError::Io(e) if matches!(
                        e.kind(),
                        io::ErrorKind::UnexpectedEof
                            | io::ErrorKind::ConnectionReset
                            | io::ErrorKind::ConnectionAborted
                            | io::ErrorKind::BrokenPipe
                    ));
                    return json!({"state":"error","message":error.to_string(),
                        "peer_disconnected":peer_disconnected,"protocol_version":LINK_PROTOCOL_VERSION});
                }
            }
        }
        if Instant::now() >= self.expires {
            self.closed = true;
            self.listener = None;
            return json!({"state":"closed"});
        }
        if let Some(socket) = self.pending_socket.take() {
            self.start_handshake(socket);
            return json!({"state":"waiting"});
        }
        let Some(listener) = &self.listener else {
            return json!({"state":"waiting"});
        };
        match listener.accept() {
            Ok((socket, _peer)) => {
                if let Err(error) = socket.set_nonblocking(false) {
                    self.error = Some(format!(
                        "Score could not prepare the pairing socket: {error}"
                    ));
                    return json!({"state":"error","message":self.error.clone().unwrap()});
                }
                self.start_handshake(LinkStream::Tcp(socket));
            }
            Err(error) if would_block(&error) => {}
            Err(error) => self.error = Some(error.to_string()),
        }
        json!({"state":"waiting"})
    }

    fn start_handshake(&mut self, socket: LinkStream) {
        if let Err(error) = socket.set_nonblocking(false) {
            self.error = Some(format!(
                "Score could not prepare the pairing socket: {error}"
            ));
            return;
        }
        let config = Arc::clone(&self.config);
        let secret = *self.secret;
        let expires = self.expires;
        let usb_preamble = self.usb_invitation_preamble.take();
        let worker = thread::Builder::new()
            .name("melo-score-link-handshake".into())
            .spawn(move || accept_session(socket, config, secret, expires, usb_preamble))
            .map_err(|error| error.to_string());
        match worker {
            Ok(worker) => self.attempt = Some(Attempt { worker }),
            Err(error) => self.error = Some(error),
        }
    }

    fn send(&mut self, bytes: &[u8]) -> Result<(), String> {
        let Some(session) = &mut self.session else {
            return Err("The Score link is not paired".into());
        };
        session.queue(bytes).map_err(|error| error.to_string())?;
        session
            .flush(Instant::now())
            .map_err(|error| error.to_string())
    }
}

static HOSTS: OnceLock<Mutex<HashMap<u64, Host>>> = OnceLock::new();
static NEXT_HANDLE: OnceLock<Mutex<u64>> = OnceLock::new();

fn hosts() -> &'static Mutex<HashMap<u64, Host>> {
    HOSTS.get_or_init(|| Mutex::new(HashMap::new()))
}

fn next_handle() -> u64 {
    let mut next = NEXT_HANDLE.get_or_init(|| Mutex::new(1)).lock().unwrap();
    let result = *next;
    *next = next.saturating_add(1);
    result
}

fn output(value: Value) -> *mut c_char {
    let text = serde_json::to_string(&value).unwrap_or_else(|_| "{\"state\":\"error\"}".into());
    CString::new(text).unwrap().into_raw()
}

fn input_text(value: *const c_char) -> Result<String, String> {
    if value.is_null() {
        return Err("missing Score link address".into());
    }
    unsafe { CStr::from_ptr(value) }
        .to_str()
        .map(str::to_owned)
        .map_err(|_| "Score link address is not UTF-8".into())
}

#[cfg(not(panic = "unwind"))]
compile_error!("Score link requires unwinding to contain panics at the C boundary");

// Qt handles null strings and zero send results as failures. Cleanup is best
// effort. A custom panic payload can itself panic on drop, so guard that too.
fn ffi<T: Default>(call: impl FnOnce() -> T + std::panic::UnwindSafe) -> T {
    std::panic::catch_unwind(call).unwrap_or_else(|payload| {
        if let Err(nested) =
            std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| drop(payload)))
        {
            std::mem::forget(nested);
        }
        T::default()
    })
}

#[no_mangle]
pub extern "C" fn melo_score_link_arm(
    address: *const c_char,
    generator_cents: f64,
    period_cents: f64,
    reference_frequency_hz: f64,
) -> *mut c_char {
    ffi(|| {
        arm(
            address,
            generator_cents,
            period_cents,
            reference_frequency_hz,
        )
    })
}

fn arm(
    address: *const c_char,
    generator_cents: f64,
    period_cents: f64,
    reference_frequency_hz: f64,
) -> *mut c_char {
    let result: Result<Value, String> = (|| {
        let text = input_text(address)?;
        let parsed: SocketAddr = text
            .parse()
            .map_err(|_| "invalid Score link address".to_owned())?;
        if !matches!(parsed.ip(), IpAddr::V4(_) | IpAddr::V6(_)) {
            return Err("invalid Score link address".into());
        }
        if [generator_cents, period_cents, reference_frequency_hz]
            .iter()
            .any(|n| !n.is_finite() || *n <= 0.0)
        {
            return Err("Score could not read the selected staff’s tuning.".into());
        }
        let (host, mut invitation) = make_host(parsed)?;
        // Only the private invitation carries tuning. Discovery stays unchanged.
        invitation["staff_tuning"] = json!({
            "generator_cents": generator_cents,
            "period_cents": period_cents,
            "reference_frequency_hz": reference_frequency_hz,
        });
        let handle = next_handle();
        hosts()
            .lock()
            .map_err(|_| "Score link lock failed".to_owned())?
            .insert(handle, host);
        Ok(
            json!({"ok":true,"handle":handle,"invitation":invitation,"protocol_version":LINK_PROTOCOL_VERSION}),
        )
    })();
    match result {
        Ok(value) => output(value),
        Err(error) => output(json!({"ok":false,"state":"error","message":error})),
    }
}

/// Arms the shipping TLS 1.3 + pairing-secret Score endpoint on a connected
/// socket returned by `melo-score-usb`'s `usbmux_probe`.
///
/// Takes ownership of `socket_handle` whenever `socket_handle >= 0`, so it
/// is closed cleanly even if validation fails. `is_unix_socket` must be
/// non-zero when the handle came from `/var/run/usbmuxd` (Unix domain socket)
/// and zero when it came from a TCP endpoint (`127.0.0.1:27015` on Windows).
#[no_mangle]
pub unsafe extern "C" fn melo_score_link_usb_arm(
    socket_handle: i64,
    is_unix_socket: u8,
    jammer_port: u16,
    generator_cents: f64,
    period_cents: f64,
    reference_frequency_hz: f64,
) -> *mut c_char {
    ffi(|| {
        usb_arm(
            socket_handle,
            is_unix_socket != 0,
            jammer_port,
            generator_cents,
            period_cents,
            reference_frequency_hz,
        )
    })
}

fn usb_arm(
    socket_handle: i64,
    is_unix_socket: bool,
    jammer_port: u16,
    generator_cents: f64,
    period_cents: f64,
    reference_frequency_hz: f64,
) -> *mut c_char {
    let result: Result<Value, String> = (|| {
        // Adopt the raw handle first so any validation error closes it via RAII.
        let socket = unsafe { LinkStream::from_raw_handle(socket_handle, is_unix_socket) }?;
        if [generator_cents, period_cents, reference_frequency_hz]
            .iter()
            .any(|n| !n.is_finite() || *n <= 0.0)
        {
            return Err("Score could not read the selected staff’s tuning.".into());
        }
        let (host, invitation) = make_usb_host(
            socket,
            jammer_port,
            generator_cents,
            period_cents,
            reference_frequency_hz,
        )?;
        let handle = next_handle();
        hosts()
            .lock()
            .map_err(|_| "Score link lock failed".to_owned())?
            .insert(handle, host);
        Ok(
            json!({"ok":true,"handle":handle,"invitation":invitation,"protocol_version":LINK_PROTOCOL_VERSION}),
        )
    })();
    match result {
        Ok(value) => output(value),
        Err(error) => output(json!({"ok":false,"state":"error","message":error})),
    }
}

#[no_mangle]
pub extern "C" fn melo_score_link_advertise(handle: u64, device_name: *const c_char) -> *mut c_char {
    ffi(|| advertise_by_handle(handle, device_name))
}

fn advertise_by_handle(handle: u64, device_name: *const c_char) -> *mut c_char {
    let result: Result<Value, String> = (|| {
        let name = input_text(device_name)?;
        let mut guard = hosts().lock().map_err(|_| "Score link lock failed".to_owned())?;
        let host = guard
            .get_mut(&handle)
            .ok_or_else(|| "The private Jammer link is not open".to_owned())?;
        advertise(host, &name)?;
        Ok(json!({"ok":true}))
    })();
    match result {
        Ok(value) => output(value),
        Err(error) => output(json!({"ok":false,"message":error})),
    }
}

#[no_mangle]
pub extern "C" fn melo_score_link_poll(handle: u64) -> *mut c_char {
    ffi(|| poll(handle))
}

fn poll(handle: u64) -> *mut c_char {
    let result = hosts().lock().map(|mut guard| {
        guard
            .get_mut(&handle)
            .map(Host::poll)
            .unwrap_or_else(|| json!({"state":"closed"}))
    });
    match result {
        Ok(value) => output(value),
        Err(_) => output(json!({"state":"error","message":"Score link lock failed"})),
    }
}

#[no_mangle]
pub extern "C" fn melo_score_link_send(handle: u64, bytes: *const u8, length: usize) -> i32 {
    ffi(|| send(handle, bytes, length))
}

fn send(handle: u64, bytes: *const u8, length: usize) -> i32 {
    if bytes.is_null() || length == 0 || length > MAX_FRAME {
        return 0;
    }
    let data = unsafe { std::slice::from_raw_parts(bytes, length) };
    hosts()
        .lock()
        .ok()
        .and_then(|mut guard| guard.get_mut(&handle).map(|host| host.send(data).is_ok()))
        .unwrap_or(false) as i32
}

#[no_mangle]
pub extern "C" fn melo_score_link_close(handle: u64) {
    ffi(|| close(handle))
}

fn close(handle: u64) {
    if let Ok(mut guard) = hosts().lock() {
        if let Some(mut host) = guard.remove(&handle) {
            unadvertise(&mut host);
            host.closed = true;
            host.listener = None;
            host.pending_socket = None;
            host.usb_invitation_preamble = None;
            host.session = None;
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn melo_score_link_free(value: *mut c_char) {
    ffi(|| {
        if !value.is_null() {
            drop(unsafe { CString::from_raw(value) });
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustls::pki_types::ServerName;
    use rustls::{ClientConfig, ClientConnection, RootCertStore};
    use std::net::TcpStream;
    use std::thread;

    #[test]
    fn private_invitation_includes_the_selected_staff_tuning() {
        let address = CString::new("127.0.0.1:0").unwrap();
        let raw = melo_score_link_arm(address.as_ptr(), 694.736842, 1200.0, 301.25);
        let response: Value = serde_json::from_str(&input_text(raw).unwrap()).unwrap();
        unsafe { melo_score_link_free(raw) };
        melo_score_link_close(response["handle"].as_u64().unwrap());
        assert_eq!(
            response["invitation"]["staff_tuning"],
            json!({"generator_cents":694.736842,"period_cents":1200.0,"reference_frequency_hz":301.25})
        );
    }

    #[test]
    fn private_protocol_has_an_independent_version() {
        // Jammer's discovery filter (ScoreBonjourDiscovery.kt,
        // ScoreBonjourBrowser.swift) and its manual-invitation decoder
        // (score_sender.rs) both require this to read 1; it is independent
        // of the ALPN transport string, which stays "/2".
        assert_eq!(LINK_PROTOCOL_VERSION, 1);
        assert_eq!(ALPN, b"melopresto-score/2");
        assert_ne!(ALPN, b"MIDI");
    }

    #[test]
    fn pairing_code_is_six_digits_and_stable_for_the_same_certificate() {
        let certificate = b"a-fake-certificate-der-blob".to_vec();
        let code = pairing_code(&certificate);
        assert_eq!(code.len(), 6, "code must be exactly six digits: {code}");
        assert!(code.chars().all(|c| c.is_ascii_digit()));
        assert_eq!(code, pairing_code(&certificate), "same certificate, same code");
    }

    #[test]
    fn pairing_code_differs_for_different_certificates() {
        let a = pairing_code(b"certificate-a");
        let b = pairing_code(b"certificate-b");
        assert_ne!(a, b, "distinct identities should not usually collide");
    }

    #[test]
    fn invitation_carries_a_pairing_code_matching_the_certificate() {
        let (_host, invitation) = make_host("127.0.0.1:0".parse().unwrap()).unwrap();
        let certificate: Vec<u8> = invitation["certificate_der"]
            .as_array()
            .unwrap()
            .iter()
            .map(|value| value.as_u64().unwrap() as u8)
            .collect();
        let code = invitation["pairing_code"].as_str().unwrap();
        assert_eq!(code, pairing_code(&certificate));
        assert_eq!(code.len(), 6);
    }

    #[test]
    fn discovery_service_type_matches_what_jammer_browses_for() {
        // ScoreBonjourDiscovery.kt: SERVICE_TYPE = "_melopresto-score._tcp."
        // ScoreBonjourBrowser.swift: .bonjour(type: "_melopresto-score._tcp.", ...)
        assert_eq!(DISCOVERY_SERVICE_TYPE, "_melopresto-score._tcp.local.");
        assert!(DISCOVERY_SERVICE_TYPE.starts_with("_melopresto-score._tcp."));
    }

    #[test]
    fn advertising_an_unknown_handle_is_rejected_not_panicking() {
        let name = CString::new("Jim's Mac").unwrap();
        let raw = melo_score_link_advertise(u64::MAX, name.as_ptr());
        let response: Value = serde_json::from_str(unsafe { CStr::from_ptr(raw) }.to_str().unwrap()).unwrap();
        assert_eq!(response["ok"], json!(false));
        unsafe { melo_score_link_free(raw) };
    }

    #[test]
    fn advertise_and_unadvertise_round_trip_without_touching_the_network() {
        let (mut host, _invitation) = make_host("127.0.0.1:0".parse().unwrap()).unwrap();
        assert!(host.mdns.is_none());
        unadvertise(&mut host);
        assert!(host.mdns.is_none(), "unadvertising an unadvertised host is a no-op");
    }

    #[test]
    fn version_warning_is_explicit_for_a_peer_without_the_current_alpn() {
        assert!(TOO_OLD_PROTOCOL.contains("older"));
        assert_eq!(
            tls_handshake_message(io::Error::new(
                io::ErrorKind::Other,
                "peer doesn't support any known protocol"
            )),
            TOO_OLD_PROTOCOL
        );
    }

    #[test]
    fn wildcard_and_fixed_ports_are_rejected_before_opening_a_listener() {
        assert!(make_host("0.0.0.0:0".parse().unwrap()).is_err());
        assert!(make_host("127.0.0.1:5504".parse().unwrap()).is_err());
    }

    mod bounds;

    type Jammer = rustls::StreamOwned<ClientConnection, TcpStream>;

    fn paired_link() -> (Host, Jammer) {
        let (mut host, invitation) = make_host("127.0.0.1:0".parse().unwrap()).unwrap();
        let address = host.listener.as_ref().unwrap().local_addr().unwrap();
        let certificate: Vec<u8> = invitation["certificate_der"]
            .as_array()
            .unwrap()
            .iter()
            .map(|value| value.as_u64().unwrap() as u8)
            .collect();
        let secret: Vec<u8> = invitation["pairing_secret"]
            .as_array()
            .unwrap()
            .iter()
            .map(|value| value.as_u64().unwrap() as u8)
            .collect();
        let client = thread::spawn(move || {
            let mut roots = RootCertStore::empty();
            roots.add(CertificateDer::from(certificate)).unwrap();
            let mut config = ClientConfig::builder_with_provider(crypto_provider())
                .with_protocol_versions(&[&rustls::version::TLS13])
                .unwrap()
                .with_root_certificates(roots)
                .with_no_client_auth();
            config.alpn_protocols = vec![ALPN.to_vec()];
            let server_name = ServerName::try_from(TLS_NAME).unwrap();
            let mut tls = ClientConnection::new(Arc::new(config), server_name).unwrap();
            let mut socket = TcpStream::connect(address).unwrap();
            socket
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            while tls.is_handshaking() {
                tls.complete_io(&mut socket).unwrap();
            }
            let mut stream = rustls::Stream::new(&mut tls, &mut socket);
            stream.write_all(&secret).unwrap();
            stream.flush().unwrap();
            let mut ack = [0u8; 1];
            stream.read_exact(&mut ack).unwrap();
            assert_eq!(ack, [1]);
            rustls::StreamOwned::new(tls, socket)
        });

        let deadline = Instant::now() + Duration::from_secs(3);
        while host.session.is_none() {
            assert!(Instant::now() < deadline, "Score did not pair");
            let reply = host.poll();
            assert_eq!(reply["state"], "waiting", "{reply}");
            thread::yield_now();
        }
        (host, client.join().unwrap())
    }

    fn receive_from_jammer(host: &mut Host, jammer: &mut Jammer, bytes: &[u8]) {
        jammer
            .write_all(&(bytes.len() as u16).to_be_bytes())
            .unwrap();
        jammer.write_all(bytes).unwrap();
        jammer.flush().unwrap();
        let deadline = Instant::now() + Duration::from_secs(3);
        let frame = loop {
            assert!(
                Instant::now() < deadline,
                "Score did not receive the paired frame"
            );
            match host.poll() {
                value if value["state"] == "frame" => break value["bytes"].clone(),
                value if value["state"] == "error" => panic!("Score link failed: {value}"),
                _ => thread::yield_now(),
            }
        };
        assert_eq!(frame, json!(bytes));
    }

    #[test]
    fn jammer_private_frame_reaches_score_after_tls_pairing() {
        let (mut host, mut jammer) = paired_link();
        receive_from_jammer(&mut host, &mut jammer, b"ping");
    }

    fn read_usb_invitation_preamble<R: Read>(reader: &mut R) -> Value {
        let mut header = [0u8; USB_INVITATION_PREAMBLE_HEADER_LEN];
        reader.read_exact(&mut header).unwrap();
        assert_eq!(&header[0..4], b"MPUI");
        assert_eq!(header[4], 0x01);
        let len = u32::from_be_bytes([header[5], header[6], header[7], header[8]]) as usize;
        assert!((1..=USB_INVITATION_PREAMBLE_MAX_LEN).contains(&len));
        let mut payload = vec![0u8; len];
        reader.read_exact(&mut payload).unwrap();
        let text = String::from_utf8(payload).unwrap();
        let parsed: Value = serde_json::from_str(&text).unwrap();
        let object = parsed.as_object().unwrap();
        // Exact 5-field USB invitation schema expected by Jammer's
        // Destination::from_usb_invitation_json (no host/transport fields).
        assert_eq!(object.len(), 5, "unexpected USB wire invitation keys: {object:?}");
        assert_eq!(parsed["version"], json!(1));
        assert!(!object.contains_key("host"));
        assert!(!object.contains_key("transport"));
        assert!(object.contains_key("certificate_der"));
        assert!(object.contains_key("pairing_secret"));
        assert!(object.contains_key("pairing_code"));
        assert!(object.contains_key("staff_tuning"));
        parsed
    }

    fn pair_usb_client_over_stream<S: Read + Write>(
        mut stream: S,
    ) -> (rustls::StreamOwned<ClientConnection, S>, Value) {
        let invitation = read_usb_invitation_preamble(&mut stream);
        let certificate: Vec<u8> = invitation["certificate_der"]
            .as_array()
            .unwrap()
            .iter()
            .map(|value| value.as_u64().unwrap() as u8)
            .collect();
        let secret: Vec<u8> = invitation["pairing_secret"]
            .as_array()
            .unwrap()
            .iter()
            .map(|value| value.as_u64().unwrap() as u8)
            .collect();
        assert_eq!(
            invitation["pairing_code"].as_str(),
            Some(pairing_code(&certificate).as_str())
        );
        let mut roots = RootCertStore::empty();
        roots.add(CertificateDer::from(certificate)).unwrap();
        let mut config = ClientConfig::builder_with_provider(crypto_provider())
            .with_protocol_versions(&[&rustls::version::TLS13])
            .unwrap()
            .with_root_certificates(roots)
            .with_no_client_auth();
        config.alpn_protocols = vec![ALPN.to_vec()];
        let server_name = ServerName::try_from(TLS_NAME).unwrap();
        let mut tls = ClientConnection::new(Arc::new(config), server_name).unwrap();
        while tls.is_handshaking() {
            tls.complete_io(&mut stream).unwrap();
        }
        {
            let mut plain = rustls::Stream::new(&mut tls, &mut stream);
            plain.write_all(&secret).unwrap();
            plain.flush().unwrap();
            let mut ack = [0u8; 1];
            plain.read_exact(&mut ack).unwrap();
            assert_eq!(ack, [1]);
        }
        (rustls::StreamOwned::new(tls, stream), invitation)
    }

    #[test]
    fn usb_invitation_preamble_matches_mpui_v1_wire_format_and_bounds() {
        let sample = br#"{"version":1}"#;
        let framed = encode_usb_invitation_preamble(sample).unwrap();
        assert_eq!(&framed[0..4], &[0x4D, 0x50, 0x55, 0x49]);
        assert_eq!(framed[4], 0x01);
        assert_eq!(
            u32::from_be_bytes([framed[5], framed[6], framed[7], framed[8]]) as usize,
            sample.len()
        );
        assert_eq!(&framed[9..], sample);
        assert!(encode_usb_invitation_preamble(&[]).is_err());
        assert!(encode_usb_invitation_preamble(&vec![b'x'; USB_INVITATION_PREAMBLE_MAX_LEN + 1]).is_err());
    }

    #[test]
    fn usb_arm_completes_tls_pairing_and_frame_exchange_over_tcp_socket() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let score_side = TcpStream::connect(("127.0.0.1", port)).unwrap();
        let (phone_side, _) = listener.accept().unwrap();
        phone_side
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();

        #[cfg(unix)]
        let raw_handle = {
            use std::os::unix::io::IntoRawFd;
            i64::from(score_side.into_raw_fd())
        };
        #[cfg(windows)]
        let raw_handle = {
            use std::os::windows::io::IntoRawSocket;
            score_side.into_raw_socket() as i64
        };

        let raw = unsafe {
            melo_score_link_usb_arm(raw_handle, 0, 49283, 700.0, 1200.0, 440.0)
        };
        let response: Value = serde_json::from_str(&input_text(raw).unwrap()).unwrap();
        unsafe { melo_score_link_free(raw) };
        assert_eq!(response["ok"], json!(true), "{response}");
        assert_eq!(response["invitation"]["transport"], json!("usb"));
        assert_eq!(response["invitation"]["host"], json!("127.0.0.1:49283"));
        assert_eq!(
            response["invitation"]["staff_tuning"],
            json!({"generator_cents":700.0,"period_cents":1200.0,"reference_frequency_hz":440.0})
        );
        let handle = response["handle"].as_u64().unwrap();
        let expected_code = response["invitation"]["pairing_code"].as_str().unwrap().to_owned();

        // USB links must never advertise over Bonjour.
        let name = CString::new("Score Host").unwrap();
        let adv_raw = melo_score_link_advertise(handle, name.as_ptr());
        let adv: Value = serde_json::from_str(&input_text(adv_raw).unwrap()).unwrap();
        unsafe { melo_score_link_free(adv_raw) };
        assert_eq!(adv["ok"], json!(false));

        let client = thread::spawn(move || {
            let (mut jammer, wire_invitation) = pair_usb_client_over_stream(phone_side);
            assert_eq!(wire_invitation["pairing_code"].as_str(), Some(expected_code.as_str()));
            assert_eq!(
                wire_invitation["staff_tuning"],
                json!({"generator_cents":700.0,"period_cents":1200.0,"reference_frequency_hz":440.0})
            );
            let payload = b"usb-tcp-frame";
            jammer
                .write_all(&(payload.len() as u16).to_be_bytes())
                .unwrap();
            jammer.write_all(payload).unwrap();
            jammer.flush().unwrap();
            let mut reply_len = [0u8; 2];
            jammer.read_exact(&mut reply_len).unwrap();
            let mut reply = vec![0u8; usize::from(u16::from_be_bytes(reply_len))];
            jammer.read_exact(&mut reply).unwrap();
            reply
        });

        let deadline = Instant::now() + Duration::from_secs(3);
        let received = loop {
            assert!(Instant::now() < deadline, "USB TCP link did not receive frame");
            let poll_raw = melo_score_link_poll(handle);
            let poll_reply: Value = serde_json::from_str(&input_text(poll_raw).unwrap()).unwrap();
            unsafe { melo_score_link_free(poll_raw) };
            match poll_reply["state"].as_str().unwrap() {
                "frame" => break poll_reply["bytes"].clone(),
                "error" => panic!("USB TCP link failed: {poll_reply}"),
                _ => thread::yield_now(),
            }
        };
        assert_eq!(received, json!(b"usb-tcp-frame".as_slice()));

        let outgoing = b"score-usb-ack";
        assert_eq!(
            melo_score_link_send(handle, outgoing.as_ptr(), outgoing.len()),
            1
        );
        assert_eq!(client.join().unwrap(), outgoing);
        melo_score_link_close(handle);
    }

    #[cfg(unix)]
    #[test]
    fn usb_arm_completes_tls_pairing_over_unix_domain_socket() {
        use std::os::unix::io::IntoRawFd;
        let (score_side, phone_side) = UnixStream::pair().unwrap();
        phone_side
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();
        let raw_handle = i64::from(score_side.into_raw_fd());

        let raw = unsafe {
            melo_score_link_usb_arm(raw_handle, 1, 49283, 694.736842, 1200.0, 301.25)
        };
        let response: Value = serde_json::from_str(&input_text(raw).unwrap()).unwrap();
        unsafe { melo_score_link_free(raw) };
        assert_eq!(response["ok"], json!(true), "{response}");
        let handle = response["handle"].as_u64().unwrap();

        let client = thread::spawn(move || {
            let (mut jammer, wire_invitation) = pair_usb_client_over_stream(phone_side);
            assert_eq!(
                wire_invitation["staff_tuning"],
                json!({"generator_cents":694.736842,"period_cents":1200.0,"reference_frequency_hz":301.25})
            );
            let payload = b"usb-unix-frame";
            jammer
                .write_all(&(payload.len() as u16).to_be_bytes())
                .unwrap();
            jammer.write_all(payload).unwrap();
            jammer.flush().unwrap();
        });

        let deadline = Instant::now() + Duration::from_secs(3);
        let received = loop {
            assert!(Instant::now() < deadline, "USB Unix link did not receive frame");
            let poll_raw = melo_score_link_poll(handle);
            let poll_reply: Value = serde_json::from_str(&input_text(poll_raw).unwrap()).unwrap();
            unsafe { melo_score_link_free(poll_raw) };
            match poll_reply["state"].as_str().unwrap() {
                "frame" => break poll_reply["bytes"].clone(),
                "error" => panic!("USB Unix link failed: {poll_reply}"),
                _ => thread::yield_now(),
            }
        };
        assert_eq!(received, json!(b"usb-unix-frame".as_slice()));
        client.join().unwrap();
        melo_score_link_close(handle);
    }

    #[test]
    fn usb_arm_rejects_invalid_handle_port_and_tuning() {
        let raw = unsafe { melo_score_link_usb_arm(-1, 0, 41234, 700.0, 1200.0, 440.0) };
        let response: Value = serde_json::from_str(&input_text(raw).unwrap()).unwrap();
        unsafe { melo_score_link_free(raw) };
        assert_eq!(response["ok"], json!(false));

        // Valid socket with zero port or non-positive tuning closes the adopted socket cleanly.
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        for (jammer_port, generator) in [(0u16, 700.0), (41234u16, -1.0)] {
            let score_side = TcpStream::connect(("127.0.0.1", port)).unwrap();
            let _peer = listener.accept().unwrap();
            #[cfg(unix)]
            let raw_handle = {
                use std::os::unix::io::IntoRawFd;
                i64::from(score_side.into_raw_fd())
            };
            #[cfg(windows)]
            let raw_handle = {
                use std::os::windows::io::IntoRawSocket;
                score_side.into_raw_socket() as i64
            };
            let raw = unsafe {
                melo_score_link_usb_arm(raw_handle, 0, jammer_port, generator, 1200.0, 440.0)
            };
            let response: Value = serde_json::from_str(&input_text(raw).unwrap()).unwrap();
            unsafe { melo_score_link_free(raw) };
            assert_eq!(response["ok"], json!(false), "{response}");
        }
    }

    mod pairing_timer {
        use super::*;

        // Age the application timestamp only. The live TLS peer must stay
        // within its separate eight-second timeout throughout these tests.
        const NEAR_EXPIRY: Duration = Duration::from_secs(29 * 60 + 55);

        fn assert_idle_expiry(host: &mut Host) {
            host.session.as_mut().unwrap().last_activity -= Duration::from_secs(5);
            let reply = host.poll();
            assert_eq!(reply["state"], "error", "{reply}");
            assert_eq!(
                reply["message"],
                "Jammer link closed after 30 minutes without application activity"
            );
            assert!(host.session.is_none());
        }

        fn assert_renewed(host: &mut Host, before_frame: Instant) {
            let session = host.session.as_mut().unwrap();
            assert!(session.last_activity >= before_frame);
            session.last_activity -= NEAR_EXPIRY;
            assert_eq!(host.poll()["state"], "waiting");
            assert_idle_expiry(host);
        }

        #[test]
        fn heartbeats_in_both_directions_do_not_extend_thirty_minutes() {
            assert_eq!(APP_IDLE, Duration::from_secs(30 * 60));
            let (mut host, mut jammer) = paired_link();
            let session = host.session.as_mut().unwrap();
            session.last_activity -= NEAR_EXPIRY;
            let idle_since = session.last_activity;
            session.last_output -= HEARTBEAT;
            session.last_peer -= HEARTBEAT;
            let previous_peer = session.last_peer;

            jammer.write_all(&[0, 0]).unwrap();
            jammer.flush().unwrap();
            let deadline = Instant::now() + Duration::from_secs(3);
            while host.session.as_ref().unwrap().last_peer == previous_peer {
                assert!(Instant::now() < deadline, "Score missed the heartbeat");
                assert_eq!(host.poll()["state"], "waiting");
                thread::yield_now();
            }
            let mut heartbeat = [0xff; 2];
            jammer.read_exact(&mut heartbeat).unwrap();
            assert_eq!(heartbeat, [0, 0]);
            let session = host.session.as_ref().unwrap();
            assert_eq!(session.receive.used, 0);
            assert_eq!(session.last_activity, idle_since);
            assert_idle_expiry(&mut host);
        }

        #[test]
        fn incoming_controller_renews_idle_clock() {
            let (mut host, mut jammer) = paired_link();
            host.session.as_mut().unwrap().last_activity -= NEAR_EXPIRY;
            // MIDI 2.0 per-note assignable controller, accepted without a note event.
            let controller = [0x40, 0x10, 60, 1, 0x80, 0, 0, 0];
            let before = Instant::now();
            receive_from_jammer(&mut host, &mut jammer, &controller);
            assert_renewed(&mut host, before);
        }

        #[test]
        fn outgoing_staff_ready_renews_idle_clock() {
            let (mut host, mut jammer) = paired_link();
            host.session.as_mut().unwrap().last_activity -= NEAR_EXPIRY;
            // Score's "melo-score-ready-v1" SysEx8 reply, group 0, stream 1.
            let ready = b"\x50\x1e\x01melo-score-re\x50\x37\x01ady-v1\0\0\0\0\0\0\0";
            let before = Instant::now();
            host.send(ready).unwrap();
            let mut received = [0; 34];
            jammer.read_exact(&mut received).unwrap();
            assert_eq!(&received[..2], &[0, 32]);
            assert_eq!(&received[2..], ready);
            assert_renewed(&mut host, before);
        }

        #[test]
        fn note_release_just_before_expiry_renews_idle_clock() {
            let (mut host, mut jammer) = paired_link();
            host.session.as_mut().unwrap().last_activity -= NEAR_EXPIRY;
            // MIDI 2.0 Note Off with native voice slot 1.
            let note_off = [0x40, 0x80, 60, 1, 0, 0, 0, 1];
            let before = Instant::now();
            receive_from_jammer(&mut host, &mut jammer, &note_off);
            assert_renewed(&mut host, before);
        }

        #[test]
        fn authentication_without_staff_confirmation_survives_ten_minutes() {
            let (mut host, _jammer) = paired_link();
            assert_eq!(PAIRING_WINDOW, Duration::from_secs(5 * 60));
            assert!(host.listener.is_none());
            let elapsed = Duration::from_secs(11 * 60);
            host.expires -= elapsed;
            host.session.as_mut().unwrap().last_activity -= elapsed;
            assert!(host.expires < Instant::now());
            assert_eq!(host.poll()["state"], "waiting");
            assert!(host.session.is_some());
        }
    }

    /// Exercises the real mDNS multicast socket, unlike the other discovery
    /// tests above. Not run by default `cargo test` because sandboxed CI
    /// runners commonly block multicast UDP. Set MELO_TEST_LAN_IP to a
    /// local IPv4 address and run `cargo test -- --ignored` on a LAN to
    /// confirm Jammer's `ScoreBonjourDiscovery`/`ScoreBonjourBrowser` would
    /// see the advertised name, protocol version and pairing code.
    #[test]
    #[ignore]
    fn advertised_service_is_actually_discoverable_over_mdns() {
        // mdns-sd excludes loopback interfaces. Use the same type of
        // interface as MidiInputOutputController, never a wildcard listener.
        let ip: std::net::Ipv4Addr = std::env::var("MELO_TEST_LAN_IP")
            .expect("set MELO_TEST_LAN_IP to a local LAN IPv4 address")
            .parse()
            .unwrap();
        assert!(!ip.is_loopback());
        let (mut host, invitation) = make_host(SocketAddr::from((ip, 0))).unwrap();
        let name = format!("Score test {}", host.bound_address.port());
        advertise(&mut host, &name).expect("advertise should succeed");

        let browser = ServiceDaemon::new().unwrap();
        let receiver = browser.browse(DISCOVERY_SERVICE_TYPE).unwrap();
        let deadline = Instant::now() + Duration::from_secs(5);
        let mut found = false;
        while Instant::now() < deadline {
            if let Ok(event) = receiver.recv_timeout(Duration::from_millis(200)) {
                if let mdns_sd::ServiceEvent::ServiceResolved(info) = event {
                    if info.get_property_val_str("n") != Some(name.as_str()) {
                        continue;
                    }
                    assert_eq!(info.get_port(), host.bound_address.port());
                    assert!(info.get_addresses().contains(&host.bound_address.ip()));
                    assert_eq!(info.get_property_val_str("pv"), Some("1"));
                    assert_eq!(
                        info.get_property_val_str("pc"),
                        invitation["pairing_code"].as_str()
                    );
                    found = true;
                    break;
                }
            }
        }
        unadvertise(&mut host);
        let _ = browser.shutdown();
        assert!(found, "did not discover the advertised Score service over mDNS");
    }
}
