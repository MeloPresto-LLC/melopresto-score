# Walks everything a user can reach in an installed MeloPresto Score package and
# records it: screenshot, accessibility tree and OCR text per screen, the URLs the
# application asks the system to open, and the clipboard after "copy revision".
# Driven by .github/workflows/score-full-inventory.yml. It changes no product file.
#
#   python score_inventory.py <package> <phases>
#
# phases is a comma list, or "all". Environment: APP_COMMAND (JSON, Linux),
# APP_ID and APP_LOCATION (Windows), VERSION_COMMAND (JSON), URL_LOG.
import csv
import difflib
import io
import json
import os
import re
import subprocess
import sys
import threading
import time
import traceback

from PIL import Image, ImageChops, ImageDraw, ImageFont

PACKAGE = sys.argv[1]
PHASES = sys.argv[2].split(',') if len(sys.argv) > 2 else ['all']
WINDOWS = sys.platform == 'win32'
OUT = os.path.abspath(os.path.join('inventory', PACKAGE))
os.makedirs(OUT, exist_ok=True)
URL_LOG = os.environ.get('URL_LOG', '')
BUDGET = float(os.environ.get('BUDGET_MINUTES', '150')) * 60
STARTED = time.time()
COUNTER = [0]
INDEX = []  # one line per capture: number, name, trigger, new URLs
TOP_MENUS = ['File', 'Edit', 'View', 'Add', 'Format', 'Tools', 'Plugins', 'Diagnostics', 'Help']


def log(kind, text):
    line = f'[{time.time() - STARTED:7.1f}] {kind} {text}'
    print(line, flush=True)
    with open(os.path.join(OUT, 'walk.log'), 'a', encoding='utf-8') as out:
        out.write(line + '\n')


def run(*args, **kw):
    try:
        return subprocess.run(args, capture_output=True, text=True, errors='replace',
                              timeout=kw.get('timeout', 60)).stdout
    except subprocess.TimeoutExpired:
        return ''


def norm(text):
    return re.sub(r'[^a-z0-9]', '', (text or '').lower())


FONT = os.path.abspath(os.path.join('repo', 'src', 'framework', 'ui', 'data', 'MusescoreIcon.ttf'))
COPY_ICON = 0xF398
os.environ['OMP_THREAD_LIMIT'] = '1'  # faster OCR on small runners

# ---------------------------------------------------------------- platform ----
if WINDOWS:
    import ctypes
    from ctypes import wintypes

    import pyautogui
    import uiautomation as auto
    from PIL import ImageGrab

    pyautogui.FAILSAFE = False
    user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
    user32.SetProcessDPIAware()
    auto.SetGlobalSearchTimeout(2)
    TESSERACT = r'C:\Program Files\Tesseract-OCR\tesseract.exe'
    APP_LOCATION = os.environ['APP_LOCATION'].lower()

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
            if APP_LOCATION not in image_path(pid.value).lower():
                return True
            title = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, title, 512)
            rect = wintypes.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            w, h = rect.right - rect.left, rect.bottom - rect.top
            if w > 40 and h > 40:
                found.append({'id': hwnd, 'pid': pid.value, 'title': title.value,
                              'x': rect.left, 'y': rect.top, 'w': w, 'h': h})
            return True

        user32.EnumWindows(each, 0)
        return found

    def acc_tree():
        nodes = []
        pids = {w['pid'] for w in windows()}

        def walk(control, depth):
            if len(nodes) > 5000 or depth > 30:
                return
            try:
                rect = control.BoundingRectangle
                value = ''
                if control.ControlTypeName in ('EditControl', 'ComboBoxControl', 'DocumentControl', 'TextControl'):
                    try:
                        value = control.GetValuePattern().Value
                    except Exception:
                        pass
                nodes.append({'d': depth, 'role': control.ControlTypeName.replace('Control', ''),
                              'name': control.Name or '', 'desc': control.HelpText or '', 'value': value or '',
                              'x': rect.left, 'y': rect.top, 'w': rect.right - rect.left,
                              'h': rect.bottom - rect.top, 'showing': not control.IsOffscreen})
                children = control.GetChildren()
            except Exception:
                return
            for child in children:
                walk(child, depth + 1)

        try:
            for top in auto.GetRootControl().GetChildren():
                if top.ProcessId in pids:
                    walk(top, 0)
        except Exception:
            traceback.print_exc()
        return nodes

    def activate(win):
        user32.ShowWindow(win['id'], 5)
        user32.SetForegroundWindow(win['id'])

    def maximize(win):
        user32.ShowWindow(win['id'], 3)

    def close_window(win):
        user32.PostMessageW(win['id'], 0x0010, 0, 0)

    def move(x, y):
        pyautogui.moveTo(x, y, duration=0.15)

    def click(x, y, button='left', times=1):
        pyautogui.moveTo(x, y, duration=0.15)
        pyautogui.click(x, y, clicks=times, interval=0.1, button=button)

    def key(combo):
        pyautogui.hotkey(*combo.replace('Return', 'enter').replace('Delete', 'delete').lower().split('+'))

    def type_text(text):
        pyautogui.write(text, interval=0.06)

    def scroll(x, y, down=True):
        pyautogui.moveTo(x, y)
        pyautogui.scroll(-700 if down else 20000)

    def launch():
        subprocess.Popen(['explorer.exe', 'shell:AppsFolder\\' + os.environ['APP_ID']])

    def app_pids():
        out = run('powershell', '-NoProfile', '-Command',
                  'Get-Process | Where-Object {$_.Path} | ForEach-Object {"$($_.Id)|$($_.Path)"}')
        return [line.split('|')[0] for line in out.splitlines() if APP_LOCATION in line.lower()]

    def running():
        return bool(app_pids())

    def kill():
        for pid in app_pids():
            run('taskkill', '/F', '/T', '/PID', pid)
        time.sleep(3)

    def clipboard():
        return run('powershell', '-NoProfile', '-Command', 'Get-Clipboard -Raw')

    def set_clipboard(text):
        run('powershell', '-NoProfile', '-Command', f"Set-Clipboard -Value '{text}'")

else:
    import gi
    gi.require_version('Atspi', '2.0')
    from gi.repository import Atspi

    TESSERACT = 'tesseract'
    PROCESS = []

    def grab():
        path = os.path.join(OUT, '.screen.png')
        subprocess.run(['import', '-window', 'root', path], check=True, timeout=60)
        return Image.open(path).convert('RGB')

    def windows():
        found = []
        for line in run('wmctrl', '-l').splitlines():
            parts = line.split(None, 3)
            if len(parts) < 3:
                continue
            info = run('xwininfo', '-id', parts[0])
            geo = {}
            for name, label in [('x', 'Absolute upper-left X'), ('y', 'Absolute upper-left Y'),
                                ('w', 'Width'), ('h', 'Height')]:
                match = re.search(label + r':\s+(-?\d+)', info)
                if match:
                    geo[name] = int(match.group(1))
            if len(geo) == 4 and geo['w'] > 40 and geo['h'] > 40:
                found.append({'id': parts[0], 'title': parts[3] if len(parts) > 3 else '', **geo})
        return found

    def dump_atspi():
        """Runs in the child process: prints one node per line as it goes."""
        Atspi.set_timeout(1500, 3000)
        count_nodes = [0]
        seen = set()

        def walk(acc, depth):
            if count_nodes[0] > 5000 or depth > 30 or acc is None or acc in seen:
                return
            seen.add(acc)
            try:
                states = acc.get_state_set()
                x = y = w = h = 0
                component = acc.get_component_iface()
                if component:
                    rect = component.get_extents(Atspi.CoordType.SCREEN)
                    x, y, w, h = rect.x, rect.y, rect.width, rect.height
                value = ''
                if acc.get_text_iface():
                    value = Atspi.Text.get_text(acc, 0, 4000)
                count_nodes[0] += 1
                print(json.dumps({'d': depth, 'role': acc.get_role_name(), 'name': acc.get_name() or '',
                                  'desc': acc.get_description() or '', 'value': value or '', 'x': x, 'y': y,
                                  'w': w, 'h': h, 'showing': states.contains(Atspi.StateType.SHOWING)}), flush=True)
                count = acc.get_child_count()
            except Exception:
                return
            for i in range(min(count, 600)):
                try:
                    child = acc.get_child_at_index(i)
                except Exception:
                    continue
                walk(child, depth + 1)

        try:
            desktop = Atspi.get_desktop(0)
            desktop.clear_cache()
            for i in range(desktop.get_child_count()):
                app = desktop.get_child_at_index(i)
                if app:
                    app.set_cache_mask(Atspi.Cache.NONE)
                    walk(app, 0)
        except Exception:
            traceback.print_exc()

    HANGS = [0]

    def acc_tree():
        if HANGS[0] >= 3:
            return []
        path = os.path.join(OUT, '.atspi.jsonl')
        with open(path, 'w') as out:
            try:
                subprocess.run([sys.executable, os.path.abspath(__file__), PACKAGE, '--dump-atspi'], stdout=out,
                               stderr=subprocess.DEVNULL, timeout=25)
            except subprocess.TimeoutExpired:
                HANGS[0] += 1
                log('ATSPI', f'accessibility tree read did not finish within 25 s ({HANGS[0]})')
        nodes = []
        with open(path) as source:
            for line in source:
                try:
                    nodes.append(json.loads(line))
                except ValueError:
                    pass
        return nodes

    def activate(win):
        run('wmctrl', '-i', '-a', win['id'])

    def maximize(win):
        run('wmctrl', '-i', '-r', win['id'], '-b', 'add,maximized_vert,maximized_horz')

    def close_window(win):
        run('wmctrl', '-i', '-c', win['id'])

    def move(x, y):
        run('xdotool', 'mousemove', str(x), str(y))

    def click(x, y, button='left', times=1):
        move(x, y)
        time.sleep(0.2)
        run('xdotool', 'click', '--repeat', str(times), '--delay', '100', '3' if button == 'right' else '1')

    def key(combo):
        run('xdotool', 'key', '--clearmodifiers', combo.replace('esc', 'Escape'))

    def type_text(text):
        run('xdotool', 'type', '--delay', '60', text)

    def scroll(x, y, down=True):
        move(x, y)
        run('xdotool', 'click', '--repeat', '6' if down else '60', '--delay', '30', '5' if down else '4')

    def launch():
        out = open(os.path.join(OUT, 'app.log'), 'a')
        PROCESS.append(subprocess.Popen(json.loads(os.environ['APP_COMMAND']), stdout=out, stderr=out))

    def running():
        return bool(PROCESS) and PROCESS[-1].poll() is None

    def kill():
        if os.environ.get('KILL_COMMAND'):
            run(*json.loads(os.environ['KILL_COMMAND']))
        run('pkill', '-9', '-f', 'mscore')
        if PROCESS:
            try:
                PROCESS[-1].wait(15)
            except subprocess.TimeoutExpired:
                PROCESS[-1].kill()
        time.sleep(3)

    def clipboard():
        return run('xclip', '-selection', 'clipboard', '-o', timeout=10)

    def set_clipboard(text):
        subprocess.run(['xclip', '-selection', 'clipboard'], input=text, text=True, timeout=10,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# ------------------------------------------------------------------ capture ----
class Snap(list):
    image = None


# Decided once: the accessibility tree if it lists the controls, else the screen itself.
ACC = [None]


def ocr_nodes(image, box=None):
    left, top = 0, 0
    if box:
        left, top = max(box[0], 0), max(box[1], 0)
        image = image.crop((left, top, min(box[2], image.width), min(box[3], image.height)))
    nodes = []
    for line in ocr_lines(image, 3 if box else 2):
        x0, x1 = line[0][1] - line[0][3] / 2, line[-1][1] + line[-1][3] / 2
        nodes.append({'d': 0, 'role': 'ocr', 'name': ' '.join(w[0] for w in line), 'desc': '', 'value': '',
                      'x': int(left + x0), 'y': int(top + line[0][2] - 9), 'w': max(int(x1 - x0), 3), 'h': 18,
                      'showing': True})
    return nodes


def tree():
    if ACC[0] is False:
        snap = Snap()
        snap.image = grab()
        snap.extend(ocr_nodes(snap.image))
        return snap
    snap = Snap(acc_tree())
    snap.image = grab()
    return snap


def decide_mode():
    nodes = acc_tree()
    named = [n for n in nodes if n['showing'] and (n['name'] or n['desc']) and n['w'] > 2]
    ACC[0] = len(named) >= 15
    with open(os.path.join(OUT, 'accessibility-raw.jsonl'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(json.dumps(n, ensure_ascii=False) for n in nodes))
    log('MODE', f'accessibility tree has {len(nodes)} nodes, {len(named)} named: '
        + ('using it' if ACC[0] else 'reading the screen instead'))


def icon_points(code, box=None, threshold=0.92):
    """Centres of one interface-font icon on screen (dropdown arrows, the copy button)."""
    import cv2
    import numpy
    screen = numpy.array(grab().convert('L'))
    found = []
    for size in range(14, 27):
        font = ImageFont.truetype(FONT, size)
        left, top, right, bottom = font.getbbox(chr(code))
        if right - left < 6 or bottom - top < 4:
            continue
        image = Image.new('L', (right - left + 4, bottom - top + 4), 255)
        ImageDraw.Draw(image).text((2 - left, 2 - top), chr(code), font=font, fill=0)
        template = numpy.array(image)
        scores = cv2.matchTemplate(screen, template, cv2.TM_CCOEFF_NORMED)
        for y, x in zip(*numpy.where(scores >= threshold)):
            point = (int(x) + template.shape[1] // 2, int(y) + template.shape[0] // 2)
            if box and not (box[0] <= point[0] <= box[2] and box[1] <= point[1] <= box[3]):
                continue
            if all(abs(point[0] - p[0]) > 12 or abs(point[1] - p[1]) > 12 for p in found):
                found.append(point)
    return sorted(found, key=lambda p: (p[1], p[0]))


def ocr_lines(image, scale=2):
    big = image.convert('L').resize((image.width * scale, image.height * scale), Image.LANCZOS)
    path = os.path.join(OUT, '.ocr.png')
    big.save(path)
    tsv = subprocess.run([TESSERACT, path, 'stdout', '--psm', '11', 'tsv'], capture_output=True, text=True,
                         encoding='utf-8', errors='replace', timeout=120).stdout
    words = []
    for row in csv.DictReader(io.StringIO(tsv), delimiter='\t', quoting=csv.QUOTE_NONE):
        if row.get('level') == '5' and (row.get('text') or '').strip():
            w, h = int(row['width']), int(row['height'])
            words.append((row['text'], (int(row['left']) + w / 2) / scale, (int(row['top']) + h / 2) / scale,
                          w / scale))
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


def ocr_find(label, region=None):
    image = grab()
    left, top = 0, 0
    if region:
        left, top = max(region[0], 0), max(region[1], 0)
        image = image.crop((left, top, min(region[2], image.width), min(region[3], image.height)))
    want = norm(label)
    for line in ocr_lines(image, 3):
        for i in range(len(line)):
            got = ''
            for j in range(i, len(line)):
                got += norm(line[j][0])
                if got == want:
                    return (int(left + (line[i][1] + line[j][1]) / 2), int(top + line[i][2]))
    return None


def urls():
    if not URL_LOG or not os.path.exists(URL_LOG):
        return []
    with open(URL_LOG, encoding='utf-8', errors='replace') as source:
        text = source.read()
    return re.findall(r'(?:https?|mailto|musescore|file):(?://)?[^\s"\'<>]+', text)


SEEN_URLS = [0]


def capture(name, trigger='', nodes=None, settle=1.0):
    """Screenshot, tree and text of what is on screen now. Returns the tree."""
    time.sleep(settle)
    COUNTER[0] += 1
    base = f'{COUNTER[0]:04d}-' + re.sub(r'[^a-z0-9]+', '-', name.lower()).strip('-')[:70]
    image = grab()
    image.save(os.path.join(OUT, base + '.png'), optimize=True)
    if nodes is None:
        nodes = tree()
    wins = windows()
    with open(os.path.join(OUT, base + '.tree.tsv'), 'w', encoding='utf-8') as out:
        for w in wins:
            out.write(f"# window {w['title']!r} {w['x']},{w['y']} {w['w']}x{w['h']}\n")
        for n in nodes:
            out.write('\t'.join([str(n['d']), n['role'], json.dumps(n['name'], ensure_ascii=False),
                                 json.dumps(n['desc'], ensure_ascii=False),
                                 json.dumps(n['value'], ensure_ascii=False),
                                 f"{n['x']},{n['y']},{n['w']},{n['h']}", 'shown' if n['showing'] else 'hidden']) + '\n')
    if ACC[0] is False:
        text = '\n'.join(n['name'] for n in nodes)
    else:
        text = '\n'.join(' '.join(w[0] for w in line) for line in ocr_lines(image))
    with open(os.path.join(OUT, base + '.txt'), 'w', encoding='utf-8') as out:
        out.write(text)
    found = urls()
    new = found[SEEN_URLS[0]:]
    SEEN_URLS[0] = len(found)
    INDEX.append(f"{base}\t{trigger}\t{' | '.join(w['title'] for w in wins)}\t{' '.join(new)}")
    with open(os.path.join(OUT, 'index.tsv'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(INDEX) + '\n')
    log('SHOT', f'{base} [{trigger}] nodes={len(nodes)}' + (f' URL {new}' if new else ''))
    return nodes


# --------------------------------------------------------------- navigation ----
def label(n):
    return (n['name'] or n['desc'] or n['value'] or '').strip()


def visible(nodes):
    return [n for n in nodes if n['showing'] and n['w'] > 2 and n['h'] > 2 and n['x'] >= 0 and n['y'] >= 0]


def ident(n):
    return (n['role'], label(n), n['x'] // 4, n['y'] // 4)


def added(before, after):
    """Controls that are on screen after an action and were not before it."""
    if ACC[0] is not False:
        old = {ident(n) for n in before}
        return [n for n in visible(after) if ident(n) not in old and label(n)]
    mask = ImageChops.difference(before.image, after.image).convert('L').point(lambda v: 255 if v > 10 else 0)
    if WINDOWS:
        mask.paste(0, (0, 1030, mask.width, mask.height))  # the taskbar clock
    found = []
    for box in changed_regions(mask):
        old = ocr_nodes(before.image, box)
        found += [n for n in ocr_nodes(after.image, box) if len(norm(n['name'])) >= 2 and not any(
            norm(o['name']) == norm(n['name']) and abs(o['x'] - n['x']) < 12 and abs(o['y'] - n['y']) < 12
            for o in old)]
    return found


def changed_regions(mask):
    import cv2
    import numpy
    grown = cv2.dilate(numpy.array(mask), numpy.ones((5, 5), numpy.uint8))
    contours = cv2.findContours(grown, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)[0]
    boxes = []
    for x, y, w, h in (cv2.boundingRect(c) for c in contours):
        if w >= 60 and h >= 18:
            boxes.append((x, y, x + w, y + h))
    return boxes

def centre(n):
    return (n['x'] + n['w'] // 2, n['y'] + n['h'] // 2)


def main_window():
    candidates = [w for w in windows() if w['title']]
    return max(candidates, key=lambda w: w['w'] * w['h']) if candidates else None


def find_node(text, nodes=None, region=None, roles=None, exact=True):
    want = norm(text)
    hits = []
    if nodes is None:
        nodes = ocr_nodes(grab(), region) if ACC[0] is False and region else tree()
    for n in visible(nodes):
        got = norm(label(n))
        if not (got == want if exact else want in got):
            continue
        if roles and not any(r in n['role'].lower() for r in roles):
            continue
        x, y = centre(n)
        if region and not (region[0] <= x <= region[2] and region[1] <= y <= region[3]):
            continue
        hits.append(n)
    # The smallest match is the control itself, not a container with the same name.
    return min(hits, key=lambda n: n['w'] * n['h']) if hits else None


def press(text, region=None, exact=True):
    """Clicks a control by name: accessibility tree first, OCR second."""
    node = find_node(text, region=region, exact=exact)
    if node:
        click(*centre(node))
        return True
    point = ocr_find(text, region)
    if point:
        click(*point)
        return True
    return False


def top_strip(height=45):
    w = main_window()
    return (w['x'], w['y'], w['x'] + w['w'], w['y'] + height + (30 if WINDOWS else 0))


def wait(predicate, seconds):
    end = time.time() + seconds
    while time.time() < end:
        value = predicate()
        if value:
            return value
        time.sleep(2)
    return None


def dialog_open():
    wins = windows()
    return len(wins) > 1


def close_dialogs(name=''):
    """Closes whatever is on top of the main window. Returns False if it could not."""
    for attempt in range(4):
        key('esc')
        time.sleep(1.2)
        if not dialog_open():
            return True
        top = [w for w in windows() if w != main_window()]
        for word in ['Cancel', 'Close', "Don't save", 'Discard', 'No', 'OK', 'Done']:
            node = None
            for w in top:
                node = find_node(word, region=(w['x'], w['y'], w['x'] + w['w'], w['y'] + w['h']))
                if node:
                    break
            if node:
                click(*centre(node))
                time.sleep(1.5)
                break
        if not dialog_open():
            return True
        for w in top[:2]:
            close_window(w)
        time.sleep(1.5)
        if not dialog_open():
            return True
    return False


def crash_check(context):
    if not running():
        log('CRASH-OR-EXIT', f'application process is gone after: {context}')
        return True
    return False


def dismiss_startup(record=False):
    for number in range(15):
        nodes = tree()
        button = None
        for word in ['Finish', 'Next', 'OK', 'Got it', 'Skip']:
            button = find_node(word, nodes, roles=['button'])
            if button:
                break
        point = centre(button) if button else None
        if not point:
            for word in ['Finish', 'Next', 'OK']:
                point = ocr_find(word)
                if point:
                    break
        if not point:
            return
        if record:
            capture(f'first-start-page-{number + 1}', 'first start', nodes)
            open_dropdowns('first start', limit=4)
        click(*point)
        time.sleep(3)


def start(record=False):
    launch()
    if not wait(main_window, 180):
        capture('start-failed', 'launch')
        raise RuntimeError('no application window within 180 s')
    time.sleep(25)
    if record:
        capture('start', 'launch, fresh profile')
    if ACC[0] is None:
        decide_mode()
    dismiss_startup(record)
    time.sleep(3)
    win = main_window()
    activate(win)
    maximize(win)
    time.sleep(3)


def restart(why):
    log('RESTART', why)
    kill()
    start()


def ensure_alive(why):
    if not running() or not main_window():
        restart(why)
    elif dialog_open() and not close_dialogs():
        restart('dialog would not close: ' + why)


def open_dropdowns(trigger, box=None, limit=10):
    for number, point in enumerate(icon_points(0xEF12, box)[:limit]):
        before = tree()
        click(*point)
        time.sleep(1.2)
        after = tree()
        items = added(before, after)
        if len(items) >= 2:
            name = ocr_nodes(before.image, (point[0] - 220, point[1] - 14, point[0] - 10, point[1] + 14))
            name = name[0]['name'] if name else f'at-{point[0]}-{point[1]}'
            capture(f'dropdown-{name}', f'{trigger}: dropdown {name!r}', after, 0.2)
            log('DROPDOWN', f'{trigger}: {name!r}: ' + ' | '.join(label(n) for n in items)[:1500])
            scroll(items[len(items) // 2]['x'] + 5, items[len(items) // 2]['y'] + 5)
            time.sleep(0.8)
            capture(f'dropdown-{name}-scrolled', f'{trigger}: dropdown {name!r} scrolled', settle=0.2)
            key('esc')
            time.sleep(0.8)
            if not any(w for w in windows()):
                return


def drag(x0, y0, x1, y1):
    move(x0, y0)
    time.sleep(0.5)
    if WINDOWS:
        pyautogui.dragTo(x1, y1, duration=0.8, button='left')
    else:
        run('xdotool', 'mousedown', '1')
        for step in range(1, 11):
            move(x0 + (x1 - x0) * step // 10, y0 + (y1 - y0) * step // 10)
            time.sleep(0.05)
        run('xdotool', 'mouseup', '1')


def scroll_pages(name, trigger, box, limit=60):
    """Screenshots the rest of a panel that is longer than its window."""
    before = grab().crop(box).tobytes()
    x, y = (box[0] + box[2]) // 2, (box[1] + box[3]) // 2
    for number in range(1, limit):
        scroll(x, y)
        time.sleep(0.8)
        after = grab().crop(box).tobytes()
        if after == before:
            break
        before = after
        capture(f'{name}-scroll{number:02d}', trigger, settle=0.2)
    scroll(x, y, down=False)
    time.sleep(0.5)


# ------------------------------------------------------------------- phases ----
def phase_version():
    command = json.loads(os.environ['VERSION_COMMAND'])
    for option in ['--version', '--long-version', '--help']:
        try:
            done = subprocess.run(command + [option], capture_output=True, text=True, errors='replace', timeout=120)
            text = f'exit {done.returncode}\n--- stdout\n{done.stdout}\n--- stderr\n{done.stderr}'
        except subprocess.TimeoutExpired:
            text = 'timed out after 120 s'
        with open(os.path.join(OUT, 'version' + option.replace('--', '-') + '.out'), 'w', encoding='utf-8') as out:
            out.write(text)
        log('VERSION', f'{option}: {text[:300]!r}')


def sample_connections(stop):
    with open(os.path.join(OUT, 'net-samples.txt'), 'w', encoding='utf-8') as out:
        while not stop.is_set():
            if WINDOWS:
                text = run('powershell', '-NoProfile', '-Command',
                           'Get-NetTCPConnection | Where-Object {$_.RemoteAddress -notin "0.0.0.0","::","127.0.0.1","::1"} '
                           '| ForEach-Object { $p = Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue; '
                           '"$($_.State) $($_.RemoteAddress):$($_.RemotePort) pid=$($_.OwningProcess) $($p.Path)" }')
            else:
                text = run('sudo', 'ss', '-tunapH')
            out.write(f'=== {time.time() - STARTED:.1f}\n{text}\n')
            out.flush()
            stop.wait(1.5)


def phase_start():
    stop = threading.Event()
    sampler = threading.Thread(target=sample_connections, args=(stop,))
    log('NET', 'baseline sampling starts')
    sampler.start()
    time.sleep(10)
    log('NET', f'application launch, epoch {time.time():.0f}')
    launched = time.time()
    try:
        start(record=True)
        if WINDOWS:
            log('PIDS', ' '.join(app_pids()))
        time.sleep(max(0, 75 - (time.time() - launched)))
    finally:
        stop.set()
        sampler.join()
        log('NET', 'sampling ends')
    capture('main-window', 'after first start')


def phase_home():
    ensure_alive('home')
    press('Home', top_strip(110))
    time.sleep(3)
    nodes = capture('home', 'Home tab')
    w = main_window()
    side = (w['x'], w['y'] + 60, w['x'] + 260, w['y'] + w['h'])
    names = []
    for n in visible(nodes):
        x, y = centre(n)
        if label(n) and side[0] <= x <= side[2] and side[1] <= y <= side[3] and label(n) not in names and n['h'] < 70:
            names.append(label(n))
    for extra in ['Scores', 'Plugins', 'Muse Sounds', 'MuseSounds', 'Audio plugins', 'Learn', 'Account']:
        if extra not in names and ocr_find(extra, side):
            names.append(extra)
    log('HOME', 'side entries: ' + ' | '.join(names))
    for name in names[:14]:
        ensure_alive('home')
        press('Home', top_strip(110))
        if not press(name, side):
            continue
        time.sleep(4)
        page = capture(f'home-{name}', f'Home > {name}')
        inner = (w['x'] + 260, w['y'] + 60, w['x'] + w['w'], w['y'] + 330)
        tabs = []
        for n in visible(page):
            x, y = centre(n)
            role = n['role'].lower()
            if label(n) and inner[0] <= x <= inner[2] and inner[1] <= y <= inner[3] \
                    and ('tab' in role or 'radio' in role) and label(n) not in tabs:
                tabs.append(label(n))
        for extra in ['New & recent', 'My online scores', 'Get started', 'Advanced', 'Classes', 'Installed', 'Enabled']:
            if extra not in tabs and ocr_find(extra, inner):
                tabs.append(extra)
        log('HOME', f'{name} tabs: ' + ' | '.join(tabs))
        for tab in tabs[:8]:
            if press(tab, inner):
                time.sleep(3)
                capture(f'home-{name}-{tab}', f'Home > {name} > {tab}')
                scroll_pages(f'home-{name}-{tab}', f'Home > {name} > {tab}',
                             (w['x'] + 260, w['y'] + 60, w['x'] + w['w'] - 5, w['y'] + w['h'] - 40), 15)
        scroll_pages(f'home-{name}', f'Home > {name}',
                     (w['x'] + 260, w['y'] + 60, w['x'] + w['w'] - 5, w['y'] + w['h'] - 40), 15)
        close_dialogs()
    for tab in ['Score', 'Publish', 'Devtools', 'Home']:
        ensure_alive('top tabs')
        if press(tab, top_strip(110)):
            time.sleep(4)
            capture(f'toptab-{tab}', f'top tab {tab}')


def wizard(record):
    """Creates a flute score through the New score dialog."""
    key('ctrl+n')
    time.sleep(7)
    if record:
        nodes = capture('newscore-page1', 'File > New')
        for tab in ['Create from template', 'Choose instruments']:
            if press(tab):
                time.sleep(3)
                capture(f'newscore-{tab}', f'New score > {tab}')
        if press('Create from template'):
            time.sleep(2)
            win = next((w for w in windows() if 'new score' in w['title'].lower()), None)
            if win:
                column = (win['x'], win['y'] + 60, win['x'] + 260, win['y'] + win['h'] - 70)
                names = [label(n) for n in sorted(ocr_nodes(grab(), column), key=lambda n: n['y'])]
                for name in names[:15]:
                    if len(norm(name)) > 3 and press(name, column):
                        time.sleep(1.5)
                        capture(f'newscore-template-{name}', f'New score > template category {name}', settle=0.3)
            press('Choose instruments')
            time.sleep(2)
        open_dropdowns('New score page 1', limit=4)
    search = find_node('Search', exact=False)
    if search:
        click(*centre(search))
    elif not press('Search'):
        log('WIZARD', 'no search field')
    type_text('flute')
    time.sleep(2)
    flute = find_node('Flute')
    point = centre(flute) if flute else ocr_find('Flute')
    if not point:
        raise RuntimeError('Flute not offered in the New score dialog')
    click(*point, times=2)
    time.sleep(2)
    if record:
        capture('newscore-flute-added', 'New score: flute added')
    if not press('Done'):
        press('Next')
        time.sleep(4)
        if record:
            nodes = capture('newscore-page2', 'New score > page 2')
            for word in ['Key signature', 'Time signature', 'Tempo', 'Measures']:
                node = find_node(word, nodes, exact=False)
                point = centre(node) if node else ocr_find(word)
                if point:
                    point = (point[0] + 20, point[1] + 45)  # the picker is the box under its caption
                    before = tree()
                    click(*point)
                    time.sleep(2)
                    after = tree()
                    if added(before, after):
                        capture(f'newscore-{word}', f'New score > {word}', after, 0.3)
                        key('esc')
                        time.sleep(1)
        press('Done')
    time.sleep(12)


def ensure_score():
    ensure_alive('ensure score')
    win = main_window()
    if not re.search(r'untitled|flute|\.msc|\.melo', win['title'], re.I) and not ocr_find('Flute'):
        wizard(False)
    press('Score', top_strip(110))
    time.sleep(2)


def select_note():
    key('esc')
    key('Right')
    key('n')
    key('c')
    key('esc')
    time.sleep(1)


def phase_newscore():
    ensure_alive('new score')
    wizard(True)
    capture('score-view', 'new flute score')
    select_note()
    capture('score-view-note-selected', 'note entered and selected')


def same(a, b):
    """Two readings of one label (OCR varies a little between reads)."""
    return difflib.SequenceMatcher(None, norm(a), norm(b)).ratio() >= 0.85


def open_menu(path):
    """Opens a top menu and its submenus. Returns the items of the last level, or None."""
    top = path[0]
    strip = top_strip()
    node = find_node(top, region=strip)
    point = centre(node) if node else ocr_find(top, strip)
    if not point:
        return None
    before = tree()
    click(*point)
    time.sleep(1.2)
    after = tree()
    items = [n for n in added(before, after) if centre(n)[1] > point[1] + 14]
    for name in path[1:]:
        match = [n for n in items if same(label(n), name)]
        if not match:
            return None
        parent = min(match, key=lambda n: n['w'] * n['h'])
        x, y = centre(parent)
        move(x - 10, y)
        move(x, y)
        time.sleep(1.3)
        parents = items
        before, after = after, tree()
        items = outside(added(before, after), parents)
        if not items:
            click(x, y)
            time.sleep(1.3)
            after = tree()
            items = outside(added(before, after), parents)
    return items


def outside(items, parents):
    """Drops rows of the parent menu that were read again while its submenu is open."""
    left = min(n['x'] for n in parents)
    right = max(n['x'] + n['w'] for n in parents)
    return [n for n in items if n['x'] >= right - 5 or n['x'] + n['w'] <= left + 5]


def menu_rows(items):
    """One entry per row of a menu, in screen order."""
    if ACC[0] is not False:
        rows = {}
        for n in sorted(items, key=lambda n: (n['y'], -n['w'])):
            if n['h'] > 60 or n['w'] < 60:
                continue
            rows.setdefault((label(n), n['y'] // 12), n)
        return list(rows.values())
    # On screen, a row is its leftmost text; what follows on the row is the shortcut.
    rows = []
    for n in sorted(items, key=lambda n: n['y']):
        if rows and abs(rows[-1][0]['y'] - n['y']) < 10:
            rows[-1].append(n)
        else:
            rows.append([n])
    return [min(row, key=lambda n: n['x']) for row in rows]


def walk_menu(path, depth, leaves):
    items = open_menu(path)
    if items is None:
        log('MENU', 'could not open ' + ' > '.join(path))
        close_dialogs()
        return
    capture('menu-' + '-'.join(path), 'menu ' + ' > '.join(path), settle=0.3)
    rows = menu_rows(items)
    if len(rows) > 5:
        box = (min(n['x'] for n in rows), min(n['y'] for n in rows),
               max(n['x'] + n['w'] for n in rows), max(n['y'] + n['h'] for n in rows))
        if box[2] > box[0] and box[3] > box[1] and box[3] >= main_window()['h'] - 120:
            scroll_pages('menu-' + '-'.join(path), 'menu ' + ' > '.join(path), box, 6)
    arrows = icon_points(0xEF11)
    log('MENUITEMS', ' > '.join(path) + ': ' + ' | '.join(label(n) for n in rows))
    key('esc')
    key('esc')
    key('esc')
    time.sleep(0.8)
    for row in rows:
        cy = centre(row)[1]
        # The arrow sits at the right edge of the same popup as the row.
        edge = max(n['x'] + n['w'] for n in rows)
        has_submenu = any(abs(p[1] - cy) < 11 and row['x'] + row['w'] < p[0] < edge + 60 for p in arrows)
        child = path + [label(row)]
        if has_submenu and depth < 4:
            walk_menu(child, depth + 1, leaves)
        else:
            leaves.append(child)


def invoke(path):
    if time.time() - STARTED > BUDGET:
        log('SKIPPED', 'time budget: ' + ' > '.join(path))
        return
    if re.match(r'(quit|exit)\b', path[-1], re.I):
        return
    ensure_score()
    select_note()
    items = open_menu(path[:-1])
    match = [n for n in (items or []) if same(label(n), path[-1])]
    if not match:
        log('SKIPPED', 'item not found again: ' + ' > '.join(path))
        close_dialogs()
        return
    title = ' > '.join(path)
    before_windows = len(windows())
    geometry = main_window()
    click(*centre(match[0]))
    time.sleep(3.5)
    if crash_check(title):
        capture('after-exit-' + '-'.join(path), title)
        return
    nodes = capture('invoke-' + '-'.join(path), title, settle=0.5)
    wins = windows()
    if len(wins) > before_windows:
        # A real dialog: read every tab, dropdown and page of it.
        main = main_window()
        for top in [w for w in wins if w['id'] != main['id']][:2]:
            box = (max(top['x'], 0), max(top['y'], 0), top['x'] + top['w'], top['y'] + top['h'])
            inside = [n for n in visible(nodes) if box[0] <= centre(n)[0] <= box[2] and box[1] <= centre(n)[1] <= box[3]]
            tabs = []
            for n in inside:
                if 'tab' in n['role'].lower() and 'table' not in n['role'].lower() and label(n) and label(n) not in tabs:
                    tabs.append(label(n))
            for tab in tabs[:25]:
                if press(tab, box):
                    time.sleep(1.5)
                    capture(f'dialog-{path[-1]}-tab-{tab}', f'{title} > {tab}', settle=0.3)
            if 'style' in norm(path[-1]):
                # The style dialog lists its pages in a column on the left.
                column = (box[0], box[1] + 30, box[0] + 260, box[3] - 60)
                names = []
                for n in visible(tree()):
                    x, y = centre(n)
                    if label(n) and column[0] <= x <= column[2] and column[1] <= y <= column[3] and label(n) not in names:
                        names.append(label(n))
                for name in names[:60]:
                    if press(name, column):
                        time.sleep(1)
                        capture(f'style-{name}', f'{title} > {name}', settle=0.2)
            if box[2] - box[0] > 250 and box[3] - box[1] > 250:
                inner = (box[0] + 10, box[1] + 50, min(box[2] - 10, 1915), min(box[3] - 60, 1075))
                scroll_pages('dialog-' + path[-1], title, inner, 10)
    if not close_dialogs(title):
        restart('dialog would not close after ' + title)
        return
    now = main_window()
    if now and (now['w'], now['h']) != (geometry['w'], geometry['h']):
        restart('main window changed size after ' + title)


def phase_menus():
    for top in [t for t in TOP_MENUS if t.lower() in PHASES_MENUS]:
        if time.time() - STARTED > BUDGET:
            log('SKIPPED', 'time budget: menu ' + top)
            continue
        restart('before menu ' + top)
        ensure_score()
        select_note()
        if not (find_node(top, region=top_strip()) or ocr_find(top, top_strip())):
            log('MENU', f'no top-level menu {top}')
            continue
        leaves = []
        walk_menu([top], 1, leaves)
        log('LEAVES', f'{top}: {len(leaves)}: ' + ' ; '.join(' > '.join(p) for p in leaves))
        for path in leaves:
            try:
                invoke(path)
            except Exception as error:
                traceback.print_exc()
                log('ERROR', f"{' > '.join(path)}: {type(error).__name__}: {error}")
                restart('error in ' + ' > '.join(path))
    restart('menus with no score open')
    for top in TOP_MENUS:
        if open_menu([top]) is not None:
            capture('noscore-menu-' + top, 'menu with no score open: ' + top, settle=0.3)
            key('esc')
            time.sleep(0.8)


def open_preferences():
    items = open_menu(['Edit'])
    match = [n for n in (items or []) if norm(label(n)).startswith('preferences')]
    if match:
        click(*centre(match[0]))
    else:
        press('Preferences')
    time.sleep(6)
    win = next((w for w in windows() if 'preferences' in w['title'].lower()), None)
    if not win:
        raise RuntimeError('Preferences did not open')
    return (max(win['x'], 0), max(win['y'], 0), win['x'] + win['w'], win['y'] + win['h'])


def phase_preferences():
    restart('before preferences')
    ensure_score()
    region = open_preferences()
    column = (region[0], region[1] + (40 if WINDOWS else 0), region[0] + 230, region[3])
    pages = ['General', 'Appearance', 'Canvas', 'Save', 'Note input', 'Score', 'Audio & MIDI', 'MIDI mappings',
             'MIDI device mappings', 'Video', 'Percussion', 'Import', 'Shortcuts', 'Folders', 'Advanced', 'Braille',
             'Cloud', 'Update', 'Language']
    for n in sorted(visible(tree()), key=lambda n: n['y']):
        x, y = centre(n)
        if column[0] <= x <= column[2] and column[1] <= y <= column[3] and label(n) and n['h'] < 60 \
                and norm(label(n)) not in [norm(p) for p in pages] \
                and norm(label(n)) not in ('preferences', 'resetpreferences', 'cancel', 'ok', 'apply'):
            pages.append(label(n))
    opened = []
    for page in pages:
        if not any('preferences' in w['title'].lower() for w in windows()):
            log('PREFERENCES', 'dialog closed; opening it again')
            ensure_score()
            region = open_preferences()
        if not press(page, column):
            log('PREFERENCES', 'page not found in the list: ' + page)
            continue
        time.sleep(2.5)
        opened.append(page)
        nodes = capture(f'pref-{page}', f'Preferences > {page}')
        open_dropdowns(f'Preferences > {page}', (column[2], region[1] + 40, region[2], region[3] - 60))
        box = (region[0] + 240, region[1] + 45, min(region[2] - 5, 1915), min(region[3] - 75, 1075))
        scroll_pages(f'pref-{page}', f'Preferences > {page}', box, 60 if page != 'Shortcuts' else 60)
    log('PREFERENCES', 'opened: ' + ' | '.join(opened))
    if press('Shortcuts', column):
        time.sleep(2)
        field = find_node('Search shortcut', exact=False, region=region)
        point = centre(field) if field else None
        if not point:
            header = ocr_find('SHORTCUT', region)
            point = (header[0] + 47, header[1] - 54) if header else None
        if not point:
            log('SHORTCUTS', 'search field not found')
        else:
            for term in ['cloud', 'publish', 'share', 'account', 'musescore', 'musehub', 'muse', 'audio.com',
                         'online', 'sign', 'studio', 'update', 'diagnostic', 'web', 'save']:
                click(*point)
                key('ctrl+a')
                key('Delete')
                type_text(term)
                time.sleep(2)
                capture(f'shortcuts-search-{term}', f'Preferences > Shortcuts search {term!r}', settle=0.3)
    close_dialogs()


def about_dialog():
    items = open_menu(['Help'])
    match = [n for n in (items or []) if norm(label(n)).startswith('about') and 'melopresto' in norm(label(n))]
    if not match:
        match = [n for n in (items or []) if norm(label(n)).startswith('about')]
    if not match:
        raise RuntimeError('no About entry in Help')
    click(*centre(match[0]))
    time.sleep(5)
    win = next((w for w in windows() if 'about' in w['title'].lower()), None) or main_window()
    return (max(win['x'], 0), max(win['y'], 0), win['x'] + win['w'], win['y'] + win['h'])


def link_points(box):
    import cv2
    import numpy
    pixels = numpy.array(grab()).astype(int)
    r, b = pixels[:, :, 0], pixels[:, :, 2]
    mask = (((b - r) > 60) & (b > 120) & (r < 150)).astype(numpy.uint8) * 255
    inside = numpy.zeros_like(mask)
    inside[box[1] + 30:box[3], box[0]:box[2]] = mask[box[1] + 30:box[3], box[0]:box[2]]
    grown = cv2.dilate(inside, numpy.ones((3, 9), numpy.uint8))
    found = []
    for contour in cv2.findContours(grown, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)[0]:
        x, y, w, h = cv2.boundingRect(contour)
        if 8 <= h <= 24 and 30 <= w <= 420:
            found.append((x + w // 2, y + h // 2))
    return sorted(found, key=lambda p: (p[1], p[0]))


def phase_about():
    restart('before About')
    box = about_dialog()
    nodes = capture('about', 'Help > About')
    inside = [n for n in visible(nodes) if box[0] <= centre(n)[0] <= box[2] and box[1] <= centre(n)[1] <= box[3]]
    set_clipboard('NOTHING-COPIED')
    copy = None
    for n in inside:
        if 'copy' in norm(n['name'] + n['desc']) and 'copyright' not in norm(n['name'] + n['desc']):
            copy = n
            break
    if copy:
        click(*centre(copy))
        time.sleep(2)
    elif COPY_ICON and icon_points(COPY_ICON, box):
        click(*icon_points(COPY_ICON, box)[0])
        time.sleep(2)
    else:
        log('ABOUT', 'no copy control found; trying just after the "Revision" line')
        point = ocr_find('Revision:', box) or ocr_find('Revision', box)
        if point:
            revision = [line for line in ocr_lines(grab().crop((0, point[1] - 10, 1920, point[1] + 10)), 3)]
            right = max((w[1] + w[3] / 2 for line in revision for w in line if w[1] < box[2]), default=point[0])
            click(int(right) + 18, point[1])
            time.sleep(2)
    text = clipboard()
    with open(os.path.join(OUT, 'about-clipboard.txt'), 'w', encoding='utf-8') as out:
        out.write(text)
    log('CLIPBOARD', repr(text))
    capture('about-after-copy', 'About > copy revision button')
    links = []
    for n in inside:
        text = label(n)
        if text and ('link' in n['role'].lower() or '<a ' in text or re.search(
                r'musescore\.|melopresto\.|www\.|https?:|privacy|licen|handbook|source', text, re.I)):
            links.append(n)
    # Also any word on screen that looks like a link.
    points = [(centre(n), label(n)) for n in links]
    for line in ocr_lines(grab(), 3):
        for word in line:
            if re.search(r'www\.|\.org|\.com|https?:|privacy', word[0], re.I) \
                    and box[0] <= word[1] <= box[2] and box[1] <= word[2] <= box[3]:
                points.append(((int(word[1]), int(word[2])), word[0]))
    # Link-coloured text inside the dialog, wherever it is.
    for point in link_points(box):
        if all(abs(point[0] - p[0][0]) > 30 or abs(point[1] - p[0][1]) > 8 for p in points):
            points.append((point, f'link-coloured text at {point}'))
    for point, text in points[:20]:
        before = len(urls())
        click(*point)
        time.sleep(3)
        log('ABOUTLINK', f'{text[:120]!r} -> {urls()[before:]}')
        SEEN_URLS[0] = len(urls())
        if not any('about' in w['title'].lower() for w in windows()):
            capture('about-link-result', f'About > click {text[:60]}')
            restart('about link left the dialog')
            box = about_dialog()
    close_dialogs()
    # Every Help item once, with the URL each one asks the system to open.
    restart('before Help items')
    items = menu_rows(open_menu(['Help']) or [])
    names = [label(n) for n in items]
    key('esc')
    for name in names:
        ensure_alive('help items')
        current = open_menu(['Help'])
        match = [n for n in (current or []) if label(n) == name]
        if not match:
            continue
        before = len(urls())
        click(*centre(match[0]))
        time.sleep(6)
        found = urls()[before:]
        capture('help-' + name, 'Help > ' + name)
        log('HELPURL', f'{name!r} -> {found}')
        with open(os.path.join(OUT, 'help-urls.tsv'), 'a', encoding='utf-8') as out:
            out.write(f"{name}\t{' '.join(found)}\n")
        if running() and not close_dialogs():
            restart('after Help > ' + name)


def right_click(point, what):
    before = tree()
    click(*point, button='right')
    time.sleep(1.8)
    after = tree()
    items = added(before, after)
    capture('context-' + what, 'context menu: ' + what, after, 0.2)
    log('CONTEXT', f'{what}: ' + ' | '.join(label(n) for n in menu_rows(items)))
    for name in [label(n) for n in menu_rows(items)]:
        match = [n for n in items if label(n) == name]
        start_tree = tree()
        move(*centre(match[0]))
        time.sleep(0.9)
        sub = added(start_tree, tree())
        if len(sub) >= 2:
            capture(f'context-{what}-{name}', f'context menu: {what} > {name}', settle=0.2)
            log('CONTEXT', f'{what} > {name}: ' + ' | '.join(label(n) for n in menu_rows(sub)))
    close_dialogs()


def blue_point(box):
    image = grab().crop(box)
    pixels = image.load()
    for y in range(0, image.height, 2):
        for x in range(0, image.width, 2):
            r, g, b = pixels[x, y]
            if b > 150 and r < 60 and 60 < g < 140:
                return (box[0] + x + 2, box[1] + y + 2)
    return None


def phase_context():
    restart('before context menus')
    ensure_score()
    select_note()
    w = main_window()
    right = (w['x'] + 450, w['y'] + 130, w['x'] + w['w'] - 60, w['y'] + w['h'] - 80)
    capture('context-start', 'score view before context menus')
    note = blue_point(right)
    if note:
        right_click(note, 'note')
        select_note()
    for word, dx, what in [('Flute', 0, 'instrument-name'), ('Flute', 400, 'measure'), ('Flute', 150, 'clef-area'),
                           ('Untitled score', 0, 'title-text'), ('Composer', 0, 'composer-text')]:
        ensure_score()
        point = ocr_find(word, right)
        if point:
            right_click((point[0] + dx, point[1]), what)
    right_click((right[2] - 40, right[3] - 40), 'empty-canvas')
    for word, what in [('Palettes', 'palettes-header'), ('Clefs', 'palette-category'), ('Dynamics', 'palette-dynamics'),
                       ('Properties', 'properties-tab'), ('Instruments', 'instruments-tab'), ('Layout', 'layout-tab'),
                       ('Untitled', 'score-tab'), ('Page view', 'status-view-mode'), ('Concert pitch', 'status-pitch'),
                       ('Playback', 'playback-toolbar')]:
        ensure_score()
        node = find_node(word, exact=False)
        point = centre(node) if node else ocr_find(word)
        if point:
            right_click(point, what)
    # Side panels, their add dialogs and the "..." menus.
    for word in ['Palettes', 'Instruments', 'Layout', 'Properties', 'Selection filter', 'History', 'Search']:
        ensure_score()
        if press(word, (w['x'], w['y'] + 60, w['x'] + 450, w['y'] + w['h'])):
            time.sleep(2)
            capture('panel-' + word, 'side panel ' + word)
    ensure_score()
    press('Palettes')
    time.sleep(1)
    for word in ['Add palettes', 'Add or remove', 'Add']:
        if press(word, (w['x'], w['y'] + 60, w['x'] + 450, w['y'] + w['h']), exact=False):
            time.sleep(3)
            capture('panel-add-palettes', 'Palettes > Add palettes')
            close_dialogs()
            break
    # Mixer and its sound selectors.
    ensure_score()
    key('F10')
    time.sleep(4)
    header = ocr_find('Mixer', (w['x'], w['y'] + w['h'] // 2, w['x'] + 300, w['y'] + w['h']))
    if header:
        drag(header[0] + 200, header[1] - 16, header[0] + 200, w['y'] + 250)
        time.sleep(3)
    nodes = capture('mixer', 'F10 mixer')
    scroll_pages('mixer', 'F10 mixer', (w['x'] + 5, w['y'] + 280, w['x'] + w['w'] - 5, w['y'] + w['h'] - 40), 8)
    for n in [n for n in visible(nodes) if label(n) and centre(n)[1] > w['y'] + w['h'] // 2
              and re.search(r'ms basic|muse|sound|fluid|reverb|input|output|audio|vst|fx', label(n), re.I)][:10]:
        before = tree()
        click(*centre(n))
        time.sleep(1.8)
        after = tree()
        items = added(before, after)
        if items:
            capture(f'mixer-{label(n)}', f'Mixer > {label(n)}', after, 0.2)
            log('MIXER', f'{label(n)!r}: ' + ' | '.join(label(i) for i in items)[:1500])
            for sub in menu_rows(items)[:8]:
                start_tree = tree()
                move(*centre(sub))
                time.sleep(1)
                if len(added(start_tree, tree())) >= 2:
                    capture(f'mixer-{label(n)}-{label(sub)}', f'Mixer > {label(n)} > {label(sub)}', settle=0.2)
            key('esc')
            key('esc')
            time.sleep(1)
    for word in ['MS Basic', 'Flute', 'Master']:
        point = ocr_find(word, (w['x'], w['y'] + w['h'] // 2, w['x'] + w['w'], w['y'] + w['h']))
        if point:
            click(*point)
            time.sleep(2)
            capture('mixer-click-' + word, 'Mixer > ' + word)
            right_click(point, 'mixer-' + word)
    key('F10')
    # Toolbar buttons that open popups: play settings, view settings and the like.
    ensure_score()
    nodes = tree()
    buttons = [n for n in visible(nodes) if 'button' in n['role'].lower() and label(n)
               and centre(n)[1] < w['y'] + 130 and re.search(
                   r'setting|playback|metronome|more|parts|view|zoom|custom|tempo|loop|workspace|add', label(n), re.I)]
    for n in buttons[:15]:
        ensure_score()
        before = tree()
        click(*centre(n))
        time.sleep(2)
        after = tree()
        if added(before, after):
            capture(f'toolbar-{label(n)}', f'toolbar button {label(n)}', after, 0.2)
        close_dialogs()
    ensure_score()
    if press('Publish', top_strip(110)):
        time.sleep(4)
        capture('publish-with-score', 'Publish tab with a score open')
        right_click((w['x'] + w['w'] // 2, w['y'] + 300), 'publish-view')
    press('Home', top_strip(110))
    time.sleep(2)
    press('Plugins', (w['x'], w['y'] + 60, w['x'] + 260, w['y'] + w['h']))
    time.sleep(3)
    for plugin in ['Color Notes', 'Courtesy Accidentals', 'Lilypond Lyrics', 'Mirror Intervals', 'Note Names',
                   'Retrograde', 'Tuning and temperaments']:
        point = ocr_find(plugin)
        if point:
            click(point[0], point[1] - 55)
            time.sleep(2)
            capture('plugin-' + plugin, 'Home > Plugins > ' + plugin, settle=0.3)
            key('esc')
            time.sleep(1)
    press('Scores', (w['x'], w['y'] + 60, w['x'] + 260, w['y'] + w['h']))
    # Home screen thumbnails.
    press('Home', top_strip(110))
    time.sleep(3)
    for word in ['New score', 'Untitled']:
        point = ocr_find(word)
        if point:
            right_click(point, 'home-' + word)


def phase_quit():
    restart('before quit')
    ensure_score()
    select_note()
    activate(main_window())
    key('ctrl+q')
    time.sleep(5)
    capture('quit-prompt', 'ctrl+q with an unsaved score')
    if not press("Don't save"):
        press('Discard')
    gone = wait(lambda: not running() and not windows(), 60)
    capture('after-quit', 'after quit')
    log('QUIT', 'process ended' if gone else 'still running 60 s after quit')


if PHASES == ['--dump-atspi']:
    dump_atspi()
    sys.exit(0)
requested = PHASES
PHASES_MENUS = [t.lower() for t in TOP_MENUS]
if any(p.startswith('menus:') for p in requested):
    PHASES_MENUS = [p for item in requested if item.startswith('menus:') for p in item[6:].lower().split('+')]
    requested = ['menus' if p.startswith('menus:') else p for p in requested]
everything = [('version', phase_version), ('start', phase_start), ('about', phase_about), ('home', phase_home),
              ('newscore', phase_newscore), ('preferences', phase_preferences), ('context', phase_context),
              ('menus', phase_menus), ('quit', phase_quit)]
failed = []
for name, action in everything:
    if name not in requested and 'all' not in requested:
        continue
    log('PHASE', name)
    try:
        if name not in ('version', 'start') and not running():
            start()
        action()
    except Exception as error:
        traceback.print_exc()
        log('PHASE-FAILED', f'{name}: {type(error).__name__}: {error}')
        failed.append(name)
        try:
            capture('phase-failed-' + name, name)
        except Exception:
            traceback.print_exc()
try:
    kill()
except Exception:
    traceback.print_exc()
for temporary in ['.screen.png', '.ocr.png', '.atspi.jsonl']:
    if os.path.exists(os.path.join(OUT, temporary)):
        os.remove(os.path.join(OUT, temporary))
log('DONE', f'{COUNTER[0]} captures; failed phases: {failed or "none"}')
