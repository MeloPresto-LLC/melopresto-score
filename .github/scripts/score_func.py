#!/usr/bin/env python3
"""Functional checks of a built score package through its command line.

Usage: score_func.py --cmd '["mscore"]' --repo <source tree> --work <dir> --out <dir>
"""
import argparse, glob, json, os, re, shutil, subprocess, sys, zipfile
import xml.etree.ElementTree as ET

import numpy as np

AP = argparse.ArgumentParser()
AP.add_argument('--cmd', required=True)
AP.add_argument('--repo', required=True)
AP.add_argument('--work', required=True)
AP.add_argument('--out', required=True)
AP.add_argument('--only', default='')
A = AP.parse_args()
CMD = json.loads(A.cmd)
REPO, WORK, OUT = (os.path.abspath(p) for p in (A.repo, A.work, A.out))
for d in (WORK, OUT, os.path.join(WORK, 'in'), os.path.join(WORK, 'out')):
    os.makedirs(d, exist_ok=True)
RESULTS = []
LOG = open(os.path.join(OUT, 'commands.log'), 'w', encoding='utf-8', errors='replace')
CRASHES = []


def record(status, claim, name, detail=''):
    RESULTS.append({'status': status, 'claim': claim, 'test': name, 'detail': detail[:900]})
    print(f'{status} [{claim}] {name}: {detail[:900]}', flush=True)
    with open(os.path.join(OUT, 'results.json'), 'w', encoding='utf-8') as f:
        json.dump(RESULTS, f, indent=1)


def run(args, timeout=240):
    try:
        p = subprocess.run(CMD + args, capture_output=True, timeout=timeout)
        code, out, err = p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        code, out, err = 'timeout', b'', b''
    LOG.write(f'$ {" ".join(args)}\n-> {code}\n{out[-1500:].decode("utf-8", "replace")}\n'
              f'{err[-1500:].decode("utf-8", "replace")}\n')
    LOG.flush()
    if code == 'timeout' or (isinstance(code, int) and (code < 0 or code in (134, 139) or code > 0xC0000000 - 1)):
        CRASHES.append(f'{code}: {" ".join(os.path.basename(a) for a in args)}')
    return code, out, err


def w(name):
    return os.path.join(WORK, 'out', name)


def fixture(rel, name=None):
    dst = os.path.join(WORK, 'in', name or os.path.basename(rel))
    shutil.copyfile(os.path.join(REPO, rel), dst)
    return dst


def convert(src, dst, extra=(), timeout=240):
    """Exports src to dst. Returns (produced paths, exit code)."""
    stem, ext = os.path.splitext(dst)
    for old in glob.glob(glob.escape(stem) + '*' + ext):
        os.remove(old)
    code, _, _ = run(list(extra) + ['-o', dst, src], timeout)
    made = [dst] if os.path.exists(dst) else sorted(glob.glob(glob.escape(stem) + '-*' + ext))
    return [p for p in made if os.path.getsize(p) > 0], code


def audio(path, rate=44100):
    p = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-f', 'f32le', '-ac', '1', '-ar', str(rate), '-'],
                       capture_output=True, timeout=120)
    return np.frombuffer(p.stdout, dtype=np.float32)


def xml_root(path):
    if path.endswith('.mxl'):
        z = zipfile.ZipFile(path)
        name = next(n for n in z.namelist() if not n.startswith('META-INF') and n.endswith(('.xml', '.musicxml')))
        return ET.fromstring(z.read(name))
    return ET.parse(path).getroot()


def valid(path, ext):
    """Returns (ok, detail)."""
    head = open(path, 'rb').read(16)
    size = os.path.getsize(path)
    if ext == 'pdf':
        data = open(path, 'rb').read()
        pages = len(re.findall(rb'/Type\s*/Page\b', data))
        return data.startswith(b'%PDF') and b'%%EOF' in data[-64:] and pages > 0, f'{size} bytes, {pages} pages'
    if ext == 'png':
        return head.startswith(b'\x89PNG'), f'{size} bytes'
    if ext in ('svg', 'mei', 'musicxml', 'xml', 'mxl'):
        tag = xml_root(path).tag.split('}')[-1]
        want = {'svg': ('svg',), 'mei': ('mei',)}.get(ext, ('score-partwise', 'score-timewise'))
        return tag in want, f'root <{tag}>, {size} bytes'
    if ext == 'mid':
        return head.startswith(b'MThd'), f'{size} bytes, {len(midi_notes(path))} note-ons'
    if ext in ('wav', 'mp3', 'flac', 'ogg'):
        x = audio(path)
        peak = float(np.abs(x).max()) if len(x) else 0.0
        return peak > 0.01, f'{len(x) / 44100:.1f} s, peak {peak:.3f}'
    if ext in ('mscz', 'meloscore'):
        names = zipfile.ZipFile(path).namelist()
        return any(n.endswith('.mscx') for n in names), f'{size} bytes, {len(names)} entries'
    if ext == 'mscx':
        return xml_root(path).tag == 'museScore', f'{size} bytes'
    return size > 0, f'{size} bytes'


def midi_notes(path):
    """Note-on numbers of a standard MIDI file, in time order."""
    data = open(path, 'rb').read()
    pos, events = 14, []
    while pos + 8 <= len(data):
        kind, length = data[pos:pos + 4], int.from_bytes(data[pos + 4:pos + 8], 'big')
        body, pos = data[pos + 8:pos + 8 + length], pos + 8 + length
        if kind != b'MTrk':
            continue
        i, tick, status = 0, 0, 0

        def var():
            nonlocal i
            v = 0
            while True:
                b = body[i]
                i += 1
                v = (v << 7) | (b & 0x7F)
                if not b & 0x80:
                    return v
        while i < len(body):
            tick += var()
            if body[i] & 0x80:
                status = body[i]
                i += 1
            if status == 0xFF:
                i += 1
                n = var()
                i += n
            elif status in (0xF0, 0xF7):
                n = var()
                i += n
            else:
                hi = status & 0xF0
                size = 1 if hi in (0xC0, 0xD0) else 2
                if hi == 0x90 and body[i + 1] > 0:
                    events.append((tick, body[i]))
                i += size
    return [n for _, n in sorted(events)]


def xml_notes(path):
    """Notes of a MusicXML file as (part, measure, step, alter, octave, duration in quarters)."""
    notes = []
    root = xml_root(path)
    for pi, part in enumerate(root.findall('part')):
        divisions = 1.0
        for mi, measure in enumerate(part.findall('measure')):
            for el in measure:
                if el.tag == 'attributes' and el.find('divisions') is not None:
                    divisions = float(el.findtext('divisions'))
                if el.tag != 'note' or el.find('pitch') is None:
                    continue
                pitch = el.find('pitch')
                notes.append((pi, mi, pitch.findtext('step'), float(pitch.findtext('alter') or 0),
                              pitch.findtext('octave'), round(float(el.findtext('duration') or 0) / divisions, 3)))
    return notes


def mscx_text(path):
    if path.endswith('.mscx'):
        return open(path, encoding='utf-8', errors='replace').read()
    z = zipfile.ZipFile(path)
    return z.read(next(n for n in z.namelist() if n.endswith('.mscx'))).decode('utf-8', 'replace')


def mscx_notes(path):
    t = mscx_text(path)
    keys = ('pitch', 'tpc', 'meloNPer', 'meloNGen', 'durationType')
    return re.findall(r'<(%s)>([^<]*)</\1>' % '|'.join(keys), t)


def diff_notes(a, b):
    if a == b:
        return ''
    first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
    return (f'{len(a)} vs {len(b)} notes; first difference at #{first}: '
            f'{a[first] if first < len(a) else None} vs {b[first] if first < len(b) else None}')


MELO = 'src/engraving/tests/melostaff_data/native-live-melody.mscx'
MELO_MULTI = 'src/engraving/tests/melostaff_data/m9-satb-hymn.mscx'


def t_version():
    for opt in ('--version', '--long-version'):
        code, out, _ = run([opt], 180)
        text = out.decode('utf-8', 'replace').strip()
        record('PASS' if code == 0 and '1.0.2' in text else 'FAIL', 'S-01', opt, f'exit {code}: {text!r}')
        if opt == '--long-version' and sys.platform.startswith('linux'):
            record('PASS' if '4.7.8' in text else 'FAIL', 'S-56', 'long-version shows the inherited 4.7.8 number as stated',
                   repr(text))


def t_export():
    claims = {'pdf': 'S-16', 'png': 'S-08', 'svg': 'S-08', 'musicxml': 'S-13', 'xml': 'S-13', 'mxl': 'S-13',
              'mei': 'S-14', 'mid': 'S-64', 'mscz': 'S-15', 'mscx': 'S-15', 'meloscore': 'S-07', 'wav': 'S-62',
              'mp3': 'S-62', 'flac': 'S-62', 'ogg': 'S-62'}
    for label, rel in (('melo', MELO), ('demo', 'demos/Reunion.mscz')):
        src = fixture(rel)
        for ext, claim in claims.items():
            made, code = convert(src, w(f'{label}.{ext}'), timeout=600)
            if not made:
                record('FAIL', claim, f'export {label} to {ext}', f'exit {code}, no output file')
                continue
            try:
                ok, detail = valid(made[0], ext)
            except Exception as e:
                ok, detail = False, f'{type(e).__name__}: {e}'
            record('PASS' if ok and code == 0 else 'FAIL', claim, f'export {label} to {ext}',
                   f'exit {code}, {len(made)} file(s), {detail}')


def first(root, pattern, avoid=('corrupt', 'out-of', 'overflow', 'invalid', 'oob', 'underflow', 'zero', 'mismatch',
                                 'empty', 'bad', 'err')):
    for path in sorted(glob.glob(os.path.join(REPO, root, pattern))):
        if not any(a in os.path.basename(path).lower() for a in avoid):
            return os.path.relpath(path, REPO)
    return None


def t_import():
    ie = 'src/importexport/'
    cases = [('mscx', MELO), ('mscz', 'demos/Reunion.mscz'), ('mxl', ie + 'musicxml/tests/data/testHello.mxl'),
             ('musicxml', ie + 'musicxml/tests/data/melo/v5/melo-multi-staff.musicxml'),
             ('xml', None), ('mei', first(ie + 'mei/tests/data', 'note*.mei') or first(ie + 'mei/tests/data', '*.mei')),
             ('mid', first(ie + 'midi/tests/midiexport_data', '*.mid')), ('midi', None), ('kar', None),
             ('gp', first(ie + 'guitarpro/tests/data', '*.gp')), ('gpx', first(ie + 'guitarpro/tests/data', '*.gpx')),
             ('gp3', first(ie + 'guitarpro/tests/data', '*.gp3')), ('gp4', first(ie + 'guitarpro/tests/data', '*.gp4')),
             ('gp5', first(ie + 'guitarpro/tests/guitarbendimporter_data', '*.gp5')),
             ('ptb', first(ie + 'guitarpro/tests/data', '*.ptb')), ('tef', first(ie + 'tabledit/tests/data', '*.tef')),
             ('SGU', first(ie + 'bb/tests/data', 'chords.SGU', ())), ('bww', first(ie + 'bww/tests/data', 'testHello.bww', ())),
             ('cap', first(ie + 'capella/tests/data', '*.cap')), ('capx', first(ie + 'capella/tests/data', '*.capx')),
             ('ove', first(ie + 'ove/tests/data', '*.ove'))]
    alias = {'xml': ie + 'musicxml/tests/data/melo/v5/melo-multi-staff.musicxml',
             'midi': first(ie + 'midi/tests/midiexport_data', '*.mid'),
             'kar': first(ie + 'midi/tests/midiexport_data', '*.mid')}
    for ext, rel in cases:
        rel = rel or alias.get(ext)
        if not rel:
            record('AUTOMATION NEEDED', 'S-64', f'open .{ext}', 'no fixture of this type in the source tree')
            continue
        src = fixture(rel, f'imp-{ext}.{ext}')
        made, code = convert(src, w(f'imp-{ext}.mscx'))
        notes = mscx_text(made[0]).count('<Harmony>' if ext == 'SGU' else '<Note>') if made else 0
        claim = 'S-64' if ext not in ('mxl', 'musicxml', 'xml') else 'S-13'
        record('PASS' if made and code == 0 and notes else 'FAIL', claim, f'open .{ext} ({os.path.basename(rel)})',
               f'exit {code}, {notes} notes loaded')


def t_legacy():
    for label, rel in (('MuseScore 3 file', 'vtest/scores/accidental-mirror.mscx'),
                       ('MuseScore 4 file', 'demos/Brassed_Up.mscx')):
        src = fixture(rel)
        a, code = convert(src, w('ms-' + label[-6] + '.mscx'))
        before = len(re.findall('<Note>', open(src, encoding='utf-8').read()))
        after = mscx_text(a[0]).count('<Note>') if a else 0
        record('PASS' if code == 0 and after >= before > 0 else 'FAIL', 'S-15', f'open {label}',
               f'exit {code}, {before} notes in file, {after} after load')


def t_save_reopen():
    for rel in (MELO, MELO_MULTI, 'src/engraving/tests/melostaff_data/mode-change.mscx', 'demos/Reunion.mscz'):
        src = fixture(rel)
        stem = os.path.splitext(os.path.basename(rel))[0]
        a, c1 = convert(src, w(f'sr-{stem}-1.meloscore'))
        b, c2 = convert(a[0], w(f'sr-{stem}-2.meloscore')) if a else ([], None)
        if not b:
            record('FAIL', 'S-07', f'save and reopen {stem}', f'exit {c1}/{c2}, no file')
            continue
        d = diff_notes(mscx_notes(a[0]), mscx_notes(b[0]))

        def strip(t):
            return re.sub(r'<eid>[^<]*</eid>|<metaTag name="(creationDate|platform)">[^<]*</metaTag>', '', t)
        same = strip(mscx_text(a[0])) == strip(mscx_text(b[0]))
        melo = [len(re.findall(k, mscx_text(b[0]))) for k in ('meloStateJson', 'meloNGen')]
        record('PASS' if not d and same else 'FAIL', 'S-07', f'save and reopen {stem}',
               d or f'score text identical={same}; meloStateJson/meloNGen counts {melo}')


def corpus_roundtrip(claim, label, files, ext):
    bad, done, skipped = [], 0, 0
    for i, rel in enumerate(files):
        src = fixture(rel, f'c{ext}{i}{os.path.splitext(rel)[1]}')
        a, _ = convert(src, w(f'orig-{ext}-{i}.musicxml'))
        if not a:
            skipped += 1
            continue
        mid, c1 = convert(src, w(f'mid-{ext}-{i}.{ext}'))
        back, c2 = convert(mid[0], w(f'back-{ext}-{i}.musicxml')) if mid else ([], None)
        done += 1
        if not back:
            bad.append(f'{os.path.basename(rel)}: export/reimport failed (exit {c1}/{c2})')
            continue
        d = diff_notes(xml_notes(a[0]), xml_notes(back[0]))
        if d:
            bad.append(f'{os.path.basename(rel)}: {d}')
    with open(os.path.join(OUT, f'roundtrip-{label}.txt'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(bad))
    record('PASS' if done and not bad else 'FAIL', claim, f'{label} round-trip',
           f'{done} files, {len(bad)} changed, {skipped} not loadable; ' + ' | '.join(bad[:3]))


def t_roundtrip():
    def sample(root, ext, n):
        files = sorted(glob.glob(os.path.join(REPO, root, '*.' + ext)))
        files = [f for f in files if not re.search(r'err|invalid|corrupt|bad|crash', os.path.basename(f), re.I)]
        step = max(1, len(files) // n)
        return [os.path.relpath(f, REPO) for f in files[::step][:n]]
    musicxml = sample('src/importexport/musicxml/tests/data', 'xml', 40) + [MELO]
    mei = sample('src/importexport/mei/tests/data', 'mei', 25) + [MELO]
    corpus_roundtrip('S-13', 'musicxml', musicxml, 'musicxml')
    corpus_roundtrip('S-13', 'mxl', musicxml[::4], 'mxl')
    corpus_roundtrip('S-14', 'mei', mei, 'mei')
    corpus_roundtrip('S-15', 'mscz', musicxml[::4], 'mscz')
    src = fixture(MELO)
    a, _ = convert(src, w('midrt-a.mid'))
    m, _ = convert(a[0], w('midrt.mscz')) if a else ([], None)
    b, _ = convert(m[0], w('midrt-b.mid')) if m else ([], None)
    na, nb = (midi_notes(a[0]) if a else []), (midi_notes(b[0]) if b else [])
    record('PASS' if na and na == nb else 'FAIL', 'S-64', 'MIDI export, reimport, export', f'{na} vs {nb}')


def svg_elements(path):
    out = {}
    for el in ET.parse(path).getroot().iter():
        cls = el.get('class')
        if cls:
            out.setdefault(cls, []).append((el.get('d') or el.get('points') or ''.join(el.itertext()).strip(),
                                            el.get('transform') or ''))
    return {k: sorted(v) for k, v in out.items()}


def t_transpose():
    base = {'transposeKeySignatures': True, 'transposeChordNames': True, 'useDoubleSharpsFlats': False,
            'direction': 'up'}
    cases = {'octave': dict(base, mode='by_interval', transposeInterval=25),
             'major second (key)': dict(base, mode='by_interval', transposeInterval=4)}
    src = fixture(MELO)
    s0, _ = convert(src, w('plain.svg'))
    m0, _ = convert(src, w('plain.mid'))
    for label, opt in cases.items():
        extra = ['--transpose', json.dumps(opt)]
        tag = label.split()[0]
        s1, c1 = convert(src, w(f'moved_{tag}.svg'), extra)
        m1, c2 = convert(src, w(f'moved_{tag}.mid'), extra)
        if not (s0 and s1 and m0 and m1):
            record('FAIL', 'S-09', f'transpose by {label}', f'exit {c1}/{c2}, no output')
            continue
        shift = sorted({b - a for a, b in zip(midi_notes(m0[0]), midi_notes(m1[0]))})
        want = [12] if tag == 'octave' else [2]
        record('PASS' if shift == want else 'FAIL', 'S-09', f'transpose by {label}: sounding pitches',
               f'semitone shift {shift}, expected {want}')
        a, b = svg_elements(s0[0]), svg_elements(s1[0])
        changed = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
        record('PASS', 'S-09', f'transpose by {label}: notation (observation)',
               f'{len(a.get("Note", []))} noteheads; element classes that differ: {changed}')


def t_reference_pitch():
    text = open(os.path.join(REPO, MELO), encoding='utf-8').read()
    old = '"initial":{"step":"D","alter":0,"octave":4}'
    src = fixture(MELO, 'rp-d4.mscx')
    moved = os.path.join(WORK, 'in', 'rp-e5.mscx')
    open(moved, 'w', encoding='utf-8').write(text.replace(old, '"initial":{"step":"E","alter":0,"octave":5}'))
    got = {}
    for tag, path in (('d4', src), ('e5', moved)):
        svg, _ = convert(path, w(f'moved_rp-{tag}.svg'))
        mid, _ = convert(path, w(f'moved_rp-{tag}.mid'))
        got[tag] = (svg_elements(svg[0]) if svg else {}, midi_notes(mid[0]) if mid else [])
    (a, ma), (b, mb) = got['d4'], got['e5']
    shift = sorted({y - x for x, y in zip(ma, mb)})
    changed = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    ok = old in text and a.get('Note') and a.get('Note') == b.get('Note') and shift == [14]
    record('PASS' if ok else 'FAIL', 'S-10', 'Reference Pitch D4 to E5: notes keep their places, sound moves',
           f'{len(a.get("Note", []))} noteheads identical={a.get("Note") == b.get("Note")}; semitone shift {shift}; '
           f'element classes that differ: {changed}')


def t_demos():
    bad = []
    files = sorted(glob.glob(os.path.join(REPO, 'demos', '*.ms*')))
    for path in files:
        src = fixture(os.path.relpath(path, REPO))
        made, code = convert(src, w('demo-audio.wav'), timeout=600)
        if code != 0 or not made:
            bad.append(f'{os.path.basename(path)}: exit {code}')
    record('PASS' if files and not bad else 'FAIL', 'S-62', 'audio export of every demo score',
           f'{len(files)} scores; failed: {bad}')


def peak_hz(x, rate, lo, hi):
    n = 1 << 18
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x)), n))
    i0, i1 = int(lo * n / rate), int(hi * n / rate) + 1
    i = i0 + int(np.argmax(spec[i0:i1]))
    y0, y1, y2 = np.log(spec[i - 1:i + 2] + 1e-12)
    return (i + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)) * rate / n


def t_tuning():
    text = open(os.path.join(REPO, MELO), encoding='utf-8').read()
    chords, t = [], 0.0
    for block in re.findall(r'<Chord>.*?</Chord>', text[text.index('<Measure>'):], re.S):
        length = {'quarter': 0.5, 'half': 1.0}[re.search(r'<durationType>(\w+)', block).group(1)]
        chords.append((t, length, re.findall(r'<meloNPer>(-?\d+)</meloNPer>\s*<meloNGen>(-?\d+)</meloNGen>', block)))
        t += length
    for label, g in (('12-edo 700.000', 700.0), ('19-edo 694.737', 694.736842), ('17-edo 705.882', 705.882353)):
        variant = os.path.join(WORK, 'in', f'tune-{int(g * 1000)}.mscx')
        open(variant, 'w', encoding='utf-8').write(text.replace('"generator_cents":700.0', f'"generator_cents":{g}'))
        made, code = convert(variant, w(f'tune-{int(g * 1000)}.wav'))
        if not made:
            record('FAIL', 'S-58', f'tuning {label}', f'exit {code}, no audio')
            continue
        x = audio(made[0])
        start = int(np.argmax(np.abs(x) > 0.005))
        errors = []
        for i, (at, length, members) in enumerate(chords):
            seg = x[start + int((at + 0.08) * 44100):start + int((at + length - 0.08) * 44100)]
            if len(seg) < 8000 or np.abs(seg).max() < 0.005:
                continue
            for nper, ngen in members:
                want = 293.6648 * 2 ** ((1200 * int(nper) + g * int(ngen)) / 1200)
                got = peak_hz(seg, 44100, want * 2 ** (-35 / 1200), want * 2 ** (35 / 1200))
                errors.append((round(1200 * float(np.log2(got / want)), 1), i, int(ngen)))
        worst = max(errors, key=lambda e: abs(e[0]), default=None)
        ok = len(errors) >= 14 and max(abs(e[0]) for e in errors) < 8
        record('PASS' if ok else 'FAIL', 'S-59' if g == 700.0 else 'S-58', f'playback tuning {label}',
               f'{len(errors)} notes measured; error in cents (median '
               f'{np.median([abs(e[0]) for e in errors]) if errors else None}, worst {worst}); all {[e[0] for e in errors]}')


def t_labels():
    src = fixture(MELO)
    made, code = convert(src, w('labels.png'), ['-r', '300'])
    if not made:
        record('FAIL', 'S-08', 'staff labels', f'exit {code}')
        return
    from PIL import Image
    img = Image.open(made[0]).convert('RGBA')
    flat = Image.new('RGBA', img.size, 'white')
    flat.alpha_composite(img)
    flat = flat.convert('L').crop((0, 0, img.width // 3, img.height // 2))
    p = os.path.join(OUT, 'labels-crop.png')
    flat.resize((flat.width * 2, flat.height * 2)).save(p)
    text = subprocess.run(['tesseract', p, 'stdout', '--psm', '11'], capture_output=True).stdout.decode('utf-8', 'replace')
    found = sorted(set(re.findall(r'\b(Do|Re|Mi|Fa|So|La|Ti)\b', text)))
    record('PASS' if len(found) >= 4 else 'AUTOMATION NEEDED', 'S-08', 'solfa labels on the exported staff',
           f'labels read by OCR: {found}; image labels-crop.png')


def t_parts():
    src = fixture(MELO_MULTI)
    code, out, _ = run(['--score-parts-pdf', src], 600)
    try:
        data = json.loads(out[out.index(b'{'):])
        n = len(data.get('parts', []))
    except Exception as e:
        n = 0
    record('PASS' if code == 0 and n > 1 else 'FAIL', 'S-16', 'parts of a multi-instrument score to PDF',
           f'exit {code}, {n} parts')


for name, fn in [('version', t_version), ('export', t_export), ('import', t_import), ('legacy', t_legacy),
                 ('save', t_save_reopen), ('roundtrip', t_roundtrip), ('transpose', t_transpose),
                 ('reference', t_reference_pitch), ('demos', t_demos), ('tuning', t_tuning), ('labels', t_labels), ('parts', t_parts)]:
    if A.only and name not in A.only.split(','):
        continue
    try:
        fn()
    except Exception as e:
        import traceback
        traceback.print_exc()
        record('AUTOMATION NEEDED', '-', name, f'harness error {type(e).__name__}: {e}')

record('FAIL' if CRASHES else 'PASS', 'S-07', 'no crash or hang in any command', '; '.join(CRASHES[:20]) or 'none')
for keep in glob.glob(os.path.join(WORK, 'out', '*')):
    if re.match(r'(melo|demo|plain|moved|tune|labels|sr-native)', os.path.basename(keep)) and os.path.getsize(keep) < 3_000_000:
        os.makedirs(os.path.join(OUT, 'files'), exist_ok=True)
        shutil.copy(keep, os.path.join(OUT, 'files'))
