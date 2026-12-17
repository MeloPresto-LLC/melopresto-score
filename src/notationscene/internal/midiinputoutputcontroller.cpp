/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2021 MuseScore Limited and others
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
#include "midiinputoutputcontroller.h"

#include "midi/miditypes.h"
#include "engraving/melo/melobridge.h"
#include "engraving/melo/melo_score_link.h"

#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QVBoxLayout>

#include "log.h"

using namespace mu::notation;
using namespace muse;
using namespace muse::midi;

void MidiInputOutputController::init()
{
    // The Jammer link no longer starts here: security review #27 found this
    // listener always-on at startup, unauthenticated, on every interface.
    // It now only starts when setNativeLinkEnabled(true) is called, which is
    // off by default and is the hook the "enable Jammer link" setting calls.
    dispatcher()->reg(this, "melo-start-jammer-input", [this]() { setNativeLinkEnabled(true); });
    dispatcher()->reg(this, "melo-stop-jammer-input", [this]() { setNativeLinkEnabled(false); });

    globalContext()->currentNotationChanged().onNotify(this, [this]() {
        if (m_nativeTimer.isActive() && !globalContext()->currentNotation()) {
            setNativeLinkEnabled(false);
        }
    });

    if (!midiConfiguration()->midiPortIsAvalaible()) {
        return;
    }

    checkInputConnection();
    checkOutputConnection();

    midiInPort()->availableDevicesChanged().onNotify(this, [this]() {
        checkInputConnection();
    });

    midiConfiguration()->midiInputDeviceIdChanged().onNotify(this, [this]() {
        MidiDeviceID deviceId = midiConfiguration()->midiInputDeviceId();
        Ret ret = midiInPort()->connect(deviceId);
        if (!ret) {
            LOGW() << "failed connect to input device, deviceID: " << deviceId << ", err: " << ret.text();
        }
    });

    midiOutPort()->availableDevicesChanged().onNotify(this, [this]() {
        checkOutputConnection();
    });

    midiConfiguration()->midiOutputDeviceIdChanged().onNotify(this, [this]() {
        MidiDeviceID deviceId = midiConfiguration()->midiOutputDeviceId();
        Ret ret = midiOutPort()->connect(deviceId);
        if (!ret) {
            LOGW() << "failed connect to output device, deviceID: " << deviceId << ", err: " << ret.text();
        }
    });

    midiInPort()->eventReceived().onReceive(this, [this](const muse::midi::tick_t tick, const muse::midi::Event& event) {
        if (!configuration()->isMidiInputEnabled()) {
            return;
        }

        onMidiEventReceived(tick, event);
    });
}

void MidiInputOutputController::checkInputConnection()
{
    checkConnection(midiConfiguration()->midiInputDeviceId(),
                    midiInPort()->deviceID(),
                    midiInPort()->availableDevices(),
                    [this](const muse::midi::MidiDeviceID& deviceId) {
        return midiInPort()->connect(deviceId);
    });
}

void MidiInputOutputController::checkOutputConnection()
{
    checkConnection(midiConfiguration()->midiOutputDeviceId(),
                    midiOutPort()->deviceID(),
                    midiOutPort()->availableDevices(),
                    [this](const muse::midi::MidiDeviceID& deviceId) {
        return midiOutPort()->connect(deviceId);
    });
}

void MidiInputOutputController::checkConnection(const muse::midi::MidiDeviceID& preferredDeviceId,
                                                const muse::midi::MidiDeviceID& currentDeviceId,
                                                const muse::midi::MidiDeviceList& availableDevices,
                                                const std::function<Ret(const muse::midi::MidiDeviceID&)>& connectCallback)
{
    auto containsDevice = [](const MidiDeviceList& devices, const MidiDeviceID& deviceId) {
        for (const MidiDevice& device : devices) {
            if (device.id == deviceId) {
                return true;
            }
        }

        return false;
    };

    if (!preferredDeviceId.empty() && preferredDeviceId != currentDeviceId && containsDevice(availableDevices, preferredDeviceId)) {
        Ret ret = connectCallback(preferredDeviceId);
        if (!ret) {
            LOGW() << "failed connect to device, deviceID: " << preferredDeviceId << ", err: " << ret.text();
        }

        return;
    }

    if (containsDevice(availableDevices, currentDeviceId)) {
        return;
    }

    MidiDeviceID deviceId = firstAvailableDeviceId(availableDevices);
    if (deviceId.empty()) {
        deviceId = NONE_DEVICE_ID;
    }

    Ret ret = connectCallback(deviceId);
    if (!ret) {
        LOGW() << "failed connect to device, deviceID: " << deviceId << ", err: " << ret.text();
    }
}

void MidiInputOutputController::onMidiEventReceived(const muse::midi::tick_t tick, const muse::midi::Event& event)
{
    UNUSED(tick)

    Ret ret = midiRemote()->process(event);
    if (check_ret(ret, Ret::Code::Undefined)) {
        //! NOTE Event not command, pass further
        // pass
    } else if (!ret) {
        LOGE() << "failed midi remote process, err: " << ret.toString();
        // pass
    } else {
        //! NOTE Success midi remote process (the event is command)
        return;
    }

    auto notation = globalContext()->currentNotation();
    if (notation) {
        notation->midiInput()->onMidiEventReceived(event);
    }
}

muse::midi::MidiDeviceID MidiInputOutputController::firstAvailableDeviceId(const muse::midi::MidiDeviceList& devices) const
{
    for (const muse::midi::MidiDevice& device : devices) {
        if (device.id == muse::midi::NONE_DEVICE_ID) {
            continue;
        }

        return device.id;
    }

    return muse::midi::MidiDeviceID();
}

namespace {
QJsonObject kernelNativeRequest(const QJsonObject& request)
{
    const QByteArray bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
    const muse::String reply = mu::engraving::melo::nativeScoreRequest(muse::String::fromUtf8(bytes.constData()));
    const auto utf8 = reply.toUtf8();
    return QJsonDocument::fromJson(QByteArray(utf8.constChar(), utf8.size())).object();
}

QByteArray umpBytes(const QJsonValue& value)
{
    QByteArray bytes;
    for (const QJsonValue& byte : value.toArray()) {
        bytes.append(char(byte.toInt()));
    }
    return bytes;
}

QJsonArray jsonBytes(const QByteArray& bytes)
{
    QJsonArray result;
    for (unsigned char byte : bytes) {
        result.append(int(byte));
    }
    return result;
}
}

void MidiInputOutputController::setNativeLinkEnabled(bool enabled)
{
    if (enabled == m_nativeLinkEnabled) {
        return;
    }
    if (enabled) {
        m_nativeLinkEnabled = true;
        startNativeLink();
    } else {
        resetNativeLink(QString(), /*notify*/ false);
        m_nativeTimer.stop();
        m_nativeLinkEnabled = false;
        LOGI() << "Native Jammer-to-Score link disabled; no longer listening.";
    }
}

void MidiInputOutputController::startNativeLink()
{
    if (m_nativeTimer.isActive()) {
        return;
    }
    if (!globalContext()->currentNotation()) {
        m_nativeLinkEnabled = false;
        return;
    }
    muse::String state, error;
    if (!globalContext()->currentNotation()->midiInput()->nativeStaffState(state, error)) {
        nativeLinkError(QString::fromUtf8(error.toUtf8().constChar()));
        m_nativeLinkEnabled = false;
        return;
    }
    // Use the same Kernel metrics as the final native_score_match_staff check.
    const auto request = muse::String(u"{\"abi\":2,\"op\":\"staff_metrics\",\"state\":%1}").arg(state);
    const auto metrics = mu::engraving::melo::nativeScoreRequest(request).toUtf8();
    const auto tuning = QJsonDocument::fromJson(QByteArray(metrics.constChar(), metrics.size())).object().value("result").toObject();
    QHostAddress selected;
    for (const QHostAddress& address : QNetworkInterface::allAddresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol
            && !address.isLoopback() && !address.isNull() && !address.isMulticast()) {
            selected = address;
            break;
        }
    }
    if (selected.isNull()) {
        nativeLinkError(QStringLiteral("MeloPresto™ Score could not find a local-network address for your computer."));
        m_nativeLinkEnabled = false;
        return;
    }
    const QString bind = QStringLiteral("%1:0").arg(selected.toString());
    char* raw = melo_score_link_arm(bind.toUtf8().constData(), tuning.value("generator_cents").toDouble(),
                                    tuning.value("period_cents").toDouble(), tuning.value("reference_frequency_hz").toDouble());
    if (!raw) {
        nativeLinkError(QStringLiteral("MeloPresto™ Score could not start the private Jammer link."));
        m_nativeLinkEnabled = false;
        return;
    }
    const QByteArray response(raw);
    melo_score_link_free(raw);
    const QJsonObject reply = QJsonDocument::fromJson(response).object();
    if (!reply.value("ok").toBool()) {
        nativeLinkError(reply.value("message").toString(QStringLiteral("MeloPresto™ Score could not start the private Jammer link.")));
        m_nativeLinkEnabled = false;
        return;
    }
    m_nativeTransportHandle = reply.value("handle").toVariant().toULongLong();
    const QJsonObject invitation = reply.value("invitation").toObject();
    if (!m_nativeTransportHandle || invitation.isEmpty()) {
        nativeLinkError(QStringLiteral("MeloPresto™ Score received an invalid Jammer invitation."));
        m_nativeLinkEnabled = false;
        return;
    }
    // macOS can return a qualified name. mdns-sd treats dots as label separators.
    const QString hostLabel = QHostInfo::localHostName().section(QLatin1Char('.'), 0, 0);
    const QString deviceName = hostLabel.isEmpty() ? QStringLiteral("MeloPresto™ Score") : hostLabel;
    const QString pairingCode = invitation.value("pairing_code").toString();
    {
        char* advertised = melo_score_link_advertise(m_nativeTransportHandle, deviceName.toUtf8().constData());
        if (advertised) {
            const QJsonObject advertisedReply = QJsonDocument::fromJson(QByteArray(advertised)).object();
            melo_score_link_free(advertised);
            if (!advertisedReply.value("ok").toBool()) {
                LOGW() << "Could not advertise the Jammer link on the local network: "
                       << advertisedReply.value("message").toString();
            }
        }
    }

    auto* dialog = new QDialog;
    m_nativePairingDialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Pair MeloPresto™ Jammer"));
    auto* layout = new QVBoxLayout(dialog);
    auto* label = new QLabel(QStringLiteral(
                                 "Your computer (\"%1\") is now discoverable by MeloPresto™ Jammer on your local network. "
                                 "On Jammer, choose your computer from the list and confirm it shows the code below, then "
                                 "copy this one-use invitation from your computer into MeloPresto™ Jammer.").arg(deviceName), dialog);
    label->setWordWrap(true);
    layout->addWidget(label);
    auto* codeLabel = new QLabel(QStringLiteral("Confirm this code on MeloPresto™ Jammer: %1").arg(
                                     pairingCode.isEmpty() ? QStringLiteral("(unavailable)") : pairingCode), dialog);
    codeLabel->setAccessibleName(QStringLiteral("Jammer pairing confirmation code"));
    layout->addWidget(codeLabel);
    auto* code = new QPlainTextEdit(dialog);
    code->setReadOnly(true);
    code->setAccessibleName(QStringLiteral("One-use Jammer invitation"));
    code->setPlainText(QString::fromLatin1(QJsonDocument(invitation).toJson(QJsonDocument::Compact)
                                           .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)));
    layout->addWidget(code);
    dialog->resize(560, 280);
    dialog->show();
    if (!m_nativeSignalsConnected) {
        QObject::connect(&m_nativeTimer, &QTimer::timeout, &m_nativeTimer, [this]() { nativeLinkTick(); });
        m_nativeSignalsConnected = true;
    }
    m_nativeTimer.start(10);
    m_nativePaired = true;
    LOGI() << "Private Jammer-to-Score pairing window opened on the selected interface.";
}

void MidiInputOutputController::pollPrivateNativeLink()
{
    if (!m_nativeTransportHandle) {
        return;
    }
    for (int count = 0; count < 16 && m_nativePaired; ++count) {
        char* raw = melo_score_link_poll(m_nativeTransportHandle);
        if (!raw) {
            resetNativeLink(QStringLiteral("The private Jammer link stopped unexpectedly."));
            return;
        }
        const QByteArray response(raw);
        melo_score_link_free(raw);
        const QJsonObject reply = QJsonDocument::fromJson(response).object();
        const QString state = reply.value("state").toString();
        if (state == QStringLiteral("waiting")) {
            return;
        }
        if (state == QStringLiteral("closed")) {
            resetNativeLink({}, false);
            return;
        }
        if (state == QStringLiteral("error")) {
            resetNativeLink(reply.value("message").toString(QStringLiteral("The private Jammer link stopped.")));
            return;
        }
        if (state != QStringLiteral("frame")) {
            resetNativeLink(QStringLiteral("The private Jammer link returned an invalid frame."));
            return;
        }
        const QByteArray bytes = umpBytes(reply.value("bytes"));
        if (bytes.isEmpty() || bytes.size() > 256) {
            resetNativeLink(QStringLiteral("The private Jammer link returned an invalid frame."));
            return;
        }
        // Only an authenticated frame can start a session. Reuse it until resetNativeLink().
        if (!ensureNativeSession() || !deliverNativeUmp(bytes)) {
            return;
        }
        if (m_nativePairingDialog) {
            m_nativePairingDialog->close();
        }
    }
}

void MidiInputOutputController::nativeLinkError(const QString& message)
{
    LOGE() << "Native Jammer-to-Score: " << message;
    auto* box = new QMessageBox(QMessageBox::Warning, QStringLiteral("MeloPresto™ Jammer input"), message, QMessageBox::Ok);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void MidiInputOutputController::sendNativeUmp(const QByteArray& stream)
{
    int offset = 0;
    while (offset < stream.size()) {
        const int start = offset;
        while (offset < stream.size()) {
            const int type = (quint8(stream[offset]) >> 4);
            const int size = type == 3 || type == 4 ? 8 : type == 5 ? 16 : 0;
            if (!size || offset + size > stream.size()) {
                resetNativeLink(QStringLiteral("The native reply contained an invalid UMP packet."));
                return;
            }
            if (offset + size - start > 256) {
                break;
            }
            offset += size;
        }
        const QByteArray payload = stream.mid(start, offset - start);
        if (!m_nativePaired || !m_nativeTransportHandle
            || !melo_score_link_send(m_nativeTransportHandle,
                                     reinterpret_cast<const std::uint8_t*>(payload.constData()),
                                     static_cast<std::size_t>(payload.size()))) {
            resetNativeLink(QStringLiteral("The private Jammer link could not send a Score reply."));
            return;
        }
    }
}

void MidiInputOutputController::resetNativeLink(const QString& reason, bool notify)
{
    if (m_nativeHandle) {
        kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_close" }, { "handle", qint64(m_nativeHandle) } });
        m_nativeHandle = 0;
    }
    if (m_nativeNotationInput) {
        m_nativeNotationInput->resetNativeMidiInput(m_nativeGeneration);
        m_nativeNotationInput.reset();
    }
    if (m_nativeTransportHandle) {
        melo_score_link_close(m_nativeTransportHandle);
        m_nativeTransportHandle = 0;
    }
    if (m_nativePairingDialog) {
        m_nativePairingDialog->close();
    }
    m_nativePaired = false;
    m_nativeTimer.stop();
    m_nativeLinkEnabled = false;
    if (notify && !reason.isEmpty()) {
        nativeLinkError(reason);
    }
}

bool MidiInputOutputController::ensureNativeSession()
{
    if (m_nativeHandle) {
        return true;
    }
    const quint32 muid = QRandomGenerator::global()->generate() & 0x0ffffefe;
    const QJsonObject result = kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_open" }, { "muid", qint64(muid) } });
    const qint64 handle = result.value("result").toObject().value("handle").toInteger();
    if (!result.value("ok").toBool() || handle <= 0) {
        resetNativeLink(QStringLiteral("MeloPresto™ Score could not start a native input session for Jammer. Please pair again."));
        return false;
    }
    m_nativeHandle = quint64(handle);
    ++m_nativeGeneration;
    return true;
}

bool MidiInputOutputController::deliverNativeUmp(const QByteArray& bytes)
{
    if (bytes.isEmpty()) {
        return true;
    }
    const QJsonObject reply = kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_receive" },
                                                      { "handle", qint64(m_nativeHandle) }, { "bytes", jsonBytes(bytes) } });
    if (!reply.value("ok").toBool()) {
        resetNativeLink(reply.value("error").toString(QStringLiteral("Native input refused the packet.")));
        return false;
    }
    const QJsonObject result = reply.value("result").toObject();
    for (const QJsonValue& outgoing : result.value("outgoing").toArray()) {
        sendNativeUmp(umpBytes(outgoing));
    }
    const QJsonValue snapshot = result.value("snapshot");
    if (snapshot.isObject()) {
        auto notation = globalContext()->currentNotation();
        if (!notation) {
            resetNativeLink(QStringLiteral("Open a score and select a MeloPresto staff before playing Jammer."));
            return false;
        }
        m_nativeNotationInput = notation->midiInput();
        const QByteArray json = QJsonDocument(snapshot.toObject()).toJson(QJsonDocument::Compact);
        muse::String error;
        if (!m_nativeNotationInput->prepareNativeMidiInput(muse::String::fromUtf8(json.constData()), m_nativeGeneration, error)) {
            resetNativeLink(QString::fromUtf8(error.toUtf8().constChar()));
            return false;
        }
        const QJsonObject confirmed = kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_confirm" },
                                                              { "handle", qint64(m_nativeHandle) } });
        if (!confirmed.value("ok").toBool()) {
            resetNativeLink(confirmed.value("error").toString());
            return false;
        }
        for (const QJsonValue& outgoing : confirmed.value("result").toObject().value("outgoing").toArray()) {
            sendNativeUmp(umpBytes(outgoing));
        }
    }
    for (const QJsonValue& value : result.value("events").toArray()) {
        if (!m_nativeNotationInput) {
            resetNativeLink(QStringLiteral("Native note arrived without a selected score."));
            return false;
        }
        const QJsonObject event = value.toObject();
        NativeMidiNoteEvent note;
        note.generation = m_nativeGeneration;
        note.voice = uint16_t(event.value("voice").toInt());
        if (event.value("kind") == "note_on") {
            note.kind = NativeMidiNoteEvent::Kind::NoteOn;
            note.nPer = event.value("n_per").toInt();
            note.nGen = event.value("n_gen").toInt();
        } else if (event.value("kind") == "note_off") {
            note.kind = NativeMidiNoteEvent::Kind::NoteOff;
        } else {
            resetNativeLink(QStringLiteral("Native capture stopped at an unsupported state event."));
            return false;
        }
        muse::String error;
        if (!m_nativeNotationInput->onNativeMidiEvent(note, error)) {
            resetNativeLink(QString::fromUtf8(error.toUtf8().constChar()));
            return false;
        }
    }
    return true;
}

void MidiInputOutputController::nativeLinkTick()
{
    pollPrivateNativeLink();
    if (m_nativeNotationInput) {
        auto notation = globalContext()->currentNotation();
        if (!notation || notation->midiInput() != m_nativeNotationInput) {
            resetNativeLink(QStringLiteral("Native note entry stopped because the score changed."));
            return;
        }
        muse::String error;
        if (!m_nativeNotationInput->nativeMidiInputContextValid(error)) {
            resetNativeLink(QString::fromUtf8(error.toUtf8().constChar()));
            return;
        }
    }
}
