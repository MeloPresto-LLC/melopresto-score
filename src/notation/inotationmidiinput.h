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

#include <cstdint>
#include "async/channel.h"
#include "types/string.h"

#include "notationtypes.h"

namespace muse::midi {
struct Event;
}

namespace mu::notation {
struct NativeMidiNoteEvent {
    enum class Kind {
        NoteOn, NoteOff
    } kind = Kind::NoteOff;
    uint64_t generation = 0;
    uint16_t voice = 0;
    int nPer = 0;
    int nGen = 0;
};

class INotationMidiInput
{
public:
    virtual ~INotationMidiInput() = default;

    virtual void onMidiEventReceived(const muse::midi::Event& event) = 0;
    virtual muse::async::Channel<std::vector<const Note*> > notesReceived() const = 0;

    virtual void onRealtimeAdvance() = 0;
    virtual bool nativeStaffState(muse::String& state, muse::String& error) const = 0;
    virtual bool prepareNativeMidiInput(const muse::String& snapshotJson, uint64_t generation, muse::String& error) = 0;
    virtual bool onNativeMidiEvent(const NativeMidiNoteEvent& event, muse::String& error) = 0;
    virtual bool nativeMidiInputContextValid(muse::String& error) const = 0;
    virtual void resetNativeMidiInput(uint64_t generation) = 0;
};

using INotationMidiInputPtr = std::shared_ptr<INotationMidiInput>;
}
