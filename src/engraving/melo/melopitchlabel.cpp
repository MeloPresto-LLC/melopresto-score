/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MuseScore Limited and others
 */
#include "melopitchlabel.h"
#include "melobridge.h"
#include "engraving/dom/stafftype.h"

#include <algorithm>

#include "draw/fontmetrics.h"
#include "draw/painter.h"

#include "serialization/json.h"
#include "style/styledef.h"

using namespace muse;
using namespace muse::draw;

namespace mu::engraving::melo {
static const std::pair<String, SymId> ACCIDENTALS[] = {
    { u"\U0001D12B", SymId::accidentalDoubleFlat },
    { u"\U0001D12A", SymId::accidentalDoubleSharp },
    { u"\u266D", SymId::accidentalFlat },
    { u"\u266F", SymId::accidentalSharp },
};

PitchLabelParts pitchLabelParts(const String& text)
{
    PitchLabelParts parts { text, String(), SymId::noSym };
    for (const auto& [symbol, symId] : ACCIDENTALS) {
        const size_t pos = text.indexOf(symbol);
        if (pos == muse::nidx) {
            continue;
        }
        parts.beforeAccidental = text.left(pos);
        parts.afterAccidental = text.mid(pos + symbol.size());
        parts.accidental = symId;
        break;
    }
    return parts;
}

PitchLabelLayout pitchLabelLayout(const String& text, const Font& textFont,
                                  const IEngravingFontPtr& engravingFont)
{
    PitchLabelLayout layout;
    layout.parts = pitchLabelParts(text);
    FontMetrics fm(textFont);
    if (layout.parts.accidental == SymId::noSym || !engravingFont) {
        layout.bounds = fm.boundingRect(text);
        layout.inkBounds = fm.tightBoundingRect(text);
        layout.advance = fm.horizontalAdvance(text);
        return layout;
    }

    layout.accidentalMag = textFont.pointSizeF() / StyleDef::DEFAULT_SMUFL_POINT_SIZE();
    const RectF accidentalInk = engravingFont->bbox(layout.parts.accidental, layout.accidentalMag);
    const double beforeAdvance = fm.horizontalAdvance(layout.parts.beforeAccidental);
    layout.accidentalX = std::max(beforeAdvance, fm.boundingRect(layout.parts.beforeAccidental).right()) - accidentalInk.left();
    // Music glyphs are centered on a staff line; text uses a baseline.
    // Align the measured accidental ink with the pitch letter's ink.
    layout.accidentalY = fm.boundingRect(u"B").center().y() - accidentalInk.center().y();
    layout.afterX = layout.accidentalX + std::max(accidentalInk.right(),
                                                  engravingFont->advance(layout.parts.accidental, layout.accidentalMag));
    layout.advance = layout.afterX + fm.horizontalAdvance(layout.parts.afterAccidental);

    layout.bounds = fm.boundingRect(layout.parts.beforeAccidental);
    layout.bounds.unite(accidentalInk.translated(PointF(layout.accidentalX, layout.accidentalY)));
    layout.bounds.unite(fm.boundingRect(layout.parts.afterAccidental).translated(PointF(layout.afterX, 0.0)));
    layout.inkBounds = fm.tightBoundingRect(layout.parts.beforeAccidental);
    layout.inkBounds.unite(accidentalInk.translated(PointF(layout.accidentalX, layout.accidentalY)));
    layout.inkBounds.unite(fm.tightBoundingRect(layout.parts.afterAccidental).translated(PointF(layout.afterX, 0.0)));
    return layout;
}

SymId scaleDotSymbol(const String& state, int generator)
{
    String token;
    if (noteheadToken(state, generator, token)) {
        if (token == u"triangle-vertex-up") {
            return SymId::noteheadTriangleUpBlack;
        }
        if (token == u"triangle-vertex-down") {
            return SymId::noteheadTriangleDownBlack;
        }
        if (token == u"square-vertex-up") {
            return SymId::noteheadDiamondBlack;
        }
        if (token == u"square-edge-up") {
            return SymId::noteheadSquareBlack;
        }
    }
    return SymId::noteheadHalf;
}

// Centre the ink on the note row, using the triangular glyph's centroid.
RectF scaleDotInk(SymId symbol, double mag, const IEngravingFontPtr& font, PointF& origin)
{
    const RectF bounds = font ? font->bbox(symbol, mag) : RectF();
    const double centroidDy = symbol == SymId::noteheadTriangleUpBlack ? bounds.height() / 6.0
                              : symbol == SymId::noteheadTriangleDownBlack ? -bounds.height() / 6.0 : 0.0;
    origin = PointF(-bounds.center().x(), -bounds.center().y() - centroidDy);
    return bounds.translated(origin);
}

bool scaleDotStackIntersects(const String& state, const std::vector<int>& generators, double cents,
                             double lower, double upper, double unitsPerCent, const IEngravingFontPtr& font, double dotMag)
{
    if (!font) {
        return false;
    }
    double top = 0.0, bottom = 0.0;
    for (int generator : generators) {
        const SymId symbol = scaleDotSymbol(state, generator);
        PointF origin;
        const RectF ink = scaleDotInk(symbol, dotMag, font, origin);
        top = std::min(top, ink.top());
        bottom = std::max(bottom, ink.bottom());
    }
    return bottom >= (cents - upper) * unitsPerCent - 1e-6
           && top <= (cents - lower) * unitsPerCent + 1e-6;
}

StaffLabelSides::StaffLabelSides(const String& state, MeloScaleDotLabelMode labelMode)
    : mode(labelMode)
{
    const auto request = JsonDocument::fromJson(state.toUtf8()).rootObject();
    collectionRotation = request.value("configuration").toObject().value("collection_rotation").toInt();
}

bool StaffLabelSides::onLeft(int generator) const
{
    return mode == MeloScaleDotLabelMode::Left || generator <= collectionRotation;
}

StaffLabelText staffLabelText(const muse::String& state, const std::vector<LabeledDotStack>& stacks, const LabeledDotStack& row,
                              const StaffLabelSides& sides, int tonicGen, const String& pitch,
                              double unitsPerCent, double clearance, const Font& font,
                              const IEngravingFontPtr& engravingFont, double dotMag)
{
    auto names = [&](const LabeledDotStack& stack, bool left) {
        String text;
        if (sides.mode != MeloScaleDotLabelMode::None) {
            for (const auto& member : stack.members) {
                if (sides.onLeft(member.nGen) == left) {
                    if (!text.isEmpty()) {
                        text += u" ";
                    }
                    text += member.label;
                }
            }
        }
        return text;
    };
    StaffLabelText result;
    result.left = names(row, true);
    result.right = names(row, false);
    if (pitch.isEmpty()) {
        return result;
    }
    const bool tonicLeft = sides.onLeft(tonicGen);
    result.pitchRight = tonicLeft;
    const auto pitchLayout = pitchLabelLayout(pitch, font, engravingFont);
    const RectF pitchInk = pitchLayout.inkBounds.translated(PointF(0.0, -pitchLayout.bounds.center().y()));
    // The near-unison exception belongs to a visual dot cluster. Ordinary
    // adjacent rows keep opposite-side pitches. Only near-coincident dots
    // require the tonic-side fallback.
    auto dotRange = [&](const LabeledDotStack& stack, bool oppositeOnly) {
        double top = 0.0, bottom = 0.0;
        for (const auto& member : stack.members) {
            if (oppositeOnly && sides.onLeft(member.nGen) == tonicLeft) {
                continue;
            }
            const SymId symbol = scaleDotSymbol(state, member.nGen);
            PointF origin;
            const RectF ink = scaleDotInk(symbol, dotMag, engravingFont, origin);
            top = std::min(top, ink.top());
            bottom = std::max(bottom, ink.bottom());
        }
        return std::make_pair(top, bottom);
    };
    const auto tonicDot = dotRange(row, false);
    for (const auto& other : stacks) {
        const String opposite = names(other, !tonicLeft);
        if (opposite.isEmpty()) {
            continue;
        }
        const double dy = -(other.cents - row.cents) * unitsPerCent;
        const auto otherDot = dotRange(other, true);
        // Near-coincident means a dot centre enters the other's ink, not
        // merely that two neighbouring noteheads approach at their edges.
        if ((dy < tonicDot.first || dy > tonicDot.second)
            && (0.0 < otherDot.first + dy || 0.0 > otherDot.second + dy)) {
            continue;
        }
        const auto otherLayout = pitchLabelLayout(opposite, font, engravingFont);
        const RectF ink = otherLayout.inkBounds.translated(PointF(0.0, dy - otherLayout.bounds.center().y()));
        if (pitchInk.top() < ink.bottom() + clearance && pitchInk.bottom() + clearance > ink.top()) {
            result.pitchRight = !tonicLeft;
            break;
        }
    }
    if (result.pitchRight) {
        if (!result.right.isEmpty()) {
            result.right += u" ";
        }
        result.right += pitch;
        // Measure the final shaped suffix: prefix advances can differ by
        // fractional font units because of kerning and subscript shaping.
        result.pitchOffset = pitchLabelLayout(result.right, font, engravingFont).inkBounds.right()
                             - pitchLayout.inkBounds.right();
    } else {
        result.left = result.left.isEmpty() ? pitch : pitch + u" " + result.left;
    }
    return result;
}

PointF StaffLabelColumn::place(const PitchLabelLayout& layout, double centroidY)
{
    m_width = std::max(m_width, layout.inkBounds.width());
    return PointF(m_left ? -layout.inkBounds.right() : -layout.inkBounds.left(),
                  centroidY - layout.bounds.center().y());
}

double StaffLabelColumn::width() const
{
    return m_width;
}

void drawPitchLabel(Painter* painter, const PointF& baselineOrigin, const Font& textFont,
                    const IEngravingFontPtr& engravingFont, const PitchLabelLayout& layout)
{
    if (layout.parts.accidental == SymId::noSym || !engravingFont) {
        painter->setFont(textFont);
        painter->drawText(baselineOrigin, layout.parts.beforeAccidental);
        return;
    }

    if (!layout.parts.beforeAccidental.isEmpty()) {
        painter->setFont(textFont);
        painter->drawText(baselineOrigin, layout.parts.beforeAccidental);
    }
    engravingFont->draw(layout.parts.accidental, painter, layout.accidentalMag,
                        baselineOrigin + PointF(layout.accidentalX, layout.accidentalY));
    if (!layout.parts.afterAccidental.isEmpty()) {
        painter->setFont(textFont);
        painter->drawText(baselineOrigin + PointF(layout.afterX, 0.0), layout.parts.afterAccidental);
    }
}
}
