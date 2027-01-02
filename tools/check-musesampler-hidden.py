#!/usr/bin/env python3
"""Fail if MeloPresto Score release paths can still expose MuseSampler UI."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def check_store_profile(profile_text: str) -> list[str]:
    errors: list[str] = []
    block_match = re.search(
        r"if \(MELO_SCORE_STORE_BUILD\)\n(.*?)# musesounds/MuseHub",
        profile_text,
        re.DOTALL,
    )
    if not block_match:
        errors.append("MeloScoreStoreProfile.cmake: missing MELO_SCORE_STORE_BUILD block")
        return errors
    block = block_match.group(1)
    if "MUSE_MODULE_MUSESAMPLER OFF CACHE BOOL" not in block or "FORCE)" not in block:
        errors.append(
            "MeloScoreStoreProfile.cmake: store builds must FORCE MUSE_MODULE_MUSESAMPLER OFF"
        )
    return errors


def check_macos_release(script_text: str) -> list[str]:
    if "-DMUSE_MODULE_MUSESAMPLER=OFF" not in script_text:
        return ["tools/release/macos-release.sh: direct-download macOS build must pass -DMUSE_MODULE_MUSESAMPLER=OFF"]
    return []


def check_help_menu(menu_text: str) -> list[str]:
    errors: list[str] = []
    body = menu_text[menu_text.index("bool AppMenuModel::isMuseSamplerModuleAdded() const"):].split("\n}\n", 1)[0]
    if "#ifdef MELO_SCORE_STORE_BUILD" not in body or "return false" not in body:
        errors.append("appmenumodel.cpp: isMuseSamplerModuleAdded must return false for store builds")
    if 'TranslatableString("appshell/menu/diagnostics", "&MuseSampler")' in menu_text:
        diag = menu_text[menu_text.index("MenuItem* AppMenuModel::makeDiagnosticsMenu()"):]
        muse_block = diag.split("&MuseSampler", 1)[0]
        if "isMuseSamplerModuleAdded()" not in muse_block.split("makeDiagnosticsMenu", 1)[1]:
            errors.append("appmenumodel.cpp: MuseSampler diagnostics submenu must stay behind isMuseSamplerModuleAdded()")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root: Path = args.root

    errors: list[str] = []
    errors.extend(check_store_profile(read(root / "MeloScoreStoreProfile.cmake")))
    errors.extend(check_macos_release(read(root / "tools/release/macos-release.sh")))
    errors.extend(check_help_menu(read(root / "src/appshell/qml/MuseScore/AppShell/appmenumodel.cpp")))

    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        return 1

    print("MuseSampler UI suppression checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())