/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-CLA-applies
 *
 * MuseScore
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MuseScore Limited and others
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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace muse::midi {
/// Accumulates raw MIDI 1.0 System Exclusive byte streams (WinMM, ALSA, legacy
/// CoreMIDI) and MIDI 2.0 UMP 64-bit SysEx7 packets (macOS 11+ CoreMIDI) into
/// complete F0..F7 messages. Bounded in memory so a runaway stream cannot grow
/// unboundedly.
class SysExAccumulator
{
public:
    static constexpr size_t MAX_SYSEX_BYTES = 4096;

    void reset()
    {
        m_midi10Active = false;
        m_midi10Buffer.clear();
        m_umpActive = false;
        m_umpBuffer.clear();
    }

    std::vector<std::vector<uint8_t> > pushMidi10Bytes(const uint8_t* data, size_t size)
    {
        std::vector<std::vector<uint8_t> > completed;
        if (!data || size == 0) {
            return completed;
        }

        for (size_t i = 0; i < size; ++i) {
            const uint8_t byte = data[i];
            if (byte >= 0xF8) {
                // System Real-Time messages may interleave without ending SysEx.
                continue;
            }
            if (byte == 0xF0) {
                m_midi10Buffer.clear();
                m_midi10Buffer.push_back(0xF0);
                m_midi10Active = true;
                continue;
            }
            if (!m_midi10Active) {
                continue;
            }
            if (byte == 0xF7) {
                m_midi10Buffer.push_back(0xF7);
                completed.push_back(std::move(m_midi10Buffer));
                m_midi10Buffer.clear();
                m_midi10Active = false;
                continue;
            }
            if (byte >= 0x80) {
                // Any non-realtime status byte aborts an unfinished SysEx message.
                m_midi10Buffer.clear();
                m_midi10Active = false;
                continue;
            }
            if (m_midi10Buffer.size() + 1 >= MAX_SYSEX_BYTES) {
                m_midi10Buffer.clear();
                m_midi10Active = false;
                continue;
            }
            m_midi10Buffer.push_back(byte);
        }

        return completed;
    }

    std::vector<std::vector<uint8_t> > pushUmpSysEx7(const uint32_t* words, size_t wordCount)
    {
        std::vector<std::vector<uint8_t> > completed;
        if (!words || wordCount < 2) {
            return completed;
        }

        const uint32_t w0 = words[0];
        const uint32_t w1 = words[1];
        if ((w0 >> 28) != 0x3u) {
            return completed;
        }

        const uint32_t status = (w0 >> 20) & 0x0Fu;
        const size_t numBytes = static_cast<size_t>((w0 >> 16) & 0x0Fu);
        if (numBytes > 6) {
            m_umpActive = false;
            m_umpBuffer.clear();
            return completed;
        }

        const uint8_t payload[6] = {
            static_cast<uint8_t>((w0 >> 8) & 0xFFu),
            static_cast<uint8_t>(w0 & 0xFFu),
            static_cast<uint8_t>((w1 >> 24) & 0xFFu),
            static_cast<uint8_t>((w1 >> 16) & 0xFFu),
            static_cast<uint8_t>((w1 >> 8) & 0xFFu),
            static_cast<uint8_t>(w1 & 0xFFu),
        };

        auto appendPayload = [this, &payload, numBytes]() -> bool {
            if (m_umpBuffer.size() + numBytes + 1 > MAX_SYSEX_BYTES) {
                m_umpActive = false;
                m_umpBuffer.clear();
                return false;
            }
            for (size_t i = 0; i < numBytes; ++i) {
                if (payload[i] > 0x7Fu) {
                    m_umpActive = false;
                    m_umpBuffer.clear();
                    return false;
                }
                m_umpBuffer.push_back(payload[i]);
            }
            return true;
        };

        switch (status) {
        case 0: // Complete in one packet
            m_umpBuffer.clear();
            m_umpActive = true;
            m_umpBuffer.push_back(0xF0);
            if (appendPayload()) {
                m_umpBuffer.push_back(0xF7);
                completed.push_back(std::move(m_umpBuffer));
            }
            m_umpBuffer.clear();
            m_umpActive = false;
            break;
        case 1: // Start
            m_umpBuffer.clear();
            m_umpActive = true;
            m_umpBuffer.push_back(0xF0);
            appendPayload();
            break;
        case 2: // Continue
            if (m_umpActive) {
                appendPayload();
            }
            break;
        case 3: // End
            if (m_umpActive && appendPayload()) {
                m_umpBuffer.push_back(0xF7);
                completed.push_back(std::move(m_umpBuffer));
                m_umpBuffer.clear();
                m_umpActive = false;
            }
            break;
        default:
            m_umpActive = false;
            m_umpBuffer.clear();
            break;
        }

        return completed;
    }

private:
    bool m_midi10Active = false;
    std::vector<uint8_t> m_midi10Buffer;
    bool m_umpActive = false;
    std::vector<uint8_t> m_umpBuffer;
};
}
