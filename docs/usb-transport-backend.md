<!-- SPDX-License-Identifier: GPL-3.0-only -->
# Score USB Jammer Receiver Backend

This document describes the backend transport architecture, Qt ViewModel interface (`JammerTransportController`), 6-OS-pair diagnostic catalogue, and packaging/sandbox findings for receiving MeloPresto Jammer note entry over USB in MeloPresto Score (issue #139).

---

## 1. Hybrid ScoreWire Transport Architecture

| Mobile OS | Desktop OS | USB Transport | Endpoint / Backend | Protocol Payload |
|---|---|---|---|---|
| iOS | macOS | `usbmuxd` TCP tunnel | `/var/run/usbmuxd` (built into macOS) | Shipping TLS 1.3 (`melopresto-score/2`) + 32-byte pairing secret + MIDI-CI / UMP / SysEx8 |
| iOS | Windows | `usbmuxd` TCP tunnel | `127.0.0.1:27015` (Apple Mobile Device Service via Microsoft Store "Apple Devices" app) | Same shipping TLS 1.3 + MIDI-CI / UMP / SysEx8 |
| iOS | Linux | `usbmuxd` TCP tunnel (on by default; needs the distro `usbmuxd` service) | `/var/run/usbmuxd` (distro `usbmuxd` package) | Same shipping TLS 1.3 + MIDI-CI / UMP / SysEx8 |
| Android | macOS | Class-compliant USB-MIDI | CoreMIDI (`CoreMidiInPort::sysExReceived()`) | ScoreWire 7-bit SysEx framing ([`docs/usb-midi-scorewire-framing.md`](usb-midi-scorewire-framing.md)) |
| Android | Windows | Class-compliant USB-MIDI | WinMM (`WinMidiInPort::sysExReceived()`) | Same ScoreWire 7-bit SysEx framing |
| Android | Linux | Class-compliant USB-MIDI | ALSA sequencer (`AlsaMidiInPort::sysExReceived()`) | Same ScoreWire 7-bit SysEx framing |

**iOS -> macOS is `usbmuxd`-primary.** No macOS Audio MIDI Setup / IDAM path or diagnostic is implemented or emitted.

**Component layout:**
- `src/engraving/melo/score-usb/` (`melo-score-usb` Rust staticlib, C header `src/engraving/melo/melo_score_usb.h`):
  - `usbmux.rs` + `plist.rs`: XML plist protocol v1 client (`ListDevices`, `ReadPairRecord`, `Connect` with network-byte-order port, `Listen` attach/detach/paired watcher), OS endpoint selection, fault classification.
  - `usbmidi.rs`: ScoreWire 7-bit SysEx encoder/decoder, CRC-32, bounded single-message reassembler.
  - `transport.rs`: 5-state transport machine, per-device preference persistence, zero-silent-fallback enforcement.
  - `diagnostics.rs`: Complete 6-OS-pair diagnostic catalogue and remediation metadata.
- `src/engraving/melo/score-link/` (`melo-score-link` Rust staticlib, C header `src/engraving/melo/melo_score_link.h`):
  - `melo_score_link_usb_arm(...)`: adopts an already-connected `usbmuxd` socket (both `AF_UNIX` on macOS/Linux and `AF_INET` TCP on Windows) and runs the unchanged TLS 1.3 + pairing-secret server handshake without Bonjour advertisement.
- `src/framework/midi/`:
  - `IMidiInPort::sysExReceived()` backed by `SysExAccumulator` across `CoreMidiInPort` (UMP SysEx7 on macOS 11+ and legacy `MIDIPacket`), `WinMidiInPort` (`MIM_LONGDATA`), and `AlsaMidiInPort` (`SND_SEQ_EVENT_SYSEX`), leaving existing MIDI input events untouched.
- `src/notationscene/jammertransportcontroller.{h,cpp}` + `src/notationscene/internal/midiinputoutputcontroller.{h,cpp}`:
  - Qt `QObject` ViewModel facade (`JammerTransportController`) wired into `MidiInputOutputController` for both `usbmuxd` and USB-MIDI SysEx input, enforcing zero silent fallback and opt-in startup (security review #27).

---

## 2. Controller / ViewModel Interface (`JammerTransportController`)

Header: [`src/notationscene/jammertransportcontroller.h`](../src/notationscene/jammertransportcontroller.h) (namespace `mu::notation`, inherits `QObject`).

### 2.1 Enums (`Q_ENUM`)

- `State` (exact 5 exposed states — `"USB connecting"` is carried by the `connecting` boolean, never a 6th state):
  - `Disconnected`
  - `USB_CableDetected_ActionRequired`
  - `USB_Connected`
  - `WiFi_Connected`
  - `Transport_Mismatch_Blocked`
- `Transport`: `None`, `Usb`, `Wifi`
- `RemediationKind`: `None`, `CheckAgain`, `OpenMicrosoftStore`, `CopyCommand`, `ShowSetupNote`, `RetryUsb`, `SwitchToWifi`, `UseUsb`
- `Action`: `RetryUsb`, `SwitchToWifi`, `CheckAgain`, `Disconnect`, `UseUsb`
- `PhoneKind`: `Iphone`, `Android`

### 2.2 Mapping to Score Top-Bar Pill & Connection Popover

| `JammerTransportController` Member | Type | Score Toolbar Pill Binding | Score Connection Popover Binding |
|---|---|---|---|
| `state` / `stateName` | `State` / `QString` | Selects pill glyph, label, and border style (see §2.3) | Selects popover body layout (connected summary, diagnostic card, or blocked banner) |
| `selectedTransport` | `Transport` | Keeps USB icon on pill during `Transport_Mismatch_Blocked` | Drives the checked segment of the `USB \| Wi-Fi` segmented control |
| `activeTransport` | `Transport` | Distinguishes live `USB` vs `Wi-Fi` vs inactive (`None`) | Controls `"Connected over USB."` / `"Connected over Wi-Fi."` summary |
| `connecting` | `bool` | Optional subtle busy hint while staying in the 5-state contract | Indicates active USB probe / Wi-Fi pairing attempt |
| `cablePresent` | `bool` | — | Reflects physical device presence |
| `usbOffer` | `bool` | Pill stays `Wi-Fi` (offer, never force) | Shows inline `"USB cable detected."` offer with **Use USB** button when `true` |
| `wifiSocketPermitted` | `bool` | — | Backend gate: Wi-Fi listener is refused whenever `false` |
| `usbListenerPermitted` | `bool` | — | Backend gate: USB listeners are active only when `true` |
| `diagnosticCode` | `QString` | Logged / screen-reader metadata | Stable diagnostic key (e.g. `usbmux.windows-apple-devices-missing`) |
| `diagnosticMessage` | `QString` | Screen-reader live-region announcement on state change | Single-sentence diagnostic body naming the exact OS component |
| `diagnosticTransport` / `diagnosticOs` | `QString` | — | Transport (`usbmuxd`, `USB-MIDI`, `Wi-Fi`) and OS (`macOS`, `Windows`, `Linux`) metadata |
| `diagnosticCause` | `QString` | — | Optional underlying error code when `Transport_Mismatch_Blocked` came from a transport fault |
| `remediationKind` | `RemediationKind` | — | Determines the single fix button (none if `None`) |
| `remediationPayload` | `QString` | — | Store URI (`ms-windows-store://...`), distro command string, or setup-note ID |
| `availableActions` | `QStringList` | — | Authoritative list of action names valid in the current state |
| `canRetryUsb`, `canSwitchToWifi`, `canCheckAgain`, `canDisconnect`, `canUseUsb` | `bool` | — | Direct `visible` / `enabled` bindings for each popover action button |

### 2.3 Pill State Encoding Reference

| `state` | Pill Label | Transport Icon | State Glyph | Border Style |
|---|---|---|---|---|
| `Disconnected` | `Jammer · Not connected` | broken-link | open ring `○` | dashed muted |
| `USB_Connected` | `Jammer · USB` | USB | check in circle `✓` | solid Rosewood |
| `WiFi_Connected` | `Jammer · Wi-Fi` | Wi-Fi | check in circle `✓` | solid Rosewood |
| `USB_CableDetected_ActionRequired` | `Jammer · USB · Fix needed` | USB | triangle `!` | solid 2 pt Action ink |
| `Transport_Mismatch_Blocked` | `Jammer · USB disconnected` | USB | circle `✕` | dashed 2 pt Blocked ink |

### 2.4 Public Slots (User Actions)

- `selectTransport(Transport::Usb | Transport::Wifi)` — wired to the `USB | Wi-Fi` segmented control. Selecting a segment starts that transport immediately; choosing `Wifi` while `USB_Connected` is a deliberate switch, not a block.
- `retryUsb()` — primary action in `Transport_Mismatch_Blocked` and available in `USB_CableDetected_ActionRequired`.
- `switchToWifi()` — explicit opt-in exit to Wi-Fi from `Transport_Mismatch_Blocked` or `USB_CableDetected_ActionRequired`.
- `checkAgain()` — re-queries `usbmuxd` or USB-MIDI ports without claiming the user tapped Trust.
- `useUsb()` — accepts the `"USB cable detected"` offer while `WiFi_Connected` or `Disconnected`.
- `disconnect()` — stops active transport from any state and returns to `Disconnected` while preserving the per-device remembered transport for the next launch.

---

## 3. Diagnostic Catalogue (All 6 OS Pairs)

All codes are defined in `src/engraving/melo/score-usb/src/diagnostics.rs`.

| Code | State | OS | Transport | Remediation Kind | Payload |
|---|---|---|---|---|---|
| `usbmux.cable-not-detected` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `None` | — |
| `usbmux.charge-only-cable` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `None` | — |
| `usbmux.device-not-trusted` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `CheckAgain` | — |
| `usbmux.daemon-not-reachable` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `CheckAgain` | — |
| `usbmux.jammer-not-listening` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `CheckAgain` | — |
| `usbmux.sandbox-blocked` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `ShowSetupNote` | `score-sandbox-usb-access` |
| `usbmux.windows-apple-devices-missing` | `USB_CableDetected_ActionRequired` | Windows | `usbmuxd` | `OpenMicrosoftStore` | `ms-windows-store://pdp/?productid=9NP83LWLPZ9K` |
| `usbmux.linux-service-not-running` | `USB_CableDetected_ActionRequired` | Linux | `usbmuxd` | `CopyCommand` | `sudo apt install usbmuxd && sudo systemctl enable --now usbmuxd` |
| `usbmux.linux-sandbox-blocked` | `USB_CableDetected_ActionRequired` | Linux | `usbmuxd` | `ShowSetupNote` | `linux-usbmuxd-sandbox` |
| `usbmux.linux-iphone-not-supported-yet` | `USB_CableDetected_ActionRequired` | Linux | `usbmuxd` | `SwitchToWifi` | — |
| `usbmux.protocol-version-refused` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `CheckAgain` | — |
| `usbmidi.android-usb-mode-charging` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `USB-MIDI` | `CheckAgain` | — |
| `usbmidi.android-permission-pending` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `USB-MIDI` | `None` | — |
| `usbmidi.cable-not-detected` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `USB-MIDI` | `None` | — |
| `usbmidi.charge-only-cable` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `USB-MIDI` | `None` | — |
| `usbmidi.windows-port-not-listed` | `USB_CableDetected_ActionRequired` | Windows | `USB-MIDI` | `CheckAgain` | — |
| `usbmidi.linux-alsa-permission` | `USB_CableDetected_ActionRequired` | Linux | `USB-MIDI` | `ShowSetupNote` | `linux-alsa-rawmidi-udev` |
| `usbmidi.linux-flatpak-no-device-access` | `USB_CableDetected_ActionRequired` | Linux | `USB-MIDI` | `ShowSetupNote` | `linux-flatpak-device-access` |
| `usbmidi.linux-snap-alsa-denied` | `USB_CableDetected_ActionRequired` | Linux | `USB-MIDI` | `ShowSetupNote` | `linux-alsa-rawmidi-udev` |
| `usbmidi.frame-rejected` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `USB-MIDI` | `CheckAgain` | — |
| `transport.usb-disconnected` | `Transport_Mismatch_Blocked` | macOS, Windows, Linux | `usbmuxd` | `RetryUsb` | — |
| `transport.usb-cable-detected` | `WiFi_Connected` | macOS, Windows, Linux | `usbmuxd` | `UseUsb` | — |
| `transport.wifi-disconnected` | `Disconnected` | macOS, Windows, Linux | `Wi-Fi` | `CheckAgain` | — |
| `transport.usb-selected-waiting` | `USB_CableDetected_ActionRequired` | macOS, Windows, Linux | `usbmuxd` | `CheckAgain` | — |

---

## 4. Setup Notes (`ShowSetupNote` Payloads)

- **`linux-usbmuxd-sandbox`**:
  - Flatpak: ensure `/var/run/usbmuxd` is running on the host and permitted via `flatpak override --user --filesystem=/var/run/usbmuxd:ro com.melopresto.score`.
  - Snap: connect the `system-files` plug once installed: `sudo snap connect melopresto-score:usbmuxd-socket`.
- **`linux-alsa-rawmidi-udev`**:
  - Ensure your user belongs to the `audio` group (or add a udev rule granting `uaccess` on `/dev/snd/midi*` / `/dev/snd/seq`), then reconnect the USB cable.
  - On Snap, connect the ALSA plug if not auto-connected: `sudo snap connect melopresto-score:alsa`.
- **`linux-flatpak-device-access`**:
  - Grant device access for ALSA USB-MIDI: `flatpak override --user --device=all com.melopresto.score`, then restart Score.
- **`score-sandbox-usb-access`**:
  - The current Score package sandbox refused opening the host `usbmuxd` socket; check package permissions or use the Developer ID / unconfined desktop build.

---

## 5. Packaging & Sandbox Audit

### 5.1 Windows MSIX (`buildscripts/packaging/store/AppxManifest.xml.in`)

- The manifest declares `EntryPoint="Windows.FullTrustApplication"` and `<rescap:Capability Name="runFullTrust"/>`.
- Full-trust Win32 MSIX packages execute outside an AppContainer sandbox (`TokenIsAppContainer == 0`), so Windows AppContainer network loopback isolation (`CheckNetIsolation.exe LoopbackExempt`) does **not** restrict outbound TCP connections to `127.0.0.1:27015` (the Apple Mobile Device Service port provided by the Microsoft Store "Apple Devices" app). No additional capability is required in `AppxManifest.xml.in`.
- Empirical CI verification: `.github/workflows/score-store-packages.yml` runs `buildscripts/packaging/store/verify-msix-loopback.ps1` on `windows-2025`, packing and installing a `runFullTrust` MSIX generated from `AppxManifest.xml.in`, verifying package identity and `TokenIsAppContainer == 0`, completing a real `usbmuxd` plist `ListDevices` TCP exchange against `127.0.0.1:27015`, verifying `ConnectionRefused` when nothing is listening, and uploading the report as `score-windows-msix-loopback-report`.

### 5.2 Linux Flatpak (`buildscripts/packaging/store/flatpak/com.melopresto.score.yml`)

- Updated `finish-args` with:
  - `--device=dri` (narrowed from `--device=all` for GPU rendering without exposing unrelated host device nodes). In Score, `src/engraving/melo/score-usb/src/usbmidi.rs` performs pure ScoreWire SysEx framing/reassembly, while Linux MIDI I/O opens ALSA sequencer via `libasound` (`snd_seq_open` in `src/framework/midi/internal/platform/lin/alsamidiinport.cpp` and `alsamidioutport.cpp`, accessing `/dev/snd/seq`). The manifest already grants `--socket=pulseaudio`, which Flatpak documentation notes includes MIDI and ALSA `/dev/snd` access where supported by the host runtime; if a host sandbox denies `/dev/snd/seq`, Score reports `usbmidi.linux-flatpak-no-device-access` with the `flatpak override --user --device=all com.melopresto.score` fallback note.
  - `--filesystem=/var/run/usbmuxd:ro` (bind-mounts the host `usbmuxd` Unix domain socket so an iPhone USB tunnel can connect when the host Linux distribution runs `usbmuxd`, without granting write access to `/var/run`; when absent or blocked, Score surfaces its named Linux `usbmuxd` diagnostic).
- Validated with `buildscripts/packaging/store/flatpak/validate-flatpak-metadata.sh`.

### 5.3 Linux Snap (`buildscripts/packaging/store/snap.yaml.in`)

- **Confinement remains `strict`** (classic confinement is NOT enabled).
- **Android USB-MIDI**: covered by the existing `alsa` plug (`snap connect melopresto-score:alsa` if not auto-connected by a Snap Store assertion).
- **iPhone `usbmuxd`**: snapd has no built-in `usbmuxd` interface. `snap.yaml.in` declares a narrow `usbmuxd-socket` `system-files` plug (`write: [/run/usbmuxd]`, as Unix socket `connect()` requires write permission under AppArmor, which matches the resolved path rather than the `/var/run` symlink). Because `system-files` requires Snap Store review or manual `snap connect melopresto-score:usbmuxd-socket`, Score detects `EACCES`/`EPERM` on `/var/run/usbmuxd` and surfaces `usbmux.linux-sandbox-blocked` honestly rather than failing silently or switching to classic confinement.

### 5.4 macOS Developer ID Build (`buildscripts/packaging/macOS/entitlements.plist`)

- Confirmed: the Developer ID notarized DMG build is **not** App-Sandboxed (`com.apple.security.app-sandbox` is absent). Both CoreMIDI (for Android USB-MIDI) and `/var/run/usbmuxd` (for iOS `usbmuxd` tunneling) work without adding any new entitlement to `buildscripts/packaging/macOS/entitlements.plist`.
