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

#pragma once

#include "async/asyncable.h"
#include "actions/actionable.h"
#include "actions/iactionsdispatcher.h"
#include "context/iglobalcontext.h"
#include "midi/imidiconfiguration.h"
#include "midi/imidiinport.h"
#include "midi/imidioutport.h"
#include "midiremote/imidiremote.h"
#include "modularity/ioc.h"
#include "notation/inotationconfiguration.h"
#include "notation/inotationmidiinput.h"
#include "imidiinputoutputcontroller.h"
#include "jammertransportcontroller.h"
#include "usbmidioutboundrouter.h"
#include <QDialog>
#include <QHostAddress>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mu::notation {
class MidiInputOutputController : public IMidiInputOutputController, public muse::async::Asyncable, public muse::Contextable,
    public muse::actions::Actionable
{
    muse::GlobalInject<INotationConfiguration> configuration;
    muse::GlobalInject<muse::midi::IMidiConfiguration> midiConfiguration;
    muse::ContextInject<muse::midi::IMidiInPort> midiInPort = { this };
    muse::ContextInject<muse::midi::IMidiOutPort> midiOutPort = { this };
    muse::ContextInject<muse::midiremote::IMidiRemote> midiRemote  = { this };
    muse::ContextInject<muse::actions::IActionsDispatcher> dispatcher = { this };
    muse::ContextInject<context::IGlobalContext> globalContext = { this };

public:

    static constexpr quint16 DEFAULT_USBMUX_JAMMER_PORT = 49283;
    static constexpr int USBMUX_RETRY_INTERVAL_MS = 1500;

    using UsbmuxProbeFn = std::function<QJsonObject(quint16 jammerPort)>;

    MidiInputOutputController(const muse::modularity::ContextPtr& iocCtx)
        : muse::Contextable(iocCtx)
    {
    }
    ~MidiInputOutputController() override;

    void init();

    // Recognizes class-compliant Android USB-MIDI ports across macOS, Linux, and Windows.
    static bool isAndroidUsbMidiPortName(const std::string& deviceName);

    // A virtual loopback can precede the phone in the ALSA enumeration.
    static muse::midi::MidiDeviceID automaticAndroidInput(const muse::midi::MidiDeviceList& devices,
                                                        const muse::midi::MidiDeviceID& current);

    // Selects the USB phone platform from the connected MIDI input ports.
    static JammerTransportController::PhoneKind detectConnectedPhoneKind(
        const muse::midi::MidiDeviceList& devices, const muse::midi::MidiDeviceID& currentDeviceId,
        const muse::midi::MidiDeviceID& preferredDeviceId = {});

    /// Opt-in only: nothing listens for Jammer until
    /// this is explicitly turned on, and it is off by default. Safe to call
    /// repeatedly with the same value.
    void setNativeLinkEnabled(bool enabled);
    bool nativeLinkEnabled() const { return m_nativeLinkEnabled; }

    /// Controller / ViewModel exposing the 5-state transport machine, active
    /// transport, structured diagnostics, and explicit USB | Wi-Fi actions.
    JammerTransportController* transportController() const { return m_transportController.get(); }

    // IMidiInputOutputController
    JammerTransportController* jammerTransportController() const override { return m_transportController.get(); }
    muse::async::Notification jammerLinkPopoverRequested() const override { return m_jammerLinkPopoverRequested; }

    /// Starts the usbmuxd tunnel path for an iPhone listening on `jammerPort`
    /// while USB is selected. Never opens a Wi-Fi socket.
    bool startNativeUsbmuxLink(quint16 jammerPort = DEFAULT_USBMUX_JAMMER_PORT);

    // Test seams for deterministic usbmuxd probe and retry verification.
    void setUsbmuxProbeForTest(UsbmuxProbeFn probeFn) { m_usbmuxProbeFn = std::move(probeFn); }
    void setUsbmuxRetryIntervalForTest(int intervalMs) { m_usbmuxRetryIntervalMs = intervalMs; }
    bool isUsbmuxRetryScheduled() const { return m_usbmuxRetryTimer.isActive(); }

    static muse::midi::MidiDeviceID findDeviceIdByName(const muse::midi::MidiDeviceList& devices, const std::string& deviceName);
    static std::optional<muse::midi::MidiDeviceID> selectConnectionDeviceId(
        const muse::midi::MidiDeviceID& preferredDeviceId, const muse::midi::MidiDeviceID& currentDeviceId,
        const muse::midi::MidiDeviceList& availableDevices);

private:
    enum class ActiveUsbKind {
        None,
        Usbmux,
        UsbMidi
    };

    void checkInputConnection();
    void checkOutputConnection();

    void checkConnection(const muse::midi::MidiDeviceID& preferredDeviceId, const muse::midi::MidiDeviceID& currentDeviceId,
                         const muse::midi::MidiDeviceList& availableDevices, const std::function<muse::Ret(
                                                                                                     const
                                                                                                     muse
                                                                                                     ::
                                                                                                     midi
                                                                                                     ::
                                                                                                     MidiDeviceID
                                                                                                     &)>
                         &
                         connectCallback);

    void onMidiEventReceived(const muse::midi::tick_t tick, const muse::midi::Event& event);
    void onMidiSysExReceived(const muse::midi::tick_t tick, const std::vector<uint8_t>& sysex);

    void startNativeLink();
    void startNativeUsbLink();
    static bool shouldRetryUsbmuxProbeCode(const QString& code);
    void scheduleUsbmuxRetry();
    void stopUsbmuxRetryTimer();
    void updateDetectedPhoneKind();
    void pollPrivateNativeLink();
    void nativeLinkTick();
    void closeNativeSessionOnly();
    void resetNativeLink(const QString& reason, bool notify = true);
    void handleStaffConfirmationFailure(const QString& reason, bool notify = true);
    void ensureNativeContextTimerRunning();
    JammerTransportController::Transport activeNativeTransport() const;
    bool ensureNativeSession();
    JammerTransportController::NativeHandshakePhase deliverNativeUmp(const QByteArray& bytes);
    bool deliverNativeSnapshot(const QByteArray& snapshotJson);
    void sendNativeUmp(const QByteArray& bytes);
    void nativeLinkError(const QString& message);
    bool readCurrentStaffTuning(double& generatorCents, double& periodCents, double& referenceFrequencyHz, QString& errorMessage);

    std::unique_ptr<JammerTransportController> m_transportController;
    std::unique_ptr<UsbMidiOutboundRouter> m_usbMidiOutboundRouter;
    muse::async::Notification m_jammerLinkPopoverRequested;
    QTimer m_nativeTimer;
    QTimer m_usbmuxRetryTimer;
    UsbmuxProbeFn m_usbmuxProbeFn;
    quint64 m_nativeGeneration = 0;
    quint64 m_nativeHandle = 0;
    quint64 m_nativeTransportHandle = 0;
    INotationMidiInputPtr m_nativeNotationInput;
    QPointer<QDialog> m_nativePairingDialog;
    muse::midi::MidiDeviceID m_usbMidiSource;
    std::string m_lastUsbMidiPortName;
    ActiveUsbKind m_activeUsbKind = ActiveUsbKind::None;
    quint16 m_usbmuxJammerPort = DEFAULT_USBMUX_JAMMER_PORT;
    int m_usbmuxRetryIntervalMs = USBMUX_RETRY_INTERVAL_MS;
    bool m_nativeLinkEnabled = false;
    bool m_usbListenerActive = false;
    bool m_nativeStaffConfirmed = false;
    bool m_nativePaired = false;
    bool m_nativeSignalsConnected = false;
    bool m_usbmuxRetrySignalsConnected = false;
};
}
