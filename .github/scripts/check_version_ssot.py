#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fail if any Score version consumer disagrees with MELOPRESTO_VERSION.

The single definition is the top-level MELOPRESTO_VERSION file. CMake reads
that file into MELO_SCORE_APP_VERSION. This script checks source literals and,
when a built package is supplied, the package manifests and --version output.

Source-level allowlist (documented):
  - MELOPRESTO_VERSION itself
  - changelog and release-note documents:
      CHANGELOG*, NEWS*, docs/RELEASE.md, docs/release/**
  - this checker and its mismatch fixture

Third-party trees, translations, lockfiles and generated build directories
are skipped because they are not Score product-version definitions.
Untracked generated files, including the Flatpak MetaInfo produced from the
template, are skipped because the source check reads the committed tree.
"""
from __future__ import annotations

import argparse
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from xml.etree import ElementTree as ET

SKIP_DIR_NAMES = {
    ".git",
    "thirdparty",
    "build",
    "builds",
    "__pycache__",
}
SKIP_PATH_PARTS = (
    "/thirdparty/",
    "/share/locale/",
    "/.git/",
)
ALLOWLIST_PREFIXES = (
    "MELOPRESTO_VERSION",
    "CHANGELOG",
    "NEWS",
    "docs/RELEASE.md",
    "docs/release/",
    ".github/scripts/check_version_ssot.py",
    ".github/scripts/fixtures/version_ssot_mismatch/",
)
TEXT_SUFFIXES = {
    ".c", ".cc", ".cpp", ".h", ".hpp", ".cmake", ".txt", ".in", ".xml",
    ".yml", ".yaml", ".plist", ".rc", ".cfg", ".sh", ".ps1", ".py", ".md",
    ".qml", ".json", ".ini", ".desktop",
}


def repo_root_from(start: Path) -> Path:
    for candidate in [start, *start.parents]:
        if (candidate / "MELOPRESTO_VERSION").is_file():
            return candidate
    raise SystemExit("MELOPRESTO_VERSION not found")


def read_definition(root: Path) -> str:
    version = (root / "MELOPRESTO_VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", version):
        raise SystemExit(f"MELOPRESTO_VERSION must be major.minor.patch, got {version!r}")
    return version


def is_allowed(rel: str) -> bool:
    return any(rel == prefix or rel.startswith(prefix) for prefix in ALLOWLIST_PREFIXES)


def tracked_files(root: Path) -> set[str] | None:
    completed = subprocess.run(
        ["git", "ls-files"],
        cwd=root,
        capture_output=True,
        text=True,
        check=False,
    )
    if completed.returncode != 0:
        return None
    return set(completed.stdout.splitlines())


def should_skip(path: Path, root: Path) -> bool:
    rel = path.relative_to(root).as_posix()
    if any(part in SKIP_DIR_NAMES for part in path.parts):
        return True
    padded = f"/{rel}/"
    return any(part in padded for part in SKIP_PATH_PARTS)


def check_source(root: Path, version: str) -> list[str]:
    failures: list[str] = []
    literal = re.compile(rf"(?<![\d.]){re.escape(version)}(?![\d.])")
    four_part = re.compile(rf"(?<![\d.]){re.escape(version)}\.0(?![\d.])")
    tracked = tracked_files(root)
    for dirpath, dirnames, filenames in os.walk(root):
        current = Path(dirpath)
        dirnames[:] = [name for name in dirnames if name not in SKIP_DIR_NAMES]
        for filename in filenames:
            path = current / filename
            if should_skip(path, root):
                continue
            rel = path.relative_to(root).as_posix()
            if tracked is not None and rel not in tracked:
                continue
            if is_allowed(rel):
                continue
            if path.suffix.lower() not in TEXT_SUFFIXES and path.name not in {"CMakeLists.txt", "version.cmake"}:
                continue
            try:
                text = path.read_text(encoding="utf-8")
            except (UnicodeDecodeError, OSError):
                continue
            for lineno, line in enumerate(text.splitlines(), 1):
                if literal.search(line) or four_part.search(line):
                    failures.append(f"{rel}:{lineno}: hard-coded Score version literal {version}")
    cmake = (root / "version.cmake").read_text(encoding="utf-8")
    if "file(STRINGS \"${CMAKE_CURRENT_LIST_DIR}/MELOPRESTO_VERSION\" MELO_SCORE_APP_VERSION" not in cmake:
        failures.append("version.cmake: MELO_SCORE_APP_VERSION is not read from MELOPRESTO_VERSION")
    if "MUSE_UPSTREAM_BASE_VERSION" not in cmake:
        failures.append("version.cmake: upstream base version is not named MUSE_UPSTREAM_BASE_VERSION")
    return failures


def expect(failures: list[str], condition: bool, message: str) -> None:
    if not condition:
        failures.append(message)


def read_plist_versions(plist_path: Path) -> tuple[str, str]:
    info = plistlib.loads(plist_path.read_bytes())
    return str(info.get("CFBundleShortVersionString") or ""), str(info.get("CFBundleVersion") or "")


def run_version(binary: Path) -> str:
    env = os.environ.copy()
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    completed = subprocess.run(
        [str(binary), "--version"],
        check=False,
        capture_output=True,
        text=True,
        env=env,
        timeout=120,
    )
    output = (completed.stdout or "") + (completed.stderr or "")
    if completed.returncode != 0:
        raise SystemExit(f"--version failed for {binary}: {output}")
    return output


def windows_file_version(exe: Path) -> str:
    if sys.platform == "win32":
        completed = subprocess.run(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                f"(Get-Item -LiteralPath '{exe}').VersionInfo.ProductVersion",
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        value = (completed.stdout or "").strip()
        if value:
            return value
    data = exe.read_bytes()
    # VERSIONINFO strings are UTF-16LE. Look for the product version nearby.
    utf16 = data.decode("utf-16le", errors="ignore")
    match = re.search(r"ProductVersion\x00+([0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?)", utf16)
    if match:
        return match.group(1)
    return ""


def check_macos(path: Path, version: str) -> list[str]:
    failures: list[str] = []
    app = path
    tmp = None
    if path.suffix == ".dmg":
        tmp = Path(tempfile.mkdtemp(prefix="ssot-dmg-"))
        subprocess.run(["hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", str(tmp), str(path)], check=True)
        apps = list(tmp.glob("*.app"))
        if not apps:
            subprocess.run(["hdiutil", "detach", str(tmp)], check=False)
            raise SystemExit(f"no .app inside {path}")
        app = apps[0]
    try:
        plist = app / "Contents" / "Info.plist"
        short, bundle = read_plist_versions(plist)
        expect(failures, short == version, f"Info.plist CFBundleShortVersionString {short!r} != {version!r}")
        expect(failures, bundle == version, f"Info.plist CFBundleVersion {bundle!r} != {version!r}")
        binary = app / "Contents" / "MacOS" / "mscore"
        if binary.is_file():
            output = run_version(binary)
            expect(failures, version in output, f"--version output {output!r} does not contain {version}")
            expect(failures, "MeloPresto Score" in output, f"--version output {output!r} does not name MeloPresto Score")
    finally:
        if tmp is not None:
            subprocess.run(["hdiutil", "detach", str(tmp)], check=False)
            shutil.rmtree(tmp, ignore_errors=True)
    return failures


def check_msix(path: Path, version: str) -> list[str]:
    failures: list[str] = []
    expected_msix = f"{version}.0"
    with tempfile.TemporaryDirectory(prefix="ssot-msix-") as tmp:
        with zipfile.ZipFile(path) as archive:
            archive.extractall(tmp)
        manifest = Path(tmp) / "AppxManifest.xml"
        tree = ET.parse(manifest)
        identity = None
        for element in tree.getroot().iter():
            if element.tag.endswith("Identity"):
                identity = element
                break
        got = identity.get("Version") if identity is not None else ""
        expect(failures, got == expected_msix, f"AppxManifest Identity Version {got!r} != {expected_msix!r}")
        exes = list(Path(tmp).rglob("*.exe"))
        expect(failures, bool(exes), "MSIX contains no executable")
        if exes:
            product = windows_file_version(exes[0])
            expect(
                failures,
                product in {version, expected_msix},
                f"Windows version resource {product!r} != {version!r} or {expected_msix!r}",
            )
            try:
                output = run_version(exes[0])
                expect(failures, version in output, f"--version output {output!r} does not contain {version}")
            except (OSError, subprocess.TimeoutExpired, SystemExit) as exc:
                failures.append(f"MSIX --version check failed: {exc}")
    return failures


def check_snap(path: Path, version: str) -> list[str]:
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="ssot-snap-") as tmp:
        # unsquashfs refuses to write into an existing directory.
        extracted = Path(tmp) / "root"
        unpacked = subprocess.run(
            ["unsquashfs", "-d", str(extracted), str(path)],
            check=False,
            capture_output=True,
            text=True,
        )
        if unpacked.returncode != 0:
            failures.append(f"unsquashfs failed: {(unpacked.stdout or '') + (unpacked.stderr or '')}")
            return failures
        snap_yaml = extracted / "meta" / "snap.yaml"
        text = snap_yaml.read_text(encoding="utf-8")
        match = re.search(r"^version:\s*['\"]?([^'\"\n]+)", text, re.MULTILINE)
        got = match.group(1).strip() if match else ""
        expect(failures, got == version, f"snap version {got!r} != {version!r}")
        launcher = extracted / "score-launcher"
        binary = extracted / "bin" / "mscoreportable"
        target = launcher if launcher.is_file() else binary
        if target.is_file():
            env_output = subprocess.run(
                [str(target), "--version"],
                check=False,
                capture_output=True,
                text=True,
                env={**os.environ, "SNAP": str(extracted), "SNAP_USER_DATA": str(extracted), "QT_QPA_PLATFORM": "offscreen"},
                timeout=120,
            )
            output = (env_output.stdout or "") + (env_output.stderr or "")
            expect(failures, env_output.returncode == 0, f"snap --version failed: {output}")
            expect(failures, version in output, f"snap --version output {output!r} does not contain {version}")
            expect(failures, "MeloPresto Score" in output, f"snap --version output {output!r} does not name MeloPresto Score")
        else:
            failures.append("snap contains neither score-launcher nor bin/mscoreportable")
    return failures


def check_flatpak(path: Path, version: str) -> list[str]:
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="ssot-flatpak-") as tmp:
        # A .flatpak bundle is an OSTree archive; prefer an installed tree if given.
        root = path
        if path.is_file():
            subprocess.run(
                ["flatpak", "build-bundle", "--runtime-repo=", str(path), str(Path(tmp) / "unused")],
                check=False,
                capture_output=True,
            )
            # Fall back to extracting metainfo from the installed app when CI already installed it.
            installed = subprocess.run(
                ["flatpak", "info", "--user", "--show-location", "com.melopresto.score"],
                check=False,
                capture_output=True,
                text=True,
            )
            location = (installed.stdout or "").strip()
            if location:
                root = Path(location) / "files"
            else:
                failures.append(f"Flatpak bundle {path} is not installed; install it before the SSOT check")
                return failures
        metainfo_candidates = list(Path(root).rglob("com.melopresto.score.metainfo.xml"))
        expect(failures, bool(metainfo_candidates), "Flatpak metainfo file not found")
        if metainfo_candidates:
            tree = ET.parse(metainfo_candidates[0])
            releases = tree.getroot().find("releases")
            latest = ""
            if releases is not None:
                release = releases.find("release")
                if release is not None:
                    latest = release.get("version") or ""
            expect(failures, latest == version, f"Flatpak metainfo release {latest!r} != {version!r}")
        # The installed payload binary needs the Flatpak runtime libraries, so
        # --version must go through flatpak run rather than the host loader.
        completed = subprocess.run(
            ["flatpak", "run", "--user", "--env=QT_QPA_PLATFORM=offscreen", "com.melopresto.score", "--version"],
            check=False,
            capture_output=True,
            text=True,
            timeout=120,
        )
        output = (completed.stdout or "") + (completed.stderr or "")
        expect(failures, completed.returncode == 0, f"Flatpak --version failed: {output}")
        expect(failures, version in output, f"Flatpak --version output {output!r} does not contain {version}")
        expect(failures, "MeloPresto Score" in output, f"Flatpak --version output {output!r} does not name MeloPresto Score")
    return failures


def run_self_test(root: Path, version: str) -> int:
    fixture = root / ".github/scripts/fixtures/version_ssot_mismatch"
    if not fixture.is_dir():
        print("missing mismatch fixture", file=sys.stderr)
        return 1
    # The fixture pretends to be a package tree whose Info.plist disagrees.
    failures = []
    plist = fixture / "Info.plist"
    short, bundle = read_plist_versions(plist)
    expect(failures, short == version, f"fixture CFBundleShortVersionString {short!r} != {version!r}")
    expect(failures, bundle == version, f"fixture CFBundleVersion {bundle!r} != {version!r}")
    if not failures:
        print("self-test failed: mismatching fixture was accepted", file=sys.stderr)
        return 1
    print("self-test passed: mismatching fixture failed as required")
    for item in failures:
        print(f"  expected failure: {item}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", action="store_true", help="scan the source tree for hard-coded Score version literals")
    parser.add_argument("--self-test", action="store_true", help="require the mismatching fixture to fail")
    parser.add_argument("--macos", type=Path, help="built macOS .app or .dmg")
    parser.add_argument("--msix", type=Path, help="built MSIX package")
    parser.add_argument("--snap", type=Path, help="built Snap package")
    parser.add_argument("--flatpak", type=Path, help="installed Flatpak files tree or bundle")
    parser.add_argument("--root", type=Path, default=None)
    args = parser.parse_args()

    root = args.root.resolve() if args.root else repo_root_from(Path(__file__).resolve())
    version = read_definition(root)
    failures: list[str] = []

    if args.self_test:
        return run_self_test(root, version)
    if args.source:
        failures.extend(check_source(root, version))
    if args.macos:
        failures.extend(check_macos(args.macos, version))
    if args.msix:
        failures.extend(check_msix(args.msix, version))
    if args.snap:
        failures.extend(check_snap(args.snap, version))
    if args.flatpak:
        failures.extend(check_flatpak(args.flatpak, version))
    if not any([args.source, args.macos, args.msix, args.snap, args.flatpak]):
        parser.error("choose --source, --self-test, or a package check")

    if failures:
        print("Score version SSOT check failed:", file=sys.stderr)
        for item in failures:
            print(f"  {item}", file=sys.stderr)
        return 1
    print(f"Score version SSOT check passed for {version}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
