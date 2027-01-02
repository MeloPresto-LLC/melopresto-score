# Branding check for MeloPresto Score packages. A screen or version output fails
# if it shows the upstream application name, an upstream version number, cloud
# wording or a cloud icon. Only the required attribution, licence and credits
# text in the About dialog is exempt.
#
# Used by the live window checks, and by hand on a folder of screenshots:
#   python score_branding.py <MusescoreIcon.ttf> <folder>
# The folder holds NAME.png screenshots, each with its text in NAME.txt.
import glob
import os
import re
import sys

PATTERNS = [
    ('upstream name', r'muse ?score[ -]?studio'),
    ('upstream version', r'(?<![\d.])4\.\d{1,2}\.\d{1,2}(?![\d.])'),
    ('upstream version', r'(?:version|studio|muse ?score)\D{0,12}(?<![\d.])4\.\d'),
    ('cloud wording', r'cloud'),
    ('cloud wording', r'muse ?score ?\. ?com'),
    ('cloud wording', r'audio ?\. ?com'),
    ('cloud wording', r'publish(?:ed)? (?:online|to )'),
    ('cloud wording', r'share[ds]? (?:online|audio|on audio)'),
    ('cloud wording', r'online scores'),
    ('cloud wording', r'score manager'),
    ('cloud wording', r'\bsign(?:ed)?[ -]?(?:in|up)\b(?!ature)'),
    ('cloud wording', r'\blog[ -]?in\b'),
    ('cloud wording', r'\baccounts?\b'),
]
# Lines of the About dialog that carry the required attribution, licence and credits.
EXEMPT_IN_ABOUT = r'based on muse ?score|copyright|muse ?score limited|general public|licen[sc]e|privacy'
# Icons of the interface font that stand for the cloud, an online service or an account.
ICONS = {'CLOUD_FILE': 0xEF25, 'ACCOUNT': 0xEF99, 'CLOUD': 0xF435,
         'SHARE_AUDIO': 0xF44F, 'CLOUD_FILL': 0xF454, 'MUSESCORE_COM_LOGO': 0xF4A0,
         'AUDIO_COM_LOGO': 0xF4A2}
ICON_THRESHOLD = 0.90


def text_hits(name, text):
    about = name.startswith('15-about')
    hits = []
    for line in text.lower().splitlines():
        if about and re.search(EXEMPT_IN_ABOUT, line):
            continue
        for kind, pattern in PATTERNS:
            if re.search(pattern, line):
                hits.append(f'{name}: {kind}: {line.strip()!r}')
    return hits


def templates(font_path):
    import numpy
    from PIL import Image, ImageDraw, ImageFont
    made = []
    for name, code in ICONS.items():
        for size in range(14, 33):
            font = ImageFont.truetype(font_path, size)
            left, top, right, bottom = font.getbbox(chr(code))
            if right - left < 8 or bottom - top < 6:
                continue
            image = Image.new('L', (right - left + 4, bottom - top + 4), 255)
            ImageDraw.Draw(image).text((2 - left, 2 - top), chr(code), font=font, fill=0)
            made.append((name, numpy.array(image)))
    if not made:
        raise RuntimeError('no icon templates rendered from ' + font_path)
    return made


def icon_hits(name, path, made):
    import cv2
    screen = cv2.imread(path, cv2.IMREAD_GRAYSCALE)
    best = {}
    for icon, template in made:
        if template.shape[0] > screen.shape[0] or template.shape[1] > screen.shape[1]:
            continue  # a one-line menu is smaller than the larger icons
        scores = cv2.matchTemplate(screen, template, cv2.TM_CCOEFF_NORMED)
        _, score, _, where = cv2.minMaxLoc(scores)
        if score >= ICON_THRESHOLD and score > best.get(icon, (0, None))[0]:
            best[icon] = (score, where)
    return [f'{name}: cloud icon {icon} at {where} (match {score:.2f})' for icon, (score, where) in best.items()]


def scan(font_path, folder):
    """Returns (screens checked, hits). Every screenshot must have its text."""
    made = templates(font_path)
    hits, count = [], 0
    for text_path in sorted(glob.glob(os.path.join(folder, '*.txt'))):
        name = os.path.basename(text_path)[:-4]
        image = text_path[:-4] + '.png'
        if not (os.path.exists(image) or name.startswith('00-version')):
            continue
        with open(text_path, encoding='utf-8', errors='replace') as source:
            hits += text_hits(name, source.read())
        if os.path.exists(image):
            hits += icon_hits(name, image, made)
        count += 1
    return count, hits


if __name__ == '__main__':
    checked, found = scan(sys.argv[1], sys.argv[2])
    print(f'screens and outputs checked: {checked}')
    print('\n'.join(found) or 'no hits')
    sys.exit(1 if found or not checked else 0)
