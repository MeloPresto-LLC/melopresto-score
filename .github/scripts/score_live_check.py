# Live window checks of one installed MeloPresto Score package:
#   python score_live_check.py <package>
# Run from the folder that holds the checkout as "repo". Used by
# .github/workflows/score-package-live-check.yml.
import csv, io, json, os, re, subprocess, sys, time, traceback

PACKAGE = sys.argv[1]
WINDOWS = sys.platform == 'win32'
MAC = sys.platform == 'darwin'
OUT = os.path.abspath(os.path.join('live-check', PACKAGE))
os.makedirs(OUT, exist_ok=True)
RESULTS = []
SEEN = {}
DIALOG = {}  # text inside the dialog only, without what shows behind it
sys.path.insert(0, os.path.abspath(os.path.join('repo', '.github', 'scripts')))
import score_branding
import score_revision
FONT = os.path.abspath(os.path.join('repo', 'src', 'framework', 'ui', 'data', 'MusescoreIcon.ttf'))
EXPECTED_VERSION = '1.0.2'
EXPECTED_REVISION = os.environ['EXPECTED_REVISION']
APP_MENU = 'MeloPresto Score'  # the macOS application menu
FORBIDDEN = ['my online scores', 'score manager', 'save to cloud', 'save to the cloud',
             'publish online', 'share audio', 'share on audio', 'sign in', 'log in',
             'create account', 'musescore.com', 'audio.com']
PAGES = ['General', 'Appearance', 'Canvas', 'Save', 'Note input', 'Score',
         'Audio & MIDI', 'MIDI mappings', 'Video', 'Percussion', 'Import', 'Shortcuts',
         'Folders', 'Advanced', 'Braille']

def norm(text):
    return re.sub(r'[^a-z0-9]', '', text.lower())

def record(status, name, detail=''):
    line = f'{status} {name}: {detail}'
    RESULTS.append(line)
    print(line, flush=True)
    with open(os.path.join(OUT, 'checks.txt'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(RESULTS) + '\n')

def run(*args):
    return subprocess.run(args, capture_output=True, text=True, errors='replace').stdout

from PIL import Image

if WINDOWS:
    import ctypes
    from ctypes import wintypes
    import pyautogui
    from PIL import ImageGrab
    pyautogui.FAILSAFE = False
    user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
    user32.SetProcessDPIAware()
    TESSERACT = r'C:\Program Files\Tesseract-OCR\tesseract.exe'

    def grab():
        return ImageGrab.grab().convert('RGB')

    def image_path(pid):
        handle = kernel32.OpenProcess(0x1000, False, pid)
        if not handle:
            return ''
        buf = ctypes.create_unicode_buffer(1024)
        size = wintypes.DWORD(1024)
        kernel32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size))
        kernel32.CloseHandle(handle)
        return buf.value

    def windows():
        found = []
        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def each(hwnd, _):
            if not user32.IsWindowVisible(hwnd):
                return True
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if os.environ['APP_LOCATION'].lower() not in image_path(pid.value).lower():
                return True
            title = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, title, 512)
            rect = wintypes.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            w, h = rect.right - rect.left, rect.bottom - rect.top
            if w > 100 and h > 100:
                found.append({'id': hwnd, 'title': title.value, 'x': rect.left, 'y': rect.top, 'w': w, 'h': h})
            return True
        user32.EnumWindows(each, 0)
        return found

    def activate(win):
        user32.ShowWindow(win['id'], 5)
        user32.SetForegroundWindow(win['id'])

    def maximize(win):
        user32.ShowWindow(win['id'], 3)

    def click(x, y, times=1):
        pyautogui.moveTo(x, y, duration=0.2)
        pyautogui.click(x, y, clicks=times, interval=0.1)

    def key(combo):
        pyautogui.hotkey(*combo.split('+'))

    def type_text(text):
        pyautogui.write(text, interval=0.08)

    def scroll_down(x, y):
        pyautogui.moveTo(x, y)
        pyautogui.scroll(-900)

    def launch():
        subprocess.Popen(['explorer.exe', 'shell:AppsFolder\\' + os.environ['APP_ID']])

    def running():
        return os.environ['APP_LOCATION'].lower() in run(
            'powershell', '-NoProfile', '-Command', '(Get-Process).Path -join "`n"').lower()

    def set_clipboard(text):
        run('powershell', '-NoProfile', '-Command', f"Set-Clipboard -Value '{text}'")

    def get_clipboard():
        return run('powershell', '-NoProfile', '-Command', 'Get-Clipboard -Raw')
elif MAC:
    import pyautogui
    import Quartz
    pyautogui.FAILSAFE = False
    TESSERACT = 'tesseract'
    PROCESS = []

    def grab():
        path = os.path.join(OUT, '.screen.png')
        subprocess.run(['screencapture', '-x', '-m', path], check=True)
        image = Image.open(path).convert('RGB')
        # Clicks are in points, so the screenshot must be too.
        size = tuple(pyautogui.size())
        return image if image.size == size else image.resize(size, Image.LANCZOS)

    def osa(script):
        done = subprocess.run(['osascript', '-e', 'tell application "System Events"\n' + script + '\nend tell'],
                              capture_output=True, text=True, timeout=60)
        if done.returncode:
            raise RuntimeError('osascript failed: ' + done.stderr.strip())
        return done.stdout.strip()

    def process():
        return f'(first process whose unix id is {PROCESS[0].pid})'

    def windows():
        found = []
        for info in Quartz.CGWindowListCopyWindowInfo(Quartz.kCGWindowListOptionOnScreenOnly, Quartz.kCGNullWindowID):
            if not PROCESS or info.get('kCGWindowOwnerPID') != PROCESS[0].pid:
                continue
            box = info['kCGWindowBounds']
            win = {'id': info['kCGWindowNumber'], 'title': str(info.get('kCGWindowName') or ''),
                   'x': int(box['X']), 'y': int(box['Y']), 'w': int(box['Width']), 'h': int(box['Height'])}
            # The menu bar's own windows are not application windows.
            if win['w'] > 100 and win['h'] > 100:
                found.append(win)
        return found

    def activate(win):
        osa(f'set frontmost of {process()} to true')

    def maximize(win):
        width, height = pyautogui.size()
        osa(f'tell {process()}\nset position of window 1 to {{0, 30}}\n'
            f'set size of window 1 to {{{width}, {height - 30}}}\nend tell')

    def click(x, y, times=1):
        pyautogui.moveTo(x, y, duration=0.2)
        pyautogui.click(x, y, clicks=times, interval=0.1)

    def key(combo):
        *modifiers, name = combo.split('+')
        # Qt maps Ctrl in its shortcuts to the Command key.
        using = ' using command down' if 'ctrl' in modifiers else ''
        codes = {'esc': 53, 'delete': 51}
        osa((f'key code {codes[name.lower()]}' if name.lower() in codes else f'keystroke "{name}"') + using)

    def type_text(text):
        for character in text:
            osa(f'keystroke "{character}"')
            time.sleep(0.08)

    def scroll_down(x, y):
        pyautogui.moveTo(x, y)
        pyautogui.scroll(-12)

    def launch():
        log = open(os.path.join(OUT, 'app.log'), 'w')
        PROCESS.append(subprocess.Popen(json.loads(os.environ['APP_COMMAND']), stdout=log, stderr=log))

    def running():
        return PROCESS[0].poll() is None

    def set_clipboard(text):
        subprocess.run(['pbcopy'], input=text, text=True, check=True)

    def get_clipboard():
        return run('pbpaste')

    def menu_names():
        return [name for name in osa(f'get name of every menu bar item of menu bar 1 of {process()}').split(', ')
                if name != 'Apple']

    def menu_item_names(menu):
        return osa(f'get name of every menu item of menu 1 of menu bar item "{menu}" of menu bar 1 of {process()}')

    def click_menu_item(menu, item):
        osa(f'tell {process()}\nclick menu item "{item}" of menu 1 of menu bar item "{menu}" of menu bar 1\nend tell')
else:
    TESSERACT = 'tesseract'
    PROCESS = []

    def grab():
        path = os.path.join(OUT, '.screen.png')
        subprocess.run(['import', '-window', 'root', path], check=True)
        return Image.open(path).convert('RGB')

    def windows():
        found = []
        for line in run('wmctrl', '-l').splitlines():
            parts = line.split(None, 3)
            if len(parts) < 4:
                continue
            # xwininfo gives true screen positions; xdotool doubles them under openbox.
            info = run('xwininfo', '-id', parts[0])
            geo = {}
            for name, label in [('x', 'Absolute upper-left X'), ('y', 'Absolute upper-left Y'),
                                ('w', 'Width'), ('h', 'Height')]:
                match = re.search(label + r':\s+(-?\d+)', info)
                if match:
                    geo[name] = int(match.group(1))
            if len(geo) != 4:
                continue
            win = {'id': parts[0], 'title': parts[3], **geo}
            if win['w'] > 100 and win['h'] > 100:
                found.append(win)
        return found

    def activate(win):
        run('wmctrl', '-i', '-a', win['id'])

    def maximize(win):
        run('wmctrl', '-i', '-r', win['id'], '-b', 'add,maximized_vert,maximized_horz')

    def click(x, y, times=1):
        run('xdotool', 'mousemove', str(x), str(y))
        time.sleep(0.2)
        run('xdotool', 'click', '--repeat', str(times), '--delay', '100', '1')

    def key(combo):
        run('xdotool', 'key', '--clearmodifiers', combo.replace('esc', 'Escape'))

    def type_text(text):
        run('xdotool', 'type', '--delay', '80', text)

    def scroll_down(x, y):
        run('xdotool', 'mousemove', str(x), str(y))
        run('xdotool', 'click', '--repeat', '7', '--delay', '80', '5')

    def launch():
        log = open(os.path.join(OUT, 'app.log'), 'w')
        PROCESS.append(subprocess.Popen(json.loads(os.environ['APP_COMMAND']), stdout=log, stderr=log))

    def running():
        return PROCESS[0].poll() is None

    def set_clipboard(text):
        # xclip stays behind to serve the clipboard, so it must not hold our pipes.
        subprocess.run(['xclip', '-selection', 'clipboard'], input=text.encode(), check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def get_clipboard():
        try:
            return subprocess.run(['xclip', '-selection', 'clipboard', '-o'], capture_output=True, text=True,
                                  errors='replace', timeout=20).stdout
        except subprocess.TimeoutExpired:
            return ''

def ocr(image, region=None, scale=2):
    """Returns text lines as lists of (word, x, y) in screen coordinates."""
    left, top = (region[0], region[1]) if region else (0, 0)
    if region:
        left, top = max(left, 0), max(top, 0)
        image = image.crop((left, top, min(region[2], image.width), min(region[3], image.height)))
    big = image.convert('L').resize((image.width * scale, image.height * scale), Image.LANCZOS)
    path = os.path.join(OUT, '.ocr.png')
    big.save(path)
    tsv = subprocess.run([TESSERACT, path, 'stdout', '--psm', '11', 'tsv'], capture_output=True,
                         text=True, encoding='utf-8', errors='replace').stdout
    words = []
    for row in csv.DictReader(io.StringIO(tsv), delimiter='\t', quoting=csv.QUOTE_NONE):
        if row.get('level') == '5' and (row.get('text') or '').strip():
            w, h = int(row['width']), int(row['height'])
            words.append((row['text'], left + (int(row['left']) + w / 2) / scale,
                          top + (int(row['top']) + h / 2) / scale, w / scale))
    # Group words into visual lines: same height and a small horizontal gap.
    lines = []
    for word in sorted(words, key=lambda item: (round(item[2] / 8), item[1])):
        for line in lines:
            last = line[-1]
            if abs(last[2] - word[2]) < 7 and -2 < (word[1] - word[3] / 2) - (last[1] + last[3] / 2) < 18:
                line.append(word)
                break
        else:
            lines.append([word])
    return lines

def text_of(lines):
    return '\n'.join(' '.join(w[0] for w in line) for line in lines)

def find_line(label, scale=3):
    """Finds a line that is exactly the label, such as a button, not a sentence containing it."""
    for line in ocr(grab(), None, scale):
        if norm(''.join(word[0] for word in line)) == norm(label):
            return (int((line[0][1] + line[-1][1]) / 2), int(line[0][2]))
    return None

def find(label, region=None, scale=2, exact=False, image=None):
    want = norm(label)
    lines = ocr(image or grab(), region, scale)
    for exact_pass in ([True] if exact else [True, False]):
        for line in lines:
            for i in range(len(line)):
                got = ''
                for j in range(i, len(line)):
                    got += norm(line[j][0])
                    if got == want or (not exact_pass and got.endswith(want) and len(got) - len(want) <= 2):
                        return (int((line[i][1] + line[j][1]) / 2), int(line[i][2]))
    return None

def shot(name, region=None):
    time.sleep(1)
    image = grab()
    image.save(os.path.join(OUT, name + '.png'))
    text = text_of(ocr(image))
    if region:
        DIALOG[name] = text_of(ocr(image, region, 3)).lower()
        text += '\n' + DIALOG[name]
    with open(os.path.join(OUT, name + '.txt'), 'w', encoding='utf-8') as out:
        out.write(text)
    SEEN[name] = text.lower()
    return image

def field_text(field):
    """Reads the one line in a search box. One OCR setting misses some short terms, so try several."""
    path = os.path.join(OUT, '.ocr.png')
    read = ''
    for half, scale in [(9, 4), (9, 6), (11, 4), (11, 6), (14, 5)]:
        crop = grab().crop((field[0] - 50, field[1] - half, field[0] + 60, field[1] + half)).convert('L')
        crop = crop.resize((crop.width * scale, crop.height * scale), Image.LANCZOS)
        framed = Image.new('L', (crop.width + 60, crop.height + 60), 255)
        framed.paste(crop, (30, 30))
        framed.save(path)
        for mode in ['7', '8']:
            read += subprocess.run([TESSERACT, path, 'stdout', '--psm', mode], capture_output=True, text=True,
                                   encoding='utf-8', errors='replace').stdout
    return read

def scroll_through(name, region):
    """Screenshots the rest of a page that is longer than its window."""
    box = (region[0] + 240, region[1] + 45, region[2] - 5, region[3] - 75)
    before = grab().crop(box).tobytes()
    for number in range(1, 250):
        scroll_down((region[0] + region[2]) // 2, (region[1] + region[3]) // 2)
        time.sleep(1)
        after = grab().crop(box).tobytes()
        if after == before:
            return
        before = after
        shot(f'{name}-s{number:02d}', region)
    raise RuntimeError(f'{name}: still scrolling after 250 screenshots')

def version_outputs():
    command = json.loads(os.environ['VERSION_COMMAND'])
    for option in ['--version', '--long-version']:
        done = subprocess.run(command + [option], capture_output=True, text=True, errors='replace', timeout=120)
        name = '00-version-' + option.strip('-')
        with open(os.path.join(OUT, name + '.txt'), 'w', encoding='utf-8') as out:
            out.write(done.stdout)
        with open(os.path.join(OUT, name + '.stderr'), 'w', encoding='utf-8') as out:
            out.write(done.stderr)
        shown = ' / '.join(done.stdout.split('\n')).strip(' /')
        good = EXPECTED_VERSION in done.stdout and 'unstable' not in done.stdout.lower()
        record('PASS' if good else 'FAIL', option, f'exit {done.returncode}: {shown!r}')

def main_window():
    candidates = [w for w in windows() if w['title']]
    return max(candidates, key=lambda w: w['w'] * w['h']) if candidates else None

def window_titled(title):
    return next((w for w in windows() if norm(title) in norm(w['title'])), None)

def titles():
    return ' | '.join(repr(w['title']) for w in windows())

def strip(top, bottom):
    w = main_window()
    return (w['x'], w['y'] + top, w['x'] + w['w'], w['y'] + bottom)

def menu_bar():
    if MAC:
        return (0, 0, pyautogui.size()[0], 30)  # the screen's own menu bar
    return strip(0, 45)

# On macOS the window has a title bar above the tab bar.
TABS = 130 if MAC else 100

def wait(predicate, seconds):
    end = time.time() + seconds
    while time.time() < end:
        value = predicate()
        if value:
            return value
        time.sleep(2)
    return None

def step(name, action):
    try:
        action()
    except Exception as error:
        traceback.print_exc()
        record('FAIL', name, f'{type(error).__name__}: {error}')
        try:
            shot('error-' + norm(name)[:30])
            key('esc')
            time.sleep(1)
        except Exception:
            traceback.print_exc()

def start():
    launch()
    if not wait(main_window, 180):
        shot('01-start')
        raise RuntimeError('no application window within 180 s')
    time.sleep(25)
    shot('01-start')
    record('PASS', 'start with window', 'window titles: ' + titles())

def first_start_dialogs():
    clicked = []
    for number in range(20):
        image = grab()
        button = None
        for label in ['Finish', 'Next', 'OK']:
            button = find(label, exact=True, image=image)
            if button:
                break
        if not button:
            break
        shot(f'02-first-start-{number:02d}')
        click(*button)
        clicked.append(label)
        time.sleep(4)
    record('PASS', 'first start dialogs', ('clicked ' + ', '.join(clicked)) if clicked else 'none shown')

def home():
    win = main_window()
    activate(win)
    maximize(win)
    time.sleep(4)
    shot('03-home', menu_bar())
    record('PASS', 'window title', repr(main_window()['title']))

def menu_bar_check():
    if MAC:
        activate(main_window())
        text = norm(' '.join(menu_names()))
    else:
        text = norm(text_of(ocr(grab(), menu_bar(), 3)))
    if not all(norm(item) in text for item in ['File', 'Edit', 'Help']):
        raise RuntimeError('menu bar not readable, so Diagnostics absence is not shown: ' + text)
    record('FAIL' if 'diagnostics' in text else 'PASS', 'no top-level Diagnostics menu', 'menu bar reads ' + text)

def mac_every_menu():
    names = menu_names()
    listing = []
    for label in names:
        osa(f'click menu bar item "{label}" of menu bar 1 of {process()}')
        time.sleep(2)
        name = '04-menu-' + ('app' if label == APP_MENU else label.lower())
        shot(name)
        items = menu_item_names(label).replace('missing value, ', '').replace(', missing value', '')
        # The screen reader misses greyed items, so the names are added to the text.
        with open(os.path.join(OUT, name + '.txt'), 'a', encoding='utf-8') as out:
            out.write('\n' + items.replace(', ', '\n') + '\n')
        SEEN[name] += '\n' + items.replace(', ', '\n').lower()
        listing.append(f'{label}: {items}')
        key('esc')
        time.sleep(1)
    with open(os.path.join(OUT, 'mac-menu-items.txt'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(listing) + '\n')
    missing = [label for label in [APP_MENU, 'File', 'Edit', 'View', 'Add', 'Format', 'Tools', 'Plugins', 'Help']
               if label not in names]
    record('FAIL' if missing else 'PASS', 'every top-level menu',
           f'opened {", ".join(names)}; not found: {", ".join(missing) or "none"}')

def every_menu():
    activate(main_window())
    if MAC:
        return mac_every_menu()
    opened, missing = [], []
    for label in ['File', 'Edit', 'View', 'Add', 'Format', 'Tools', 'Plugins', 'Help']:
        entry = find(label, menu_bar(), 3, exact=True)
        if not entry:
            missing.append(label)
            continue
        click(*entry)
        time.sleep(2)
        shot('04-menu-' + label.lower())
        opened.append(label)
        key('esc')
        time.sleep(1)
    record('FAIL' if missing else 'PASS', 'every top-level menu',
           f'opened {", ".join(opened)}; not found: {", ".join(missing) or "none"}')

def copy_revision():
    """Clicks About's copy-revision button, just right of the revision, and checks the clipboard."""
    win = window_titled('About MeloPresto')
    box = (win['x'], win['y'], win['x'] + win['w'], win['y'] + win['h']) if win else None
    at = None
    for line in ocr(grab(), box, 3):
        for i, word in enumerate(line[:-1]):
            if norm(word[0]).startswith('revision'):
                at = (line[i + 1][1] + line[i + 1][3] / 2, line[i + 1][2])
    if not at:
        record('FAIL', 'copied revision', 'the Revision line was not read in the About dialog')
        return
    sentinel = 'not copied'
    set_clipboard(sentinel)
    copied = sentinel
    for offset in [19, 14, 26]:
        click(int(at[0] + offset), int(at[1]))
        time.sleep(2)
        copied = get_clipboard().strip()
        if copied and copied != sentinel:
            break
    with open(os.path.join(OUT, 'copied-revision.txt'), 'w', encoding='utf-8') as out:
        out.write(copied + '\n')
    problems = score_revision.revision_problems(copied, EXPECTED_REVISION)
    record('FAIL' if problems else 'PASS', 'copied revision', '; '.join(problems) + f' [{copied!r}]' if problems
           else repr(copied))

def about():
    if MAC:
        activate(main_window())
        click_menu_item(APP_MENU, 'About MeloPresto Score')
    else:
        click(*find('Help', menu_bar(), 3))
        time.sleep(2)
        entry = find('About MeloPresto Score')
        if not entry:
            shot('15-about-missing')
            raise RuntimeError('no About MeloPresto Score entry in the Help menu')
        click(*entry)
    time.sleep(5)
    image = shot('15-about')
    # The dialog is read on its own, with Tesseract's own line layout, and the
    # rest of the screen with the dialog blanked. The line grouping in ocr()
    # can split an attribution line, and the branding check then misses that
    # it is exempt.
    win = window_titled('About MeloPresto')
    if win:
        box = (max(win['x'], 0), max(win['y'], 0), win['x'] + win['w'], win['y'] + win['h'])
        outside = image.copy()
        outside.paste((255, 255, 255), box)
        crop = image.crop(box).convert('L')
        path = os.path.join(OUT, '.ocr.png')
        crop.resize((crop.width * 3, crop.height * 3), Image.LANCZOS).save(path)
        inside = subprocess.run([TESSERACT, path, 'stdout', '--psm', '6'], capture_output=True,
                                text=True, encoding='utf-8', errors='replace').stdout
        read = inside + '\n' + text_of(ocr(outside, None, 3))
    else:
        read = text_of(ocr(image, None, 3))
    text = norm(read)
    with open(os.path.join(OUT, '15-about.txt'), 'w', encoding='utf-8') as out:
        out.write(read)
    attributed = 'basedonmusescorestudio' in text
    record('PASS' if attributed else 'FAIL', 'About keeps the MuseScore attribution',
           'shown' if attributed else 'not read in the About dialog')
    titled = 'aboutmeloprestoscore' in text or window_titled('About MeloPresto') is not None
    record('PASS' if titled else 'FAIL', 'About title', 'About MeloPresto Score' if titled else titles())
    try:
        copy_revision()
    finally:
        button = find('OK', exact=True)
        if button:
            click(*button)
        else:
            key('esc')
        time.sleep(3)

def open_preferences():
    if MAC:
        activate(main_window())
        key('ctrl+,')
        time.sleep(6)
        return
    click(*find('Edit', menu_bar(), 3))
    time.sleep(2)
    entry = find('Preferences')
    if not entry:
        shot('05-menu-edit')
        raise RuntimeError('no Preferences entry in the Edit menu')
    shot('05-menu-edit')
    click(*entry)
    time.sleep(6)

def preferences_region():
    w = window_titled('Preferences')
    if w:
        return (w['x'], w['y'], w['x'] + w['w'], w['y'] + w['h'])
    anchor = find('Appearance', exact=True)
    if not anchor:
        raise RuntimeError('Preferences did not open; windows: ' + titles())
    return (anchor[0] - 100, anchor[1] - 100, anchor[0] + 900, anchor[1] + 600)

def preferences():
    try:
        preference_pages()
    finally:
        # An open dialog would block every later step.
        if window_titled('Preferences'):
            activate(window_titled('Preferences'))
            button = find('Cancel', preferences_region(), exact=True)
            if button:
                click(*button)
            else:
                key('esc')
            time.sleep(3)

def preference_pages():
    open_preferences()
    region = preferences_region()
    # On Windows the region includes the title bar, which ends in the word "Score": start below it.
    column = (region[0], region[1] + (40 if WINDOWS or MAC else 0), region[0] + 230, region[3])
    opened, missing = [], []
    for number, page in enumerate(PAGES):
        entry = find(page, column, 3)
        if not entry:
            missing.append(page)
            continue
        click(*entry)
        time.sleep(3)
        image = shot(f'06-pref-{number:02d}-{norm(page)}', region)
        # The selected row carries a blue bar at the left edge of the dialog.
        if not any(b > 180 and b - r > 80 for r, g, b in
                   (image.getpixel((x, entry[1])) for x in range(max(region[0], 0), region[0] + 16))):
            raise RuntimeError(f'clicked for {page!r}, but that row is not the selected page')
        opened.append(page)
        scroll_through(f'06-pref-{number:02d}-{norm(page)}', region)
    optional = {'MIDI mappings', 'Braille'}
    status = 'FAIL' if set(missing) - optional else 'PASS'
    record(status, 'Preferences pages', f'opened {len(opened)}: {", ".join(opened)}; not listed: {", ".join(missing) or "none"}')
    entry = find('Shortcuts', column, 3)
    click(*entry)
    time.sleep(3)
    field = find('Search shortcut', region, 3) or find('Search', region, 3)
    if not field:
        # The grey placeholder can be too faint to read: it sits above the SHORTCUT column header.
        header = find('SHORTCUT', region, 3, exact=True)
        field = header and (header[0] + 47, header[1] - 54)
    if not field:
        record('FAIL', 'Shortcuts search', 'search field not found')
    else:
        listed = []
        for term in ['cloud', 'publish', 'share', 'account', 'musescore', 'musescore.com', 'audio.com',
                     'online', 'sign in', 'studio', '4.7', 'save']:
            click(*field)
            key('ctrl+a')
            key('Delete' if not WINDOWS else 'delete')
            type_text(term)
            time.sleep(2)
            name = '07-shortcuts-' + norm(term)
            shot(name, region)
            if norm(term) not in norm(field_text(field) + text_of(ocr(grab(), region, 3))):
                listed.append(f'{term!r} could not be read back from the search field')
            # Keep only the result rows below the search box, which holds the typed term.
            rows = text_of(ocr(grab(), (region[0] + 240, field[1] + 30, region[2], region[3] - 70), 3)).lower()
            with open(os.path.join(OUT, name + '.txt'), 'w', encoding='utf-8') as out:
                out.write(rows)
            SEEN[name] = rows
            if term in ['cloud', 'publish', 'share', 'account', 'musescore.com', 'audio.com', 'sign in'] and term in rows:
                listed.append(f'{term!r} lists rows with that word')
            if term == 'save' and 'save' not in rows:
                listed.append('the control search for save listed nothing, so the other results prove nothing')
        record('FAIL' if listed else 'PASS', 'Shortcuts search', '; '.join(listed) if listed else
               'no rows with cloud, publish, share, account, musescore.com, audio.com or sign in; save lists rows')

def new_score():
    activate(main_window())
    key('ctrl+n')
    time.sleep(8)
    shot('08-new-score-dialog')
    search = find('Search', exact=True)
    if search:
        click(*search)
        type_text('flute')
        time.sleep(3)
    flute = find('Flute', exact=True)
    if not flute:
        raise RuntimeError('Flute not offered in the New score dialog')
    click(*flute, times=2)
    time.sleep(3)
    shot('09-new-score-instrument')
    done = find('Done', exact=True)
    if not done:
        following = find('Next', exact=True)
        if following:
            click(*following)
            time.sleep(4)
            done = find('Done', exact=True)
    if not done:
        raise RuntimeError('no Done button in the New score dialog')
    click(*done)
    time.sleep(15)
    shot('10-new-score', menu_bar())
    if not wait(lambda: window_titled('Untitled') or find('Untitled score'), 30):
        raise RuntimeError('new score not shown')
    record('PASS', 'New score', 'flute score opened; window titles: ' + titles())

def dev_tools():
    text = norm(text_of(ocr(grab(), strip(0, TABS), 3)))
    if not all(item in text for item in ['home', 'publish']):
        raise RuntimeError('tab bar not readable, so DevTools absence is not shown: ' + text)
    found = 'devtools' in text or 'diagnostics' in text
    record('FAIL' if found else 'PASS', 'no DevTools tab, no Diagnostics in the top bars', 'top of window reads ' + text)
    click(*find('Publish', strip(0, TABS), 3))
    time.sleep(6)
    shot('11-publish', menu_bar())
    click(*find('Home', strip(0, TABS), 3))
    time.sleep(4)
    shot('12-home-after', menu_bar())

def quit_app():
    activate(main_window())
    key('ctrl+q')
    time.sleep(5)
    shot('13-quit-prompt')
    discard = find_line("Don't save") or find_line('Discard')
    if discard:
        click(*discard)
    gone = wait(lambda: not running() and not windows(), 60)
    shot('14-after-quit')
    record('PASS' if gone else 'FAIL', 'quit', 'process ended' if gone else 'still running: ' + titles())

def cloud_words():
    if not SEEN:
        raise RuntimeError('no screenshots')
    # The search screenshots hold typed terms; their result rows are checked in Shortcuts search.
    screens = {name: text for name, text in SEEN.items() if not name.startswith('07-')}
    hits = sorted({f'{word!r} in {name}' for name, text in screens.items() for word in FORBIDDEN
                   if any(re.search(r'\b' + re.escape(word), line) for line in text.splitlines())})
    record('FAIL' if hits else 'PASS', 'no online-score or cloud controls in screen text',
           '; '.join(hits) if hits else f'none of {FORBIDDEN} in {len(screens)} screenshots')

def page_text(page):
    return '\n'.join(text for name, text in DIALOG.items()
                     if re.fullmatch(r'06-pref-\d\d-' + page + r'(-s\d\d)?', name))

def update_check_hidden():
    text = page_text('general')
    if 'language' not in text:
        raise RuntimeError('General page text not read')
    shown = 'update check' in text or 'check for updates' in text
    if MAC:
        # The direct-download macOS package updates itself, so it keeps this section.
        record('PASS', 'update-check section', 'shown on General' if shown else 'not on General')
        return
    record('FAIL' if shown else 'PASS', 'update-check section hidden', 'shown on General' if shown else 'not on General')

def save_page():
    text = page_text('save')
    if 'auto save' not in text:
        raise RuntimeError('Save page text not read')
    bad = [word for word in ['publish', 'cloud'] if word in text]
    record('FAIL' if bad else 'PASS', 'Save page wording', f'shows {bad}' if bad else 'no publish or cloud wording')

def branding():
    count, hits = score_branding.scan(FONT, OUT)
    with open(os.path.join(OUT, 'branding.txt'), 'w', encoding='utf-8') as out:
        out.write(f'screens and outputs checked: {count}\n' + '\n'.join(hits) + '\n')
    for hit in hits:
        print(hit)
    record('FAIL' if hits or not count else 'PASS', 'branding',
           f'{len(hits)} hits in {count} screens and outputs' + (': ' + '; '.join(hits[:8]) if hits else ''))

step('version outputs', version_outputs)
step('start with window', start)
if main_window():
    for name, action in [('first start dialogs', first_start_dialogs), ('home', home),
                         ('menu bar', menu_bar_check), ('Preferences pages', preferences),
                         ('update-check section', update_check_hidden), ('Save page', save_page),
                         ('New score', new_score), ('every top-level menu', every_menu), ('About', about),
                         ('DevTools tab', dev_tools), ('quit', quit_app)]:
        step(name, action)
step('cloud words', cloud_words)
step('branding', branding)
if 'PASS copied revision' not in '\n'.join(RESULTS) and not any('FAIL copied revision' in line for line in RESULTS):
    record('FAIL', 'copied revision', 'never checked')
for temporary in ['.screen.png', '.ocr.png']:
    if os.path.exists(os.path.join(OUT, temporary)):
        os.remove(os.path.join(OUT, temporary))
sys.exit(1 if any(line.startswith('FAIL') for line in RESULTS) else 0)
