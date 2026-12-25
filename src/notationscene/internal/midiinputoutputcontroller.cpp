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

#include <QCoreApplication>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QSettings>
#include <QVBoxLayout>
#include <cctype>

#include "log.h"

using namespace mu::notation;
using namespace muse;
using namespace muse::midi;

MidiInputOutputController::~MidiInputOutputController()
{
    stopUsbmuxRetryTimer();
    m_nativeTimer.stop();
    if (m_nativeTransportHandle) {
        melo_score_link_close(m_nativeTransportHandle);
        m_nativeTransportHandle = 0;
    }
}

void MidiInputOutputController::init()
{
    m_transportController = std::make_unique<JammerTransportController>();
    m_usbMidiOutboundRouter = std::make_unique<UsbMidiOutboundRouter>();
    if (auto* app = QCoreApplication::instance()) {
        QObject::connect(app, &QCoreApplication::aboutToQuit, m_transportController.get(), [this]() {
            if (m_activeUsbKind == ActiveUsbKind::UsbMidi && m_nativeStaffConfirmed) {
                m_usbMidiOutboundRouter->sendGoodbye(*m_transportController);
            }
        });
    }

    QObject::connect(m_transportController.get(), &JammerTransportController::preferencesChanged,
                     m_transportController.get(), [](const QString& prefsJson) {
        QSettings settings;
        settings.setValue(QStringLiteral("jammer/transportPreferences"), prefsJson);
    });
    QObject::connect(m_transportController.get(), &JammerTransportController::startUsbRequested,
                     m_transportController.get(), [this]() {
        {
            QSettings settings;
            settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), false);
        }
        resetNativeLink(QString(), /*notify*/ false);
        m_nativeLinkEnabled = true;
        startNativeUsbLink();
    });
    QObject::connect(m_transportController.get(), &JammerTransportController::recheckUsbRequested,
                     m_transportController.get(), [this]() {
        if (m_transportController && m_transportController->usbListenerPermitted()) {
            m_nativeLinkEnabled = true;
            startNativeUsbLink();
        }
    });
    QObject::connect(m_transportController.get(), &JammerTransportController::startWifiRequested,
                     m_transportController.get(), [this]() {
        {
            QSettings settings;
            settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), false);
        }
        m_lastUsbMidiPortName.clear();
        resetNativeLink(QString(), /*notify*/ false);
        m_nativeLinkEnabled = true;
        startNativeLink();
    });
    QObject::connect(m_transportController.get(), &JammerTransportController::stopTransportRequested,
                     m_transportController.get(), [this]() {
        {
            QSettings settings;
            settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), true);
        }
        m_lastUsbMidiPortName.clear();
        resetNativeLink(QString(), /*notify*/ false);
    });

    // Wi-Fi never auto-starts at startup, to avoid an always-on network
    // listener on every interface. USB listening starts on startup only when
    // the user previously chose USB and has not explicitly disconnected.
    //
    // One connection surface: Tools > MeloPresto Jammer link > "Pair
    // MeloPresto Jammer" opens the same top-bar connection popover the pill
    // opens, rather than auto-starting Wi-Fi. The popover's USB | Wi-Fi
    // segmented control is what actually starts a transport.
    if (dispatcher()) {
        dispatcher()->reg(this, "melo-start-jammer-input", [this]() { m_jammerLinkPopoverRequested.notify(); });
        dispatcher()->reg(this, "melo-stop-jammer-input", [this]() { setNativeLinkEnabled(false); });
    }

    if (globalContext()) {
        globalContext()->currentNotationChanged().onNotify(this, [this]() {
            if (!globalContext()->currentNotation()) {
                if (m_nativeNotationInput) {
                    handleStaffConfirmationFailure(QString(), /*notify*/ false);
                } else if (m_nativeTimer.isActive()) {
                    setNativeLinkEnabled(false);
                }
            } else if (m_nativeLinkEnabled && m_transportController
                       && m_transportController->usbListenerPermitted()
                       && m_activeUsbKind == ActiveUsbKind::None
                       && m_nativeTransportHandle == 0) {
                startNativeUsbLink();
            }
        });
    }

    if (midiConfiguration() && midiConfiguration()->midiPortIsAvalaible()) {
        midiInPort()->availableDevicesChanged().onNotify(this, [this]() {
            // ALSA can already have disconnected the vanished port before notifying us.
            // A fallback connection must not inherit the old phone's verified state.
            checkInputConnection();
            updateDetectedPhoneKind();
            if (m_transportController && m_activeUsbKind == ActiveUsbKind::UsbMidi
                && (!midiInPort()->isConnected() || midiInPort()->deviceID() != m_usbMidiSource)) {
                closeNativeSessionOnly();
                m_transportController->resetUsbMidiReassembler();
                m_transportController->notifyUsbCableUnplugged();
            }
        });

        midiConfiguration()->midiInputDeviceIdChanged().onNotify(this, [this]() {
            m_lastUsbMidiPortName.clear();
            if (m_usbMidiOutboundRouter) {
                m_usbMidiOutboundRouter->reset();
            }
            MidiDeviceID deviceId = midiConfiguration()->midiInputDeviceId();
            Ret ret = midiInPort()->connect(deviceId);
            if (!ret) {
                LOGW() << "failed connect to input device, deviceID: " << deviceId << ", err: " << ret.text();
            }
        });

        midiOutPort()->availableDevicesChanged().onNotify(this, [this]() {
            checkOutputConnection();
            if (m_usbMidiOutboundRouter) {
                m_usbMidiOutboundRouter->handleOutputDevicesChanged(midiOutPort()->availableDevices());
            }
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

        midiInPort()->sysExReceived().onReceive(this, [this](const muse::midi::tick_t tick, const std::vector<uint8_t>& sysex) {
            onMidiSysExReceived(tick, sysex);
        });

        checkInputConnection();
        checkOutputConnection();
    }

    {
        QSettings settings;
        const QString savedPrefs = settings.value(QStringLiteral("jammer/transportPreferences"), QStringLiteral("{}")).toString();
        const bool explicitlyDisconnected = settings.value(QStringLiteral("jammer/explicitlyDisconnected"), false).toBool();
        auto phone = JammerTransportController::PhoneKind::Iphone;
        if (midiConfiguration() && midiConfiguration()->midiPortIsAvalaible() && midiInPort()) {
            phone = detectConnectedPhoneKind(midiInPort()->availableDevices(),
                                             midiInPort()->deviceID(),
                                             midiConfiguration()->midiInputDeviceId());
        }
        m_transportController->initializeSession(QStringLiteral("default"),
                                                 phone,
                                                 savedPrefs,
                                                 QString(),
                                                 /*autoStartSavedUsb*/ !explicitlyDisconnected);
    }
}

MidiDeviceID MidiInputOutputController::automaticAndroidInput(const MidiDeviceList& devices, const MidiDeviceID& current)
{
    MidiDeviceID candidate;
    for (const auto& device : devices) {
        if (device.id.empty() || device.id == NONE_DEVICE_ID) {
            continue;
        }
        if (isAndroidUsbMidiPortName(device.name)) {
            if (!candidate.empty()) {
                return {}; // Never guess between phones.
            }
            candidate = device.id;
        } else if (device.id == current && device.name != "Midi Through" && device.name != "MIDI Through") {
            return {}; // Preserve an active instrument.
        }
    }
    return candidate;
}

MidiDeviceID MidiInputOutputController::findDeviceIdByName(const MidiDeviceList& devices, const std::string& deviceName)
{
    if (deviceName.empty()) {
        return {};
    }

    for (const MidiDevice& device : devices) {
        if (device.id.empty() || device.id == NONE_DEVICE_ID) {
            continue;
        }
        if (device.name == deviceName) {
            return device.id;
        }
    }

    return {};
}

std::optional<MidiDeviceID> MidiInputOutputController::selectConnectionDeviceId(
    const MidiDeviceID& preferredDeviceId,
    const MidiDeviceID& currentDeviceId,
    const MidiDeviceList& availableDevices)
{
    auto containsDevice = [](const MidiDeviceList& devices, const MidiDeviceID& deviceId) {
        for (const MidiDevice& device : devices) {
            if (device.id == deviceId) {
                return true;
            }
        }

        return false;
    };

    if (!preferredDeviceId.empty() && containsDevice(availableDevices, preferredDeviceId)) {
        if (preferredDeviceId == currentDeviceId) {
            return std::nullopt;
        }
        return preferredDeviceId;
    }

    if (preferredDeviceId == NONE_DEVICE_ID) {
        if (currentDeviceId == NONE_DEVICE_ID) {
            return std::nullopt;
        }
        return MidiDeviceID(NONE_DEVICE_ID);
    }

    if (!currentDeviceId.empty() && currentDeviceId != NONE_DEVICE_ID && containsDevice(availableDevices, currentDeviceId)) {
        return std::nullopt;
    }

    MidiDeviceID deviceId;
    for (const MidiDevice& device : availableDevices) {
        if (device.id.empty() || device.id == NONE_DEVICE_ID) {
            continue;
        }
        deviceId = device.id;
        break;
    }
    if (deviceId.empty()) {
        deviceId = NONE_DEVICE_ID;
    }

    if (deviceId == currentDeviceId) {
        return std::nullopt;
    }

    return deviceId;
}

void MidiInputOutputController::checkInputConnection()
{
    auto preferred = midiConfiguration()->midiInputDeviceId();
    const auto current = midiInPort()->deviceID();
    const auto devices = midiInPort()->availableDevices();

    auto containsDevice = [&devices](const MidiDeviceID& deviceId) {
        for (const MidiDevice& device : devices) {
            if (device.id == deviceId) {
                return true;
            }
        }
        return false;
    };

    if ((preferred.empty() || (preferred != NONE_DEVICE_ID && !containsDevice(preferred)))
        && m_usbListenerActive && m_activeUsbKind == ActiveUsbKind::None) {
        if (!m_lastUsbMidiPortName.empty()) {
            const auto byName = findDeviceIdByName(devices, m_lastUsbMidiPortName);
            if (!byName.empty()) {
                preferred = byName;
            }
        }
#ifdef Q_OS_LINUX
        if (preferred.empty()) {
            preferred = automaticAndroidInput(devices, current);
        }
#endif
    }
    checkConnection(preferred, current, devices,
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
    const std::optional<MidiDeviceID> target = selectConnectionDeviceId(preferredDeviceId, currentDeviceId, availableDevices);
    if (!target.has_value()) {
        return;
    }

    Ret ret = connectCallback(*target);
    if (!ret) {
        LOGW() << "failed connect to device, deviceID: " << *target << ", err: " << ret.text();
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

void MidiInputOutputController::onMidiSysExReceived(const muse::midi::tick_t tick, const std::vector<uint8_t>& sysex)
{
    UNUSED(tick)

    if (!m_nativeLinkEnabled || !m_transportController || !m_transportController->usbListenerPermitted()) {
        return;
    }
    if (sysex.empty()) {
        return;
    }

    const QByteArray raw(reinterpret_cast<const char*>(sysex.data()), static_cast<qsizetype>(sysex.size()));
    QString kind;
    QByteArray payload;
    bool foreign = false;
    QString errorCode;
    const bool complete = m_transportController->pushUsbMidiSysEx(raw, &kind, &payload, &foreign, &errorCode);
    if (foreign) {
        // Non-ScoreWire SysEx from another MIDI instrument on the cable.
        return;
    }
    if (!errorCode.isEmpty()) {
        LOGW() << "Ignored damaged USB-MIDI frame: " << errorCode;
        return;
    }
    if (!complete) {
        return;
    }

    const MidiDeviceID currentSourceId = midiInPort()->deviceID();
    for (const MidiDevice& device : midiInPort()->availableDevices()) {
        if (device.id == currentSourceId && !device.name.empty() && device.id != NONE_DEVICE_ID) {
            m_lastUsbMidiPortName = device.name;
            break;
        }
    }

    // Jammer retries discovery until we reply. During startup the MIDI port
    // can be ready before the score. Replying then would invite a snapshot
    // that we cannot apply and leave a warning over the newly opened staff.
    if (!m_nativeHandle && (!globalContext() || !globalContext()->currentNotation())) {
        return;
    }

    m_usbMidiSource = midiInPort()->deviceID();
    m_activeUsbKind = ActiveUsbKind::UsbMidi;
    stopUsbmuxRetryTimer();
    if (m_transportController->phoneKind() != JammerTransportController::PhoneKind::Android) {
        m_transportController->setPhoneKind(JammerTransportController::PhoneKind::Android);
    }
    if (kind == QStringLiteral("UmpStream")) {
        if (ensureNativeSession()) {
            deliverNativeUmp(payload);
        }
    } else if (kind == QStringLiteral("SnapshotJson")) {
        if (ensureNativeSession()) {
            deliverNativeSnapshot(payload);
        }
    } else if (kind == QStringLiteral("Control")) {
        if (payload == QByteArrayLiteral("bye")) {
            closeNativeSessionOnly();
            m_transportController->resetUsbMidiReassembler();
            m_transportController->notifyUsbCableUnplugged();
        }
    }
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
        if (m_transportController && m_transportController->selectedTransport() == JammerTransportController::Transport::Usb) {
            m_nativeLinkEnabled = true;
            startNativeUsbLink();
        } else {
            if (m_transportController && !m_transportController->wifiSocketPermitted()) {
                m_transportController->selectTransport(JammerTransportController::Transport::Wifi);
                return;
            }
            m_nativeLinkEnabled = true;
            startNativeLink();
        }
    } else {
        if (m_transportController) {
            m_transportController->disconnect();
        } else {
            resetNativeLink(QString(), /*notify*/ false);
        }
        stopUsbmuxRetryTimer();
        m_nativeTimer.stop();
        m_nativeLinkEnabled = false;
        LOGI() << "Native Jammer-to-Score link disabled; no longer listening.";
    }
}

bool MidiInputOutputController::readCurrentStaffTuning(double& generatorCents, double& periodCents,
                                                       double& referenceFrequencyHz, QString& errorMessage)
{
    if (!globalContext() || !globalContext()->currentNotation()) {
        return false;
    }
    muse::String state, error;
    if (!globalContext()->currentNotation()->midiInput()->nativeStaffState(state, error)) {
        errorMessage = QString::fromUtf8(error.toUtf8().constChar());
        return false;
    }
    // Use the same Kernel metrics as the final native_score_match_staff check.
    const auto request = muse::String(u"{\"abi\":2,\"op\":\"staff_metrics\",\"state\":%1}").arg(state);
    const auto metrics = mu::engraving::melo::nativeScoreRequest(request).toUtf8();
    const auto tuning = QJsonDocument::fromJson(QByteArray(metrics.constChar(), metrics.size())).object().value("result").toObject();
    generatorCents = tuning.value("generator_cents").toDouble();
    periodCents = tuning.value("period_cents").toDouble();
    referenceFrequencyHz = tuning.value("reference_frequency_hz").toDouble();
    return true;
}

bool MidiInputOutputController::shouldRetryUsbmuxProbeCode(const QString& code)
{
    return code == QStringLiteral("usbmux.jammer-not-ready")
           || code == QStringLiteral("usbmux.jammer-not-listening")
           || code == QStringLiteral("usbmux.cable-not-detected")
           || code == QStringLiteral("usbmux.device-not-trusted")
           || code == QStringLiteral("transport.usb-selected-waiting");
}

void MidiInputOutputController::scheduleUsbmuxRetry()
{
    if (!m_nativeLinkEnabled || !m_transportController || !m_transportController->usbListenerPermitted()) {
        stopUsbmuxRetryTimer();
        return;
    }
    if (m_activeUsbKind != ActiveUsbKind::None || m_nativeTransportHandle != 0
        || m_transportController->state() == JammerTransportController::State::USB_Connected) {
        stopUsbmuxRetryTimer();
        return;
    }
    if (!m_usbmuxRetrySignalsConnected) {
        QObject::connect(&m_usbmuxRetryTimer, &QTimer::timeout, &m_usbmuxRetryTimer, [this]() {
            if (!m_nativeLinkEnabled || !m_transportController || !m_transportController->usbListenerPermitted()
                || m_activeUsbKind != ActiveUsbKind::None || m_nativeTransportHandle != 0
                || m_transportController->state() == JammerTransportController::State::USB_Connected) {
                stopUsbmuxRetryTimer();
                return;
            }
            const quint16 port = (m_usbmuxJammerPort != 0) ? m_usbmuxJammerPort : DEFAULT_USBMUX_JAMMER_PORT;
            startNativeUsbmuxLink(port);
        });
        m_usbmuxRetrySignalsConnected = true;
    }
    if (!m_usbmuxRetryTimer.isActive()) {
        m_usbmuxRetryTimer.start(m_usbmuxRetryIntervalMs);
    }
}

void MidiInputOutputController::stopUsbmuxRetryTimer()
{
    m_usbmuxRetryTimer.stop();
}

bool MidiInputOutputController::isAndroidUsbMidiPortName(const std::string& deviceName)
{
    std::string lower;
    lower.reserve(deviceName.size());
    for (unsigned char c : deviceName) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    return lower.find("android") != std::string::npos
           || lower.find("midi function") != std::string::npos;
}

JammerTransportController::PhoneKind MidiInputOutputController::detectConnectedPhoneKind(
    const MidiDeviceList& devices,
    const MidiDeviceID& currentDeviceId,
    const MidiDeviceID& preferredDeviceId)
{
    if (preferredDeviceId == NONE_DEVICE_ID) {
        return JammerTransportController::PhoneKind::Iphone;
    }

    auto isAndroidDeviceId = [&devices](const MidiDeviceID& id) {
        if (id.empty() || id == NONE_DEVICE_ID) {
            return false;
        }
        for (const MidiDevice& device : devices) {
            if (device.id == id) {
                return isAndroidUsbMidiPortName(device.name);
            }
        }
        return false;
    };

    if (!preferredDeviceId.empty()) {
        return isAndroidDeviceId(preferredDeviceId)
               ? JammerTransportController::PhoneKind::Android
               : JammerTransportController::PhoneKind::Iphone;
    }

    if (isAndroidDeviceId(currentDeviceId)) {
        return JammerTransportController::PhoneKind::Android;
    }

    if (!automaticAndroidInput(devices, currentDeviceId).empty()) {
        return JammerTransportController::PhoneKind::Android;
    }

    return JammerTransportController::PhoneKind::Iphone;
}

void MidiInputOutputController::updateDetectedPhoneKind()
{
    if (!m_transportController || !midiConfiguration() || !midiConfiguration()->midiPortIsAvalaible() || !midiInPort()) {
        return;
    }

    const auto detected = detectConnectedPhoneKind(midiInPort()->availableDevices(),
                                                   midiInPort()->deviceID(),
                                                   midiConfiguration()->midiInputDeviceId());
    if (detected == JammerTransportController::PhoneKind::Android) {
        stopUsbmuxRetryTimer();
        if (m_transportController->phoneKind() != JammerTransportController::PhoneKind::Android) {
            m_transportController->setPhoneKind(JammerTransportController::PhoneKind::Android);
        }
        return;
    }

    // Never flip an active or cable-dropped Android USB-MIDI session to iPhone
    // while the Android cable is unplugged.
    if (m_activeUsbKind == ActiveUsbKind::UsbMidi
        || m_transportController->state() == JammerTransportController::State::Transport_Mismatch_Blocked) {
        return;
    }

    if (m_transportController->phoneKind() != JammerTransportController::PhoneKind::Iphone) {
        m_transportController->setPhoneKind(JammerTransportController::PhoneKind::Iphone);
    }
}

void MidiInputOutputController::startNativeUsbLink()
{
    if (!m_transportController || !m_transportController->usbListenerPermitted()) {
        stopUsbmuxRetryTimer();
        return;
    }
    m_usbListenerActive = true;
    if (m_usbMidiOutboundRouter) {
        m_usbMidiOutboundRouter->reset();
    }
    m_transportController->resetUsbMidiReassembler();
    if (midiConfiguration() && midiConfiguration()->midiPortIsAvalaible()) {
        checkInputConnection();
        updateDetectedPhoneKind();
    }
    if (m_transportController->phoneKind() != JammerTransportController::PhoneKind::Android
        && m_activeUsbKind == ActiveUsbKind::None
        && m_nativeTransportHandle == 0) {
        const quint16 port = (m_usbmuxJammerPort != 0) ? m_usbmuxJammerPort : DEFAULT_USBMUX_JAMMER_PORT;
        startNativeUsbmuxLink(port);
    }
}

bool MidiInputOutputController::startNativeUsbmuxLink(quint16 jammerPort)
{
    if (!m_transportController || !m_transportController->usbListenerPermitted()
        || m_transportController->phoneKind() == JammerTransportController::PhoneKind::Android) {
        stopUsbmuxRetryTimer();
        return false;
    }
    const quint16 effectivePort = (jammerPort != 0) ? jammerPort : DEFAULT_USBMUX_JAMMER_PORT;
    m_usbmuxJammerPort = effectivePort;

    const QJsonObject probeReply = m_usbmuxProbeFn
        ? m_usbmuxProbeFn(effectivePort)
        : m_transportController->probeUsbmux(effectivePort);
    if (!probeReply.value(QStringLiteral("ok")).toBool()) {
        const QString code = probeReply.value(QStringLiteral("code")).toString();
        if (!code.isEmpty()) {
            const QString diagnosticCode = (code == QStringLiteral("usbmux.jammer-not-ready"))
                ? QStringLiteral("usbmux.jammer-not-listening")
                : code;
            m_transportController->notifyUsbCableUnusable(diagnosticCode);
        }
        if (shouldRetryUsbmuxProbeCode(code)) {
            scheduleUsbmuxRetry();
        } else {
            stopUsbmuxRetryTimer();
        }
        return false;
    }

    const qint64 rawSocket = probeReply.value(QStringLiteral("socket")).toInteger(-1);
    const std::uint8_t isUnix = probeReply.value(QStringLiteral("is_unix_socket")).toBool() ? 1 : 0;
    if (rawSocket < 0) {
        stopUsbmuxRetryTimer();
        return false;
    }

    double generatorCents = 0.0;
    double periodCents = 0.0;
    double referenceFrequencyHz = 0.0;
    QString tuningError;
    if (!readCurrentStaffTuning(generatorCents, periodCents, referenceFrequencyHz, tuningError)) {
        JammerTransportController::releaseUsbmuxSocket(rawSocket);
        stopUsbmuxRetryTimer();
        if (!tuningError.isEmpty()) {
            nativeLinkError(tuningError);
        }
        m_transportController->notifyStaffConfirmationFailed();
        return false;
    }

    char* raw = melo_score_link_usb_arm(rawSocket, isUnix, effectivePort,
                                        generatorCents, periodCents, referenceFrequencyHz);
    if (!raw) {
        stopUsbmuxRetryTimer();
        return false;
    }
    const QByteArray response(raw);
    melo_score_link_free(raw);
    const QJsonObject reply = QJsonDocument::fromJson(response).object();
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        stopUsbmuxRetryTimer();
        m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
        return false;
    }

    m_nativeTransportHandle = reply.value(QStringLiteral("handle")).toVariant().toULongLong();
    if (!m_nativeTransportHandle) {
        stopUsbmuxRetryTimer();
        m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
        return false;
    }
    stopUsbmuxRetryTimer();
    m_activeUsbKind = ActiveUsbKind::Usbmux;
    if (!m_nativeSignalsConnected) {
        QObject::connect(&m_nativeTimer, &QTimer::timeout, &m_nativeTimer, [this]() { nativeLinkTick(); });
        m_nativeSignalsConnected = true;
    }
    m_nativeTimer.start(10);
    m_nativePaired = true;
    LOGI() << "Private USB Jammer-to-Score tunnel armed on usbmuxd.";
    return true;
}

void MidiInputOutputController::startNativeLink()
{
    if (m_nativeTimer.isActive()) {
        return;
    }
    // Zero silent fallback: never open a Wi-Fi socket while USB is selected.
    if (m_transportController && !m_transportController->wifiSocketPermitted()) {
        LOGW() << "Refused to open a Wi-Fi Jammer listener while USB transport is selected.";
        m_nativeLinkEnabled = false;
        return;
    }
    if (!globalContext() || !globalContext()->currentNotation()) {
        if (globalContext()) {
            nativeLinkError(QStringLiteral("Open a score with a MeloPresto staff before connecting Jammer."));
        }
        if (m_transportController) {
            m_transportController->notifyStaffConfirmationFailed();
        }
        m_nativeLinkEnabled = false;
        return;
    }
    double generatorCents = 0.0;
    double periodCents = 0.0;
    double referenceFrequencyHz = 0.0;
    QString tuningError;
    if (!readCurrentStaffTuning(generatorCents, periodCents, referenceFrequencyHz, tuningError)) {
        if (!tuningError.isEmpty()) {
            nativeLinkError(tuningError);
        }
        if (m_transportController) {
            m_transportController->notifyStaffConfirmationFailed();
        }
        m_nativeLinkEnabled = false;
        return;
    }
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
    char* raw = melo_score_link_arm(bind.toUtf8().constData(), generatorCents, periodCents, referenceFrequencyHz);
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
            const bool wasUsb = (m_activeUsbKind == ActiveUsbKind::Usbmux);
            resetNativeLink(QStringLiteral("The private Jammer link stopped unexpectedly."));
            if (m_transportController) {
                if (wasUsb) {
                    m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
                } else {
                    m_transportController->notifyWifiDropped();
                }
            }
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
            const bool wasUsb = (m_activeUsbKind == ActiveUsbKind::Usbmux);
            resetNativeLink({}, false);
            if (m_transportController) {
                if (wasUsb) {
                    m_transportController->notifyUsbCableUnplugged();
                } else {
                    m_transportController->notifyWifiDropped();
                }
            }
            return;
        }
        if (state == QStringLiteral("error")) {
            const bool wasUsb = (m_activeUsbKind == ActiveUsbKind::Usbmux);
            // Reselecting USB in Jammer replaces its loopback listener. Only
            // retry a dropped, verified stream, never a rejected handshake.
            const bool retryUsb = wasUsb && m_nativeStaffConfirmed && m_nativeLinkEnabled
                                  && reply.value(QStringLiteral("peer_disconnected")).toBool();
            const QString msg = reply.value("message").toString(QStringLiteral("The private Jammer link stopped."));
            resetNativeLink(msg, /*notify*/ !wasUsb);
            if (m_transportController) {
                if (retryUsb) {
                    m_transportController->notifyUsbCableUnplugged();
                    if (m_transportController->usbListenerPermitted()) {
                        m_nativeLinkEnabled = true;
                        m_usbListenerActive = true;
                        scheduleUsbmuxRetry();
                    }
                } else if (wasUsb) {
                    m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
                } else {
                    m_transportController->notifyWifiDropped();
                }
            }
            return;
        }
        if (state != QStringLiteral("frame")) {
            const bool wasUsb = (m_activeUsbKind == ActiveUsbKind::Usbmux);
            resetNativeLink(QStringLiteral("The private Jammer link returned an invalid frame."));
            if (m_transportController) {
                if (wasUsb) {
                    m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
                } else {
                    m_transportController->notifyWifiDropped();
                }
            }
            return;
        }
        const QByteArray bytes = umpBytes(reply.value("bytes"));
        if (bytes.isEmpty() || bytes.size() > 256) {
            const bool wasUsb = (m_activeUsbKind == ActiveUsbKind::Usbmux);
            resetNativeLink(QStringLiteral("The private Jammer link returned an invalid frame."));
            if (m_transportController) {
                if (wasUsb) {
                    m_transportController->notifyUsbTransportError(QStringLiteral("usbmux.daemon-not-reachable"));
                } else {
                    m_transportController->notifyWifiDropped();
                }
            }
            return;
        }
        // Only an authenticated frame can start a session. Reuse it until resetNativeLink().
        // The transport controller is only marked connected once staff confirmation succeeds.
        if (!ensureNativeSession()
            || deliverNativeUmp(bytes) == JammerTransportController::NativeHandshakePhase::StaffFailed) {
            return;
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
    if (m_activeUsbKind == ActiveUsbKind::UsbMidi && !m_nativeTransportHandle) {
        if (stream.isEmpty() || !m_transportController || !m_usbMidiOutboundRouter) {
            return;
        }
        if (!midiConfiguration()->midiPortIsAvalaible() || !midiInPort() || !midiOutPort()) {
            LOGW() << "USB-MIDI ports unavailable; dropping Jammer reply without Wi-Fi fallback.";
            return;
        }
        m_usbMidiOutboundRouter->sendUmpReply(*m_transportController,
                                              stream,
                                              midiInPort()->deviceID(),
                                              midiInPort()->availableDevices(),
                                              midiOutPort().get());
        return;
    }
    int offset = 0;
    while (offset < stream.size()) {
        const int start = offset;
        while (offset < stream.size()) {
            const int type = (quint8(stream[offset]) >> 4);
            const int size = type == 3 || type == 4 ? 8 : type == 5 ? 16 : 0;
            if (!size || offset + size > stream.size()) {
                handleStaffConfirmationFailure(QStringLiteral("The native reply contained an invalid UMP packet."));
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
            handleStaffConfirmationFailure(QStringLiteral("The private Jammer link could not send a Score reply."));
            return;
        }
    }
}

JammerTransportController::Transport MidiInputOutputController::activeNativeTransport() const
{
    if (m_activeUsbKind == ActiveUsbKind::UsbMidi || m_activeUsbKind == ActiveUsbKind::Usbmux) {
        return JammerTransportController::Transport::Usb;
    }
    if (m_transportController && m_transportController->wifiSocketPermitted()) {
        return JammerTransportController::Transport::Wifi;
    }
    return JammerTransportController::Transport::None;
}

void MidiInputOutputController::ensureNativeContextTimerRunning()
{
    if (!m_nativeSignalsConnected) {
        QObject::connect(&m_nativeTimer, &QTimer::timeout, &m_nativeTimer, [this]() { nativeLinkTick(); });
        m_nativeSignalsConnected = true;
    }
    if (!m_nativeTimer.isActive()) {
        m_nativeTimer.start(10);
    }
}

void MidiInputOutputController::closeNativeSessionOnly()
{
    if (m_nativeHandle) {
        kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_close" }, { "handle", qint64(m_nativeHandle) } });
        m_nativeHandle = 0;
    }
    if (m_nativeNotationInput) {
        m_nativeNotationInput->resetNativeMidiInput(m_nativeGeneration);
        m_nativeNotationInput.reset();
    }
    if (m_usbMidiOutboundRouter) {
        m_usbMidiOutboundRouter->reset();
    }
    m_nativeStaffConfirmed = false;
    if (!m_nativeTransportHandle) {
        m_nativeTimer.stop();
    }
    m_usbMidiSource.clear();
    m_activeUsbKind = ActiveUsbKind::None;
}

void MidiInputOutputController::resetNativeLink(const QString& reason, bool notify)
{
    stopUsbmuxRetryTimer();
    // Closing the score can tear down the verified session before aboutToQuit.
    if (m_activeUsbKind == ActiveUsbKind::UsbMidi && m_nativeStaffConfirmed && m_usbMidiOutboundRouter && m_transportController) {
        m_usbMidiOutboundRouter->sendGoodbye(*m_transportController);
    }
    closeNativeSessionOnly();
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
    m_usbListenerActive = false;
    if (notify && !reason.isEmpty()) {
        nativeLinkError(reason);
    }
}

void MidiInputOutputController::handleStaffConfirmationFailure(const QString& reason, bool notify)
{
    const JammerTransportController::Transport linkTransport = activeNativeTransport();
    const bool keepUsbMidiListening = (m_activeUsbKind == ActiveUsbKind::UsbMidi
                                       && m_transportController
                                       && m_transportController->usbListenerPermitted());
    resetNativeLink(reason, notify);
    if (m_transportController) {
        JammerTransportController::applyNativeHandshakePhase(*m_transportController,
                                                             linkTransport,
                                                             JammerTransportController::NativeHandshakePhase::StaffFailed);
    }
    if (keepUsbMidiListening && m_transportController && m_transportController->usbListenerPermitted()) {
        m_nativeLinkEnabled = true;
        m_usbListenerActive = true;
    }
}

bool MidiInputOutputController::deliverNativeSnapshot(const QByteArray& snapshotJson)
{
    const QJsonDocument doc = QJsonDocument::fromJson(snapshotJson);
    if (!doc.isObject()) {
        handleStaffConfirmationFailure(QStringLiteral("Jammer sent an invalid tuning snapshot."));
        return false;
    }
    auto notation = globalContext()->currentNotation();
    if (!notation) {
        handleStaffConfirmationFailure(QStringLiteral("Open a score with a MeloPresto staff before connecting Jammer."));
        return false;
    }
    m_nativeNotationInput = notation->midiInput();
    const QByteArray compact = doc.toJson(QJsonDocument::Compact);
    muse::String error;
    if (!m_nativeNotationInput->prepareNativeMidiInput(muse::String::fromUtf8(compact.constData()), m_nativeGeneration, error)) {
        handleStaffConfirmationFailure(QString::fromUtf8(error.toUtf8().constChar()));
        return false;
    }
    m_nativeStaffConfirmed = true;
    ensureNativeContextTimerRunning();
    if (m_transportController) {
        JammerTransportController::applyNativeHandshakePhase(*m_transportController,
                                                             activeNativeTransport(),
                                                             JammerTransportController::NativeHandshakePhase::StaffConfirmed);
    }
    if (m_nativePairingDialog) {
        m_nativePairingDialog->close();
    }
    return true;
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
        handleStaffConfirmationFailure(
            QStringLiteral("MeloPresto™ Score could not start a native input session for Jammer. Please pair again."));
        return false;
    }
    m_nativeHandle = quint64(handle);
    m_nativeStaffConfirmed = false;
    ++m_nativeGeneration;
    return true;
}

JammerTransportController::NativeHandshakePhase MidiInputOutputController::deliverNativeUmp(const QByteArray& bytes)
{
    using Phase = JammerTransportController::NativeHandshakePhase;
    if (bytes.isEmpty()) {
        return m_nativeStaffConfirmed ? Phase::StaffConfirmed : Phase::Pending;
    }
    const QJsonObject reply = kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_receive" },
                                                      { "handle", qint64(m_nativeHandle) }, { "bytes", jsonBytes(bytes) } });
    if (!reply.value("ok").toBool()) {
        handleStaffConfirmationFailure(reply.value("error").toString(QStringLiteral("Native input refused the packet.")));
        return Phase::StaffFailed;
    }
    const QJsonObject result = reply.value("result").toObject();
    for (const QJsonValue& outgoing : result.value("outgoing").toArray()) {
        sendNativeUmp(umpBytes(outgoing));
    }
    const QJsonValue snapshot = result.value("snapshot");
    if (snapshot.isObject()) {
        auto notation = globalContext()->currentNotation();
        if (!notation) {
            handleStaffConfirmationFailure(QStringLiteral("Open a score with a MeloPresto staff before connecting Jammer."));
            return Phase::StaffFailed;
        }
        m_nativeNotationInput = notation->midiInput();
        const QByteArray json = QJsonDocument(snapshot.toObject()).toJson(QJsonDocument::Compact);
        muse::String error;
        if (!m_nativeNotationInput->prepareNativeMidiInput(muse::String::fromUtf8(json.constData()), m_nativeGeneration, error)) {
            handleStaffConfirmationFailure(QString::fromUtf8(error.toUtf8().constChar()));
            return Phase::StaffFailed;
        }
        const QJsonObject confirmed = kernelNativeRequest({ { "abi", 2 }, { "op", "native_score_confirm" },
                                                              { "handle", qint64(m_nativeHandle) } });
        const QJsonObject confirmedResult = confirmed.value("result").toObject();
        if (!confirmed.value("ok").toBool() || !confirmedResult.value("ready").toBool()) {
            handleStaffConfirmationFailure(confirmed.value("error").toString(
                                               QStringLiteral("Score could not confirm the MeloPresto staff for Jammer.")));
            return Phase::StaffFailed;
        }
        for (const QJsonValue& outgoing : confirmedResult.value("outgoing").toArray()) {
            sendNativeUmp(umpBytes(outgoing));
        }
        m_nativeStaffConfirmed = true;
        ensureNativeContextTimerRunning();
        if (m_transportController) {
            JammerTransportController::applyNativeHandshakePhase(*m_transportController,
                                                                 activeNativeTransport(),
                                                                 Phase::StaffConfirmed);
        }
        if (m_nativePairingDialog) {
            m_nativePairingDialog->close();
        }
    } else if (!m_nativeStaffConfirmed && m_transportController) {
        JammerTransportController::applyNativeHandshakePhase(*m_transportController,
                                                             activeNativeTransport(),
                                                             Phase::Pending);
    }
    for (const QJsonValue& value : result.value("events").toArray()) {
        if (!m_nativeNotationInput) {
            handleStaffConfirmationFailure(QStringLiteral("Native note arrived without a selected score."));
            return Phase::StaffFailed;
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
            handleStaffConfirmationFailure(QStringLiteral("Native capture stopped at an unsupported state event."));
            return Phase::StaffFailed;
        }
        muse::String error;
        if (!m_nativeNotationInput->onNativeMidiEvent(note, error)) {
            handleStaffConfirmationFailure(QString::fromUtf8(error.toUtf8().constChar()));
            return Phase::StaffFailed;
        }
    }
    return m_nativeStaffConfirmed ? Phase::StaffConfirmed : Phase::Pending;
}

void MidiInputOutputController::nativeLinkTick()
{
    pollPrivateNativeLink();
    if (m_nativeNotationInput) {
        auto notation = globalContext()->currentNotation();
        if (!notation || notation->midiInput() != m_nativeNotationInput) {
            handleStaffConfirmationFailure(QStringLiteral("Native note entry stopped because the score changed."));
            return;
        }
        muse::String error;
        if (!m_nativeNotationInput->nativeMidiInputContextValid(error)) {
            handleStaffConfirmationFailure(QString::fromUtf8(error.toUtf8().constChar()));
            return;
        }
    }
}
