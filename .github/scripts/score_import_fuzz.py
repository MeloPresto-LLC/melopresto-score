# Import crash and fuzz testing of a packaged MeloPresto Score.
#
# Builds a corpus from the test data in a source tree plus seeded mutants of it,
# then converts every file with the packaged application's command line
# (APP -o out.pdf input). The per-file limit is hang detection only.
#
#   python score_import_fuzz.py corpus SOURCE_TREE CORPUS_DIR
#   python score_import_fuzz.py run CORPUS_DIR RESULT_DIR --command JSON [options]
import argparse
import collections
import concurrent.futures
import io
import json
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import zipfile

SEED = 20270102
MEMORY_LIMIT = 3 * 1024 ** 3
IMPORTABLE = ['mscz', 'mscx', 'musicxml', 'xml', 'mxl', 'mid', 'midi', 'kar', 'gp', 'gpx', 'gp3', 'gp4',
              'gp5', 'ptb', 'cap', 'capx', 'bww', 'mei', 'mnx', 'tef', 'ove', 'scw', 'sgu', 'mgu', 'md']
MUTANTS_PER_FORMAT = 110
MUTATIONS = ['truncate', 'bitflip', 'bytes', 'dupchunk', 'delchunk', 'numbers', 'strings']
XML_MUTATIONS = ['xmldrop', 'xmldup', 'xmlbroken', 'xmlnest']
ZIPPED = ['mscz', 'mxl', 'gp', 'capx']
HUGE_NUMBERS = [b'0', b'-1', b'2147483647', b'-2147483648', b'4294967296', b'999999999999999999999',
                b'1e308', b'NaN', b'1/0', b'65536']


def mutate(data, kind, rng):
    if not data:
        return data
    size = len(data)
    if kind == 'truncate':
        return data[:rng.randrange(size)]
    if kind == 'bitflip':
        out = bytearray(data)
        for _ in range(rng.choice([1, 4, 16, 64])):
            out[rng.randrange(size)] ^= 1 << rng.randrange(8)
        return bytes(out)
    if kind == 'bytes':
        out = bytearray(data)
        for _ in range(rng.choice([1, 8, 32])):
            at = rng.randrange(size)
            out[at:at + 4] = rng.choice([b'\xff\xff\xff\xff', b'\x00\x00\x00\x00', b'\x7f\xff\xff\xff', b'\x80\x00\x00\x00'])
        return bytes(out)
    if kind in ('dupchunk', 'delchunk'):
        start = rng.randrange(size)
        end = min(size, start + rng.randrange(1, max(2, size // 4)))
        if kind == 'delchunk':
            return data[:start] + data[end:]
        return data[:end] + data[start:end] * rng.choice([1, 2, 16]) + data[end:]
    if kind == 'numbers':
        found = list(re.finditer(rb'(?<=>)-?\d+(?=<)|(?<=")-?\d+(?=")', data))
        if not found:
            return mutate(data, 'bytes', rng)
        out = bytearray(data)
        for match in sorted(rng.sample(found, min(len(found), rng.choice([1, 3, 10]))),
                            key=lambda m: m.start(), reverse=True):
            out[match.start():match.end()] = rng.choice(HUGE_NUMBERS)
        return bytes(out)
    if kind == 'strings':
        found = list(re.finditer(rb'(?<=>)[^<\r\n]{1,60}(?=<)', data))
        if not found:
            return mutate(data, 'dupchunk', rng)
        match = rng.choice(found)
        value = rng.choice([b'A' * 200000, b'', b'%s%n%s%n', b'\xef\xbf\xbf\xed\xa0\x80', b'&#0;', b'../../../../x'])
        return data[:match.start()] + value + data[match.end():]
    elements = list(re.finditer(rb'<([A-Za-z][\w.-]*)[^<>]*(?<!/)>', data))
    if not elements:
        return mutate(data, 'bytes', rng)
    match = rng.choice(elements)
    closing = data.find(b'</' + match.group(1) + b'>', match.end())
    end = closing + len(match.group(1)) + 3 if closing >= 0 else match.end()
    if kind == 'xmldrop':
        return data[:match.start()] + data[end:]
    if kind == 'xmldup':
        return data[:end] + data[match.start():end] * rng.choice([1, 50]) + data[end:]
    if kind == 'xmlbroken':
        return data[:match.start()] + rng.choice([b'<', b'</zz>', b'<a b=">', b'<![CDATA[', b'&undefined;']) + data[match.end():]
    name = match.group(1)
    depth = rng.choice([1000, 100000])
    return data[:match.start()] + (b'<' + name + b'>') * depth + data[match.start():]


def mutate_zip(data, kind, rng):
    """Changes one member and writes a well-formed archive, so the parser behind the zip layer is reached."""
    try:
        source = zipfile.ZipFile(io.BytesIO(data))
        names = [n for n in source.namelist() if not n.endswith('/')]
        scores = [n for n in names if n.lower().endswith(('.mscx', '.xml', '.musicxml', '.gpif'))] or names
        target = rng.choice(scores)
        out = io.BytesIO()
        with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as archive:
            for name in names:
                member = source.read(name)
                if name == target:
                    member = mutate(member, kind, rng)
                info = zipfile.ZipInfo(name, (2027, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                archive.writestr(info, member)
        return out.getvalue()
    except Exception:
        return mutate(data, 'bytes', rng)


def originals(source):
    found = []
    for top in ['src', 'vtest']:
        for folder, dirs, files in os.walk(os.path.join(source, top)):
            dirs.sort()
            relative = os.path.relpath(folder, source).replace(os.sep, '/')
            if top == 'src' and '/tests' not in relative:
                continue
            for name in sorted(files):
                extension = name.rsplit('.', 1)[-1].lower()
                if '.' in name and extension in IMPORTABLE:
                    found.append((relative + '/' + name, os.path.join(folder, name), extension))
    return sorted(found)


def build_corpus(source, out):
    os.makedirs(out)
    manifest = []

    def add(extension, mutation, origin, data):
        stem = re.sub(r'[^A-Za-z0-9_-]', '_', origin.rsplit('/', 1)[-1].rsplit('.', 1)[0])[:40]
        name = f'{len(manifest):05d}-{mutation}-{stem}.{extension}'
        with open(os.path.join(out, name), 'wb') as stream:
            stream.write(data)
        manifest.append({'file': name, 'mutation': mutation, 'origin': origin, 'format': extension})

    by_format = collections.defaultdict(list)
    for origin, path, extension in originals(source):
        with open(path, 'rb') as stream:
            data = stream.read()
        add(extension, 'original', origin, data)
        by_format[extension].append((origin, data))
    for extension in sorted(by_format):
        rng = random.Random(f'{SEED}-{extension}')
        items = by_format[extension]
        kinds = list(MUTATIONS)
        if extension in ZIPPED or items[0][1].lstrip()[:1] == b'<':
            kinds += XML_MUTATIONS
        for number in range(MUTANTS_PER_FORMAT):
            kind = kinds[number % len(kinds)]
            origin, data = items[rng.randrange(len(items))]
            if len(data) > 2_000_000:
                continue
            if extension in ZIPPED and number % 2 == 0:
                add(extension, 'zip' + kind, origin, mutate_zip(data, kind, rng))
            else:
                add(extension, kind, origin, mutate(data, kind, rng))
    # Edge cases for every extension the importers accept.
    rng = random.Random(f'{SEED}-edges')
    for extension in IMPORTABLE:
        add(extension, 'empty', 'generated/empty.' + extension, b'')
        add(extension, 'onebyte', 'generated/onebyte.' + extension, b'<')
        add(extension, 'random', 'generated/random.' + extension, bytes(rng.getrandbits(8) for _ in range(65536)))
        add(extension, 'zeros', 'generated/zeros.' + extension, bytes(1 << 20))
    head = b'<?xml version="1.0"?>'
    bomb = head + b'<!DOCTYPE s [<!ENTITY a "aaaaaaaaaa">' + b''.join(
        b'<!ENTITY %c "%s">' % (c, (b'&%c;' % (c - 1)) * 10) for c in range(ord('b'), ord('j'))) + b']>'
    for extension in ['musicxml', 'mscx', 'mei']:
        root = {'musicxml': b'score-partwise', 'mscx': b'museScore', 'mei': b'mei'}[extension]
        add(extension, 'entitybomb', 'generated/bomb.' + extension, bomb + b'<' + root + b'>&i;</' + root + b'>')
        add(extension, 'deep', 'generated/deep.' + extension, head + b'<' + root + b'>' + b'<a>' * 2_000_000)
    note = b'<note><pitch><step>C</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>'
    measure = b'<measure number="1"><attributes><divisions>1</divisions></attributes>' + note * 4 + b'</measure>'
    add('musicxml', 'huge', 'generated/huge.musicxml', head + b'<score-partwise version="4.0"><part-list><score-part id="P1">'
        b'<part-name>P</part-name></score-part></part-list><part id="P1">' + measure * 5000 + b'</part></score-partwise>')
    track = b'\x00\x90\x3c\x40\x01\x80\x3c\x00' * 200000 + b'\x00\xff\x2f\x00'
    add('mid', 'huge', 'generated/huge.mid', b'MThd\x00\x00\x00\x06\x00\x00\x00\x01\x01\xe0MTrk' +
        len(track).to_bytes(4, 'big') + track)
    bomb_zip = io.BytesIO()
    with zipfile.ZipFile(bomb_zip, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(zipfile.ZipInfo('score.mscx'), bytes(300_000_000), zipfile.ZIP_DEFLATED)
    add('mscz', 'zipbomb', 'generated/bomb.mscz', bomb_zip.getvalue())
    with open(os.path.join(out, 'manifest.json'), 'w') as stream:
        json.dump(manifest, stream, indent=0)
    counts = collections.Counter((m['format'], 'original' if m['mutation'] == 'original' else 'generated') for m in manifest)
    print(f'corpus: {len(manifest)} files')
    for key in sorted(counts):
        print(f'  {key[0]:10} {key[1]:10} {counts[key]}')


def convert(command, path, output, environment, limit):
    """Returns (exit status or None on a hang, output text, seconds, process id)."""
    start = time.time()
    windows = sys.platform == 'win32'
    log = output + '.log'
    with open(log, 'wb') as stream:
        process = subprocess.Popen(command + ['-o', output, path], stdout=stream, stderr=subprocess.STDOUT,
                                   stdin=subprocess.DEVNULL, env=environment, start_new_session=not windows)
        hungry = False
        peak, cpu = 0, 0.0
        try:
            while True:
                try:
                    status = process.wait(timeout=2)
                    break
                except subprocess.TimeoutExpired:
                    used, spent = usage(process.pid)
                    peak, cpu = max(peak, used), max(cpu, spent)
                    hungry = used > MEMORY_LIMIT
                    if hungry or time.time() - start >= limit:
                        raise
        except subprocess.TimeoutExpired:
            status = None
            stack = output + '.sample'
            if sys.platform == 'darwin':
                subprocess.run(['sample', str(process.pid), '1', '-file', stack], capture_output=True)
            if sys.platform.startswith('linux'):
                for extra in json.loads(os.environ.get('KILL_COMMANDS', '[]')):
                    subprocess.run(extra, capture_output=True)
            if windows:
                subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)], capture_output=True)
            else:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except (ProcessLookupError, PermissionError):
                    process.kill()
            process.wait()
    with open(log, 'rb') as stream:
        raw = stream.read()
    os.remove(log)
    if status is None and os.path.exists(output + '.sample'):
        with open(output + '.sample', 'rb') as stream:
            raw += b'\n--- stack sample at the time limit ---\n' + stream.read()[:40000]
        os.remove(output + '.sample')
    if peak:
        raw += f'\n--- peak memory {peak >> 20} MB, processor time {cpu:.0f} s ---\n'.encode()
    if hungry:
        raw += b'\n--- stopped: more than the memory limit ---\n'
        status = 'memory'
    text = (raw[:20000] + b'\n...\n' + raw[-60000:] if len(raw) > 80000 else raw).decode('utf-8', 'replace')
    return status, text, time.time() - start, process.pid


def usage(pid):
    """Memory in bytes and processor seconds of the process and its children; zeros without psutil."""
    try:
        import psutil
    except ImportError:
        return 0, 0.0
    try:
        root = psutil.Process(pid)
        processes = [root] + root.children(recursive=True)
    except psutil.Error:
        return 0, 0.0
    memory, seconds = 0, 0.0
    for process in processes:
        try:
            memory += process.memory_info().rss
            seconds += sum(process.cpu_times()[:2])
        except psutil.Error:
            pass
    return memory, seconds


def classify(status, produced, text):
    if status == 'memory':
        return 'memory'
    if status is None:
        return 'hang'
    if status < 0 or (sys.platform != 'win32' and 128 < status < 160):
        return 'crash'
    if sys.platform == 'win32' and (status & 0xffffffff) >= 0x40000000 and (status & 0xffffffff) < 0xffffff00:
        return 'crash'
    if status == 0:
        return 'ok' if produced else 'no-output'
    return 'rejected'


def run_corpus(arguments):
    command = json.loads(arguments.command)
    corpus = os.path.abspath(arguments.corpus)
    results = os.path.abspath(arguments.results)
    saved = os.path.join(results, 'crashes')
    work = os.path.abspath(arguments.work or os.path.join(results, 'work'))
    os.makedirs(saved, exist_ok=True)
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(corpus, 'manifest.json')) as stream:
        manifest = json.load(stream)
    lock = threading.Lock()
    local = threading.local()
    counter = iter(range(1000))
    done = 0
    # --resume keeps the rows already written and converts only the remaining files.
    finished = []
    if arguments.resume and os.path.exists(os.path.join(results, 'results.jsonl')):
        with open(os.path.join(results, 'results.jsonl'), encoding='utf-8') as stream:
            for line in stream:
                try:
                    finished.append(json.loads(line))
                except ValueError:
                    pass
    log = open(os.path.join(results, 'results.jsonl'), 'w', encoding='utf-8')
    log.writelines(json.dumps(row) + '\n' for row in finished)
    skip = {row['file'] for row in finished}
    log.flush()
    if arguments.only:
        with open(arguments.only) as stream:
            wanted = set(json.load(stream))
        manifest = [item for item in manifest if item['file'] in wanted]
    index, count = map(int, arguments.shard.split('/'))
    remaining = [item for number, item in enumerate(manifest) if item['file'] not in skip and number % count == index]
    done = len(skip)

    def environment():
        if not hasattr(local, 'environment'):
            with lock:
                number = next(counter)
            local.environment = dict(os.environ)
            if arguments.homes:
                home = os.path.join(os.path.abspath(arguments.homes), f'worker{number}')
                os.makedirs(home, exist_ok=True)
                local.environment.update(HOME=home, CFFIXED_USER_HOME=home)
        return local.environment

    def one(item, limit):
        path = os.path.join(corpus, item['file'])
        output = os.path.join(work, item['file'] + '.pdf')
        status, text, seconds, pid = convert(command, path, output, environment(), limit)
        produced = False
        for name in os.listdir(work) if status == 0 else []:
            if name.startswith(item['file']) and name.endswith('.pdf') and os.path.getsize(os.path.join(work, name)):
                produced = True
        for name in [item['file'] + '.pdf']:
            if os.path.exists(os.path.join(work, name)):
                os.remove(os.path.join(work, name))
        asserts = sorted({line.strip()[-300:] for line in text.splitlines()
                          if re.search(r'assert(ion)? ?fail|ASSERT|Q_ASSERT', line, re.I)})[:10]
        return dict(item, outcome=classify(status, produced, text), status=status, seconds=round(seconds, 1),
                    pid=pid, asserts=asserts), text

    confirmed = collections.Counter(row['format'] for row in finished if row['outcome'] == 'hang')

    def record(item):
        nonlocal done
        result, text = one(item, arguments.limit)
        if result['outcome'] == 'hang' and confirmed[item['format']] < arguments.confirm:
            # Confirm alone-sized limit, so a busy machine is not reported as a hang.
            result, text = one(item, arguments.limit * 3)
            result['first_attempt'] = 'hang'
            if result['outcome'] == 'hang':
                confirmed[item['format']] += 1
        if result['outcome'] in ('crash', 'hang', 'memory', 'no-output') or result['asserts']:
            with open(os.path.join(saved, item['file'] + '.output.txt'), 'w', encoding='utf-8') as stream:
                stream.write(text)
        if result['outcome'] in ('crash', 'hang', 'memory', 'no-output'):
            shutil.copy(os.path.join(corpus, item['file']), os.path.join(saved, item['file']))
        if result['outcome'] != 'ok':
            result['tail'] = text[-600:]
        with lock:
            log.write(json.dumps(result) + '\n')
            log.flush()
            done += 1
            if done % 250 == 0 or result['outcome'] in ('crash', 'hang', 'memory'):
                print(f'{done}/{len(manifest)} {result["outcome"]} {item["file"]} {result["status"]}', flush=True)

    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        list(pool.map(record, remaining))
    log.close()
    with open(os.path.join(results, 'results.jsonl'), encoding='utf-8') as stream:
        rows = [json.loads(line) for line in stream]
    summary = {'files': len(rows), 'outcomes': collections.Counter(r['outcome'] for r in rows),
               'originals': collections.Counter(r['outcome'] for r in rows if r['mutation'] == 'original'),
               'with_asserts': sum(bool(r['asserts']) for r in rows)}
    with open(os.path.join(results, 'summary.json'), 'w') as stream:
        json.dump(summary, stream, indent=1)
    print(json.dumps(summary))
    if not summary['outcomes'].get('ok') and not arguments.only:
        sys.exit('no file converted at all: the harness is broken, so the results prove nothing')


def main():
    parser = argparse.ArgumentParser()
    actions = parser.add_subparsers(dest='action', required=True)
    build = actions.add_parser('corpus')
    build.add_argument('source')
    build.add_argument('out')
    run = actions.add_parser('run')
    run.add_argument('corpus')
    run.add_argument('results')
    run.add_argument('--command', required=True, help='JSON list that starts the application')
    run.add_argument('--jobs', type=int, default=os.cpu_count())
    run.add_argument('--limit', type=int, default=60, help='seconds after which a conversion is a hang')
    run.add_argument('--confirm', type=int, default=3,
                     help='hangs of each format that are repeated with three times the limit')
    run.add_argument('--resume', action='store_true', help='skip files already in results.jsonl')
    run.add_argument('--only', help='JSON list of the corpus files to convert')
    run.add_argument('--shard', default='0/1', help='I/N: convert only every Nth file, starting at file I')
    run.add_argument('--work', help='folder for the converted files')
    run.add_argument('--homes', help='give each worker its own home folder under this one')
    arguments = parser.parse_args()
    if arguments.action == 'corpus':
        build_corpus(arguments.source, arguments.out)
    else:
        run_corpus(arguments)


if __name__ == '__main__':
    main()
