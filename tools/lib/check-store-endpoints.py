#!/usr/bin/env python3
"""Reject upstream cloud endpoints and module markers in binaries or packages."""

import mmap
from pathlib import Path
import re
import sys

ENCODINGS = ("ascii", "utf-16le", "utf-16be")
ENDPOINT_HOSTS = (
    "musescore.com",
    "audio.com",
    "customers-api.musehub.com",
    "customers-api-dev.musehub.com",
)
CLOUD_MARKERS = (
    "desktop.musescore.com",
    "api.audio.com",
    "OAuthHttpServerReplyHandler",
)


def contains_endpoint(binary, host):
    # Work on the original bytes. A string can be unaligned, contain mixed
    # case or end at a NUL. Avoid printing arbitrary content from the binary.
    for encoding in ENCODINGS:
        def literal(text):
            return re.escape(text.encode(encoding))

        char = {"ascii": b"[a-z0-9-]", "utf-16le": b"[a-z0-9-]\x00",
                "utf-16be": b"\x00[a-z0-9-]"}[encoding]
        pattern = (literal("http") + b"(?:" + literal("s") + b")?" + literal("://")
                   + b"(?:(?:" + char + b")+" + literal(".") + b")*" + literal(host)
                   + b"(?!" + char + b"|" + literal(".") + b")")
        if re.search(pattern, binary, re.IGNORECASE):
            return True
    return False


def contains_marker(binary, marker):
    for encoding in ENCODINGS:
        pattern = re.escape(marker.encode(encoding))
        if re.search(pattern, binary, re.IGNORECASE):
            return True
    return False


def iter_target_files(paths):
    for raw in paths:
        path = Path(raw)
        if not path.exists():
            raise FileNotFoundError(f"Path not found: {path}")
        if path.is_file():
            yield path
        elif path.is_dir():
            for child in sorted(path.rglob("*")):
                if child.is_symlink() or not child.is_file():
                    continue
                yield child
        else:
            raise ValueError(f"Unsupported path type: {path}")


def scan_paths(paths):
    found_hosts = set()
    found_markers = set()
    scanned = 0
    for target in iter_target_files(paths):
        if target.stat().st_size == 0:
            continue
        scanned += 1
        with target.open("rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as binary:
            for host in ENDPOINT_HOSTS:
                if host not in found_hosts and contains_endpoint(binary, host):
                    found_hosts.add(host)
            for marker in CLOUD_MARKERS:
                if marker not in found_markers and contains_marker(binary, marker):
                    found_markers.add(marker)
    return scanned, found_hosts, found_markers


def main(argv):
    if len(argv) < 2:
        print(f"usage: {argv[0]} <file-or-dir> [file-or-dir ...]", file=sys.stderr)
        return 2
    try:
        scanned, found_hosts, found_markers = scan_paths(argv[1:])
    except (FileNotFoundError, ValueError) as exc:
        print(f"FAIL: {exc}")
        return 1

    if scanned == 0:
        print("FAIL: no non-empty files found to scan")
        return 1

    failed = False
    for host in ENDPOINT_HOSTS:
        if host in found_hosts:
            print(f"FAIL: binary contains a {host} URL")
            failed = True
        else:
            print(f"PASS: binary contains no {host} URL")
    for marker in CLOUD_MARKERS:
        if marker in found_markers:
            print(f"FAIL: binary contains cloud marker {marker}")
            failed = True
        else:
            print(f"PASS: binary contains no cloud marker {marker}")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
