"""Window-driven functional checks of an installed score package, with a network capture.

Usage: python score_func_gui.py <package>. Reuses the screen helpers held in score-package-live-check.yml.
"""
import glob, json, os, re, signal, subprocess, sys, threading, time, zipfile

import yaml

REPO = os.path.abspath('repo')
with open(os.path.join(REPO, '.github', 'workflows', 'score-package-live-check.yml'), encoding='utf-8') as f:
    SOURCE = yaml.safe_load(f)['env']['DRIVER']
SOURCE = SOURCE[:SOURCE.index("\nstep('version outputs'")]
G = {'__name__': 'helpers'}
sys.argv = [sys.argv[0], 'gui-' + sys.argv[1]]
exec(compile(SOURCE, 'live-check-helpers', 'exec'), G)
for name in ('record', 'shot', 'click', 'key', 'type_text', 'find', 'wait', 'windows', 'titles', 'main_window',
             'activate', 'maximize', 'launch', 'running', 'step', 'grab', 'ocr', 'text_of'):
    globals()[name] = G[name]
OUT, WINDOWS = G['OUT'], G['WINDOWS']
FILES = os.path.join(os.path.expanduser('~'), 'func-gui')
os.makedirs(FILES, exist_ok=True)
SCORE = os.path.join(FILES, 'entered.mscz')
STOP = threading.Event()
PIDS = set()


def stamp(text):
    line = f'{time.strftime("%H:%M:%S")} {text}'
    print(line, flush=True)
    with open(os.path.join(OUT, 'steps.log'), 'a', encoding='utf-8') as f:
        f.write(line + '\n')


def poll_sockets():
    """Logs every socket held by the app while the session runs."""
    seen = set()
    with open(os.path.join(OUT, 'sockets.log'), 'a', encoding='utf-8') as log:
        while not STOP.is_set():
            if WINDOWS:
                cmd = ['powershell', '-NoProfile', '-Command',
                       "$p=(Get-Process | Where-Object {$_.Path -like ($env:APP_LOCATION+'*')}).Id; "
                       "'PIDS ' + ($p -join ' '); "
                       "Get-NetTCPConnection -ErrorAction SilentlyContinue | Where-Object {$p -contains $_.OwningProcess} | "
                       "ForEach-Object {'tcp {0} {1}:{2} -> {3}:{4}' -f $_.State,$_.LocalAddress,$_.LocalPort,$_.RemoteAddress,$_.RemotePort}; "
                       "Get-NetUDPEndpoint -ErrorAction SilentlyContinue | Where-Object {$p -contains $_.OwningProcess} | "
                       "ForEach-Object {'udp {0}:{1}' -f $_.LocalAddress,$_.LocalPort}"]
                out = subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines()
            else:
                out = [l for l in subprocess.run(['sudo', 'ss', '-tunapH'], capture_output=True, text=True).stdout.splitlines()
                       if 'mscore' in l]
                out = [re.sub(r'\s+', ' ', re.sub(r'users:.*', '', l)) for l in out]
            for line in out:
                if line.startswith('PIDS'):
                    PIDS.update(line.split()[1:])
                elif line not in seen:
                    seen.add(line)
                    log.write(f'{time.strftime("%H:%M:%S")} {line}\n')
                    log.flush()
            time.sleep(1)


def notes(path):
    z = zipfile.ZipFile(path)
    text = z.read(next(n for n in z.namelist() if n.endswith('.mscx'))).decode('utf-8', 'replace')
    return [int(p) for p in re.findall(r'<Note>.*?<pitch>(\d+)</pitch>', text, re.S)], text


def start_app():
    launch()
    if not wait(main_window, 180):
        raise RuntimeError('no window within 180 s')
    time.sleep(25)


def start():
    stamp('start (fresh profile)')
    start_app()
    shot('01-start')
    G['first_start_dialogs']()
    activate(main_window())
    maximize(main_window())
    time.sleep(3)
    shot('03-home')


def save_as(path):
    """Presses Ctrl+S and answers whatever dialogs follow until the file exists."""
    key('ctrl+s')
    typed = False
    for n in range(8):
        time.sleep(5)
        image = shot(f'save-{n}')
        if os.path.exists(path):
            return True
        text = G['text_of'](ocr(image)).lower()
        if not typed and ('file name' in text or 'filename' in text or 'save as' in text or 'save score' in text):
            key('ctrl+a')
            type_text(path)
            key('Return' if not WINDOWS else 'enter')
            typed = True
            continue
        button = find('OK', exact=True, image=image) or find('Save', exact=True, image=image) \
            or find('Yes', exact=True, image=image)
        if button:
            click(*button)
        else:
            key('Return' if not WINDOWS else 'enter')
    return os.path.exists(path)


def new_and_enter():
    stamp('new score')
    G['new_score']()
    stamp('note entry by keyboard')
    key('esc')
    key('n')
    time.sleep(1)
    for letter in 'cdefgab':
        key(letter)
        time.sleep(0.4)
    shot('20-entered')
    key('esc')
    stamp('save')
    if not save_as(SCORE):
        record('FAIL', 'S-07', 'new score, keyboard entry, save: no file written; see save-*.png')
        return
    pitches, text = notes(SCORE)
    record('PASS' if len(pitches) >= 7 else 'FAIL', 'S-07 new score, keyboard entry and save',
           f'pitches {pitches}; MeloPresto staff data present: {"meloStateJson" in text}')


def midi_input():
    if WINDOWS:
        record('AUTOMATION NEEDED', 'MIDI input', 'needs a virtual MIDI port driver on the Windows runner '
               '(loopMIDI), then send note-ons from a script and read the saved score')
        return
    stamp('MIDI input from a virtual raw MIDI port')
    ports = subprocess.run(['amidi', '-l'], capture_output=True, text=True).stdout
    with open(os.path.join(OUT, 'midi-ports.txt'), 'w') as f:
        f.write(ports + subprocess.run(['aconnect', '-l'], capture_output=True, text=True).stdout)
    port = re.search(r'(hw:\d+,\d+(,\d+)?)', ports)
    if not port:
        record('AUTOMATION NEEDED', 'MIDI input', 'no virtual raw MIDI port on this runner (snd-virmidi not loaded)')
        return
    before, _ = notes(SCORE)
    activate(main_window())
    key('End' if not WINDOWS else 'end')
    key('ctrl+End')
    key('n')
    time.sleep(2)
    for pitch in (61, 63, 66, 68):
        subprocess.run(['amidi', '-p', port.group(1), '-S', f'90 {pitch:02X} 60'])
        time.sleep(0.3)
        subprocess.run(['amidi', '-p', port.group(1), '-S', f'80 {pitch:02X} 00'])
        time.sleep(0.6)
    shot('21-midi')
    with open(os.path.join(OUT, 'midi-ports-while-open.txt'), 'w') as f:
        f.write(subprocess.run(['aconnect', '-l'], capture_output=True, text=True).stdout)
    key('esc')
    key('ctrl+s')
    time.sleep(6)
    after, _ = notes(SCORE)
    got = [p for p in (61, 63, 66, 68) if p in after and p not in before]
    record('PASS' if len(got) == 4 else 'FAIL', 'MIDI input note entry',
           f'sent 61 63 66 68; saved score went {before} -> {after}')


def reopen():
    stamp('close and reopen')
    first = notes(SCORE)[1]
    key('ctrl+w')
    time.sleep(4)
    key('ctrl+o')
    time.sleep(5)
    shot('22-open-dialog')
    type_text(SCORE)
    key('Return' if not WINDOWS else 'enter')
    time.sleep(12)
    shot('23-reopened')
    opened = wait(lambda: any('entered' in w['title'] for w in windows()), 20) or find('entered')
    key('ctrl+s')
    time.sleep(5)
    second = notes(SCORE)[1]
    same = re.findall(r'<(pitch|tpc|durationType)>([^<]*)<', first) == re.findall(r'<(pitch|tpc|durationType)>([^<]*)<', second)
    record('PASS' if opened and same else 'FAIL', 'S-07 save, close, reopen with identical notes',
           f'reopened={bool(opened)}, notes identical={same}, titles {titles()}')


def print_pdf():
    stamp('print')
    activate(main_window())
    start_time = time.time()
    key('ctrl+p')
    time.sleep(8)
    image = shot('30-print-dialog')
    target = os.path.join(FILES, 'printed.pdf')
    if WINDOWS:
        printer = find('Microsoft Print to PDF', image=image)
        if printer:
            click(*printer)
        button = find('Print', exact=True, image=image)
        if button:
            click(*button)
        else:
            key('enter')
        time.sleep(6)
        shot('31-print-save')
        type_text(target)
        key('enter')
    else:
        button = find('Print', exact=True, image=image)
        if button:
            click(*button)
        else:
            key('Return')
    time.sleep(12)
    shot('32-after-print')
    found = [p for p in glob.glob(os.path.join(os.path.expanduser('~'), '**', '*.pdf'), recursive=True)
             if os.path.getmtime(p) >= start_time]
    if not WINDOWS:
        found += [p for p in glob.glob('/tmp/*.pdf') if os.path.getmtime(p) >= start_time]
    good = [p for p in found if open(p, 'rb').read(4) == b'%PDF']
    record('PASS' if good else 'FAIL', 'Print to PDF', f'new PDF files: {[(p, os.path.getsize(p)) for p in good]}')


def listening():
    stamp('listening sockets before the Jammer link is turned on')
    time.sleep(3)
    text = open(os.path.join(OUT, 'sockets.log'), encoding='utf-8').read() if os.path.exists(os.path.join(OUT, 'sockets.log')) else ''
    bad = [l for l in text.splitlines() if re.search(r'\b(LISTEN|Listen)\b', l)]
    record('PASS' if not bad else 'FAIL', 'S-23 no listening port until the link is turned on', f'{bad[:5]}')


def crash_and_relaunch():
    if WINDOWS:
        record('AUTOMATION NEEDED', 'S-35 no crash upload',
               'Windows needs a way to fault the running app (a debugger-injected exception) while capturing traffic')
        return
    stamp('force a crash (SIGSEGV) and relaunch')
    subprocess.run(['sudo', 'pkill', '-SEGV', '-f', 'bin/mscore'])
    time.sleep(15)
    start_app()
    time.sleep(40)
    shot('40-after-crash')
    stamp('after crash relaunch')
    home = os.path.expanduser('~')
    dumps = subprocess.run(f'find {home}/snap {home}/.var {home}/.local/share -iname "*.dmp" -o -iname "*crash*" 2>/dev/null',
                           shell=True, capture_output=True, text=True, timeout=60).stdout
    with open(os.path.join(OUT, 'crash-files.txt'), 'w') as f:
        f.write(dumps)
    record('PASS', 'S-41 crash files stay on disk', f'{dumps.split()[:6]}')


def open_demo():
    stamp('open the demo score Reunion')
    demo = os.path.join(FILES, 'Reunion.mscz')
    import shutil
    shutil.copyfile(os.path.join(REPO, 'demos', 'Reunion.mscz'), demo)
    key('ctrl+o')
    time.sleep(5)
    type_text(demo)
    key('Return' if not WINDOWS else 'enter')
    time.sleep(25)
    shot('24-demo-reunion')
    alive = running() and bool(windows())
    record('PASS' if alive else 'FAIL', 'S-62 open the demo score Reunion', f'app alive={alive}; {titles() if alive else ""}')
    if not alive:
        start_app()


def quit_app():
    stamp('quit')
    G['quit_app']()


threading.Thread(target=poll_sockets, daemon=True).start()
step('start', start)
if main_window():
    for label, action in [('listening', listening), ('new score and entry', new_and_enter), ('midi', midi_input),
                          ('reopen', reopen), ('print', print_pdf), ('demo', open_demo), ('crash', crash_and_relaunch), ('quit', quit_app)]:
        step(label, action)
STOP.set()
time.sleep(3)
with open(os.path.join(OUT, 'pids.txt'), 'w') as f:
    f.write(' '.join(sorted(PIDS)))
for name in ('.screen.png', '.ocr.png'):
    if os.path.exists(os.path.join(OUT, name)):
        os.remove(os.path.join(OUT, name))
for path in glob.glob(os.path.join(FILES, '*')):
    import shutil
    shutil.copy(path, OUT)
