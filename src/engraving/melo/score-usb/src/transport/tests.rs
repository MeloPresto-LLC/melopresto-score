// SPDX-License-Identifier: GPL-3.0-only
//! The transition table and the invariants that outrank it.

use super::*;
use crate::diagnostics::RemediationKind;

fn iphone() -> TransportMachine {
    TransportMachine::new(HostOs::MacOs, PhoneKind::Iphone, "iphone-13-pro")
}

fn android() -> TransportMachine {
    TransportMachine::new(HostOs::Linux, PhoneKind::Android, "galaxy-z-fold")
}

/// Walks a machine to `USB_Connected` the only way that is allowed: a
/// verified MIDI-CI exchange on a selected USB transport.
fn connected_over_usb() -> TransportMachine {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::CableAttached);
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::UsbConnected);
    machine
}

fn connected_over_wifi() -> TransportMachine {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectWifi);
    machine.apply(TransportEvent::WifiPaired);
    assert_eq!(machine.state(), TransportState::WifiConnected);
    machine
}

// --- The five state names ---------------------------------------------

#[test]
fn exactly_five_states_exist_with_the_specified_names() {
    let names: Vec<&str> = TransportState::ALL.iter().map(|s| s.as_str()).collect();
    assert_eq!(
        names,
        vec![
            "Disconnected",
            "USB_CableDetected_ActionRequired",
            "USB_Connected",
            "WiFi_Connected",
            "Transport_Mismatch_Blocked",
        ]
    );
    for state in TransportState::ALL {
        assert_eq!(TransportState::parse(state.as_str()), Some(*state));
    }
}

#[test]
fn usb_connecting_is_a_condition_and_not_a_sixth_state() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    assert!(machine.connecting(), "selecting USB starts the short wait");
    assert!(
        TransportState::ALL.contains(&machine.state()),
        "the transient condition still reports one of the five states"
    );
    assert_eq!(
        machine.state(),
        TransportState::UsbCableDetectedActionRequired
    );
}

#[test]
fn the_selected_transport_is_stored_separately_from_the_state() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    assert_eq!(machine.state(), TransportState::TransportMismatchBlocked);
    assert_eq!(
        machine.selected(),
        SelectedTransport::Usb,
        "USB stays the selected transport across a drop"
    );
    assert_eq!(
        machine.active(),
        SelectedTransport::None,
        "nothing is carrying notes while blocked"
    );
}

// --- Transition table, UX specification section 4.2 ---------------------

#[test]
fn disconnected_plus_select_usb_plus_verified_reaches_usb_connected() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::UsbConnected);
    assert_eq!(machine.active(), SelectedTransport::Usb);
    assert!(machine.diagnostic_code().is_none());
}

#[test]
fn disconnected_plus_select_usb_with_an_unusable_cable_requires_action() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxDeviceNotTrusted,
    ));
    assert_eq!(
        machine.state(),
        TransportState::UsbCableDetectedActionRequired
    );
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::UsbmuxDeviceNotTrusted),
        "the state always carries one specific, named reason"
    );
    assert!(machine.cable_present());
}

#[test]
fn disconnected_plus_select_usb_with_no_cable_after_a_short_wait_requires_action() {
    let mut machine = android();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbNoCableAfterWait(
        PhoneKind::Android.cable_not_detected(),
    ));
    assert_eq!(
        machine.state(),
        TransportState::UsbCableDetectedActionRequired
    );
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::UsbMidiCableNotDetected)
    );
    assert!(!machine.cable_present());
}

#[test]
fn disconnected_plus_select_wifi_plus_paired_reaches_wifi_connected() {
    let machine = connected_over_wifi();
    assert_eq!(machine.active(), SelectedTransport::Wifi);
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
}

#[test]
fn action_required_clears_to_usb_connected_without_a_tap() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxDeviceNotTrusted,
    ));
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::UsbConnected);
    assert!(machine.diagnostic_code().is_none());
}

#[test]
fn action_required_plus_switch_to_wifi_is_an_explicit_user_action() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxJammerNotListening,
    ));
    assert!(!machine.wifi_socket_permitted());
    machine.apply(TransportEvent::SwitchToWifi);
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
    assert!(machine.wifi_socket_permitted());
    machine.apply(TransportEvent::WifiPaired);
    assert_eq!(machine.state(), TransportState::WifiConnected);
}

#[test]
fn usb_connected_plus_cable_unplugged_blocks_immediately() {
    let mut machine = connected_over_usb();
    let moved = machine.apply(TransportEvent::UsbCableUnplugged);
    assert!(moved);
    assert_eq!(machine.state(), TransportState::TransportMismatchBlocked);
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::TransportUsbDisconnected)
    );
    assert_ne!(machine.state(), TransportState::Disconnected);
    assert_ne!(machine.state(), TransportState::WifiConnected);
}

#[test]
fn usb_connected_plus_transport_error_blocks_and_keeps_the_named_cause() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbTransportError(
        DiagnosticCode::UsbmuxDaemonNotReachable,
    ));
    assert_eq!(machine.state(), TransportState::TransportMismatchBlocked);
    let snapshot = machine.snapshot();
    assert_eq!(
        snapshot.diagnostic.unwrap().code,
        DiagnosticCode::TransportUsbDisconnected.as_str(),
        "the persistent message is always \"USB disconnected\""
    );
    assert_eq!(
        snapshot.diagnostic_cause,
        Some(DiagnosticCode::UsbmuxDaemonNotReachable.as_str()),
        "the named cause survives alongside it"
    );
}

#[test]
fn usb_connected_plus_select_wifi_segment_is_a_deliberate_switch_not_a_block() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::SelectWifi);
    assert_ne!(
        machine.state(),
        TransportState::TransportMismatchBlocked,
        "a deliberate user switch is not a block"
    );
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
    machine.apply(TransportEvent::WifiPaired);
    assert_eq!(machine.state(), TransportState::WifiConnected);
}

#[test]
fn blocked_recovers_to_usb_connected_when_the_cable_returns_and_verifies() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    machine.apply(TransportEvent::CableAttached);
    assert_eq!(
        machine.state(),
        TransportState::TransportMismatchBlocked,
        "cable presence alone does not clear the block"
    );
    assert!(machine.connecting());
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::UsbConnected);
    assert!(machine.diagnostic_code().is_none());
}

#[test]
fn blocked_plus_retry_usb_resolves_to_connected_or_to_a_named_reason() {
    let mut blocked = connected_over_usb();
    blocked.apply(TransportEvent::UsbCableUnplugged);

    let mut recovers = blocked.clone();
    recovers.apply(TransportEvent::RetryUsb);
    assert_eq!(
        recovers.state(),
        TransportState::UsbCableDetectedActionRequired
    );
    recovers.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(recovers.state(), TransportState::UsbConnected);

    let mut still_failing = blocked;
    still_failing.apply(TransportEvent::RetryUsb);
    still_failing.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxJammerNotListening,
    ));
    assert_eq!(
        still_failing.state(),
        TransportState::UsbCableDetectedActionRequired
    );
    assert_eq!(
        still_failing.diagnostic_code(),
        Some(DiagnosticCode::UsbmuxJammerNotListening)
    );
    assert_eq!(still_failing.selected(), SelectedTransport::Usb);
}

#[test]
fn blocked_plus_switch_to_wifi_is_the_only_exit_to_wifi() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    for event in [
        TransportEvent::CableAttached,
        TransportEvent::CableDetached,
        TransportEvent::CheckAgain,
        TransportEvent::WifiPaired,
        TransportEvent::WifiDropped,
        TransportEvent::UsbCableUnplugged,
    ] {
        machine.apply(event);
        assert_ne!(
            machine.state(),
            TransportState::WifiConnected,
            "{event:?} must not reach Wi-Fi from a blocked USB link"
        );
        assert!(!machine.wifi_socket_permitted(), "{event:?}");
    }
    machine.apply(TransportEvent::SwitchToWifi);
    machine.apply(TransportEvent::WifiPaired);
    assert_eq!(machine.state(), TransportState::WifiConnected);
}

#[test]
fn wifi_connected_plus_a_plugged_cable_offers_usb_without_forcing_it() {
    let mut machine = connected_over_wifi();
    machine.apply(TransportEvent::CableAttached);
    assert_eq!(
        machine.state(),
        TransportState::WifiConnected,
        "the pill stays Wi-Fi"
    );
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
    assert!(machine.usb_offer(), "the Use USB offer flag is exposed");
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::TransportUsbCableDetectedOffer)
    );
    assert!(machine.actions().contains(&Action::UseUsb));
}

#[test]
fn wifi_connected_plus_use_usb_switches_to_usb_deliberately() {
    let mut machine = connected_over_wifi();
    machine.apply(TransportEvent::CableAttached);
    machine.apply(TransportEvent::UseUsb);
    assert_eq!(machine.selected(), SelectedTransport::Usb);
    assert!(!machine.wifi_socket_permitted());
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::UsbConnected);
}

#[test]
fn wifi_connected_plus_wifi_dropped_disconnects_and_offers_usb_if_cabled() {
    let mut cabled = connected_over_wifi();
    cabled.apply(TransportEvent::CableAttached);
    cabled.apply(TransportEvent::WifiDropped);
    assert_eq!(cabled.state(), TransportState::Disconnected);
    assert_eq!(cabled.selected(), SelectedTransport::Wifi);
    assert!(cabled.usb_offer());

    let mut bare = connected_over_wifi();
    bare.apply(TransportEvent::WifiDropped);
    assert_eq!(bare.state(), TransportState::Disconnected);
    assert!(!bare.usb_offer(), "no cable, no offer");
    assert_eq!(
        bare.diagnostic_code(),
        Some(DiagnosticCode::TransportWifiDisconnected)
    );
}

#[test]
fn disconnect_from_any_state_returns_to_disconnected() {
    for build in [
        (|| iphone()) as fn() -> TransportMachine,
        connected_over_usb,
        connected_over_wifi,
        || {
            let mut machine = connected_over_usb();
            machine.apply(TransportEvent::UsbCableUnplugged);
            machine
        },
        || {
            let mut machine = iphone();
            machine.apply(TransportEvent::SelectUsb);
            machine.apply(TransportEvent::UsbCableUnusable(
                DiagnosticCode::UsbmuxChargeOnlyCable,
            ));
            machine
        },
    ] {
        let mut machine = build();
        machine.apply(TransportEvent::Disconnect);
        assert_eq!(machine.state(), TransportState::Disconnected);
        assert_eq!(machine.selected(), SelectedTransport::None);
        assert_eq!(machine.active(), SelectedTransport::None);
        assert!(!machine.wifi_socket_permitted());
        assert!(!machine.usb_listener_permitted());
    }
}

// --- Zero silent fallback ----------------------------------------------

#[test]
fn no_usb_failure_whatsoever_opens_a_wifi_socket() {
    let failures = [
        TransportEvent::UsbCableUnplugged,
        TransportEvent::CableDetached,
        TransportEvent::UsbTransportError(DiagnosticCode::UsbmuxDaemonNotReachable),
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbmuxDeviceNotTrusted),
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbmuxWindowsAppleDevicesMissing),
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbmuxLinuxSandboxBlocked),
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbMidiAndroidUsbModeCharging),
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbMidiLinuxAlsaPermission),
        TransportEvent::UsbNoCableAfterWait(DiagnosticCode::UsbmuxCableNotDetected),
        TransportEvent::UsbTransportError(DiagnosticCode::UsbMidiFrameRejected),
    ];
    for failure in failures {
        for start in [
            (|| {
                let mut machine = iphone();
                machine.apply(TransportEvent::SelectUsb);
                machine
            }) as fn() -> TransportMachine,
            connected_over_usb,
        ] {
            let mut machine = start();
            machine.apply(failure);
            assert_eq!(
                machine.selected(),
                SelectedTransport::Usb,
                "{failure:?} must leave USB selected"
            );
            assert!(
                !machine.wifi_socket_permitted(),
                "{failure:?} must not permit a Wi-Fi socket"
            );
            assert_ne!(
                machine.state(),
                TransportState::WifiConnected,
                "{failure:?}"
            );
            assert_ne!(machine.active(), SelectedTransport::Wifi, "{failure:?}");
        }
    }
}

#[test]
fn a_wifi_pairing_reply_is_ignored_while_usb_is_selected() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    machine.apply(TransportEvent::WifiPaired);
    assert_eq!(
        machine.state(),
        TransportState::TransportMismatchBlocked,
        "a stale Wi-Fi worker cannot connect behind the user's back"
    );
}

#[test]
fn a_usb_verification_is_ignored_while_wifi_is_selected() {
    let mut machine = connected_over_wifi();
    machine.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(machine.state(), TransportState::WifiConnected);
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
}

#[test]
fn a_dropped_usb_link_never_reports_plain_disconnected() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    assert_ne!(machine.state(), TransportState::Disconnected);
    // ...and repeated drops keep it blocked rather than decaying.
    for _ in 0..5 {
        machine.apply(TransportEvent::UsbCableUnplugged);
        assert_eq!(machine.state(), TransportState::TransportMismatchBlocked);
    }
}

#[test]
fn every_state_reachable_from_every_event_stays_inside_the_five_states() {
    let events = [
        TransportEvent::SelectUsb,
        TransportEvent::SelectWifi,
        TransportEvent::UsbLinkVerified,
        TransportEvent::StaffConfirmationPending,
        TransportEvent::StaffConfirmationFailed,
        TransportEvent::UsbCableUnusable(DiagnosticCode::UsbmuxDeviceNotTrusted),
        TransportEvent::UsbNoCableAfterWait(DiagnosticCode::UsbmuxCableNotDetected),
        TransportEvent::UsbCableUnplugged,
        TransportEvent::UsbTransportError(DiagnosticCode::UsbMidiFrameRejected),
        TransportEvent::CableAttached,
        TransportEvent::CableDetached,
        TransportEvent::WifiPaired,
        TransportEvent::WifiDropped,
        TransportEvent::RetryUsb,
        TransportEvent::SwitchToWifi,
        TransportEvent::CheckAgain,
        TransportEvent::UseUsb,
        TransportEvent::Disconnect,
    ];
    // Exhaustive over every (reachable state, event) pair, two events deep.
    for first in events {
        for second in events {
            let mut machine = iphone();
            machine.apply(first);
            machine.apply(second);
            assert!(TransportState::ALL.contains(&machine.state()));
            if machine.state() == TransportState::WifiConnected {
                assert_eq!(
                    machine.selected(),
                    SelectedTransport::Wifi,
                    "{first:?} then {second:?} reached Wi-Fi without the user choosing it"
                );
            }
            if machine.state() == TransportState::UsbConnected {
                assert_eq!(machine.selected(), SelectedTransport::Usb);
            }
        }
    }
}

// --- Actions ------------------------------------------------------------

#[test]
fn blocked_offers_exactly_retry_usb_and_switch_to_wifi() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::UsbCableUnplugged);
    assert_eq!(
        machine.actions(),
        vec![Action::RetryUsb, Action::SwitchToWifi]
    );
}

#[test]
fn action_required_offers_a_retry_a_recheck_and_the_explicit_wifi_switch() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxDeviceNotTrusted,
    ));
    assert_eq!(
        machine.actions(),
        vec![Action::RetryUsb, Action::CheckAgain, Action::SwitchToWifi]
    );
}

#[test]
fn a_connected_state_offers_only_disconnect_plus_any_standing_offer() {
    assert_eq!(connected_over_usb().actions(), vec![Action::Disconnect]);
    let mut wifi = connected_over_wifi();
    assert_eq!(wifi.actions(), vec![Action::Disconnect]);
    wifi.apply(TransportEvent::CableAttached);
    assert_eq!(wifi.actions(), vec![Action::Disconnect, Action::UseUsb]);
}

// --- Persistence --------------------------------------------------------

#[test]
fn the_last_selected_transport_is_remembered_per_device() {
    let mut iphone_machine = iphone();
    iphone_machine.apply(TransportEvent::SelectUsb);
    let mut preferences = iphone_machine.preferences().clone();
    preferences.remember("galaxy-z-fold", SelectedTransport::Wifi);

    assert_eq!(preferences.recall("iphone-13-pro"), SelectedTransport::Usb);
    assert_eq!(preferences.recall("galaxy-z-fold"), SelectedTransport::Wifi);
    assert_eq!(preferences.recall("unknown-phone"), SelectedTransport::None);

    let stored = preferences.to_json();
    assert_eq!(TransportPreferences::from_json(&stored), preferences);
    assert_eq!(
        TransportPreferences::from_json("not json at all").recall("iphone-13-pro"),
        SelectedTransport::None,
        "a corrupt store must not pick a transport for the user"
    );
}

#[test]
fn a_restart_restores_usb_and_never_starts_on_wifi_because_usb_is_unavailable() {
    let mut preferences = TransportPreferences::default();
    preferences.remember("iphone-13-pro", SelectedTransport::Usb);
    let mut machine = TransportMachine::restored(
        HostOs::Windows,
        PhoneKind::Iphone,
        "iphone-13-pro",
        preferences,
    );
    assert_eq!(machine.selected(), SelectedTransport::Usb);
    assert!(!machine.wifi_socket_permitted());
    assert_eq!(
        machine.state(),
        TransportState::UsbCableDetectedActionRequired
    );

    // Even the worst USB answer keeps the restored selection on USB.
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxWindowsAppleDevicesMissing,
    ));
    assert_eq!(machine.selected(), SelectedTransport::Usb);
    assert!(!machine.wifi_socket_permitted());
    assert_eq!(
        machine.snapshot().diagnostic.unwrap().remediation.kind,
        RemediationKind::OpenMicrosoftStore
    );
}

#[test]
fn a_restart_restores_wifi_only_when_wifi_was_the_users_choice() {
    let mut preferences = TransportPreferences::default();
    preferences.remember("iphone-13-pro", SelectedTransport::Wifi);
    let machine = TransportMachine::restored(
        HostOs::MacOs,
        PhoneKind::Iphone,
        "iphone-13-pro",
        preferences,
    );
    assert_eq!(machine.selected(), SelectedTransport::Wifi);
    assert_eq!(machine.state(), TransportState::Disconnected);
    assert!(machine.wifi_socket_permitted());
}

#[test]
fn a_restart_with_nothing_remembered_selects_nothing() {
    let machine = TransportMachine::restored(
        HostOs::Linux,
        PhoneKind::Android,
        "galaxy-z-fold",
        TransportPreferences::default(),
    );
    assert_eq!(machine.selected(), SelectedTransport::None);
    assert_eq!(machine.state(), TransportState::Disconnected);
    assert!(!machine.wifi_socket_permitted());
    assert!(!machine.usb_listener_permitted());
}

#[test]
fn an_explicit_disconnect_keeps_the_remembered_transport_for_the_next_launch() {
    let mut machine = connected_over_usb();
    machine.apply(TransportEvent::Disconnect);
    assert_eq!(
        machine.preferences().recall("iphone-13-pro"),
        SelectedTransport::Usb
    );
}

// --- Snapshot shape -----------------------------------------------------

#[test]
fn the_snapshot_carries_everything_the_view_binds_to() {
    let mut machine = iphone();
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxDeviceNotTrusted,
    ));
    let snapshot = machine.snapshot();
    assert_eq!(snapshot.state, "USB_CableDetected_ActionRequired");
    assert_eq!(snapshot.selected_transport, "USB");
    assert_eq!(snapshot.active_transport, "None");
    assert_eq!(snapshot.phone, "iPhone");
    assert!(!snapshot.wifi_socket_permitted);
    assert!(snapshot.usb_listener_permitted);
    let diagnostic = snapshot.diagnostic.unwrap();
    assert_eq!(diagnostic.code, "usbmux.device-not-trusted");
    assert_eq!(diagnostic.os, "macOS");
    assert_eq!(diagnostic.transport, "usbmuxd");
    assert_eq!(diagnostic.remediation.kind, RemediationKind::CheckAgain);
    assert!(snapshot
        .actions
        .iter()
        .all(|action| ["RetryUsb", "SwitchToWifi", "CheckAgain", "Disconnect", "UseUsb"]
            .contains(action)));
}

#[test]
fn applying_an_event_that_changes_nothing_reports_no_movement() {
    let mut machine = connected_over_usb();
    assert!(!machine.apply(TransportEvent::UsbLinkVerified));
    assert!(machine.apply(TransportEvent::UsbCableUnplugged));
}

#[test]
fn staff_confirmation_pending_and_failed_keep_pill_out_of_connected_and_leave_connected() {
    // USB: pending stays waiting (not connected), failure stays action-required,
    // success reaches USB_Connected, later failure leaves USB_Connected without
    // permitting Wi-Fi.
    let mut usb = iphone();
    usb.apply(TransportEvent::SelectUsb);
    usb.apply(TransportEvent::StaffConfirmationPending);
    assert_eq!(usb.state(), TransportState::UsbCableDetectedActionRequired);
    assert!(usb.connecting());
    assert_eq!(usb.active(), SelectedTransport::None);

    usb.apply(TransportEvent::StaffConfirmationFailed);
    assert_eq!(usb.state(), TransportState::UsbCableDetectedActionRequired);
    assert!(!usb.connecting());
    assert_eq!(usb.active(), SelectedTransport::None);
    assert_eq!(
        usb.diagnostic_code(),
        Some(DiagnosticCode::TransportStaffConfirmationRequired)
    );
    assert!(!usb.wifi_socket_permitted());
    assert!(usb.usb_listener_permitted());

    usb.apply(TransportEvent::StaffConfirmationPending);
    assert!(usb.connecting());
    assert_eq!(
        usb.diagnostic_code(),
        Some(DiagnosticCode::TransportUsbSelectedWaiting)
    );

    usb.apply(TransportEvent::UsbLinkVerified);
    assert_eq!(usb.state(), TransportState::UsbConnected);
    assert_eq!(usb.active(), SelectedTransport::Usb);

    usb.apply(TransportEvent::StaffConfirmationFailed);
    assert_eq!(usb.state(), TransportState::UsbCableDetectedActionRequired);
    assert_eq!(usb.active(), SelectedTransport::None);
    assert!(!usb.connecting());
    assert_eq!(
        usb.diagnostic_code(),
        Some(DiagnosticCode::TransportStaffConfirmationRequired)
    );
    assert!(!usb.wifi_socket_permitted());

    // Wi-Fi: pending stays disconnected/connecting, failure surfaces diagnostic,
    // success reaches WiFi_Connected, later failure leaves WiFi_Connected.
    let mut wifi = iphone();
    wifi.apply(TransportEvent::SelectWifi);
    wifi.apply(TransportEvent::StaffConfirmationPending);
    assert_eq!(wifi.state(), TransportState::Disconnected);
    assert!(wifi.connecting());
    assert_eq!(wifi.active(), SelectedTransport::None);

    wifi.apply(TransportEvent::StaffConfirmationFailed);
    assert_eq!(wifi.state(), TransportState::Disconnected);
    assert!(!wifi.connecting());
    assert_eq!(
        wifi.diagnostic_code(),
        Some(DiagnosticCode::TransportStaffConfirmationRequired)
    );

    wifi.apply(TransportEvent::WifiPaired);
    assert_eq!(wifi.state(), TransportState::WifiConnected);
    assert_eq!(wifi.active(), SelectedTransport::Wifi);

    wifi.apply(TransportEvent::StaffConfirmationFailed);
    assert_eq!(wifi.state(), TransportState::Disconnected);
    assert_eq!(wifi.active(), SelectedTransport::None);
    assert_eq!(
        wifi.diagnostic_code(),
        Some(DiagnosticCode::TransportStaffConfirmationRequired)
    );
}

#[test]
fn android_never_shows_apple_devices_copy_and_set_phone_clears_stale_usbmux_diagnostic() {
    let mut machine = TransportMachine::new(HostOs::Windows, PhoneKind::Iphone, "win-usb");
    machine.apply(TransportEvent::SelectUsb);
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxWindowsAppleDevicesMissing,
    ));
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::UsbmuxWindowsAppleDevicesMissing)
    );

    // Switching the detected platform to Android clears stale iPhone/Apple Devices copy.
    assert!(machine.set_phone(PhoneKind::Android));
    let snapshot = machine.snapshot();
    assert_eq!(snapshot.phone, "Android");
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::TransportUsbSelectedWaiting)
    );
    assert!(machine.connecting());
    assert!(
        !snapshot
            .diagnostic
            .as_ref()
            .unwrap()
            .message
            .contains("Apple Devices")
    );

    // An Android session must never accept an iPhone/usbmux diagnostic.
    machine.apply(TransportEvent::UsbCableUnusable(
        DiagnosticCode::UsbmuxWindowsAppleDevicesMissing,
    ));
    assert_eq!(
        machine.diagnostic_code(),
        Some(DiagnosticCode::TransportUsbSelectedWaiting)
    );
    assert_ne!(
        machine.snapshot().diagnostic.unwrap().remediation.kind,
        RemediationKind::OpenMicrosoftStore
    );
}
