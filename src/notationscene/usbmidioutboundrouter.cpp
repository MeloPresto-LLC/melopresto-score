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

#include "usbmidioutboundrouter.h"

#include <algorithm>

#include "jammertransportcontroller.h"
#include "log.h"

using namespace mu::notation;

UsbMidiOutboundRouter::UsbMidiOutboundRouter(DedicatedPortFactory dedicatedPortFactory, NowFn nowFn)
    : m_dedicatedPortFactory(dedicatedPortFactory
                             ? std::move(dedicatedPortFactory)
                             : DedicatedPortFactory([](const muse::midi::IMidiOutPort& shared) {
                                 return shared.createDedicatedOutPort();
                             }))
    , m_nowFn(nowFn ? std::move(nowFn) : NowFn([]() { return Clock::now(); }))
{
    m_paceTimer.setSingleShot(true);
    m_paceTimer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_paceTimer, &QTimer::timeout, &m_paceTimer, [this]() {
        drainQueue(nullptr);
    });
}

UsbMidiOutboundRouter::~UsbMidiOutboundRouter()
{
    reset();
}

std::optional<muse::midi::MidiDevice> UsbMidiOutboundRouter::matchOutputDevice(
    const muse::midi::MidiDeviceID& inputDeviceId,
    const muse::midi::MidiDeviceList& inputDevices,
    const muse::midi::MidiDeviceList& outputDevices)
{
    if (inputDeviceId.empty() || inputDeviceId == muse::midi::NONE_DEVICE_ID) {
        return std::nullopt;
    }

    std::string inputName;
    for (const muse::midi::MidiDevice& device : inputDevices) {
        if (device.id == inputDeviceId) {
            inputName = device.name;
            break;
        }
    }

    if (inputName.empty()) {
        return std::nullopt;
    }

    for (const muse::midi::MidiDevice& device : outputDevices) {
        if (device.id.empty() || device.id == muse::midi::NONE_DEVICE_ID) {
            continue;
        }
        if (device.name == inputName) {
            return device;
        }
    }

    return std::nullopt;
}

UsbMidiOutboundRouter::RouteOutcome UsbMidiOutboundRouter::sendUmpReply(
    JammerTransportController& transport,
    const QByteArray& umpStream,
    const muse::midi::MidiDeviceID& inputDeviceId,
    const muse::midi::MidiDeviceList& inputDevices,
    muse::midi::IMidiOutPort* sharedOutPort)
{
    if (umpStream.isEmpty()) {
        return RouteOutcome::SentOrQueued;
    }

    if (!sharedOutPort) {
        LOGW() << "USB-MIDI output port is unavailable; dropping Jammer reply without Wi-Fi fallback.";
        return RouteOutcome::NoMatchingOutputDevice;
    }

    const std::optional<muse::midi::MidiDevice> matched = matchOutputDevice(
        inputDeviceId, inputDevices, sharedOutPort->availableDevices());
    if (!matched) {
        LOGW() << "No matching USB-MIDI output port for connected input device " << inputDeviceId
               << "; dropping Jammer reply without Wi-Fi fallback.";
        return RouteOutcome::NoMatchingOutputDevice;
    }

    RouteOutcome resolveFailure = RouteOutcome::SentOrQueued;
    muse::midi::IMidiOutPort* targetPort = resolveOutputPort(matched->id, sharedOutPort, &resolveFailure);
    if (!targetPort) {
        return resolveFailure;
    }

    QString encodeError;
    const QList<QByteArray> chunks = transport.encodeUsbMidiSysEx(QStringLiteral("UmpStream"), umpStream, &encodeError);
    if (chunks.isEmpty()) {
        LOGW() << "Failed to encode ScoreWire USB-MIDI reply: " << encodeError;
        return RouteOutcome::EncodeFailed;
    }

    if (m_pendingQueue.size() + static_cast<std::size_t>(chunks.size()) > MAX_PENDING_CHUNKS) {
        LOGW() << "USB-MIDI outbound SysEx queue is full (" << m_pendingQueue.size()
               << " pending); dropping Jammer reply to keep memory bounded.";
        return RouteOutcome::SendFailed;
    }

    m_activeSharedOutPort = sharedOutPort;
    for (const QByteArray& chunk : chunks) {
        if (chunk.isEmpty()) {
            continue;
        }
        const auto* begin = reinterpret_cast<const uint8_t*>(chunk.constData());
        m_pendingQueue.push_back(PendingSysEx {
            matched->id,
            std::vector<uint8_t>(begin, begin + chunk.size())
        });
    }

    bool immediateSendFailed = false;
    drainQueue(&immediateSendFailed);
    return immediateSendFailed ? RouteOutcome::SendFailed : RouteOutcome::SentOrQueued;
}

void UsbMidiOutboundRouter::handleOutputDevicesChanged(const muse::midi::MidiDeviceList& availableOutputDevices)
{
    auto deviceStillPresent = [&availableOutputDevices](const muse::midi::MidiDeviceID& deviceId) {
        for (const muse::midi::MidiDevice& device : availableOutputDevices) {
            if (device.id == deviceId && device.id != muse::midi::NONE_DEVICE_ID) {
                return true;
            }
        }
        return false;
    };

    if (m_dedicatedOutPort && m_dedicatedOutPort->isConnected()
        && !deviceStillPresent(m_dedicatedOutPort->deviceID())) {
        m_dedicatedOutPort->disconnect();
    }

    m_pendingQueue.erase(
        std::remove_if(m_pendingQueue.begin(), m_pendingQueue.end(),
                       [&deviceStillPresent](const PendingSysEx& item) {
            return !deviceStillPresent(item.targetDeviceId);
        }),
        m_pendingQueue.end());

    if (m_pendingQueue.empty()) {
        m_paceTimer.stop();
    }
}

bool UsbMidiOutboundRouter::sendGoodbye(JammerTransportController& transport)
{
    // A timer cannot flush after the application event loop exits. Only send on
    // the established route, between messages and outside the minimum gap.
    if (m_lastReplyDevice.empty() || !m_pendingQueue.empty()
        || m_nowFn() - m_lastSendTime < std::chrono::milliseconds(MIN_INTER_MESSAGE_GAP_MS)) {
        return false;
    }
    auto* port = m_dedicatedOutPort && m_dedicatedOutPort->isConnected()
                 ? m_dedicatedOutPort.get() : m_activeSharedOutPort;
    if (!port || !port->isConnected() || port->deviceID() != m_lastReplyDevice) {
        return false;
    }
    const auto frames = transport.encodeUsbMidiSysEx(QStringLiteral("Control"), QByteArrayLiteral("bye"));
    if (frames.size() != 1 || frames.first().isEmpty()) {
        return false;
    }
    const auto& frame = frames.first();
    const auto* begin = reinterpret_cast<const uint8_t*>(frame.constData());
    m_lastReplyDevice.clear();
    m_lastSendTime = m_nowFn();
    return static_cast<bool>(port->sendSysEx(std::vector<uint8_t>(begin, begin + frame.size())));
}

void UsbMidiOutboundRouter::reset()
{
    m_paceTimer.stop();
    m_pendingQueue.clear();
    m_activeSharedOutPort = nullptr;
    m_lastReplyDevice.clear();
    m_hasSentOnce = false;
    if (m_dedicatedOutPort) {
        if (m_dedicatedOutPort->isConnected()) {
            m_dedicatedOutPort->disconnect();
        }
        m_dedicatedOutPort.reset();
    }
}

muse::midi::IMidiOutPort* UsbMidiOutboundRouter::resolveOutputPort(const muse::midi::MidiDeviceID& targetDeviceId,
                                                                   muse::midi::IMidiOutPort* sharedOutPort,
                                                                   RouteOutcome* outFailure)
{
    if (!sharedOutPort) {
        if (outFailure) {
            *outFailure = RouteOutcome::NoMatchingOutputDevice;
        }
        return nullptr;
    }

    // Reuse the shared output port when it is already connected to the exact
    // matched Jammer destination (important on WinMM where opening the same
    // device twice can fail with MMSYSERR_ALLOCATED).
    if (sharedOutPort->isConnected() && sharedOutPort->deviceID() == targetDeviceId) {
        if (m_dedicatedOutPort && m_dedicatedOutPort->isConnected()) {
            m_dedicatedOutPort->disconnect();
        }
        return sharedOutPort;
    }

    // Otherwise prefer a dedicated output port so Jammer replies never disturb
    // playback output or cause FluidSynth to emit playback notes to the phone.
    if (!m_dedicatedOutPort && m_dedicatedPortFactory) {
        m_dedicatedOutPort = m_dedicatedPortFactory(*sharedOutPort);
    }

    if (m_dedicatedOutPort) {
        if (!m_dedicatedOutPort->isConnected() || m_dedicatedOutPort->deviceID() != targetDeviceId) {
            const muse::Ret ret = m_dedicatedOutPort->connect(targetDeviceId);
            if (!ret) {
                LOGW() << "Failed to connect dedicated USB-MIDI output port to deviceID "
                       << targetDeviceId << ": " << ret.toString();
                if (outFailure) {
                    *outFailure = RouteOutcome::OutputConnectFailed;
                }
                return nullptr;
            }
        }
        return m_dedicatedOutPort.get();
    }

    // Fallback when no dedicated port can be created: never hijack a shared
    // output port that is connected to an unrelated synth.
    if (sharedOutPort->isConnected() && sharedOutPort->deviceID() != targetDeviceId) {
        LOGW() << "Shared MIDI output port is connected to a different device ("
               << sharedOutPort->deviceID()
               << ") and no dedicated output port is available; dropping Jammer USB-MIDI reply.";
        if (outFailure) {
            *outFailure = RouteOutcome::SharedOutputBusyWithOtherDevice;
        }
        return nullptr;
    }

    const muse::Ret ret = sharedOutPort->connect(targetDeviceId);
    if (!ret) {
        LOGW() << "Failed to connect shared MIDI output port to Jammer deviceID "
               << targetDeviceId << ": " << ret.toString();
        if (outFailure) {
            *outFailure = RouteOutcome::OutputConnectFailed;
        }
        return nullptr;
    }

    return sharedOutPort;
}

void UsbMidiOutboundRouter::drainQueue(bool* outImmediateSendFailed)
{
    if (m_pendingQueue.empty()) {
        return;
    }

    const auto minGap = std::chrono::milliseconds(MIN_INTER_MESSAGE_GAP_MS);
    if (m_hasSentOnce) {
        const auto elapsed = m_nowFn() - m_lastSendTime;
        if (elapsed < minGap) {
            const auto remainingUs = std::chrono::duration_cast<std::chrono::microseconds>(minGap - elapsed).count();
            const int delayMs = std::max(1, static_cast<int>((remainingUs + 999) / 1000));
            if (!m_paceTimer.isActive()) {
                m_paceTimer.start(delayMs);
            }
            return;
        }
    }

    PendingSysEx item = std::move(m_pendingQueue.front());
    m_pendingQueue.pop_front();

    RouteOutcome resolveFailure = RouteOutcome::SentOrQueued;
    muse::midi::IMidiOutPort* targetPort = resolveOutputPort(item.targetDeviceId, m_activeSharedOutPort, &resolveFailure);
    if (!targetPort) {
        if (outImmediateSendFailed) {
            *outImmediateSendFailed = true;
        }
        if (!m_pendingQueue.empty() && !m_paceTimer.isActive()) {
            m_paceTimer.start(MIN_INTER_MESSAGE_GAP_MS);
        }
        return;
    }

    const muse::Ret ret = targetPort->sendSysEx(item.bytes);
    m_lastReplyDevice = ret ? item.targetDeviceId : muse::midi::MidiDeviceID();
    m_hasSentOnce = true;
    m_lastSendTime = m_nowFn();
    if (!ret) {
        LOGW() << "Failed to send USB-MIDI SysEx reply chunk (" << item.bytes.size()
               << " bytes) to deviceID " << item.targetDeviceId << ": " << ret.toString();
        if (outImmediateSendFailed) {
            *outImmediateSendFailed = true;
        }
    }

    if (!m_pendingQueue.empty()) {
        m_paceTimer.start(MIN_INTER_MESSAGE_GAP_MS);
    }
}
