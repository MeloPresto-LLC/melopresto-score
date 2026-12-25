/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore
 * Music Composition & Notation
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

#include <array>

namespace muse::midi {
// A WinMM header belongs to exactly one open handle. Even after reset, a
// removed device can leave MHDR_PREPARED | MHDR_INQUEUE set indefinitely.
template<typename Header>
struct WinMidiInBuffer {
    Header header {};
    std::array<char, 1024> bytes {};
    bool prepared = false;

    WinMidiInBuffer()
    {
        header.lpData = bytes.data();
        header.dwBufferLength = static_cast<unsigned int>(bytes.size());
    }

    WinMidiInBuffer(const WinMidiInBuffer&) = delete;
    WinMidiInBuffer& operator=(const WinMidiInBuffer&) = delete;

    template<typename Prepare, typename Queue, typename Start>
    unsigned int arm(Prepare prepare, Queue queue, Start start)
    {
        if (auto result = prepare(&header)) {
            return result;
        }
        prepared = true;
        if (auto result = queue(&header)) {
            return result;
        }
        return start();
    }
};
}
