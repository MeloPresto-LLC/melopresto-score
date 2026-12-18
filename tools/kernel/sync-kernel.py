#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fetch the pinned Kernel or verify an existing checkout without changing it."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys


SCORE = Path(__file__).resolve().parents[2]


def read_pin():
    pin = json.loads((SCORE / "kernel-pin.json").read_text(encoding="utf-8"))
    if not isinstance(pin, dict) or set(pin) != {"repository", "branch", "sha"}:
        raise ValueError("expected repository, branch and sha in kernel-pin.json")
    if pin["repository"] != "MeloPresto-LLC/melopresto" or pin["branch"] != "main":
        raise ValueError("expected the public MeloPresto Kernel on main in kernel-pin.json")
    if not isinstance(pin["sha"], str) or not re.fullmatch("[0-9a-f]{40}", pin["sha"]):
        raise ValueError("expected a full lowercase 40-hex sha in kernel-pin.json")
    return pin


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], text=True).strip()


def require_clean(root):
    if git(root, "status", "--porcelain", "--untracked-files=no"):
        raise ValueError(f"Kernel has tracked changes at {root}")


def sync(root, pin):
    url = f"https://github.com/{pin['repository']}.git"
    root.mkdir(parents=True, exist_ok=True)
    fresh = not any(root.iterdir())
    if fresh:
        git(root, "init", "--quiet")
        git(root, "remote", "add", "origin", url)
    elif not (root / ".git").exists() or git(root, "config", "--get", "remote.origin.url") != url:
        raise ValueError(f"refusing to switch an unrelated checkout at {root}")
    require_clean(root)
    # Fetch the exact object, even if main has advanced. Never reset local work.
    shallow = fresh or git(root, "rev-parse", "--is-shallow-repository") == "true"
    depth = ["--depth=1"] if shallow else []
    git(root, "fetch", "--no-tags", *depth, "origin", pin["sha"])
    git(root, "checkout", "--detach", "--no-overwrite-ignore", pin["sha"])


def verify(root, pin):
    if not (root / ".git").exists():
        raise ValueError(f"no Kernel checkout at {root}. Run tools/kernel/sync-kernel.py sync first")
    actual = git(root, "rev-parse", "HEAD")
    if actual != pin["sha"]:
        raise ValueError(f"Kernel SHA mismatch at {root}: expected {pin['sha']}, found {actual}")
    require_clean(root)
    print(f"Verified Kernel {actual} at {root}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("sync", "verify"))
    parser.add_argument("--root", type=Path, default=os.environ.get("MELO_ROOT") or SCORE / "melo-kernel",
                        help="Kernel checkout (default: MELO_ROOT or melo-kernel under Score)")
    args = parser.parse_args()
    root = args.root.resolve()
    pin = read_pin()
    if args.action == "sync":
        sync(root, pin)
    verify(root, pin)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"Kernel check failed: {error}")
