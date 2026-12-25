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

#include "jammertransportcontroller.h"

#include "engraving/melo/melo_score_usb.h"

#include <QJsonArray>
#include <QJsonDocument>

using namespace mu::notation;

namespace {
QJsonArray bytesToJson(const QByteArray& bytes)
{
    QJsonArray array;
    for (unsigned char byte : bytes) {
        array.append(int(byte));
    }
    return array;
}

QByteArray jsonToBytes(const QJsonArray& array)
{
    QByteArray bytes;
    bytes.reserve(array.size());
    for (const QJsonValue& value : array) {
        bytes.append(static_cast<char>(value.toInt() & 0xFF));
    }
    return bytes;
}
}

JammerTransportController::JammerTransportController(QObject* parent)
    : QObject(parent)
{
}

JammerTransportController::~JammerTransportController()
{
    closeSession();
}

void JammerTransportController::initializeSession(const QString& deviceKey, PhoneKind phone,
                                                  const QString& persistedPreferencesJson,
                                                  const QString& hostOsOverride,
                                                  bool autoStartSavedUsb)
{
    closeSession();
    m_deviceKey = deviceKey.isEmpty() ? QStringLiteral("default") : deviceKey;
    m_phoneKind = phone;
    m_hostOsOverride = hostOsOverride;

    QJsonObject request {
        { QStringLiteral("op"), QStringLiteral("transport_new") },
        { QStringLiteral("phone"), phoneKindString(phone) },
        { QStringLiteral("device_key"), m_deviceKey },
        { QStringLiteral("preferences"),
          persistedPreferencesJson.isEmpty() ? QStringLiteral("{}") : persistedPreferencesJson },
    };
    if (!m_hostOsOverride.isEmpty()) {
        request.insert(QStringLiteral("os"), m_hostOsOverride);
    }

    const QJsonObject reply = callUsbRequest(request);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return;
    }

    m_sessionHandle = reply.value(QStringLiteral("handle")).toVariant().toULongLong();
    applySessionReply(reply.value(QStringLiteral("session")).toObject());

    if (!autoStartSavedUsb && m_selectedTransport != Transport::None) {
        // User explicitly disconnected previously: stay disconnected without
        // starting any listener or clearing the remembered preference.
        applyEvent(QStringLiteral("disconnect"));
        return;
    }

    if (autoStartSavedUsb && m_usbListenerPermitted) {
        emit startUsbRequested();
    }
}

void JammerTransportController::setPhoneKind(PhoneKind phone)
{
    ensureSession();
    if (m_sessionHandle == 0) {
        return;
    }

    const QJsonObject reply = callUsbRequest({
        { QStringLiteral("op"), QStringLiteral("transport_set_phone") },
        { QStringLiteral("handle"), qint64(m_sessionHandle) },
        { QStringLiteral("phone"), phoneKindString(phone) },
    });
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return;
    }

    applySessionReply(reply.value(QStringLiteral("session")).toObject());
}

void JammerTransportController::ensureSession()
{
    if (m_sessionHandle == 0) {
        initializeSession(m_deviceKey, m_phoneKind, m_preferencesJson, m_hostOsOverride, /*autoStartSavedUsb*/ false);
    }
}

void JammerTransportController::closeSession()
{
    if (m_sessionHandle == 0) {
        return;
    }
    callUsbRequest({
        { QStringLiteral("op"), QStringLiteral("transport_close") },
        { QStringLiteral("handle"), qint64(m_sessionHandle) },
    });
    m_sessionHandle = 0;
}

QJsonObject JammerTransportController::callUsbRequest(const QJsonObject& request) const
{
    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
    char* raw = melo_score_usb_request(payload.constData());
    if (!raw) {
        return QJsonObject { { QStringLiteral("ok"), false } };
    }
    const QByteArray response(raw);
    melo_score_usb_free(raw);
    return QJsonDocument::fromJson(response).object();
}

bool JammerTransportController::applyEvent(const QString& eventName, const QString& diagnosticCode)
{
    ensureSession();
    if (m_sessionHandle == 0) {
        return false;
    }

    QJsonObject request {
        { QStringLiteral("op"), QStringLiteral("transport_event") },
        { QStringLiteral("handle"), qint64(m_sessionHandle) },
        { QStringLiteral("event"), eventName },
    };
    if (!diagnosticCode.isEmpty()) {
        request.insert(QStringLiteral("code"), diagnosticCode);
    }

    const QJsonObject reply = callUsbRequest(request);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return false;
    }

    applySessionReply(reply.value(QStringLiteral("session")).toObject());
    return reply.value(QStringLiteral("changed")).toBool();
}

void JammerTransportController::applySessionReply(const QJsonObject& sessionObject)
{
    const QJsonObject snapshot = sessionObject.value(QStringLiteral("snapshot")).toObject();
    if (snapshot.isEmpty()) {
        return;
    }

    const QString nextStateName = snapshot.value(QStringLiteral("state")).toString();
    const State nextState = parseState(nextStateName);
    const Transport nextSelected = parseTransport(snapshot.value(QStringLiteral("selected_transport")).toString());
    const Transport nextActive = parseTransport(snapshot.value(QStringLiteral("active_transport")).toString());
    const PhoneKind nextPhone = parsePhoneKind(snapshot.value(QStringLiteral("phone")).toString());
    const bool nextConnecting = snapshot.value(QStringLiteral("connecting")).toBool();
    const bool nextCablePresent = snapshot.value(QStringLiteral("cable_present")).toBool();
    const bool nextUsbOffer = snapshot.value(QStringLiteral("usb_offer")).toBool();
    const bool nextWifiPermitted = snapshot.value(QStringLiteral("wifi_socket_permitted")).toBool();
    const bool nextUsbPermitted = snapshot.value(QStringLiteral("usb_listener_permitted")).toBool();

    const QJsonObject diag = snapshot.value(QStringLiteral("diagnostic")).toObject();
    const QString nextDiagCode = diag.value(QStringLiteral("code")).toString();
    const QString nextDiagMessage = diag.value(QStringLiteral("message")).toString();
    const QString nextDiagTransport = diag.value(QStringLiteral("transport")).toString();
    const QString nextDiagOs = diag.value(QStringLiteral("os")).toString();
    const QString nextDiagCause = snapshot.value(QStringLiteral("diagnostic_cause")).toString();
    const QJsonObject remediation = diag.value(QStringLiteral("remediation")).toObject();
    const RemediationKind nextRemediationKind
        = parseRemediationKind(remediation.value(QStringLiteral("kind")).toString());
    const QString nextRemediationPayload = remediation.value(QStringLiteral("payload")).toString();

    QStringList nextActions;
    for (const QJsonValue& value : snapshot.value(QStringLiteral("actions")).toArray()) {
        nextActions.append(value.toString());
    }

    const QString nextPreferences = sessionObject.value(QStringLiteral("preferences")).toString();

    const bool didStateChange = (m_state != nextState || m_stateName != nextStateName
                                 || m_phoneKind != nextPhone
                                 || m_connecting != nextConnecting
                                 || m_cablePresent != nextCablePresent
                                 || m_usbOffer != nextUsbOffer);
    const bool didSelectedChange = (m_selectedTransport != nextSelected
                                    || m_wifiSocketPermitted != nextWifiPermitted
                                    || m_usbListenerPermitted != nextUsbPermitted);
    const bool didActiveChange = (m_activeTransport != nextActive);
    const bool didDiagChange = (m_diagnosticCode != nextDiagCode
                                || m_diagnosticMessage != nextDiagMessage
                                || m_diagnosticTransport != nextDiagTransport
                                || m_diagnosticOs != nextDiagOs
                                || m_diagnosticCause != nextDiagCause
                                || m_remediationKind != nextRemediationKind
                                || m_remediationPayload != nextRemediationPayload);
    const bool didActionsChange = (m_availableActions != nextActions);
    const bool didPrefsChange = (!nextPreferences.isEmpty() && m_preferencesJson != nextPreferences);

    m_state = nextState;
    m_stateName = nextStateName;
    m_selectedTransport = nextSelected;
    m_activeTransport = nextActive;
    m_phoneKind = nextPhone;
    m_connecting = nextConnecting;
    m_cablePresent = nextCablePresent;
    m_usbOffer = nextUsbOffer;
    m_wifiSocketPermitted = nextWifiPermitted;
    m_usbListenerPermitted = nextUsbPermitted;

    m_diagnosticCode = nextDiagCode;
    m_diagnosticMessage = nextDiagMessage;
    m_diagnosticTransport = nextDiagTransport;
    m_diagnosticOs = nextDiagOs;
    m_diagnosticCause = nextDiagCause;
    m_remediationKind = nextRemediationKind;
    m_remediationPayload = nextRemediationPayload;

    m_availableActions = nextActions;
    if (!nextPreferences.isEmpty()) {
        m_preferencesJson = nextPreferences;
    }

    if (didSelectedChange) {
        emit selectedTransportChanged();
    }
    if (didActiveChange) {
        emit activeTransportChanged();
    }
    if (didStateChange) {
        emit stateChanged();
    }
    if (didDiagChange) {
        emit diagnosticChanged();
    }
    if (didActionsChange) {
        emit availableActionsChanged();
    }
    if (didPrefsChange) {
        emit preferencesChanged(m_preferencesJson);
    }
}

bool JammerTransportController::hasAction(Action action) const
{
    return m_availableActions.contains(actionName(action));
}

void JammerTransportController::selectTransport(Transport transport)
{
    switch (transport) {
    case Transport::Usb:
        applyEvent(QStringLiteral("select_usb"));
        emit startUsbRequested();
        break;
    case Transport::Wifi:
        applyEvent(QStringLiteral("select_wifi"));
        emit startWifiRequested();
        break;
    case Transport::None:
        disconnect();
        break;
    }
}

void JammerTransportController::retryUsb()
{
    applyEvent(QStringLiteral("retry_usb"));
    emit startUsbRequested();
}

void JammerTransportController::switchToWifi()
{
    applyEvent(QStringLiteral("switch_to_wifi"));
    emit startWifiRequested();
}

void JammerTransportController::checkAgain()
{
    applyEvent(QStringLiteral("check_again"));
    if (m_usbListenerPermitted) {
        emit recheckUsbRequested();
    } else if (m_wifiSocketPermitted) {
        emit startWifiRequested();
    }
}

void JammerTransportController::useUsb()
{
    applyEvent(QStringLiteral("use_usb"));
    emit startUsbRequested();
}

void JammerTransportController::disconnect()
{
    applyEvent(QStringLiteral("disconnect"));
    emit stopTransportRequested();
}

void JammerTransportController::notifyUsbLinkVerified()
{
    applyEvent(QStringLiteral("usb_link_verified"));
}

void JammerTransportController::notifyStaffConfirmationPending()
{
    applyEvent(QStringLiteral("staff_confirmation_pending"));
}

void JammerTransportController::notifyStaffConfirmationFailed()
{
    applyEvent(QStringLiteral("staff_confirmation_failed"));
}

void JammerTransportController::applyNativeHandshakePhase(JammerTransportController& controller,
                                                          Transport linkTransport,
                                                          NativeHandshakePhase phase)
{
    switch (phase) {
    case NativeHandshakePhase::Pending:
        controller.notifyStaffConfirmationPending();
        break;
    case NativeHandshakePhase::StaffConfirmed:
        if (linkTransport == Transport::Usb) {
            controller.notifyUsbLinkVerified();
        } else if (linkTransport == Transport::Wifi) {
            controller.notifyWifiPaired();
        }
        break;
    case NativeHandshakePhase::StaffFailed:
        controller.notifyStaffConfirmationFailed();
        break;
    case NativeHandshakePhase::Disconnected:
        if (linkTransport == Transport::Usb) {
            controller.notifyUsbCableUnplugged();
        } else if (linkTransport == Transport::Wifi) {
            controller.notifyWifiDropped();
        } else {
            controller.disconnect();
        }
        break;
    }
}

void JammerTransportController::notifyUsbCableUnusable(const QString& diagnosticCode)
{
    applyEvent(QStringLiteral("usb_cable_unusable"), diagnosticCode);
}

void JammerTransportController::notifyUsbNoCableAfterWait(const QString& diagnosticCode)
{
    applyEvent(QStringLiteral("usb_no_cable_after_wait"), diagnosticCode);
}

void JammerTransportController::notifyUsbCableUnplugged()
{
    applyEvent(QStringLiteral("usb_cable_unplugged"));
}

void JammerTransportController::notifyUsbTransportError(const QString& diagnosticCode)
{
    applyEvent(QStringLiteral("usb_transport_error"), diagnosticCode);
}

void JammerTransportController::notifyCableAttached()
{
    applyEvent(QStringLiteral("cable_attached"));
}

void JammerTransportController::notifyCableDetached()
{
    applyEvent(QStringLiteral("cable_detached"));
}

void JammerTransportController::notifyWifiPaired()
{
    applyEvent(QStringLiteral("wifi_paired"));
}

void JammerTransportController::notifyWifiDropped()
{
    applyEvent(QStringLiteral("wifi_dropped"));
}

bool JammerTransportController::pushUsbMidiSysEx(const QByteArray& sysex, QString* outKind, QByteArray* outPayload,
                                                 bool* outForeign, QString* outErrorCode)
{
    if (outForeign) {
        *outForeign = false;
    }
    if (outErrorCode) {
        outErrorCode->clear();
    }
    ensureSession();
    if (m_sessionHandle == 0 || sysex.isEmpty()) {
        return false;
    }

    const QJsonObject reply = callUsbRequest({
        { QStringLiteral("op"), QStringLiteral("usbmidi_push") },
        { QStringLiteral("handle"), qint64(m_sessionHandle) },
        { QStringLiteral("bytes"), bytesToJson(sysex) },
    });

    if (reply.value(QStringLiteral("foreign")).toBool()) {
        if (outForeign) {
            *outForeign = true;
        }
        return false;
    }
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        if (outErrorCode) {
            *outErrorCode = reply.value(QStringLiteral("code")).toString();
        }
        return false;
    }
    if (!reply.value(QStringLiteral("complete")).toBool()) {
        return false;
    }
    if (outKind) {
        *outKind = reply.value(QStringLiteral("kind")).toString();
    }
    if (outPayload) {
        *outPayload = jsonToBytes(reply.value(QStringLiteral("payload")).toArray());
    }
    return true;
}

void JammerTransportController::resetUsbMidiReassembler()
{
    if (m_sessionHandle == 0) {
        return;
    }
    callUsbRequest({
        { QStringLiteral("op"), QStringLiteral("usbmidi_reset") },
        { QStringLiteral("handle"), qint64(m_sessionHandle) },
    });
}

QList<QByteArray> JammerTransportController::encodeUsbMidiSysEx(const QString& kind, const QByteArray& payload, QString* outError)
{
    if (outError) {
        outError->clear();
    }

    const std::uint16_t messageId = m_nextUsbMidiMessageId;
    m_nextUsbMidiMessageId = static_cast<std::uint16_t>((m_nextUsbMidiMessageId + 1) & 0x3FFF);
    if (m_nextUsbMidiMessageId == 0) {
        m_nextUsbMidiMessageId = 1;
    }

    const QJsonObject reply = callUsbRequest({
        { QStringLiteral("op"), QStringLiteral("usbmidi_encode") },
        { QStringLiteral("kind"), kind },
        { QStringLiteral("message_id"), int(messageId) },
        { QStringLiteral("bytes"), bytesToJson(payload) },
    });

    if (!reply.value(QStringLiteral("ok")).toBool()) {
        if (outError) {
            *outError = reply.value(QStringLiteral("message")).toString(QStringLiteral("usbmidi_encode failed"));
        }
        return {};
    }

    QList<QByteArray> messages;
    const QJsonArray encoded = reply.value(QStringLiteral("messages")).toArray();
    messages.reserve(encoded.size());
    for (const QJsonValue& msgVal : encoded) {
        messages.append(jsonToBytes(msgVal.toArray()));
    }
    return messages;
}

QJsonObject JammerTransportController::probeUsbmux(quint16 jammerPort, int timeoutMs, bool linuxIphoneEnabled,
                                                   const QString& tcpEndpointOverride) const
{
    QJsonObject request {
        { QStringLiteral("op"), QStringLiteral("usbmux_probe") },
        { QStringLiteral("port"), int(jammerPort) },
        { QStringLiteral("timeout_ms"), timeoutMs },
        { QStringLiteral("linux_iphone_enabled"), linuxIphoneEnabled },
    };
    if (!m_hostOsOverride.isEmpty()) {
        request.insert(QStringLiteral("os"), m_hostOsOverride);
    }
    if (!tcpEndpointOverride.isEmpty()) {
        request.insert(QStringLiteral("tcp_endpoint"), tcpEndpointOverride);
    }
    return callUsbRequest(request);
}

void JammerTransportController::releaseUsbmuxSocket(qint64 socketHandle)
{
    if (socketHandle < 0) {
        return;
    }
    const QJsonObject request {
        { QStringLiteral("op"), QStringLiteral("usbmux_release") },
        { QStringLiteral("socket"), socketHandle },
    };
    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
    char* raw = melo_score_usb_request(payload.constData());
    if (raw) {
        melo_score_usb_free(raw);
    }
}

JammerTransportController::State JammerTransportController::parseState(const QString& value)
{
    if (value == QStringLiteral("USB_CableDetected_ActionRequired")) {
        return State::USB_CableDetected_ActionRequired;
    }
    if (value == QStringLiteral("USB_Connected")) {
        return State::USB_Connected;
    }
    if (value == QStringLiteral("WiFi_Connected")) {
        return State::WiFi_Connected;
    }
    if (value == QStringLiteral("Transport_Mismatch_Blocked")) {
        return State::Transport_Mismatch_Blocked;
    }
    return State::Disconnected;
}

JammerTransportController::Transport JammerTransportController::parseTransport(const QString& value)
{
    if (value == QStringLiteral("USB")) {
        return Transport::Usb;
    }
    if (value == QStringLiteral("Wi-Fi")) {
        return Transport::Wifi;
    }
    return Transport::None;
}

JammerTransportController::PhoneKind JammerTransportController::parsePhoneKind(const QString& value)
{
    if (value.compare(QStringLiteral("Android"), Qt::CaseInsensitive) == 0) {
        return PhoneKind::Android;
    }
    return PhoneKind::Iphone;
}

JammerTransportController::RemediationKind JammerTransportController::parseRemediationKind(const QString& value)
{
    if (value == QStringLiteral("CheckAgain")) {
        return RemediationKind::CheckAgain;
    }
    if (value == QStringLiteral("OpenMicrosoftStore")) {
        return RemediationKind::OpenMicrosoftStore;
    }
    if (value == QStringLiteral("CopyCommand")) {
        return RemediationKind::CopyCommand;
    }
    if (value == QStringLiteral("ShowSetupNote")) {
        return RemediationKind::ShowSetupNote;
    }
    if (value == QStringLiteral("RetryUsb")) {
        return RemediationKind::RetryUsb;
    }
    if (value == QStringLiteral("SwitchToWifi")) {
        return RemediationKind::SwitchToWifi;
    }
    if (value == QStringLiteral("UseUsb")) {
        return RemediationKind::UseUsb;
    }
    return RemediationKind::None;
}

QString JammerTransportController::phoneKindString(PhoneKind phone)
{
    return phone == PhoneKind::Android ? QStringLiteral("Android") : QStringLiteral("iPhone");
}

QString JammerTransportController::actionName(Action action)
{
    switch (action) {
    case Action::RetryUsb:
        return QStringLiteral("RetryUsb");
    case Action::SwitchToWifi:
        return QStringLiteral("SwitchToWifi");
    case Action::CheckAgain:
        return QStringLiteral("CheckAgain");
    case Action::Disconnect:
        return QStringLiteral("Disconnect");
    case Action::UseUsb:
        return QStringLiteral("UseUsb");
    }
    return QString();
}
