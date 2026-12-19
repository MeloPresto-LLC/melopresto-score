#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline checks for the installed Jammer capture oracle (not a pairing test)."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_installed_jammer_capture import native_events, roundtrip


def note_xml(p, per, gen, continued=False):
    return (f'<Note><pitch>{p}</pitch><meloNPer>{per}</meloNPer><meloNGen>{gen}</meloNGen>'
            + ('<Spanner type="Tie"><prev/></Spanner>' if continued else '')
            + '</Note>')


def chord_xml(notes):
    return '<Chord>' + ''.join(note_xml(*note) for note in notes) + '</Chord>'


def score_xml(events):
    return measures_xml([[''.join(chord_xml([event]) for event in events)]])


def measures_xml(measures):
    """Build a score from measures, each a list of <voice> contents given as XML strings."""
    body = ''.join(
        '<Measure>' + ''.join(f'<voice>{voice}</voice>' for voice in voices) + '</Measure>'
        for voices in measures
    )
    return f'<museScore><Score><Staff>{body}</Staff></Score></museScore>'


class InstalledJammerOracleTest(unittest.TestCase):
    notes = [(62, 0, 0, False), (62, 0, 0, True), (63, -4, 7, False), (63, 3, -5, False)]

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / 'capture.meloscore'

    def write_xml(self, xml, output=None):
        with zipfile.ZipFile(output or self.path, 'w') as archive:
            archive.writestr('META-INF/container.xml', '<container><rootfiles><rootfile full-path="score.mscx"/></rootfiles></container>')
            archive.writestr('score.mscx', xml)

    def write_score(self, notes, output=None):
        self.write_xml(score_xml(notes), output)

    def test_preserves_enharmonic_coordinates_and_tie(self):
        self.write_score(self.notes)
        expected = [((p, per, gen), tie) for p, per, gen, tie in self.notes]
        self.assertEqual(native_events(self.path), expected)

    def test_accepts_melody_split_across_measures_and_tuplets(self):
        first, second, third, fourth = [chord_xml([note]) for note in self.notes]
        self.write_xml(measures_xml([
            [f'<TimeSig><sigN>4</sigN><sigD>4</sigD></TimeSig>{first}{second}<Rest><durationType>quarter</durationType></Rest>'],
            [f'<Tuplet><normalNotes>2</normalNotes></Tuplet>{third}{fourth}<endTuplet/>'],
        ]))
        expected = [((p, per, gen), tie) for p, per, gen, tie in self.notes]
        self.assertEqual(native_events(self.path), expected)

    def test_rejects_same_key_when_coordinates_collapse(self):
        self.write_score(self.notes[:-1] + [(63, -4, 7, False)])
        with self.assertRaisesRegex(ValueError, 'onsets'):
            native_events(self.path)

    def test_rejects_tie_with_different_coordinates(self):
        self.write_score([self.notes[0], (62, 0, 1, True), *self.notes[2:]])
        with self.assertRaisesRegex(ValueError, 'Tie changed'):
            native_events(self.path)

    def test_rejects_three_expected_notes_stacked_in_one_chord(self):
        # One onset, even though the flattened note list matches the expected onsets.
        self.write_xml(measures_xml([[chord_xml([(62, 0, 0), (63, -4, 7), (63, 3, -5)])]]))
        with self.assertRaisesRegex(ValueError, 'one note per chord'):
            native_events(self.path)

    def test_rejects_expected_notes_spread_across_overlapping_voices(self):
        first, second, third, fourth = [chord_xml([note]) for note in self.notes]
        self.write_xml(measures_xml([[first + second, third + fourth]]))
        with self.assertRaisesRegex(ValueError, 'voices'):
            native_events(self.path)

    def test_rejects_second_voice_in_a_later_measure(self):
        first, second, third, fourth = [chord_xml([note]) for note in self.notes]
        self.write_xml(measures_xml([[first + second], [third, fourth]]))
        with self.assertRaisesRegex(ValueError, 'voices'):
            native_events(self.path)

    @patch('check_installed_jammer_capture.subprocess.run')
    def test_roundtrip_checks_output_from_the_selected_command(self, run):
        self.write_score(self.notes)

        def convert(arguments, **kwargs):
            self.assertEqual(arguments[:3], ['snap', 'run', 'test-score'])
            self.assertEqual(arguments[-1], str(self.path))
            self.write_score(self.notes, arguments[-2])
            run.return_value.returncode = 0
            return run.return_value

        run.side_effect = convert
        result = roundtrip(self.path, ['snap', 'run', 'test-score'])
        self.assertEqual(result['result'], 'pass')
        self.assertEqual(result['tie_continuations'], 1)

    def regrouped_roundtrip(self, regrouped_xml):
        self.write_score(self.notes)

        def convert(arguments, **kwargs):
            self.write_xml(regrouped_xml, arguments[-2])
            run.return_value.returncode = 0
            return run.return_value

        with patch('check_installed_jammer_capture.subprocess.run') as run:
            run.side_effect = convert
            roundtrip(self.path, ['test-score'])

    def test_rejects_regrouping_into_one_chord_only_on_reopen(self):
        # The tied Re₀ pair collapses with Ri₀ and Me₀ into a single chord after reopening.
        with self.assertRaisesRegex(ValueError, 'one note per chord'):
            self.regrouped_roundtrip(measures_xml([[
                chord_xml([(62, 0, 0), (63, -4, 7), (63, 3, -5)])]]))

    def test_rejects_regrouping_into_overlapping_voices_only_on_reopen(self):
        first, second, third, fourth = [chord_xml([note]) for note in self.notes]
        with self.assertRaisesRegex(ValueError, 'voices'):
            self.regrouped_roundtrip(measures_xml([[first + second, third + fourth]]))

    @patch('check_installed_jammer_capture.subprocess.run')
    def test_zero_exit_without_output_is_not_a_pass(self, run):
        self.write_score(self.notes)
        run.return_value.returncode = 0
        with self.assertRaisesRegex(ValueError, 'did not reopen/save'):
            roundtrip(self.path, ['test-score'])


if __name__ == '__main__':
    unittest.main()
