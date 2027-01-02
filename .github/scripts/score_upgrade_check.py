# Upgrade check: an earlier MeloPresto Score package, then the new one over it.
#
# Installs the old package, lets it create a profile and a score, marks settings a
# user could change (first start done, dark theme), upgrades the way a user would,
# and checks that the new version starts, keeps the settings and the recent score,
# opens the score and reports the expected version. Nothing is clicked.
#
#   python score_upgrade_check.py msix|snap|flatpak|mac OLD_PACKAGE NEW_PACKAGE OUT_DIR
import glob
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
import traceback

from PIL import Image, ImageGrab, ImageStat

EXPECTED_VERSION = '1.0.2'
KIND, OLD, NEW, OUT = sys.argv[1], os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3]), os.path.abspath(sys.argv[4])
HOME = os.environ.get('SCRATCH_HOME') or os.path.expanduser('~')
WORK = os.path.join(HOME, 'upgrade-probe')
SCORE = os.path.join(WORK, 'UpgradeProbe.mscz')
MARKS = {('application', 'hasCompletedFirstLaunchSetup'): 'true',
         ('application', 'welcomeDialogShowOnStartup'): 'false',
         ('ui', 'application\\currentThemeCode'): 'dark',
         ('ui', 'application\\followSystemTheme'): 'false'}
PROBE = ('<?xml version="1.0" encoding="UTF-8"?><score-partwise version="4.0"><work><work-title>UpgradeProbe</work-title>'
         '</work><part-list><score-part id="P1"><part-name>Flute</part-name></score-part></part-list><part id="P1">'
         '<measure number="1"><attributes><divisions>1</divisions><time><beats>4</beats><beat-type>4</beat-type></time>'
         '<clef><sign>G</sign><line>2</line></clef></attributes><note><pitch><step>C</step><octave>5</octave></pitch>'
         '<duration>4</duration><type>whole</type></note></measure></part></score-partwise>')
os.makedirs(OUT, exist_ok=True)
os.makedirs(WORK, exist_ok=True)
RESULTS = []
STATE = {}


def record(status, name, detail=''):
    line = f'{status} {name}: {detail}'
    RESULTS.append(line)
    print(line, flush=True)
    with open(os.path.join(OUT, 'checks.txt'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(RESULTS) + '\n')


def run(*command, **extra):
    extra.setdefault('timeout', 900)
    done = subprocess.run(list(command), capture_output=True, text=True, errors='replace', **extra)
    with open(os.path.join(OUT, 'commands.log'), 'a', encoding='utf-8') as out:
        out.write(f'$ {" ".join(command)}\nexit {done.returncode}\n{done.stdout[-4000:]}{done.stderr[-4000:]}\n')
    return done


def powershell(script):
    done = run('pwsh', '-NoProfile', '-Command', "$ErrorActionPreference = 'Stop'; " + script)
    if done.returncode:
        raise RuntimeError(done.stderr.strip()[-800:])
    return done.stdout.strip()


class Msix:
    profile_roots = [os.path.join(os.environ.get(name, ''), sub) for name, sub in
                     [('LOCALAPPDATA', 'Packages'), ('APPDATA', ''), ('LOCALAPPDATA', 'MeloPresto LLC')]]

    def install(self, package, upgrade):
        powershell(f"Add-AppxPackage -Path '{package}'")
        self.package = json.loads(powershell(
            "$p = Get-AppxPackage -Name *MeloPresto* | Select-Object -First 1; "
            "[xml]$m = Get-Content (Join-Path $p.InstallLocation 'AppxManifest.xml') -Raw; "
            "@{family=$p.PackageFamilyName; location=$p.InstallLocation; version=$p.Version; "
            "full=$p.PackageFullName; app=$m.Package.Applications.Application.Id; "
            "exe=$m.Package.Applications.Application.Executable} | ConvertTo-Json"))
        # Command-line output comes from an unpacked copy of the same files.
        self.unpacked = os.path.join(WORK, 'unpacked-' + self.package['version'])
        shutil.copytree(self.package['location'], self.unpacked, dirs_exist_ok=True)
        return self.package['full']

    def command(self):
        return [os.path.join(self.unpacked, self.package['exe'])]

    def launch(self, arguments):
        exe = os.path.join(self.package['location'], self.package['exe'])
        quoted = ' '.join(f'"{a}"' for a in arguments)
        extra = f" -Args '{quoted}'" if arguments else ''
        if arguments:
            powershell(f"Invoke-CommandInDesktopPackage -PackageFamilyName '{self.package['family']}' "
                       f"-AppId '{self.package['app']}' -Command '{exe}'{extra}")
        else:
            subprocess.Popen(['explorer.exe', f"shell:AppsFolder\\{self.package['family']}!{self.package['app']}"])

    def windows(self):
        import ctypes
        from ctypes import wintypes
        user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
        found = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def each(hwnd, _):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            handle = kernel32.OpenProcess(0x1000, False, pid.value)
            if not handle or not user32.IsWindowVisible(hwnd):
                return True
            buffer = ctypes.create_unicode_buffer(1024)
            size = wintypes.DWORD(1024)
            kernel32.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size))
            kernel32.CloseHandle(handle)
            if 'melopresto' not in buffer.value.lower():
                return True
            title = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, title, 512)
            rect = wintypes.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            if rect.right - rect.left > 300 and rect.bottom - rect.top > 200:
                user32.ShowWindow(hwnd, 3)
                user32.SetForegroundWindow(hwnd)
                found.append((title.value, (max(rect.left, 0), max(rect.top, 0), rect.right, rect.bottom)))
            return True

        user32.EnumWindows(each, 0)
        return found

    def grab(self, box, path):
        ImageGrab.grab().convert('RGB').crop(box).save(path)

    def quit(self):
        powershell("Get-Process | Where-Object { $_.Path -like '*MeloPresto*' -or $_.Path -like '*unpacked-*' } | "
                   "ForEach-Object { $_.CloseMainWindow() | Out-Null }; Start-Sleep 8; "
                   "Get-Process | Where-Object { $_.Path -like '*MeloPresto*' -or $_.Path -like '*unpacked-*' } | Stop-Process -Force")


class Linux:
    process = None

    def launch(self, arguments):
        log = open(os.path.join(OUT, 'app.log'), 'a')
        self.process = subprocess.Popen(self.gui() + arguments, stdout=log, stderr=log, start_new_session=True)

    def windows(self):
        found = []
        for line in run('wmctrl', '-l').stdout.splitlines():
            parts = line.split(None, 3)
            if len(parts) < 4:
                continue
            run('wmctrl', '-i', '-r', parts[0], '-b', 'add,maximized_vert,maximized_horz')
            info = run('xwininfo', '-id', parts[0]).stdout
            x, y, w, h = (int(re.search(label + r':\s+(-?\d+)', info).group(1)) for label in
                          ['Absolute upper-left X', 'Absolute upper-left Y', 'Width', 'Height'])
            if w > 300 and h > 200:
                found.append((parts[3], (max(x, 0), max(y, 0), x + w, y + h)))
        return found

    def grab(self, box, path):
        whole = os.path.join(OUT, '.screen.png')
        subprocess.run(['import', '-window', 'root', whole], check=True)
        Image.open(whole).convert('RGB').crop(box).save(path)
        os.remove(whole)

    def quit(self):
        for line in run('wmctrl', '-l').stdout.splitlines():
            run('wmctrl', '-i', '-c', line.split()[0])
        time.sleep(8)
        if self.process:
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            self.process.wait()
        self.kill()
        time.sleep(3)


class Snap(Linux):
    profile_roots = [os.path.join(HOME, 'snap', 'melopresto-score')]

    def install(self, package, upgrade):
        done = run('sudo', 'snap', 'install', '--dangerous', package)
        if done.returncode:
            raise RuntimeError(done.stderr[-800:])
        return run('snap', 'list', 'melopresto-score').stdout.strip()

    def command(self):
        return ['snap', 'run', 'melopresto-score']

    gui = command

    def kill(self):
        run('sudo', 'snap', 'stop', 'melopresto-score')
        run('pkill', '-9', '-f', 'melopresto-score/[x0-9]')


class Flatpak(Linux):
    profile_roots = [os.path.join(HOME, '.var', 'app', 'com.melopresto.score')]

    def install(self, package, upgrade):
        command = ['flatpak', 'install', '--user', '--noninteractive', '--bundle', package]
        done = run(*command)
        if done.returncode and upgrade:
            record('FAIL', 'flatpak install --bundle over the old version', (done.stderr or done.stdout).strip()[-300:])
            done = run(*(command + ['--reinstall']))
        if done.returncode:
            raise RuntimeError(done.stderr[-800:])
        listed = run('flatpak', 'list', '--user', '--app', '--columns=application,branch,version,active').stdout.strip()
        if listed.count('com.melopresto.score') != 1:
            record('FAIL', 'one installed copy', listed)
        return listed

    def command(self):
        return ['flatpak', 'run', '--user', f'--filesystem={WORK}', '--env=QT_QUICK_BACKEND=software',
                'com.melopresto.score']

    gui = command

    def kill(self):
        run('flatpak', 'kill', 'com.melopresto.score')


class Mac:
    """On a developer Mac (REAL_HOME set): a scratch home and a sandbox that denies the real user's
    settings. That sandbox also blocks the preferences service, so settings cannot persist there; the
    settings checks run only on a throwaway machine (REAL_HOME unset), through `defaults`."""
    profile_roots = [os.path.join(HOME, 'Library')]
    process = None

    def __init__(self):
        real = os.environ.get('REAL_HOME')
        self.settings_testable = not real
        self.sandbox = ['sandbox-exec', '-p',
                        '(version 1)(allow default)(deny lsopen)'
                        '(deny mach-lookup (global-name "com.apple.cfprefsd.agent") (global-name "com.apple.cfprefsd.daemon"))'
                        f'(deny file-write* (subpath "{real}/Library") (subpath "{real}/Documents"))'
                        f'(deny file-read* (subpath "{real}/Library/Preferences") (subpath "{real}/Library/Application Support")'
                        f' (subpath "{real}/Documents"))'
                        '(deny network*)(allow network* (local unix))(allow network* (remote unix-socket))'] if real else []
        self.environment = dict(os.environ, HOME=HOME, CFFIXED_USER_HOME=HOME) if real else None
        self.applications = os.path.join(WORK, 'Applications')

    def install(self, package, upgrade):
        done = run('hdiutil', 'attach', '-nobrowse', '-readonly', package)
        mounts = re.findall(r'(/Volumes/.+)$', done.stdout, re.M)
        if done.returncode or not mounts:
            raise RuntimeError('cannot mount ' + package + ': ' + done.stderr)
        try:
            source = glob.glob(os.path.join(mounts[-1], '*.app'))[0]
            self.app = os.path.join(self.applications, os.path.basename(source))
            os.makedirs(self.applications, exist_ok=True)
            if os.path.exists(self.app):
                os.rename(self.app, os.path.join(WORK, 'replaced-app'))
            if run('ditto', source, self.app).returncode:
                raise RuntimeError('cannot copy the application')
        finally:
            run('hdiutil', 'detach', mounts[-1])
        if self.sandbox:
            # Developer Mac only: no Dock icon for this scratch copy.
            run('plutil', '-replace', 'LSUIElement', '-bool', 'true', os.path.join(self.app, 'Contents', 'Info.plist'))
            if run('codesign', '-f', '-s', '-', self.app).returncode:
                raise RuntimeError('cannot re-sign the scratch copy')
        return self.app

    def command(self):
        return self.sandbox + [os.path.join(self.app, 'Contents', 'MacOS', 'mscore')]

    def launch(self, arguments):
        log = open(os.path.join(OUT, 'app.log'), 'a')
        self.process = subprocess.Popen(self.command() + arguments, stdout=log, stderr=log, env=self.environment,
                                        cwd=HOME, start_new_session=True)

    def windows(self):
        found = []
        for line in run(os.environ['WINDOW_LIST_TOOL'], 'list', str(self.process.pid)).stdout.splitlines():
            number, name, x, y, w, h, layer = line.split('\t')
            if int(w) > 300 and int(h) > 200:
                found.append((name, number))
        return found

    def grab(self, number, path):
        run('screencapture', '-x', '-o', '-l', number, path)

    def domain(self):
        names = [d.strip() for d in run('defaults', 'domains').stdout.split(',')]
        found = [d for d in names if re.search('melopresto.*score', d, re.I)]
        if not found:
            raise RuntimeError('no preferences domain for the application: ' + ', '.join(names)[:400])
        return max(found, key=lambda d: len(run('defaults', 'read', d).stdout))

    def mark(self):
        STATE['ini'] = self.domain()
        for (section, key), value in MARKS.items():
            # QSettings keeps 'a/b/c' as the preference 'a.b.c'.
            name = f'{section}.{key}'.replace('\\', '.') if section == 'application' else key.replace('\\', '.')
            if section == 'ui':
                name = 'ui.' + name
            kind = ['-bool', value] if value in ('true', 'false') else ['-string', value]
            run('defaults', 'write', STATE['ini'], name, *kind)
            STATE.setdefault('names', {})[name] = '1' if value == 'true' else '0' if value == 'false' else value

    def lost(self):
        lost = []
        for name, value in STATE['names'].items():
            now = run('defaults', 'read', STATE['ini'], name).stdout.strip()
            if now != value:
                lost.append(f'{name}={now}')
        return lost

    def quit(self):
        if self.process:
            self.process.terminate()
            try:
                self.process.wait(20)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        # A terminated process leaves a session behind, and the next start would offer to restore it
        # instead of opening the file it was given. A user's quit leaves none.
        for path in glob.glob(os.path.join(HOME, 'Library', 'Application Support', '*', '*', 'session', 'session.json')):
            os.remove(path)


PLATFORM = {'msix': Msix, 'snap': Snap, 'flatpak': Flatpak, 'mac': Mac}[KIND]()
ENVIRONMENT = getattr(PLATFORM, 'environment', None)
TESTABLE = getattr(PLATFORM, 'settings_testable', True)


def command_line(*arguments):
    return run(*(PLATFORM.command() + list(arguments)), env=ENVIRONMENT, timeout=600)


def settings_files():
    found = []
    for root in PLATFORM.profile_roots:
        for folder, _, files in os.walk(root):
            found += [os.path.join(folder, n) for n in files
                      if n.lower().endswith('.ini') and re.search('melopresto|musescore', os.path.join(folder, n), re.I)
                      and 'unpacked' not in folder]
    return found


def read_ini(path):
    section, values = '', {}
    with open(path, encoding='utf-8', errors='replace') as stream:
        for line in stream.read().splitlines():
            if line.startswith('['):
                section = line.strip('[]')
            elif '=' in line:
                key, value = line.split('=', 1)
                values[(section, key)] = value
    return values


def write_ini(path, values):
    sections = {}
    for (section, key), value in values.items():
        sections.setdefault(section, []).append(f'{key}={value}')
    with open(path, 'w', encoding='utf-8') as stream:
        for section, lines in sections.items():
            stream.write(f'[{section}]\n' + '\n'.join(lines) + '\n\n')


def window(name, arguments, seconds=40):
    """Starts the application, screenshots its largest window and returns what it shows."""
    PLATFORM.launch(arguments)
    end, windows = time.time() + 180, []
    while time.time() < end and not windows:
        time.sleep(3)
        windows = PLATFORM.windows()
    if not windows:
        if sys.platform == 'darwin':
            run('sample', str(PLATFORM.process.pid), '3', '-file', os.path.join(OUT, name + '.sample.txt'))
        raise RuntimeError(f'{name}: no window within 180 s')
    time.sleep(seconds)
    windows = PLATFORM.windows()
    if not windows:
        raise RuntimeError(f'{name}: the window disappeared (crash or exit)')
    seen = {'titles': [], 'text': '', 'brightness': []}
    for number, (title, box) in enumerate(windows):
        path = os.path.join(OUT, f'{name}-{number}.png')
        PLATFORM.grab(box, path)
        image = Image.open(path).convert('L')
        seen['titles'].append(title)
        seen['brightness'].append(ImageStat.Stat(image).mean[0])
        big = os.path.join(OUT, '.ocr.png')
        image.resize((image.width * 2, image.height * 2), Image.LANCZOS).save(big)
        tesseract = r'C:\Program Files\Tesseract-OCR\tesseract.exe' if sys.platform == 'win32' else 'tesseract'
        seen['text'] += run(tesseract, big, 'stdout', '--psm', '11').stdout
        os.remove(big)
    PLATFORM.quit()
    with open(os.path.join(OUT, name + '.txt'), 'w', encoding='utf-8') as out:
        out.write(json.dumps(seen, indent=1))
    return seen


def versions(label):
    shown = ''
    for option in ['--version', '--long-version']:
        done = command_line(option)
        shown += f'{option}: exit {done.returncode} {" / ".join(done.stdout.split())!r}; '
    return shown


def dark(seen):
    return min(seen['brightness']) < 100


def wizard(seen):
    return bool(re.search(r'getting started|choose your|^\s*next\s*$', seen['text'], re.I | re.M))


def old_version():
    record('INFO', 'old package installed', PLATFORM.install(OLD, False))
    record('INFO', 'old version', versions('old'))
    probe = os.path.join(WORK, 'probe.musicxml')
    with open(probe, 'w', encoding='utf-8') as out:
        out.write(PROBE)
    done = command_line('-o', SCORE, probe)
    record('PASS' if os.path.exists(SCORE) else 'FAIL', 'old version saves a score', f'exit {done.returncode}')
    seen = window('old-1-first-start', [])
    record('INFO', 'old first start', f'wizard={wizard(seen)} dark={dark(seen)} titles={seen["titles"]}')
    if TESTABLE:
        if KIND == 'mac':
            PLATFORM.mark()
        else:
            files = settings_files()
            if not files and KIND == 'snap':
                # The Snap writes no settings file on a first start; the next start shows whether this one is read.
                path = os.path.join(HOME, 'snap', 'melopresto-score', 'current', '.config', 'MeloPresto LLC', 'MeloPrestoScore.ini')
                os.makedirs(os.path.dirname(path), exist_ok=True)
                open(path, 'a').close()
                files = [path]
            if not files:
                raise RuntimeError('no settings file in ' + ', '.join(PLATFORM.profile_roots))
            STATE['ini'] = max(files, key=os.path.getsize)
            values = read_ini(STATE['ini'])
            values.update(MARKS)
            write_ini(STATE['ini'], values)
            shutil.copy(STATE['ini'], os.path.join(OUT, 'settings-before.ini'))
        record('INFO', 'settings marked', STATE['ini'])
        seen = window('old-2-marked', [])
        record('PASS' if dark(seen) and not wizard(seen) else 'FAIL', 'old version honours the marked settings',
               f'wizard={wizard(seen)} brightness={seen["brightness"]}')
    else:
        record('INFO', 'settings migration', 'not testable in this sandbox (preferences service blocked)')
    seen = window('old-3-score', [SCORE])
    record('PASS' if 'upgradeprobe' in ' '.join(seen['titles']).lower() else 'FAIL',
           'old version opens the score', str(seen['titles']))


def new_version():
    record('INFO', 'new package installed over the old', PLATFORM.install(NEW, True))
    shown = versions('new')
    record('PASS' if shown.count(EXPECTED_VERSION) >= 2 else 'FAIL', 'version after upgrade', shown)
    seen = window('new-1-start', [])
    record('PASS', 'starts after upgrade', str(seen['titles']))
    if TESTABLE:
        record('PASS' if not wizard(seen) else 'FAIL', 'no first-start wizard after upgrade', f'wizard={wizard(seen)}')
        record('PASS' if dark(seen) else 'FAIL', 'dark theme kept', f'brightness={seen["brightness"]}')
        record('PASS' if 'upgradeprobe' in seen['text'].lower().replace(' ', '') else 'FAIL', 'recent score listed on Home', '')
    seen = window('new-2-score', [SCORE])
    # The window title only: the recent list on Home also shows the score's name.
    record('PASS' if 'upgradeprobe' in ' '.join(seen['titles']).lower() else 'FAIL',
           'score opens after upgrade', str(seen['titles']))
    if not TESTABLE:
        return
    if KIND == 'mac':
        lost = PLATFORM.lost()
    else:
        shutil.copy(STATE['ini'], os.path.join(OUT, 'settings-after.ini'))
        values = read_ini(STATE['ini'])
        lost = [f'{s}/{k}={values.get((s, k))}' for (s, k), v in MARKS.items() if values.get((s, k)) != v]
        record('INFO', 'settings files after upgrade', ', '.join(settings_files()))
    record('FAIL' if lost else 'PASS', 'marked settings kept', '; '.join(lost))


try:
    old_version()
    new_version()
except Exception as error:
    traceback.print_exc()
    record('FAIL', 'upgrade check stopped', f'{type(error).__name__}: {error}'[:600])
    PLATFORM.quit()
sys.exit(1 if any(line.startswith('FAIL') for line in RESULTS) else 0)
