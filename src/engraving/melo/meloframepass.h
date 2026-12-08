// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <tuple>
#include "engraving/dom/stafftype.h"
#include <map>
#include <set>
#include <vector>

namespace mu::engraving {
class Score;
class StaffType;

// A layout or paint pass may move measures between systems, but the written
// notes and their section assignments stay fixed. Reuse only score-wide work.
// Nested calls get their own scope. No result survives into the next edit.
class MeloFramePass
{
public:
    explicit MeloFramePass(const Score* s)
        : score(s), previous(active) { active = this; }
    ~MeloFramePass() { active = previous; }
    MeloFramePass(const MeloFramePass&) = delete;
    MeloFramePass& operator=(const MeloFramePass&) = delete;

    static MeloFramePass* forScore(const Score* s) { return active && active->score == s ? active : nullptr; }

    // A reflow can change a system's boundaries during a pass.
    std::set<std::tuple<const StaffType*, std::size_t, const System*, muse::String> > systems;
    using TerrainKey = std::tuple<const StaffType*, double, double, double, double, muse::String>;
    std::map<TerrainKey, StaffType::MeloHeaderGeometry> terrain;
    std::map<std::size_t, std::vector<const StaffType*> > types;
    std::set<std::pair<std::size_t, const StaffType*> > whole;
    std::set<std::pair<std::size_t, const StaffType*> > sections;
private:
    const Score* score;
    MeloFramePass* previous;
    inline static thread_local MeloFramePass* active = nullptr;
};
}
