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

#include "async/notification.h"
#include "modularity/imoduleinterface.h"

namespace mu::notation {
class JammerTransportController;

/// DI-exported facade over `MidiInputOutputController` (owner of the single
/// `JammerTransportController` instance) so QML-exposed models can reach the
/// real transport ViewModel without duplicating backend state.
class IMidiInputOutputController : MODULE_GLOBAL_INTERFACE
{
    INTERFACE_ID(IMidiInputOutputController)

public:
    virtual ~IMidiInputOutputController() = default;

    /// The single ViewModel instance exposing the 5-state transport machine.
    virtual JammerTransportController* jammerTransportController() const = 0;

    /// Notifies when Tools > MeloPresto Jammer link ("Pair MeloPresto Jammer")
    /// is chosen, so the Score top-bar pill can open its connection popover.
    /// One connection surface: the popover itself starts the transport once
    /// the user picks USB or Wi-Fi, so this never starts a transport by itself.
    virtual muse::async::Notification jammerLinkPopoverRequested() const = 0;
};
}
