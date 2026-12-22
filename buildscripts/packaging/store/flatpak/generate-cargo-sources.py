#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate a flatpak-builder offline Cargo sources JSON from Cargo.lock files.

Produces the same archive + .cargo-checksum.json + config.toml source entries
as flatpak-cargo-generator, using only the Python standard library so it can
run in any CI container or local checkout without extra packages.

Covers all three Rust Cargo.lock files built by MeloPresto Score:
  1. <kernel-root>/Libraries/melo/Cargo.lock  (melo-musescore-bridge)
  2. src/engraving/melo/score-link/Cargo.lock (melo-score-link)
  3. src/engraving/melo/score-usb/Cargo.lock  (melo-score-usb)
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

CRATES_IO_SOURCE = "registry+https://github.com/rust-lang/crates.io-index"
CRATES_IO_DOWNLOAD_URL = "https://static.crates.io/crates/{name}/{name}-{version}.crate"


def parse_cargo_lock(path: Path) -> list[dict[str, str]]:
    """Parse [[package]] entries from a Cargo.lock file."""
    raw = path.read_bytes()
    try:
        import tomllib  # Python 3.11+

        data = tomllib.loads(raw.decode("utf-8"))
        packages = data.get("package", [])
        if not isinstance(packages, list):
            raise ValueError(f"{path}: unexpected Cargo.lock structure")
        return packages
    except ModuleNotFoundError:
        pass

    # Fallback parser for Python < 3.11 (handles standard Cargo.lock v3/v4).
    text = raw.decode("utf-8")
    packages: list[dict[str, str]] = []
    current: dict[str, str] | None = None
    in_pkg = False
    for line in text.splitlines():
        stripped = line.strip()
        if stripped == "[[package]]":
            if current is not None:
                packages.append(current)
            current = {}
            in_pkg = True
            continue
        if stripped.startswith("[") and stripped != "[[package]]":
            if current is not None:
                packages.append(current)
                current = None
            in_pkg = False
            continue
        if not in_pkg or current is None:
            continue
        match = re.match(r'^([a-zA-Z0-9_-]+)\s*=\s*"([^"]*)"$', stripped)
        if match:
            current[match.group(1)] = match.group(2)
    if current is not None:
        packages.append(current)
    return packages


def collect_crates(lockfiles: list[Path]) -> dict[tuple[str, str], str]:
    """Collect deduplicated (name, version) -> sha256 crates.io entries."""
    crates: dict[tuple[str, str], str] = {}
    for lockfile in lockfiles:
        if not lockfile.is_file():
            raise SystemExit(f"ERROR: Cargo.lock not found: {lockfile}")
        for pkg in parse_cargo_lock(lockfile):
            source = pkg.get("source")
            if not source:
                # Workspace / local path crate; provided by the dir sources.
                continue
            name = pkg.get("name")
            version = pkg.get("version")
            if not name or not version:
                raise SystemExit(f"ERROR: {lockfile}: package entry missing name or version")
            if source != CRATES_IO_SOURCE:
                raise SystemExit(
                    f"ERROR: {lockfile}: unsupported non-crates.io source for "
                    f"{name} {version}: {source}"
                )
            checksum = pkg.get("checksum")
            if not checksum or not re.fullmatch(r"[0-9a-fA-F]{64}", checksum):
                raise SystemExit(
                    f"ERROR: {lockfile}: missing or invalid sha256 checksum for "
                    f"{name} {version}"
                )
            key = (name, version)
            existing = crates.get(key)
            if existing is not None and existing != checksum:
                raise SystemExit(
                    f"ERROR: checksum mismatch for {name} {version}: "
                    f"{existing} vs {checksum} ({lockfile})"
                )
            crates[key] = checksum
    return crates


def build_sources(crates: dict[tuple[str, str], str], vendor_dir: str) -> list[dict[str, str]]:
    """Build flatpak-builder source objects for all crates plus cargo config."""
    sources: list[dict[str, str]] = []
    for name, version in sorted(crates.keys()):
        checksum = crates[(name, version)]
        dest = f"{vendor_dir}/{name}-{version}"
        sources.append(
            {
                "type": "archive",
                "archive-type": "tar-gzip",
                "url": CRATES_IO_DOWNLOAD_URL.format(name=name, version=version),
                "sha256": checksum,
                "dest": dest,
            }
        )
        sources.append(
            {
                "type": "inline",
                "contents": json.dumps({"package": checksum, "files": {}}, sort_keys=True),
                "dest": dest,
                "dest-filename": ".cargo-checksum.json",
            }
        )

    cargo_config = (
        "[source.crates-io]\n"
        'replace-with = "vendored-sources"\n'
        "\n"
        "[source.vendored-sources]\n"
        f'directory = "{vendor_dir}"\n'
    )
    sources.append(
        {
            "type": "inline",
            "contents": cargo_config,
            "dest": "cargo",
            "dest-filename": "config.toml",
        }
    )
    return sources


def main() -> int:
    here = Path(__file__).resolve().parent
    repo_root = here.parents[3]

    parser = argparse.ArgumentParser(
        description="Generate flatpak-builder offline Cargo sources JSON from Score and Kernel Cargo.lock files."
    )
    parser.add_argument(
        "--kernel-root",
        type=Path,
        default=repo_root / "melo-kernel",
        help="Path to the pinned MeloPresto Kernel checkout (default: <repo>/melo-kernel)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=here / "cargo-sources.json",
        help="Output JSON path (default: buildscripts/packaging/store/flatpak/cargo-sources.json)",
    )
    parser.add_argument(
        "--score-only",
        action="store_true",
        help="Read only Score's own Cargo.lock files (for metadata linting when melo-kernel is absent)",
    )
    args = parser.parse_args()

    lockfiles = [
        repo_root / "src/engraving/melo/score-link/Cargo.lock",
        repo_root / "src/engraving/melo/score-usb/Cargo.lock",
    ]
    if not args.score_only:
        lockfiles.insert(0, args.kernel_root / "Libraries/melo/Cargo.lock")

    crates = collect_crates(lockfiles)
    sources = build_sources(crates, vendor_dir="cargo/vendor")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(sources, indent=4) + "\n", encoding="utf-8")
    print(
        f"Wrote {args.output} ({len(crates)} unique crates from {len(lockfiles)} Cargo.lock file(s))"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
