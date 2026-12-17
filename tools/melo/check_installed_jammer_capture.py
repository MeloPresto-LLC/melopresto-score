#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check a real Jammer capture by opening and saving it with installed Score."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

EXPECTED = [(62, 0, 0), (63, -4, 7), (63, 3, -5)]


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def mscx(path):
    if path.suffix.lower() == '.mscx':
        return ET.parse(path).getroot()
    if path.suffix.lower() != '.meloscore':
        raise ValueError('Provide a native .meloscore or .mscx score')
    with zipfile.ZipFile(path) as archive:
        container = ET.fromstring(archive.read('META-INF/container.xml'))
        candidates = [root.get('full-path') for root in container.findall('.//rootfile')]
        candidates = [name for name in candidates if name and name.endswith('.mscx')]
        if len(candidates) != 1 or archive.namelist().count(candidates[0]) != 1:
            raise ValueError('Expected exactly one main score in .meloscore')
        return ET.fromstring(archive.read(candidates[0]))


def native_events(path):
    staves = mscx(path).findall('./Score/Staff')
    if len(staves) != 1:
        raise ValueError('Expected the one-staff Jammer regression fixture')
    events = []
    for event in staves[0].findall('./Measure/voice/Chord/Note'):
        values = tuple(event.findtext(key) for key in ('pitch', 'meloNPer', 'meloNGen'))
        if any(value is None for value in values):
            raise ValueError(f'Note lacks native coordinates: {values}')
        events.append((tuple(map(int, values)), event.find('./Spanner[@type="Tie"]/prev') is not None))
    onsets = [coordinates for coordinates, continued in events if not continued]
    if onsets != EXPECTED:
        raise ValueError(f'Expected Re₀, Ri₀, Me₀ onsets {EXPECTED}; got {onsets}')
    current = None
    for coordinates, continued in events:
        if continued and coordinates != current:
            raise ValueError(f'Tie changed native coordinates: {current} → {coordinates}')
        if not continued:
            current = coordinates
    return events


def roundtrip(capture, command):
    original_hash = sha256(capture)
    original_events = native_events(capture)
    # Snap confinement can hide host /tmp. Use the already-accessible capture directory.
    with tempfile.TemporaryDirectory(prefix='jammer-score-qa-', dir=capture.parent) as scratch:
        reopened = Path(scratch) / 'reopened.meloscore'
        result = subprocess.run(
            [*command, '-t', '-o', str(reopened), str(capture)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120, check=False,
        )
        if result.returncode or not reopened.is_file():
            raise ValueError(f'Score did not reopen/save the captured file (exit {result.returncode})')
        if native_events(reopened) != original_events:
            raise ValueError('Reopened score changed notes or tie continuations')
        if sha256(capture) != original_hash:
            raise ValueError('Score changed the original captured file')
        return {
            'result': 'pass',
            'scope': 'native capture and installed Score reopen/save; LAN and audio observations separate',
            'capture_sha256': original_hash,
            'reopened_sha256': sha256(reopened),
            'note_onsets': EXPECTED,
            'tie_continuations': sum(continued for _, continued in original_events),
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', required=True, type=Path)
    parser.add_argument('--score-command', required=True, nargs='+',
                        help='Installed executable, or e.g. snap run melopresto-score')
    args = parser.parse_args()
    try:
        print(json.dumps(roundtrip(args.capture.resolve(), args.score_command), indent=2))
    except (OSError, ValueError, subprocess.TimeoutExpired, ET.ParseError, zipfile.BadZipFile, KeyError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
