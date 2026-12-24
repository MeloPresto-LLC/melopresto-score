// SPDX-License-Identifier: GPL-3.0-only
//! The C surface the Qt controller calls, exercised the way it is called:
//! one JSON request in, one JSON reply out, no Qt event loop.

use super::*;

fn call(request: Value) -> Value {
    let text = CString::new(request.to_string()).unwrap();
    let raw = melo_score_usb_request(text.as_ptr());
    assert!(!raw.is_null(), "the C surface must never return null");
    let reply = unsafe { CStr::from_ptr(raw) }.to_str().unwrap().to_owned();
    unsafe { melo_score_usb_free(raw) };
    serde_json::from_str(&reply).unwrap()
}

fn open_link(phone: &str, preferences: &str) -> u64 {
    let reply = call(json!({
        "op": "transport_new",
        "phone": phone,
        "device_key": "test-device",
        "preferences": preferences,
        "os": "macOS",
    }));
    assert_eq!(reply["ok"], json!(true), "{reply}");
    reply["handle"].as_u64().unwrap()
}

fn close_link(handle: u64) {
    assert_eq!(
        call(json!({"op": "transport_close", "handle": handle}))["ok"],
        json!(true)
    );
}

#[test]
fn a_malformed_request_is_refused_without_panicking() {
    for request in [
        json!({}),
        json!({"op": "nonsense"}),
        json!({"op": "transport_event"}),
        json!({"op": "transport_event", "handle": 999_999, "event": "select_usb"}),
        json!({"op": "transport_new"}),
        json!({"op": "usbmux_probe"}),
        json!({"op": "diagnostic", "code": "not.a.code"}),
    ] {
        let reply = call(request.clone());
        assert_eq!(reply["ok"], json!(false), "{request} -> {reply}");
        assert!(reply["message"].is_string(), "{reply}");
    }
}

#[test]
fn a_null_or_non_json_request_is_refused() {
    let raw = melo_score_usb_request(std::ptr::null());
    let reply: Value =
        serde_json::from_str(unsafe { CStr::from_ptr(raw) }.to_str().unwrap()).unwrap();
    unsafe { melo_score_usb_free(raw) };
    assert_eq!(reply["ok"], json!(false));

    let text = CString::new("{not json").unwrap();
    let raw = melo_score_usb_request(text.as_ptr());
    let reply: Value =
        serde_json::from_str(unsafe { CStr::from_ptr(raw) }.to_str().unwrap()).unwrap();
    unsafe { melo_score_usb_free(raw) };
    assert_eq!(reply["ok"], json!(false));
}

#[test]
fn the_transport_machine_is_driven_entirely_through_json() {
    let handle = open_link("iPhone", "{}");
    let snapshot = |reply: &Value| reply["session"]["snapshot"].clone();

    let opened = call(json!({"op": "transport_snapshot", "handle": handle}));
    assert_eq!(snapshot(&opened)["state"], json!("Disconnected"));
    assert_eq!(snapshot(&opened)["selected_transport"], json!("None"));

    let selected = call(json!({"op": "transport_event", "handle": handle, "event": "select_usb"}));
    assert_eq!(selected["changed"], json!(true));
    assert_eq!(
        snapshot(&selected)["state"],
        json!("USB_CableDetected_ActionRequired")
    );
    assert_eq!(snapshot(&selected)["wifi_socket_permitted"], json!(false));

    let verified = call(
        json!({"op": "transport_event", "handle": handle, "event": "usb_link_verified"}),
    );
    assert_eq!(snapshot(&verified)["state"], json!("USB_Connected"));
    assert_eq!(snapshot(&verified)["active_transport"], json!("USB"));

    let dropped = call(
        json!({"op": "transport_event", "handle": handle, "event": "usb_cable_unplugged"}),
    );
    assert_eq!(
        snapshot(&dropped)["state"],
        json!("Transport_Mismatch_Blocked")
    );
    assert_eq!(snapshot(&dropped)["selected_transport"], json!("USB"));
    assert_eq!(snapshot(&dropped)["wifi_socket_permitted"], json!(false));
    assert_eq!(
        snapshot(&dropped)["diagnostic"]["code"],
        json!("transport.usb-disconnected")
    );
    assert_eq!(
        snapshot(&dropped)["actions"],
        json!(["RetryUsb", "SwitchToWifi"])
    );

    close_link(handle);
    assert_eq!(
        call(json!({"op": "transport_snapshot", "handle": handle}))["ok"],
        json!(false),
        "a closed handle is gone"
    );
}

#[test]
fn an_event_that_needs_a_named_reason_refuses_an_unnamed_one() {
    let handle = open_link("Android", "{}");
    call(json!({"op": "transport_event", "handle": handle, "event": "select_usb"}));
    let reply = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "usb_cable_unusable",
    }));
    assert_eq!(reply["ok"], json!(false), "{reply}");
    let reply = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "usb_cable_unusable",
        "code": "usbmidi.android-usb-mode-charging",
    }));
    assert_eq!(reply["ok"], json!(true));
    assert_eq!(
        reply["session"]["snapshot"]["diagnostic"]["message"],
        json!("The Android phone is connected for charging only. On the phone, open Android USB Preferences and choose MIDI.")
    );
    close_link(handle);
}

#[test]
fn the_remembered_transport_round_trips_through_the_json_surface() {
    let handle = open_link("iPhone", "{}");
    call(json!({"op": "transport_event", "handle": handle, "event": "select_usb"}));
    let stored = call(json!({"op": "transport_snapshot", "handle": handle}))["session"]
        ["preferences"]
        .as_str()
        .unwrap()
        .to_owned();
    close_link(handle);
    assert!(stored.contains("test-device"), "{stored}");

    let restored = open_link("iPhone", &stored);
    let reply = call(json!({"op": "transport_snapshot", "handle": restored}));
    assert_eq!(
        reply["session"]["snapshot"]["selected_transport"],
        json!("USB"),
        "a restart comes back on the remembered transport"
    );
    close_link(restored);
}

#[test]
fn usb_midi_payloads_round_trip_through_the_json_surface() {
    let handle = open_link("Android", "{}");
    let payload: Vec<u8> = (0..600u32).map(|index| (index % 256) as u8).collect();
    let encoded = call(json!({
        "op": "usbmidi_encode",
        "kind": "SnapshotJson",
        "message_id": 21,
        "bytes": payload,
    }));
    assert_eq!(encoded["ok"], json!(true), "{encoded}");
    let messages = encoded["messages"].as_array().unwrap().clone();
    assert!(messages.len() >= 3);

    let mut complete = None;
    for message in &messages {
        let reply = call(json!({
            "op": "usbmidi_push",
            "handle": handle,
            "bytes": message,
        }));
        assert_eq!(reply["ok"], json!(true), "{reply}");
        if reply["complete"] == json!(true) {
            complete = Some(reply);
        }
    }
    let complete = complete.expect("the last chunk completes the message");
    assert_eq!(complete["kind"], json!("SnapshotJson"));
    assert_eq!(complete["message_id"], json!(21));
    assert_eq!(complete["payload"], json!(payload));
    close_link(handle);
}

#[test]
fn a_foreign_system_exclusive_message_is_reported_as_not_ours() {
    let handle = open_link("Android", "{}");
    let reply = call(json!({
        "op": "usbmidi_push",
        "handle": handle,
        "bytes": [0xF0, 0x41, 0x10, 0x42, 0x12, 0xF7],
    }));
    assert_eq!(reply["ok"], json!(true), "another instrument is not a fault");
    assert_eq!(reply["foreign"], json!(true));
    assert_eq!(reply["complete"], json!(false));
    close_link(handle);
}

#[test]
fn a_damaged_message_reports_the_frame_rejected_code() {
    let handle = open_link("Android", "{}");
    let encoded = call(json!({
        "op": "usbmidi_encode",
        "bytes": [1, 2, 3, 4, 5],
    }));
    let mut message: Vec<u8> = encoded["messages"][0]
        .as_array()
        .unwrap()
        .iter()
        .map(|byte| byte.as_u64().unwrap() as u8)
        .collect();
    let index = message.len() - 7;
    message[index] ^= 0x01;
    let reply = call(json!({"op": "usbmidi_push", "handle": handle, "bytes": message}));
    assert_eq!(reply["ok"], json!(false));
    assert_eq!(reply["code"], json!("usbmidi.frame-rejected"));
    close_link(handle);
}

#[test]
fn resetting_the_reassembler_drops_a_partial_message() {
    let handle = open_link("Android", "{}");
    let encoded = call(json!({"op": "usbmidi_encode", "bytes": vec![7u8; 500]}));
    let first = encoded["messages"][0].clone();
    call(json!({"op": "usbmidi_push", "handle": handle, "bytes": first}));
    assert_eq!(
        call(json!({"op": "transport_snapshot", "handle": handle}))["session"]["reassembling"],
        json!(true)
    );
    call(json!({"op": "usbmidi_reset", "handle": handle}));
    assert_eq!(
        call(json!({"op": "transport_snapshot", "handle": handle}))["session"]["reassembling"],
        json!(false)
    );
    close_link(handle);
}

#[test]
fn the_probe_reports_a_named_diagnostic_when_nothing_is_listening() {
    let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let address = listener.local_addr().unwrap();
    drop(listener);
    let reply = call(json!({
        "op": "usbmux_probe",
        "port": 50607,
        "os": "Windows",
        "timeout_ms": 500,
        "tcp_endpoint": address.to_string(),
    }));
    assert_eq!(reply["ok"], json!(false), "{reply}");
    assert_eq!(reply["code"], json!("usbmux.windows-apple-devices-missing"));
    assert_eq!(
        reply["diagnostic"]["remediation"]["kind"],
        json!("OpenMicrosoftStore")
    );
    assert_eq!(
        reply["diagnostic"]["remediation"]["payload"],
        json!(diagnostics::APPLE_DEVICES_STORE_URI)
    );
}

#[test]
fn the_probe_refuses_an_absent_or_impossible_port() {
    for port in [json!(0), json!(70_000), json!("1234")] {
        let reply = call(json!({"op": "usbmux_probe", "port": port}));
        assert_eq!(reply["ok"], json!(false), "{port} -> {reply}");
    }
}

#[test]
fn the_catalog_and_the_framing_constants_are_published_for_the_documentation() {
    let reply = call(json!({"op": "catalog"}));
    let rows = reply["diagnostics"].as_array().unwrap();
    assert!(rows.len() >= 24, "{} rows", rows.len());
    for row in rows {
        assert!(row["code"].is_string());
        assert!(row["message"].as_str().unwrap().ends_with('.'));
    }

    let framing = call(json!({"op": "framing"}));
    assert_eq!(framing["framing"]["sysex_identifier"], json!(0x7D));
    assert_eq!(framing["framing"]["version"], json!(1));
    assert_eq!(framing["framing"]["max_chunk_payload"], json!(224));
    assert_eq!(framing["framing"]["min_inter_message_gap_ms"], json!(3));
    assert_eq!(framing["usbmuxd"]["windows_port"], json!(27015));
    assert_eq!(framing["usbmuxd"]["unix_socket"], json!("/var/run/usbmuxd"));
    assert_eq!(
        framing["states"],
        json!([
            "Disconnected",
            "USB_CableDetected_ActionRequired",
            "USB_Connected",
            "WiFi_Connected",
            "Transport_Mismatch_Blocked"
        ])
    );
}

#[test]
fn releasing_a_socket_handle_that_was_never_opened_is_harmless() {
    assert_eq!(
        call(json!({"op": "usbmux_release", "socket": -1}))["ok"],
        json!(true)
    );
}

#[test]
fn staff_confirmation_events_drive_the_machine_through_json() {
    let handle = open_link("Android", "{}");
    call(json!({"op": "transport_event", "handle": handle, "event": "select_usb"}));

    let pending = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "staff_confirmation_pending",
    }));
    assert_eq!(pending["ok"], json!(true));
    assert_eq!(
        pending["session"]["snapshot"]["state"],
        json!("USB_CableDetected_ActionRequired")
    );
    assert_eq!(pending["session"]["snapshot"]["connecting"], json!(true));

    let failed = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "staff_confirmation_failed",
    }));
    assert_eq!(failed["ok"], json!(true));
    assert_eq!(
        failed["session"]["snapshot"]["state"],
        json!("USB_CableDetected_ActionRequired")
    );
    assert_eq!(failed["session"]["snapshot"]["connecting"], json!(false));
    assert_eq!(
        failed["session"]["snapshot"]["diagnostic"]["code"],
        json!("transport.staff-confirmation-required")
    );

    let verified = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "usb_link_verified",
    }));
    assert_eq!(verified["session"]["snapshot"]["state"], json!("USB_Connected"));

    let later_failed = call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "staff_confirmation_failed",
    }));
    assert_eq!(
        later_failed["session"]["snapshot"]["state"],
        json!("USB_CableDetected_ActionRequired")
    );
    assert_eq!(
        later_failed["session"]["snapshot"]["active_transport"],
        json!("None")
    );

    close_link(handle);
}

#[test]
fn transport_set_phone_switches_platform_and_clears_apple_devices_copy_through_json() {
    let reply = call(json!({
        "op": "transport_new",
        "phone": "iPhone",
        "device_key": "win-android-test",
        "preferences": "{}",
        "os": "Windows",
    }));
    assert_eq!(reply["ok"], json!(true), "{reply}");
    let handle = reply["handle"].as_u64().unwrap();

    call(json!({"op": "transport_event", "handle": handle, "event": "select_usb"}));
    call(json!({
        "op": "transport_event",
        "handle": handle,
        "event": "usb_cable_unusable",
        "code": "usbmux.windows-apple-devices-missing",
    }));

    let updated = call(json!({
        "op": "transport_set_phone",
        "handle": handle,
        "phone": "Android",
    }));
    assert_eq!(updated["ok"], json!(true), "{updated}");
    assert_eq!(updated["changed"], json!(true));
    assert_eq!(updated["session"]["snapshot"]["phone"], json!("Android"));
    assert_eq!(
        updated["session"]["snapshot"]["diagnostic"]["code"],
        json!("transport.usb-selected-waiting")
    );
    close_link(handle);
}
