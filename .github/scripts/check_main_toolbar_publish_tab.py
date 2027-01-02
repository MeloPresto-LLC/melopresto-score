#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fail if the main toolbar still shows a Publish tab for local print/export.

The musescore://publish page is the local print and export view. The main
toolbar tab that opens it must read Export or Share, not the leftover Publish
label (D-077).
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

MAINTOOLBAR = Path("src/appshell/qml/MuseScore/AppShell/maintoolbarmodel.cpp")
ALLOWED_TITLES = frozenset({"Export", "Share"})
PUBLISH_TAB = re.compile(
    r"""buildItem\s*\(\s*muse::qtrc\s*\(\s*"appshell"\s*,\s*"([^"]+)"\s*\)\s*,\s*PUBLISH_PAGE""",
)


def repo_root_from(start: Path) -> Path:
    for candidate in [start, *start.parents]:
        if (candidate / "MELOPRESTO_VERSION").is_file():
            return candidate
    raise SystemExit("MELOPRESTO_VERSION not found")


def check_source(root: Path) -> list[str]:
    failures: list[str] = []
    path = root / MAINTOOLBAR
    if not path.is_file():
        failures.append(f"missing {MAINTOOLBAR.as_posix()}")
        return failures

    text = path.read_text(encoding="utf-8", errors="replace")
    match = PUBLISH_TAB.search(text)
    if not match:
        return failures

    title = match.group(1)
    if title == "Publish":
        failures.append(
            f"{MAINTOOLBAR.as_posix()}: main toolbar tab for PUBLISH_PAGE must not read Publish"
        )
    elif title not in ALLOWED_TITLES:
        failures.append(
            f"{MAINTOOLBAR.as_posix()}: main toolbar tab for PUBLISH_PAGE must read "
            f"Export or Share, not {title!r}"
        )
    return failures


def run_self_test(root: Path) -> int:
    fixture = root / ".github/scripts/fixtures/main_toolbar_publish_tab_bad"
    if not fixture.is_dir():
        print("missing main-toolbar Publish-tab bad fixture", file=sys.stderr)
        return 1
    failures = check_source(fixture)
    if not failures:
        print("self-test failed: mismatching fixture was accepted", file=sys.stderr)
        return 1
    print("self-test passed: mismatching fixture failed as required")
    for item in failures:
        print(f"  expected failure: {item}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", action="store_true", help="scan maintoolbarmodel.cpp")
    parser.add_argument("--self-test", action="store_true", help="require the bad fixture to fail")
    parser.add_argument("--root", type=Path, default=None)
    args = parser.parse_args()
    root = args.root.resolve() if args.root else repo_root_from(Path(__file__).resolve())

    if args.self_test:
        return run_self_test(root)

    if not args.source:
        parser.error("choose --source or --self-test")

    failures = check_source(root)
    if failures:
        for item in failures:
            print(item, file=sys.stderr)
        return 1

    print("main toolbar Publish-tab checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())