#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run a test command and fail if it wrote outside its temporary directory.

Usage: check-test-writes.py -- COMMAND [ARG ...]

Watches the checkout (build tree included) for new or changed files, and the
home directory for new visible entries.
"""
import os
from pathlib import Path
import subprocess
import sys

# Written by the test runners themselves, not by the tests.
# gtest's XML report "test-results" is a file or a directory, depending on the form of --gtest_output.
RUNNER_ENTRIES = {"Testing", "test-results", "__pycache__", ".git"}
# Per-user application data, which the platform creates on first use.
PLATFORM_HOME_ENTRIES = {"Library", "AppData"}


def snapshot(root):
    files = {}
    for folder, dirs, names in os.walk(root):
        dirs[:] = [name for name in dirs if name not in RUNNER_ENTRIES]
        for name in [n for n in names if n not in RUNNER_ENTRIES] + dirs:
            path = os.path.join(folder, name)
            info = os.lstat(path)
            # A directory's time changes with its contents, which are listed anyway.
            files[path] = None if name in dirs else (info.st_mtime_ns, info.st_size)
    return files


def home_entries(home):
    return {entry.name for entry in Path(home).iterdir()
            if not entry.name.startswith(".") and entry.name not in PLATFORM_HOME_ENTRIES}


def run(command, root, home):
    before, before_home = snapshot(root), home_entries(home)
    status = subprocess.call(command)
    written = sorted(path for path, state in snapshot(root).items()
                     if path not in before or before[path] != state)
    written += sorted(os.path.join(home, name) for name in home_entries(home) - before_home)
    for path in written:
        print(f"error: written outside the test output directory: {path}", file=sys.stderr)
    return status or (1 if written else 0)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "--":
        sys.exit(__doc__)
    sys.exit(run(sys.argv[2:], os.getcwd(), str(Path.home())))
