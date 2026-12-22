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
#include "notationmidiinput.h"

#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>

#include "engraving/dom/masterscore.h"
#include "engraving/dom/segment.h"
#include "engraving/dom/tie.h"
#include "engraving/dom/score.h"
#include "engraving/dom/note.h"
#include "engraving/dom/factory.h"
#include "engraving/dom/mscore.h"
#include "engraving/dom/staff.h"
#include "engraving/dom/stafftype.h"
#include "engraving/melo/melobridge.h"

#include "notationtypes.h"

#include "defer.h"
#include "log.h"

using namespace mu::notation;

static constexpr int PROCESS_INTERVAL = 20;

static mu::playback::IPlaybackController::PlayParams makeNoteOnParams(bool infiniteDuration)
{
    mu::playback::IPlaybackController::PlayParams params;
    params.flushSound = !infiniteDuration;

    if (infiniteDuration) {
        params.duration = muse::mpe::INFINITE_DURATION; // play note on only
    }

    return params;
}

static mu::playback::IPlaybackController::PlayParams makeNoteOffParams()
{
    mu::playback::IPlaybackController::PlayParams params;
    params.flushSound = false;
    params.duration = 0; // note off only

    return params;
}

NotationMidiInput::NotationMidiInput(IGetScore* getScore, INotationInteractionPtr notationInteraction,
                                     INotationUndoStackPtr undoStack, const muse::modularity::ContextPtr& iocCtx)
    : muse::Contextable(iocCtx), m_getScore(getScore),
    m_notationInteraction(notationInteraction), m_undoStack(undoStack)
{
    QObject::connect(&m_processTimer, &QTimer::timeout, [this]() { doProcessEvents(); });

    m_realtimeTimer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_realtimeTimer, &QTimer::timeout, [this]() { doRealtimeAdvance(); });

    m_extendNoteTimer.setTimerType(Qt::PreciseTimer);
    m_extendNoteTimer.setSingleShot(true);
    QObject::connect(&m_extendNoteTimer, &QTimer::timeout, [this]() { doExtendCurrentNote(); });
}

void NotationMidiInput::onMidiEventReceived(const muse::midi::Event& event)
{
    if (m_nativeScore) {
        return;
    }
    if (event.isChannelVoice20()) {
        auto events = event.toMIDI10();
        for (auto& midi10event : events) {
            onMidiEventReceived(midi10event);
        }

        return;
    }

    const static std::unordered_set<muse::midi::Event::Opcode> ACCEPTED_OPCODES {
        muse::midi::Event::Opcode::NoteOn,
        muse::midi::Event::Opcode::NoteOff,
        muse::midi::Event::Opcode::ControlChange,
        muse::midi::Event::Opcode::PitchBend,
    };

    if (muse::contains(ACCEPTED_OPCODES, event.opcode())) {
        m_eventsQueue.push_back(event);

        if (!m_processTimer.isActive()) {
            m_processTimer.start(PROCESS_INTERVAL);
        }
    }
}

bool NotationMidiInput::nativeContextValid(muse::String& error) const
{
    const auto* sc = score();
    if (!sc || sc != m_nativeScore || !isRealtime() || !isNoteInputMode() || !sc->inputState().isValid()
        || int(sc->inputState().staffIdx()) != m_nativeStaffIdx || int(sc->inputState().track()) != m_nativeTrack) {
        error = u"Native note entry stopped because the score, staff, or input mode changed.";
        return false;
    }
    const auto* staff = sc->staff(sc->inputState().staffIdx());
    if (!staff || !staff->meloTuningTrajectories().empty()
        || staff->meloStateAt(sc->inputState().tick()) != m_nativeStaffState) {
        error = u"Native note entry stopped because the selected MeloPresto staff state changed.";
        return false;
    }
    return true;
}

bool NotationMidiInput::nativeMidiInputContextValid(muse::String& error) const
{
    return nativeContextValid(error);
}

bool NotationMidiInput::resolveNativeMeloTarget(staff_idx_t& staffIdx, Fraction& tick,
                                                bool& useCurrentInputState, muse::String& error) const
{
    auto* sc = score();
    if (!sc || sc->noStaves()) {
        error = u"Open a score with a MeloPresto staff before connecting Jammer.";
        return false;
    }
    if (!configuration()->isMidiInputEnabled()) {
        // Action-first: Jammer needs MIDI input, so turn it on instead of
        // asking the user to change a preference.
        configuration()->setIsMidiInputEnabled(true);
    }

    const auto& input = sc->inputState();
    if (input.isValid()) {
        if (const auto* activeStaff = sc->staff(input.staffIdx())) {
            const auto* activeType = activeStaff->staffType(input.tick());
            if (activeType && activeType->isMelo()) {
                if (!activeStaff->meloTuningTrajectories().empty()) {
                    error = u"The selected staff needs a fixed MeloPresto state for native entry.";
                    return false;
                }
                staffIdx = input.staffIdx();
                tick = input.tick();
                useCurrentInputState = true;
                return true;
            }
        }
    }

    for (staff_idx_t idx = 0; idx < sc->nstaves(); ++idx) {
        const auto* candidate = sc->staff(idx);
        const auto* candidateType = candidate ? candidate->staffType(Fraction(0, 1)) : nullptr;
        if (candidateType && candidateType->isMelo()) {
            if (!candidate->meloTuningTrajectories().empty()) {
                error = u"The selected staff needs a fixed MeloPresto state for native entry.";
                return false;
            }
            staffIdx = idx;
            tick = Fraction(0, 1);
            useCurrentInputState = false;
            return true;
        }
    }

    error = u"Open a score with a MeloPresto staff before connecting Jammer.";
    return false;
}

bool NotationMidiInput::ensureRealtimeNoteInputOnMeloStaff(muse::String& state, muse::String& error)
{
    staff_idx_t targetStaffIdx = 0;
    Fraction targetTick = Fraction(0, 1);
    bool useCurrentInputState = false;
    if (!resolveNativeMeloTarget(targetStaffIdx, targetTick, useCurrentInputState, error)) {
        return false;
    }

    auto* sc = score();
    INotationNoteInputPtr noteInput = m_notationInteraction ? m_notationInteraction->noteInput() : nullptr;
    if (!sc || !noteInput) {
        error = u"Open a score with a MeloPresto staff before connecting Jammer.";
        return false;
    }

    if (useCurrentInputState && isNoteInputMode()) {
        if (!isRealtime()) {
            noteInput->setNoteInputMethod(NoteInputMethod::REALTIME_AUTO);
        }
    } else {
        if (isNoteInputMode()) {
            noteInput->endNoteInput();
        }

        EngravingItem* selectedEl = sc->selection().element();
        const bool selectionOnTargetStaff = useCurrentInputState
                                            && selectedEl
                                            && (selectedEl->isChordRest() || selectedEl->isNote())
                                            && selectedEl->staffIdx() == targetStaffIdx;
        if (!selectionOnTargetStaff) {
            EngravingItem* startEl = useCurrentInputState ? sc->inputState().cr() : nullptr;
            if (!startEl || startEl->staffIdx() != targetStaffIdx) {
                const track_idx_t targetTrack = mu::engraving::staff2track(targetStaffIdx);
                startEl = sc->searchNote(targetTick, targetTrack);
                if (!startEl) {
                    startEl = sc->searchNote(Fraction(0, 1), targetTrack);
                }
            }
            if (!startEl) {
                error = u"The MeloPresto staff has no measure available for note entry.";
                return false;
            }
            if (sc->selection().element() == startEl && !sc->inputState().isValid()) {
                m_notationInteraction->clearSelection();
            }
            m_notationInteraction->select({ startEl }, SelectType::SINGLE, 0);
        }

        noteInput->startNoteInput(NoteInputMethod::REALTIME_AUTO, /*focusNotation*/ false);
    }

    const auto& input = sc->inputState();
    if (!isNoteInputMode() || !isRealtime() || !input.isValid()) {
        error = u"Could not enter real-time note entry on the MeloPresto staff.";
        return false;
    }
    const auto* staff = sc->staff(input.staffIdx());
    const auto* staffType = staff ? staff->staffType(input.tick()) : nullptr;
    if (!staff || !staffType || !staffType->isMelo() || !staff->meloTuningTrajectories().empty()) {
        error = u"The selected staff needs a fixed MeloPresto state for native entry.";
        return false;
    }
    state = staff->meloStateAt(input.tick());
    return true;
}

bool NotationMidiInput::nativeStaffState(muse::String& state, muse::String& error) const
{
    staff_idx_t targetStaffIdx = 0;
    Fraction targetTick = Fraction(0, 1);
    bool useCurrentInputState = false;
    if (!resolveNativeMeloTarget(targetStaffIdx, targetTick, useCurrentInputState, error)) {
        return false;
    }
    const auto* staff = score()->staff(targetStaffIdx);
    state = staff->meloStateAt(targetTick);
    return true;
}

bool NotationMidiInput::prepareNativeMidiInput(const muse::String& snapshotJson, uint64_t generation, muse::String& error)
{
    resetNativeMidiInput(generation);
    m_eventsQueue.clear();
    m_processTimer.stop();
    muse::String state;
    if (!ensureRealtimeNoteInputOnMeloStaff(state, error)) {
        return false;
    }
    auto* sc = score();
    const auto& input = sc->inputState();
    if (!sc->activeMidiPitches().empty()) {
        error = u"Release the current MIDI notes before starting native entry.";
        return false;
    }
    const muse::String request = muse::String(u"{\"abi\":2,\"op\":\"native_score_match_staff\",\"snapshot\":%1,\"state\":%2}")
                                 .arg(snapshotJson).arg(state);
    const auto replyBytes = mu::engraving::melo::nativeScoreRequest(request).toUtf8();
    const QJsonObject reply = QJsonDocument::fromJson(QByteArray(replyBytes.constChar(), replyBytes.size())).object();
    if (!reply.value("ok").toBool()) {
        error = muse::String::fromUtf8(reply.value("error").toString().toUtf8().constData());
        return false;
    }
    m_nativeGeneration = generation;
    m_nativeScore = sc;
    m_nativeStaffIdx = int(input.staffIdx());
    m_nativeTrack = int(input.track());
    m_nativeStaffState = state;
    return true;
}

void NotationMidiInput::resetNativeMidiInput(uint64_t generation)
{
    if (m_nativeScore && score() == m_nativeScore) {
        auto& active = m_nativeScore->activeMidiPitches();
        active.remove_if([](const mu::engraving::MidiInputEvent& event) { return event.native; });
        if (!m_nativePlayingNotes.empty() && m_nativeScore->inputState().segment()) {
            for (const auto& [voice, value] : m_nativePlayingNotes) {
                playbackController()->playNotes({ value }, m_nativeScore->inputState().staffIdx(),
                                                m_nativeScore->inputState().segment(), makeNoteOffParams());
            }
        } else if (!m_nativePlayingNotes.empty()) {
            playbackController()->reset();
        }
        m_realtimeTimer.stop();
        m_extendNoteTimer.stop();
        m_allowRealtimeRests = false;
    } else if (!m_nativePlayingNotes.empty()) {
        playbackController()->reset();
    }
    m_nativePlayingNotes.clear();
    m_nativeScore = nullptr;
    m_nativeStaffState.clear();
    m_nativeGeneration = generation;
    ++m_gridGeneration;
}

bool NotationMidiInput::onNativeMidiEvent(const NativeMidiNoteEvent& event, muse::String& error)
{
    if (event.generation != m_nativeGeneration) {
        error = u"Native note belongs to an earlier connection.";
        return false;
    }
    if (!nativeContextValid(error)) {
        resetNativeMidiInput(event.generation);
        return false;
    }
    auto* sc = m_nativeScore;
    auto& active = sc->activeMidiPitches();
    if (event.kind == NativeMidiNoteEvent::Kind::NoteOff) {
        const bool hasVoice = std::any_of(active.begin(), active.end(), [&event](const mu::engraving::MidiInputEvent& value) {
            return value.native && value.nativeGeneration == event.generation && value.nativeVoice == event.voice;
        });
        if (!hasVoice) {
            error = u"Native note release has no active voice.";
            return false;
        }
        auto playing = m_nativePlayingNotes.find(event.voice);
        if (playing != m_nativePlayingNotes.end()) {
            playbackController()->playNotes({ playing->second }, sc->inputState().staffIdx(),
                                            sc->inputState().segment(), makeNoteOffParams());
            m_nativePlayingNotes.erase(playing);
        }
        m_undoStack->prepareChanges(muse::TranslatableString("undoableAction", "Release native note"));
        sc->releaseNativePitch(event.generation, event.voice);
        m_undoStack->commitChanges();
        return true;
    }
    if (m_nativePlayingNotes.count(event.voice) || std::any_of(active.begin(), active.end(), [&event](const auto& value) {
        return !value.native || (value.nPer == event.nPer && value.nGen == event.nGen);
    })) {
        error = u"Native note overlaps an active voice or the same lattice position.";
        return false;
    }
    const bool chord = !active.empty();
    m_undoStack->prepareChanges(muse::TranslatableString("undoableAction", "Enter native note"));
    Note* note = sc->addNativePitch(event.nPer, event.nGen, chord);
    m_undoStack->commitChanges();
    if (!note) {
        error = u"The selected MeloPresto staff refused this lattice note.";
        return false;
    }
    mu::engraving::MidiInputEvent held;
    held.native = true;
    held.nativeGeneration = event.generation;
    held.nativeVoice = event.voice;
    held.nPer = event.nPer;
    held.nGen = event.nGen;
    held.nativeOnsetTick = note->tick();
    held.pitch = note->pitch();
    active.push_back(held);
    m_nativeStaffState = sc->staff(sc->inputState().staffIdx())->meloStateAt(sc->inputState().tick());
    m_nativePlayingNotes[event.voice] = note->noteVal();
    if (sc->inputState().cr()) {
        m_notationInteraction->showItem(sc->inputState().cr());
    }
    playbackController()->playElements({ note }, makeNoteOnParams(true), true);
    m_notesReceivedChannel.send({ note });
    if (!chord && !m_realtimeTimer.isActive() && isRealtimeAuto()) {
        m_extendNoteTimer.start(configuration()->delayBetweenNotesInRealTimeModeMilliseconds());
        enableMetronome();
        doRealtimeAdvance();
    }
    return true;
}

muse::async::Channel<std::vector<const Note*> > NotationMidiInput::notesReceived() const
{
    return m_notesReceivedChannel;
}

void NotationMidiInput::onRealtimeAdvance()
{
    if (!isNoteInputMode()) {
        return;
    }

    if (isRealtimeManual()) {
        m_allowRealtimeRests = true;
        enableMetronome();
        doRealtimeAdvance();
    } else if (isRealtimeAuto()) {
        if (m_realtimeTimer.isActive()) {
            stopRealtime();
            disableMetronome();
        } else {
            m_allowRealtimeRests = true;
            enableMetronome();
            runRealtime();
        }
    }
}

mu::engraving::Score* NotationMidiInput::score() const
{
    IF_ASSERT_FAILED(m_getScore) {
        return nullptr;
    }

    return m_getScore->score();
}

void NotationMidiInput::doProcessEvents()
{
    DEFER {
        m_eventsQueue.clear();
        m_processTimer.stop();
    };

    if (m_eventsQueue.empty()) {
        return;
    }

    const mu::engraving::Score* sc = score();
    if (!sc || sc->noStaves()) {
        return;
    }

    std::vector<const Note*> notesOn;
    std::vector<int> notesOff;
    ControllerEventMap controllers;

    startNoteInputIfNeed();
    bool isNoteInput = isNoteInputMode();
    bool isSoundPreview = !isNoteInput;

    if (isNoteInput && isInputByDuration()) {
        addNoteEventsToInputState();
        return;
    }

    const bool useDurationAndVelocity = isSoundPreview || configuration()->useMidiVelocityAndDurationDuringNoteInput();

    for (size_t i = 0; i < m_eventsQueue.size(); ++i) {
        const muse::midi::Event& event = m_eventsQueue.at(i);
        const muse::midi::Event::Opcode opcode = event.opcode();

        if (opcode == muse::midi::Event::Opcode::ControlChange || opcode == muse::midi::Event::Opcode::PitchBend) {
            controllers[opcode] = event; // keep only last received to prevent spam
            continue;
        }

        Note* note = isNoteInput ? addNoteToScore(event) : makePreviewNote(event);
        if (note) {
            if (useDurationAndVelocity) {
                note->setUserVelocity(event.velocity7());
                m_playingNotes[note->pitch()] = { isSoundPreview, note };
            }
            notesOn.push_back(note);
        }

        const bool chord = i != 0;
        const bool noteOn = opcode == muse::midi::Event::Opcode::NoteOn;
        if (!chord && noteOn && !m_realtimeTimer.isActive() && isRealtimeAuto()) {
            m_extendNoteTimer.start(configuration()->delayBetweenNotesInRealTimeModeMilliseconds());
            enableMetronome();
            doRealtimeAdvance();
        }

        const bool noteOff = opcode == muse::midi::Event::Opcode::NoteOff || event.velocity7() == 0;
        if (useDurationAndVelocity && noteOff) {
            notesOff.push_back(event.note());
        }
    }

    if (!controllers.empty()) {
        triggerControllers(controllers);
    }

    if (!notesOn.empty()) {
        if (isNoteInput) {
            playbackController()->seekElement(notesOn.front(), !useDurationAndVelocity /*flushSound*/);
        }

        const std::vector<const EngravingItem*> elements(notesOn.begin(), notesOn.end());
        playbackController()->playElements(elements, makeNoteOnParams(useDurationAndVelocity), true);
        m_notesReceivedChannel.send(notesOn);
    }

    if (!notesOff.empty()) {
        releasePlayingNotes(notesOff);
    }
}

void NotationMidiInput::startNoteInputIfNeed()
{
    if (isNoteInputMode()) {
        return;
    }

    const auto containsNoteOn = [this]() -> bool {
        return std::any_of(m_eventsQueue.begin(), m_eventsQueue.end(), [](const muse::midi::Event& e) {
            return e.opcode() == muse::midi::Event::Opcode::NoteOn;
        });
    };

    if (configuration()->startNoteInputAtSelectedNoteRestWhenPressingMidiKey()) {
        if (m_notationInteraction->selection()->elementsSelected(NOTE_REST_TYPES) && containsNoteOn()) {
            dispatcher()->dispatch("note-input");
        }
    }
}

void NotationMidiInput::addNoteEventsToInputState()
{
    INotationNoteInputPtr noteInput = m_notationInteraction->noteInput();
    const NoteInputState& state = noteInput->state();
    const staff_idx_t staffIdx = state.staffIdx();
    const bool useWrittenPitch = configuration()->midiUseWrittenPitch().val;
    const bool playPreviewNotes = configuration()->isPlayPreviewNotesInInputByDuration();
    const bool useVelocityAndDuration = playPreviewNotes && configuration()->useMidiVelocityAndDurationDuringNoteInput();

    NoteValList notesOn;
    NoteValList notesOff;

    if (m_holdingNotesInInputByDuration) {
        notesOn = state.notes();
    }

    ControllerEventMap controllers;

    for (const muse::midi::Event& event : m_eventsQueue) {
        const muse::midi::Event::Opcode opcode = event.opcode();

        if (opcode == muse::midi::Event::Opcode::NoteOn) {
            NoteVal nval = score()->noteVal(event.note(), staffIdx, useWrittenPitch);
            nval.velocityOverride = event.velocity7();
            notesOn.push_back(nval);
            m_holdingNotesInInputByDuration = true;
        } else if (opcode == muse::midi::Event::Opcode::NoteOff) {
            if (useVelocityAndDuration) {
                notesOff.push_back(score()->noteVal(event.note(), staffIdx, useWrittenPitch));
            }
            m_holdingNotesInInputByDuration = false;
        } else if (opcode == muse::midi::Event::Opcode::ControlChange || opcode == muse::midi::Event::Opcode::PitchBend) {
            if (playPreviewNotes) {
                controllers[opcode] = event; // keep only last received to prevent spam
            }
        }
    }

    if (!controllers.empty()) {
        triggerControllers(controllers);
    }

    if (!notesOff.empty()) {
        playbackController()->playNotes(notesOff, staffIdx, state.segment(), makeNoteOffParams());
    }

    if (!notesOn.empty() && notesOn != state.notes()) {
        noteInput->setRestMode(false);
        noteInput->setInputNotes(notesOn);

        if (playPreviewNotes) {
            playbackController()->playNotes(notesOn, staffIdx, state.segment(), makeNoteOnParams(useVelocityAndDuration));
        }
    }
}

Note* NotationMidiInput::addNoteToScore(const muse::midi::Event& e)
{
    mu::engraving::Score* sc = score();

    mu::engraving::MidiInputEvent inputEv;
    inputEv.pitch = e.note();
    inputEv.velocity = e.velocity7();

    sc->activeMidiPitches().remove_if([&inputEv](const mu::engraving::MidiInputEvent& val) {
        return inputEv.pitch == val.pitch;
    });

    const mu::engraving::InputState& is = sc->inputState();
    if (!is.noteEntryMode()) {
        return nullptr;
    }

    if (!is.isValid()) {
        return nullptr;
    }

    DEFER {
        m_undoStack->commitChanges();
    };

    m_undoStack->prepareChanges(muse::TranslatableString("undoableAction", "Enter note"));

    if (e.opcode() == muse::midi::Event::Opcode::NoteOff) {
        if (isRealtime()) {
            if (!is.cr()) {
                return nullptr;
            }

            const Chord* chord = is.cr()->isChord() ? engraving::toChord(is.cr()) : nullptr;
            if (chord) {
                Note* n = chord->findNote(inputEv.pitch);
                if (n) {
                    sc->deleteItem(n->tieBack());
                    sc->deleteItem(n);
                }
            }
        }

        return nullptr;
    }

    if (sc->activeMidiPitches().empty()) {
        inputEv.chord = false;
    } else {
        inputEv.chord = true;
    }

    // holding shift while inputting midi will add the new pitch to the prior existing chord
    if (QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier) {
        mu::engraving::EngravingItem* cr = is.lastSegment()->element(is.track());
        if (cr && cr->isChord()) {
            inputEv.chord = true;
        }
    }

    mu::engraving::Note* note = sc->addMidiPitch(inputEv.pitch, inputEv.chord, configuration()->midiUseWrittenPitch().val);

    if (!note) {
        return nullptr;
    }
    sc->activeMidiPitches().push_back(inputEv);

    if (is.cr()) {
        m_notationInteraction->showItem(is.cr());
    }

    return note;
}

Note* NotationMidiInput::makePreviewNote(const muse::midi::Event& e)
{
    if (e.opcode() == muse::midi::Event::Opcode::NoteOff || e.velocity7() == 0) {
        return nullptr;
    }

    mu::engraving::Score* score = this->score();
    const mu::engraving::InputState& inputState = score->inputState();
    Segment* seg = inputState.lastSegment() ? inputState.lastSegment() : score->dummy()->segment();

    Chord* chord = engraving::Factory::createChord(seg);
    chord->setParent(seg);

    const ChordRest* cr = inputState.cr();
    const mu::engraving::staff_idx_t staffIdx = cr ? engraving::track2staff(cr->track()) : 0;

    Note* note = engraving::Factory::createNote(chord);
    note->setParent(chord);
    note->setStaffIdx(staffIdx);

    engraving::NoteVal nval = score->noteVal(e.note(), staffIdx, configuration()->midiUseWrittenPitch().val);
    if (!note->setNval(nval)) {
        delete note;
        delete chord;
        return nullptr;
    }

    return note;
}

void NotationMidiInput::triggerControllers(const ControllerEventMap& events)
{
    muse::mpe::ControllerChangeEventList controllers;

    static const std::unordered_map<int, muse::mpe::ControllerChangeEvent::Type> MIDI_CC_TO_EVENT_TYPE {
        { muse::midi::MODWHEEL_CONTROLLER, muse::mpe::ControllerChangeEvent::Modulation },
        { muse::midi::SUSTAIN_PEDAL_CONTROLLER, muse::mpe::ControllerChangeEvent::SustainPedalOnOff },
    };

    const mu::engraving::InputState& is = score()->inputState();

    for (const auto& pair : events) {
        const muse::midi::Event& e = pair.second;
        muse::mpe::ControllerChangeEvent cc;

        if (pair.first == muse::midi::Event::Opcode::PitchBend) {
            cc.type = muse::mpe::ControllerChangeEvent::PitchBend;
            cc.val = static_cast<float>(e.pitchBend14()) / 16383.f;
        } else {
            cc.type = muse::value(MIDI_CC_TO_EVENT_TYPE, e.index(), muse::mpe::ControllerChangeEvent::Undefined);
            cc.val = static_cast<float>(e.data()) / 127.f;
        }

        if (cc.type != muse::mpe::ControllerChangeEvent::Undefined) {
            cc.layerIdx = static_cast<muse::mpe::layer_idx_t>(is.track());
            controllers.push_back(cc);
        }
    }

    playbackController()->triggerControllers(controllers, is.staffIdx(), is.tick().ticks());
}

void NotationMidiInput::releasePlayingNotes(const std::vector<int>& pitches)
{
    std::vector<const EngravingItem*> notesOff;
    std::vector<Note*> notesToDelete;

    const staff_idx_t staffIdx = score()->inputState().staffIdx();
    const bool useWrittenPitch = configuration()->midiUseWrittenPitch().val;

    for (int pitch : pitches) {
        const NoteVal nval = score()->noteVal(pitch, staffIdx, useWrittenPitch);

        auto it = m_playingNotes.find(nval.pitch);
        if (it == m_playingNotes.end()) {
            continue;
        }

        Note* note = it->second.note;
        note->setUserVelocity(0);

        notesOff.push_back(note);

        if (it->second.isPreview) {
            notesToDelete.push_back(note);
        }

        m_playingNotes.erase(it);
    }

    playbackController()->playElements(notesOff, makeNoteOffParams(), true /*isMidi*/);
    muse::DeleteAll(notesToDelete);
}

void NotationMidiInput::enableMetronome()
{
    bool metronomeEnabled = configuration()->isMetronomeEnabled();
    if (metronomeEnabled) {
        return;
    }

    dispatcher()->dispatch("metronome");
    m_shouldDisableMetronome = true;
}

void NotationMidiInput::disableMetronome()
{
    if (!m_shouldDisableMetronome) {
        return;
    }

    dispatcher()->dispatch("metronome");

    m_shouldDisableMetronome = false;
}

void NotationMidiInput::runRealtime()
{
    m_realtimeTimer.start(configuration()->delayBetweenNotesInRealTimeModeMilliseconds());
}

void NotationMidiInput::stopRealtime()
{
    m_realtimeTimer.stop();
}

void NotationMidiInput::doRealtimeAdvance()
{
    muse::String nativeError;
    if (m_nativeScore && !nativeContextValid(nativeError)) {
        resetNativeMidiInput(m_nativeGeneration);
        return;
    }
    if (!isRealtime() || !isNoteInputMode() || (!m_allowRealtimeRests && m_getScore->score()->activeMidiPitches().empty())) {
        if (m_realtimeTimer.isActive()) {
            stopRealtime();
        }

        disableMetronome();

        m_allowRealtimeRests = true;
        return;
    }

    const mu::engraving::InputState& is = m_getScore->score()->inputState();
    playbackController()->playMetronome(is.tick().ticks());

    const auto* scheduledScore = score();
    const auto scheduledTick = is.tick();
    const uint64_t scheduledGeneration = m_gridGeneration;
    QTimer::singleShot(100, Qt::PreciseTimer, &m_processTimer, [this, scheduledScore, scheduledTick, scheduledGeneration]() {
        muse::String error;
        if (scheduledGeneration != m_gridGeneration || score() != scheduledScore || !isRealtime() || !isNoteInputMode()
            || score()->inputState().tick() != scheduledTick || (m_nativeScore && !nativeContextValid(error))) {
            return;
        }
        m_undoStack->prepareChanges(muse::TranslatableString("undoableAction", "Realtime advance"));
        m_getScore->score()->realtimeAdvance(configuration()->midiUseWrittenPitch().val);
        m_undoStack->commitChanges();
    });

    if (isRealtimeManual()) {
        int metronomeDuration = 500;
        QTimer::singleShot(metronomeDuration, Qt::PreciseTimer, &m_processTimer, [this, scheduledGeneration]() {
            if (scheduledGeneration == m_gridGeneration) {
                disableMetronome();
            }
        });
    }
}

void NotationMidiInput::doExtendCurrentNote()
{
    if (!isNoteInputMode() || m_realtimeTimer.isActive()) {
        return;
    }

    m_allowRealtimeRests = false;
    runRealtime();
    doRealtimeAdvance();
}

NoteInputMethod NotationMidiInput::noteInputMethod() const
{
    return m_notationInteraction->noteInput()->state().noteEntryMethod();
}

bool NotationMidiInput::isRealtime() const
{
    return isRealtimeAuto() || isRealtimeManual();
}

bool NotationMidiInput::isRealtimeAuto() const
{
    return noteInputMethod() == NoteInputMethod::REALTIME_AUTO;
}

bool NotationMidiInput::isRealtimeManual() const
{
    return noteInputMethod() == NoteInputMethod::REALTIME_MANUAL;
}

bool NotationMidiInput::isInputByDuration() const
{
    return noteInputMethod() == NoteInputMethod::BY_DURATION;
}

bool NotationMidiInput::isNoteInputMode() const
{
    return m_notationInteraction->noteInput()->isNoteInputMode();
}
