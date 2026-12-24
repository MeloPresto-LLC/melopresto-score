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
#include <QTimer>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "midi/imidioutport.h"
#include "midi/miditypes.h"

namespace mu::notation {
class JammerTransportController;

/// Routes outbound ScoreWire USB-MIDI SysEx replies (e.g. MIDI-CI HELLO_ACK)
/// to the USB-MIDI output port matching the connected Jammer MIDI input port.
///
/// Key invariants:
/// - Matches the output endpoint strictly by device name (input and output
///   unique IDs differ on CoreMIDI, WinMM, and ALSA).
/// - Never hijacks the shared playback `IMidiOutPort` when it is connected to
///   an unrelated synth; prefers a dedicated `IMidiOutPort` instance unless
///   the shared output is already connected to the matched Jammer port.
/// - Spaces consecutive transmitted SysEx chunks/messages by at least
///   `MIN_INTER_MESSAGE_GAP_MS` (3 ms) without blocking the UI thread.
/// - Never falls back to Wi-Fi on routing or send failure.
class UsbMidiOutboundRouter
{
public:
    static constexpr int MIN_INTER_MESSAGE_GAP_MS = 3;
    static constexpr std::size_t MAX_PENDING_CHUNKS = 256;

    using Clock = std::chrono::steady_clock;
    using NowFn = std::function<Clock::time_point ()>;
    using DedicatedPortFactory = std::function<std::unique_ptr<muse::midi::IMidiOutPort>(const muse::midi::IMidiOutPort&)>;

    enum class RouteOutcome {
        SentOrQueued,
        NoMatchingOutputDevice,
        SharedOutputBusyWithOtherDevice,
        OutputConnectFailed,
        EncodeFailed,
        SendFailed
    };

    explicit UsbMidiOutboundRouter(DedicatedPortFactory dedicatedPortFactory = {}, NowFn nowFn = {});
    ~UsbMidiOutboundRouter();

    UsbMidiOutboundRouter(const UsbMidiOutboundRouter&) = delete;
    UsbMidiOutboundRouter& operator=(const UsbMidiOutboundRouter&) = delete;

    /// Finds the output device whose name matches the connected input device
    /// (`inputDeviceId` resolved in `inputDevices`). Ignores empty and
    /// `NONE_DEVICE_ID` entries.
    static std::optional<muse::midi::MidiDevice> matchOutputDevice(
        const muse::midi::MidiDeviceID& inputDeviceId,
        const muse::midi::MidiDeviceList& inputDevices,
        const muse::midi::MidiDeviceList& outputDevices);

    /// Encodes `umpStream` as a ScoreWire `UmpStream` SysEx message list and
    /// sends/queues the chunks on the matched USB-MIDI output port.
    RouteOutcome sendUmpReply(JammerTransportController& transport,
                              const QByteArray& umpStream,
                              const muse::midi::MidiDeviceID& inputDeviceId,
                              const muse::midi::MidiDeviceList& inputDevices,
                              muse::midi::IMidiOutPort* sharedOutPort);

    /// Disconnects the dedicated output port and drops queued chunks targeting
    /// any output device that is no longer present.
    void handleOutputDevicesChanged(const muse::midi::MidiDeviceList& availableOutputDevices);

    /// Best effort at clean teardown. Never acquire a new port or queue a late write.
    bool sendGoodbye(JammerTransportController& transport);

    /// Clears all pending outbound chunks, stops the pacing timer, and
    /// disconnects any dedicated output port.
    void reset();

    std::size_t pendingCount() const { return m_pendingQueue.size(); }

private:
    struct PendingSysEx {
        muse::midi::MidiDeviceID targetDeviceId;
        std::vector<uint8_t> bytes;
    };

    muse::midi::IMidiOutPort* resolveOutputPort(const muse::midi::MidiDeviceID& targetDeviceId,
                                                muse::midi::IMidiOutPort* sharedOutPort,
                                                RouteOutcome* outFailure);
    void drainQueue(bool* outImmediateSendFailed);

    DedicatedPortFactory m_dedicatedPortFactory;
    NowFn m_nowFn;
    std::unique_ptr<muse::midi::IMidiOutPort> m_dedicatedOutPort;
    muse::midi::IMidiOutPort* m_activeSharedOutPort = nullptr;
    std::deque<PendingSysEx> m_pendingQueue;
    QTimer m_paceTimer;
    muse::midi::MidiDeviceID m_lastReplyDevice;
    bool m_hasSentOnce = false;
    Clock::time_point m_lastSendTime {};
};
}
