#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Local and CI checks for the Flathub Flatpak packaging metadata:
#   - the manifest parses as YAML (or JSON, if a .json manifest is used)
#   - the app ID is consistent across the manifest, the MetaInfo file, the
#     desktop file name, and the MetaInfo <launchable>/<provides> entries
#   - the MetaInfo carries no developer-preview or candidate wording, declares
#     GPL-3.0-only, and marks the current MELOPRESTO_VERSION release as type="stable"
#   - the manifest forbids build-time --share=network and runtime --device=all,
#     requires offline Cargo vendoring and licence installation
#   - the desktop file passes desktop-file-validate, if installed
#   - the MetaInfo file passes appstreamcli validate, if installed
#   - the manifest and MetaInfo pass flatpak-builder-lint, if installed
#
# External CLI tools that are not installed are skipped with a clear message;
# installed tools and all Python policy checks are fatal on error.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/generate-metainfo.py"
manifest="$here/com.melopresto.score.yml"
metainfo="$here/com.melopresto.score.metainfo.xml"
desktop="$here/com.melopresto.score.desktop"
cargo_gen="$here/generate-cargo-sources.py"

for f in "$manifest" "$metainfo" "$desktop" "$cargo_gen"; do
    if [[ ! -f "$f" ]]; then
        echo "FAIL: expected file not found: $f" >&2
        exit 1
    fi
done

failures=0
fail() { echo "FAIL: $1" >&2; failures=$((failures + 1)); }
pass() { echo "PASS: $1"; }

# --- Manifest & MetaInfo policy checks --------------------------------------
policy_output="$(python3 - "$manifest" "$metainfo" "$desktop" "$here/../../../../MELOPRESTO_VERSION" <<'PYEOF'
import re
import sys
import xml.etree.ElementTree as ET

manifest_path, metainfo_path, desktop_path, version_path = sys.argv[1:5]
with open(version_path, encoding="utf-8") as fh:
    expected_version = fh.read().strip()

def emit(kind: str, msg: str) -> None:
    print(f"{kind}: {msg}")

try:
    import yaml
    with open(manifest_path, encoding="utf-8") as fh:
        manifest = yaml.safe_load(fh)
    emit("PASS", "manifest parses as YAML")
except ImportError:
    emit("SKIP", "PyYAML not installed; manifest YAML syntax and structure checks skipped")
    manifest = None
except Exception as exc:  # noqa: BLE001
    emit("FAIL", f"manifest is not valid YAML/JSON ({exc})")
    manifest = None

expected_id = "com.melopresto.score"
expected_desktop = f"{expected_id}.desktop"

if manifest is not None:
    app_id = manifest.get("app-id") or manifest.get("id")
    if app_id == expected_id:
        emit("PASS", f"manifest app-id is {expected_id}")
    else:
        emit("FAIL", f"manifest app-id is '{app_id}', expected {expected_id}")

    finish_args = manifest.get("finish-args") or []
    if "--device=all" in finish_args:
        emit("FAIL", "manifest finish-args must not contain --device=all")
    else:
        emit("PASS", "manifest finish-args does not contain --device=all")

    for required_arg in ("--device=dri", "--socket=pulseaudio", "--share=network", "--filesystem=/var/run/usbmuxd:ro"):
        if required_arg in finish_args:
            emit("PASS", f"manifest finish-args includes {required_arg}")
        else:
            emit("FAIL", f"manifest finish-args missing {required_arg}")

    # Check top-level and per-module build-options for build-time --share=network.
    build_network_found = False
    top_build_args = ((manifest.get("build-options") or {}).get("build-args") or [])
    if "--share=network" in top_build_args:
        build_network_found = True

    modules = manifest.get("modules") or []
    has_cargo_sources = False
    has_cargo_offline = False
    has_license_install = False
    for mod in modules:
        if not isinstance(mod, dict):
            continue
        bopts = mod.get("build-options") or {}
        if "--share=network" in (bopts.get("build-args") or []):
            build_network_found = True
        env = bopts.get("env") or {}
        if str(env.get("CARGO_NET_OFFLINE", "")).lower() == "true":
            has_cargo_offline = True
        for src in mod.get("sources") or []:
            if src == "cargo-sources.json":
                has_cargo_sources = True
        cmd_text = "\n".join(mod.get("build-commands") or [])
        if "/app/share/licenses/com.melopresto.score/LICENSE.txt" in cmd_text:
            has_license_install = True

    if build_network_found:
        emit("FAIL", "manifest build-options must not grant build-time --share=network")
    else:
        emit("PASS", "manifest build-options has no build-time --share=network")

    if has_cargo_sources and has_cargo_offline:
        emit("PASS", "manifest configures offline Cargo vendored sources (cargo-sources.json + CARGO_NET_OFFLINE=true)")
    else:
        emit("FAIL", "manifest must reference cargo-sources.json and set CARGO_NET_OFFLINE=true")

    if has_license_install:
        emit("PASS", "manifest installs LICENSE.txt to /app/share/licenses/com.melopresto.score/")
    else:
        emit("FAIL", "manifest does not install LICENSE.txt to /app/share/licenses/com.melopresto.score/")

# MetaInfo XML checks.
tree = ET.parse(metainfo_path)
root = tree.getroot()

metainfo_id = (root.findtext("id") or "").strip()
if metainfo_id == expected_id:
    emit("PASS", f"MetaInfo <id> is {expected_id}")
else:
    emit("FAIL", f"MetaInfo <id> is '{metainfo_id}', expected {expected_id}")

project_license = (root.findtext("project_license") or "").strip()
if project_license == "GPL-3.0-only":
    emit("PASS", "MetaInfo <project_license> is GPL-3.0-only")
else:
    emit("FAIL", f"MetaInfo <project_license> is '{project_license}', expected GPL-3.0-only")

launchable = (root.findtext("launchable") or "").strip()
if launchable == expected_desktop:
    emit("PASS", "MetaInfo <launchable> matches the desktop file")
else:
    emit("FAIL", f"MetaInfo <launchable> is '{launchable}', expected {expected_desktop}")

provides_id = ""
provides = root.find("provides")
if provides is not None:
    provides_id = (provides.findtext("id") or "").strip()
if provides_id == expected_desktop:
    emit("PASS", "MetaInfo <provides><id> matches the desktop file")
else:
    emit("FAIL", f"MetaInfo <provides><id> is '{provides_id}', expected {expected_desktop}")

desktop_basename = desktop_path.split("/")[-1]
if desktop_basename == expected_desktop:
    emit("PASS", f"desktop file is named {expected_desktop}")
else:
    emit("FAIL", f"desktop file is named '{desktop_basename}', expected {expected_desktop}")

# Check for developer-preview / candidate wording in visible MetaInfo text.
text_chunks = []
for tag in ("name", "summary", "description", "releases"):
    elem = root.find(tag)
    if elem is not None:
        text_chunks.append(" ".join(elem.itertext()))
visible_text = " ".join(text_chunks)
forbidden_pattern = re.compile(
    r"developer[\s-]+preview|packaging[\s-]+candidate|\bci[\s-]+candidate\b|\bcandidate\b|not\s+been\s+submitted",
    re.IGNORECASE,
)
match = forbidden_pattern.search(visible_text)
if match:
    emit("FAIL", f"MetaInfo contains preview/candidate wording: '{match.group(0)}'")
else:
    emit("PASS", "MetaInfo has no developer-preview or candidate wording")

# Check the latest release matches MELOPRESTO_VERSION and has type="stable".
releases = root.find("releases")
all_releases = releases.findall("release") if releases is not None else []
latest_rel = all_releases[0] if all_releases else None
if latest_rel is None or latest_rel.get("version") != expected_version:
    got = latest_rel.get("version") if latest_rel is not None else None
    emit("FAIL", f"MetaInfo newest <release> version is '{got}', expected '{expected_version}'")
elif latest_rel.get("type") != "stable":
    emit("FAIL", f"MetaInfo {expected_version} release has type='{latest_rel.get('type')}', expected 'stable'")
else:
    emit("PASS", f"MetaInfo newest release {expected_version} has type='stable'")
PYEOF
)"

while IFS= read -r line; do
    case "$line" in
        PASS:*) pass "${line#PASS: }" ;;
        FAIL:*) fail "${line#FAIL: }" ;;
        *) echo "$line" ;;
    esac
done <<< "$policy_output"

# --- desktop-file-validate, if installed ------------------------------------
if command -v desktop-file-validate >/dev/null 2>&1; then
    if desktop-file-validate "$desktop"; then
        pass "desktop-file-validate"
    else
        fail "desktop-file-validate reported errors"
    fi
else
    echo "SKIP: desktop-file-validate not installed"
fi

# --- appstreamcli validate, if installed ------------------------------------
if command -v appstreamcli >/dev/null 2>&1; then
    if appstreamcli validate --no-net "$metainfo"; then
        pass "appstreamcli validate"
    else
        fail "appstreamcli validate reported errors"
    fi
else
    echo "SKIP: appstreamcli not installed"
fi

# --- flatpak-builder-lint (manifest and appstream), if installed ------------
lint_cmd=()
if command -v flatpak-builder-lint >/dev/null 2>&1; then
    lint_cmd=(flatpak-builder-lint)
elif python3 -c 'import flatpak_builder_lint' >/dev/null 2>&1; then
    lint_cmd=(python3 -m flatpak_builder_lint)
fi

if [[ "${#lint_cmd[@]}" -gt 0 ]]; then
    lint_manifest="$manifest"
    lint_tmpdir=""
    if [[ ! -f "$here/cargo-sources.json" ]]; then
        lint_tmpdir="$(mktemp -d)"
        cp "$manifest" "$lint_tmpdir/com.melopresto.score.yml"
        python3 "$cargo_gen" --score-only --output "$lint_tmpdir/cargo-sources.json" >/dev/null
        lint_manifest="$lint_tmpdir/com.melopresto.score.yml"
    fi
    if "${lint_cmd[@]}" manifest "$lint_manifest"; then
        pass "flatpak-builder-lint manifest"
    else
        fail "flatpak-builder-lint manifest reported errors"
    fi
    if [[ -n "$lint_tmpdir" ]]; then
        rm -rf "$lint_tmpdir"
    fi

    if "${lint_cmd[@]}" appstream "$metainfo"; then
        pass "flatpak-builder-lint appstream"
    else
        fail "flatpak-builder-lint appstream reported errors"
    fi
else
    echo "SKIP: flatpak-builder-lint not installed"
fi

echo
if [[ "$failures" -eq 0 ]]; then
    echo "validate-flatpak-metadata: PASS (0 failures)"
    exit 0
else
    echo "validate-flatpak-metadata: FAIL ($failures failure(s))"
    exit 1
fi
