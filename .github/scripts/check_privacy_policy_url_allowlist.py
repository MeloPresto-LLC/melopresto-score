#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fail if Score sources build MuseScore's desktop privacy-policy URL.

Every user-facing privacy-policy link must use PRIVACY_POLICY_URL in
src/framework/global/productpolicy.h (https://www.melopresto.com/privacy/).

This is the D-045 URL-allowlist gate for the batch fixes. The full release
gate in ci/release-gate/ will generalize the pattern in U-23.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

CANONICAL_URL = "https://www.melopresto.com/privacy/"
POLICY_HEADER = "src/framework/global/productpolicy.h"
DENY_FRAGMENTS = (
    "desktop-privacy-policy",
    "/about/desktop-privacy-policy",
)
SKIP_DIR_NAMES = {".git", "thirdparty", "build", "builds", "__pycache__"}
SCAN_SUFFIXES = {".cpp", ".h", ".hpp", ".qml", ".cfg", ".mm"}
ALLOWLIST_PREFIXES = (
    ".github/scripts/check_privacy_policy_url_allowlist.py",
    ".github/scripts/fixtures/privacy_policy_url_bad/",
)


def repo_root_from(start: Path) -> Path:
    for candidate in [start, *start.parents]:
        if (candidate / "MELOPRESTO_VERSION").is_file():
            return candidate
    raise SystemExit("MELOPRESTO_VERSION not found")


def is_allowed_path(rel: str) -> bool:
    return any(rel == prefix or rel.startswith(prefix) for prefix in ALLOWLIST_PREFIXES)


def check_source(root: Path) -> list[str]:
    failures: list[str] = []
    policy = root / POLICY_HEADER
    if not policy.is_file():
        failures.append(f"missing {POLICY_HEADER}")
        return failures
    policy_text = policy.read_text(encoding="utf-8", errors="replace")
    if f'PRIVACY_POLICY_URL = "{CANONICAL_URL}"' not in policy_text:
        failures.append(
            f"{POLICY_HEADER} must define PRIVACY_POLICY_URL = {CANONICAL_URL!r}"
        )

    for path in (root / "src").rglob("*"):
        if not path.is_file() or path.suffix not in SCAN_SUFFIXES:
            continue
        parts = path.parts
        if any(part in SKIP_DIR_NAMES for part in parts):
            continue
        rel = path.relative_to(root).as_posix()
        if is_allowed_path(rel):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for fragment in DENY_FRAGMENTS:
            if fragment in text:
                failures.append(f"{rel}: forbidden privacy URL fragment {fragment!r}")
    return failures


def run_self_test(root: Path) -> int:
    fixture = root / ".github/scripts/fixtures/privacy_policy_url_bad"
    if not fixture.is_dir():
        print("missing privacy-policy URL mismatch fixture", file=sys.stderr)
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
    parser.add_argument("--source", action="store_true", help="scan the source tree")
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
        print("Privacy policy URL allowlist check failed:", file=sys.stderr)
        for item in failures:
            print(f"  {item}", file=sys.stderr)
        return 1
    print(f"Privacy policy URL allowlist check passed ({CANONICAL_URL})")
    return 0


if __name__ == "__main__":
    sys.exit(main())