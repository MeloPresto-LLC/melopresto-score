/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-CLA-applies
 *
 * MuseScore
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
#include "winmidioutport.h"

#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#ifdef ERROR
#undef ERROR
#endif

#include "midierrors.h"
#include "global/translation.h"
#include "global/defer.h"
#include "log.h"

struct muse::midi::WinMidiOutPort::Win {
    HMIDIOUT midiOut = nullptr;
    int deviceID = -1;
    std::mutex sendMutex;
};

using namespace muse;
using namespace muse::midi;

static std::string errorString(MMRESULT ret)
{
    switch (ret) {
    case MMSYSERR_NOERROR: return "MMSYSERR_NOERROR";
    case MIDIERR_NODEVICE: return "MIDIERR_NODEVICE";
    case MIDIERR_UNPREPARED: return "MIDIERR_UNPREPARED";
    case MIDIERR_STILLPLAYING: return "MIDIERR_STILLPLAYING";
    case MIDIERR_NOTREADY: return "MIDIERR_NOTREADY";
    case MMSYSERR_ALLOCATED: return "MMSYSERR_ALLOCATED";
    case MMSYSERR_BADDEVICEID: return "MMSYSERR_BADDEVICEID";
    case MMSYSERR_INVALHANDLE: return "MMSYSERR_INVALHANDLE";
    case MMSYSERR_INVALPARAM: return "MMSYSERR_INVALPARAM";
    case MMSYSERR_NOMEM: return "MMSYSERR_NOMEM";
    }

    return "UNKNOWN (" + std::to_string(ret) + ")";
}

WinMidiOutPort::WinMidiOutPort()
    : m_win(std::make_shared<Win>())
{
}

WinMidiOutPort::~WinMidiOutPort()
{
    deinit();
}

void WinMidiOutPort::init()
{
    if (!m_win) {
        m_win = std::make_shared<Win>();
    }

    m_devicesListener.startWithCallback([this]() {
        return availableDevices();
    });

    m_devicesListener.devicesChanged().onNotify(this, [this]() {
        bool connectedDeviceRemoved = true;
        for (const MidiDevice& device: availableDevices()) {
            if (m_deviceID == device.id) {
                connectedDeviceRemoved = false;
            }
        }

        if (connectedDeviceRemoved) {
            disconnect();
        }

        m_availableDevicesChanged.notify();
    });
}

void WinMidiOutPort::deinit()
{
    if (isConnected()) {
        disconnect();
    }
}

MidiDeviceList WinMidiOutPort::availableDevices() const
{
    std::lock_guard lock(m_devicesMutex);
    MidiDeviceList ret;

    ret.push_back({ NONE_DEVICE_ID, muse::trc("midi", "No device") });

    int numDevs = midiOutGetNumDevs();
    if (numDevs == 0) {
        return ret;
    }

    for (int i = 0; i < numDevs; i++) {
        MIDIOUTCAPSW devCaps;
        midiOutGetDevCapsW(i, &devCaps, sizeof(MIDIOUTCAPSW));

        if (devCaps.wTechnology == MOD_SWSYNTH) {
            continue;
        }

        std::wstring wstr(devCaps.szPname);
        std::string str(wstr.begin(), wstr.end());

        MidiDevice dev;
        dev.id = makeUniqueDeviceId(i, devCaps.wMid, devCaps.wPid);
        dev.name = str;

        ret.push_back(std::move(dev));
    }

    return ret;
}

async::Notification WinMidiOutPort::availableDevicesChanged() const
{
    return m_availableDevicesChanged;
}

Ret WinMidiOutPort::connect(const MidiDeviceID& deviceID)
{
    DEFER {
        m_deviceChanged.notify();
    };

    if (isConnected()) {
        disconnect();
    }

    if (!deviceID.empty() && deviceID != NONE_DEVICE_ID) {
        std::vector<int> deviceParams = splitDeviceId(deviceID);
        IF_ASSERT_FAILED(deviceParams.size() == 3) {
            return make_ret(Err::MidiInvalidDeviceID, "invalid device id: " + deviceID);
        }

        m_win->deviceID = deviceParams.at(0);
        MMRESULT ret = midiOutOpen(&m_win->midiOut, m_win->deviceID, 0, 0, CALLBACK_NULL);
        if (ret != MMSYSERR_NOERROR) {
            return make_ret(Err::MidiFailedConnect, "failed open port, error: " + errorString(ret));
        }
    }

    m_deviceID = deviceID;

    LOGD() << "Connected to " << m_deviceID;

    return muse::make_ok();
}

void WinMidiOutPort::disconnect()
{
    if (!isConnected()) {
        return;
    }

    std::lock_guard lock(m_win->sendMutex);
    if (!isConnected()) {
        return;
    }

    LOGD() << "Disconnected from " << m_deviceID;

    midiOutClose(m_win->midiOut);
    m_win->midiOut = nullptr;
    m_win->deviceID = -1;
    m_deviceID.clear();
}

bool WinMidiOutPort::isConnected() const
{
    return m_win && m_win->midiOut != nullptr && !m_deviceID.empty() && m_deviceID != NONE_DEVICE_ID;
}

MidiDeviceID WinMidiOutPort::deviceID() const
{
    return m_deviceID;
}

async::Notification WinMidiOutPort::deviceChanged() const
{
    return m_deviceChanged;
}

bool WinMidiOutPort::supportsMIDI20Output() const
{
    return false;
}

Ret WinMidiOutPort::sendEvent(const Event& e)
{
    if (!m_win) {
        return make_ret(Err::MidiNotConnected);
    }

    std::lock_guard lock(m_win->sendMutex);
    if (!isConnected()) {
        return make_ret(Err::MidiNotConnected);
    }

    auto events = e.toMIDI10();
    for (auto& event : events) {
        uint32_t msg = event.toMidi10Package();
        MMRESULT ret = midiOutShortMsg(m_win->midiOut, (DWORD)msg);
        if (ret != MMSYSERR_NOERROR) {
            return make_ret(Err::MidiFailedConnect, "failed send event, error: " + errorString(ret));
        }
    }

    return Ret(true);
}

Ret WinMidiOutPort::sendSysEx(const std::vector<uint8_t>& data)
{
    if (!m_win) {
        return make_ret(Err::MidiNotConnected);
    }

    if (data.empty()) {
        return make_ret(Err::MidiSendError, "failed send sysex: empty payload");
    }

    std::lock_guard lock(m_win->sendMutex);
    if (!isConnected()) {
        return make_ret(Err::MidiNotConnected);
    }

    struct SysExBuffer {
        MIDIHDR header {};
        std::vector<uint8_t> bytes;
    };

    auto sysex = std::make_unique<SysExBuffer>();
    sysex->bytes = data;
    sysex->header.lpData = reinterpret_cast<LPSTR>(sysex->bytes.data());
    sysex->header.dwBufferLength = static_cast<DWORD>(sysex->bytes.size());
    sysex->header.dwBytesRecorded = static_cast<DWORD>(sysex->bytes.size());
    sysex->header.dwFlags = 0;

    MMRESULT prepRes = midiOutPrepareHeader(m_win->midiOut, &sysex->header, sizeof(MIDIHDR));
    if (prepRes != MMSYSERR_NOERROR) {
        return make_ret(Err::MidiSendError, "failed prepare sysex header, error: " + errorString(prepRes));
    }

    MMRESULT sendRes = midiOutLongMsg(m_win->midiOut, &sysex->header, sizeof(MIDIHDR));
    if (sendRes != MMSYSERR_NOERROR) {
        midiOutUnprepareHeader(m_win->midiOut, &sysex->header, sizeof(MIDIHDR));
        return make_ret(Err::MidiSendError, "failed send sysex, error: " + errorString(sendRes));
    }

    auto isDone = [&sysex]() {
        return (static_cast<const volatile DWORD&>(sysex->header.dwFlags) & MHDR_DONE) != 0;
    };

    constexpr auto TIMEOUT = std::chrono::milliseconds(500);
    const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
    while (!isDone() && std::chrono::steady_clock::now() < deadline) {
        Sleep(1);
    }

    const bool completed = isDone();
    if (!completed) {
        midiOutReset(m_win->midiOut);
        const auto resetDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (!isDone() && std::chrono::steady_clock::now() < resetDeadline) {
            Sleep(1);
        }
    }

    MMRESULT unprepRes = midiOutUnprepareHeader(m_win->midiOut, &sysex->header, sizeof(MIDIHDR));
    if (unprepRes == MIDIERR_STILLPLAYING) {
        // The driver still references the header/buffer; avoid use-after-free.
        LOGE() << "midiOutUnprepareHeader returned MIDIERR_STILLPLAYING; retaining sysex buffer";
        sysex.release();
        return make_ret(Err::MidiSendError, "failed unprepare sysex header, error: " + errorString(unprepRes));
    }

    if (!completed) {
        return make_ret(Err::MidiSendError, "timed out waiting for sysex transmission to complete");
    }

    if (unprepRes != MMSYSERR_NOERROR) {
        return make_ret(Err::MidiSendError, "failed unprepare sysex header, error: " + errorString(unprepRes));
    }

    return Ret(true);
}

std::unique_ptr<IMidiOutPort> WinMidiOutPort::createDedicatedOutPort() const
{
    return std::make_unique<WinMidiOutPort>();
}
