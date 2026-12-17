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


def score_xml(events):
    notes = ''.join(
        f'<Chord><Note><pitch>{p}</pitch><meloNPer>{per}</meloNPer><meloNGen>{gen}</meloNGen>'
        + ('<Spanner type="Tie"><prev/></Spanner>' if continued else '')
        + '</Note></Chord>'
        for p, per, gen, continued in events
    )
    return f'<museScore><Score><Staff><Measure><voice>{notes}</voice></Measure></Staff></Score></museScore>'


class InstalledJammerOracleTest(unittest.TestCase):
    notes = [(62, 0, 0, False), (62, 0, 0, True), (63, -4, 7, False), (63, 3, -5, False)]

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / 'capture.meloscore'

    def write_score(self, notes, output=None):
        with zipfile.ZipFile(output or self.path, 'w') as archive:
            archive.writestr('META-INF/container.xml', '<container><rootfiles><rootfile full-path="score.mscx"/></rootfiles></container>')
            archive.writestr('score.mscx', score_xml(notes))

    def test_preserves_enharmonic_coordinates_and_tie(self):
        self.write_score(self.notes)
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

    @patch('check_installed_jammer_capture.subprocess.run')
    def test_zero_exit_without_output_is_not_a_pass(self, run):
        self.write_score(self.notes)
        run.return_value.returncode = 0
        with self.assertRaisesRegex(ValueError, 'did not reopen/save'):
            roundtrip(self.path, ['test-score'])


if __name__ == '__main__':
    unittest.main()
