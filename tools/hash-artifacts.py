#!/usr/bin/env python3
"""Write deterministic SHA-256 lines for files in an artifact directory."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = args.root.resolve()
    files = sorted(path for path in root.rglob("*") if path.is_file() and path != args.output.resolve())
    if not files:
        raise SystemExit(f"no artifact files under {root}")
    lines = []
    for path in files:
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        lines.append(f"{digest}  {path.relative_to(root)}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text("\n".join(lines) + "\n")
    print(f"hashed {len(files)} artifact(s) into {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
