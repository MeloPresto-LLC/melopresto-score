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

#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest/QTest>

#include <array>
#include <chrono>
#include <memory>
#include <vector>

#include "engraving/dom/masterscore.h"
#include "engraving/dom/part.h"
#include "engraving/dom/staff.h"
#include "engraving/dom/stafftype.h"
#include "engraving/melo/melo_score_usb.h"
#include "engraving/melo/melobridge.h"
#include "engraving/melo/melointerchange.h"
#include "engraving/tests/utils/scorerw.h"
#include "framework/accessibility/iaccessibilitycontroller.h"
#include "midi/imidiconfiguration.h"
#include "midi/imidiinport.h"
#include "midi/imidioutport.h"
#include "midi/midierrors.h"
#include "modularity/ioc.h"
#include "notation/internal/masternotationparts.h"
#include "notation/internal/notationmidiinput.h"
#include "notation/internal/notationnoteinput.h"
#include "notation/internal/notationundostack.h"
#include "notation/tests/mocks/notationconfigurationmock.h"
#include "notation/tests/mocks/notationinteractionmock.h"
#include "notationscene/internal/midiinputoutputcontroller.h"
#include "notationscene/jammertransportcontroller.h"
#include "notationscene/usbmidioutboundrouter.h"

using namespace mu::notation;

namespace {
QList<QByteArray> encodeScoreWireSysEx(const QString& kind, int messageId, const QByteArray& payload)
{
    QJsonArray payloadArray;
    for (unsigned char byte : payload) {
        payloadArray.append(int(byte));
    }
    const QJsonObject req {
        { QStringLiteral("op"), QStringLiteral("usbmidi_encode") },
        { QStringLiteral("kind"), kind },
        { QStringLiteral("message_id"), messageId },
        { QStringLiteral("bytes"), payloadArray },
    };
    const QByteArray compact = QJsonDocument(req).toJson(QJsonDocument::Compact);
    char* raw = melo_score_usb_request(compact.constData());
    EXPECT_NE(raw, nullptr);
    const QJsonObject reply = QJsonDocument::fromJson(QByteArray(raw)).object();
    melo_score_usb_free(raw);
    EXPECT_TRUE(reply.value(QStringLiteral("ok")).toBool());

    QList<QByteArray> out;
    for (const QJsonValue& msgVal : reply.value(QStringLiteral("messages")).toArray()) {
        QByteArray msg;
        for (const QJsonValue& byteVal : msgVal.toArray()) {
            msg.append(static_cast<char>(byteVal.toInt() & 0xFF));
        }
        out.append(msg);
    }
    return out;
}
}

TEST(JammerTransportControllerTests, ExposesExactFiveStateEnumNames)
{
    const QMetaEnum meta = QMetaEnum::fromType<JammerTransportController::State>();
    ASSERT_EQ(meta.keyCount(), 5);
    EXPECT_STREQ(meta.valueToKey(int(JammerTransportController::State::Disconnected)), "Disconnected");
    EXPECT_STREQ(meta.valueToKey(int(JammerTransportController::State::USB_CableDetected_ActionRequired)),
                 "USB_CableDetected_ActionRequired");
    EXPECT_STREQ(meta.valueToKey(int(JammerTransportController::State::USB_Connected)), "USB_Connected");
    EXPECT_STREQ(meta.valueToKey(int(JammerTransportController::State::WiFi_Connected)), "WiFi_Connected");
    EXPECT_STREQ(meta.valueToKey(int(JammerTransportController::State::Transport_Mismatch_Blocked)),
                 "Transport_Mismatch_Blocked");
}

TEST(JammerTransportControllerTests, CableDropBlocksImmediatelyWithZeroSilentFallback)
{
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("iphone-1"), JammerTransportController::PhoneKind::Iphone,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));

    QSignalSpy stateSpy(&controller, &JammerTransportController::stateChanged);
    QSignalSpy startUsbSpy(&controller, &JammerTransportController::startUsbRequested);
    QSignalSpy startWifiSpy(&controller, &JammerTransportController::startWifiRequested);

    controller.selectTransport(JammerTransportController::Transport::Usb);
    EXPECT_EQ(startUsbSpy.count(), 1);
    EXPECT_EQ(startWifiSpy.count(), 0);
    EXPECT_EQ(controller.state(), JammerTransportController::State::USB_CableDetected_ActionRequired);
    EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_TRUE(controller.usbListenerPermitted());
    EXPECT_FALSE(controller.wifiSocketPermitted());

    controller.notifyUsbLinkVerified();
    EXPECT_EQ(controller.state(), JammerTransportController::State::USB_Connected);
    EXPECT_EQ(controller.activeTransport(), JammerTransportController::Transport::Usb);
    EXPECT_TRUE(controller.canDisconnect());
    EXPECT_FALSE(controller.wifiSocketPermitted());

    controller.notifyUsbCableUnplugged();
    EXPECT_EQ(controller.state(), JammerTransportController::State::Transport_Mismatch_Blocked);
    EXPECT_EQ(controller.stateName(), QStringLiteral("Transport_Mismatch_Blocked"));
    EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_EQ(controller.activeTransport(), JammerTransportController::Transport::None);
    EXPECT_FALSE(controller.wifiSocketPermitted());
    EXPECT_TRUE(controller.canRetryUsb());
    EXPECT_TRUE(controller.canSwitchToWifi());
    EXPECT_EQ(controller.diagnosticCode(), QStringLiteral("transport.usb-disconnected"));
    EXPECT_EQ(controller.remediationKind(), JammerTransportController::RemediationKind::RetryUsb);
    EXPECT_GT(stateSpy.count(), 0);

    // Explicit switch to Wi-Fi is allowed and is not a block.
    controller.switchToWifi();
    EXPECT_EQ(startWifiSpy.count(), 1);
    EXPECT_TRUE(controller.wifiSocketPermitted());
    controller.notifyWifiPaired();
    EXPECT_EQ(controller.state(), JammerTransportController::State::WiFi_Connected);
    EXPECT_EQ(controller.activeTransport(), JammerTransportController::Transport::Wifi);

    // Plugging a cable while on Wi-Fi offers Use USB without forcing a switch.
    controller.notifyCableAttached();
    EXPECT_EQ(controller.state(), JammerTransportController::State::WiFi_Connected);
    EXPECT_TRUE(controller.usbOffer());
    EXPECT_TRUE(controller.canUseUsb());
}

TEST(JammerTransportControllerTests, SurfacesStructuredWindowsAndLinuxDiagnostics)
{
    JammerTransportController winController;
    winController.initializeSession(QStringLiteral("iphone-win"), JammerTransportController::PhoneKind::Iphone,
                                    QStringLiteral("{}"), QStringLiteral("Windows"));
    winController.selectTransport(JammerTransportController::Transport::Usb);
    winController.notifyUsbCableUnusable(QStringLiteral("usbmux.windows-apple-devices-missing"));
    EXPECT_EQ(winController.state(), JammerTransportController::State::USB_CableDetected_ActionRequired);
    EXPECT_EQ(winController.diagnosticCode(), QStringLiteral("usbmux.windows-apple-devices-missing"));
    EXPECT_EQ(winController.remediationKind(), JammerTransportController::RemediationKind::OpenMicrosoftStore);
    EXPECT_TRUE(winController.remediationPayload().startsWith(QStringLiteral("ms-windows-store://")));

    JammerTransportController linuxController;
    linuxController.initializeSession(QStringLiteral("android-lin"), JammerTransportController::PhoneKind::Android,
                                      QStringLiteral("{}"), QStringLiteral("Linux"));
    linuxController.selectTransport(JammerTransportController::Transport::Usb);
    linuxController.notifyUsbCableUnusable(QStringLiteral("usbmidi.linux-flatpak-no-device-access"));
    EXPECT_EQ(linuxController.diagnosticCode(), QStringLiteral("usbmidi.linux-flatpak-no-device-access"));
    EXPECT_EQ(linuxController.remediationKind(), JammerTransportController::RemediationKind::ShowSetupNote);
    EXPECT_EQ(linuxController.remediationPayload(), QStringLiteral("linux-flatpak-device-access"));

    linuxController.notifyUsbCableUnusable(QStringLiteral("usbmidi.linux-snap-alsa-denied"));
    EXPECT_EQ(linuxController.diagnosticCode(), QStringLiteral("usbmidi.linux-snap-alsa-denied"));
    EXPECT_EQ(linuxController.remediationKind(), JammerTransportController::RemediationKind::ShowSetupNote);
    EXPECT_EQ(linuxController.remediationPayload(), QStringLiteral("linux-alsa-rawmidi-udev"));

    JammerTransportController linuxIphoneController;
    linuxIphoneController.initializeSession(QStringLiteral("iphone-lin"), JammerTransportController::PhoneKind::Iphone,
                                            QStringLiteral("{}"), QStringLiteral("Linux"));
    linuxIphoneController.selectTransport(JammerTransportController::Transport::Usb);
    linuxIphoneController.notifyUsbCableUnusable(QStringLiteral("usbmux.linux-sandbox-blocked"));
    EXPECT_EQ(linuxIphoneController.diagnosticCode(), QStringLiteral("usbmux.linux-sandbox-blocked"));
    EXPECT_EQ(linuxIphoneController.remediationKind(), JammerTransportController::RemediationKind::ShowSetupNote);
    EXPECT_EQ(linuxIphoneController.remediationPayload(), QStringLiteral("linux-usbmuxd-sandbox"));
}

TEST(JammerTransportControllerTests, RestoresRememberedUsbSelectionWithoutWifiFallback)
{
    JammerTransportController first;
    first.initializeSession(QStringLiteral("device-42"), JammerTransportController::PhoneKind::Android,
                            QStringLiteral("{}"), QStringLiteral("macOS"));
    first.selectTransport(JammerTransportController::Transport::Usb);
    const QString saved = first.persistedPreferencesJson();
    ASSERT_FALSE(saved.isEmpty());

    JammerTransportController restarted;
    restarted.initializeSession(QStringLiteral("device-42"), JammerTransportController::PhoneKind::Android,
                                saved, QStringLiteral("macOS"));
    EXPECT_EQ(restarted.selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_EQ(restarted.state(), JammerTransportController::State::USB_CableDetected_ActionRequired);
    EXPECT_FALSE(restarted.wifiSocketPermitted());
    EXPECT_TRUE(restarted.usbListenerPermitted());
}

TEST(JammerTransportControllerTests, ReassemblesMultiChunkUsbMidiSysExAndIgnoresForeign)
{
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-1"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));

    // Foreign SysEx from another instrument is ignored without error.
    const QByteArray foreignSysEx = QByteArray::fromHex("F07E7F0601F7");
    bool foreign = false;
    QString errCode;
    EXPECT_FALSE(controller.pushUsbMidiSysEx(foreignSysEx, nullptr, nullptr, &foreign, &errCode));
    EXPECT_TRUE(foreign);
    EXPECT_TRUE(errCode.isEmpty());

    // Multi-chunk ScoreWire payload (> 224 bytes) reassembles cleanly.
    QByteArray original(600, '\0');
    for (int i = 0; i < original.size(); ++i) {
        original[i] = static_cast<char>((i * 31 + 7) & 0xFF);
    }
    const QList<QByteArray> chunks = encodeScoreWireSysEx(QStringLiteral("SnapshotJson"), 17, original);
    ASSERT_GT(chunks.size(), 1);

    QString kind;
    QByteArray reassembled;
    bool complete = false;
    for (int i = 0; i < chunks.size(); ++i) {
        complete = controller.pushUsbMidiSysEx(chunks[i], &kind, &reassembled, &foreign, &errCode);
        EXPECT_FALSE(foreign);
        EXPECT_TRUE(errCode.isEmpty());
        if (i + 1 < chunks.size()) {
            EXPECT_FALSE(complete);
        }
    }
    EXPECT_TRUE(complete);
    EXPECT_EQ(kind, QStringLiteral("SnapshotJson"));
    EXPECT_EQ(reassembled, original);
}

namespace {
class SpyMidiOutPort : public muse::midi::IMidiOutPort
{
public:
    struct SentPacket {
        std::vector<uint8_t> bytes;
        std::chrono::steady_clock::time_point sentAt;
    };

    explicit SpyMidiOutPort(muse::midi::MidiDeviceList devices = {})
        : m_devices(std::move(devices))
    {
    }

    muse::midi::MidiDeviceList availableDevices() const override { return m_devices; }
    muse::async::Notification availableDevicesChanged() const override { return m_availableDevicesChanged; }

    muse::Ret connect(const muse::midi::MidiDeviceID& deviceID) override
    {
        connectCalls.push_back(deviceID);
        if (failConnect) {
            return muse::midi::make_ret(muse::midi::Err::MidiFailedConnect, "simulated connect failure");
        }
        if (deviceID.empty() || deviceID == muse::midi::NONE_DEVICE_ID) {
            m_deviceID = deviceID;
            m_connected = false;
            return muse::Ret(true);
        }
        m_deviceID = deviceID;
        m_connected = true;
        return muse::Ret(true);
    }

    void disconnect() override
    {
        m_connected = false;
        m_deviceID.clear();
    }

    bool isConnected() const override { return m_connected; }
    muse::midi::MidiDeviceID deviceID() const override { return m_deviceID; }
    muse::async::Notification deviceChanged() const override { return m_deviceChanged; }
    bool supportsMIDI20Output() const override { return false; }

    muse::Ret sendEvent(const muse::midi::Event&) override
    {
        return isConnected() ? muse::Ret(true) : muse::midi::make_ret(muse::midi::Err::MidiNotConnected);
    }

    muse::Ret sendSysEx(const std::vector<uint8_t>& data) override
    {
        if (!isConnected()) {
            return muse::midi::make_ret(muse::midi::Err::MidiNotConnected);
        }
        if (failSend) {
            return muse::midi::make_ret(muse::midi::Err::MidiSendError, "simulated sysex send error");
        }
        sentSysEx.push_back(SentPacket { data, std::chrono::steady_clock::now() });
        return muse::Ret(true);
    }

    bool failConnect = false;
    bool failSend = false;
    std::vector<muse::midi::MidiDeviceID> connectCalls;
    std::vector<SentPacket> sentSysEx;

private:
    muse::midi::MidiDeviceList m_devices;
    muse::midi::MidiDeviceID m_deviceID = muse::midi::NONE_DEVICE_ID;
    bool m_connected = false;
    muse::async::Notification m_deviceChanged;
    muse::async::Notification m_availableDevicesChanged;
};

void expectValidScoreWireUmpChunk(const QByteArray& chunk)
{
    ASSERT_GE(chunk.size(), 21);
    EXPECT_EQ(static_cast<uint8_t>(chunk[0]), 0xF0);
    EXPECT_EQ(static_cast<uint8_t>(chunk[1]), 0x7D);
    EXPECT_EQ(static_cast<uint8_t>(chunk[2]), 0x4D);
    EXPECT_EQ(static_cast<uint8_t>(chunk[3]), 0x50);
    EXPECT_EQ(static_cast<uint8_t>(chunk[4]), 0x01); // Framing version
    EXPECT_EQ(static_cast<uint8_t>(chunk[5]), 0x01); // UmpStream
    EXPECT_EQ(static_cast<uint8_t>(chunk[chunk.size() - 1]), 0xF7);
    for (int i = 1; i + 1 < chunk.size(); ++i) {
        EXPECT_LE(static_cast<uint8_t>(chunk[i]), 0x7F);
    }
}
}

TEST(JammerTransportControllerTests, EncodesOutboundUmpPayloadAndRoundTripsSingleAndMultiChunk)
{
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-out"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));

    // Single-chunk HELLO_ACK-sized UMP payload.
    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D7001025001020304050607");
    QString encodeErr;
    const QList<QByteArray> singleChunks = controller.encodeUsbMidiSysEx(QStringLiteral("UmpStream"), helloAck, &encodeErr);
    EXPECT_TRUE(encodeErr.isEmpty());
    ASSERT_EQ(singleChunks.size(), 1);
    expectValidScoreWireUmpChunk(singleChunks[0]);

    QString kind;
    QByteArray decoded;
    bool foreign = false;
    QString errCode;
    EXPECT_TRUE(controller.pushUsbMidiSysEx(singleChunks[0], &kind, &decoded, &foreign, &errCode));
    EXPECT_FALSE(foreign);
    EXPECT_TRUE(errCode.isEmpty());
    EXPECT_EQ(kind, QStringLiteral("UmpStream"));
    EXPECT_EQ(decoded, helloAck);

    // Multi-chunk UMP payload (> 224 bytes, covering all 8-bit values).
    QByteArray multiChunkPayload(600, '\0');
    for (int i = 0; i < multiChunkPayload.size(); ++i) {
        multiChunkPayload[i] = static_cast<char>((i * 53 + 11) & 0xFF);
    }

    const QList<QByteArray> multiChunks
        = controller.encodeUsbMidiSysEx(QStringLiteral("UmpStream"), multiChunkPayload, &encodeErr);
    EXPECT_TRUE(encodeErr.isEmpty());
    ASSERT_EQ(multiChunks.size(), 3);

    bool complete = false;
    for (int i = 0; i < multiChunks.size(); ++i) {
        expectValidScoreWireUmpChunk(multiChunks[i]);
        complete = controller.pushUsbMidiSysEx(multiChunks[i], &kind, &decoded, &foreign, &errCode);
        EXPECT_FALSE(foreign);
        EXPECT_TRUE(errCode.isEmpty());
        if (i + 1 < multiChunks.size()) {
            EXPECT_FALSE(complete);
        }
    }
    EXPECT_TRUE(complete);
    EXPECT_EQ(kind, QStringLiteral("UmpStream"));
    EXPECT_EQ(decoded, multiChunkPayload);
}

TEST(JammerTransportControllerTests, AndroidInputReplacesOnlyAnAutomaticLoopback)
{
    using namespace muse::midi;
    MidiDeviceList ports { { NONE_DEVICE_ID, "No device" }, { "0:14:0", "MIDI Through" },
                           { "1:16:0", "SAMSUNG_Android" }, { "2:24:0", "Keyboard" } };
    const auto choose = MidiInputOutputController::automaticAndroidInput;
    EXPECT_EQ(choose(ports, "0:14:0"), "1:16:0");
    ports[1].name = "Midi Through"; // ALSA snd_seq_dummy on Linux
    EXPECT_EQ(choose(ports, "0:14:0"), "1:16:0");
    EXPECT_EQ(choose(ports, ""), "1:16:0");
    EXPECT_TRUE(choose(ports, "2:24:0").empty());
    ports.push_back({ "3:32:0", "Android USB Peripheral Port" });
    EXPECT_TRUE(choose(ports, "0:14:0").empty());
    EXPECT_TRUE(choose({}, "").empty());
}

namespace {
class FakeMidiConfiguration : public muse::midi::IMidiConfiguration
{
public:
    bool midiPortIsAvalaible() const override { return true; }
    bool useRemoteControl() const override { return false; }
    void setUseRemoteControl(bool) override {}
    muse::async::Channel<bool> useRemoteControlChanged() const override { return m_useRemoteControlChanged; }
    muse::midi::MidiDeviceID midiInputDeviceId() const override { return m_inputDeviceId; }
    void setMidiInputDeviceId(const muse::midi::MidiDeviceID& id) override
    {
        m_inputDeviceId = id;
        m_inputDeviceIdChanged.notify();
    }

    muse::async::Notification midiInputDeviceIdChanged() const override { return m_inputDeviceIdChanged; }
    muse::midi::MidiDeviceID midiOutputDeviceId() const override { return m_outputDeviceId; }
    void setMidiOutputDeviceId(const muse::midi::MidiDeviceID& id) override
    {
        m_outputDeviceId = id;
        m_outputDeviceIdChanged.notify();
    }

    muse::async::Notification midiOutputDeviceIdChanged() const override { return m_outputDeviceIdChanged; }
    bool useMIDI20Output() const override { return false; }
    void setUseMIDI20Output(bool) override {}
    muse::async::Channel<bool> useMIDI20OutputChanged() const override { return m_useMidi20Changed; }

    muse::midi::MidiDeviceID m_inputDeviceId;
    muse::midi::MidiDeviceID m_outputDeviceId = muse::midi::NONE_DEVICE_ID;
    muse::async::Channel<bool> m_useRemoteControlChanged;
    muse::async::Notification m_inputDeviceIdChanged;
    muse::async::Notification m_outputDeviceIdChanged;
    muse::async::Channel<bool> m_useMidi20Changed;
};

class FakeMidiInPort : public muse::midi::IMidiInPort
{
public:
    explicit FakeMidiInPort(muse::midi::MidiDeviceList devices = {})
        : m_devices(std::move(devices))
    {
    }

    muse::midi::MidiDeviceList availableDevices() const override { return m_devices; }
    muse::async::Notification availableDevicesChanged() const override { return m_availableDevicesChanged; }

    muse::Ret connect(const muse::midi::MidiDeviceID& deviceID) override
    {
        connectCalls.push_back(deviceID);
        m_deviceID = deviceID;
        m_connected = !deviceID.empty() && deviceID != muse::midi::NONE_DEVICE_ID;
        m_deviceChanged.notify();
        return muse::Ret(true);
    }

    void disconnect() override
    {
        m_connected = false;
        m_deviceID.clear();
    }

    bool isConnected() const override { return m_connected; }
    muse::midi::MidiDeviceID deviceID() const override { return m_deviceID; }
    muse::async::Notification deviceChanged() const override { return m_deviceChanged; }
    muse::async::Channel<muse::midi::tick_t, muse::midi::Event> eventReceived() const override { return m_eventReceived; }
    muse::async::Channel<muse::midi::tick_t, std::vector<uint8_t> > sysExReceived() const override { return m_sysExReceived; }

    void setDevicesAndNotify(muse::midi::MidiDeviceList devices)
    {
        m_devices = std::move(devices);
        bool connectedStillPresent = false;
        for (const auto& device : m_devices) {
            if (device.id == m_deviceID) {
                connectedStillPresent = true;
                break;
            }
        }
        if (!connectedStillPresent && m_connected) {
            disconnect();
        }
        m_availableDevicesChanged.notify();
    }

    void emitSysEx(const QByteArray& bytes)
    {
        const auto* begin = reinterpret_cast<const uint8_t*>(bytes.constData());
        m_sysExReceived.send(0, std::vector<uint8_t>(begin, begin + bytes.size()));
    }

    std::vector<muse::midi::MidiDeviceID> connectCalls;

private:
    muse::midi::MidiDeviceList m_devices;
    muse::midi::MidiDeviceID m_deviceID;
    bool m_connected = false;
    muse::async::Notification m_availableDevicesChanged;
    muse::async::Notification m_deviceChanged;
    muse::async::Channel<muse::midi::tick_t, muse::midi::Event> m_eventReceived;
    muse::async::Channel<muse::midi::tick_t, std::vector<uint8_t> > m_sysExReceived;
};

struct ScopedReplugMidiEnv {
    ScopedReplugMidiEnv(muse::midi::MidiDeviceList initialIn, muse::midi::MidiDeviceList initialOut)
        : config(std::make_shared<FakeMidiConfiguration>())
        , inPort(std::make_shared<FakeMidiInPort>(std::move(initialIn)))
        , outPort(std::make_shared<SpyMidiOutPort>(std::move(initialOut)))
    {
        muse::modularity::globalIoc()->registerExport<muse::midi::IMidiConfiguration>("jammer_replug_test_cfg", config);
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->registerExport<muse::midi::IMidiInPort>("jammer_replug_test_in", inPort);
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->registerExport<muse::midi::IMidiOutPort>("jammer_replug_test_out", outPort);
    }

    ~ScopedReplugMidiEnv()
    {
        muse::modularity::ioc(muse::modularity::globalCtx())->unregister<muse::midi::IMidiOutPort>("jammer_replug_test_out");
        muse::modularity::ioc(muse::modularity::globalCtx())->unregister<muse::midi::IMidiInPort>("jammer_replug_test_in");
        muse::modularity::globalIoc()->unregister<muse::midi::IMidiConfiguration>("jammer_replug_test_cfg");
    }

    std::shared_ptr<FakeMidiConfiguration> config;
    std::shared_ptr<FakeMidiInPort> inPort;
    std::shared_ptr<SpyMidiOutPort> outPort;
};
}

TEST(JammerTransportControllerTests, SelectConnectionDeviceIdRecoversFromNoneDeviceAndRespectsExplicitNoDevice)
{
    using namespace muse::midi;
    const MidiDeviceList onlyNone { { NONE_DEVICE_ID, "No device" } };
    const MidiDeviceList withPhone { { NONE_DEVICE_ID, "No device" }, { "0:1:103", "MIDI function" } };

    // Default preference (""): after unplug fell back to NONE_DEVICE_ID ("-1"),
    // replug must connect to the newly enumerated port instead of staying stuck on "-1".
    EXPECT_EQ(MidiInputOutputController::selectConnectionDeviceId("", NONE_DEVICE_ID, withPhone),
              std::optional<MidiDeviceID>("0:1:103"));
    EXPECT_EQ(MidiInputOutputController::selectConnectionDeviceId("", NONE_DEVICE_ID, onlyNone),
              std::nullopt);

    // Explicit "No device" preference must never be overridden on replug.
    EXPECT_EQ(MidiInputOutputController::selectConnectionDeviceId(NONE_DEVICE_ID, NONE_DEVICE_ID, withPhone),
              std::nullopt);

    // Active real device stays connected when still present.
    EXPECT_EQ(MidiInputOutputController::selectConnectionDeviceId("", "0:1:103", withPhone),
              std::nullopt);
}

TEST(JammerTransportControllerTests, WinMmReplugReopensJammerPortByNameAfterNoneDeviceFallback)
{
    using namespace muse::midi;
    QSettings settings;
    const bool hadPrefs = settings.contains(QStringLiteral("jammer/transportPreferences"));
    const QVariant prevPrefs = settings.value(QStringLiteral("jammer/transportPreferences"));
    const bool hadDisconnected = settings.contains(QStringLiteral("jammer/explicitlyDisconnected"));
    const QVariant prevDisconnected = settings.value(QStringLiteral("jammer/explicitlyDisconnected"));
    settings.setValue(QStringLiteral("jammer/transportPreferences"), QStringLiteral("{}"));
    settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), true);

    ScopedReplugMidiEnv env(
        { { NONE_DEVICE_ID, "No device" }, { "0:1:103", "MIDI function" } },
        { { NONE_DEVICE_ID, "No device" }, { "1:1:102", "MIDI function" } });

    {
        MidiInputOutputController controller(muse::modularity::globalCtx());
        controller.setUsbmuxProbeForTest([](quint16) {
            return QJsonObject {
                { QStringLiteral("ok"), false },
                { QStringLiteral("code"), QStringLiteral("usbmux.cable-not-detected") },
            };
        });
        controller.init();

        ASSERT_EQ(env.inPort->deviceID(), "0:1:103");
        ASSERT_TRUE(env.inPort->isConnected());

        controller.transportController()->initializeSession(QStringLiteral("win-replug-test"),
                                                            JammerTransportController::PhoneKind::Android,
                                                            QStringLiteral("{}"),
                                                            QStringLiteral("Windows"),
                                                            /*autoStartSavedUsb*/ false);
        controller.transportController()->selectTransport(JammerTransportController::Transport::Usb);

        // A ScoreWire SysEx frame identifies "MIDI function" as the Jammer port.
        const QList<QByteArray> frames = encodeScoreWireSysEx(QStringLiteral("UmpStream"), 1, QByteArray::fromHex("30007E7F"));
        ASSERT_EQ(frames.size(), 1);
        env.inPort->emitSysEx(frames[0]);

        // Unplug: only NONE_DEVICE_ID remains, so WinMM falls back to "-1".
        env.inPort->setDevicesAndNotify({ { NONE_DEVICE_ID, "No device" } });
        EXPECT_EQ(env.inPort->deviceID(), NONE_DEVICE_ID);
        EXPECT_FALSE(env.inPort->isConnected());

        // Replug: port re-enumerates alone as 0:1:103 -> must recover from "-1".
        env.inPort->setDevicesAndNotify({ { NONE_DEVICE_ID, "No device" }, { "0:1:103", "MIDI function" } });
        EXPECT_EQ(env.inPort->deviceID(), "0:1:103");
        EXPECT_TRUE(env.inPort->isConnected());

        // Unplug again while another MIDI keyboard remains attached, then replug
        // Jammer under a different WinMM device index -> must reopen "MIDI function" by name.
        env.inPort->setDevicesAndNotify({ { NONE_DEVICE_ID, "No device" }, { "0:1:200", "USB MIDI Keyboard" } });
        EXPECT_EQ(env.inPort->deviceID(), "0:1:200");
        EXPECT_TRUE(env.inPort->isConnected());

        env.inPort->setDevicesAndNotify({ { NONE_DEVICE_ID, "No device" },
                                            { "0:1:200", "USB MIDI Keyboard" },
                                            { "1:1:103", "MIDI function" } });
        EXPECT_EQ(env.inPort->deviceID(), "1:1:103");
        EXPECT_TRUE(env.inPort->isConnected());

        // Explicit "No device" preference is respected on replug.
        env.config->setMidiInputDeviceId(NONE_DEVICE_ID);
        EXPECT_EQ(env.inPort->deviceID(), NONE_DEVICE_ID);
        env.inPort->setDevicesAndNotify({ { NONE_DEVICE_ID, "No device" }, { "2:1:103", "MIDI function" } });
        EXPECT_EQ(env.inPort->deviceID(), NONE_DEVICE_ID);
    }

    if (hadPrefs) {
        settings.setValue(QStringLiteral("jammer/transportPreferences"), prevPrefs);
    } else {
        settings.remove(QStringLiteral("jammer/transportPreferences"));
    }
    if (hadDisconnected) {
        settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), prevDisconnected);
    } else {
        settings.remove(QStringLiteral("jammer/explicitlyDisconnected"));
    }
}

TEST(JammerTransportControllerTests, RoutesOutboundHelloAckToMatchedOutputByNameWithDifferentIds)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-route"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));
    controller.selectTransport(JammerTransportController::Transport::Usb);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1001", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "2002", "Hardware Synth" },
        { "3003", "Android USB Peripheral Port" },
    };

    const auto matched = UsbMidiOutboundRouter::matchOutputDevice("1001", inDevices, outDevices);
    ASSERT_TRUE(matched.has_value());
    EXPECT_EQ(matched->id, "3003");
    EXPECT_EQ(matched->name, "Android USB Peripheral Port");

    SpyMidiOutPort sharedOut(outDevices);
    SpyMidiOutPort* dedicatedSpy = nullptr;
    UsbMidiOutboundRouter router([&outDevices, &dedicatedSpy](const IMidiOutPort&) {
        auto port = std::make_unique<SpyMidiOutPort>(outDevices);
        dedicatedSpy = port.get();
        return port;
    });

    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D7001025001020304050607");
    const auto outcome = router.sendUmpReply(controller, helloAck, "1001", inDevices, &sharedOut);
    EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SentOrQueued);
    ASSERT_NE(dedicatedSpy, nullptr);
    EXPECT_TRUE(dedicatedSpy->isConnected());
    EXPECT_EQ(dedicatedSpy->deviceID(), "3003");
    ASSERT_EQ(dedicatedSpy->sentSysEx.size(), 1u);

    // Shared playback output was not disturbed and Wi-Fi remains disallowed.
    EXPECT_FALSE(sharedOut.isConnected());
    EXPECT_TRUE(sharedOut.connectCalls.empty());
    EXPECT_TRUE(sharedOut.sentSysEx.empty());
    EXPECT_FALSE(controller.wifiSocketPermitted());

    // Verify wire bytes sent to the output port round-trip back to the exact HELLO_ACK.
    const auto& raw = dedicatedSpy->sentSysEx[0].bytes;
    const QByteArray wire(reinterpret_cast<const char*>(raw.data()), static_cast<qsizetype>(raw.size()));
    expectValidScoreWireUmpChunk(wire);

    QString kind;
    QByteArray reassembled;
    EXPECT_TRUE(controller.pushUsbMidiSysEx(wire, &kind, &reassembled));
    EXPECT_EQ(kind, QStringLiteral("UmpStream"));
    EXPECT_EQ(reassembled, helloAck);
}

TEST(JammerTransportControllerTests, CleanUsbCloseSendsOneControlGoodbyeOnTheVerifiedRoute)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-end"), JammerTransportController::PhoneKind::Android);
    controller.selectTransport(JammerTransportController::Transport::Usb);
    const MidiDeviceList ports { { "16:0", "SAMSUNG_Android" } };
    SpyMidiOutPort shared(ports);
    ASSERT_TRUE(shared.connect("16:0"));
    auto now = UsbMidiOutboundRouter::Clock::now();
    UsbMidiOutboundRouter router({}, [&now]() { return now; });
    EXPECT_FALSE(router.sendGoodbye(controller));
    ASSERT_EQ(router.sendUmpReply(controller, QByteArray::fromHex("30007E7F"), "16:0", ports, &shared),
              UsbMidiOutboundRouter::RouteOutcome::SentOrQueued);
    EXPECT_FALSE(router.sendGoodbye(controller));
    now += std::chrono::milliseconds(UsbMidiOutboundRouter::MIN_INTER_MESSAGE_GAP_MS);
    ASSERT_TRUE(router.sendGoodbye(controller));
    EXPECT_FALSE(router.sendGoodbye(controller));
    ASSERT_EQ(shared.sentSysEx.size(), 2u);
    const auto& data = shared.sentSysEx.back().bytes;
    const QByteArray wire(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
    QString kind;
    QByteArray payload;
    ASSERT_TRUE(controller.pushUsbMidiSysEx(wire, &kind, &payload));
    EXPECT_EQ(kind, QStringLiteral("Control"));
    EXPECT_EQ(payload, QByteArrayLiteral("bye"));
}

TEST(JammerTransportControllerTests, DoesNotHijackSharedOutputConnectedToUnrelatedSynth)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-synth"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));
    controller.selectTransport(JammerTransportController::Transport::Usb);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1001", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "2002", "Hardware Synth" },
        { "3003", "Android USB Peripheral Port" },
    };

    SpyMidiOutPort sharedOut(outDevices);
    ASSERT_TRUE(sharedOut.connect("2002"));

    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D700102");

    // Without a dedicated output port factory, never send Jammer replies to the unrelated synth.
    {
        UsbMidiOutboundRouter noDedicatedRouter([](const IMidiOutPort&) -> std::unique_ptr<IMidiOutPort> {
            return nullptr;
        });
        const auto outcome = noDedicatedRouter.sendUmpReply(controller, helloAck, "1001", inDevices, &sharedOut);
        EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SharedOutputBusyWithOtherDevice);
        EXPECT_EQ(sharedOut.deviceID(), "2002");
        EXPECT_TRUE(sharedOut.sentSysEx.empty());
        EXPECT_FALSE(controller.wifiSocketPermitted());
    }

    // With a dedicated output port factory, Jammer replies go to the matched Android port
    // while the unrelated synth stays connected and receives nothing.
    {
        SpyMidiOutPort* dedicatedSpy = nullptr;
        UsbMidiOutboundRouter dedicatedRouter([&outDevices, &dedicatedSpy](const IMidiOutPort&) {
            auto port = std::make_unique<SpyMidiOutPort>(outDevices);
            dedicatedSpy = port.get();
            return port;
        });
        const auto outcome = dedicatedRouter.sendUmpReply(controller, helloAck, "1001", inDevices, &sharedOut);
        EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SentOrQueued);
        EXPECT_EQ(sharedOut.deviceID(), "2002");
        EXPECT_TRUE(sharedOut.sentSysEx.empty());
        ASSERT_NE(dedicatedSpy, nullptr);
        EXPECT_EQ(dedicatedSpy->deviceID(), "3003");
        EXPECT_EQ(dedicatedSpy->sentSysEx.size(), 1u);
    }
}

TEST(JammerTransportControllerTests, ReusesSharedOutputWhenAlreadyConnectedToMatchedDevice)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-reuse"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("Windows"));
    controller.selectTransport(JammerTransportController::Transport::Usb);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "0:1:2", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1:1:2", "Android USB Peripheral Port" },
    };

    SpyMidiOutPort sharedOut(outDevices);
    ASSERT_TRUE(sharedOut.connect("1:1:2"));

    bool factoryCalled = false;
    UsbMidiOutboundRouter router([&factoryCalled](const IMidiOutPort&) -> std::unique_ptr<IMidiOutPort> {
        factoryCalled = true;
        return nullptr;
    });

    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D700102");
    const auto outcome = router.sendUmpReply(controller, helloAck, "0:1:2", inDevices, &sharedOut);
    EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SentOrQueued);
    EXPECT_FALSE(factoryCalled);
    EXPECT_EQ(sharedOut.sentSysEx.size(), 1u);
}

TEST(JammerTransportControllerTests, DropsReplyWhenNoOutputDeviceMatchesWithoutWifiFallback)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-unmatched"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));
    controller.selectTransport(JammerTransportController::Transport::Usb);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1001", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "2002", "Unrelated Hardware Synth" },
    };

    SpyMidiOutPort sharedOut(outDevices);
    bool factoryCalled = false;
    UsbMidiOutboundRouter router([&factoryCalled](const IMidiOutPort&) -> std::unique_ptr<IMidiOutPort> {
        factoryCalled = true;
        return nullptr;
    });

    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D700102");
    const auto outcome = router.sendUmpReply(controller, helloAck, "1001", inDevices, &sharedOut);
    EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::NoMatchingOutputDevice);
    EXPECT_FALSE(factoryCalled);
    EXPECT_TRUE(sharedOut.connectCalls.empty());
    EXPECT_TRUE(sharedOut.sentSysEx.empty());
    EXPECT_FALSE(controller.wifiSocketPermitted());
    EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::Usb);
}

TEST(JammerTransportControllerTests, PacesMultiChunkOutboundRepliesByAtLeastMinInterMessageGap)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-pace"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));
    controller.selectTransport(JammerTransportController::Transport::Usb);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1001", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "3003", "Android USB Peripheral Port" },
    };

    SpyMidiOutPort sharedOut(outDevices);
    SpyMidiOutPort* dedicatedSpy = nullptr;
    UsbMidiOutboundRouter router([&outDevices, &dedicatedSpy](const IMidiOutPort&) {
        auto port = std::make_unique<SpyMidiOutPort>(outDevices);
        dedicatedSpy = port.get();
        return port;
    });

    QByteArray largeUmp(500, '\0');
    for (int i = 0; i < largeUmp.size(); ++i) {
        largeUmp[i] = static_cast<char>((i * 29 + 3) & 0xFF);
    }

    const auto outcome = router.sendUmpReply(controller, largeUmp, "1001", inDevices, &sharedOut);
    EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SentOrQueued);
    ASSERT_NE(dedicatedSpy, nullptr);
    // First chunk is sent immediately without blocking the UI thread; remaining chunks are queued.
    EXPECT_EQ(dedicatedSpy->sentSysEx.size(), 1u);
    EXPECT_EQ(router.pendingCount(), 2u);

    for (int attempt = 0; attempt < 100 && router.pendingCount() > 0; ++attempt) {
        QTest::qWait(5);
    }

    ASSERT_EQ(router.pendingCount(), 0u);
    ASSERT_EQ(dedicatedSpy->sentSysEx.size(), 3u);

    const auto minGap = std::chrono::milliseconds(UsbMidiOutboundRouter::MIN_INTER_MESSAGE_GAP_MS);
    for (std::size_t i = 1; i < dedicatedSpy->sentSysEx.size(); ++i) {
        const auto gap = dedicatedSpy->sentSysEx[i].sentAt - dedicatedSpy->sentSysEx[i - 1].sentAt;
        EXPECT_GE(gap, minGap);
    }

    QString kind;
    QByteArray reassembled;
    bool complete = false;
    for (const auto& packet : dedicatedSpy->sentSysEx) {
        const QByteArray wire(reinterpret_cast<const char*>(packet.bytes.data()),
                              static_cast<qsizetype>(packet.bytes.size()));
        complete = controller.pushUsbMidiSysEx(wire, &kind, &reassembled);
    }
    EXPECT_TRUE(complete);
    EXPECT_EQ(kind, QStringLiteral("UmpStream"));
    EXPECT_EQ(reassembled, largeUmp);
}

TEST(JammerTransportControllerTests, SendFailureDoesNotTearDownTransportOrFallbackToWifi)
{
    using namespace muse::midi;
    JammerTransportController controller;
    controller.initializeSession(QStringLiteral("android-err"), JammerTransportController::PhoneKind::Android,
                                 QStringLiteral("{}"), QStringLiteral("macOS"));
    controller.selectTransport(JammerTransportController::Transport::Usb);
    controller.notifyUsbLinkVerified();
    ASSERT_EQ(controller.state(), JammerTransportController::State::USB_Connected);

    const MidiDeviceList inDevices {
        { NONE_DEVICE_ID, "No device" },
        { "1001", "Android USB Peripheral Port" },
    };
    const MidiDeviceList outDevices {
        { NONE_DEVICE_ID, "No device" },
        { "3003", "Android USB Peripheral Port" },
    };

    SpyMidiOutPort sharedOut(outDevices);
    UsbMidiOutboundRouter router([&outDevices](const IMidiOutPort&) {
        auto port = std::make_unique<SpyMidiOutPort>(outDevices);
        port->failSend = true;
        return port;
    });

    const QByteArray helloAck = QByteArray::fromHex("30007E7F0D700102");
    const auto outcome = router.sendUmpReply(controller, helloAck, "1001", inDevices, &sharedOut);
    EXPECT_EQ(outcome, UsbMidiOutboundRouter::RouteOutcome::SendFailed);
    EXPECT_EQ(controller.state(), JammerTransportController::State::USB_Connected);
    EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_FALSE(controller.wifiSocketPermitted());
}

TEST(JammerTransportControllerTests, StartupWithSavedUsbAutoStartsUsbListenerOnceWithoutWifi)
{
    JammerTransportController first;
    first.initializeSession(QStringLiteral("default"), JammerTransportController::PhoneKind::Iphone,
                            QStringLiteral("{}"), QStringLiteral("macOS"));
    first.selectTransport(JammerTransportController::Transport::Usb);
    const QString savedUsb = first.persistedPreferencesJson();

    JammerTransportController restarted;
    QSignalSpy startUsbSpy(&restarted, &JammerTransportController::startUsbRequested);
    QSignalSpy startWifiSpy(&restarted, &JammerTransportController::startWifiRequested);
    restarted.initializeSession(QStringLiteral("default"), JammerTransportController::PhoneKind::Iphone,
                                savedUsb, QStringLiteral("macOS"));

    EXPECT_EQ(startUsbSpy.count(), 1);
    EXPECT_EQ(startWifiSpy.count(), 0);
    EXPECT_EQ(restarted.selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_EQ(restarted.state(), JammerTransportController::State::USB_CableDetected_ActionRequired);
    EXPECT_TRUE(restarted.connecting());
    EXPECT_TRUE(restarted.usbListenerPermitted());
    EXPECT_FALSE(restarted.wifiSocketPermitted());
}

TEST(JammerTransportControllerTests, StartupDoesNotAutoStartUsbWhenDisconnectedOrSavedNoneOrWifi)
{
    // Explicitly disconnected previously: saved USB preference remains intact,
    // but no USB listener starts and state stays Disconnected.
    {
        JammerTransportController controller;
        QSignalSpy startUsbSpy(&controller, &JammerTransportController::startUsbRequested);
        QSignalSpy startWifiSpy(&controller, &JammerTransportController::startWifiRequested);
        controller.initializeSession(QStringLiteral("default"), JammerTransportController::PhoneKind::Iphone,
                                     QStringLiteral("{\"last_selected\":{\"default\":\"Usb\"}}"),
                                     QStringLiteral("macOS"), /*autoStartSavedUsb*/ false);
        EXPECT_EQ(startUsbSpy.count(), 0);
        EXPECT_EQ(startWifiSpy.count(), 0);
        EXPECT_EQ(controller.state(), JammerTransportController::State::Disconnected);
        EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::None);
        EXPECT_FALSE(controller.usbListenerPermitted());
        EXPECT_FALSE(controller.wifiSocketPermitted());
    }

    // Saved None / empty preferences: never starts USB or Wi-Fi.
    for (const QString& prefs : { QStringLiteral("{}"), QStringLiteral("{\"last_selected\":{\"default\":\"None\"}}") }) {
        JammerTransportController controller;
        QSignalSpy startUsbSpy(&controller, &JammerTransportController::startUsbRequested);
        QSignalSpy startWifiSpy(&controller, &JammerTransportController::startWifiRequested);
        controller.initializeSession(QStringLiteral("default"), JammerTransportController::PhoneKind::Iphone,
                                     prefs, QStringLiteral("macOS"));
        EXPECT_EQ(startUsbSpy.count(), 0);
        EXPECT_EQ(startWifiSpy.count(), 0);
        EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::None);
        EXPECT_FALSE(controller.usbListenerPermitted());
    }

    // Saved Wi-Fi: never starts USB, and preserves current non-auto-start Wi-Fi behaviour.
    {
        JammerTransportController controller;
        QSignalSpy startUsbSpy(&controller, &JammerTransportController::startUsbRequested);
        QSignalSpy startWifiSpy(&controller, &JammerTransportController::startWifiRequested);
        controller.initializeSession(QStringLiteral("default"), JammerTransportController::PhoneKind::Iphone,
                                     QStringLiteral("{\"last_selected\":{\"default\":\"Wifi\"}}"),
                                     QStringLiteral("macOS"));
        EXPECT_EQ(startUsbSpy.count(), 0);
        EXPECT_EQ(startWifiSpy.count(), 0);
        EXPECT_EQ(controller.selectedTransport(), JammerTransportController::Transport::Wifi);
        EXPECT_FALSE(controller.usbListenerPermitted());
        EXPECT_TRUE(controller.wifiSocketPermitted());
    }
}

TEST(JammerTransportControllerTests, HandshakePhaseOnlyMarksConnectedAfterStaffConfirmationAndLeavesOnFailure)
{
    using Phase = JammerTransportController::NativeHandshakePhase;
    using Transport = JammerTransportController::Transport;
    using State = JammerTransportController::State;

    // USB path: pending & failed never reach USB_Connected; confirmed reaches
    // USB_Connected; later failure or disconnect leaves USB_Connected.
    JammerTransportController usb;
    usb.initializeSession(QStringLiteral("android-gate"), JammerTransportController::PhoneKind::Android,
                          QStringLiteral("{}"), QStringLiteral("macOS"));
    usb.selectTransport(Transport::Usb);

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::Pending);
    EXPECT_NE(usb.state(), State::USB_Connected);
    EXPECT_TRUE(usb.connecting());
    EXPECT_EQ(usb.activeTransport(), Transport::None);

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::StaffFailed);
    EXPECT_EQ(usb.state(), State::USB_CableDetected_ActionRequired);
    EXPECT_FALSE(usb.connecting());
    EXPECT_EQ(usb.activeTransport(), Transport::None);
    EXPECT_EQ(usb.diagnosticCode(), QStringLiteral("transport.staff-confirmation-required"));
    EXPECT_FALSE(usb.wifiSocketPermitted());
    EXPECT_TRUE(usb.usbListenerPermitted());

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::Pending);
    EXPECT_TRUE(usb.connecting());
    EXPECT_NE(usb.state(), State::USB_Connected);

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::StaffConfirmed);
    EXPECT_EQ(usb.state(), State::USB_Connected);
    EXPECT_EQ(usb.activeTransport(), Transport::Usb);

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::StaffFailed);
    EXPECT_EQ(usb.state(), State::USB_CableDetected_ActionRequired);
    EXPECT_EQ(usb.activeTransport(), Transport::None);
    EXPECT_EQ(usb.diagnosticCode(), QStringLiteral("transport.staff-confirmation-required"));
    EXPECT_FALSE(usb.wifiSocketPermitted());

    JammerTransportController::applyNativeHandshakePhase(usb, Transport::Usb, Phase::StaffConfirmed);
    ASSERT_EQ(usb.state(), State::USB_Connected);
    usb.disconnect();
    EXPECT_EQ(usb.state(), State::Disconnected);
    EXPECT_EQ(usb.activeTransport(), Transport::None);

    // Wi-Fi path: same guarantees for WiFi_Connected.
    JammerTransportController wifi;
    wifi.initializeSession(QStringLiteral("wifi-gate"), JammerTransportController::PhoneKind::Iphone,
                           QStringLiteral("{}"), QStringLiteral("macOS"));
    wifi.selectTransport(Transport::Wifi);

    JammerTransportController::applyNativeHandshakePhase(wifi, Transport::Wifi, Phase::Pending);
    EXPECT_NE(wifi.state(), State::WiFi_Connected);
    EXPECT_TRUE(wifi.connecting());
    EXPECT_EQ(wifi.activeTransport(), Transport::None);

    JammerTransportController::applyNativeHandshakePhase(wifi, Transport::Wifi, Phase::StaffFailed);
    EXPECT_EQ(wifi.state(), State::Disconnected);
    EXPECT_FALSE(wifi.connecting());
    EXPECT_EQ(wifi.diagnosticCode(), QStringLiteral("transport.staff-confirmation-required"));

    JammerTransportController::applyNativeHandshakePhase(wifi, Transport::Wifi, Phase::StaffConfirmed);
    EXPECT_EQ(wifi.state(), State::WiFi_Connected);
    EXPECT_EQ(wifi.activeTransport(), Transport::Wifi);

    JammerTransportController::applyNativeHandshakePhase(wifi, Transport::Wifi, Phase::StaffFailed);
    EXPECT_EQ(wifi.state(), State::Disconnected);
    EXPECT_EQ(wifi.activeTransport(), Transport::None);
    EXPECT_EQ(wifi.diagnosticCode(), QStringLiteral("transport.staff-confirmation-required"));
}

namespace {
class StubAccessibilityController : public muse::accessibility::IAccessibilityController
{
public:
    void reg(muse::accessibility::IAccessible*) override {}
    void unreg(muse::accessibility::IAccessible*) override {}
    bool isReg(muse::accessibility::IAccessible*) const override { return false; }
    void announce(const QString&) override {}
    QString announcement() const override { return {}; }
    const muse::accessibility::IAccessible* accessibleRoot() const override { return nullptr; }
    const muse::accessibility::IAccessible* lastFocused() const override { return nullptr; }
    bool needToVoicePanelInfo() const override { return false; }
    QString currentPanelAccessibleName() const override { return {}; }
    void setIgnoreQtAccessibilityEvents(bool) override {}
};

struct ScopedNativeMidiInputEnv {
    ScopedNativeMidiInputEnv()
    {
        auto cfg = muse::modularity::globalIoc()->resolve<INotationConfiguration>("jammer_native_test");
        configMock = dynamic_cast<NotationConfigurationMock*>(cfg.get());
        if (configMock) {
            ON_CALL(*configMock, isMidiInputEnabled()).WillByDefault(testing::Return(true));
        }
        accessibility = std::make_shared<StubAccessibilityController>();
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->registerExport<muse::accessibility::IAccessibilityController>(
            "jammer_native_test_accessibility", accessibility);
    }

    ~ScopedNativeMidiInputEnv()
    {
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->unregister<muse::accessibility::IAccessibilityController>(
            "jammer_native_test_accessibility");
        if (configMock) {
            ON_CALL(*configMock, isMidiInputEnabled()).WillByDefault(testing::Return(false));
        }
    }

    NotationConfigurationMock* configMock = nullptr;
    std::shared_ptr<StubAccessibilityController> accessibility;
};

struct TestGetScore : IGetScore {
    explicit TestGetScore(mu::engraving::Score* value)
        : m_score(value) {}
    mu::engraving::Score* score() const override { return m_score; }
    muse::async::Notification scoreInited() const override { return {}; }
    mu::engraving::Score* m_score = nullptr;
};

struct NativeMidiInputHarness {
    explicit NativeMidiInputHarness(mu::engraving::Score* score)
        : getScore(score)
        , interaction(std::make_shared<testing::NiceMock<NotationInteractionMock> >())
        , undoStack(std::make_shared<NotationUndoStack>(&getScore, muse::async::Notification()))
    {
        ON_CALL(*interaction, selectionChanged()).WillByDefault(testing::Return(selectionChanged));
        ON_CALL(*interaction, select(testing::_, testing::_, testing::_))
        .WillByDefault([this](const std::vector<mu::engraving::EngravingItem*>& elements,
                              SelectType type, mu::engraving::staff_idx_t staffIdx) {
            if (getScore.score()) {
                getScore.score()->select(elements, type, staffIdx);
                selectionChanged.notify();
            }
        });
        ON_CALL(*interaction, clearSelection()).WillByDefault([this]() {
            if (getScore.score()) {
                getScore.score()->deselectAll();
                selectionChanged.notify();
            }
        });
        noteInput = std::make_shared<NotationNoteInput>(&getScore, interaction.get(), undoStack,
                                                        muse::modularity::globalCtx());
        ON_CALL(*interaction, noteInput()).WillByDefault(testing::Return(noteInput));
        midiInput = std::make_unique<NotationMidiInput>(&getScore, interaction, undoStack,
                                                        muse::modularity::globalCtx());
    }

    TestGetScore getScore;
    muse::async::Notification selectionChanged;
    std::shared_ptr<testing::NiceMock<NotationInteractionMock> > interaction;
    INotationUndoStackPtr undoStack;
    std::shared_ptr<NotationNoteInput> noteInput;
    std::unique_ptr<NotationMidiInput> midiInput;
};

muse::String makeMatchingSnapshotJsonForStaff(const mu::engraving::Staff* staff)
{
    const muse::String state = staff->meloStateAt(mu::engraving::Fraction(0, 1));
    const muse::String metricsReq = muse::String(u"{\"abi\":2,\"op\":\"staff_metrics\",\"state\":%1}").arg(state);
    const auto metricsUtf8 = mu::engraving::melo::nativeScoreRequest(metricsReq).toUtf8();
    const QJsonObject metrics = QJsonDocument::fromJson(QByteArray(metricsUtf8.constChar(), metricsUtf8.size()))
                                .object().value(QStringLiteral("result")).toObject();

    static const std::array<int, 32> SYNTONIC_SHA256 {
        0xd3, 0x43, 0x80, 0x4e, 0xe2, 0x3d, 0x49, 0x71,
        0xf5, 0x4e, 0xb4, 0x7d, 0x3a, 0x29, 0xe8, 0x9e,
        0xc6, 0x2b, 0xf3, 0x1f, 0xed, 0x0b, 0x78, 0x08,
        0xd2, 0x3c, 0x49, 0xf0, 0xdb, 0x4c, 0x95, 0x0f
    };
    QJsonArray sha;
    for (int byte : SYNTONIC_SHA256) {
        sha.append(byte);
    }

    // Build the nested comma list with append(): MSVC treats the single-element
    // braced initializer QJsonArray { QJsonArray { ... } } as a copy of the inner
    // array, which flattens comma_monzos and makes the snapshot unreadable.
    QJsonArray commaMonzos;
    commaMonzos.append(QJsonArray { -4, 4, -1, 0, 0 });

    const QJsonObject snapshot {
        { QStringLiteral("schema_version"), 1 },
        { QStringLiteral("revision"), 1 },
        { QStringLiteral("effective_sequence"), 1 },
        { QStringLiteral("definition"), QJsonObject {
              { QStringLiteral("informative_name"), QStringLiteral("Syntonic") },
              { QStringLiteral("prime_basis"), QJsonArray { 2, 3, 5, 7, 11 } },
              { QStringLiteral("period_monzo"), QJsonArray { 1, 0, 0, 0, 0 } },
              { QStringLiteral("generator_monzo"), QJsonArray { -1, 1, 0, 0, 0 } },
              { QStringLiteral("comma_monzos"), commaMonzos },
              { QStringLiteral("subgroup_basis_monzos"), QJsonArray {} },
              { QStringLiteral("canonical_mapping"), QStringLiteral("[[1,1,0,-3,11];[0,1,4,10,-13]]") },
              { QStringLiteral("prime_limit"), 11 },
          } },
        { QStringLiteral("tuning"), QJsonObject {
              { QStringLiteral("period_cents"), metrics.value(QStringLiteral("period_cents")).toDouble() },
              { QStringLiteral("generator_cents"), metrics.value(QStringLiteral("generator_cents")).toDouble() },
              { QStringLiteral("reference_tone_hz"), metrics.value(QStringLiteral("reference_frequency_hz")).toDouble() },
              { QStringLiteral("tone_diamond_x"), 0.0 },
              { QStringLiteral("tone_diamond_y"), 0.0 },
          } },
        { QStringLiteral("fingerprint"), QJsonObject {
              { QStringLiteral("algorithm_version"), 1 },
              { QStringLiteral("canonical_identity"),
                QStringLiteral("melo-dt-definition/v1|basis=2,3,5,7,11|period=1,0,0,0,0|generator=-1,1,0,0,0|"
                               "commas=-4,4,-1,0,0|subgroup=|mapping=[[1,1,0,-3,11];[0,1,4,10,-13]]|prime_limit=11") },
              { QStringLiteral("sha256"), sha },
          } },
    };
    const QByteArray compact = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
    return muse::String::fromUtf8(compact.constData());
}
}

TEST(JammerTransportControllerTests, HandshakeAutoSwitchesNormalAndStepTimeModesToRealtimeOnMeloStaff)
{
    ScopedNativeMidiInputEnv env;
    std::unique_ptr<mu::engraving::MasterScore> score(mu::engraving::ScoreRW::readScore(
                                                          muse::String::fromUtf8(MELO_UI_TEST_DATA_ROOT)
                                                          + u"/melostaff_data/native-live-melody-blank.mscx", true));
    ASSERT_NE(score, nullptr);
    ASSERT_TRUE(score->staff(0)->staffType(mu::engraving::Fraction(0, 1))->isMelo());

    NativeMidiInputHarness harness(score.get());
    const muse::String snapshotJson = makeMatchingSnapshotJsonForStaff(score->staff(0));

    // Normal mode (not in note input): handshake must auto-enter real-time note entry and confirm.
    ASSERT_FALSE(harness.noteInput->isNoteInputMode());
    muse::String error;
    ASSERT_TRUE(harness.midiInput->prepareNativeMidiInput(snapshotJson, 1, error)) << error.toStdString();
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(harness.noteInput->isNoteInputMode());
    EXPECT_TRUE(harness.noteInput->usingNoteInputMethod(NoteInputMethod::REALTIME_AUTO));
    EXPECT_TRUE(score->inputState().isValid());
    EXPECT_EQ(score->inputState().staffIdx(), 0u);
    EXPECT_TRUE(harness.midiInput->nativeMidiInputContextValid(error)) << error.toStdString();

    // Step-time note input (N / BY_NOTE_NAME): handshake must switch to real-time and confirm.
    harness.noteInput->setNoteInputMethod(NoteInputMethod::BY_NOTE_NAME);
    ASSERT_TRUE(harness.noteInput->isNoteInputMode());
    ASSERT_TRUE(harness.noteInput->usingNoteInputMethod(NoteInputMethod::BY_NOTE_NAME));
    error.clear();
    ASSERT_TRUE(harness.midiInput->prepareNativeMidiInput(snapshotJson, 2, error)) << error.toStdString();
    EXPECT_TRUE(harness.noteInput->isNoteInputMode());
    EXPECT_TRUE(harness.noteInput->usingNoteInputMethod(NoteInputMethod::REALTIME_AUTO));
    EXPECT_TRUE(harness.midiInput->nativeMidiInputContextValid(error)) << error.toStdString();

    // Already in REALTIME_MANUAL on a MeloPresto staff: preserve REALTIME_MANUAL.
    harness.noteInput->setNoteInputMethod(NoteInputMethod::REALTIME_MANUAL);
    error.clear();
    ASSERT_TRUE(harness.midiInput->prepareNativeMidiInput(snapshotJson, 3, error)) << error.toStdString();
    EXPECT_TRUE(harness.noteInput->usingNoteInputMethod(NoteInputMethod::REALTIME_MANUAL));
    EXPECT_TRUE(harness.midiInput->nativeMidiInputContextValid(error)) << error.toStdString();
}

TEST(JammerTransportControllerTests, HandshakeSelectsFirstMeloStaffWhenCurrentInputIsOnNonMeloStaff)
{
    ScopedNativeMidiInputEnv env;
    std::unique_ptr<mu::engraving::MasterScore> score(mu::engraving::ScoreRW::readScore(
                                                          muse::String::fromUtf8(MELO_UI_TEST_DATA_ROOT)
                                                          + u"/note_data/empty.mscx", true));
    ASSERT_NE(score, nullptr);
    ASSERT_EQ(score->nstaves(), 1u);

    NativeMidiInputHarness harness(score.get());
    MasterNotationParts parts(&harness.getScore, harness.interaction, harness.undoStack);
    PartInstrumentList choices;
    for (const mu::engraving::Part* part : score->parts()) {
        PartInstrument existing;
        existing.isExistingPart = true;
        existing.partId = part->id();
        choices.push_back(existing);
    }
    PartInstrument second;
    second.instrumentTemplate.id = u"test-melo-staff";
    second.instrumentTemplate.trackName = u"Melo Staff";
    second.instrumentTemplate.staffCount = 1;
    second.instrumentTemplate.staffGroup = mu::engraving::StaffGroup::STANDARD;
    second.instrumentTemplate.staffTypePreset = mu::engraving::StaffType::preset(mu::engraving::StaffTypes::STANDARD);
    choices.push_back(second);
    parts.setParts(choices, score->scoreOrder());
    ASSERT_EQ(score->nstaves(), 2u);
    parts.setStaffType(score->staff(1)->id(), mu::engraving::StaffTypes::MELO_12TET);
    ASSERT_FALSE(score->staff(0)->staffType(mu::engraving::Fraction(0, 1))->isMelo());
    ASSERT_TRUE(score->staff(1)->staffType(mu::engraving::Fraction(0, 1))->isMelo());

    // Enter step-time note input on staff 0 (non-Melo).
    harness.noteInput->startNoteInput(NoteInputMethod::BY_NOTE_NAME, false);
    ASSERT_TRUE(harness.noteInput->isNoteInputMode());
    ASSERT_EQ(score->inputState().staffIdx(), 0u);

    const muse::String snapshotJson = makeMatchingSnapshotJsonForStaff(score->staff(1));
    muse::String error;
    ASSERT_TRUE(harness.midiInput->prepareNativeMidiInput(snapshotJson, 1, error)) << error.toStdString();
    EXPECT_TRUE(harness.noteInput->isNoteInputMode());
    EXPECT_TRUE(harness.noteInput->usingNoteInputMethod(NoteInputMethod::REALTIME_AUTO));
    EXPECT_EQ(score->inputState().staffIdx(), 1u);
    EXPECT_TRUE(harness.midiInput->nativeMidiInputContextValid(error)) << error.toStdString();
}

TEST(JammerTransportControllerTests, HandshakeReportsActionableErrorWithoutMeloStaffOrFixedState)
{
    ScopedNativeMidiInputEnv env;

    // No open score.
    {
        NativeMidiInputHarness harness(nullptr);
        muse::String error;
        EXPECT_FALSE(harness.midiInput->prepareNativeMidiInput(u"{}", 1, error));
        EXPECT_TRUE(error.contains(u"MeloPresto staff")) << error.toStdString();
        EXPECT_FALSE(error.contains(u"Select real-time note entry")) << error.toStdString();
    }

    // Standard score with no MeloPresto staff.
    {
        std::unique_ptr<mu::engraving::MasterScore> score(mu::engraving::ScoreRW::readScore(
                                                              muse::String::fromUtf8(MELO_UI_TEST_DATA_ROOT)
                                                              + u"/note_data/empty.mscx", true));
        ASSERT_NE(score, nullptr);
        NativeMidiInputHarness harness(score.get());
        muse::String error;
        EXPECT_FALSE(harness.midiInput->prepareNativeMidiInput(u"{}", 1, error));
        EXPECT_TRUE(error.contains(u"MeloPresto staff")) << error.toStdString();
        EXPECT_FALSE(error.contains(u"Select real-time note entry")) << error.toStdString();
    }

    // MeloPresto staff with tuning trajectories (non-fixed state) is still rejected.
    {
        std::unique_ptr<mu::engraving::MasterScore> score(mu::engraving::ScoreRW::readScore(
                                                              muse::String::fromUtf8(MELO_UI_TEST_DATA_ROOT)
                                                              + u"/melostaff_data/native-live-melody-blank.mscx", true));
        ASSERT_NE(score, nullptr);
        score->staff(0)->addMeloTuningTrajectory(mu::engraving::melo::TuningTrajectory {});
        NativeMidiInputHarness harness(score.get());
        muse::String error;
        EXPECT_FALSE(harness.midiInput->prepareNativeMidiInput(u"{}", 1, error));
        EXPECT_TRUE(error.contains(u"fixed MeloPresto state")) << error.toStdString();
    }
}

namespace {
struct ScopedJammerSettingsGuard {
    ScopedJammerSettingsGuard()
    {
        QSettings settings;
        hasPrefs = settings.contains(QStringLiteral("jammer/transportPreferences"));
        savedPrefs = settings.value(QStringLiteral("jammer/transportPreferences"));
        hasDisconnected = settings.contains(QStringLiteral("jammer/explicitlyDisconnected"));
        savedDisconnected = settings.value(QStringLiteral("jammer/explicitlyDisconnected"));
    }

    ~ScopedJammerSettingsGuard()
    {
        QSettings settings;
        if (hasPrefs) {
            settings.setValue(QStringLiteral("jammer/transportPreferences"), savedPrefs);
        } else {
            settings.remove(QStringLiteral("jammer/transportPreferences"));
        }
        if (hasDisconnected) {
            settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), savedDisconnected);
        } else {
            settings.remove(QStringLiteral("jammer/explicitlyDisconnected"));
        }
    }

    bool hasPrefs = false;
    QVariant savedPrefs;
    bool hasDisconnected = false;
    QVariant savedDisconnected;
};
}

TEST(JammerTransportControllerTests, SelectingUsbForIphoneProbesPort49283AndRetriesOnJammerNotReady)
{
    ScopedJammerSettingsGuard settingsGuard;

    MidiInputOutputController controller(muse::modularity::globalCtx());
    std::vector<quint16> probedPorts;
    QString nextCode = QStringLiteral("usbmux.jammer-not-ready");

    controller.setUsbmuxRetryIntervalForTest(25);
    controller.setUsbmuxProbeForTest([&probedPorts, &nextCode](quint16 port) {
        probedPorts.push_back(port);
        return QJsonObject {
            { QStringLiteral("ok"), false },
            { QStringLiteral("code"), nextCode },
        };
    });
    controller.init();

    ASSERT_NE(controller.transportController(), nullptr);
    controller.transportController()->initializeSession(QStringLiteral("iphone-usb-probe-test"),
                                                        JammerTransportController::PhoneKind::Iphone,
                                                        QStringLiteral("{}"),
                                                        QStringLiteral("macOS"),
                                                        /*autoStartSavedUsb*/ false);
    probedPorts.clear();

    // Selecting USB must immediately probe usbmuxd on port 49283 without any
    // prior call to startNativeUsbmuxLink().
    controller.transportController()->selectTransport(JammerTransportController::Transport::Usb);
    ASSERT_EQ(probedPorts.size(), 1u);
    EXPECT_EQ(probedPorts[0], MidiInputOutputController::DEFAULT_USBMUX_JAMMER_PORT);
    EXPECT_EQ(MidiInputOutputController::DEFAULT_USBMUX_JAMMER_PORT, 49283);
    EXPECT_TRUE(controller.isUsbmuxRetryScheduled());
    EXPECT_EQ(controller.transportController()->state(),
              JammerTransportController::State::USB_CableDetected_ActionRequired);
    EXPECT_EQ(controller.transportController()->diagnosticCode(),
              QStringLiteral("usbmux.jammer-not-listening"));
    EXPECT_FALSE(controller.transportController()->wifiSocketPermitted());

    // Periodic retry timer must invoke additional probes on port 49283.
    for (int attempt = 0; attempt < 40 && probedPorts.size() < 3; ++attempt) {
        QTest::qWait(15);
    }
    EXPECT_GE(probedPorts.size(), 3u);
    for (quint16 port : probedPorts) {
        EXPECT_EQ(port, 49283);
    }

    // Switching away from USB stops the retry timer cleanly.
    controller.transportController()->selectTransport(JammerTransportController::Transport::Wifi);
    EXPECT_FALSE(controller.isUsbmuxRetryScheduled());
    const std::size_t probesAfterWifiSwitch = probedPorts.size();
    QTest::qWait(70);
    EXPECT_EQ(probedPorts.size(), probesAfterWifiSwitch);

    // Retry USB / Check again re-triggers probing on port 49283, and a
    // non-transient failure stops periodic retries instead of spinning.
    nextCode = QStringLiteral("usbmux.linux-iphone-not-supported-yet");
    controller.transportController()->retryUsb();
    EXPECT_EQ(probedPorts.size(), probesAfterWifiSwitch + 1);
    EXPECT_EQ(probedPorts.back(), 49283);
    EXPECT_FALSE(controller.isUsbmuxRetryScheduled());

    // Android USB-MIDI must coexist without invoking usbmuxd probing.
    controller.transportController()->initializeSession(QStringLiteral("android-usb-test"),
                                                        JammerTransportController::PhoneKind::Android,
                                                        QStringLiteral("{}"),
                                                        QStringLiteral("macOS"),
                                                        /*autoStartSavedUsb*/ false);
    const std::size_t probesBeforeAndroid = probedPorts.size();
    controller.transportController()->selectTransport(JammerTransportController::Transport::Usb);
    EXPECT_EQ(probedPorts.size(), probesBeforeAndroid);
    EXPECT_FALSE(controller.isUsbmuxRetryScheduled());
}

namespace {
class PlatformTestMidiConfiguration : public muse::midi::IMidiConfiguration
{
public:
    bool midiPortIsAvalaible() const override { return true; }
    bool useRemoteControl() const override { return false; }
    void setUseRemoteControl(bool) override {}
    muse::async::Channel<bool> useRemoteControlChanged() const override { return m_useRemoteControlChanged; }
    muse::midi::MidiDeviceID midiInputDeviceId() const override { return m_inputDeviceId; }
    void setMidiInputDeviceId(const muse::midi::MidiDeviceID& id) override
    {
        m_inputDeviceId = id;
        m_inputDeviceIdChanged.notify();
    }

    muse::async::Notification midiInputDeviceIdChanged() const override { return m_inputDeviceIdChanged; }
    muse::midi::MidiDeviceID midiOutputDeviceId() const override { return m_outputDeviceId; }
    void setMidiOutputDeviceId(const muse::midi::MidiDeviceID& id) override
    {
        m_outputDeviceId = id;
        m_outputDeviceIdChanged.notify();
    }

    muse::async::Notification midiOutputDeviceIdChanged() const override { return m_outputDeviceIdChanged; }
    bool useMIDI20Output() const override { return false; }
    void setUseMIDI20Output(bool) override {}
    muse::async::Channel<bool> useMIDI20OutputChanged() const override { return m_useMidi20Changed; }

    muse::midi::MidiDeviceID m_inputDeviceId;
    muse::midi::MidiDeviceID m_outputDeviceId = muse::midi::NONE_DEVICE_ID;
    muse::async::Channel<bool> m_useRemoteControlChanged;
    muse::async::Notification m_inputDeviceIdChanged;
    muse::async::Notification m_outputDeviceIdChanged;
    muse::async::Channel<bool> m_useMidi20Changed;
};

class PlatformTestMidiInPort : public muse::midi::IMidiInPort
{
public:
    explicit PlatformTestMidiInPort(muse::midi::MidiDeviceList devices = {})
        : m_devices(std::move(devices))
    {
    }

    muse::midi::MidiDeviceList availableDevices() const override { return m_devices; }
    muse::async::Notification availableDevicesChanged() const override { return m_availableDevicesChanged; }

    muse::Ret connect(const muse::midi::MidiDeviceID& deviceID) override
    {
        m_deviceID = deviceID;
        m_connected = !deviceID.empty() && deviceID != muse::midi::NONE_DEVICE_ID;
        m_deviceChanged.notify();
        return muse::Ret(true);
    }

    void disconnect() override
    {
        m_connected = false;
        m_deviceID.clear();
    }

    bool isConnected() const override { return m_connected; }
    muse::midi::MidiDeviceID deviceID() const override { return m_deviceID; }
    muse::async::Notification deviceChanged() const override { return m_deviceChanged; }
    muse::async::Channel<muse::midi::tick_t, muse::midi::Event> eventReceived() const override { return m_eventReceived; }
    muse::async::Channel<muse::midi::tick_t, std::vector<uint8_t> > sysExReceived() const override { return m_sysExReceived; }

    void setDevicesAndNotify(muse::midi::MidiDeviceList devices)
    {
        m_devices = std::move(devices);
        bool connectedStillPresent = false;
        for (const auto& device : m_devices) {
            if (device.id == m_deviceID) {
                connectedStillPresent = true;
                break;
            }
        }
        if (!connectedStillPresent && m_connected) {
            disconnect();
        }
        m_availableDevicesChanged.notify();
    }

private:
    muse::midi::MidiDeviceList m_devices;
    muse::midi::MidiDeviceID m_deviceID;
    bool m_connected = false;
    muse::async::Notification m_availableDevicesChanged;
    muse::async::Notification m_deviceChanged;
    muse::async::Channel<muse::midi::tick_t, muse::midi::Event> m_eventReceived;
    muse::async::Channel<muse::midi::tick_t, std::vector<uint8_t> > m_sysExReceived;
};

struct ScopedPlatformTestMidiEnv {
    ScopedPlatformTestMidiEnv(muse::midi::MidiDeviceList initialIn, muse::midi::MidiDeviceList initialOut)
        : config(std::make_shared<PlatformTestMidiConfiguration>())
        , inPort(std::make_shared<PlatformTestMidiInPort>(std::move(initialIn)))
        , outPort(std::make_shared<SpyMidiOutPort>(std::move(initialOut)))
    {
        muse::modularity::globalIoc()->registerExport<muse::midi::IMidiConfiguration>("jammer_platform_test_cfg", config);
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->registerExport<muse::midi::IMidiInPort>("jammer_platform_test_in", inPort);
        muse::modularity::ioc(muse::modularity::globalCtx())
        ->registerExport<muse::midi::IMidiOutPort>("jammer_platform_test_out", outPort);
    }

    ~ScopedPlatformTestMidiEnv()
    {
        muse::modularity::ioc(muse::modularity::globalCtx())->unregister<muse::midi::IMidiOutPort>("jammer_platform_test_out");
        muse::modularity::ioc(muse::modularity::globalCtx())->unregister<muse::midi::IMidiInPort>("jammer_platform_test_in");
        muse::modularity::globalIoc()->unregister<muse::midi::IMidiConfiguration>("jammer_platform_test_cfg");
    }

    std::shared_ptr<PlatformTestMidiConfiguration> config;
    std::shared_ptr<PlatformTestMidiInPort> inPort;
    std::shared_ptr<SpyMidiOutPort> outPort;
};
}

TEST(JammerTransportControllerTests, DetectsAndroidUsbMidiAcrossPlatformsAndNeverShowsAppleDevicesForAndroid)
{
    using namespace muse::midi;

    // Platform detection recognizes Android USB-MIDI ports on Windows ("MIDI function"),
    // Linux ("SAMSUNG_Android"), and macOS ("Android USB Peripheral Port"), while keeping
    // non-Android hardware MIDI keyboards and empty setups on iPhone/usbmuxd.
    EXPECT_TRUE(MidiInputOutputController::isAndroidUsbMidiPortName("MIDI function"));
    EXPECT_TRUE(MidiInputOutputController::isAndroidUsbMidiPortName("SAMSUNG_Android"));
    EXPECT_TRUE(MidiInputOutputController::isAndroidUsbMidiPortName("Android USB Peripheral Port"));
    EXPECT_FALSE(MidiInputOutputController::isAndroidUsbMidiPortName("Keystation 49"));
    EXPECT_FALSE(MidiInputOutputController::isAndroidUsbMidiPortName("MIDI Through"));

    const MidiDeviceList winAndroid { { NONE_DEVICE_ID, "No device" }, { "0:1:103", "MIDI function" } };
    const MidiDeviceList keyboardOnly { { NONE_DEVICE_ID, "No device" }, { "0:1:200", "Keystation 49" } };
    EXPECT_EQ(MidiInputOutputController::detectConnectedPhoneKind(winAndroid, "0:1:103"),
              JammerTransportController::PhoneKind::Android);
    EXPECT_EQ(MidiInputOutputController::detectConnectedPhoneKind(keyboardOnly, "0:1:200"),
              JammerTransportController::PhoneKind::Iphone);

    // End-to-end: Android USB-MIDI device connected at startup on Windows must never
    // probe usbmuxd or surface Apple Devices copy.
    ScopedJammerSettingsGuard settingsGuard;
    {
        QSettings settings;
        settings.setValue(QStringLiteral("jammer/transportPreferences"),
                          QStringLiteral("{\"last_selected\":{\"default\":\"Usb\"}}"));
        settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), false);

        ScopedPlatformTestMidiEnv env(winAndroid, { { NONE_DEVICE_ID, "No device" }, { "1:1:102", "MIDI function" } });
        MidiInputOutputController controller(muse::modularity::globalCtx());
        int usbmuxProbeCount = 0;
        controller.setUsbmuxProbeForTest([&usbmuxProbeCount](quint16) {
            ++usbmuxProbeCount;
            return QJsonObject {
                { QStringLiteral("ok"), false },
                { QStringLiteral("code"), QStringLiteral("usbmux.windows-apple-devices-missing") },
            };
        });
        controller.init();

        ASSERT_NE(controller.transportController(), nullptr);
        EXPECT_EQ(controller.transportController()->phoneKind(), JammerTransportController::PhoneKind::Android);
        EXPECT_EQ(usbmuxProbeCount, 0);
        EXPECT_NE(controller.transportController()->diagnosticCode(),
                  QStringLiteral("usbmux.windows-apple-devices-missing"));
        EXPECT_FALSE(controller.transportController()->diagnosticMessage().contains(QStringLiteral("Apple Devices")));
        EXPECT_NE(controller.transportController()->remediationKind(),
                  JammerTransportController::RemediationKind::OpenMicrosoftStore);
    }

    // End-to-end: If Score started without an Android phone on Windows (showing Apple Devices
    // for iPhone), plugging in an Android USB-MIDI phone immediately switches to Android
    // and clears the Apple Devices prompt.
    {
        QSettings settings;
        settings.setValue(QStringLiteral("jammer/transportPreferences"), QStringLiteral("{}"));
        settings.setValue(QStringLiteral("jammer/explicitlyDisconnected"), true);

        ScopedPlatformTestMidiEnv env({ { NONE_DEVICE_ID, "No device" } }, { { NONE_DEVICE_ID, "No device" } });
        MidiInputOutputController controller(muse::modularity::globalCtx());
        int usbmuxProbeCount = 0;
        controller.setUsbmuxProbeForTest([&usbmuxProbeCount](quint16) {
            ++usbmuxProbeCount;
            return QJsonObject {
                { QStringLiteral("ok"), false },
                { QStringLiteral("code"), QStringLiteral("usbmux.windows-apple-devices-missing") },
            };
        });
        controller.init();

        controller.transportController()->initializeSession(QStringLiteral("win-hotplug-test"),
                                                            JammerTransportController::PhoneKind::Iphone,
                                                            QStringLiteral("{}"),
                                                            QStringLiteral("Windows"),
                                                            /*autoStartSavedUsb*/ false);
        controller.transportController()->selectTransport(JammerTransportController::Transport::Usb);
        EXPECT_EQ(usbmuxProbeCount, 1);
        EXPECT_EQ(controller.transportController()->diagnosticCode(),
                  QStringLiteral("usbmux.windows-apple-devices-missing"));
        EXPECT_EQ(controller.transportController()->remediationKind(),
                  JammerTransportController::RemediationKind::OpenMicrosoftStore);

        // Connect Android phone in USB-MIDI mode -> Apple Devices prompt clears immediately.
        env.inPort->setDevicesAndNotify(winAndroid);
        EXPECT_EQ(controller.transportController()->phoneKind(), JammerTransportController::PhoneKind::Android);
        EXPECT_EQ(controller.transportController()->diagnosticCode(),
                  QStringLiteral("transport.usb-selected-waiting"));
        EXPECT_FALSE(controller.transportController()->diagnosticMessage().contains(QStringLiteral("Apple Devices")));
        EXPECT_NE(controller.transportController()->remediationKind(),
                  JammerTransportController::RemediationKind::OpenMicrosoftStore);

        // Rechecking USB while Android is connected must not re-trigger Apple Devices.
        controller.transportController()->checkAgain();
        EXPECT_EQ(usbmuxProbeCount, 1);
        EXPECT_EQ(controller.transportController()->phoneKind(), JammerTransportController::PhoneKind::Android);
    }
}
