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
#include "winmidiinport.h"
#include "winmidiinbuffer.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#ifdef ERROR
#undef ERROR
#endif

#include "midierrors.h"
#include "internal/sysexaccumulator.h"
#include "translation.h"
#include "defer.h"
#include "log.h"

namespace {
struct InputSession {
    std::mutex callbackMutex;
    muse::midi::WinMidiInPort* owner = nullptr;
    muse::midi::WinMidiInBuffer<MIDIHDR> input;
};
}

struct muse::midi::WinMidiInPort::Win {
    HMIDIIN midiIn = nullptr;
    int deviceID = -1;
    std::unique_ptr<InputSession> session;
    std::mutex sysExMutex;
    SysExAccumulator sysEx;
};

using namespace muse;
using namespace muse::midi;

namespace wmidi_prv {
static std::string errorString(MMRESULT ret)
{
    switch (ret) {
    case MMSYSERR_NOERROR: return "MMSYSERR_NOERROR";
    case MIDIERR_STILLPLAYING: return "MIDIERR_STILLPLAYING";
    case MIDIERR_UNPREPARED: return "MIDIERR_UNPREPARED";
    case MMSYSERR_NODRIVER: return "MMSYSERR_NODRIVER";
    case MIDIERR_NODEVICE: return "MIDIERR_NODEVICE";
    case MMSYSERR_ALLOCATED: return "MMSYSERR_ALLOCATED";
    case MMSYSERR_BADDEVICEID: return "MMSYSERR_BADDEVICEID";
    case MMSYSERR_INVALPARAM: return "MMSYSERR_INVALPARAM";
    case MMSYSERR_NOMEM: return "MMSYSERR_NOMEM";
    }

    return "UNKNOWN (" + std::to_string(ret) + ")";
}
}

void WinMidiInPort::init()
{
    m_win = std::make_shared<Win>();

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

void WinMidiInPort::deinit()
{
    if (isConnected()) {
        disconnect();
    }
}

MidiDeviceList WinMidiInPort::availableDevices() const
{
    std::lock_guard lock(m_devicesMutex);
    MidiDeviceList ret;

    ret.push_back({ NONE_DEVICE_ID, muse::trc("midi", "No device") });

    unsigned int numDevs = midiInGetNumDevs();
    if (numDevs == 0) {
        return ret;
    }

    for (unsigned int i = 0; i < numDevs; i++) {
        MIDIINCAPSW devCaps;
        midiInGetDevCapsW(i, &devCaps, sizeof(MIDIINCAPSW));

        std::wstring wstr(devCaps.szPname);
        std::string str(wstr.begin(), wstr.end());

        MidiDevice dev;
        dev.id = makeUniqueDeviceId(i, devCaps.wMid, devCaps.wPid);
        dev.name = str;

        ret.push_back(std::move(dev));
    }

    return ret;
}

async::Notification WinMidiInPort::availableDevicesChanged() const
{
    return m_availableDevicesChanged;
}

static void CALLBACK process(HMIDIIN hMidiIn, UINT wMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR dwParam2)
{
    if (wMsg == MIM_OPEN || wMsg == MIM_CLOSE) {
        return;
    }
    auto* session = reinterpret_cast<InputSession*>(dwInstance);
    std::lock_guard lock(session->callbackMutex);
    WinMidiInPort* self = session->owner;
    if (!self) {
        return;
    }

    switch (wMsg) {
    case MIM_DATA:
        self->doProcess(static_cast<uint32_t>(dwParam1), static_cast<tick_t>(dwParam2));
        break;
    case MIM_LONGDATA: {
        MIDIHDR* hdr = reinterpret_cast<MIDIHDR*>(dwParam1);
        if (hdr->dwBytesRecorded > 0) {
            uint8_t* data = reinterpret_cast<uint8_t*>(hdr->lpData);
            self->doProcessLongData(data, hdr->dwBytesRecorded, static_cast<tick_t>(dwParam2));
            midiInAddBuffer(hMidiIn, hdr, sizeof(MIDIHDR));
        }
    } break;
    default:
        NOT_IMPLEMENTED << wMsg;
    }
}

void WinMidiInPort::doProcess(uint32_t message, tick_t tick)
{
    auto e = Event::fromMidi10Package(message).toMIDI20();
    if (e) {
        m_eventReceived.send(tick, e);
    }
}

void WinMidiInPort::doProcessLongData(uint8_t* data, size_t size, tick_t tick)
{
    std::vector<std::vector<uint8_t> > completed;
    {
        std::lock_guard lock(m_win->sysExMutex);
        completed = m_win->sysEx.pushMidi10Bytes(data, size);
    }
    for (const auto& msg : completed) {
        m_sysExReceived.send(tick, msg);
    }

    std::vector<Event> events = Event::fromMidi10SysExBytes(data, size);
    for (const Event& e : events) {
        m_eventReceived.send(tick, e);
    }
}

Ret WinMidiInPort::connect(const MidiDeviceID& deviceID)
{
    DEFER {
        m_deviceChanged.notify();
    };

    if (isConnected()) {
        disconnect();
    }

    Ret ret = muse::make_ok();

    if (!deviceID.empty() && deviceID != NONE_DEVICE_ID) {
        std::vector<int> deviceParams = splitDeviceId(deviceID);
        IF_ASSERT_FAILED(deviceParams.size() == 3) {
            return make_ret(Err::MidiInvalidDeviceID, "invalid device id: " + deviceID);
        }

        m_win->deviceID = deviceParams.at(0);
        m_win->session = std::make_unique<InputSession>();
        m_win->session->owner = this;
        MMRESULT openRes = midiInOpen(&m_win->midiIn, m_win->deviceID,
                                      reinterpret_cast<DWORD_PTR>(&process),
                                      reinterpret_cast<DWORD_PTR>(m_win->session.get()),
                                      CALLBACK_FUNCTION | MIDI_IO_STATUS);

        if (openRes != MMSYSERR_NOERROR) {
            m_win->session.reset();
            m_win->midiIn = nullptr;
            m_win->deviceID = -1;
            return make_ret(Err::MidiFailedConnect, "failed open port, error: " + wmidi_prv::errorString(openRes));
        }

        m_deviceID = deviceID;
        ret = run();
        if (!ret) {
            disconnect();
        }
    } else {
        m_deviceID = deviceID;
    }

    if (ret) {
        LOGI() << "Connected to " << m_deviceID;
    }

    return ret;
}

void WinMidiInPort::disconnect()
{
    if (!isConnected()) {
        return;
    }

    // Suppress late data and prevent reset callbacks from requeueing the
    // buffer. Never hold the callback lock across stop/reset/close.
    auto session = std::move(m_win->session);
    {
        std::lock_guard lock(session->callbackMutex);
        session->owner = nullptr;
    }
    stop();
    midiInReset(m_win->midiIn);
    if (session->input.prepared) {
        midiInUnprepareHeader(m_win->midiIn, &session->input.header, sizeof(MIDIHDR));
    }

    const MMRESULT closeResult = midiInClose(m_win->midiIn);
    if (closeResult != MMSYSERR_NOERROR) {
        // The removed driver may still own both the callback context and
        // the queued storage. Do not free or reuse either on the next open.
        LOGW() << "Retaining detached MIDI input after close failed: " << wmidi_prv::errorString(closeResult);
        session.release();
    }

    {
        std::lock_guard lock(m_win->sysExMutex);
        m_win->sysEx.reset();
    }

    LOGI() << "Disconnected from " << m_deviceID;

    m_win->midiIn = nullptr;
    m_win->deviceID = -1;

    m_deviceID.clear();
}

bool WinMidiInPort::isConnected() const
{
    return m_win && m_win->midiIn != nullptr && !m_deviceID.empty() && m_deviceID != NONE_DEVICE_ID;
}

MidiDeviceID WinMidiInPort::deviceID() const
{
    return m_deviceID;
}

async::Notification WinMidiInPort::deviceChanged() const
{
    return m_deviceChanged;
}

async::Channel<tick_t, Event> WinMidiInPort::eventReceived() const
{
    return m_eventReceived;
}

async::Channel<tick_t, std::vector<uint8_t> > WinMidiInPort::sysExReceived() const
{
    return m_sysExReceived;
}

Ret WinMidiInPort::run()
{
    if (!isConnected()) {
        return make_ret(Err::MidiNotConnected);
    }

    if (m_running) {
        LOGW() << "Already started: " << m_deviceID;
        return true;
    }

    const HMIDIIN handle = m_win->midiIn;
    const MMRESULT result = m_win->session->input.arm(
        [handle](MIDIHDR* h) { return midiInPrepareHeader(handle, h, sizeof(MIDIHDR)); },
        [handle](MIDIHDR* h) { return midiInAddBuffer(handle, h, sizeof(MIDIHDR)); },
        [handle]() { return midiInStart(handle); });
    if (result != MMSYSERR_NOERROR) {
        return make_ret(Err::MidiFailedConnect, "failed to start MIDI input: " + wmidi_prv::errorString(result));
    }

    m_running = true;

    return Ret(true);
}

void WinMidiInPort::stop()
{
    if (!isConnected()) {
        return;
    }

    if (!m_running) {
        LOGW() << "Already stopped: " << m_deviceID;
        return;
    }

    midiInStop(m_win->midiIn);
    m_running = false;
}
