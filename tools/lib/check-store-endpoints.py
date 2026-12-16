#!/usr/bin/env python3
"""Reject upstream endpoints in narrow strings and Qt's UTF-16 literals."""

import mmap
import re
import sys


def contains_endpoint(binary, host):
    # Work on the original bytes. A string can be unaligned, contain mixed
    # case or end at a NUL. Avoid printing arbitrary content from the binary.
    for encoding in ("ascii", "utf-16le", "utf-16be"):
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


if __name__ == "__main__":
    failed = False
    with open(sys.argv[1], "rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as binary:
        for host in ("musescore.com", "audio.com"):
            if contains_endpoint(binary, host):
                print(f"FAIL: binary contains a {host} URL")
                failed = True
            else:
                print(f"PASS: binary contains no {host} URL")
    sys.exit(int(failed))
