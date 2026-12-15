#!/usr/bin/env python3
"""Verify the Score licence and bundled third-party notice floor."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path


REQUIRED = {
    "LICENSE.txt": ("GNU GENERAL PUBLIC LICENSE",),
    "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/NOTICE": (
        "FDK AAC Codec",
        "Fraunhofer",
    ),
    # Android's MODULE_LICENSE_* convention uses an intentionally empty marker
    # file.  Its presence, together with the full NOTICE and METADATA files,
    # is the licence registration that the source tree actually carries.
    "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/MODULE_LICENSE_FRAUNHOFER": (),
    "src/framework/audio/thirdparty/fdk-aac/fdk-aac-2.0.3/METADATA": (
        "license_note",
        "FDK AAC",
        "Fraunhofer",
    ),
}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    root = args.root.resolve()
    failures: list[str] = []
    report: list[str] = []
    for relative, markers in REQUIRED.items():
        path = root / relative
        if not path.is_file():
            failures.append(f"missing required licence/notice file: {relative}")
            continue
        text = path.read_text(errors="replace")
        missing = [marker for marker in markers if marker.lower() not in text.lower()]
        if missing:
            failures.append(f"{relative} is missing markers: {', '.join(missing)}")
        else:
            report.append(f"PASS {relative}")
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text("\n".join(report + [f"FAIL {failure}" for failure in failures]) + "\n")
    for line in report:
        print(line)
    for failure in failures:
        print(f"ERROR: {failure}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
