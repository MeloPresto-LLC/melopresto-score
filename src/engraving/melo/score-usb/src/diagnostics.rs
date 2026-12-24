// SPDX-License-Identifier: GPL-3.0-only
//! Stable diagnostic codes for every Score-side USB failure, one per row of
//! the approved UX specification's six operating-system pairs.
//!
//! A diagnostic is data, never a formatted sentence assembled at the call
//! site: the code is stable enough to log, test and translate against, and
//! every message names the exact operating-system component responsible
//! (usbmuxd, the Microsoft Store "Apple Devices" app, Android USB
//! Preferences, WinMM, ALSA rawmidi, udev, the Flatpak or Snap sandbox)
//! rather than "a driver" or "the system".

use crate::transport::TransportState;
use serde::{Deserialize, Serialize};

/// The desktop operating system Score itself is running on.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum HostOs {
    MacOs,
    Windows,
    Linux,
}

impl HostOs {
    /// The operating system this build of Score runs on. Selected at compile
    /// time, because the transport that is even possible differs per OS.
    pub const fn current() -> Self {
        #[cfg(target_os = "macos")]
        {
            Self::MacOs
        }
        #[cfg(target_os = "windows")]
        {
            Self::Windows
        }
        #[cfg(not(any(target_os = "macos", target_os = "windows")))]
        {
            Self::Linux
        }
    }

    pub const fn as_str(self) -> &'static str {
        match self {
            Self::MacOs => "macOS",
            Self::Windows => "Windows",
            Self::Linux => "Linux",
        }
    }

    pub fn parse(value: &str) -> Option<Self> {
        match value {
            "macOS" | "macos" => Some(Self::MacOs),
            "Windows" | "windows" => Some(Self::Windows),
            "Linux" | "linux" => Some(Self::Linux),
            _ => None,
        }
    }

    /// How each diagnostic names the user's computer. The UX specification
    /// writes "this Mac" for macOS and "this PC" for Windows and uses the
    /// neutral "this computer" for Linux; the noun is never "the system".
    const fn computer(self) -> &'static str {
        match self {
            Self::MacOs => "this Mac",
            Self::Windows => "this PC",
            Self::Linux => "this computer",
        }
    }
}

/// Which physical transport the diagnostic is about. `Wifi` appears only for
/// the rows that describe the deliberate Wi-Fi alternative.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum DiagnosticTransport {
    /// The usbmuxd TCP tunnel, used for an iPhone on every desktop OS.
    Usbmux,
    /// Class-compliant USB-MIDI, used for an Android phone on every desktop OS.
    UsbMidi,
    Wifi,
}

impl DiagnosticTransport {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::Usbmux => "usbmuxd",
            Self::UsbMidi => "USB-MIDI",
            Self::Wifi => "Wi-Fi",
        }
    }
}

/// The one action Score offers next to the diagnostic sentence. The UX
/// specification allows one fix action plus an optional "Check again"; where
/// no software fix exists the kind is `None` and Score says so honestly
/// instead of offering a button that cannot work.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum RemediationKind {
    None,
    CheckAgain,
    OpenMicrosoftStore,
    CopyCommand,
    ShowSetupNote,
    RetryUsb,
    SwitchToWifi,
    UseUsb,
}

impl RemediationKind {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::None => "None",
            Self::CheckAgain => "CheckAgain",
            Self::OpenMicrosoftStore => "OpenMicrosoftStore",
            Self::CopyCommand => "CopyCommand",
            Self::ShowSetupNote => "ShowSetupNote",
            Self::RetryUsb => "RetryUsb",
            Self::SwitchToWifi => "SwitchToWifi",
            Self::UseUsb => "UseUsb",
        }
    }
}

/// The Microsoft Store product page for the free "Apple Devices" app, which
/// installs the Apple Mobile Device Service that provides usbmuxd's
/// 127.0.0.1:27015 endpoint on Windows. The product identifier is the one
/// field here that lives outside this repository: re-check it against the
/// live Microsoft Store listing before a release, and keep the fallback
/// search URI below working if the product page ever moves.
pub const APPLE_DEVICES_STORE_URI: &str = "ms-windows-store://pdp/?productid=9NP83LWLPZ9K";
/// Used when the product page cannot be opened; still never sends the user
/// hunting through a browser for an installer.
pub const APPLE_DEVICES_STORE_SEARCH_URI: &str = "ms-windows-store://search/?query=Apple%20Devices";

/// A distribution-neutral command. Score copies it to the clipboard rather
/// than running it: installing a system service is not something a desktop
/// notation editor may do on the user's behalf.
pub const USBMUXD_START_COMMAND_DEBIAN: &str =
    "sudo apt install usbmuxd && sudo systemctl enable --now usbmuxd";
pub const USBMUXD_START_COMMAND_FEDORA: &str =
    "sudo dnf install usbmuxd && sudo systemctl enable --now usbmuxd";
pub const USBMUXD_START_COMMAND_ARCH: &str =
    "sudo pacman -S usbmuxd && sudo systemctl enable --now usbmuxd";

/// Identifiers of the "Show me how" setup notes shipped with Score's
/// documentation. The sandbox and udev fixes genuinely cannot be completed
/// from inside a sandboxed app, so the note is honest about that.
pub const NOTE_LINUX_USBMUXD_SANDBOX: &str = "linux-usbmuxd-sandbox";
pub const NOTE_LINUX_ALSA_RAWMIDI_UDEV: &str = "linux-alsa-rawmidi-udev";
pub const NOTE_LINUX_FLATPAK_DEVICE_ACCESS: &str = "linux-flatpak-device-access";
pub const NOTE_SANDBOX_DENIED: &str = "score-sandbox-usb-access";

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Remediation {
    pub kind: RemediationKind,
    /// The store URI, shell command or setup-note identifier the action needs.
    pub payload: Option<String>,
}

impl Remediation {
    pub const fn none() -> Self {
        Self {
            kind: RemediationKind::None,
            payload: None,
        }
    }

    pub const fn plain(kind: RemediationKind) -> Self {
        Self {
            kind,
            payload: None,
        }
    }

    pub fn with(kind: RemediationKind, payload: impl Into<String>) -> Self {
        Self {
            kind,
            payload: Some(payload.into()),
        }
    }
}

macro_rules! diagnostic_codes {
    ($($variant:ident => $code:literal),+ $(,)?) => {
        /// Stable, loggable identifiers. The string form is the contract:
        /// it appears in Score's log, in the controller's `diagnosticCode`
        /// property, and in the Jammer-side mirror of this table.
        #[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
        pub enum DiagnosticCode {
            $($variant),+
        }

        impl DiagnosticCode {
            pub const ALL: &'static [DiagnosticCode] = &[$(DiagnosticCode::$variant),+];

            pub const fn as_str(self) -> &'static str {
                match self {
                    $(Self::$variant => $code),+
                }
            }

            pub fn parse(value: &str) -> Option<Self> {
                match value {
                    $($code => Some(Self::$variant),)+
                    _ => None,
                }
            }
        }
    };
}

diagnostic_codes! {
    // iPhone over the usbmuxd tunnel.
    UsbmuxCableNotDetected => "usbmux.cable-not-detected",
    UsbmuxChargeOnlyCable => "usbmux.charge-only-cable",
    UsbmuxDeviceNotTrusted => "usbmux.device-not-trusted",
    UsbmuxDaemonNotReachable => "usbmux.daemon-not-reachable",
    UsbmuxJammerNotListening => "usbmux.jammer-not-listening",
    UsbmuxSandboxBlocked => "usbmux.sandbox-blocked",
    UsbmuxWindowsAppleDevicesMissing => "usbmux.windows-apple-devices-missing",
    UsbmuxLinuxServiceNotRunning => "usbmux.linux-service-not-running",
    UsbmuxLinuxSandboxBlocked => "usbmux.linux-sandbox-blocked",
    UsbmuxLinuxIphoneNotSupportedYet => "usbmux.linux-iphone-not-supported-yet",
    UsbmuxProtocolVersionRefused => "usbmux.protocol-version-refused",
    // Android over class-compliant USB-MIDI.
    UsbMidiAndroidUsbModeCharging => "usbmidi.android-usb-mode-charging",
    UsbMidiAndroidPermissionPending => "usbmidi.android-permission-pending",
    UsbMidiCableNotDetected => "usbmidi.cable-not-detected",
    UsbMidiChargeOnlyCable => "usbmidi.charge-only-cable",
    UsbMidiWindowsPortNotListed => "usbmidi.windows-port-not-listed",
    UsbMidiLinuxAlsaPermission => "usbmidi.linux-alsa-permission",
    UsbMidiLinuxFlatpakNoDeviceAccess => "usbmidi.linux-flatpak-no-device-access",
    UsbMidiLinuxSnapAlsaDenied => "usbmidi.linux-snap-alsa-denied",
    UsbMidiFrameRejected => "usbmidi.frame-rejected",
    // Transport-level states that are not a per-OS setup problem.
    TransportUsbDisconnected => "transport.usb-disconnected",
    TransportUsbCableDetectedOffer => "transport.usb-cable-detected",
    TransportWifiDisconnected => "transport.wifi-disconnected",
    TransportUsbSelectedWaiting => "transport.usb-selected-waiting",
    TransportStaffConfirmationRequired => "transport.staff-confirmation-required",
}

impl DiagnosticCode {
    /// True for diagnostics that describe the iPhone usbmuxd tunnel and must
    /// never be shown for an Android USB-MIDI session.
    pub const fn is_usbmux(self) -> bool {
        matches!(
            self,
            Self::UsbmuxCableNotDetected
                | Self::UsbmuxChargeOnlyCable
                | Self::UsbmuxDeviceNotTrusted
                | Self::UsbmuxDaemonNotReachable
                | Self::UsbmuxJammerNotListening
                | Self::UsbmuxSandboxBlocked
                | Self::UsbmuxWindowsAppleDevicesMissing
                | Self::UsbmuxLinuxServiceNotRunning
                | Self::UsbmuxLinuxSandboxBlocked
                | Self::UsbmuxLinuxIphoneNotSupportedYet
                | Self::UsbmuxProtocolVersionRefused
        )
    }

    /// True for diagnostics that describe Android USB-MIDI.
    pub const fn is_usbmidi(self) -> bool {
        matches!(
            self,
            Self::UsbMidiAndroidUsbModeCharging
                | Self::UsbMidiAndroidPermissionPending
                | Self::UsbMidiCableNotDetected
                | Self::UsbMidiChargeOnlyCable
                | Self::UsbMidiWindowsPortNotListed
                | Self::UsbMidiLinuxAlsaPermission
                | Self::UsbMidiLinuxFlatpakNoDeviceAccess
                | Self::UsbMidiLinuxSnapAlsaDenied
                | Self::UsbMidiFrameRejected
        )
    }

    /// Which transport the code belongs to, derived from the code itself so
    /// the two can never disagree.
    pub const fn transport(self) -> DiagnosticTransport {
        match self {
            Self::UsbmuxCableNotDetected
            | Self::UsbmuxChargeOnlyCable
            | Self::UsbmuxDeviceNotTrusted
            | Self::UsbmuxDaemonNotReachable
            | Self::UsbmuxJammerNotListening
            | Self::UsbmuxSandboxBlocked
            | Self::UsbmuxWindowsAppleDevicesMissing
            | Self::UsbmuxLinuxServiceNotRunning
            | Self::UsbmuxLinuxSandboxBlocked
            | Self::UsbmuxLinuxIphoneNotSupportedYet
            | Self::UsbmuxProtocolVersionRefused => DiagnosticTransport::Usbmux,
            Self::UsbMidiAndroidUsbModeCharging
            | Self::UsbMidiAndroidPermissionPending
            | Self::UsbMidiCableNotDetected
            | Self::UsbMidiChargeOnlyCable
            | Self::UsbMidiWindowsPortNotListed
            | Self::UsbMidiLinuxAlsaPermission
            | Self::UsbMidiLinuxFlatpakNoDeviceAccess
            | Self::UsbMidiLinuxSnapAlsaDenied
            | Self::UsbMidiFrameRejected => DiagnosticTransport::UsbMidi,
            Self::TransportWifiDisconnected => DiagnosticTransport::Wifi,
            Self::TransportUsbDisconnected
            | Self::TransportUsbCableDetectedOffer
            | Self::TransportUsbSelectedWaiting
            | Self::TransportStaffConfirmationRequired => DiagnosticTransport::Usbmux,
        }
    }

    /// The state this diagnostic is shown in. Every per-OS setup problem is
    /// an action-required condition; a lost link is blocked, never
    /// disconnected, so a dropped cable can never look like an ordinary
    /// disconnect and invite an implicit Wi-Fi reconnect.
    pub const fn state(self) -> TransportState {
        match self {
            Self::TransportUsbDisconnected => TransportState::TransportMismatchBlocked,
            Self::TransportUsbCableDetectedOffer => TransportState::WifiConnected,
            Self::TransportWifiDisconnected => TransportState::Disconnected,
            _ => TransportState::UsbCableDetectedActionRequired,
        }
    }

    /// True where the code is only reachable on one operating system.
    pub const fn restricted_to(self) -> Option<HostOs> {
        match self {
            Self::UsbmuxWindowsAppleDevicesMissing | Self::UsbMidiWindowsPortNotListed => {
                Some(HostOs::Windows)
            }
            Self::UsbmuxLinuxServiceNotRunning
            | Self::UsbmuxLinuxSandboxBlocked
            | Self::UsbmuxLinuxIphoneNotSupportedYet
            | Self::UsbMidiLinuxAlsaPermission
            | Self::UsbMidiLinuxFlatpakNoDeviceAccess
            | Self::UsbMidiLinuxSnapAlsaDenied => Some(HostOs::Linux),
            _ => None,
        }
    }
}

/// One fully resolved row: what happened, where, what Score says about it,
/// and the single action offered next to the sentence.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Diagnostic {
    pub code: &'static str,
    pub state: &'static str,
    pub os: &'static str,
    pub transport: &'static str,
    pub message: String,
    pub remediation: Remediation,
}

/// Resolves a code against the operating system Score is running on.
///
/// Every sentence below is the approved UX copy. Where that copy names the
/// user's computer ("this Mac", "this PC") the noun follows the operating
/// system, exactly as the specification itself varies it between its iPhone
/// pairs; the rest of the sentence is unchanged.
pub fn diagnostic(code: DiagnosticCode, os: HostOs) -> Diagnostic {
    let computer = os.computer();
    let (message, remediation): (String, Remediation) = match code {
        DiagnosticCode::UsbmuxCableNotDetected => (
            format!("No iPhone is detected on USB. Connect the iPhone to {computer} with a USB cable."),
            // The specification offers no button here: Score re-checks by
            // itself when its window regains focus and when the device
            // re-enumerates, so a "Check again" button would be noise.
            Remediation::none(),
        ),
        DiagnosticCode::UsbmuxChargeOnlyCable => (
            format!("{} sees power but no data from the iPhone. Use a USB cable that carries data.",
                    capitalise(computer)),
            Remediation::none(),
        ),
        DiagnosticCode::UsbmuxDeviceNotTrusted => (
            format!("The iPhone hasn't trusted {computer} yet. Unlock the iPhone and tap Trust."),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbmuxDaemonNotReachable => (
            match os {
                HostOs::MacOs => "macOS isn't providing the USB service for iPhone (usbmuxd). \
                                  Reconnect the cable."
                    .to_owned(),
                HostOs::Windows => "Windows isn't providing the USB service for iPhone \
                                    (the Apple Mobile Device Service on 127.0.0.1:27015). \
                                    Reconnect the cable."
                    .to_owned(),
                HostOs::Linux => "Linux isn't providing the USB service for iPhone (usbmuxd). \
                                  Reconnect the cable."
                    .to_owned(),
            },
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbmuxJammerNotListening => (
            "The iPhone is connected, but MeloPresto Jammer isn't ready for USB. \
             Open Jammer and choose USB."
                .to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbmuxSandboxBlocked => (
            format!(
                "This Score package isn't allowed to reach the iPhone USB service (usbmuxd) on {}.",
                os.as_str()
            ),
            Remediation::with(RemediationKind::ShowSetupNote, NOTE_SANDBOX_DENIED),
        ),
        DiagnosticCode::UsbmuxWindowsAppleDevicesMissing => (
            "Windows needs Apple's free “Apple Devices” app from the Microsoft Store before \
             Score can receive from an iPhone over USB."
                .to_owned(),
            Remediation::with(RemediationKind::OpenMicrosoftStore, APPLE_DEVICES_STORE_URI),
        ),
        DiagnosticCode::UsbmuxLinuxServiceNotRunning => (
            "Linux can't reach the iPhone because the usbmuxd service isn't running. \
             Start usbmuxd, then reconnect the cable."
                .to_owned(),
            Remediation::with(RemediationKind::CopyCommand, USBMUXD_START_COMMAND_DEBIAN),
        ),
        DiagnosticCode::UsbmuxLinuxSandboxBlocked => (
            "This Score package can't access the iPhone USB service (/var/run/usbmuxd) because \
             of its Snap or Flatpak sandbox."
                .to_owned(),
            Remediation::with(RemediationKind::ShowSetupNote, NOTE_LINUX_USBMUXD_SANDBOX),
        ),
        DiagnosticCode::UsbmuxLinuxIphoneNotSupportedYet => (
            "USB from iPhone isn't supported on Linux yet. Use Wi-Fi.".to_owned(),
            Remediation::plain(RemediationKind::SwitchToWifi),
        ),
        DiagnosticCode::UsbmuxProtocolVersionRefused => (
            format!(
                "The iPhone USB service on {} refused Score's version of the usbmuxd protocol.",
                os.as_str()
            ),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbMidiAndroidUsbModeCharging => (
            "The Android phone is connected for charging only. On the phone, open Android USB \
             Preferences and choose MIDI."
                .to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbMidiAndroidPermissionPending => (
            "The phone is asking for permission to use USB MIDI. Check the phone's screen."
                .to_owned(),
            Remediation::none(),
        ),
        DiagnosticCode::UsbMidiCableNotDetected => (
            "No Android phone is detected on USB. Connect the phone with a USB cable.".to_owned(),
            Remediation::none(),
        ),
        DiagnosticCode::UsbMidiChargeOnlyCable => (
            format!(
                "{} sees power but no MIDI data from the phone. Use a USB cable that carries data.",
                capitalise(computer)
            ),
            Remediation::none(),
        ),
        DiagnosticCode::UsbMidiWindowsPortNotListed => (
            "Windows hasn't listed the phone as a MIDI device yet. Unplug and reconnect the \
             cable, then choose MIDI on the phone."
                .to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::UsbMidiLinuxAlsaPermission => (
            "MeloPresto Score doesn't have permission to use this phone's USB MIDI port on \
             Linux yet."
                .to_owned(),
            Remediation::with(RemediationKind::ShowSetupNote, NOTE_LINUX_ALSA_RAWMIDI_UDEV),
        ),
        DiagnosticCode::UsbMidiLinuxFlatpakNoDeviceAccess => (
            "This Flatpak build of Score can't access USB MIDI devices until device access is \
             allowed."
                .to_owned(),
            Remediation::with(
                RemediationKind::ShowSetupNote,
                NOTE_LINUX_FLATPAK_DEVICE_ACCESS,
            ),
        ),
        DiagnosticCode::UsbMidiLinuxSnapAlsaDenied => (
            "MeloPresto Score doesn't have permission to use this phone's USB MIDI port on \
             Linux yet."
                .to_owned(),
            Remediation::with(RemediationKind::ShowSetupNote, NOTE_LINUX_ALSA_RAWMIDI_UDEV),
        ),
        DiagnosticCode::UsbMidiFrameRejected => (
            "Score received a damaged MeloPresto message over USB MIDI and ignored it."
                .to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::TransportUsbDisconnected => (
            "USB disconnected. Jammer's notes are not reaching Score, and Score will not switch \
             to Wi-Fi on its own."
                .to_owned(),
            Remediation::plain(RemediationKind::RetryUsb),
        ),
        DiagnosticCode::TransportUsbCableDetectedOffer => (
            "USB cable detected.".to_owned(),
            Remediation::plain(RemediationKind::UseUsb),
        ),
        DiagnosticCode::TransportWifiDisconnected => (
            "Wi-Fi disconnected.".to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::TransportUsbSelectedWaiting => (
            "Waiting for MeloPresto Jammer over USB.".to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
        DiagnosticCode::TransportStaffConfirmationRequired => (
            "Jammer connected, but Score could not confirm a MeloPresto staff. Open a score with \
             a MeloPresto staff and try again."
                .to_owned(),
            Remediation::plain(RemediationKind::CheckAgain),
        ),
    };
    Diagnostic {
        code: code.as_str(),
        state: code.state().as_str(),
        os: os.as_str(),
        transport: code.transport().as_str(),
        message,
        remediation,
    }
}

fn capitalise(value: &str) -> String {
    let mut characters = value.chars();
    match characters.next() {
        Some(first) => first.to_uppercase().collect::<String>() + characters.as_str(),
        None => String::new(),
    }
}

/// The whole catalogue, for the documentation generator and for the test that
/// asserts every specified row exists.
pub fn catalog() -> Vec<Diagnostic> {
    let mut rows = Vec::new();
    for code in DiagnosticCode::ALL {
        for os in [HostOs::MacOs, HostOs::Windows, HostOs::Linux] {
            if matches!(code.restricted_to(), Some(only) if only != os) {
                continue;
            }
            rows.push(diagnostic(*code, os));
        }
    }
    rows
}

#[cfg(test)]
mod tests {
    use super::*;

    fn message(code: DiagnosticCode, os: HostOs) -> String {
        diagnostic(code, os).message
    }

    #[test]
    fn every_code_round_trips_through_its_stable_string() {
        for code in DiagnosticCode::ALL {
            assert_eq!(DiagnosticCode::parse(code.as_str()), Some(*code));
        }
    }

    #[test]
    fn codes_are_unique_and_namespaced_by_transport() {
        let mut seen = std::collections::BTreeSet::new();
        for code in DiagnosticCode::ALL {
            assert!(seen.insert(code.as_str()), "duplicate code {}", code.as_str());
            let prefix = code.as_str().split('.').next().unwrap();
            assert!(
                matches!(prefix, "usbmux" | "usbmidi" | "transport"),
                "unexpected namespace in {}",
                code.as_str()
            );
        }
    }

    // --- Pair 1: iPhone -> macOS over the usbmuxd tunnel -------------------

    #[test]
    fn iphone_to_macos_rows_match_the_approved_copy() {
        assert_eq!(
            message(DiagnosticCode::UsbmuxCableNotDetected, HostOs::MacOs),
            "No iPhone is detected on USB. Connect the iPhone to this Mac with a USB cable."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxChargeOnlyCable, HostOs::MacOs),
            "This Mac sees power but no data from the iPhone. Use a USB cable that carries data."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxDeviceNotTrusted, HostOs::MacOs),
            "The iPhone hasn't trusted this Mac yet. Unlock the iPhone and tap Trust."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxDaemonNotReachable, HostOs::MacOs),
            "macOS isn't providing the USB service for iPhone (usbmuxd). Reconnect the cable."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxJammerNotListening, HostOs::MacOs),
            "The iPhone is connected, but MeloPresto Jammer isn't ready for USB. \
             Open Jammer and choose USB."
        );
    }

    #[test]
    fn no_macos_row_mentions_audio_midi_setup_because_usbmuxd_is_primary() {
        for row in catalog() {
            assert!(
                !row.message.contains("Audio MIDI Setup"),
                "iPhone to macOS is usbmuxd-primary: {}",
                row.code
            );
        }
    }

    // --- Pair 2: iPhone -> Windows ----------------------------------------

    #[test]
    fn iphone_to_windows_rows_match_the_approved_copy() {
        let store = diagnostic(DiagnosticCode::UsbmuxWindowsAppleDevicesMissing, HostOs::Windows);
        assert_eq!(
            store.message,
            "Windows needs Apple's free “Apple Devices” app from the Microsoft Store before \
             Score can receive from an iPhone over USB."
        );
        assert_eq!(store.remediation.kind, RemediationKind::OpenMicrosoftStore);
        assert_eq!(
            store.remediation.payload.as_deref(),
            Some(APPLE_DEVICES_STORE_URI)
        );
        assert!(APPLE_DEVICES_STORE_URI.starts_with("ms-windows-store://"));
        assert_eq!(
            message(DiagnosticCode::UsbmuxCableNotDetected, HostOs::Windows),
            "No iPhone is detected on USB. Connect the iPhone to this PC with a USB cable."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxChargeOnlyCable, HostOs::Windows),
            "This PC sees power but no data from the iPhone. Use a USB cable that carries data."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxDeviceNotTrusted, HostOs::Windows),
            "The iPhone hasn't trusted this PC yet. Unlock the iPhone and tap Trust."
        );
    }

    #[test]
    fn the_apple_devices_row_is_reachable_only_on_windows() {
        assert_eq!(
            DiagnosticCode::UsbmuxWindowsAppleDevicesMissing.restricted_to(),
            Some(HostOs::Windows)
        );
        assert!(!catalog()
            .iter()
            .any(|row| row.code == DiagnosticCode::UsbmuxWindowsAppleDevicesMissing.as_str()
                && row.os != "Windows"));
    }

    // --- Pair 3: iPhone -> Linux ------------------------------------------

    #[test]
    fn iphone_to_linux_rows_match_the_approved_copy() {
        let service = diagnostic(DiagnosticCode::UsbmuxLinuxServiceNotRunning, HostOs::Linux);
        assert_eq!(
            service.message,
            "Linux can't reach the iPhone because the usbmuxd service isn't running. \
             Start usbmuxd, then reconnect the cable."
        );
        assert_eq!(service.remediation.kind, RemediationKind::CopyCommand);
        assert!(service.remediation.payload.unwrap().contains("usbmuxd"));

        let sandbox = diagnostic(DiagnosticCode::UsbmuxLinuxSandboxBlocked, HostOs::Linux);
        assert!(sandbox.message.contains("/var/run/usbmuxd"));
        assert_eq!(sandbox.remediation.kind, RemediationKind::ShowSetupNote);
        assert_eq!(
            sandbox.remediation.payload.as_deref(),
            Some(NOTE_LINUX_USBMUXD_SANDBOX)
        );

        assert_eq!(
            message(DiagnosticCode::UsbmuxDeviceNotTrusted, HostOs::Linux),
            "The iPhone hasn't trusted this computer yet. Unlock the iPhone and tap Trust."
        );
        assert_eq!(
            message(DiagnosticCode::UsbmuxChargeOnlyCable, HostOs::Linux),
            "This computer sees power but no data from the iPhone. \
             Use a USB cable that carries data."
        );

        let unsupported =
            diagnostic(DiagnosticCode::UsbmuxLinuxIphoneNotSupportedYet, HostOs::Linux);
        assert_eq!(
            unsupported.message,
            "USB from iPhone isn't supported on Linux yet. Use Wi-Fi."
        );
        assert_eq!(unsupported.remediation.kind, RemediationKind::SwitchToWifi);
    }

    // --- Pairs 4, 5, 6: Android over class-compliant USB-MIDI -------------

    #[test]
    fn android_rows_match_the_approved_copy_on_every_desktop_os() {
        for os in [HostOs::MacOs, HostOs::Windows, HostOs::Linux] {
            assert_eq!(
                message(DiagnosticCode::UsbMidiAndroidUsbModeCharging, os),
                "The Android phone is connected for charging only. On the phone, open Android \
                 USB Preferences and choose MIDI."
            );
            assert_eq!(
                message(DiagnosticCode::UsbMidiAndroidPermissionPending, os),
                "The phone is asking for permission to use USB MIDI. Check the phone's screen."
            );
            assert_eq!(
                message(DiagnosticCode::UsbMidiCableNotDetected, os),
                "No Android phone is detected on USB. Connect the phone with a USB cable."
            );
        }
        assert_eq!(
            message(DiagnosticCode::UsbMidiChargeOnlyCable, HostOs::MacOs),
            "This Mac sees power but no MIDI data from the phone. \
             Use a USB cable that carries data."
        );
        assert_eq!(
            message(DiagnosticCode::UsbMidiChargeOnlyCable, HostOs::Windows),
            "This PC sees power but no MIDI data from the phone. \
             Use a USB cable that carries data."
        );
        assert_eq!(
            message(DiagnosticCode::UsbMidiChargeOnlyCable, HostOs::Linux),
            "This computer sees power but no MIDI data from the phone. \
             Use a USB cable that carries data."
        );
    }

    #[test]
    fn android_to_windows_and_linux_rows_name_the_exact_component() {
        assert_eq!(
            message(DiagnosticCode::UsbMidiWindowsPortNotListed, HostOs::Windows),
            "Windows hasn't listed the phone as a MIDI device yet. Unplug and reconnect the \
             cable, then choose MIDI on the phone."
        );
        assert_eq!(
            message(DiagnosticCode::UsbMidiLinuxAlsaPermission, HostOs::Linux),
            "MeloPresto Score doesn't have permission to use this phone's USB MIDI port on \
             Linux yet."
        );
        assert_eq!(
            message(DiagnosticCode::UsbMidiLinuxFlatpakNoDeviceAccess, HostOs::Linux),
            "This Flatpak build of Score can't access USB MIDI devices until device access is \
             allowed."
        );
        // The Snap row reuses the udev wording, as the specification asks.
        assert_eq!(
            message(DiagnosticCode::UsbMidiLinuxSnapAlsaDenied, HostOs::Linux),
            message(DiagnosticCode::UsbMidiLinuxAlsaPermission, HostOs::Linux)
        );
    }

    // --- Cross-cutting rules ----------------------------------------------

    #[test]
    fn no_row_uses_the_rejected_accessory_protocol_wording() {
        for row in catalog() {
            let message = row.message.to_lowercase();
            assert!(!message.contains("aoa"), "{}", row.code);
            assert!(!message.contains("open accessory"), "{}", row.code);
            assert!(!message.contains("i tapped trust"), "{}", row.code);
        }
    }

    #[test]
    fn no_row_blames_an_unnamed_driver_or_the_system() {
        for row in catalog() {
            let message = row.message.to_lowercase();
            assert!(!message.contains("a driver"), "{}: {}", row.code, row.message);
            assert!(
                !message.contains("the system"),
                "{}: {}",
                row.code,
                row.message
            );
        }
    }

    #[test]
    fn every_row_is_one_sentence_with_at_most_one_fix_action() {
        for row in catalog() {
            // A full stop inside 127.0.0.1 or /var/run is not a sentence end:
            // count only a terminator that is followed by a space or the end
            // of the message and is not part of a number.
            let characters: Vec<char> = row.message.chars().collect();
            let sentences = characters
                .iter()
                .enumerate()
                .filter(|(index, character)| {
                    matches!(character, '.' | '?' | '!')
                        && characters
                            .get(index + 1)
                            .is_none_or(|next| next.is_whitespace())
                        && !characters
                            .get(index.wrapping_sub(1))
                            .is_some_and(|previous| previous.is_ascii_digit())
                })
                .count();
            assert!(
                sentences <= 2,
                "{} is longer than a cause sentence plus a fix sentence: {}",
                row.code,
                row.message
            );
            assert!(row.message.ends_with('.'), "{}", row.code);
        }
    }

    #[test]
    fn a_fix_that_cannot_be_performed_offers_no_button() {
        for code in [
            DiagnosticCode::UsbmuxChargeOnlyCable,
            DiagnosticCode::UsbMidiChargeOnlyCable,
            DiagnosticCode::UsbMidiAndroidPermissionPending,
            DiagnosticCode::UsbmuxCableNotDetected,
            DiagnosticCode::UsbMidiCableNotDetected,
        ] {
            for os in [HostOs::MacOs, HostOs::Windows, HostOs::Linux] {
                assert_eq!(
                    diagnostic(code, os).remediation.kind,
                    RemediationKind::None,
                    "{} must not offer a button that cannot work",
                    code.as_str()
                );
            }
        }
    }

    #[test]
    fn a_lost_link_is_blocked_and_never_disconnected() {
        let blocked = diagnostic(DiagnosticCode::TransportUsbDisconnected, HostOs::MacOs);
        assert_eq!(blocked.state, "Transport_Mismatch_Blocked");
        assert_eq!(blocked.remediation.kind, RemediationKind::RetryUsb);
        assert!(blocked.message.contains("will not switch to Wi-Fi on its own"));
    }

    #[test]
    fn the_catalog_covers_every_operating_system_for_every_unrestricted_code() {
        let rows = catalog();
        for code in DiagnosticCode::ALL {
            let count = rows.iter().filter(|row| row.code == code.as_str()).count();
            let expected = if code.restricted_to().is_some() { 1 } else { 3 };
            assert_eq!(count, expected, "{}", code.as_str());
        }
    }

    #[test]
    fn each_row_carries_its_state_transport_and_operating_system() {
        for row in catalog() {
            assert!(!row.state.is_empty());
            assert!(matches!(row.transport, "usbmuxd" | "USB-MIDI" | "Wi-Fi"));
            assert!(matches!(row.os, "macOS" | "Windows" | "Linux"));
        }
    }

    #[test]
    fn staff_confirmation_required_is_action_required_with_check_again() {
        for os in [HostOs::MacOs, HostOs::Windows, HostOs::Linux] {
            let row = diagnostic(DiagnosticCode::TransportStaffConfirmationRequired, os);
            assert_eq!(row.code, "transport.staff-confirmation-required");
            assert_eq!(row.state, "USB_CableDetected_ActionRequired");
            assert_eq!(row.remediation.kind, RemediationKind::CheckAgain);
            assert!(row.message.contains("MeloPresto staff"));
        }
    }
}
