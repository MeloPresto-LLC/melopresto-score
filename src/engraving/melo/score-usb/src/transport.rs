// SPDX-License-Identifier: GPL-3.0-only
//! The explicit active-transport state machine, with zero silent fallback.
//!
//! Five states are exposed, and only five. "USB connecting" and "Wi-Fi
//! pairing" are transient *conditions* carried alongside a state, never a
//! sixth state: the approved UX specification fixes the five names a user
//! and a screen reader may ever hear.
//!
//! The one rule the whole module exists to enforce: while USB is the
//! selected transport, Score opens no Wi-Fi socket. A dropped cable goes to
//! `Transport_Mismatch_Blocked` immediately — never to `Disconnected`, which
//! could be mistaken for an ordinary disconnect and invite an implicit
//! Wi-Fi reconnect, and never to Wi-Fi. Only a deliberate "Switch to Wi-Fi"
//! grants Wi-Fi, and a deliberate switch is not a block.

use crate::diagnostics::{diagnostic, Diagnostic, DiagnosticCode, HostOs};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

/// The five exposed states, named exactly as the UX specification names them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum TransportState {
    Disconnected,
    UsbCableDetectedActionRequired,
    UsbConnected,
    WifiConnected,
    TransportMismatchBlocked,
}

impl TransportState {
    pub const ALL: &'static [TransportState] = &[
        Self::Disconnected,
        Self::UsbCableDetectedActionRequired,
        Self::UsbConnected,
        Self::WifiConnected,
        Self::TransportMismatchBlocked,
    ];

    pub const fn as_str(self) -> &'static str {
        match self {
            Self::Disconnected => "Disconnected",
            Self::UsbCableDetectedActionRequired => "USB_CableDetected_ActionRequired",
            Self::UsbConnected => "USB_Connected",
            Self::WifiConnected => "WiFi_Connected",
            Self::TransportMismatchBlocked => "Transport_Mismatch_Blocked",
        }
    }

    pub fn parse(value: &str) -> Option<Self> {
        Self::ALL
            .iter()
            .copied()
            .find(|state| state.as_str() == value)
    }
}

/// Which transport the *user* chose. Stored separately from the connection
/// state, because "USB is selected" stays true across a cable drop.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum SelectedTransport {
    None,
    Usb,
    Wifi,
}

impl SelectedTransport {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::None => "None",
            Self::Usb => "USB",
            Self::Wifi => "Wi-Fi",
        }
    }

    pub fn parse(value: &str) -> Option<Self> {
        match value {
            "None" | "none" => Some(Self::None),
            "USB" | "usb" | "Usb" => Some(Self::Usb),
            "Wi-Fi" | "wifi" | "Wifi" | "WiFi" => Some(Self::Wifi),
            _ => None,
        }
    }
}

/// The actions Score may offer in the current state. The set is derived from
/// the state, never assembled by the view.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
pub enum Action {
    RetryUsb,
    SwitchToWifi,
    CheckAgain,
    Disconnect,
    UseUsb,
}

impl Action {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::RetryUsb => "RetryUsb",
            Self::SwitchToWifi => "SwitchToWifi",
            Self::CheckAgain => "CheckAgain",
            Self::Disconnect => "Disconnect",
            Self::UseUsb => "UseUsb",
        }
    }
}

/// Which phone is on the other end, so "no cable" picks the right sentence.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum PhoneKind {
    Iphone,
    Android,
}

impl PhoneKind {
    /// The "nothing is attached" diagnostic for this phone.
    pub const fn cable_not_detected(self) -> DiagnosticCode {
        match self {
            Self::Iphone => DiagnosticCode::UsbmuxCableNotDetected,
            Self::Android => DiagnosticCode::UsbMidiCableNotDetected,
        }
    }

    pub fn parse(value: &str) -> Option<Self> {
        match value {
            "iPhone" | "iphone" | "ios" => Some(Self::Iphone),
            "Android" | "android" => Some(Self::Android),
            _ => None,
        }
    }

    pub const fn as_str(self) -> &'static str {
        match self {
            Self::Iphone => "iPhone",
            Self::Android => "Android",
        }
    }
}

/// Everything that can move the machine. Each variant names a real event in
/// the transport layer or a real button the user pressed — nothing is
/// inferred from the absence of something else.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TransportEvent {
    /// The user picked the USB segment.
    SelectUsb,
    /// The user picked the Wi-Fi segment.
    SelectWifi,
    /// A MIDI-CI exchange and Score staff confirmation completed over USB.
    /// Cable presence or an unconfirmed MIDI-CI packet alone never reaches
    /// `USB_Connected`.
    UsbLinkVerified,
    /// A handshake is underway, but Score staff confirmation has not completed
    /// yet. Keeps the machine out of `USB_Connected` / `WiFi_Connected`.
    StaffConfirmationPending,
    /// Score could not confirm a usable MeloPresto staff (either during the
    /// initial handshake or after the score/input context changed). Moves out
    /// of `USB_Connected` / `WiFi_Connected` immediately.
    StaffConfirmationFailed,
    /// A cable or device is attached but the link is not usable, for the
    /// named reason.
    UsbCableUnusable(DiagnosticCode),
    /// The short wait after selecting USB elapsed with nothing attached.
    UsbNoCableAfterWait(DiagnosticCode),
    /// The cable went away.
    UsbCableUnplugged,
    /// The USB transport failed while carrying the link.
    UsbTransportError(DiagnosticCode),
    /// A device re-enumerated on USB.
    CableAttached,
    /// A device disappeared from USB.
    CableDetached,
    /// Wi-Fi pairing completed.
    WifiPaired,
    /// The Wi-Fi link dropped.
    WifiDropped,
    RetryUsb,
    SwitchToWifi,
    CheckAgain,
    UseUsb,
    Disconnect,
}

/// Remembered per device pair, so a restart comes back on the transport the
/// user chose — and never starts on Wi-Fi merely because USB is unavailable.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct TransportPreferences {
    #[serde(default)]
    last_selected: BTreeMap<String, SelectedTransport>,
}

impl TransportPreferences {
    pub fn remember(&mut self, device_key: &str, transport: SelectedTransport) {
        if device_key.is_empty() {
            return;
        }
        self.last_selected
            .insert(device_key.to_owned(), transport);
    }

    pub fn recall(&self, device_key: &str) -> SelectedTransport {
        self.last_selected
            .get(device_key)
            .copied()
            .unwrap_or(SelectedTransport::None)
    }

    pub fn to_json(&self) -> String {
        serde_json::to_string(self).unwrap_or_else(|_| "{}".to_owned())
    }

    pub fn from_json(text: &str) -> Self {
        serde_json::from_str(text).unwrap_or_default()
    }
}

/// A flattened view of the machine, the exact shape the controller publishes
/// to the view layer.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct TransportSnapshot {
    pub state: &'static str,
    pub selected_transport: &'static str,
    pub active_transport: &'static str,
    pub phone: &'static str,
    pub connecting: bool,
    pub cable_present: bool,
    pub usb_offer: bool,
    pub wifi_socket_permitted: bool,
    pub usb_listener_permitted: bool,
    pub diagnostic: Option<Diagnostic>,
    /// The named cause behind a blocked link, when a transport error rather
    /// than a plain unplug produced it.
    pub diagnostic_cause: Option<&'static str>,
    pub actions: Vec<&'static str>,
}

#[derive(Debug, Clone)]
pub struct TransportMachine {
    os: HostOs,
    phone: PhoneKind,
    device_key: String,
    state: TransportState,
    selected: SelectedTransport,
    diagnostic: Option<DiagnosticCode>,
    cause: Option<DiagnosticCode>,
    connecting: bool,
    cable_present: bool,
    usb_offer: bool,
    preferences: TransportPreferences,
}

impl TransportMachine {
    /// A machine with no transport selected yet.
    pub fn new(os: HostOs, phone: PhoneKind, device_key: impl Into<String>) -> Self {
        Self {
            os,
            phone,
            device_key: device_key.into(),
            state: TransportState::Disconnected,
            selected: SelectedTransport::None,
            diagnostic: None,
            cause: None,
            connecting: false,
            cable_present: false,
            usb_offer: false,
            preferences: TransportPreferences::default(),
        }
    }

    /// Restores the transport the user last chose for this device.
    ///
    /// Restoration reads the stored preference and nothing else. It never
    /// probes USB first and never downgrades a remembered USB choice to
    /// Wi-Fi because USB happens to be unavailable right now; an unavailable
    /// USB link surfaces as an action-required state on USB, which is the
    /// honest answer.
    pub fn restored(
        os: HostOs,
        phone: PhoneKind,
        device_key: impl Into<String>,
        preferences: TransportPreferences,
    ) -> Self {
        let mut machine = Self::new(os, phone, device_key);
        let remembered = preferences.recall(&machine.device_key);
        machine.preferences = preferences;
        match remembered {
            SelectedTransport::Usb => machine.begin_usb(),
            SelectedTransport::Wifi => machine.begin_wifi(),
            SelectedTransport::None => {}
        }
        machine
    }

    pub fn state(&self) -> TransportState {
        self.state
    }

    pub fn selected(&self) -> SelectedTransport {
        self.selected
    }

    /// The transport actually carrying notes right now, which is `None`
    /// whenever nothing is connected — including while USB is blocked.
    pub fn active(&self) -> SelectedTransport {
        match self.state {
            TransportState::UsbConnected => SelectedTransport::Usb,
            TransportState::WifiConnected => SelectedTransport::Wifi,
            _ => SelectedTransport::None,
        }
    }

    pub fn preferences(&self) -> &TransportPreferences {
        &self.preferences
    }

    pub fn connecting(&self) -> bool {
        self.connecting
    }

    pub fn cable_present(&self) -> bool {
        self.cable_present
    }

    pub fn usb_offer(&self) -> bool {
        self.usb_offer
    }

    /// The zero-silent-fallback gate. Nothing in this crate, and nothing
    /// above it, may open a Wi-Fi socket while this reads false.
    pub fn wifi_socket_permitted(&self) -> bool {
        self.selected == SelectedTransport::Wifi
    }

    /// The matching gate for the USB side.
    pub fn usb_listener_permitted(&self) -> bool {
        self.selected == SelectedTransport::Usb
    }

    pub fn diagnostic_code(&self) -> Option<DiagnosticCode> {
        self.diagnostic
    }

    pub fn actions(&self) -> Vec<Action> {
        let mut actions = Vec::new();
        match self.state {
            TransportState::Disconnected => {
                if self.selected != SelectedTransport::None {
                    actions.push(Action::CheckAgain);
                }
                if self.usb_offer {
                    actions.push(Action::UseUsb);
                }
            }
            TransportState::UsbCableDetectedActionRequired => {
                actions.push(Action::RetryUsb);
                actions.push(Action::CheckAgain);
                actions.push(Action::SwitchToWifi);
            }
            TransportState::UsbConnected => actions.push(Action::Disconnect),
            TransportState::WifiConnected => {
                actions.push(Action::Disconnect);
                if self.usb_offer {
                    actions.push(Action::UseUsb);
                }
            }
            TransportState::TransportMismatchBlocked => {
                actions.push(Action::RetryUsb);
                actions.push(Action::SwitchToWifi);
            }
        }
        actions
    }

    pub fn snapshot(&self) -> TransportSnapshot {
        TransportSnapshot {
            state: self.state.as_str(),
            selected_transport: self.selected.as_str(),
            active_transport: self.active().as_str(),
            phone: self.phone.as_str(),
            connecting: self.connecting,
            cable_present: self.cable_present,
            usb_offer: self.usb_offer,
            wifi_socket_permitted: self.wifi_socket_permitted(),
            usb_listener_permitted: self.usb_listener_permitted(),
            diagnostic: self.diagnostic.map(|code| diagnostic(code, self.os)),
            diagnostic_cause: self.cause.map(DiagnosticCode::as_str),
            actions: self.actions().into_iter().map(Action::as_str).collect(),
        }
    }

    fn begin_usb(&mut self) {
        let key = self.device_key.clone();
        self.selected = SelectedTransport::Usb;
        self.preferences.remember(&key, SelectedTransport::Usb);
        self.connecting = true;
        self.usb_offer = false;
        self.cause = None;
        // "USB selected, waiting" is shown as action-required with the
        // waiting reason, so `Disconnected` keeps its single meaning of "no
        // transport selected" (UX review note 5).
        self.state = TransportState::UsbCableDetectedActionRequired;
        self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
    }

    fn begin_wifi(&mut self) {
        let key = self.device_key.clone();
        self.selected = SelectedTransport::Wifi;
        self.preferences.remember(&key, SelectedTransport::Wifi);
        self.connecting = true;
        self.usb_offer = false;
        self.cause = None;
        self.diagnostic = None;
        self.state = TransportState::Disconnected;
    }

    fn block(&mut self, cause: Option<DiagnosticCode>) {
        self.state = TransportState::TransportMismatchBlocked;
        self.diagnostic = Some(DiagnosticCode::TransportUsbDisconnected);
        self.cause = cause;
        self.connecting = false;
        self.usb_offer = false;
        debug_assert_eq!(
            self.selected,
            SelectedTransport::Usb,
            "blocking is only ever reached with USB selected"
        );
    }

    fn require_action(&mut self, code: DiagnosticCode) {
        self.state = TransportState::UsbCableDetectedActionRequired;
        self.diagnostic = Some(code);
        self.cause = None;
        self.connecting = false;
        self.usb_offer = false;
    }

    /// Updates the detected mobile platform (Android USB-MIDI vs. iPhone)
    /// without resetting the selected transport or persisted preferences.
    /// Clears any stale diagnostic belonging exclusively to the other platform
    /// (such as Windows "Apple Devices" copy once an Android USB-MIDI device
    /// is detected).
    pub fn set_phone(&mut self, phone: PhoneKind) -> bool {
        let before = self.snapshot();
        self.phone = phone;
        match phone {
            PhoneKind::Android => {
                if self.diagnostic.is_some_and(DiagnosticCode::is_usbmux)
                    && self.state == TransportState::UsbCableDetectedActionRequired
                {
                    self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
                    self.connecting = true;
                }
                if self.cause.is_some_and(DiagnosticCode::is_usbmux) {
                    self.cause = None;
                }
            }
            PhoneKind::Iphone => {
                if self.diagnostic.is_some_and(DiagnosticCode::is_usbmidi)
                    && self.state == TransportState::UsbCableDetectedActionRequired
                {
                    self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
                    self.connecting = true;
                }
                if self.cause.is_some_and(DiagnosticCode::is_usbmidi) {
                    self.cause = None;
                }
            }
        }
        self.snapshot() != before
    }

    /// Applies one event. Returns true when anything the view binds to moved.
    pub fn apply(&mut self, event: TransportEvent) -> bool {
        let before = self.snapshot();
        self.transition(event);
        debug_assert!(
            !(self.selected == SelectedTransport::Usb && self.state == TransportState::WifiConnected),
            "USB selected must never present as connected over Wi-Fi"
        );
        self.snapshot() != before
    }

    fn transition(&mut self, event: TransportEvent) {
        use TransportEvent as E;
        match event {
            E::SelectUsb | E::UseUsb => self.begin_usb(),
            E::SelectWifi | E::SwitchToWifi => self.begin_wifi(),

            E::UsbLinkVerified => {
                // Only a MIDI-CI exchange plus Score staff confirmation on the
                // selected USB transport reaches connected. A late reply from a
                // worker started before the user switched away is ignored.
                if self.selected == SelectedTransport::Usb {
                    self.state = TransportState::UsbConnected;
                    self.diagnostic = None;
                    self.cause = None;
                    self.connecting = false;
                    self.cable_present = true;
                    self.usb_offer = false;
                }
            }

            E::StaffConfirmationPending => match self.selected {
                SelectedTransport::Usb if self.state != TransportState::UsbConnected => {
                    self.state = TransportState::UsbCableDetectedActionRequired;
                    self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
                    self.cause = None;
                    self.connecting = true;
                    self.usb_offer = false;
                }
                SelectedTransport::Wifi if self.state != TransportState::WifiConnected => {
                    self.state = TransportState::Disconnected;
                    self.diagnostic = None;
                    self.cause = None;
                    self.connecting = true;
                    self.usb_offer = self.cable_present;
                }
                _ => {}
            },

            E::StaffConfirmationFailed => match self.selected {
                SelectedTransport::Usb => {
                    // Staff confirmation failed or active note-entry context
                    // became invalid: never stay USB_Connected and never fall
                    // back to Wi-Fi.
                    self.require_action(DiagnosticCode::TransportStaffConfirmationRequired);
                }
                SelectedTransport::Wifi => {
                    self.state = TransportState::Disconnected;
                    self.diagnostic = Some(DiagnosticCode::TransportStaffConfirmationRequired);
                    self.cause = None;
                    self.connecting = false;
                    self.usb_offer = self.cable_present;
                }
                SelectedTransport::None => {}
            },

            E::UsbCableUnusable(code) | E::UsbNoCableAfterWait(code) => {
                if self.selected == SelectedTransport::Usb {
                    if self.phone == PhoneKind::Android && code.is_usbmux() {
                        // Never surface iPhone/usbmuxd diagnostics (such as the
                        // Windows "Apple Devices" prompt) for an Android device.
                        self.state = TransportState::UsbCableDetectedActionRequired;
                        self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
                        self.cause = None;
                        self.connecting = true;
                        self.usb_offer = false;
                    } else {
                        self.cable_present = matches!(event, E::UsbCableUnusable(_));
                        self.require_action(code);
                    }
                }
            }

            E::UsbTransportError(code) => {
                if self.selected != SelectedTransport::Usb {
                    return;
                }
                if self.phone == PhoneKind::Android && code.is_usbmux() {
                    return;
                }
                match self.state {
                    // A link that was carrying notes and then failed is
                    // blocked, immediately and persistently.
                    TransportState::UsbConnected => self.block(Some(code)),
                    // A link that never came up stays action-required with
                    // the named reason; nothing was lost.
                    _ => self.require_action(code),
                }
            }

            E::UsbCableUnplugged | E::CableDetached => {
                self.cable_present = false;
                self.usb_offer = false;
                if self.selected == SelectedTransport::Usb
                    && self.state == TransportState::UsbConnected
                {
                    self.block(None);
                } else if self.selected == SelectedTransport::Usb
                    && self.state == TransportState::UsbCableDetectedActionRequired
                {
                    self.require_action(self.phone.cable_not_detected());
                }
            }

            E::CableAttached => {
                self.cable_present = true;
                match self.state {
                    // Offer, never force: Wi-Fi was a deliberate choice.
                    TransportState::WifiConnected => {
                        self.usb_offer = true;
                        self.diagnostic = Some(DiagnosticCode::TransportUsbCableDetectedOffer);
                    }
                    // Automatic recovery to USB is allowed; it is not a
                    // fallback to Wi-Fi. The state only moves once the link
                    // is verified.
                    TransportState::TransportMismatchBlocked
                    | TransportState::UsbCableDetectedActionRequired => {
                        if self.selected == SelectedTransport::Usb {
                            self.connecting = true;
                        }
                    }
                    TransportState::Disconnected => {
                        if self.selected != SelectedTransport::Usb {
                            self.usb_offer = true;
                        }
                    }
                    TransportState::UsbConnected => {}
                }
            }

            E::WifiPaired => {
                // Pairing can only complete for a transport the user chose.
                if self.selected == SelectedTransport::Wifi {
                    self.state = TransportState::WifiConnected;
                    self.diagnostic = None;
                    self.cause = None;
                    self.connecting = false;
                    self.usb_offer = self.cable_present;
                    if self.cable_present {
                        self.diagnostic = Some(DiagnosticCode::TransportUsbCableDetectedOffer);
                    }
                }
            }

            E::WifiDropped => {
                if self.selected == SelectedTransport::Wifi {
                    self.state = TransportState::Disconnected;
                    self.diagnostic = Some(DiagnosticCode::TransportWifiDisconnected);
                    self.cause = None;
                    self.connecting = false;
                    self.usb_offer = self.cable_present;
                }
            }

            E::RetryUsb => {
                // Retrying from a blocked link re-enters the waiting
                // condition; it resolves to connected or to a named reason.
                let key = self.device_key.clone();
                self.selected = SelectedTransport::Usb;
                self.preferences.remember(&key, SelectedTransport::Usb);
                self.connecting = true;
                self.cause = None;
                self.usb_offer = false;
                self.state = TransportState::UsbCableDetectedActionRequired;
                self.diagnostic = Some(DiagnosticCode::TransportUsbSelectedWaiting);
            }

            E::CheckAgain => {
                if self.selected != SelectedTransport::None {
                    self.connecting = true;
                }
            }

            E::Disconnect => {
                // The live selection clears, but the remembered preference
                // stays, so the next launch still opens on this transport.
                self.state = TransportState::Disconnected;
                self.selected = SelectedTransport::None;
                self.diagnostic = None;
                self.cause = None;
                self.connecting = false;
                self.usb_offer = false;
            }
        }
    }
}

#[cfg(test)]
mod tests;
