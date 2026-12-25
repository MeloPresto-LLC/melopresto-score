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
#include <gtest/gtest.h>

#include "midi/internal/platform/win/winmidiinbuffer.h"

namespace {
struct TestHeader {
    char* lpData;
    unsigned int dwBufferLength;
    unsigned int dwFlags;
};

using Buffer = muse::midi::WinMidiInBuffer<TestHeader>;

TEST(WinMidiInBufferTests, RemovedDeviceCannotKeepNewInputQueued)
{
    Buffer removed;
    removed.header.dwFlags = 6; // MHDR_PREPARED | MHDR_INQUEUE after physical removal
    Buffer next;
    EXPECT_NE(removed.header.lpData, next.header.lpData);
    EXPECT_EQ(next.header.lpData, next.bytes.data());
    EXPECT_EQ(next.header.dwBufferLength, next.bytes.size());
    const auto prepare = [](TestHeader* h) { h->dwFlags |= 2; return 0u; };
    const auto queue = [](TestHeader* h) { return (h->dwFlags & 4) ? 65u : 0u; };
    int starts = 0;
    const auto start = [&]() { ++starts; return 0u; };
    EXPECT_EQ(removed.arm(prepare, queue, start), 65u);
    EXPECT_EQ(starts, 0);
    EXPECT_EQ(next.arm(prepare, queue, start), 0u);
    EXPECT_EQ(starts, 1);
    EXPECT_TRUE(next.prepared);
    EXPECT_EQ(removed.header.dwFlags, 6u);
}

TEST(WinMidiInBufferTests, StartupErrorsAreNotReportedAsConnections)
{
    Buffer failedPrepare;
    Buffer failedStart;
    const auto fail = [](TestHeader*) { return 6u; };
    const auto ok = [](TestHeader*) { return 0u; };
    const auto start = []() { return 5u; };
    EXPECT_EQ(failedPrepare.arm(fail, ok, start), 6u);
    EXPECT_FALSE(failedPrepare.prepared);
    EXPECT_EQ(failedStart.arm(ok, ok, start), 5u);
    EXPECT_TRUE(failedStart.prepared);
}
}
