#!/usr/bin/env python3
"""Verify that Score's SVG export keeps Melo staff guides past the first bar."""
import argparse
from collections import defaultdict
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

SATB = Path(__file__).resolve().parents[2] / "src/engraving/tests/melostaff_data/m9-satb-hymn.mscx"


def coordinates(el):
    return [float(value) for value in el.attrib["points"].replace(",", " ").split()]


def check(svg):
    """The unchanging Do-lines of our SATB fixture must span the whole system."""
    rows = defaultdict(list)
    bars = []
    for el in ET.parse(svg).getroot().iter():
        if "points" not in el.attrib:
            continue
        if el.get("class") == "BarLine":
            bars.extend(coordinates(el)[::2])
        if el.get("class") == "StaffLines" and el.get("stroke") == "#e03030":
            left, y, right, end_y = coordinates(el)
            if y != end_y or right <= left:
                raise ValueError(f"Invalid horizontal Do-line in {svg}: {el.attrib}")
            rows[y].append((left, right))
    if not rows or len(set(bars)) < 3:
        raise ValueError(f"Expected a multi-bar Melo score with visible red Do-lines: {svg}")
    for y, intervals in rows.items():
        intervals.sort()
        for (_, end), (start, _) in zip(intervals, intervals[1:]):
            if abs(start - end) > 0.1:
                raise ValueError(f"Discontinuous guide at {y}: {end} to {start}")
        if intervals[-1][1] < max(bars) - 0.1:
            raise ValueError(f"Guide at {y} ends before the final barline: {intervals[-1][1]} < {max(bars)}")
    return len(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True, help="MeloPresto Score executable")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="melo-svg-staff-lines-") as work:
        folder = Path(work)
        score = ET.parse(SATB)
        style = score.find("./Score/Style")
        if style is None:
            style = ET.SubElement(score.find("./Score"), "Style")
        for name, value in (("pageWidth", 20), ("pagePrintableWidth", 19), ("lastSystemFillLimit", 0)):
            setting = style.find(name)
            if setting is None:
                setting = ET.SubElement(style, name)
            setting.text = str(value)
        for measure in score.findall("./Score/Staff/Measure"):
            for line_break in measure.findall("./LayoutBreak"):
                measure.remove(line_break)
        source = folder / "control.mscx"
        score.write(source, encoding="utf-8", xml_declaration=True)
        subprocess.run([str(args.executable.resolve()), "-o", str(folder / "control.svg"), str(source)],
                       check=True, timeout=120)
        pages = sorted(folder.glob("control*.svg"))
        if len(pages) != 1:
            raise ValueError(f"Expected one page for the SATB fixture, got {len(pages)}")
        print(f"PASS: {check(pages[0])} Do-lines reach the final barline")


if __name__ == "__main__":
    main()
