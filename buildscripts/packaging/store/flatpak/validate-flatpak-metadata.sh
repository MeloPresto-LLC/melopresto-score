#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Lightweight local checks for the Flathub Flatpak packaging candidate:
#   - the manifest parses as YAML (or JSON, if a .json manifest is used)
#   - the app ID is consistent across the manifest, the MetaInfo file, the
#     desktop file name, and the MetaInfo <launchable>/<provides> entries
#   - the desktop file passes desktop-file-validate, if installed
#   - the MetaInfo file passes appstreamcli validate, if installed
#
# Tools that are not installed are skipped with a clear message rather than
# failing the run; see docs/hosted-store-candidates.md for what this script
# does and does not prove. Install nothing system-wide to run this locally.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
manifest="$here/com.melopresto.score.yml"
metainfo="$here/com.melopresto.score.metainfo.xml"
desktop="$here/com.melopresto.score.desktop"

for f in "$manifest" "$metainfo" "$desktop"; do
    if [[ ! -f "$f" ]]; then
        echo "FAIL: expected file not found: $f" >&2
        exit 1
    fi
done

failures=0
fail() { echo "FAIL: $1" >&2; failures=$((failures + 1)); }
pass() { echo "PASS: $1"; }

# --- Manifest parses, and IDs are consistent -------------------------------
read_ids="$(python3 - "$manifest" "$metainfo" "$desktop" <<'PYEOF'
import sys
import xml.etree.ElementTree as ET

manifest_path, metainfo_path, desktop_path = sys.argv[1:4]

try:
    import yaml
    with open(manifest_path, encoding="utf-8") as fh:
        manifest = yaml.safe_load(fh)
    print("MANIFEST_PARSE_OK")
except ImportError:
    print("MANIFEST_PARSE_SKIPPED (PyYAML not installed)")
    manifest = None
except Exception as exc:  # noqa: BLE001 - report and let the shell fail the run
    print(f"MANIFEST_PARSE_FAILED {exc}")
    manifest = None

if manifest is not None:
    app_id = manifest.get("app-id") or manifest.get("id")
    print(f"MANIFEST_APP_ID {app_id}")
    command = manifest.get("command")
    print(f"MANIFEST_COMMAND {command}")

tree = ET.parse(metainfo_path)
root = tree.getroot()
metainfo_id = (root.findtext("id") or "").strip()
print(f"METAINFO_ID {metainfo_id}")
launchable = (root.findtext("launchable") or "").strip()
print(f"METAINFO_LAUNCHABLE {launchable}")
provides_id = ""
provides = root.find("provides")
if provides is not None:
    provides_id = (provides.findtext("id") or "").strip()
print(f"METAINFO_PROVIDES_ID {provides_id}")

desktop_basename = desktop_path.split("/")[-1]
print(f"DESKTOP_BASENAME {desktop_basename}")
PYEOF
)"

echo "$read_ids"

manifest_app_id="$(grep -m1 '^MANIFEST_APP_ID ' <<<"$read_ids" | cut -d' ' -f2-)"
metainfo_id="$(grep -m1 '^METAINFO_ID ' <<<"$read_ids" | cut -d' ' -f2-)"
metainfo_launchable="$(grep -m1 '^METAINFO_LAUNCHABLE ' <<<"$read_ids" | cut -d' ' -f2-)"
metainfo_provides_id="$(grep -m1 '^METAINFO_PROVIDES_ID ' <<<"$read_ids" | cut -d' ' -f2-)"
desktop_basename="$(grep -m1 '^DESKTOP_BASENAME ' <<<"$read_ids" | cut -d' ' -f2-)"

if grep -q '^MANIFEST_PARSE_FAILED' <<<"$read_ids"; then
    fail "manifest is not valid YAML/JSON"
elif grep -q '^MANIFEST_PARSE_SKIPPED' <<<"$read_ids"; then
    echo "SKIP: PyYAML not installed; manifest syntax was not checked"
else
    pass "manifest parses as YAML"
fi

expected_id="com.melopresto.score"
expected_desktop="${expected_id}.desktop"

[[ "$manifest_app_id" == "$expected_id" ]] && pass "manifest app-id is $expected_id" || fail "manifest app-id is '$manifest_app_id', expected $expected_id"
[[ "$metainfo_id" == "$expected_id" ]] && pass "MetaInfo <id> is $expected_id" || fail "MetaInfo <id> is '$metainfo_id', expected $expected_id"
[[ "$metainfo_launchable" == "$expected_desktop" ]] && pass "MetaInfo <launchable> matches the desktop file" || fail "MetaInfo <launchable> is '$metainfo_launchable', expected $expected_desktop"
[[ "$metainfo_provides_id" == "$expected_desktop" ]] && pass "MetaInfo <provides><id> matches the desktop file" || fail "MetaInfo <provides><id> is '$metainfo_provides_id', expected $expected_desktop"
[[ "$desktop_basename" == "$expected_desktop" ]] && pass "desktop file is named $expected_desktop" || fail "desktop file is named '$desktop_basename', expected $expected_desktop"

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

echo
if [[ "$failures" -eq 0 ]]; then
    echo "validate-flatpak-metadata: PASS (0 failures)"
    exit 0
else
    echo "validate-flatpak-metadata: FAIL ($failures failure(s))"
    exit 1
fi
