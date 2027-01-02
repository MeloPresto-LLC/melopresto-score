#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate Flatpak MetaInfo from MELOPRESTO_VERSION."""
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
VERSION = (ROOT / "MELOPRESTO_VERSION").read_text(encoding="utf-8").strip()
TEMPLATE = HERE / "com.melopresto.score.metainfo.xml.in"
OUTPUT = HERE / "com.melopresto.score.metainfo.xml"


def main() -> None:
    if not VERSION:
        raise SystemExit("MELOPRESTO_VERSION is empty")
    text = TEMPLATE.read_text(encoding="utf-8")
    if "@MELO_SCORE_APP_VERSION@" not in text:
        raise SystemExit("MetaInfo template is missing @MELO_SCORE_APP_VERSION@")
    OUTPUT.write_text(text.replace("@MELO_SCORE_APP_VERSION@", VERSION), encoding="utf-8")
    print(f"wrote {OUTPUT} for {VERSION}")


if __name__ == "__main__":
    main()
