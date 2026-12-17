#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check the Bonjour and native score captures from docs/jammer-lan-regression.md."""

import argparse
from pathlib import Path
import xml.etree.ElementTree as ET


def check_discovery(hostname, browse, ptr):
    label = hostname.split('.')[0]
    service = '_melopresto-score._tcp.'
    if not label or not any('Add' in row and row[-2:] == [service, label]
                            for row in map(str.split, browse.splitlines())):
        raise ValueError(f'No browse result for {label!r}')
    expected = f'{label}.{service}local.'
    if not any('Add' in row and row[-1] == expected for row in map(str.split, ptr.splitlines())):
        raise ValueError(f'Missing single-label PTR {expected}')


def check_notes(path):
    # A single press may create multiple tied quarters. Count the onsets.
    staff = ET.parse(path).find('./Score/Staff')
    if staff is None or staff.find('./Measure/voice/Chord/Note') is None:
        raise ValueError('No notes on the test staff')
    events = []
    for note in staff.findall('./Measure/voice/Chord/Note'):
        if note.find('./Spanner[@type="Tie"]/prev') is None:
            events.append((note.findtext('pitch'), note.findtext('meloNPer'), note.findtext('meloNGen')))
    # (MIDI pitch, period, generator) for the blank fixture in the default layout.
    if events != [('62', '0', '0'), ('63', '-4', '7'), ('63', '3', '-5')]:
        raise ValueError(f'Expected native Re, Ri and Me in order, found {events}')
    return events


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('hostname')
    parser.add_argument('browse', type=Path)
    parser.add_argument('ptr', type=Path)
    parser.add_argument('score', type=Path)
    args = parser.parse_args()
    try:
        check_discovery(args.hostname, args.browse.read_text(), args.ptr.read_text())
        print('Single-label discovery passed. Native note onsets', check_notes(args.score))
    except (ValueError, OSError, ET.ParseError) as error:
        parser.error(str(error))
