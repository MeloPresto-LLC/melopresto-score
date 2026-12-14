/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MeloStaff Milestone 2 Phase 6 — the CLI round-trip checks of Milestones
 * 1–2, ported into the standard engraving_tests binary. Every musical
 * expectation below is a Kernel-pinned fact (the jims repo's contract
 * tests pin the same numbers); these tests prove the fork's bridge seam
 * delivers those facts unchanged, at three tunings, on the continuous
 * cents axis (owner ruling 2026-08-14: positions are cents, never
 * location counts).
 */

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <functional>

#include "engraving/dom/masterscore.h"
#include "engraving/editing/undo.h"
#include "engraving/editing/editdata.h"
#include "engraving/dom/measure.h"
#include "engraving/dom/measurenumber.h"
#include "engraving/dom/chord.h"
#include "engraving/dom/note.h"
#include "engraving/dom/stem.h"
#include "engraving/dom/segment.h"
#include "engraving/dom/shadownote.h"
#include "engraving/dom/ledgerline.h"
#include "engraving/dom/staff.h"
#include "engraving/dom/stafflines.h"
#include "engraving/dom/system.h"
#include "engraving/dom/stafftype.h"
#include "engraving/dom/bracket.h"
#include "engraving/dom/instrumentname.h"
#include "engraving/dom/timesig.h"
#include "engraving/rendering/iscorerenderer.h"
#include "draw/bufferedpaintprovider.h"
#include "draw/fontmetrics.h"
#include "draw/painter.h"
#include "engraving/melo/melobridge.h"
#include "engraving/melo/melochange.h"
#include "engraving/melo/melopitchlabel.h"
#include "engraving/dom/stafftypechange.h"
#include "engraving/melo/melotuningcontroller.h"

#include "utils/scorerw.h"
#include "utils/melocanonical.h"

#include "engraving/iengravingfontsprovider.h"
#include "modularity/ioc.h"

using namespace mu::engraving;

namespace {
// The diatonic reference state at a given generator width. Register-4
// two-period extent, Do-mode unless rotated; matches the Kernel contract
// fixtures byte-for-byte in the fields that matter.
muse::String meloState(double generatorCents, int modeRotation = 0, int collectionRotation = 0)
{
    return test::canonicalRequest(muse::String(
                                      u"{\"schema\":\"melostaff-v3\",\"scale\":[\"M2\",\"m2\",\"M2\",\"M2\",\"M2\",\"m2\",\"M2\"],"
                                      u"\"collection_rotation\":%3,\"mode_rotation\":%1,"
                                      u"\"generator_cents\":%2,\"period_cents\":1200.0,"
                                      u"\"embedding\":{\"large_steps\":5,\"small_steps\":2},"
                                      u"\"extent\":{\"lower\":{\"nPer\":1,\"nGen\":-2},\"upper\":{\"nPer\":3,\"nGen\":-2}},"
                                      u"\"tonic_ambit\":\"tonic-bounded\"}")
                                  .arg(modeRotation)
                                  .arg(muse::String::number(generatorCents, 12))
                                  .arg(collectionRotation));
}

constexpr double G12 = 700.0;
constexpr double G17 = 1200.0 * 10.0 / 17.0; // 705.882352...
constexpr double G19 = 1200.0 * 11.0 / 19.0; // 694.736842...
constexpr double G31 = 1200.0 * 18.0 / 31.0; // 696.774193...
constexpr double G7 = 1200.0 * 4.0 / 7.0;    // 685.714285...
constexpr double G5 = 720.0;
constexpr double EPS = 1e-6;

// What the system head of one staff paints, read back from the recorded
// paint and not recomputed: the crescent clef's box (the whole clef, before
// the staff's frame clips it), the scale dots, and every text beside them
// with the box of its ink. Abscissas are the measure's own.
struct HeadPaint {
    muse::RectF clef;
    double dotColumnLeft = 0.0;       // the leftmost scale-dot glyph origin
    double dotColumnRight = 0.0;      // the rightmost scale-dot glyph origin
    int dots = 0;
    std::vector<double> dotScales;
    struct Text {
        muse::String text;
        muse::RectF ink;
    };
    std::vector<Text> texts;          // names and pitch names; never the "M5=" label
    muse::RectF tuningInk;

    // Texts written on the right of the scale-dot column.
    std::vector<Text> rightHand() const
    {
        std::vector<Text> out;
        for (const Text& t : texts) {
            if (t.ink.left() > dotColumnRight) {
                out.push_back(t);
            }
        }
        return out;
    }
};

HeadPaint paintHead(const Score* score, const StaffLines* lines)
{
    using namespace muse::draw;
    auto provider = std::make_shared<BufferedPaintProvider>();
    Painter painter(provider, "scale-dot-label-room");
    const muse::RectF canvas(0, 0, 4000, 4000);
    painter.setWindow(canvas);
    painter.setViewport(canvas);
    rendering::PaintOptions options;
    lines->renderer()->drawItem(lines, &painter, options);
    painter.endDraw();

    Font labelFont(u"Edwin", Font::Type::Text);
    labelFont.setPointSizeF(9.0 * lines->spatium() / score->style().defaultSpatium());

    HeadPaint out;
    bool haveDot = false;
    const DrawDataPtr data = provider->drawData();
    std::function<void(const DrawData::Item&)> walk = [&](const DrawData::Item& item) {
        for (const DrawData::Data& d : item.datas) {
            for (const DrawPath& path : d.paths) {
                bool curved = false;
                for (size_t i = 0; i < path.path.elementCount(); ++i) {
                    curved = curved || path.path.elementAt(i).type == PainterPath::ElementType::CurveToElement;
                }
                if (curved && path.mode != DrawMode::Fill) {
                    out.clef = out.clef.isNull() ? path.path.boundingRect() : out.clef.united(path.path.boundingRect());
                }
            }
            for (const DrawText& text : d.texts) {
                if (text.mode != DrawText::Point) {
                    continue;
                }
                const Transform& transform = data->states.at(d.state).transform;
                if (text.text.startsWith(u"M5=")) {
                    Font tuningFont(labelFont);
                    tuningFont.setPointSizeF(10.0 * lines->spatium() / score->style().defaultSpatium());
                    out.tuningInk = FontMetrics(tuningFont).boundingRect(text.text).translated(text.rect.topLeft());
                    continue;
                }
                const double x = transform.map(text.rect.topLeft()).x();
                if (text.text.size() == 1) {           // a music-font glyph: a scale dot
                    out.dotColumnLeft = haveDot ? std::min(out.dotColumnLeft, x) : x;
                    out.dotColumnRight = haveDot ? std::max(out.dotColumnRight, x) : x;
                    haveDot = true;
                    ++out.dots;
                    out.dotScales.push_back(transform.m11());
                } else {
                    const melo::PitchLabelLayout layout = melo::pitchLabelLayout(text.text, labelFont, score->engravingFont());
                    out.texts.push_back({ text.text, layout.inkBounds.translated(text.rect.topLeft()) });
                }
            }
        }
        for (const DrawData::Item& child : item.chilren) {
            walk(child);
        }
    };
    walk(data->item);
    return out;
}

// The staff-type setting on a staff's base staff type, then a fresh layout.
void setRightLabelRoom(Score* score, bool on)
{
    for (staff_idx_t i = 0; i < score->nstaves(); ++i) {
        StaffType* type = score->staff(i)->staffType(Fraction(0, 1));
        if (type && type->isMelo()) {
            type->setMeloScaleDotRightLabelRoom(on);
        }
    }
    score->doLayout();
}
}

// The bridge speaks ABI 2 (MeloStaffStateV2 contract, Milestone 2 Phase 4).
TEST(MeloStaffTests, bridgeSpeaksAbi2)
{
    EXPECT_TRUE(melo::available());
}

TEST(MeloStaffTests, toneDiamondSettingsAndHostParametersComeFromKernel)
{
    std::vector<melo::ToneDiamondSetting> settings;
    uint32_t generatorParamId = 0;
    uint32_t xParamId = 0;
    uint32_t yParamId = 0;
    ASSERT_TRUE(melo::toneDiamondSettings(settings, generatorParamId, xParamId, yParamId));
    ASSERT_EQ(settings.size(), 2u);
    EXPECT_EQ(generatorParamId, 0x4A530020u);
    EXPECT_EQ(xParamId, 0x4A530022u);
    EXPECT_EQ(yParamId, 0x4A530023u);
    EXPECT_EQ(settings[0].label, muse::String(u"Max Consonance"));
    EXPECT_DOUBLE_EQ(settings[0].x, 100.0);
    EXPECT_DOUBLE_EQ(settings[0].y, 0.0);
    EXPECT_EQ(settings[1].label, muse::String(u"Major JI"));
    EXPECT_DOUBLE_EQ(settings[1].x, 50.0);
    EXPECT_DOUBLE_EQ(settings[1].y, 100.0);
}

// Cents positions at three tunings: the SAME lattice identities, whose
// heights move with the generator. Relative to the staff's lower Do
// (C4 = (1,-2), abs 1200 - 2g): G4 = (1,-1) sits exactly one generator
// up, and E4 = (-1,2) (abs 2g - 1200) sits 4g - 2400 up — 400 at
// 12-TET, 423.53 at 17-TET, 378.95 at 19-TET. Tuning-variant cents,
// tuning-invariant identities.
TEST(MeloStaffTests, centsPositionsFollowTheGeneratorAcrossTunings)
{
    for (double g : { G12, G17, G19 }) {
        muse::String state = meloState(g);
        double cents = 0.0;
        // C4 = (1,-2): the lower Do of the register-4 staff, at 0 by anchor.
        ASSERT_TRUE(melo::noteCentsAboveExtentLower(state, 1, -2, cents));
        EXPECT_NEAR(cents, 0.0, EPS);
        // G4 = (1,-1): exactly one generator up.
        ASSERT_TRUE(melo::noteCentsAboveExtentLower(state, 1, -1, cents));
        EXPECT_NEAR(cents, g, EPS);
        // E4 = (-1,2): four generators above the lower Do once the
        // anchor's own motion is counted.
        ASSERT_TRUE(melo::noteCentsAboveExtentLower(state, -1, 2, cents));
        EXPECT_NEAR(cents, 4.0 * g - 2400.0, EPS);
    }
}

// Entry round-trip: standard spelling -> Kernel identity -> cents ->
// nearest realizable pitch recovers the identity and the compatibility
// spelling, at all three tunings.
TEST(MeloStaffTests, entryAndQuantizationRoundTrip)
{
    melo::SoundingPitch projection;
    ASSERT_TRUE(melo::entryFromStandardPitch(meloState(G12), 'C', 0, 4, projection));
    const int nPer = projection.nPer;
    const int nGen = projection.nGen;
    EXPECT_EQ(nPer, 1);
    EXPECT_EQ(nGen, -2);

    for (double g : { G12, G17, G19 }) {
        muse::String state = meloState(g);
        double cents = 0.0;
        ASSERT_TRUE(melo::noteCentsAboveExtentLower(state, nPer, nGen, cents));
        melo::PitchHit hit;
        ASSERT_TRUE(melo::nearestPitch(state, cents, true, nPer, nGen, hit));
        EXPECT_EQ(hit.nPer, 1);
        EXPECT_EQ(hit.nGen, -2);
        EXPECT_EQ(hit.step, 'C');
        EXPECT_EQ(hit.alter, 0);
        EXPECT_EQ(hit.octave, 4);
    }
}

// Tuning-true quantization (Kernel-pinned): the same physical 360-cent
// drag height lands on DIFFERENT lattice identities as the generator
// moves — Mi (nGen 2) at 12-TET and 19-TET, Ri (nGen 7) at 17-TET.
TEST(MeloStaffTests, dragTargetsAreTuningTrueNeverTwelveTetArithmetic)
{
    melo::PitchHit hit;
    ASSERT_TRUE(melo::nearestPitch(meloState(G12), 360.0, false, 0, 0, hit));
    EXPECT_EQ(hit.nGen, 2) << "12-TET: Mi at 400";
    ASSERT_TRUE(melo::nearestPitch(meloState(G17), 360.0, false, 0, 0, hit));
    EXPECT_EQ(hit.nGen, 7) << "17-TET: Ri at 352.94";
    ASSERT_TRUE(melo::nearestPitch(meloState(G19), 360.0, false, 0, 0, hit));
    EXPECT_EQ(hit.nGen, 2) << "19-TET: Mi at 378.95";
}

// M10: the stored two-bound extent is the minimum frame during an edit
// session. A narrower La-mode melody cannot contract that stored frame.
TEST(MeloStaffTests, tonicBoundedLaModeFrameKeepsStoredExtentMinimum)
{
    muse::String state = meloState(G12, 5); // mode_rotation 5 selects La
    muse::String melody
        =u"{\"notes\":[{\"nPer\":0,\"nGen\":1},{\"nPer\":-1,\"nGen\":3},"
         u"{\"nPer\":2,\"nGen\":-2},{\"nPer\":1,\"nGen\":0},{\"nPer\":1,\"nGen\":1}]}";
    std::vector<melo::StaveSegment> segments;
    ASSERT_TRUE(melo::frameForMelody(state, melody, u"tonic-bounded", segments));
    ASSERT_EQ(segments.size(), 2u);
    EXPECT_TRUE(segments[0].whole);
    EXPECT_NEAR(segments[0].lowerCents, 0.0, EPS);
    EXPECT_NEAR(segments[0].upperCents, 1200.0, EPS);
    EXPECT_TRUE(segments[1].whole);
    EXPECT_NEAR(segments[1].lowerCents, 1200.0, EPS);
    EXPECT_NEAR(segments[1].upperCents, 2400.0, EPS);
}

TEST(MeloStaffTests, fixedRatioLineExtentCanReturnASubperiodSoToDoFrame)
{
    const muse::String state
        = test::canonicalRequest(u"{\"schema\":\"melostaff-v3\",\"scale\":[\"M2\",\"m2\",\"M2\",\"M2\",\"M2\",\"m2\",\"M2\"],"
                                 u"\"collection_rotation\":0,\"mode_rotation\":0,\"generator_cents\":700.0,\"period_cents\":1200.0,"
                                 u"\"embedding\":{\"large_steps\":5,\"small_steps\":2},"
                                 u"\"extent\":{\"lower\":{\"nPer\":-2,\"nGen\":-1},\"upper\":{\"nPer\":-1,\"nGen\":-2}},"
                                 u"\"tonic_ambit\":\"tonic-bounded\"}");
    const muse::String melody = u"{\"notes\":[{\"nPer\":-2,\"nGen\":-1}]}";
    std::vector<melo::StaveSegment> segments;
    const muse::String ratioExtent
        = u"{\"lower\":{\"period\":-1,\"ratio\":\"3/2\"},"
          u"\"upper\":{\"period\":0,\"ratio\":\"1/1\"}}";
    ASSERT_TRUE(melo::frameForMelody(state, melody, u"tonic-bounded", segments, {}, ratioExtent));
    ASSERT_EQ(segments.size(), 1u);
    EXPECT_FALSE(segments[0].whole);
    EXPECT_NEAR(segments[0].lowerCents, 1.955000865387433, EPS);
    EXPECT_NEAR(segments[0].upperCents, 500.0, EPS);
}

// The tuning metrics seam feeding the "M5= <cents>¢" label reports the
// state's own widths, never a fork-side constant.
TEST(MeloStaffTests, staffMetricsReportTheStateWidths)
{
    double generatorCents = 0.0, periodCents = 0.0;
    ASSERT_TRUE(melo::staffMetrics(meloState(G19), generatorCents, periodCents));
    EXPECT_NEAR(generatorCents, G19, EPS);
    EXPECT_NEAR(periodCents, 1200.0, EPS);
}

// Negative control: invalid state fails VISIBLY (every wrapper returns
// false) — never a silent fall-back to 12-TET arithmetic. The unknown
// field below is rejected by the strict, alias-free M10 state contract.
TEST(MeloStaffTests, invalidStateFailsVisiblyNotSilently)
{
    muse::String bad
        =u"{\"scale\":[\"M2\",\"M2\"],\"collection_rotation\":0,\"mode_rotation\":0,"
         u"\"generator_cents\":700.0,\"period_cents\":1200.0,"
         u"\"embedding\":{\"large_steps\":5,\"small_steps\":2},"
         u"\"extent\":{\"lower\":{\"nPer\":1,\"nGen\":-2},\"upper\":{\"nPer\":3,\"nGen\":-2}},"
         u"\"reference\":\"none\",\"unsupported_legacy_field\":true}";
    double cents = 0.0;
    EXPECT_FALSE(melo::noteCentsAboveExtentLower(bad, 1, -2, cents));
    double generatorCents = 0.0, periodCents = 0.0;
    EXPECT_FALSE(melo::staffMetrics(bad, generatorCents, periodCents));
    std::vector<melo::StaveSegment> segments;
    EXPECT_FALSE(melo::frameForMelody(bad, u"{\"notes\":[{\"nPer\":1,\"nGen\":-2}]}",
                                      u"tonic-bounded", segments));
    melo::PitchHit hit;
    EXPECT_FALSE(melo::nearestPitch(bad, 0.0, false, 0, 0, hit));
}

// M3 Phase 3: the Kernel-generated MeloPresto Music font is registered, its
// class-notehead outlines are present and nonempty, and they genuinely
// differ from the fallback font's stock outlines (outline change only —
// position/size/selection logic is untouched from M1/M2).
TEST(MeloStaffTests, meloMusicFontRegisteredWithKernelOutlines)
{
    auto provider = muse::modularity::globalIoc()->resolve<IEngravingFontsProvider>("melostaff_tests");
    ASSERT_TRUE(provider);
    IEngravingFontPtr meloFont = provider->fontByName("MeloPresto Music");
    ASSERT_TRUE(meloFont) << "MeloPresto Music must be registered at engraving-module init";
    IEngravingFontPtr fallback = provider->fallbackFont();
    ASSERT_TRUE(fallback);
    for (SymId sym : { SymId::noteheadTriangleUpBlack, SymId::noteheadTriangleDownBlack,
                       SymId::noteheadDiamondBlack, SymId::noteheadSquareBlack }) {
        muse::RectF jb = meloFont->bbox(sym, 1.0);
        EXPECT_FALSE(jb.isNull()) << "MeloPresto Music outline empty";
        muse::RectF fb = fallback->bbox(sym, 1.0);
        EXPECT_TRUE(jb != fb) << "outline identical to fallback - registration had no effect";
    }
}

namespace {
constexpr double G19T = 1200.0 * 11.0 / 19.0;

double stateGeneratorCents(const StaffType* st)
{
    double g = 0.0, p = 0.0;
    return melo::staffMetrics(st->meloStateJson(), g, p) ? g : -1.0;
}
}

// M3 Phase 4: the shared tuning controller. Preview mutates every JiMS
// state span transiently (no undo entries); commit lands exactly one
// undoable edit; cancel restores the pre-drag state. Every consumer of
// the seam re-derives — no stale notes, frames, or labels.
TEST(MeloStaffTests, tuningControllerPreviewCommitCancelUndo)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/mode-change.mscx");
    ASSERT_TRUE(score);
    Staff* staff = score->staff(0);
    ASSERT_TRUE(staff);
    const StaffType* base = staff->staffType(Fraction(0, 1));
    ASSERT_TRUE(base && base->isMelo());
    EXPECT_NEAR(stateGeneratorCents(base), 700.0, 1e-9);

    melo::TuningController controller(score, 0);
    EXPECT_NEAR(controller.currentGeneratorCents(), 700.0, 1e-9);

    // Preview: every span updated, zero undo entries.
    const size_t undoBefore = score->undoStack()->size();
    ASSERT_TRUE(controller.beginPreview());
    ASSERT_TRUE(controller.preview(G19T));
    EXPECT_NEAR(stateGeneratorCents(staff->staffType(Fraction(0, 1))), G19T, 1e-9);
    EXPECT_EQ(score->undoStack()->size(), undoBefore) << "preview must not create undo entries";

    // Cancel restores the pre-drag value.
    controller.cancel();
    EXPECT_NEAR(stateGeneratorCents(staff->staffType(Fraction(0, 1))), 700.0, 1e-9);

    // Commit: exactly ONE undoable edit; undo restores; redo re-applies.
    ASSERT_TRUE(controller.beginPreview());
    ASSERT_TRUE(controller.preview(690.0));
    ASSERT_TRUE(controller.commit(690.0));
    EXPECT_EQ(score->undoStack()->size(), undoBefore + 1) << "commit is one undoable edit";
    EXPECT_NEAR(stateGeneratorCents(staff->staffType(Fraction(0, 1))), 690.0, 1e-9);
    score->undoRedo(true, nullptr);
    EXPECT_NEAR(stateGeneratorCents(staff->staffType(Fraction(0, 1))), 700.0, 1e-9);
    score->undoRedo(false, nullptr);
    EXPECT_NEAR(stateGeneratorCents(staff->staffType(Fraction(0, 1))), 690.0, 1e-9);
    delete score;
}

// The update reaches every span (base StaffType AND the measure-boundary
// StaffTypeChange), replacing only generator_cents — mode rotation and
// the per-span tonic extents survive untouched.
TEST(MeloStaffTests, tuningControllerUpdatesEverySpanPreservingIdentity)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/mode-change.mscx");
    ASSERT_TRUE(score);
    Staff* staff = score->staff(0);
    // The fixture's bar-5 StaffTypeChange carries mode_rotation 5.
    const StaffType* changed = staff->staffType(Fraction(16, 4));
    ASSERT_TRUE(changed && changed->isMelo());
    ASSERT_TRUE(changed->meloStateJson().contains(u"\"mode_rotation\":5"));

    melo::TuningController controller(score, 0);
    ASSERT_TRUE(controller.beginPreview());
    ASSERT_TRUE(controller.preview(G19T));
    const StaffType* baseAfter = staff->staffType(Fraction(0, 1));
    const StaffType* changedAfter = staff->staffType(Fraction(16, 4));
    EXPECT_NEAR(stateGeneratorCents(baseAfter), G19T, 1e-9);
    EXPECT_NEAR(stateGeneratorCents(changedAfter), G19T, 1e-9);
    EXPECT_TRUE(changedAfter->meloStateJson().contains(u"\"mode_rotation\":5"));
    EXPECT_TRUE(baseAfter->meloStateJson().contains(u"\"mode_rotation\":0"));
    EXPECT_TRUE(baseAfter->meloStateJson().contains(u"tonic-bounded"));
    controller.cancel();
    delete score;
}

// Note heights are cents through the single seam: after a preview to a
// new tuning, a pinned note's cached cents re-derive to the new value —
// the cache invalidation the controller performs is what keeps notes and
// staff on one map (VTR boundary crossing exercised in both directions).
TEST(MeloStaffTests, tuningControllerRederivesNoteCentsAcrossVtrBoundary)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/mode-change.mscx");
    ASSERT_TRUE(score);
    Staff* staff = score->staff(0);
    // First note of the piece: C4 = (1,-2), 0 cents at any tuning.
    // Find a G (1,-1): one generator up — tuning-variant.
    Note* gNote = nullptr;
    for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg && !gNote;
         seg = seg->next1(SegmentType::ChordRest)) {
        EngravingItem* el = seg->element(0);
        if (el && el->isChord()) {
            for (Note* note : toChord(el)->notes()) {
                if (note->meloNPer() == 1 && note->meloNGen() == -1) {
                    gNote = note;
                    break;
                }
            }
        }
    }
    ASSERT_TRUE(gNote) << "fixture must contain G4 = (1,-1)";
    score->doLayout();
    EXPECT_NEAR(gNote->meloCentsAboveDo(), 700.0, 1e-9);

    melo::TuningController controller(score, 0);
    for (double g : { G19T - 0.01, G19T, G19T + 0.01, 700.0 }) {
        ASSERT_TRUE(controller.beginPreview());
        ASSERT_TRUE(controller.preview(g));
        score->doLayout();
        EXPECT_NEAR(gNote->meloCentsAboveDo(), g, 1e-9)
            << "note cents must re-derive at generator " << g;
        controller.cancel();
    }
    score->doLayout();
    EXPECT_NEAR(gNote->meloCentsAboveDo(), 700.0, 1e-9);
    delete score;
}

// M3 Phase 6: the scripted evidence driver — the same shared controller
// the panel uses, swept 680->720 cents and back, three round trips per
// piece after warm-up, with exact samples at every semantic boundary.
// Gated by MELO_SWEEP=1 (artifact dir in MELO_SWEEP_OUT) so the normal
// fence stays fast. Semantic artifacts are deterministic; timing is
// reported separately and statistically.
TEST(MeloStaffTests, evidenceSweepAcceptancePieces)
{
    const char* gate = std::getenv("MELO_SWEEP");
    if (!gate || muse::String::fromUtf8(gate) != u"1") {
        GTEST_SKIP() << "set MELO_SWEEP=1 to run the evidence sweep";
    }
    const char* outDir = std::getenv("MELO_SWEEP_OUT");
    ASSERT_TRUE(outDir) << "MELO_SWEEP_OUT must name the artifact directory";

    const double G17T = 1200.0 * 10.0 / 17.0;
    const std::vector<double> exactSamples
        = { 680.0, G19T - 0.01, G19T, G19T + 0.01, 700.0, G17T, 720.0 };
    const std::vector<muse::String> pieces
        = { u"collision", u"ode-to-joy", u"acc-chromatic", u"mode-change", u"grym" };

    for (const muse::String& piece : pieces) {
        Score* score = ScoreRW::readScore(u"melostaff_data/" + piece + u".mscx");
        ASSERT_TRUE(score) << piece.toStdString();
        score->doLayout();
        melo::TuningController controller(score, 0);
        ASSERT_NEAR(controller.currentGeneratorCents(), 700.0, 1e-9);

        auto captureSemantics = [&](std::ofstream& sem, double g) {
            const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
            std::vector<melo::JiLine> lines;
            melo::jiLines(st->meloStateJson(), lines);
            int visible = 0;
            for (const melo::JiLine& line : lines) {
                visible += line.visible ? 1 : 0;
            }
            double mg = 0.0, mp = 0.0;
            melo::staffMetrics(st->meloStateJson(), mg, mp);
            sem << "{\"g\":" << muse::String::number(g, 6).toStdString()
                << ",\"metrics_g\":" << muse::String::number(mg, 6).toStdString()
                << ",\"visible_ji_lines\":" << visible
                << ",\"frame\":[";
            bool firstSeg = true;
            for (const StaffType::MeloSegment& seg : st->meloFrameSegments()) {
                sem << (firstSeg ? "" : ",") << "["
                    << muse::String::number(seg.lowerCents, 4).toStdString() << ","
                    << muse::String::number(seg.upperCents, 4).toStdString() << ","
                    << (seg.whole ? 1 : 0) << "]";
                firstSeg = false;
            }
            sem << "],\"notes\":[";
            bool firstNote = true;
            for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
                 seg = seg->next1(SegmentType::ChordRest)) {
                EngravingItem* el = seg->element(0);
                if (el && el->isChord()) {
                    for (Note* note : toChord(el)->notes()) {
                        if (note->hasMeloPitch()) {
                            sem << (firstNote ? "" : ",") << "["
                                << note->meloNPer() << "," << note->meloNGen() << ","
                                << muse::String::number(note->meloCentsAboveDo(), 4).toStdString() << "]";
                            firstNote = false;
                        }
                    }
                }
            }
            sem << "]}\n";
        };

        std::ofstream sem(std::string(outDir) + "/" + piece.toStdString() + "-semantics.jsonl");
        std::ofstream lat(std::string(outDir) + "/" + piece.toStdString() + "-latency.txt");
        std::vector<double> applied;

        // Warm-up: one full round trip, uncaptured.
        ASSERT_TRUE(controller.beginPreview());
        for (int i = 0; i <= 80; ++i) {
            ASSERT_TRUE(controller.preview(680.0 + 0.5 * i));
        }
        for (int i = 80; i >= 0; --i) {
            ASSERT_TRUE(controller.preview(680.0 + 0.5 * i));
        }
        // Three captured forward-and-back sweeps.
        for (int sweep = 0; sweep < 3; ++sweep) {
            for (int i = 0; i <= 160; ++i) {
                const double g = (i <= 80) ? 680.0 + 0.5 * i : 720.0 - 0.5 * (i - 80);
                ASSERT_TRUE(controller.preview(g));
                applied.push_back(controller.lastApplyMs());
            }
        }
        // Exact boundary samples, semantics captured (sweep-invariant).
        for (double g : exactSamples) {
            ASSERT_TRUE(controller.preview(g));
            applied.push_back(controller.lastApplyMs());
            captureSemantics(sem, g);
            const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
            double mg = 0.0, mp = 0.0;
            ASSERT_TRUE(melo::staffMetrics(st->meloStateJson(), mg, mp));
            ASSERT_NEAR(mg, g, 1e-9) << "no dropped/stale applied state";
        }
        controller.cancel();
        score->doLayout();
        ASSERT_NEAR(controller.currentGeneratorCents(), 700.0, 1e-9);

        std::sort(applied.begin(), applied.end());
        const size_t n = applied.size();
        lat << "piece=" << piece.toStdString()
            << " ticks=" << n
            << " median_ms=" << applied[n / 2]
            << " p95_ms=" << applied[n * 95 / 100]
            << " max_ms=" << applied[n - 1]
            << " dropped=0\n";
        // The acceptance floor: p95 <= 33.3ms, max <= 50ms per piece.
        EXPECT_LE(applied[n * 95 / 100], 33.3) << piece.toStdString();
        EXPECT_LE(applied[n - 1], 50.0) << piece.toStdString();
        delete score;
    }
}

// Owner correction (2026-08-14, sweep review): stems must attach at the
// notehead's edge, not its center — the font's SMuFL stem anchors carry
// that fact, so MeloPresto Music must publish nonzero anchors for every class
// notehead.
TEST(MeloStaffTests, meloMusicNoteheadsPublishStemAnchors)
{
    auto provider = muse::modularity::globalIoc()->resolve<IEngravingFontsProvider>("melostaff_tests");
    ASSERT_TRUE(provider);
    IEngravingFontPtr meloFont = provider->fontByName("MeloPresto Music");
    ASSERT_TRUE(meloFont);
    for (SymId sym : { SymId::noteheadTriangleUpBlack, SymId::noteheadTriangleDownBlack,
                       SymId::noteheadDiamondBlack, SymId::noteheadSquareBlack }) {
        muse::PointF up = meloFont->smuflAnchor(sym, SmuflAnchorId::stemUpSE, 1.0);
        muse::PointF down = meloFont->smuflAnchor(sym, SmuflAnchorId::stemDownNW, 1.0);
        EXPECT_GT(up.x(), 0.0) << "stemUpSE missing — stem would pierce the head center";
        EXPECT_LT(down.x(), up.x());
    }
}

// Owner correction (2026-08-14, sweep review): a chord's stem must track
// the heads' Kernel-derived cents span at EVERY tuning — the line-number
// default leaves the stem short when the tuning moves the heads apart.
TEST(MeloStaffTests, chordStemSpansCentsHeightAcrossTunings)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    melo::TuningController controller(score, 0);
    for (double g : { 680.0, 700.0, 720.0 }) {
        ASSERT_TRUE(controller.beginPreview());
        ASSERT_TRUE(controller.preview(g));
        score->doLayout();
        const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
             seg = seg->next1(SegmentType::ChordRest)) {
            EngravingItem* el = seg->element(0);
            if (!el || !el->isChord()) {
                continue;
            }
            Chord* chord = toChord(el);
            if (chord->notes().size() < 2 || !chord->stem()) {
                continue;
            }
            const double headSpan
                = std::abs(chord->downNote()->meloPosY(st) - chord->upNote()->meloPosY(st));
            const double stemLen = chord->stem()->length();
            EXPECT_GE(stemLen, headSpan)
                << "stem shorter than the chord's cents span at generator " << g;
        }
        controller.cancel();
    }
    delete score;
}

// Owner correction (2026-08-14, second round): head clustering must be
// CENTS-true. At the 12-TET collision (0 cents apart) the dyad's heads
// sit on opposite sides of the stem (the accepted M2 look); at 720
// cents (240 apart — no visual overlap) both heads sit on the same
// side, in one column, attached to the stem. The diatonic-line test
// fired the second-cluster logic at every tuning.
TEST(MeloStaffTests, dyadHeadClusteringIsCentsTrueAcrossTunings)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    melo::TuningController controller(score, 0);

    auto dyad = [&]() -> Chord* {
        for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
             seg = seg->next1(SegmentType::ChordRest)) {
            EngravingItem* el = seg->element(0);
            if (el && el->isChord() && toChord(el)->notes().size() == 2) {
                return toChord(el);
            }
        }
        return nullptr;
    };

    // At exactly 700: a true collision — heads mirror to opposite sides.
    ASSERT_TRUE(controller.beginPreview());
    ASSERT_TRUE(controller.preview(700.0));
    score->doLayout();
    Chord* chord = dyad();
    ASSERT_TRUE(chord);
    EXPECT_NE(chord->notes()[0]->ldata()->mirror(), chord->notes()[1]->ldata()->mirror())
        << "colliding heads must sit on opposite stem sides at 700";
    controller.cancel();

    // At 720 (240 cents apart): no overlap — one column, no mirroring.
    ASSERT_TRUE(controller.beginPreview());
    ASSERT_TRUE(controller.preview(720.0));
    score->doLayout();
    chord = dyad();
    ASSERT_TRUE(chord);
    EXPECT_FALSE(chord->notes()[0]->ldata()->mirror());
    EXPECT_FALSE(chord->notes()[1]->ldata()->mirror());
    EXPECT_NEAR(chord->notes()[0]->ldata()->pos().x(), chord->notes()[1]->ldata()->pos().x(), 0.01)
        << "separated heads share one column at 720";
    controller.cancel();
    delete score;
}

// ---------------------------------------------------------------------
// Milestone 4 — stacked partial staves instead of ledger lines; header
// on every system.
// ---------------------------------------------------------------------
namespace {
using Segs = std::vector<StaffType::MeloSegment>;

Segs frameOf(Score* score)
{
    return score->staff(0)->staffType(Fraction(0, 1))->meloFrameSegments();
}

bool sameFrame(const Segs& a, const Segs& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::abs(a[i].lowerCents - b[i].lowerCents) > EPS
            || std::abs(a[i].upperCents - b[i].upperCents) > EPS
            || a[i].whole != b[i].whole) {
            return false;
        }
    }
    return true;
}

// The Kernel's own answer for the melody currently on staff 0 — the
// oracle every fork frame must equal (ownership invariant).
Segs kernelFrameFor(Score* score)
{
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    muse::String melody = u"{\"notes\":[";
    bool first = true;
    for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
         seg = seg->next1(SegmentType::ChordRest)) {
        for (track_idx_t track = 0; track < VOICES; ++track) {
            EngravingItem* el = seg->element(track);
            if (el && el->isChord()) {
                for (Note* note : toChord(el)->notes()) {
                    if (note->hasMeloPitch()) {
                        melody += (first ? u"" : u",");
                        melody += muse::String(u"{\"nPer\":%1,\"nGen\":%2}")
                                  .arg(note->meloNPer()).arg(note->meloNGen());
                        first = false;
                    }
                }
            }
        }
    }
    melody += u"]}";
    std::vector<melo::StaveSegment> segments;
    Segs out;
    if (melo::frameForMelody(st->meloStateJson(), melody, st->meloTonicAmbit(), segments)) {
        for (const melo::StaveSegment& s : segments) {
            out.push_back({ s.lowerCents, s.upperCents, s.whole });
        }
    }
    return out;
}

Note* highestMeloNote(Score* score)
{
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    Note* best = nullptr;
    double bestCents = -1e9;
    for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
         seg = seg->next1(SegmentType::ChordRest)) {
        EngravingItem* el = seg->element(0);
        if (!el || !el->isChord()) {
            continue;
        }
        for (Note* n : toChord(el)->notes()) {
            double c = 0.0;
            if (n->hasMeloPitch()
                && melo::noteCentsAboveExtentLower(st->meloStateJson(), n->meloNPer(), n->meloNGen(), c)
                && c > bestCents) {
                bestCents = c;
                best = n;
            }
        }
    }
    return best;
}

// Move a note by whole periods through the ordinary undoable property
// path (never touching the frame cache directly).
void shiftNotePeriods(Score* score, Note* note, int periods)
{
    // A real drag/entry moves BOTH the lattice identity and the stock
    // compatibility pitch (an octave per period), so ledger generation
    // sees the same line movement the GUI would produce.
    score->startCmd(TranslatableString::untranslatable("MeloPresto test edit"));
    note->undoChangeProperty(Pid::MELO_NPER, note->meloNPer() + periods);
    note->undoChangeProperty(Pid::PITCH, std::clamp(note->pitch() + 12 * periods, 0, 127));
    score->endCmd();
    score->doLayout();
}

size_t ledgerLineCountOnStaff0(Score* score)
{
    size_t n = 0;
    for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
         seg = seg->next1(SegmentType::ChordRest)) {
        for (track_idx_t track = 0; track < VOICES; ++track) {
            EngravingItem* el = seg->element(track);
            if (el && el->isChord()) {
                n += toChord(el)->ledgerLines().size();
            }
        }
    }
    return n;
}
}

// Deleting every note preserves the in-session written frame. Loading the
// resulting empty staff derives the half-P8 default from its declared range.
TEST(MeloStaffTests, deletingAllNotesRetainsTheWrittenFrameUntilReload)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    ASSERT_FALSE(frameOf(score).empty());
    const Segs before = frameOf(score);

    // Delete every chord on staff 0 through the ordinary edit path.
    score->startCmd(TranslatableString::untranslatable("MeloPresto test edit"));
    std::vector<Chord*> chords;
    for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
         seg = seg->next1(SegmentType::ChordRest)) {
        for (track_idx_t track = 0; track < VOICES; ++track) {
            EngravingItem* el = seg->element(track);
            if (el && el->isChord()) {
                chords.push_back(toChord(el));
            }
        }
    }
    for (Chord* c : chords) {
        score->deleteItem(c);
    }
    score->endCmd();
    score->doLayout();

    Segs f = frameOf(score);
    EXPECT_TRUE(sameFrame(f, before)) << "deletion must not contract the frame during editing";
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    EXPECT_FALSE(st->meloExtentIsEmptyDefault());
    std::vector<melo::StaveSegment> retained;
    ASSERT_TRUE(melo::frameForMelody(st->meloStateJson(), u"{\"notes\":[]}", st->meloTonicAmbit(),
                                     retained, {}, {}, true));
    ASSERT_EQ(f.size(), retained.size());
    for (size_t i = 0; i < f.size(); ++i) {
        EXPECT_NEAR(f[i].lowerCents, retained[i].lowerCents, EPS);
        EXPECT_NEAR(f[i].upperCents, retained[i].upperCents, EPS);
    }
    melo::reconcileExtents(score); // the load-time fitting seam
    score->setLayoutAll();
    score->doLayout();
    const Segs empty = frameOf(score);
    ASSERT_FALSE(empty.empty());
    EXPECT_GE(empty.back().upperCents - empty.front().lowerCents, st->meloPeriodCents() / 2.0 - EPS);
    delete score;
}

// (b) Growth above/below on an edit re-derives the stack in the same
// transaction; undo restores the exact prior list; redo the new one;
// and at every step the fork frame equals the Kernel's answer.
TEST(MeloStaffTests, liveFrameGrowsShrinksAndRoundTripsThroughUndo)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const Segs base = frameOf(score);
    ASSERT_FALSE(base.empty());
    ASSERT_TRUE(sameFrame(base, kernelFrameFor(score)));

    Note* top = highestMeloNote(score);
    ASSERT_TRUE(top);
    const double baseTop = base.back().upperCents;
    const double baseBottom = base.front().lowerCents;

    // Grow above by two periods: the stack must extend upward and gain
    // at least one segment; the top segment is partial unless promoted.
    shiftNotePeriods(score, top, +2);
    Segs grown = frameOf(score);
    EXPECT_GT(grown.back().upperCents, baseTop + 1200.0 - EPS);
    EXPECT_GT(grown.size(), base.size());
    EXPECT_TRUE(sameFrame(grown, kernelFrameFor(score))) << "fork frame != Kernel after growth";
    // No note may sit outside the returned frame.
    {
        const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        double c = 0.0;
        ASSERT_TRUE(melo::noteCentsAboveExtentLower(st->meloStateJson(), top->meloNPer(), top->meloNGen(), c));
        EXPECT_LE(c, grown.back().upperCents + EPS);
        EXPECT_GE(c, grown.front().lowerCents - EPS);
    }

    // Undo: exact prior list. Redo: exact grown list.
    score->undoRedo(true, nullptr);
    score->doLayout();
    EXPECT_TRUE(sameFrame(frameOf(score), base)) << "undo must restore the exact prior stack";
    score->undoRedo(false, nullptr);
    score->doLayout();
    EXPECT_TRUE(sameFrame(frameOf(score), grown)) << "redo must restore the grown stack";
    score->undoRedo(true, nullptr);
    score->doLayout();

    // Grow below by two periods with the same note.
    shiftNotePeriods(score, top, -2);
    Segs low = frameOf(score);
    EXPECT_LT(low.front().lowerCents, baseBottom - 1200.0 + EPS);
    EXPECT_TRUE(sameFrame(low, kernelFrameFor(score))) << "fork frame != Kernel after growth below";
    score->undoRedo(true, nullptr);
    score->doLayout();
    EXPECT_TRUE(sameFrame(frameOf(score), base));

    // Shrink: delete the outermost chord; the stack must not keep the
    // old extent, and must equal the Kernel's answer.
    shiftNotePeriods(score, top, +2);
    score->startCmd(TranslatableString::untranslatable("MeloPresto test edit"));
    score->deleteItem(top->chord());
    score->endCmd();
    score->doLayout();
    Segs shrunk = frameOf(score);
    EXPECT_LT(shrunk.back().upperCents, grown.back().upperCents - EPS);
    EXPECT_TRUE(sameFrame(shrunk, kernelFrameFor(score)));
    delete score;
}

// (c) One score-wide stack per staff, identical on every system, and
// the header geometry is one shared calculation for all systems.
TEST(MeloStaffTests, frameAndHeaderGeometryAreIdenticalAcrossSystems)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/grym.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    ASSERT_GE(score->systems().size(), 2u) << "grym must span multiple systems for this test";
    const StaffType* first = nullptr;
    StaffType::MeloHeaderGeometry g0 {};
    for (System* sys : score->systems()) {
        Measure* m = sys->firstMeasure();
        if (!m) {
            continue;
        }
        const StaffType* st = score->staff(0)->staffType(m->tick());
        ASSERT_TRUE(st && st->isMelo());
        StaffType::MeloHeaderGeometry g
            = st->meloHeaderGeometry(score->style().spatium(), score->style().defaultSpatium());
        if (!first) {
            first = st;
            g0 = g;
            continue;
        }
        EXPECT_TRUE(sameFrame(st->meloFrameSegments(), first->meloFrameSegments()));
        EXPECT_NEAR(g.headerWidth, g0.headerWidth, EPS);
        EXPECT_NEAR(g.clefRx, g0.clefRx, EPS);
        EXPECT_NEAR(g.leftLabelBand, g0.leftLabelBand, EPS);
        EXPECT_NEAR(g.rightLabelBand, g0.rightLabelBand, EPS);
    }
    ASSERT_TRUE(first);
    delete score;
}

// (d) No ledger line is ever GENERATED for a JiMS chord — even when a
// note sits far outside the configured line count (owner decision 3a:
// suppression by non-generation, not by hiding at paint time).
TEST(MeloStaffTests, meloChordsGenerateNoLedgerLinesEvenFarOutside)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    Note* top = highestMeloNote(score);
    ASSERT_TRUE(top);
    shiftNotePeriods(score, top, +3);   // three periods up: far above the staff
    EXPECT_EQ(ledgerLineCountOnStaff0(score), 0u)
        << "a MeloPresto chord must never carry LedgerLine elements";
    shiftNotePeriods(score, top, -6);   // and far below
    EXPECT_EQ(ledgerLineCountOnStaff0(score), 0u);
    delete score;
}

// (e) The note-input preview (ShadowNote) exposes no ledger lines on a
// JiMS staff, at any line index — the preview path is a distinct
// suppression target (owner decision 3a).
TEST(MeloStaffTests, shadowNoteShowsNoLedgerLinesOnMeloStaff)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    ShadowNote* sn = score->shadowNote();
    ASSERT_TRUE(sn);
    sn->setTrack(0);
    sn->setTick(Fraction(0, 1));
    ASSERT_TRUE(sn->staffType() && sn->staffType()->isMelo());
    for (int line : { -30, -6, 0, 12, 20, 40 }) {
        sn->setLineIndex(line);
        EXPECT_FALSE(sn->ledgerLinesVisible()) << "MeloPresto preview ledger at line " << line;
    }
    delete score;
}

TEST(MeloStaffTests, compactHeadersUseRegularNoteheadsAndClearTheTonicDiamond)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/m9-satb-hymn.mscx");
    ASSERT_TRUE(score);
    Staff* staff = score->staff(0);
    StaffType* st = staff->staffType(Fraction(0, 1));
    ASSERT_TRUE(st->isMelo());
    for (double lineDistance : { 1.0, 0.65, 0.45 }) {
        SCOPED_TRACE(lineDistance);
        st->setLineDistance(Spatium(lineDistance));
        score->doLayout();
        const Measure* measure = score->firstMeasure();
        const StaffLines* lines = measure->staffLines(0);
        const HeadPaint painted = paintHead(score, lines);
        ASSERT_FALSE(painted.dotScales.empty());
        const double expectedMag = lines->spatium() / lines->defaultSpatium();
        const Note* regularNote = nullptr;
        for (const Segment* segment = measure->first(); segment; segment = segment->next()) {
            const EngravingItem* node = segment->element(0);
            if (node && node->isChord() && !toChord(node)->notes().empty()) {
                regularNote = toChord(node)->notes().front();
                break;
            }
        }
        ASSERT_TRUE(regularNote);
        EXPECT_NEAR(expectedMag, regularNote->magS(), EPS);
        for (double mag : painted.dotScales) {
            EXPECT_NEAR(mag, regularNote->magS(), EPS);
        }
        melo::TonicPitchLabel tonic;
        ASSERT_TRUE(melo::tonicPitchLabel(st->meloStateJson(), tonic));
        PointF origin;
        const RectF ink = melo::scaleDotInk(melo::scaleDotSymbol(st->meloStateJson(), tonic.nGen),
                                            expectedMag, score->engravingFont(), origin);
        const auto& view = st->meloFrameView(score, 0, measure->system());
        const auto geometry = st->meloHeaderGeometry(lines->spatium(), lines->defaultSpatium(), &view, staff);
        const double inkRadius = std::max(std::abs(ink.left()), std::abs(ink.right()))
                                 + std::max(std::abs(ink.top()), std::abs(ink.bottom()));
        const double strokeReach = 0.075 * std::sqrt(2.0) * lineDistance * lines->spatium();
        EXPECT_GT(geometry.tonicRadius, inkRadius + strokeReach);
        EXPECT_GT(geometry.headerIndicatorW, geometry.tonicOffsetX + geometry.tonicRadius);
        EXPECT_FALSE(lines->meloHeaderPitchTargets().empty());
    }
    delete score;
}

// Scale-dot labels (owner epiphany 2026-08-15), Phase 3: the per-staff
// display mode — fork-owned StaffType presentation state, default
// Split, serialized as its own tag, never entering the Kernel state.
TEST(MeloStaffTests, scaleDotLabelModeDefaultsPersistsAndStaysOutOfKernelState)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());

    // Absent tag reads as double-column.
    EXPECT_EQ(st->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Split);

    // All three values round-trip through mscx write/read.
    for (auto mode : { MeloScaleDotLabelMode::None, MeloScaleDotLabelMode::Left,
                       MeloScaleDotLabelMode::Split }) {
        st->setMeloScaleDotLabelMode(mode);
        EXPECT_EQ(st->meloScaleDotLabelMode(), mode);
        const muse::String path = u"melo_label_mode_roundtrip.mscx";
        ASSERT_TRUE(ScoreRW::saveScore(score, path));
        std::ifstream in(path.toStdString());
        const std::string xml((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
        if (mode == MeloScaleDotLabelMode::Split) {
            EXPECT_EQ(xml.find("<meloScaleDotLabels>"), std::string::npos);
        } else {
            EXPECT_NE(xml.find("<meloScaleDotLabels>"), std::string::npos);
        }
        Score* restored = ScoreRW::readScore(path, true);
        ASSERT_TRUE(restored);
        EXPECT_EQ(restored->staff(0)->staffType(Fraction(0, 1))->meloScaleDotLabelMode(), mode);
        delete restored;
        // The mode NEVER enters the Kernel state JSON.
        EXPECT_EQ(st->meloStateJson().toStdString().find("ScaleDotLabel"), std::string::npos);
        EXPECT_EQ(st->meloStateJson().toStdString().find("label"), std::string::npos);
    }

    // Equality participates: two staff types differing only in mode differ.
    StaffType a(*st), b(*st);
    a.setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Left);
    b.setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Split);
    EXPECT_FALSE(a == b);
    b.setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Left);
    EXPECT_TRUE(a == b);
    delete score;
}

// Phase 3: the mode round-trips through a full mscx save/reload, and
// differing StaffType spans keep independent modes.
TEST(MeloStaffTests, scaleDotLabelModeRoundTripsAndSpansAreIndependent)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/mode-change.mscx");
    ASSERT_TRUE(score);
    Staff* staff = score->staff(0);
    StaffType* base = staff->staffType(Fraction(0, 1));
    StaffType* changed = staff->staffType(Fraction(16, 4));
    ASSERT_TRUE(base && changed && base != changed);
    base->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Left);
    changed->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Split);
    EXPECT_EQ(base->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Left);
    EXPECT_EQ(changed->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Split);

    const muse::String path = u"melo_label_mode_spans.mscx";
    ASSERT_TRUE(ScoreRW::saveScore(score, path));
    std::ifstream in(path.toStdString());
    const std::string xml((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
    EXPECT_NE(xml.find(">left<"), std::string::npos);
    Score* restored = ScoreRW::readScore(path, true);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->staff(0)->staffType(Fraction(0, 1))->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Left);
    EXPECT_EQ(restored->staff(0)->staffType(Fraction(16, 4))->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Split);
    delete restored;
    delete score;
}

// Both column choices remain explicit throughout the supported tuning range.
TEST(MeloStaffTests, scaleDotLabelColumnsDoNotSwitchWithTuning)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());
    EXPECT_EQ(st->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Split);
    melo::TuningController controller(score, 0);
    for (auto mode : { MeloScaleDotLabelMode::Split, MeloScaleDotLabelMode::Left, MeloScaleDotLabelMode::None }) {
        st->setMeloScaleDotLabelMode(mode);
        ASSERT_TRUE(controller.beginPreview());
        for (double generator : { G7, G31, G12, G5 }) {
            ASSERT_TRUE(controller.preview(generator));
            EXPECT_EQ(st->meloScaleDotLabelMode(), mode);
        }
        controller.cancel();
        EXPECT_EQ(st->meloScaleDotLabelMode(), mode);
    }
    delete score;
}

// The default column grouping is read from actual recorded header text.
TEST(MeloStaffTests, defaultScaleDotLabelsUseBothColumnsAtTwelveEdo)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const auto head = paintHead(score, score->firstMeasure()->staffLines(0));
    for (const auto& name : { u"Do", u"Re", u"Fa", u"So", u"Mi", u"La", u"Ti" }) {
        const muse::String prefix(name);
        const bool left = prefix == u"Do" || prefix == u"Re" || prefix == u"Fa" || prefix == u"So";
        bool found = false;
        for (const auto& label : head.texts) {
            if (!label.text.startsWith(prefix)) {
                continue;
            }
            found = true;
            EXPECT_GT(label.text.size(), prefix.size());
            if (left) {
                EXPECT_LT(label.ink.right(), head.dotColumnLeft) << label.text.toStdString();
            } else {
                EXPECT_GT(label.ink.left(), head.dotColumnRight) << label.text.toStdString();
            }
        }
        EXPECT_TRUE(found) << prefix.toStdString();
    }
    delete score;
}

TEST(MeloStaffTests, splitLabelsFollowTheCollectionAcrossPlacements)
{
    // The same seven positions in the stack of fifths, from flatward to sharpward.
    struct Placement {
        int collection;
        int mode;
        bool tonicOnLeft;
        const char16_t* names[7];
    };
    const Placement placements[] = {
        { 0, 0, true, { u"Fa", u"Do", u"So", u"Re", u"La", u"Mi", u"Ti" } },
        { 0, 5, false, { u"Fa", u"Do", u"So", u"Re", u"La", u"Mi", u"Ti" } },
        { -3, 0, false, { u"Le", u"Me", u"Te", u"Fa", u"Do", u"So", u"Re" } },
        { 3, 5, true, { u"Re", u"La", u"Mi", u"Ti", u"Fi", u"Di", u"Si" } }
    };
    for (const auto& placement : placements) {
        SCOPED_TRACE(placement.collection);
        Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
        ASSERT_TRUE(score);
        StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        st->setMeloStateJson(meloState(G12, placement.mode, placement.collection));
        st->setMeloScaleDotRightLabelRoom(true);
        score->doLayout();
        const StaffLines* lines = score->firstMeasure()->staffLines(0);
        const auto head = paintHead(score, lines);
        for (int i = 0; i < 7; ++i) {
            const muse::String name(placement.names[i]);
            bool found = false;
            for (const auto& label : head.texts) {
                if (!label.text.startsWith(name)) {
                    continue;
                }
                found = true;
                if (i < 4) {
                    EXPECT_LT(label.ink.right(), head.dotColumnLeft) << name.toStdString();
                } else {
                    EXPECT_GT(label.ink.left(), head.dotColumnRight) << name.toStdString();
                    EXPECT_LT(label.ink.right(), head.clef.left());
                }
            }
            EXPECT_TRUE(found) << name.toStdString();
        }
        ASSERT_FALSE(lines->meloHeaderPitchTargets().empty());
        for (const auto& target : lines->meloHeaderPitchTargets()) {
            if (placement.tonicOnLeft) {
                EXPECT_GT(target.ink.left(), head.dotColumnRight);
                EXPECT_LT(target.ink.right(), head.clef.left());
            } else {
                EXPECT_LT(target.ink.right(), head.dotColumnLeft);
            }
        }
        delete score;
    }
}

TEST(MeloStaffTests, tonicPitchIndicatorsOpposeTheirScaleDotLabels)
{
    for (int rotation = 0; rotation < 7; ++rotation) {
        for (const auto mode : { MeloScaleDotLabelMode::Split, MeloScaleDotLabelMode::Left }) {
            for (double generator : { G12, G7, 719.0, G5 }) {
                SCOPED_TRACE(::testing::Message() << rotation << " mode " << int(mode) << " tuning " << generator);
                Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
                ASSERT_TRUE(score);
                StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
                st->setMeloStateJson(meloState(generator, rotation));
                st->setMeloScaleDotLabelMode(mode);
                st->setMeloScaleDotRightLabelRoom(true);
                score->doLayout();
                const StaffLines* lines = score->firstMeasure()->staffLines(0);
                const HeadPaint head = paintHead(score, lines);
                // Do, Re, Fa and So names are left; Mi, La and Ti are right.
                const bool nameLeft = mode == MeloScaleDotLabelMode::Left
                                      || rotation == 0 || rotation == 1 || rotation == 3 || rotation == 4;
                const bool crowded = mode == MeloScaleDotLabelMode::Split && generator >= 719.0
                                     && (rotation == 0 || rotation == 2 || rotation == 3 || rotation == 6);
                const bool pitchRight = crowded ? !nameLeft : nameLeft;
                ASSERT_FALSE(lines->meloHeaderPitchTargets().empty());
                for (const auto& target : lines->meloHeaderPitchTargets()) {
                    EXPECT_FALSE(target.label.contains(u":"));
                    if (pitchRight) {
                        EXPECT_GT(target.ink.left(), head.dotColumnRight);
                        EXPECT_LT(target.ink.right(), head.clef.left()) << "pitch indicator clears the crescent";
                    } else {
                        EXPECT_LT(target.ink.right(), head.dotColumnLeft);
                    }
                }
                delete score;
            }
        }
    }
}

TEST(MeloStaffTests, compactRightColumnCannotCoverTheNeighboringNoteName)
{
    std::unique_ptr<Score> score(ScoreRW::readScore(u"melostaff_data/collision.mscx"));
    ASSERT_TRUE(score);
    const double sp = score->style().spatium();
    muse::draw::Font font(u"Edwin", muse::draw::Font::Type::Text);
    font.setPointSizeF(9.0 * sp / score->style().defaultSpatium());
    const auto state = meloState(G12);
    const melo::StaffLabelSides sides(state, MeloScaleDotLabelMode::Split);
    // Ti immediately below Do. Vary rendered row spacing, not pitch.
    const std::vector<melo::LabeledDotStack> rows { { 0.0, { { 1, -2, u"Do", u"Do₁" } } },
        { -100.0, { { 0, 3, u"Ti", u"Ti₀" } } } };
    const auto layoutAt = [&](double distance) {
        return melo::staffLabelText(state, rows, rows.front(), sides, -2, u"D5", distance / 100.0,
                                    0.15 * sp, font, score->engravingFont(), sp / score->style().defaultSpatium());
    };
    const auto compact = layoutAt(0.6 * sp);
    EXPECT_TRUE(compact.pitchRight);
    EXPECT_EQ(compact.left, u"Do₁");
    EXPECT_EQ(compact.separatePitch, u"D5");
    EXPECT_GT(compact.pitchOffset, font.pointSizeF());
    const auto normal = layoutAt(4.0 * sp);
    EXPECT_TRUE(normal.pitchRight);
    EXPECT_EQ(normal.right, u"D5");
    EXPECT_TRUE(normal.separatePitch.isEmpty());
}

TEST(MeloStaffTests, tuningHeaderAndSystemMeasureNumberKeepSeparateInk)
{
    std::unique_ptr<Score> score(ScoreRW::readScore(u"melostaff_data/collision.mscx"));
    ASSERT_TRUE(score);
    StaffType* type = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(type && type->isMelo());
    type->setLineDistance(Spatium(0.5));
    type->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::None);
    score->style().set(Sid::showMeasureNumber, true);
    score->style().set(Sid::showMeasureNumberOne, true);
    score->style().set(Sid::measureNumberAlignToBarline, true);
    score->style().set(Sid::measureNumberHPlacement, AlignH::RIGHT);
    auto* measure = score->firstMeasure();
    measure->setMeasureNumberMode(MeasureNumberMode::SHOW);
    score->doLayout();
    const auto* lines = measure->staffLines(0);
    const auto head = paintHead(score.get(), lines);
    ASSERT_FALSE(head.tuningInk.isNull());
    const auto* number = measure->measureNumber(0);
    ASSERT_TRUE(number);
    EXPECT_LT(head.tuningInk.right() + lines->pagePos().x(), number->pageBoundingRect().left());
}

TEST(MeloStaffTests, nearUnisonPitchIndicatorsSitOutsideTheTonicName)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    const double sp = score->style().spatium();
    muse::draw::Font font(u"Edwin", muse::draw::Font::Type::Text);
    font.setPointSizeF(9.0 * sp / score->style().defaultSpatium());
    for (int rotation : { 0, 2, 3, 6 }) {
        for (double generator : { 719.0, G5 }) {
            SCOPED_TRACE(::testing::Message() << rotation << " tuning " << generator);
            const auto state = meloState(generator, rotation);
            melo::TonicPitchLabel tonic;
            ASSERT_TRUE(melo::tonicPitchLabel(state, tonic));
            std::vector<melo::LabeledDotStack> rows;
            ASSERT_TRUE(melo::scaleDotLabels(state, u"melo-canonical-solfa", rows, -100.0, 2500.0));
            bool checked = false;
            for (const auto& row : rows) {
                for (const auto& member : row.members) {
                    if (member.nGen != tonic.nGen) {
                        continue;
                    }
                    const melo::StaffLabelSides sides(state, MeloScaleDotLabelMode::Split);
                    const auto labels = melo::staffLabelText(state, rows, row, sides, tonic.nGen,
                                                             tonic.label, st->lineDistance().val() * sp
                                                             / StaffType::MELO_CENTS_PER_LINE_DISTANCE, 0.15 * sp,
                                                             font, score->engravingFont(), sp / score->style().defaultSpatium());
                    if (rotation == 2 || rotation == 6) {
                        EXPECT_TRUE(labels.pitchRight);
                        EXPECT_EQ(labels.right, member.label + u" " + tonic.label);
                        EXPECT_GT(labels.pitchOffset, 0.0);
                        const auto full = melo::pitchLabelLayout(labels.right, font, score->engravingFont());
                        const auto pitch = melo::pitchLabelLayout(tonic.label, font, score->engravingFont());
                        EXPECT_LE(labels.pitchOffset + pitch.inkBounds.right(), full.inkBounds.right() + 0.01);
                    } else {
                        EXPECT_FALSE(labels.pitchRight);
                        EXPECT_EQ(labels.left, tonic.label + u" " + member.label);
                        EXPECT_EQ(labels.pitchOffset, 0.0);
                    }
                    checked = true;
                }
            }
            EXPECT_TRUE(checked);
        }
    }
    delete score;
}

// Phase 4: ONE shared header-geometry calculation feeds layout, draw,
// and margin reservation. None reserves no label bands; Left reserves
// a left band only; Split reserves both; every band is positive when
// labels exist on that side.
TEST(MeloStaffTests, scaleDotLabelHeaderGeometryIsSharedAndModeAware)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());
    const double sp = score->style().spatium();

    st->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::None);
    auto none = st->meloHeaderGeometry(sp, sp);
    // Hiding note names still reserves space for the visible tonic pitch.
    EXPECT_GT(none.keyLabelAdvance, 0.0);
    EXPECT_EQ(none.leftLabelBand, 0.0);
    EXPECT_GT(none.rightLabelBand, 0.0);
    EXPECT_GT(none.headerWidth, 0.0);

    st->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Left);
    auto left = st->meloHeaderGeometry(sp, sp);
    EXPECT_GT(left.leftLabelBand, 0.0);
    EXPECT_GT(left.rightLabelBand, 0.0);
    EXPECT_GT(left.headerWidth, none.headerWidth);

    st->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Split);
    auto split = st->meloHeaderGeometry(sp, sp);
    EXPECT_GT(split.leftLabelBand, 0.0);
    EXPECT_GT(split.rightLabelBand, 0.0);
    delete score;
}

// Phase 4: the edge-collision opposite-side invariant, checked against
// REAL Kernel stack data (never assumed): at the 5-TET boundary every
// multi-member stack pairs a flat-side (nGen <= 0) member with a
// sharp-side (nGen > 0) member, so Split cannot label-collide where
// dots collide.
TEST(MeloStaffTests, edgeCollisionStacksAlwaysStraddleTheReSplit)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    melo::TuningController controller(score, 0);
    for (double g : { 720.0, 1200.0 * 4.0 / 7.0 + 0.0001 }) {
        ASSERT_TRUE(controller.beginPreview());
        ASSERT_TRUE(controller.preview(g));
        const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        std::vector<melo::LabeledDotStack> stacks;
        ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"melo-canonical-solfa", stacks, 0.0, 1200.0));
        ASSERT_FALSE(stacks.empty());
        for (const melo::LabeledDotStack& stack : stacks) {
            if (stack.members.size() < 2) {
                continue;
            }
            bool hasFlatSide = false, hasSharpSide = false;
            for (const melo::LabeledDotMember& member : stack.members) {
                (member.nGen <= 0 ? hasFlatSide : hasSharpSide) = true;
                EXPECT_FALSE(member.label.isEmpty());
            }
            EXPECT_TRUE(hasFlatSide && hasSharpSide)
                << "multi-member stack must straddle the Re split at g=" << g;
        }
        controller.cancel();
    }
    delete score;
}

// Phase 5 (labels FINAL §13): the labels-enabled controller sweep — the
// same shared controller, all three modes, per-tick semantic assertions
// and the latency floor. Gated by MELO_SWEEP=1 with artifacts in
// MELO_SWEEP_OUT (suffix -labels).
TEST(MeloStaffTests, labelsEnabledControllerSweepHasNoStaleLabels)
{
    const char* gate = std::getenv("MELO_SWEEP");
    if (!gate || muse::String::fromUtf8(gate) != u"1") {
        GTEST_SKIP() << "set MELO_SWEEP=1 to run the labels sweep";
    }
    const char* outDir = std::getenv("MELO_SWEEP_OUT");
    ASSERT_TRUE(outDir);

    const std::vector<muse::String> pieces
        = { u"collision", u"ode-to-joy", u"acc-chromatic", u"mode-change", u"grym",
            u"m5-mode", u"m5-key-up", u"m5-key-down", u"m5-scale", u"m5-key-mode", u"m5-syshead" };
    const MeloScaleDotLabelMode modes[]
        = { MeloScaleDotLabelMode::Left, MeloScaleDotLabelMode::Split, MeloScaleDotLabelMode::None };
    const char* modeNames[] = { "left", "split", "none" };

    for (const muse::String& piece : pieces) {
        Score* score = ScoreRW::readScore(u"melostaff_data/" + piece + u".mscx");
        ASSERT_TRUE(score);
        score->doLayout();
        StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        ASSERT_TRUE(st && st->isMelo());
        melo::TuningController controller(score, 0);

        std::ofstream sem(std::string(outDir) + "/" + piece.toStdString() + "-labels-semantics.jsonl");
        std::ofstream lat(std::string(outDir) + "/" + piece.toStdString() + "-labels-latency.txt");

        for (int m = 0; m < 3; ++m) {
            st->setMeloScaleDotLabelMode(modes[m]);
            std::vector<double> applied;
            ASSERT_TRUE(controller.beginPreview());
            // Warm-up round trip, then one captured round trip.
            for (int i = 0; i <= 80; ++i) {
                ASSERT_TRUE(controller.preview(680.0 + 0.5 * i));
            }
            std::vector<double> samples;
            for (int i = 0; i <= 160; ++i) {
                samples.push_back(i <= 80 ? 680.0 + 0.5 * i : 720.0 - 0.5 * (i - 80));
            }
            for (double g : samples) {
                ASSERT_TRUE(controller.preview(g));
                applied.push_back(controller.lastApplyMs());
                // No stale state: the metrics read back the applied g.
                double mg = 0.0, mp = 0.0;
                ASSERT_TRUE(melo::staffMetrics(st->meloStateJson(), mg, mp));
                ASSERT_NEAR(mg, g, 1e-9);
                // The selected grouping survives the applied tuning.
                const MeloScaleDotLabelMode resolved = st->meloScaleDotLabelMode();
                ASSERT_EQ(resolved, modes[m]);
                // Labels re-derive from the CURRENT state every tick.
                std::vector<melo::LabeledDotStack> stacks;
                ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"melo-canonical-solfa", stacks, 0.0, 1200.0));
                ASSERT_FALSE(stacks.empty());
                for (const melo::LabeledDotStack& stack : stacks) {
                    for (const melo::LabeledDotMember& member : stack.members) {
                        ASSERT_FALSE(member.label.isEmpty());
                    }
                }
                // Geometry agrees with the resolved mode (shared calc).
                const auto geom = st->meloHeaderGeometry(score->style().spatium(),
                                                         score->style().defaultSpatium());
                if (resolved == MeloScaleDotLabelMode::None) {
                    ASSERT_GT(geom.leftLabelBand + geom.rightLabelBand, 0.0);
                } else if (resolved == MeloScaleDotLabelMode::Left) {
                    ASSERT_GT(geom.leftLabelBand, 0.0);
                    ASSERT_GT(geom.rightLabelBand, 0.0);
                } else {
                    ASSERT_GT(geom.leftLabelBand + geom.rightLabelBand, 0.0);
                }
            }
            controller.cancel();
            std::sort(applied.begin(), applied.end());
            const size_t n = applied.size();
            lat << "piece=" << piece.toStdString() << " mode=" << modeNames[m]
                << " ticks=" << n
                << " median_ms=" << applied[n / 2]
                << " p95_ms=" << applied[n * 95 / 100]
                << " max_ms=" << applied[n - 1] << " dropped=0\n";
            EXPECT_LE(applied[n * 95 / 100], 33.3) << piece.toStdString() << " " << modeNames[m];
            // Deterministic semantic record at the boundaries per mode.
            for (double g : { G7, G12, G5 }) {
                ASSERT_TRUE(controller.beginPreview());
                ASSERT_TRUE(controller.preview(g));
                std::vector<melo::LabeledDotStack> stacks;
                ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"melo-canonical-solfa", stacks, 0.0, 1200.0));
                sem << "{\"mode\":\"" << modeNames[m] << "\",\"g\":"
                    << muse::String::number(g, 6).toStdString() << ",\"stacks\":[";
                bool firstStack = true;
                for (const melo::LabeledDotStack& stack : stacks) {
                    sem << (firstStack ? "" : ",") << "["
                        << muse::String::number(stack.cents, 4).toStdString();
                    for (const melo::LabeledDotMember& member : stack.members) {
                        sem << ",[" << member.nGen << ",\"" << member.label.toStdString() << "\"]";
                    }
                    sem << "]";
                    firstStack = false;
                }
                sem << "]}\n";
                controller.cancel();
            }
        }
        st->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Split);
        delete score;
    }
}

// M4 gate finding 1 (Jim, 2026-08-16): dragging a note above the stave
// grew the stack on every pointer move; the layout shifted the note
// under the pointer and the view auto-scrolled, so each move enlarged
// the next delta — a runaway until release. The frame is FROZEN for the
// duration of a drag (the dragged note may draw beyond the frozen stave
// as transient feedback) and re-derives exactly once on drop.
TEST(MeloStaffTests, frameStaysFrozenDuringNoteDragAndRederivesOnDrop)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const Segs base = frameOf(score);
    Note* top = highestMeloNote(score);
    ASSERT_TRUE(top);
    const double sp = score->style().spatium();

    EditData ed(nullptr);
    EngravingItem* dragged = top;
    dragged->startDrag(ed);
    // Simulate a vertical drag of ~three periods (36 staff spaces at
    // 100 cents per line distance), in steps, laying out after each as
    // the interaction does.
    for (int step = 1; step <= 6; ++step) {
        ed.evtDelta = PointF(0.0, -6.0 * sp);
        ed.moveDelta = PointF(0.0, -6.0 * sp * step);
        dragged->drag(ed);
        score->doLayout();
        EXPECT_TRUE(sameFrame(frameOf(score), base))
            << "frame must not change mid-drag (step " << step << ")";
    }
    dragged->endDrag(ed);
    score->doLayout();
    const Segs dropped = frameOf(score);
    EXPECT_FALSE(sameFrame(dropped, base)) << "frame must re-derive on drop";
    EXPECT_GT(dropped.size(), base.size());
    EXPECT_TRUE(sameFrame(dropped, kernelFrameFor(score))) << "fork frame != Kernel after drop";
    delete score;
}

// M4 gate finding 1, second round (Jim, 2026-08-16): the runaway was the
// NOTE, not the frame — the JiMS drag applied the total pointer offset
// to the note's CURRENT cents, so every drag event (even with the
// pointer still) compounded the move. The drag must anchor at the cents
// captured at drag start, like stock MuseScore anchors at the start line.
TEST(MeloStaffTests, noteDragAnchorsAtStartCentsAndNeverCompounds)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    Note* top = highestMeloNote(score);
    ASSERT_TRUE(top);
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    const double sp = score->style().spatium();
    const int nPer0 = top->meloNPer();
    const int nGen0 = top->meloNGen();
    double c0 = 0.0;
    ASSERT_TRUE(melo::noteCentsAboveExtentLower(st->meloStateJson(), nPer0, nGen0, c0));

    EditData ed(nullptr);
    EngravingItem* dragged = top;
    dragged->startDrag(ed);
    // One period up = 12 line distances = 12 sp at 100 cents per line.
    ed.evtDelta = PointF(0.0, -12.0 * sp);
    ed.moveDelta = PointF(0.0, -12.0 * sp);
    dragged->drag(ed);
    score->doLayout();
    const int nPer1 = top->meloNPer();
    const int nGen1 = top->meloNGen();
    double c1 = 0.0;
    ASSERT_TRUE(melo::noteCentsAboveExtentLower(st->meloStateJson(), nPer1, nGen1, c1));
    EXPECT_NEAR(c1 - c0, 1200.0, 60.0) << "first event moves the note about one period";

    // Five more events with the SAME total offset and no pointer motion:
    // the note must stay put.
    for (int i = 0; i < 5; ++i) {
        ed.evtDelta = PointF(0.0, 0.0);
        ed.moveDelta = PointF(0.0, -12.0 * sp);
        dragged->drag(ed);
        score->doLayout();
        EXPECT_EQ(top->meloNPer(), nPer1) << "event " << i << " compounded the drag (nPer)";
        EXPECT_EQ(top->meloNGen(), nGen1) << "event " << i << " compounded the drag (nGen)";
    }
    // Dragging back to zero offset returns to the start identity.
    ed.moveDelta = PointF(0.0, 0.0);
    dragged->drag(ed);
    score->doLayout();
    EXPECT_EQ(top->meloNPer(), nPer0);
    EXPECT_EQ(top->meloNGen(), nGen0);
    dragged->endDrag(ed);
    delete score;
}

TEST(MeloStaffTests, draggingBelowExtentKeepsTheOriginalCentsOrigin)
{
    std::unique_ptr<Score> score(ScoreRW::readScore(u"melostaff_data/collision.mscx"));
    ASSERT_TRUE(score);
    score->doLayout();
    Note* note = highestMeloNote(score.get());
    ASSERT_TRUE(note);
    const int startPer = note->meloNPer();
    const int startGen = note->meloNGen();
    const int startPitch = note->pitch();
    const double sp = score->style().spatium();
    EditData ed(nullptr);
    EngravingItem* dragged = note;
    dragged->startDrag(ed);
    for (int event = 0; event < 4; ++event) {
        ed.evtDelta = PointF(0.0, event == 0 ? 36.0 * sp : 0.0);
        ed.moveDelta = PointF(0.0, 36.0 * sp);
        dragged->drag(ed);
        score->doLayout();
        EXPECT_EQ(note->meloNPer(), startPer - 3) << "event " << event;
        EXPECT_EQ(note->meloNGen(), startGen) << "event " << event;
        EXPECT_EQ(note->pitch(), startPitch - 36) << "event " << event;
    }
    ed.moveDelta = PointF(0.0, 0.0);
    dragged->drag(ed);
    EXPECT_EQ(note->meloNPer(), startPer);
    EXPECT_EQ(note->meloNGen(), startGen);
    EXPECT_EQ(note->pitch(), startPitch);
    dragged->endDrag(ed);
}

// M4 gate finding 4 (Jim, 2026-08-16): Cmd-Z after a drag did nothing.
// The drag's undo record covered PITCH/TPC but not the JiMS lattice
// identity the MeloStaff actually draws. Undo must restore identity AND
// the stave stack; redo must re-apply both.
TEST(MeloStaffTests, dragIsUndoableIncludingLatticeIdentityAndFrame)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/collision.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const Segs base = frameOf(score);
    Note* top = highestMeloNote(score);
    ASSERT_TRUE(top);
    const int nPer0 = top->meloNPer(), nGen0 = top->meloNGen();
    const int pitch0 = top->pitch();
    const double sp = score->style().spatium();

    EditData ed(nullptr);
    EngravingItem* dragged = top;
    score->startCmd(TranslatableString::untranslatable("MeloPresto test drag"));
    dragged->startDrag(ed);
    ed.evtDelta = PointF(0.0, -24.0 * sp);
    ed.moveDelta = PointF(0.0, -24.0 * sp);      // two periods up
    dragged->drag(ed);
    dragged->endDrag(ed);
    score->endCmd();
    score->doLayout();
    ASSERT_NE(top->meloNPer(), nPer0) << "the drag must have moved the note";
    const int nPer1 = top->meloNPer(), nGen1 = top->meloNGen();
    const Segs grown = frameOf(score);
    ASSERT_FALSE(sameFrame(grown, base));

    score->undoRedo(true, nullptr);
    score->doLayout();
    EXPECT_EQ(top->meloNPer(), nPer0) << "undo must restore the lattice identity";
    EXPECT_EQ(top->meloNGen(), nGen0);
    EXPECT_EQ(top->pitch(), pitch0);
    EXPECT_TRUE(sameFrame(frameOf(score), base)) << "undo must restore the stave stack";

    score->undoRedo(false, nullptr);
    score->doLayout();
    EXPECT_EQ(top->meloNPer(), nPer1) << "redo must re-apply the drag";
    EXPECT_EQ(top->meloNGen(), nGen1);
    EXPECT_TRUE(sameFrame(frameOf(score), grown));
    delete score;
}

// Milestone 4 Phase 5: a wide melody (several stacked segments) swept
// through the tuning controller with labels enabled. Every tick: the
// Kernel frame derivation succeeds, every note is contained by the
// returned frame, the fork frame equals the Kernel's answer for the
// current state (a changed state never reuses a stale frame), no
// ledger element exists, labels stay populated, every system reports
// the same frame, and p95 apply latency stays within the floor.
TEST(MeloStaffTests, wideMelodyControllerSweepKeepsFrameValidAndFast)
{
    const char* gate = std::getenv("MELO_SWEEP");
    if (!gate || muse::String::fromUtf8(gate) != u"1") {
        GTEST_SKIP() << "set MELO_SWEEP=1 to run the M4 wide-melody sweep";
    }
    const char* outDir = std::getenv("MELO_SWEEP_OUT");
    ASSERT_TRUE(outDir);

    for (const muse::String& piece : { muse::String(u"collision"), muse::String(u"grym") }) {
        Score* score = ScoreRW::readScore(u"melostaff_data/" + piece + u".mscx");
        ASSERT_TRUE(score);
        score->doLayout();
        StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
        ASSERT_TRUE(st && st->isMelo());
        st->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Split);

        // Widen: push the highest note up two periods so the frame needs
        // a whole middle stave plus a partial edge (patent cut rule).
        Note* top = highestMeloNote(score);
        ASSERT_TRUE(top);
        shiftNotePeriods(score, top, +2);
        ASSERT_GE(frameOf(score).size(), 3u) << piece.toStdString() << ": expected a stacked frame";

        std::ofstream sem(std::string(outDir) + "/" + piece.toStdString() + "-m4-frame-semantics.jsonl");
        std::ofstream lat(std::string(outDir) + "/" + piece.toStdString() + "-m4-frame-latency.txt");

        melo::TuningController controller(score, 0);
        std::vector<double> applied;
        ASSERT_TRUE(controller.beginPreview());
        for (int i = 0; i <= 80; ++i) {                    // warm-up
            ASSERT_TRUE(controller.preview(680.0 + 0.5 * i));
        }
        std::vector<double> samples;
        for (int i = 0; i <= 160; ++i) {
            samples.push_back(i <= 80 ? 680.0 + 0.5 * i : 720.0 - 0.5 * (i - 80));
        }
        for (double g : samples) {
            ASSERT_TRUE(controller.preview(g));
            applied.push_back(controller.lastApplyMs());
            score->doLayout();
            const Segs frame = frameOf(score);
            ASSERT_FALSE(frame.empty()) << piece.toStdString() << " g=" << g << ": frame derivation failed";
            ASSERT_TRUE(sameFrame(frame, kernelFrameFor(score))) << piece.toStdString() << " g=" << g
                                                                 << ": fork frame != Kernel (stale?)";
            // Every note inside the returned frame.
            for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
                 seg = seg->next1(SegmentType::ChordRest)) {
                EngravingItem* el = seg->element(0);
                if (!el || !el->isChord()) {
                    continue;
                }
                for (Note* n : toChord(el)->notes()) {
                    double c = 0.0;
                    ASSERT_TRUE(melo::noteCentsAboveExtentLower(st->meloStateJson(), n->meloNPer(), n->meloNGen(), c));
                    ASSERT_GE(c, frame.front().lowerCents - EPS) << piece.toStdString() << " g=" << g;
                    ASSERT_LE(c, frame.back().upperCents + EPS) << piece.toStdString() << " g=" << g;
                }
            }
            ASSERT_EQ(ledgerLineCountOnStaff0(score), 0u) << piece.toStdString() << " g=" << g;
            std::vector<melo::LabeledDotStack> stacks;
            ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"melo-canonical-solfa", stacks, 0.0, 1200.0));
            ASSERT_FALSE(stacks.empty());
            for (System* sys : score->systems()) {
                Measure* m = sys->firstMeasure();
                if (m) {
                    ASSERT_TRUE(sameFrame(score->staff(0)->staffType(m->tick())->meloFrameSegments(), frame));
                }
            }
            sem << "{\"g\":" << g << ",\"segments\":[";
            for (size_t i = 0; i < frame.size(); ++i) {
                sem << (i ? "," : "") << "[" << frame[i].lowerCents << "," << frame[i].upperCents
                    << "," << (frame[i].whole ? "true" : "false") << "]";
            }
            sem << "],\"ledgers\":0}\n";
        }
        controller.cancel();
        std::sort(applied.begin(), applied.end());
        const double p95 = applied[size_t(applied.size() * 0.95)];
        const double median = applied[applied.size() / 2];
        lat << "piece=" << piece.toStdString() << " ticks=" << applied.size()
            << " median_ms=" << median << " p95_ms=" << p95 << " max_ms=" << applied.back() << "\n";
        EXPECT_LE(p95, 33.3) << piece.toStdString() << ": p95 apply latency floor breached with live frame derivation";
        delete score;
    }
}

// Milestone 4 Phase 5 evidence writer (env-gated): produces the render
// scenario scores through ordinary edits so the CLI can render each in
// clean directories — empty staff, growth above, growth below, boundary
// crossing (whole middle + partial edge), and shrink after growth.
TEST(MeloStaffTests, m4WriteRenderScenarios)
{
    const char* gate = std::getenv("MELO_M4_SCENARIOS");
    if (!gate || muse::String::fromUtf8(gate) != u"1") {
        GTEST_SKIP() << "set MELO_M4_SCENARIOS=1 (and MELO_SWEEP_OUT) to write the M4 render scenarios";
    }
    const char* outDir = std::getenv("MELO_SWEEP_OUT");
    ASSERT_TRUE(outDir);
    const muse::String out = muse::String::fromUtf8(outDir);

    auto fresh = []() {
        Score* s = ScoreRW::readScore(u"melostaff_data/collision.mscx");
        s->doLayout();
        return s;
    };
    // 1. empty staff
    {
        Score* score = fresh();
        score->startCmd(TranslatableString::untranslatable("MeloPresto scenario"));
        std::vector<Chord*> chords;
        for (Segment* seg = score->firstSegment(SegmentType::ChordRest); seg;
             seg = seg->next1(SegmentType::ChordRest)) {
            for (track_idx_t track = 0; track < VOICES; ++track) {
                EngravingItem* el = seg->element(track);
                if (el && el->isChord()) {
                    chords.push_back(toChord(el));
                }
            }
        }
        for (Chord* c : chords) {
            score->deleteItem(c);
        }
        score->endCmd();
        score->doLayout();
        ASSERT_EQ(frameOf(score).size(), 1u);
        ASSERT_TRUE(ScoreRW::saveScore(score, out + u"/m4-empty.mscx"));
        delete score;
    }
    // 2. growth above (+2 periods on the highest note)
    {
        Score* score = fresh();
        shiftNotePeriods(score, highestMeloNote(score), +2);
        ASSERT_GE(frameOf(score).size(), 3u);
        ASSERT_TRUE(ScoreRW::saveScore(score, out + u"/m4-grow-above.mscx"));
        delete score;
    }
    // 3. growth below (-2 periods on the highest note)
    {
        Score* score = fresh();
        shiftNotePeriods(score, highestMeloNote(score), -2);
        ASSERT_GE(frameOf(score).size(), 2u);
        ASSERT_TRUE(ScoreRW::saveScore(score, out + u"/m4-grow-below.mscx"));
        delete score;
    }
    // 4. boundary crossing: +1 period (top note lands one octave up:
    // whole middle stave + partial edge per the cut rule)
    {
        Score* score = fresh();
        shiftNotePeriods(score, highestMeloNote(score), +1);
        const Segs f = frameOf(score);
        ASSERT_GE(f.size(), 2u);
        ASSERT_TRUE(ScoreRW::saveScore(score, out + u"/m4-cross-boundary.mscx"));
        delete score;
    }
    // 5. shrink: grow +2 then delete that chord
    {
        Score* score = fresh();
        Note* top = highestMeloNote(score);
        shiftNotePeriods(score, top, +2);
        score->startCmd(TranslatableString::untranslatable("MeloPresto scenario"));
        score->deleteItem(top->chord());
        score->endCmd();
        score->doLayout();
        ASSERT_TRUE(ScoreRW::saveScore(score, out + u"/m4-shrink.mscx"));
        delete score;
    }
}

// ---------------------------------------------------------------------
// Milestone 5 — change indicators (owner notation rulings 2026-08-16).
// The fork transports and paints the Kernel's terrain; these tests pin
// transport fidelity, mid-system-only reservation, shared geometry, and
// per-piece semantic records.
// ---------------------------------------------------------------------
namespace {
const StaffTypeChange* m5ChangeAt(Score* score, int measureNo)
{
    Measure* m = score->firstMeasure();
    for (int i = 1; m && i < measureNo; ++i) {
        m = m->nextMeasure();
    }
    return m ? melo::changeCarrier(m, 0) : nullptr;
}

Measure* m5Measure(Score* score, int measureNo)
{
    Measure* m = score->firstMeasure();
    for (int i = 1; m && i < measureNo; ++i) {
        m = m->nextMeasure();
    }
    return m;
}
}

TEST(MeloStaffTests, tonicPitchLabelTransportPreservesMusicalAccidentalSymbols)
{
    muse::String configuration = test::configuration(meloState(G12));
    muse::String root, error;
    ASSERT_TRUE(melo::defaultReferenceTimeline(root, error));
    root.replace(u"\"step\":\"D\"", u"\"step\":\"F\"");
    root.replace(u"\"octave\":4", u"\"octave\":3");
    const muse::String state = test::canonicalRequest(configuration, root);
    melo::TonicPitchLabel label;
    ASSERT_TRUE(melo::tonicPitchLabel(state, label));
    EXPECT_EQ(label.label, u"E♭3");
}

TEST(MeloStaffTests, pitchLabelRendererSelectsProperMusicSymbolsForEveryAccidental)
{
    const std::pair<muse::String, SymId> cases[] = {
        { u"E♭3", SymId::accidentalFlat },
        { u"F♯4", SymId::accidentalSharp },
        { u"E𝄫3", SymId::accidentalDoubleFlat },
        { u"F𝄪4", SymId::accidentalDoubleSharp },
    };
    for (const auto& [label, expected] : cases) {
        const melo::PitchLabelParts parts = melo::pitchLabelParts(label + u" La");
        EXPECT_EQ(parts.beforeAccidental, label.left(1));
        EXPECT_EQ(parts.accidental, expected);
        EXPECT_EQ(parts.afterAccidental, label.mid(label.size() - 1) + u" La");
    }
}

// (a) Transport: the worked example round-trips through the fork wrapper
// with kinds, endpoints, labels, direction, and trumps intact.
TEST(MeloStaffTests, changeIndicatorTransportCarriesTheKernelTerrainVerbatim)
{
    muse::String root, error;
    const muse::String at = u"{\"numerator\":1,\"denominator\":1}";
    ASSERT_TRUE(melo::editRelativeKey(meloState(G12), at, u"{\"nPer\":-1,\"nGen\":3}", root, error));
    const muse::String oldS = test::canonicalRequest(test::configuration(meloState(G12)), root);
    const muse::String newS = test::canonicalRequest(test::configuration(meloState(G12, 5)), root, at);
    melo::ChangeIndicator model;
    ASSERT_TRUE(melo::changeIndicator(oldS, newS, u"melo-canonical-solfa", model));
    ASSERT_EQ(model.kinds.size(), 2u);
    EXPECT_EQ(model.kinds[0], u"key");
    EXPECT_EQ(model.kinds[1], u"mode");
    ASSERT_EQ(model.arrows.size(), 1u);
    EXPECT_EQ(model.arrows[0].kind, u"key");
    EXPECT_TRUE(model.arrows[0].up);
    EXPECT_EQ(model.arrows[0].trumps, u"mode");
    EXPECT_EQ(model.arrows[0].from.label, u"Do");
    EXPECT_EQ(model.arrows[0].to.label, u"La");
    ASSERT_EQ(model.tonicIndicators.size(), 2u);
    EXPECT_EQ(model.tonicIndicators[0].label, u"Do");
    EXPECT_EQ(model.tonicIndicators[1].label, u"La");
    EXPECT_EQ(model.dotStacks.size(), 2u);
    // Same state: empty model. Malformed: failure, no partial data.
    melo::ChangeIndicator same;
    ASSERT_TRUE(melo::changeIndicator(oldS, oldS, u"melo-canonical-solfa", same));
    EXPECT_TRUE(same.empty());
    model.arrows.clear();
    ASSERT_TRUE(melo::changeIndicator(oldS, newS, u"melo-canonical-solfa", same));
    ASSERT_EQ(same.arrows.size(), 1u);
    EXPECT_EQ(same.arrows[0].to.label, u"La");
    melo::ChangeIndicator bad;
    EXPECT_FALSE(melo::changeIndicator(u"{nope", newS, u"melo-canonical-solfa", bad));
    melo::ConnectorGlyph head;
    ASSERT_TRUE(melo::connectorGlyph(head));
    // Owner ruling at the gate (2026-08-16): heavier than the tonic
    // indicator's 10-cent pen, with a large head.
    EXPECT_GT(head.penCents, 10.0);
    EXPECT_GE(head.headHeightCents, 100.0);
}

// (b) Mid-system only: the collision-based pieces carry their change at
// measure 2 (same system) -> indicator + reserved terrain; the grym piece
// changes at measure 6 (a system head) -> no indicator, no reservation.
TEST(MeloStaffTests, changeIndicatorIsReservedMidSystemOrCourtesyAtSystemEnd)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/m5-mode.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    Measure* m2 = m5Measure(score, 2);
    ASSERT_TRUE(m2 && m5ChangeAt(score, 2));
    ASSERT_TRUE(m2->system() && m2->system()->firstMeasure() != m2) << "fixture must be mid-system";
    melo::ChangeIndicator model;
    const StaffType* st = nullptr;
    ASSERT_TRUE(melo::midSystemChangeIndicator(m2, 0, model, &st));
    EXPECT_EQ(model.kinds.size(), 1u);
    EXPECT_EQ(model.kinds[0], u"mode");
    EXPECT_TRUE(model.dotStacks.empty()) << "pure mode change shows no dots";
    EXPECT_EQ(model.tonicIndicators.size(), 2u);
    ASSERT_EQ(model.arrows.size(), 1u);
    EXPECT_FALSE(model.arrows[0].up) << "Do->La: fewest degrees is down";
    const double sp = score->style().spatium();
    const double want = melo::changeTerrainGeometry(st, sp, score->style().defaultSpatium(), model).changeTerrainWidth;
    EXPECT_GT(want, 0.0);
    EXPECT_NEAR(melo::changeTerrainWidth(m2), want, 1e-9) << "reservation = the ONE shared calculation";
    // The first note of measure 2 sits at least the terrain width after the measure start.
    Segment* firstCR = m2->first(SegmentType::ChordRest);
    ASSERT_TRUE(firstCR);
    EXPECT_GE(firstCR->x(), want - 1e-6) << "terrain reserved before the first segment";
    delete score;

    Score* head = ScoreRW::readScore(u"melostaff_data/m5-syshead.mscx");
    ASSERT_TRUE(head);
    head->doLayout();
    Measure* m6 = m5Measure(head, 6);
    ASSERT_TRUE(m6 && m5ChangeAt(head, 6));
    ASSERT_TRUE(m6->system());
    Measure* m5 = m5Measure(head, 5);
    ASSERT_TRUE(m5 && m5->system());
    // Owner ruling 2026-08-16 (option 1a): a change at a system head is
    // indicated COURTESY-style at the END of the preceding system's last
    // measure (added stroke left, the closing barline right); a mid-system
    // change gets the measure-start terrain. Exactly one of the two applies,
    // whichever break the layout settles on (the courtesy reservation itself
    // may move the break, as MuseScore's own courtesy signatures can).
    const bool headCase = m6->system()->firstMeasure() == m6;
    melo::ChangeIndicator mid;
    melo::ChangeIndicator courtesy;
    const StaffType* oldSt = nullptr;
    const bool haveMid = melo::midSystemChangeIndicator(m6, 0, mid);
    const bool haveCourtesy = melo::courtesyChangeIndicator(m5, 0, courtesy, &oldSt);
    EXPECT_EQ(haveMid, !headCase) << "mid-system terrain iff the change measure is not a system head";
    EXPECT_EQ(haveCourtesy, headCase) << "courtesy terrain iff the change measure starts a system";
    if (headCase) {
        EXPECT_EQ(melo::changeTerrainWidth(m6), 0.0);
        ASSERT_TRUE(m5->system()->lastMeasure() == m5);
        EXPECT_EQ(courtesy.kinds.size(), 1u);
        EXPECT_EQ(courtesy.kinds[0], u"mode");
        ASSERT_EQ(courtesy.arrows.size(), 1u);
        EXPECT_TRUE(courtesy.arrows[0].up) << "La-mode -> Do-mode: 2 degrees up";
        EXPECT_EQ(courtesy.arrows[0].to.periodOffset, 1) << "Do lifted to the upper Do-line";
        const double want5 = oldSt->meloHeaderGeometry(head->style().spatium(), head->style().defaultSpatium()).changeTerrainWidth;
        EXPECT_NEAR(melo::courtesyTerrainWidth(m5), want5, 1e-9);
    } else {
        EXPECT_EQ(melo::courtesyTerrainWidth(m5), 0.0);
        EXPECT_GT(melo::changeTerrainWidth(m6), 0.0);
        ASSERT_EQ(mid.arrows.size(), 1u);
        EXPECT_TRUE(mid.arrows[0].up);
        EXPECT_EQ(mid.arrows[0].to.periodOffset, 1);
    }
    // No courtesy on a measure whose successor carries no change.
    melo::ChangeIndicator noc;
    EXPECT_FALSE(melo::courtesyChangeIndicator(m5Measure(head, 3), 0, noc));
    delete head;
}

// (c) Semantic records per piece: the Kernel model each fixture yields
// (kinds, glyph counts, arrow direction/precedence) — the owner rules.
TEST(MeloStaffTests, changeIndicatorSemanticsPerFixtureMatchTheOwnerRules)
{
    struct Case {
        const char16_t* piece;
        std::vector<muse::String> kinds;
        size_t dots;
        size_t tonics;
        size_t arrows;
        bool firstUp;
        muse::String trumps;
    };
    const std::vector<Case> cases = {
        { u"m5-mode",     { u"mode" },          0, 2, 1, false, u"" },
        { u"m5-key-up",   { u"key" },           2, 0, 1, true,  u"" },
        { u"m5-key-down", { u"key" },           2, 0, 1, false, u"" },
        { u"m5-scale",    { u"scale" },         7, 1, 0, true,  u"" },
        { u"m5-key-mode", { u"key", u"mode" },  2, 2, 1, true,  u"mode" },
    };
    for (const Case& c : cases) {
        Score* score = ScoreRW::readScore(muse::String(u"melostaff_data/") + c.piece + u".mscx");
        ASSERT_TRUE(score) << muse::String(c.piece).toStdString();
        score->doLayout();
        Measure* m2 = m5Measure(score, 2);
        melo::ChangeIndicator model;
        ASSERT_TRUE(melo::midSystemChangeIndicator(m2, 0, model)) << muse::String(c.piece).toStdString();
        EXPECT_EQ(model.kinds, c.kinds) << muse::String(c.piece).toStdString();
        EXPECT_EQ(model.dotStacks.size(), c.dots) << muse::String(c.piece).toStdString();
        EXPECT_EQ(model.tonicIndicators.size(), c.tonics) << muse::String(c.piece).toStdString();
        ASSERT_EQ(model.arrows.size(), c.arrows) << muse::String(c.piece).toStdString();
        if (c.arrows) {
            EXPECT_EQ(model.arrows[0].up, c.firstUp) << muse::String(c.piece).toStdString();
            EXPECT_EQ(model.arrows[0].trumps, c.trumps) << muse::String(c.piece).toStdString();
        }
        // Semantic record.
        const char* outDir = std::getenv("MELO_M5_OUT");
        if (outDir) {
            std::ofstream rec(std::string(outDir) + "/" + muse::String(c.piece).toStdString() + "-m5-semantics.json");
            rec << "{\"piece\":\"" << muse::String(c.piece).toStdString() << "\",\"kinds\":[";
            for (size_t i = 0; i < model.kinds.size(); ++i) {
                rec << (i ? "," : "") << "\"" << model.kinds[i].toStdString() << "\"";
            }
            rec << "],\"dot_stacks\":" << model.dotStacks.size() << ",\"tonic_indicators\":" << model.tonicIndicators.size()
                << ",\"arrows\":[";
            for (size_t i = 0; i < model.arrows.size(); ++i) {
                const melo::ChangeArrow& a = model.arrows[i];
                rec << (i ? "," : "") << "{\"kind\":\"" << a.kind.toStdString() << "\",\"from\":\"" << a.from.label.toStdString()
                    << "\",\"to\":\"" << a.to.label.toStdString() << "\",\"up\":" << (a.up ? "true" : "false")
                    << ",\"trumps\":\"" << a.trumps.toStdString() << "\"}";
            }
            rec << "]}\n";
        }
        delete score;
    }
}

TEST(MeloStaffTests, presetIdentitySurvivesTheStaffTypeLookup)
{
    const StaffType* melo = StaffType::preset(StaffTypes::MELO_12TET);
    ASSERT_NE(melo, nullptr);
    ASSERT_TRUE(melo->isMelo());
    EXPECT_TRUE(melo->meloJiLines());
    EXPECT_EQ(melo->type(), StaffTypes::MELO_12TET);
    EXPECT_NE(melo->type(), StaffType::preset(StaffTypes::STANDARD)->type());
    EXPECT_EQ(StaffType::preset(melo->type())->name(), melo->name());
    EXPECT_EQ(melo->name(), u"MeloPresto Staff 12-edo");
    EXPECT_EQ(melo->xmlName(), u"melo12tet");
    EXPECT_EQ(StaffType::presetFromXmlName(u"melo12tet"), melo);
}

TEST(MeloStaffTests, guideColorDefaultsPreserveTheExistingPaletteAndAreStyleValues)
{
    MStyle style;
    EXPECT_EQ(style.value(Sid::meloDoLineColor).value<muse::draw::Color>(), muse::draw::Color(224, 48, 48));
    EXPECT_EQ(style.value(Sid::meloMidFrameLineColor).value<muse::draw::Color>(), muse::draw::Color(224, 192, 32));
    EXPECT_EQ(style.value(Sid::meloJiLimit3Color).value<muse::draw::Color>(), muse::draw::Color(144, 64, 192));
    EXPECT_EQ(style.value(Sid::meloJiLimit5Color).value<muse::draw::Color>(), muse::draw::Color(32, 144, 64));
    EXPECT_EQ(style.value(Sid::meloJiLimit7Color).value<muse::draw::Color>(), muse::draw::Color(32, 96, 208));
    EXPECT_EQ(style.value(Sid::meloJiLimit11Color).value<muse::draw::Color>(), muse::draw::Color(64, 168, 224));
    style.set(Sid::meloDoLineColor, muse::draw::Color(10, 20, 30));
    EXPECT_EQ(style.value(Sid::meloDoLineColor).value<muse::draw::Color>(), muse::draw::Color(10, 20, 30));
    EXPECT_FALSE(style.isDefault(Sid::meloDoLineColor));
}

// Room for names on the right of the scale dots (owner request 2026-11-26):
// fork-owned StaffType presentation state like the scale-dot label mode. Off
// by default, written as its own tag only when on, read back, part of staff
// type equality, never in the Kernel state.
TEST(MeloStaffTests, scaleDotRightLabelRoomDefaultsPersistsAndStaysOutOfKernelState)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());
    EXPECT_FALSE(st->meloScaleDotRightLabelRoom());

    auto saved = [&](const muse::String& path) {
        EXPECT_TRUE(ScoreRW::saveScore(score, path));
        std::ifstream in(path.toStdString());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const muse::String offPath = u"melo_right_label_room_off.mscx";
    EXPECT_EQ(saved(offPath).find("meloScaleDotRightLabelRoom"), std::string::npos);

    st->setMeloScaleDotRightLabelRoom(true);
    const muse::String onPath = u"melo_right_label_room_on.mscx";
    EXPECT_NE(saved(onPath).find("<meloScaleDotRightLabelRoom>1</meloScaleDotRightLabelRoom>"), std::string::npos);
    EXPECT_EQ(st->meloStateJson().toStdString().find("Room"), std::string::npos);

    Score* on = ScoreRW::readScore(onPath, true);
    ASSERT_TRUE(on);
    EXPECT_TRUE(on->staff(0)->staffType(Fraction(0, 1))->meloScaleDotRightLabelRoom());
    EXPECT_EQ(on->staff(0)->staffType(Fraction(0, 1))->meloStateJson(), st->meloStateJson());
    delete on;
    Score* off = ScoreRW::readScore(offPath, true);
    ASSERT_TRUE(off);
    EXPECT_FALSE(off->staff(0)->staffType(Fraction(0, 1))->meloScaleDotRightLabelRoom());
    delete off;

    StaffType a(*st), b(*st);
    b.setMeloScaleDotRightLabelRoom(false);
    EXPECT_FALSE(a == b);
    b.setMeloScaleDotRightLabelRoom(true);
    EXPECT_TRUE(a == b);
    delete score;
}

// With the optional room off, reserve the widest label in each fixed column.
// Every part of the header is accounted for without colliding with the clef.
TEST(MeloStaffTests, scaleDotRightLabelRoomOffReservesFixedColumns)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());
    ASSERT_FALSE(st->meloScaleDotRightLabelRoom());
    melo::TuningController controller(score, 0);
    ASSERT_TRUE(controller.beginPreview());
    for (double g : { G12, G31, G7, G5 }) {
        ASSERT_TRUE(controller.preview(g));
        const Measure* measure = score->firstMeasure();
        const StaffLines* lines = measure->staffLines(0);
        const double sp = lines->spatium();
        const auto& view = st->meloFrameView(score, 0, measure->system());
        const StaffType::MeloHeaderGeometry geometry = st->meloHeaderGeometry(sp, score->style().defaultSpatium(), &view,
                                                                              score->staff(0));
        EXPECT_EQ(st->meloScaleDotLabelMode(), MeloScaleDotLabelMode::Split);
        EXPECT_GT(geometry.rightLabelBand, 0.25 * sp);
        EXPECT_NEAR(geometry.headerWidth, 0.3 * sp + geometry.clefRx + 2.0 * geometry.headerIndicatorW + geometry.leftLabelBand
                    + geometry.rightLabelBand + geometry.braceWidth, EPS) << "at " << g;
        const HeadPaint head = paintHead(score, lines);
        EXPECT_NEAR(head.clef.left(), lines->pos().x() - 0.3 * sp - geometry.clefRx, EPS);
        for (const auto& text : head.texts) {
            EXPECT_GE(text.ink.left(), head.dotColumnLeft - geometry.headerIndicatorW - geometry.leftLabelBand - sp);
        }
    }
    controller.cancel();
    delete score;
}

// With the setting on, on a one-octave Do-bounded staff: at both ends of the
// valid tuning range (720 cents, where Mi joins Fa and Ti joins Do, and
// 685.714 cents) no text written on the right of the scale dots reaches the
// crescent clef's box; the dot column keeps one distance from the clef, and
// one place on the page, at 700, 696.774, 685.714 and 720 cents; and the
// staff lines, the clef, the time signature and the first note stand where
// they stand with the setting off, the whole head moved right by the room.
TEST(MeloStaffTests, scaleDotRightLabelRoomKeepsRightHandNamesOffTheCrescentClef)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    score->doLayout();
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(st && st->isMelo());
    melo::TuningController controller(score, 0);
    ASSERT_TRUE(controller.beginPreview());

    struct Stand {
        double room = 0.0;                // the band right of the dots
        double headerWidth = 0.0;
        double dotToClef = 0.0;           // dot column to the clef's leftmost extent
        double dotOnPage = 0.0;           // dot column, page abscissa
        double measureOnPage = 0.0;
        double leftMargin = 0.0;
        double headLeft = 0.0;            // the staff lines' box, left edge, in the measure
        muse::RectF clef;
        double timeSigX = 0.0;
        double firstNoteX = 0.0;
    };
    auto stand = [&](double g, bool on, HeadPaint* paint = nullptr) {
        EXPECT_TRUE(controller.preview(g));
        setRightLabelRoom(score, on);
        const Measure* measure = score->firstMeasure();
        const StaffLines* lines = measure->staffLines(0);
        const auto& view = st->meloFrameView(score, 0, measure->system());
        const StaffType::MeloHeaderGeometry geometry
            = st->meloHeaderGeometry(lines->spatium(), score->style().defaultSpatium(), &view, score->staff(0));
        const HeadPaint head = paintHead(score, lines);
        EXPECT_GT(head.dots, 0);
        EXPECT_FALSE(head.clef.isNull());
        Stand out;
        out.room = geometry.rightLabelBand;
        out.headerWidth = geometry.headerWidth;
        out.dotToClef = head.clef.left() - head.dotColumnLeft;
        out.dotOnPage = lines->pagePos().x() + head.dotColumnLeft;
        out.measureOnPage = lines->pagePos().x();
        out.leftMargin = measure->system()->leftMargin();
        out.headLeft = lines->ldata()->bbox().left();
        out.clef = head.clef;
        const Segment* timeSig = measure->first(SegmentType::TimeSig);
        const Segment* chord = measure->first(SegmentType::ChordRest);
        EXPECT_TRUE(timeSig && chord);
        out.timeSigX = timeSig ? timeSig->x() : 0.0;
        out.firstNoteX = chord ? chord->x() : 0.0;
        if (paint) {
            *paint = head;
        }
        return out;
    };

    // No right-hand text reaches the clef at either end of the valid tuning range.
    for (double g : { G5, G7 }) {
        HeadPaint head;
        const Stand on = stand(g, true, &head);
        const std::vector<HeadPaint::Text> right = head.rightHand();
        bool sawMi = false;
        bool sawTi = false;
        bool sawPitchName = false;
        for (const HeadPaint::Text& text : right) {
            sawMi = sawMi || text.text.contains(u"Mi");
            sawTi = sawTi || text.text.contains(u"Ti");
            sawPitchName = sawPitchName || text.text.startsWith(u"C4");
            EXPECT_FALSE(text.text.contains(u":"));
            EXPECT_FALSE(text.ink.intersects(head.clef)) << text.text.toStdString() << " at " << g;
            EXPECT_LT(text.ink.right(), head.clef.left()) << text.text.toStdString() << " at " << g;
        }
        EXPECT_TRUE(sawMi) << "Mi is written on the right at " << g;
        EXPECT_EQ(sawPitchName, g != G5) << "near unison, Do's pitch sits outside its left-hand name";
        if (g == G5) {
            EXPECT_TRUE(sawTi) << "Ti joins Do's row at 720 cents";
        }
        EXPECT_GT(on.room, 0.0);
    }

    // The optional right-side room and dot-to-clef distance remain stable.
    const Stand reference = stand(G12, true);
    for (double g : { G31, G7, G5 }) {
        const Stand on = stand(g, true);
        EXPECT_NEAR(on.room, reference.room, EPS) << "at " << g;

        EXPECT_NEAR(on.dotToClef, reference.dotToClef, EPS) << "at " << g;
    }

    // The room widens the header and nothing else: the staff lines, the clef,
    // the time signature and the first note keep their places in the measure,
    // and the measure starts further right by exactly the added width.
    for (double g : { G12, G31, G7, G5 }) {
        const Stand off = stand(g, false);
        const Stand on = stand(g, true);
        const double added = on.headerWidth - off.headerWidth;
        EXPECT_GT(added, 0.0) << "at " << g;
        EXPECT_NEAR(added, on.room - off.room, EPS) << "at " << g;
        EXPECT_NEAR(on.leftMargin - off.leftMargin, added, EPS) << "at " << g;
        EXPECT_NEAR(on.measureOnPage - off.measureOnPage, added, EPS) << "at " << g;
        EXPECT_NEAR(off.headLeft - on.headLeft, added, EPS) << "at " << g;
        EXPECT_NEAR(on.dotToClef - off.dotToClef, added, EPS) << "at " << g;
        EXPECT_NEAR(on.clef.left(), off.clef.left(), EPS) << "at " << g;
        EXPECT_NEAR(on.clef.right(), off.clef.right(), EPS) << "at " << g;
        EXPECT_NEAR(on.clef.top(), off.clef.top(), EPS) << "at " << g;
        EXPECT_NEAR(on.clef.bottom(), off.clef.bottom(), EPS) << "at " << g;
        EXPECT_NEAR(on.timeSigX, off.timeSigX, EPS) << "at " << g;
        EXPECT_NEAR(on.firstNoteX, off.firstNoteX, EPS) << "at " << g;
    }
    controller.cancel();
    delete score;
}

// The room is reserved in the system's left margin, so the wider header
// stays clear of what stands beside it. With instrument names and a bracket
// (four voices): each name keeps the distance from the header's left edge
// that it has with the setting off, and the bracket remains clear of
// the entire header, even as the scale-dot label room changes.
TEST(MeloStaffTests, scaleDotRightLabelRoomKeepsInstrumentNamesAndBracketClear)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/m9-satb-hymn.mscx");
    ASSERT_TRUE(score);
    struct Gaps {
        std::vector<double> names;
        std::vector<double> brackets;
    };
    auto gaps = [&](bool on) {
        setRightLabelRoom(score, on);
        Gaps out;
        const System* system = score->firstMeasure()->system();
        double headLeft = 0.0;
        bool haveHead = false;
        for (staff_idx_t i = 0; i < score->nstaves(); ++i) {
            const StaffLines* lines = score->firstMeasure()->staffLines(i);
            const double left = lines->pagePos().x() + lines->ldata()->bbox().left();
            headLeft = haveHead ? std::min(headLeft, left) : left;
            haveHead = true;
        }
        for (staff_idx_t i = 0; i < score->nstaves(); ++i) {
            for (const InstrumentName* name : system->staff(i)->instrumentNames) {
                out.names.push_back(headLeft - name->pageBoundingRect().right());
            }
        }
        for (const Bracket* bracket : system->brackets()) {
            out.brackets.push_back(headLeft - (bracket->pagePos().x() + bracket->shape().right()));
        }
        return out;
    };
    const Gaps off = gaps(false);
    const Gaps on = gaps(true);
    ASSERT_FALSE(off.names.empty());
    ASSERT_FALSE(off.brackets.empty());
    ASSERT_EQ(on.names.size(), off.names.size());
    ASSERT_EQ(on.brackets.size(), off.brackets.size());
    for (size_t i = 0; i < off.names.size(); ++i) {
        EXPECT_NEAR(on.names[i], off.names[i], EPS) << "instrument name " << i;
        EXPECT_GE(on.names[i], -EPS) << "instrument name " << i;
    }
    for (size_t i = 0; i < off.brackets.size(); ++i) {
        EXPECT_GE(off.brackets[i], -EPS) << "bracket " << i << " without extra label room";
        EXPECT_GE(on.brackets[i], -EPS) << "bracket " << i << " with extra label room";
    }
    delete score;
}

// Owner decision 2026-11-27: a score's current note-name set, saved with the
// score, names its notes. The Kernel supplies the labels in that set; the
// scale dots are drawn with them, and the Do tonic's pitch name keeps its
// place inside the crescent whatever Do is called.
TEST(MeloStaffTests, scaleDotLabelsAreWrittenInTheScoresNoteNameSet)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    EXPECT_EQ(score->style().styleSt(Sid::meloNoteLabelPack), u"melo-canonical-solfa");
    StaffType* type = score->staff(0)->staffType(Fraction(0, 1));
    ASSERT_TRUE(type && type->isMelo());
    type->setMeloScaleDotLabelMode(MeloScaleDotLabelMode::Left);

    struct Names {
        std::vector<muse::String> left;
        std::vector<muse::String> right;
    };
    auto names = [&](const muse::String& pack) {
        score->style().set(Sid::meloNoteLabelPack, pack);
        score->doLayout();
        const HeadPaint head = paintHead(score, score->firstMeasure()->staffLines(0));
        Names out;
        for (const HeadPaint::Text& text : head.texts) {
            (text.ink.left() > head.dotColumnRight ? out.right : out.left).push_back(text.text);
        }
        return out;
    };
    auto has = [](const std::vector<muse::String>& texts, const char16_t* name) {
        return std::find(texts.begin(), texts.end(), muse::String(name)) != texts.end();
    };
    auto pitchNameOnTheRight = [](const Names& names) {
        return std::any_of(names.right.begin(), names.right.end(), [](const muse::String& t) { return t == u"C4"; });
    };

    const Names canonical = names(u"melo-canonical-solfa");
    for (const char16_t* name : { u"Do₀", u"Re₀", u"Mi₀", u"Fa₀", u"So₀" }) {
        EXPECT_TRUE(has(canonical.left, name)) << muse::String(name).toStdString();
    }
    EXPECT_TRUE(pitchNameOnTheRight(canonical));
    // This cropped fixture ends at So0; it must not invent the next octave.
    EXPECT_FALSE(has(canonical.left, u"Do₁"));
    EXPECT_FALSE(has(canonical.left, u"Do"));

    const Names slendro = names(u"slendro");
    for (const char16_t* name : { u"Ji₀", u"Ro₀", u"Lu₀", u"Fa₀", u"Ma₀" }) {
        EXPECT_TRUE(has(slendro.left, name)) << muse::String(name).toStdString();
    }
    for (const char16_t* name : { u"Do₀", u"Re₀", u"Mi₀", u"So₀" }) {
        EXPECT_FALSE(has(slendro.left, name)) << muse::String(name).toStdString();
    }
    EXPECT_TRUE(pitchNameOnTheRight(slendro)) << "the Do tonic's pitch name stays inside the crescent";

    const Names jale = names(u"jale-german");
    for (const char16_t* name : { u"ja₀", u"le₀", u"mi₀", u"ni₀", u"ro₀" }) {
        EXPECT_TRUE(has(jale.left, name)) << muse::String(name).toStdString();
    }

    // The set is saved with the score.
    score->style().set(Sid::meloNoteLabelPack, muse::String(u"slendro"));
    const muse::String path = u"melo_note_label_pack_roundtrip.mscx";
    ASSERT_TRUE(ScoreRW::saveScore(score, path));
    Score* reread = ScoreRW::readScore(path, true);
    ASSERT_TRUE(reread);
    EXPECT_EQ(reread->style().styleSt(Sid::meloNoteLabelPack), u"slendro");
    delete reread;
    delete score;
}

// Read the actual native paint on positive/negative registers, repeated
// systems and coincident 5-edo rows. Every visible Kernel occurrence is
// named once, and hidden labels remain hidden.
TEST(MeloStaffTests, fullScaleDotNamesFollowVisibleOccurrences)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/m9-satb-hymn.mscx");
    ASSERT_TRUE(score);
    bool sawNegative = false, sawPositive = false, sawCoincident = false;
    for (double generator : { G12, G5 }) {
        melo::TuningController controller(score, 0);
        ASSERT_TRUE(controller.beginPreview());
        ASSERT_TRUE(controller.preview(generator));
        for (MeloScaleDotLabelMode mode : { MeloScaleDotLabelMode::Left, MeloScaleDotLabelMode::Split,
                                            MeloScaleDotLabelMode::None }) {
            for (staff_idx_t i = 0; i < score->nstaves(); ++i) {
                score->staff(i)->staffType(Fraction(0, 1))->setMeloScaleDotLabelMode(mode);
            }
            score->doLayout();
            for (Measure* measure = score->firstMeasure(); measure; measure = measure->nextMeasure()) {
                if (measure != measure->system()->firstMeasure()) {
                    continue;
                }
                for (staff_idx_t i = 0; i < score->nstaves(); ++i) {
                    const StaffType* st = score->staff(i)->staffType(measure->tick());
                    const auto& view = st->meloFrameView(score, i, measure->system());
                    const HeadPaint paint = paintHead(score, measure->staffLines(i));
                    std::vector<melo::LabeledDotStack> rows;
                    ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"melo-canonical-solfa", rows,
                                                     view.bottomCents(), view.topCents()));
                    for (const auto& row : rows) {
                        bool visible = false;
                        for (const auto& band : view.bands) {
                            for (const auto& segment : band.segments) {
                                visible = visible || (row.cents >= segment.lowerCents - EPS
                                                      && row.cents <= segment.upperCents + EPS);
                            }
                        }
                        if (!visible) {
                            continue;
                        }
                        sawCoincident = sawCoincident || row.members.size() > 1;
                        for (const auto& member : row.members) {
                            int occurrences = 0;
                            for (const auto& text : paint.texts) {
                                if (text.text.contains(member.label)) {
                                    ++occurrences;
                                }
                            }
                            EXPECT_EQ(occurrences, mode == MeloScaleDotLabelMode::None ? 0 : 1)
                                << member.label.toStdString() << " staff " << i << " generator " << generator;
                            sawNegative = sawNegative || member.label.contains(u"₋₁");
                            sawPositive = sawPositive || (member.label.endsWith(u"₁") && !member.label.endsWith(u"₋₁"));
                        }
                    }
                }
            }
        }
        controller.cancel();
    }
    EXPECT_TRUE(sawNegative);
    EXPECT_TRUE(sawPositive);
    EXPECT_TRUE(sawCoincident);
    delete score;
}

// Full names retain their chosen sides and a single ink edge per side,
// including at tunings where adjacent names overlap vertically.
TEST(MeloStaffTests, fullScaleDotLabelsStayAlignedAcrossTunings)
{
    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    auto* st = score->staff(0)->staffType(Fraction(0, 1));
    for (double generator : { G12, G7, G5 - 0.01, G5 }) {
        melo::TuningController controller(score, 0);
        ASSERT_TRUE(controller.beginPreview());
        ASSERT_TRUE(controller.preview(generator));
        for (auto mode : { MeloScaleDotLabelMode::Left, MeloScaleDotLabelMode::Split }) {
            st->setMeloScaleDotLabelMode(mode);
            score->doLayout();
            const auto paint = paintHead(score, score->firstMeasure()->staffLines(0));
            ASSERT_GE(paint.texts.size(), 3u);
            double leftEdge = 0.0, rightEdge = 0.0;
            int leftCount = 0, rightCount = 0;
            for (const auto& text : paint.texts) {
                if (text.ink.right() < paint.dotColumnLeft) {
                    if (leftCount++) {
                        EXPECT_NEAR(text.ink.right(), leftEdge, EPS) << "at " << generator << " mode " << int(mode);
                    }
                    leftEdge = text.ink.right();
                } else if (text.ink.left() > paint.dotColumnRight) {
                    if (rightCount++) {
                        EXPECT_NEAR(text.ink.left(), rightEdge, EPS) << "at " << generator << " mode " << int(mode);
                    }
                    rightEdge = text.ink.left();
                }
            }
            EXPECT_GE(leftCount, 2);
            EXPECT_GE(rightCount, mode == MeloScaleDotLabelMode::Split ? 2 : 1);
        }
        controller.cancel();
    }
    delete score;
}

TEST(MeloStaffTests, adjacentScaleDotLabelsKeepOneColumnPerSide)
{
    melo::PitchLabelLayout wide;
    wide.bounds = muse::RectF(0.0, -4.0, 12.0, 8.0);
    wide.inkBounds = wide.bounds;
    melo::PitchLabelLayout narrow;
    narrow.bounds = muse::RectF(0.0, -4.0, 6.0, 8.0);
    narrow.inkBounds = narrow.bounds;
    for (bool left : { true, false }) {
        melo::StaffLabelColumn column(left);
        const auto first = column.place(wide, 0.0);
        const auto adjacent = column.place(narrow, 3.0);
        const auto separated = column.place(narrow, 20.0);
        const double firstEdge = left ? first.x() + wide.inkBounds.right() : first.x() + wide.inkBounds.left();
        const double adjacentEdge = left ? adjacent.x() + narrow.inkBounds.right() : adjacent.x() + narrow.inkBounds.left();
        const double separatedEdge = left ? separated.x() + narrow.inkBounds.right() : separated.x() + narrow.inkBounds.left();
        EXPECT_DOUBLE_EQ(adjacentEdge, firstEdge);
        EXPECT_DOUBLE_EQ(separatedEdge, firstEdge);
        EXPECT_DOUBLE_EQ(column.width(), 12.0);
    }
}

TEST(MeloStaffTests, fullScaleDotLabelsStayAlignedAcrossRegistersAndCollectionChanges)
{
    for (const char16_t* fixture : { u"melostaff_data/m9-satb-hymn.mscx", u"melostaff_data/m5-scale.mscx" }) {
        Score* score = ScoreRW::readScore(fixture);
        ASSERT_TRUE(score);
        for (double generator : { G12, G5 - 0.01, G5 }) {
            melo::TuningController controller(score, 0);
            ASSERT_TRUE(controller.beginPreview());
            ASSERT_TRUE(controller.preview(generator));
            size_t checked = 0;
            for (Measure* measure = score->firstMeasure(); measure; measure = measure->nextMeasure()) {
                for (staff_idx_t staff = 0; staff < score->nstaves(); ++staff) {
                    const auto* lines = measure->staffLines(staff);
                    const auto paint = paintHead(score, lines);
                    double leftEdge = 0.0, rightEdge = 0.0;
                    int leftCount = 0, rightCount = 0;
                    for (const auto& text : paint.texts) {
                        // Tonic pitch names aren't scale-dot labels and can
                        // occupy their own lane. Test the note names only.
                        const auto& targets = lines->meloHeaderPitchTargets();
                        if (std::any_of(targets.begin(), targets.end(), [&](const auto& target) { return target.label == text.text; })) {
                            EXPECT_LT(text.ink.right(), paint.clef.left());
                            continue;
                        }
                        ++checked;
                        if (text.ink.right() < paint.dotColumnLeft) {
                            if (leftCount++) {
                                EXPECT_NEAR(text.ink.right(), leftEdge, EPS) << muse::String(fixture).toStdString();
                            }
                            leftEdge = text.ink.right();
                        } else if (text.ink.left() > paint.dotColumnRight) {
                            if (rightCount++) {
                                EXPECT_NEAR(text.ink.left(), rightEdge, EPS) << muse::String(fixture).toStdString();
                            }
                            rightEdge = text.ink.left();
                        }
                    }
                    if (paint.dots > 0) {
                        EXPECT_GT(leftCount + rightCount, 0);
                    }
                }
            }
            EXPECT_GT(checked, 10u);
            controller.cancel();
        }
        delete score;
    }
}

// The bridge wrappers name the pack; the list of sets, each with the display
// name its pack gives itself (owner answer 1a, 2026-11-27), comes from the
// Kernel, and a pack the Kernel does not hold gives no labels.
TEST(MeloStaffTests, noteNameSetsAreTheKernelsPacks)
{
    std::vector<melo::NoteLabelPack> packs;
    ASSERT_TRUE(melo::noteLabelPacks(packs));
    ASSERT_FALSE(packs.empty());
    EXPECT_EQ(packs.front().id, u"melo-canonical-solfa");
    EXPECT_EQ(packs.front().displayName, u"MeloPresto canonical solfa");
    auto displayName = [&](const char16_t* id) {
        for (const melo::NoteLabelPack& pack : packs) {
            if (pack.id == id) {
                return pack.displayName;
            }
        }
        return muse::String();
    };
    EXPECT_EQ(displayName(u"slendro"), u"Slendro");
    EXPECT_EQ(displayName(u"jale-german"), u"German Jale (M\u00FCnnich)");
    for (const melo::NoteLabelPack& pack : packs) {
        EXPECT_FALSE(pack.displayName.isEmpty()) << pack.id.toStdString();
    }

    Score* score = ScoreRW::readScore(u"melostaff_data/scale-dot-label-room.mscx");
    ASSERT_TRUE(score);
    const StaffType* st = score->staff(0)->staffType(Fraction(0, 1));
    std::vector<melo::LabeledDotStack> stacks;
    ASSERT_TRUE(melo::scaleDotLabels(st->meloStateJson(), u"slendro", stacks, 0.0, 1200.0));
    ASSERT_FALSE(stacks.empty());
    EXPECT_EQ(stacks.front().members.front().name, u"Do");
    EXPECT_EQ(stacks.front().members.front().label, u"Ji₀");
    EXPECT_FALSE(melo::scaleDotLabels(st->meloStateJson(), u"no-such-pack", stacks, 0.0, 1200.0));
    melo::StateChangeOptions options;
    ASSERT_TRUE(melo::stateChangeOptions(st->meloStateJson(), u"slendro", options));
    ASSERT_FALSE(options.tonics.empty());
    EXPECT_EQ(options.tonics.front().label.isEmpty(), false);
    EXPECT_FALSE(melo::stateChangeOptions(st->meloStateJson(), u"no-such-pack", options));
    delete score;
}
