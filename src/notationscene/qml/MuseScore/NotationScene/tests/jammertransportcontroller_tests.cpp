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
#include <QSignalSpy>

#include "engraving/melo/melo_score_usb.h"
#include "notationscene/jammertransportcontroller.h"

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
