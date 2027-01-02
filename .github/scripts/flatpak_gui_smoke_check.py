#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Validate MeloPresto Score Flatpak GUI smoke logs and process exit codes."""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

PAINT_OK = "No problems detected with graphics api"
SOFTWARE_STARTUP = "Using graphics api:"
GRAPHICS_FAILURE = "Detected problems with graphics api"

QML_ERROR_PATTERNS = (
    re.compile(r"QQmlApplicationEngine failed to load", re.I),
    re.compile(r"Type\s+\S+\s+unavailable", re.I),
    re.compile(r"module\s+\"[^\"]+\"\s+is not installed", re.I),
    re.compile(r"Failed to load Style for", re.I),
)

# timeout(1) exit codes: 124 SIGTERM window elapsed, 137 child SIGKILL (128+9).
ALLOWED_EXIT_CODES = {0, 124, 137}


def read_log(path: Path) -> str:
    if not path.is_file():
        return ""
    return path.read_text(encoding="utf-8", errors="replace")


def qml_errors(text: str) -> list[str]:
    hits: list[str] = []
    for pattern in QML_ERROR_PATTERNS:
        for match in pattern.finditer(text):
            hits.append(match.group(0))
    return hits


def paint_ok(text: str) -> bool:
    if PAINT_OK in text:
        return True
    if SOFTWARE_STARTUP in text and GRAPHICS_FAILURE not in text:
        # Software Quick backend skips GraphicsApiProvider::listen; startup lines
        # still prove the GUI stack initialized without a QML fault.
        return True
    return False


def probe_log(text: str) -> int:
    """Return 0 when ready, 2 on fatal log errors, 1 when not ready yet."""
    errors = qml_errors(text)
    if errors:
        return 2
    if paint_ok(text):
        return 0
    return 1


def validate_log(text: str) -> list[str]:
    failures: list[str] = []
    errors = qml_errors(text)
    if errors:
        failures.append("QML load errors: " + "; ".join(errors))
    if not paint_ok(text):
        failures.append(
            "missing GUI readiness marker "
            f"({PAINT_OK!r} or {SOFTWARE_STARTUP!r} without graphics failure)"
        )
    return failures


def validate_exit_code(code: int, text: str) -> list[str]:
    if paint_ok(text):
        if code not in ALLOWED_EXIT_CODES:
            failures = [f"unexpected exit code {code} after GUI readiness"]
        else:
            failures = []
        return failures
    if code == 0:
        return ["process exited 0 before GUI readiness marker appeared"]
    if code in ALLOWED_EXIT_CODES:
        return ["timeout before GUI readiness marker appeared"]
    return [f"unexpected exit code {code}"]


def run_self_test(root: Path) -> int:
    fixture_dir = root / ".github/scripts/fixtures/flatpak_gui_smoke"
    cases = [
        ("healthy_opengl.log", 124, True),
        ("healthy_software.log", 137, True),
        ("healthy_early_exit.log", 0, True),
        ("qml_failure.log", 124, False),
        ("no_marker_timeout.log", 124, False),
        ("bad_exit.log", 1, False),
    ]
    for name, code, should_pass in cases:
        text = read_log(fixture_dir / name)
        failures = validate_log(text) + validate_exit_code(code, text)
        ok = not failures
        if ok != should_pass:
            print(
                f"self-test failed on {name}: expected pass={should_pass}, got {failures}",
                file=sys.stderr,
            )
            return 1
    print("self-test passed: Flatpak GUI smoke fixtures behaved as required")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, help="flatpak-gui.log path")
    parser.add_argument("--exit-code", type=int, help="flatpak run exit code")
    parser.add_argument("--probe", action="store_true", help="poll mode: 0 ready, 1 wait, 2 fatal")
    parser.add_argument("--self-test", action="store_true", help="run negative fixtures")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    if args.self_test:
        return run_self_test(root)

    if not args.log:
        parser.error("--log is required unless --self-test")

    text = read_log(args.log)
    if args.probe:
        return probe_log(text)

    failures = validate_log(text)
    if args.exit_code is not None:
        failures.extend(validate_exit_code(args.exit_code, text))

    if failures:
        for line in failures:
            print(line, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())