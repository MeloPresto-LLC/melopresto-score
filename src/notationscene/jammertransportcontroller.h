/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * Copyright (C) 2026 MeloPresto LLC
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>

namespace mu::notation {
/// Qt ViewModel / controller facade over the Rust `melo-score-usb` transport
/// state machine, diagnostics catalogue, USB-MIDI SysEx reassembler, and
/// usbmuxd probe client.
///
/// Exposes the exact 5-state contract and zero-silent-fallback invariants for
/// UI binding (Score top-bar transport pill and connection popover) without
/// introducing any widgets or QML presentation itself.
class JammerTransportController : public QObject
{
    Q_OBJECT

public:
    /// The five exposed transport states (exact UX specification names).
    enum class State {
        Disconnected,
        USB_CableDetected_ActionRequired,
        USB_Connected,
        WiFi_Connected,
        Transport_Mismatch_Blocked
    };
    Q_ENUM(State)

    /// User-selected or currently active transport. Stored separately from
    /// `State` so USB stays selected across a mid-session cable drop.
    enum class Transport {
        None,
        Usb,
        Wifi
    };
    Q_ENUM(Transport)

    /// Structured remediation action paired with a diagnostic.
    enum class RemediationKind {
        None,
        CheckAgain,
        OpenMicrosoftStore,
        CopyCommand,
        ShowSetupNote,
        RetryUsb,
        SwitchToWifi,
        UseUsb
    };
    Q_ENUM(RemediationKind)

    /// Discrete actions available in the current state.
    enum class Action {
        RetryUsb,
        SwitchToWifi,
        CheckAgain,
        Disconnect,
        UseUsb
    };
    Q_ENUM(Action)

    /// Mobile device family used to select OS-accurate diagnostic copy.
    enum class PhoneKind {
        Iphone,
        Android
    };
    Q_ENUM(PhoneKind)

    /// Handshake and Score staff-confirmation lifecycle phase reported by the
    /// native MIDI link layer. Only `StaffConfirmed` may advance the transport
    /// machine into `USB_Connected` or `WiFi_Connected`.
    enum class NativeHandshakePhase {
        Pending,
        StaffConfirmed,
        StaffFailed,
        Disconnected
    };
    Q_ENUM(NativeHandshakePhase)

    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString stateName READ stateName NOTIFY stateChanged)
    Q_PROPERTY(Transport selectedTransport READ selectedTransport NOTIFY selectedTransportChanged)
    Q_PROPERTY(Transport activeTransport READ activeTransport NOTIFY activeTransportChanged)
    Q_PROPERTY(PhoneKind phoneKind READ phoneKind NOTIFY stateChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(bool cablePresent READ cablePresent NOTIFY stateChanged)
    Q_PROPERTY(bool usbOffer READ usbOffer NOTIFY stateChanged)
    Q_PROPERTY(bool wifiSocketPermitted READ wifiSocketPermitted NOTIFY selectedTransportChanged)
    Q_PROPERTY(bool usbListenerPermitted READ usbListenerPermitted NOTIFY selectedTransportChanged)

    Q_PROPERTY(QString diagnosticCode READ diagnosticCode NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticMessage READ diagnosticMessage NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticTransport READ diagnosticTransport NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticOs READ diagnosticOs NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticCause READ diagnosticCause NOTIFY diagnosticChanged)
    Q_PROPERTY(RemediationKind remediationKind READ remediationKind NOTIFY diagnosticChanged)
    Q_PROPERTY(QString remediationPayload READ remediationPayload NOTIFY diagnosticChanged)

    Q_PROPERTY(QStringList availableActions READ availableActions NOTIFY availableActionsChanged)
    Q_PROPERTY(bool canRetryUsb READ canRetryUsb NOTIFY availableActionsChanged)
    Q_PROPERTY(bool canSwitchToWifi READ canSwitchToWifi NOTIFY availableActionsChanged)
    Q_PROPERTY(bool canCheckAgain READ canCheckAgain NOTIFY availableActionsChanged)
    Q_PROPERTY(bool canDisconnect READ canDisconnect NOTIFY availableActionsChanged)
    Q_PROPERTY(bool canUseUsb READ canUseUsb NOTIFY availableActionsChanged)

    explicit JammerTransportController(QObject* parent = nullptr);
    ~JammerTransportController() override;

    /// Initializes or restores the per-device transport machine from persisted
    /// JSON preferences. Never switches a remembered USB selection to Wi-Fi
    /// because USB is unavailable. When `autoStartSavedUsb` is true and the
    /// restored selection permits USB listening, emits `startUsbRequested()`
    /// once so USB listening begins immediately on startup without opening the
    /// popover. Never auto-starts Wi-Fi on startup.
    void initializeSession(const QString& deviceKey, PhoneKind phone = PhoneKind::Iphone,
                           const QString& persistedPreferencesJson = QString(), const QString& hostOsOverride = QString(),
                           bool autoStartSavedUsb = true);
    void setPhoneKind(PhoneKind phone);

    State state() const { return m_state; }
    QString stateName() const { return m_stateName; }
    Transport selectedTransport() const { return m_selectedTransport; }
    Transport activeTransport() const { return m_activeTransport; }
    PhoneKind phoneKind() const { return m_phoneKind; }
    bool connecting() const { return m_connecting; }
    bool cablePresent() const { return m_cablePresent; }
    bool usbOffer() const { return m_usbOffer; }
    bool wifiSocketPermitted() const { return m_wifiSocketPermitted; }
    bool usbListenerPermitted() const { return m_usbListenerPermitted; }

    QString diagnosticCode() const { return m_diagnosticCode; }
    QString diagnosticMessage() const { return m_diagnosticMessage; }
    QString diagnosticTransport() const { return m_diagnosticTransport; }
    QString diagnosticOs() const { return m_diagnosticOs; }
    QString diagnosticCause() const { return m_diagnosticCause; }
    RemediationKind remediationKind() const { return m_remediationKind; }
    QString remediationPayload() const { return m_remediationPayload; }

    QStringList availableActions() const { return m_availableActions; }
    bool hasAction(Action action) const;
    bool canRetryUsb() const { return hasAction(Action::RetryUsb); }
    bool canSwitchToWifi() const { return hasAction(Action::SwitchToWifi); }
    bool canCheckAgain() const { return hasAction(Action::CheckAgain); }
    bool canDisconnect() const { return hasAction(Action::Disconnect); }
    bool canUseUsb() const { return hasAction(Action::UseUsb); }

    /// Serialized per-device transport preferences suitable for QSettings.
    QString persistedPreferencesJson() const { return m_preferencesJson; }

    // Backend transport notifications (called by MidiInputOutputController).
    void notifyUsbLinkVerified();
    void notifyStaffConfirmationPending();
    void notifyStaffConfirmationFailed();
    void notifyUsbCableUnusable(const QString& diagnosticCode);
    void notifyUsbNoCableAfterWait(const QString& diagnosticCode);
    void notifyUsbCableUnplugged();
    void notifyUsbTransportError(const QString& diagnosticCode);
    void notifyCableAttached();
    void notifyCableDetached();
    void notifyWifiPaired();
    void notifyWifiDropped();

    /// Applies one native handshake / staff-confirmation phase transition to
    /// `controller`, guaranteeing that the pill only enters `USB_Connected` or
    /// `WiFi_Connected` on `NativeHandshakePhase::StaffConfirmed` and leaves
    /// connected on failure or disconnect.
    static void applyNativeHandshakePhase(JammerTransportController& controller, Transport linkTransport, NativeHandshakePhase phase);

    /// Feeds one complete MIDI 1.0 SysEx message into the ScoreWire USB-MIDI
    /// reassembler. Returns true when a complete, checksum-verified payload is
    /// ready in `outPayload` (with `outKind` set to UmpStream/SnapshotJson/Control).
    /// Foreign SysEx messages set `*outForeign = true` and return false without
    /// altering controller state.
    bool pushUsbMidiSysEx(const QByteArray& sysex, QString* outKind = nullptr, QByteArray* outPayload = nullptr, bool* outForeign = nullptr,
                          QString* outErrorCode = nullptr);
    void resetUsbMidiReassembler();

    /// Encodes one ScoreWire payload (`kind` = "UmpStream", "SnapshotJson", or
    /// "Control") into complete `F0 7D 4D 50 ... F7` MIDI 1.0 SysEx chunks via
    /// `melo-score-usb`'s `usbmidi_encode` op. Returns an empty list on error.
    QList<QByteArray> encodeUsbMidiSysEx(const QString& kind, const QByteArray& payload, QString* outError = nullptr);

    /// Probes usbmuxd for a cabled, trusted iPhone listening on `jammerPort`.
    /// Returns the raw JSON reply from `melo-score-usb` (`ok`, `socket`,
    /// `is_unix_socket`, `device`, or `code` + `diagnostic`).
    QJsonObject probeUsbmux(quint16 jammerPort, int timeoutMs = 3000, bool linuxIphoneEnabled = true,
                            const QString& tcpEndpointOverride = QString()) const;
    static void releaseUsbmuxSocket(qint64 socketHandle);

public slots:
    void selectTransport(Transport transport);
    void retryUsb();
    void switchToWifi();
    void checkAgain();
    void useUsb();
    void disconnect();

signals:
    void stateChanged();
    void selectedTransportChanged();
    void activeTransportChanged();
    void diagnosticChanged();
    void availableActionsChanged();
    void preferencesChanged(const QString& preferencesJson);

    // Backend orchestration requests.
    void startUsbRequested();
    void startWifiRequested();
    void recheckUsbRequested();
    void stopTransportRequested();

private:
    void ensureSession();
    void closeSession();
    QJsonObject callUsbRequest(const QJsonObject& request) const;
    bool applyEvent(const QString& eventName, const QString& diagnosticCode = QString());
    void applySessionReply(const QJsonObject& sessionObject);

    static State parseState(const QString& value);
    static Transport parseTransport(const QString& value);
    static PhoneKind parsePhoneKind(const QString& value);
    static RemediationKind parseRemediationKind(const QString& value);
    static QString phoneKindString(PhoneKind phone);
    static QString actionName(Action action);

    std::uint64_t m_sessionHandle = 0;
    std::uint16_t m_nextUsbMidiMessageId = 1;
    QString m_deviceKey = QStringLiteral("default");
    QString m_hostOsOverride;
    QString m_preferencesJson = QStringLiteral("{}");

    State m_state = State::Disconnected;
    QString m_stateName = QStringLiteral("Disconnected");
    Transport m_selectedTransport = Transport::None;
    Transport m_activeTransport = Transport::None;
    PhoneKind m_phoneKind = PhoneKind::Iphone;
    bool m_connecting = false;
    bool m_cablePresent = false;
    bool m_usbOffer = false;
    bool m_wifiSocketPermitted = false;
    bool m_usbListenerPermitted = false;

    QString m_diagnosticCode;
    QString m_diagnosticMessage;
    QString m_diagnosticTransport;
    QString m_diagnosticOs;
    QString m_diagnosticCause;
    RemediationKind m_remediationKind = RemediationKind::None;
    QString m_remediationPayload;

    QStringList m_availableActions;
};
}
