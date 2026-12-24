// SPDX-License-Identifier: GPL-3.0-only
//! Score's USB transports for the MeloPresto Jammer link.
//!
//! Three things live here, with one C surface over them:
//!
//! * [`usbmux`] — the usbmuxd client that reaches an iPhone over the cable,
//!   on macOS, Windows and Linux, and names every way it can fail.
//! * [`usbmidi`] — the ScoreWire envelope that carries the unchanged
//!   MeloPresto payload inside ordinary 7-bit System Exclusive messages, for
//!   an Android phone in class-compliant USB-MIDI peripheral mode.
//! * [`transport`] — the five-state transport machine that refuses to fall
//!   back to Wi-Fi behind the user's back, and [`diagnostics`], the stable
//!   catalogue of what Score says when something is wrong.
//!
//! The C++ controller above this crate is deliberately thin: it owns Qt
//! properties and signals, and nothing else. Keeping the decisions here
//! means the transition table and the diagnostic copy are unit-tested
//! without a Qt event loop, and that the same table can be mirrored on the
//! Jammer side, which is also Rust.

pub mod diagnostics;
pub mod plist;
pub mod transport;
pub mod usbmidi;
pub mod usbmux;

use diagnostics::{catalog, diagnostic, DiagnosticCode, HostOs};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::ffi::{c_char, CStr, CString};
use std::sync::{Mutex, OnceLock};
use std::time::Duration;
use transport::{PhoneKind, TransportEvent, TransportMachine, TransportPreferences};
use usbmidi::{encode, PayloadKind, Reassembler};
use usbmux::{probe, ProbeOptions, ProbeOutcome, UsbmuxEndpoint};

#[cfg(not(panic = "unwind"))]
compile_error!("Score USB transports require unwinding to contain panics at the C boundary");

/// One Jammer link: its transport machine and the reassembler for the MIDI
/// input it is listening to.
struct Session {
    machine: TransportMachine,
    reassembler: Reassembler,
}

static SESSIONS: OnceLock<Mutex<HashMap<u64, Session>>> = OnceLock::new();
static NEXT_HANDLE: OnceLock<Mutex<u64>> = OnceLock::new();

fn sessions() -> &'static Mutex<HashMap<u64, Session>> {
    SESSIONS.get_or_init(|| Mutex::new(HashMap::new()))
}

fn next_handle() -> u64 {
    let mut next = NEXT_HANDLE.get_or_init(|| Mutex::new(1)).lock().unwrap();
    let handle = *next;
    *next = next.saturating_add(1);
    handle
}

fn host_os(request: &Value) -> HostOs {
    request
        .get("os")
        .and_then(Value::as_str)
        .and_then(HostOs::parse)
        .unwrap_or_else(HostOs::current)
}

fn bytes_from_json(value: &Value) -> Option<Vec<u8>> {
    let array = value.as_array()?;
    let mut bytes = Vec::with_capacity(array.len());
    for entry in array {
        let byte = entry.as_u64()?;
        if byte > 0xFF {
            return None;
        }
        bytes.push(byte as u8);
    }
    Some(bytes)
}

fn json_from_bytes(bytes: &[u8]) -> Value {
    Value::Array(bytes.iter().map(|byte| json!(byte)).collect())
}

fn payload_kind(value: Option<&str>) -> Option<PayloadKind> {
    match value {
        Some("UmpStream") | None => Some(PayloadKind::UmpStream),
        Some("SnapshotJson") => Some(PayloadKind::SnapshotJson),
        Some("Control") => Some(PayloadKind::Control),
        _ => None,
    }
}

fn transport_event(request: &Value) -> Result<TransportEvent, String> {
    let name = request
        .get("event")
        .and_then(Value::as_str)
        .ok_or_else(|| "missing transport event".to_owned())?;
    let code = || -> Result<DiagnosticCode, String> {
        request
            .get("code")
            .and_then(Value::as_str)
            .and_then(DiagnosticCode::parse)
            .ok_or_else(|| format!("event {name} needs a known diagnostic code"))
    };
    Ok(match name {
        "select_usb" => TransportEvent::SelectUsb,
        "select_wifi" => TransportEvent::SelectWifi,
        "usb_link_verified" => TransportEvent::UsbLinkVerified,
        "staff_confirmation_pending" => TransportEvent::StaffConfirmationPending,
        "staff_confirmation_failed" => TransportEvent::StaffConfirmationFailed,
        "usb_cable_unusable" => TransportEvent::UsbCableUnusable(code()?),
        "usb_no_cable_after_wait" => TransportEvent::UsbNoCableAfterWait(code()?),
        "usb_cable_unplugged" => TransportEvent::UsbCableUnplugged,
        "usb_transport_error" => TransportEvent::UsbTransportError(code()?),
        "cable_attached" => TransportEvent::CableAttached,
        "cable_detached" => TransportEvent::CableDetached,
        "wifi_paired" => TransportEvent::WifiPaired,
        "wifi_dropped" => TransportEvent::WifiDropped,
        "retry_usb" => TransportEvent::RetryUsb,
        "switch_to_wifi" => TransportEvent::SwitchToWifi,
        "check_again" => TransportEvent::CheckAgain,
        "use_usb" => TransportEvent::UseUsb,
        "disconnect" => TransportEvent::Disconnect,
        other => return Err(format!("unknown transport event {other}")),
    })
}

fn session_value(session: &Session) -> Value {
    json!({
        "snapshot": session.machine.snapshot(),
        "preferences": session.machine.preferences().to_json(),
        "reassembling": session.reassembler.in_progress(),
        "abandoned_messages": session.reassembler.abandoned,
    })
}

fn with_session<T>(
    request: &Value,
    action: impl FnOnce(&mut Session) -> Result<T, String>,
) -> Result<T, String> {
    let handle = request
        .get("handle")
        .and_then(Value::as_u64)
        .ok_or_else(|| "missing Jammer link handle".to_owned())?;
    let mut guard = sessions()
        .lock()
        .map_err(|_| "Score USB transport lock failed".to_owned())?;
    let session = guard
        .get_mut(&handle)
        .ok_or_else(|| "the Jammer USB link is not open".to_owned())?;
    action(session)
}

fn handle_request(request: &Value) -> Result<Value, String> {
    let op = request
        .get("op")
        .and_then(Value::as_str)
        .ok_or_else(|| "missing Score USB transport op".to_owned())?;
    match op {
        "transport_new" => {
            let phone = request
                .get("phone")
                .and_then(Value::as_str)
                .and_then(PhoneKind::parse)
                .ok_or_else(|| "transport_new needs phone to be iPhone or Android".to_owned())?;
            let device_key = request
                .get("device_key")
                .and_then(Value::as_str)
                .unwrap_or_default()
                .to_owned();
            let preferences = TransportPreferences::from_json(
                request
                    .get("preferences")
                    .and_then(Value::as_str)
                    .unwrap_or("{}"),
            );
            let machine =
                TransportMachine::restored(host_os(request), phone, device_key, preferences);
            let session = Session {
                machine,
                reassembler: Reassembler::new(),
            };
            let value = session_value(&session);
            let handle = next_handle();
            sessions()
                .lock()
                .map_err(|_| "Score USB transport lock failed".to_owned())?
                .insert(handle, session);
            Ok(json!({"ok": true, "handle": handle, "session": value}))
        }

        "transport_event" => {
            let event = transport_event(request)?;
            with_session(request, |session| {
                let changed = session.machine.apply(event);
                Ok(json!({"ok": true, "changed": changed, "session": session_value(session)}))
            })
        }

        "transport_set_phone" => {
            let phone = request
                .get("phone")
                .and_then(Value::as_str)
                .and_then(PhoneKind::parse)
                .ok_or_else(|| "transport_set_phone needs phone to be iPhone or Android".to_owned())?;
            with_session(request, |session| {
                let changed = session.machine.set_phone(phone);
                Ok(json!({"ok": true, "changed": changed, "session": session_value(session)}))
            })
        }

        "transport_snapshot" => with_session(request, |session| {
            Ok(json!({"ok": true, "session": session_value(session)}))
        }),

        "transport_close" => {
            let handle = request
                .get("handle")
                .and_then(Value::as_u64)
                .ok_or_else(|| "missing Jammer link handle".to_owned())?;
            let removed = sessions()
                .lock()
                .map_err(|_| "Score USB transport lock failed".to_owned())?
                .remove(&handle);
            Ok(json!({"ok": removed.is_some()}))
        }

        "usbmidi_push" => {
            let bytes = request
                .get("bytes")
                .and_then(bytes_from_json)
                .ok_or_else(|| "usbmidi_push needs a byte array".to_owned())?;
            with_session(request, |session| {
                Ok(match session.reassembler.push(&bytes) {
                    Ok(Some(message)) => json!({
                        "ok": true,
                        "complete": true,
                        "kind": message.kind.as_str(),
                        "message_id": message.message_id,
                        "payload": json_from_bytes(&message.payload),
                    }),
                    Ok(None) => json!({"ok": true, "complete": false}),
                    Err(usbmidi::FrameError::NotMeloPresto) => {
                        // Another instrument's System Exclusive message on
                        // the same port. Not a fault, and not ours.
                        json!({"ok": true, "complete": false, "foreign": true})
                    }
                    Err(error) => json!({
                        "ok": false,
                        "complete": false,
                        "code": DiagnosticCode::UsbMidiFrameRejected.as_str(),
                        "message": error.to_string(),
                    }),
                })
            })
        }

        "usbmidi_reset" => with_session(request, |session| {
            session.reassembler.reset();
            Ok(json!({"ok": true}))
        }),

        "usbmidi_encode" => {
            let bytes = request
                .get("bytes")
                .and_then(bytes_from_json)
                .ok_or_else(|| "usbmidi_encode needs a byte array".to_owned())?;
            let kind = payload_kind(request.get("kind").and_then(Value::as_str))
                .ok_or_else(|| "unknown payload kind".to_owned())?;
            let message_id = request
                .get("message_id")
                .and_then(Value::as_u64)
                .unwrap_or(0) as u16;
            let messages = encode(kind, message_id, &bytes).map_err(|error| error.to_string())?;
            Ok(json!({
                "ok": true,
                "messages": messages.iter().map(|m| json_from_bytes(m)).collect::<Vec<Value>>(),
            }))
        }

        "usbmux_probe" => {
            let mut options = ProbeOptions {
                os: host_os(request),
                ..ProbeOptions::default()
            };
            options.port = request
                .get("port")
                .and_then(Value::as_u64)
                .filter(|port| *port > 0 && *port <= u64::from(u16::MAX))
                .ok_or_else(|| "usbmux_probe needs the Jammer loopback port".to_owned())?
                as u16;
            if let Some(milliseconds) = request.get("timeout_ms").and_then(Value::as_u64) {
                options.timeout = Duration::from_millis(milliseconds.clamp(100, 30_000));
            }
            if let Some(enabled) = request.get("linux_iphone_enabled").and_then(Value::as_bool) {
                options.linux_iphone_enabled = enabled;
            }
            // A test or a support session may point the client at another
            // endpoint; the default is always this operating system's.
            if let Some(address) = request.get("tcp_endpoint").and_then(Value::as_str) {
                options.endpoint = UsbmuxEndpoint::Tcp(
                    address
                        .parse()
                        .map_err(|_| "invalid usbmuxd TCP endpoint".to_owned())?,
                );
            }
            Ok(match probe(&options) {
                ProbeOutcome::Connected { stream, device } => {
                    let is_unix = stream.is_unix();
                    json!({
                        "ok": true,
                        "socket": stream.into_raw_handle(),
                        "is_unix_socket": is_unix,
                        "socket_kind": if is_unix { "unix" } else { "tcp" },
                        "device": {
                            "device_id": device.device_id,
                            "serial_number": device.serial_number,
                            "connection_type": device.connection_type,
                        },
                    })
                }
                ProbeOutcome::Failed { code, fault } => json!({
                    "ok": false,
                    "code": code.as_str(),
                    "diagnostic": diagnostic(code, options.os),
                    "fault": fault.to_string(),
                }),
            })
        }

        "usbmux_release" => {
            let socket = request
                .get("socket")
                .and_then(Value::as_i64)
                .ok_or_else(|| "usbmux_release needs a socket handle".to_owned())?;
            release_socket(socket);
            Ok(json!({"ok": true}))
        }

        "diagnostic" => {
            let code = request
                .get("code")
                .and_then(Value::as_str)
                .and_then(DiagnosticCode::parse)
                .ok_or_else(|| "unknown diagnostic code".to_owned())?;
            Ok(json!({"ok": true, "diagnostic": diagnostic(code, host_os(request))}))
        }

        "catalog" => Ok(json!({"ok": true, "diagnostics": catalog()})),

        "framing" => Ok(json!({
            "ok": true,
            "framing": {
                "sysex_identifier": usbmidi::SYSEX_NON_COMMERCIAL_ID,
                "tag": json_from_bytes(&usbmidi::SCOREWIRE_TAG),
                "version": usbmidi::FRAMING_VERSION,
                "max_payload": usbmidi::MAX_PAYLOAD,
                "max_chunk_payload": usbmidi::MAX_CHUNK_PAYLOAD,
                "min_inter_message_gap_ms": usbmidi::MIN_INTER_MESSAGE_GAP.as_millis() as u64,
            },
            "usbmuxd": {
                "unix_socket": usbmux::USBMUXD_SOCKET_PATH,
                "windows_port": usbmux::USBMUXD_WINDOWS_PORT,
            },
            "states": transport_state_names(),
        })),

        other => Err(format!("unknown Score USB transport op {other}")),
    }
}

fn transport_state_names() -> Vec<&'static str> {
    transport::TransportState::ALL
        .iter()
        .map(|state| state.as_str())
        .collect()
}

/// Closes a socket the caller obtained from `usbmux_probe` but could not
/// use. Ownership of that handle transferred out of this crate, so this is
/// the only way back.
fn release_socket(socket: i64) {
    #[cfg(unix)]
    {
        use std::os::unix::io::FromRawFd;
        if socket >= 0 {
            drop(unsafe { std::os::unix::net::UnixStream::from_raw_fd(socket as i32) });
        }
    }
    #[cfg(windows)]
    {
        use std::os::windows::io::FromRawSocket;
        if socket >= 0 {
            drop(unsafe { std::net::TcpStream::from_raw_socket(socket as u64) });
        }
    }
}

fn output(value: Value) -> *mut c_char {
    let text = serde_json::to_string(&value)
        .unwrap_or_else(|_| "{\"ok\":false,\"message\":\"unserialisable reply\"}".to_owned());
    match CString::new(text) {
        Ok(text) => text.into_raw(),
        Err(_) => std::ptr::null_mut(),
    }
}

// Qt treats a null string as a failure. Cleanup after a panic is best
// effort, and a custom panic payload can itself panic on drop, so guard that.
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

/// The single entry point: a JSON request in, a JSON reply out. The reply
/// must be released with [`melo_score_usb_free`].
#[no_mangle]
pub extern "C" fn melo_score_usb_request(request: *const c_char) -> *mut c_char {
    ffi(|| {
        let result = (|| -> Result<Value, String> {
            if request.is_null() {
                return Err("missing Score USB transport request".into());
            }
            let text = unsafe { CStr::from_ptr(request) }
                .to_str()
                .map_err(|_| "Score USB transport request is not UTF-8".to_owned())?;
            let parsed: Value = serde_json::from_str(text)
                .map_err(|error| format!("invalid Score USB transport request: {error}"))?;
            handle_request(&parsed)
        })();
        match result {
            Ok(value) => output(value),
            Err(message) => output(json!({"ok": false, "message": message})),
        }
    })
}

#[no_mangle]
pub unsafe extern "C" fn melo_score_usb_free(value: *mut c_char) {
    ffi(|| {
        if !value.is_null() {
            drop(unsafe { CString::from_raw(value) });
        }
    })
}

#[cfg(test)]
mod tests;
