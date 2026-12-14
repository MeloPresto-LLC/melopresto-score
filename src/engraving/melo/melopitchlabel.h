/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MuseScore Limited and others
 */
#ifndef MU_ENGRAVING_MELOPITCHLABEL_H
#define MU_ENGRAVING_MELOPITCHLABEL_H

#include <vector>

#include "draw/types/font.h"
#include "draw/types/geometry.h"
#include "types/string.h"
#include "engraving/types/symid.h"

#include "engraving/iengravingfont.h"

namespace muse::draw {
class Painter;
}

namespace mu::engraving {
enum class MeloScaleDotLabelMode : unsigned char;
}

namespace mu::engraving::melo {
struct LabeledDotStack;
struct StaffLabelText {
    muse::String left;
    muse::String right;
    bool pitchRight = false;
    double pitchOffset = 0.0;
    // If present, this label is drawn in its own lane inside the clef,
    // with pitchOffset measured from the right column to the pitch ink.
    muse::String separatePitch;
};

// Split at the collection's translated Re position. Compute this once per
// staff header so drawing, pitch placement and width measurement agree.
struct StaffLabelSides {
    StaffLabelSides(const muse::String& state, MeloScaleDotLabelMode mode);
    bool onLeft(int generator) const;

    MeloScaleDotLabelMode mode;
    int collectionRotation = 0;
};

// Compose label columns and place the tonic pitch opposite its name, or
// outside its own name when another visible label crowds that opposite lane.
StaffLabelText staffLabelText(const muse::String& state, const std::vector<LabeledDotStack>& stacks, const LabeledDotStack& row,
                              const StaffLabelSides& sides, int tonicGen, const muse::String& pitch, double unitsPerCent, double clearance,
                              const muse::draw::Font& font, const IEngravingFontPtr& engravingFont, double dotMag,
                              bool reservePitchLane = false);
SymId scaleDotSymbol(const muse::String& state, int generator);
RectF scaleDotInk(SymId symbol, double mag, const IEngravingFontPtr& font, PointF& origin);
bool scaleDotStackIntersects(const muse::String& state, const std::vector<int>& generators, double cents, double lower, double upper,
                             double unitsPerCent, const IEngravingFontPtr& font, double dotMag);

struct PitchLabelParts {
    muse::String beforeAccidental;
    muse::String afterAccidental;
    SymId accidental = SymId::noSym;
};

struct PitchLabelLayout {
    PitchLabelParts parts;
    muse::RectF bounds;
    muse::RectF inkBounds;
    double advance = 0.0;
    double accidentalX = 0.0;
    double accidentalY = 0.0;
    double afterX = 0.0;
    double accidentalMag = 0.0;
};

// Keep every label on its chosen side and align its ink to one fixed edge.
// Adjacent labels may overlap vertically; moving them outward would create
// extra columns and obscure the scale-dot pattern.
class StaffLabelColumn
{
public:
    explicit StaffLabelColumn(bool left)
        : m_left(left) {}
    muse::PointF place(const PitchLabelLayout& layout, double centroidY);
    double width() const;
private:
    bool m_left;
    double m_width = 0.0;
};

PitchLabelParts pitchLabelParts(const muse::String& text);
PitchLabelLayout pitchLabelLayout(const muse::String& text, const muse::draw::Font& textFont, const IEngravingFontPtr& engravingFont);
void drawPitchLabel(muse::draw::Painter* painter, const muse::PointF& baselineOrigin, const muse::draw::Font& textFont,
                    const IEngravingFontPtr& engravingFont, const PitchLabelLayout& layout);
}

#endif
