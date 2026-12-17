#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "usage: $0 <signed-notarized-zip-or-dmg> <version> <releasenotes-url>" >&2
    exit 2
fi

archive=$1
version=$2
release_notes_url=$3
script_dir=$(cd "$(dirname "$0")" && pwd)
sign_update="${MELO_SPARKLE_SIGN_UPDATE:-$HOME/Developer/MeloPresto/tools/sparkle/bin/sign_update}"

if [[ ! -f "$archive" ]]; then
    echo "archive does not exist: $archive" >&2
    exit 2
fi
if [[ ! -x "$sign_update" ]]; then
    echo "Sparkle sign_update not found or not executable: $sign_update" >&2
    exit 2
fi
if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+([.-][0-9A-Za-z.-]+)?$ ]]; then
    echo "version must be a semantic version: $version" >&2
    exit 2
fi
if [[ "$release_notes_url" != https://melopresto.com/* ]]; then
    echo "release notes URL must be on melopresto.com" >&2
    exit 2
fi

archive_dir=$(cd "$(dirname "$archive")" && pwd)
archive_name=$(basename "$archive")
appcast="$archive_dir/appcast.xml"
archive_url="https://melopresto.com/updates/score/$archive_name"
archive_length=$(wc -c < "$archive" | tr -d ' ')
sparkle_sign() {
    if [[ -n "${MELO_SPARKLE_PRIVATE_KEY:-}" ]]; then
        printf '%s' "$MELO_SPARKLE_PRIVATE_KEY" | "$sign_update" --ed-key-file - "$@"
    else
        "$sign_update" --account melopresto-score "$@"
    fi
}

case "$archive_name" in
    *.dmg) archive_type="application/octet-stream"; platform="macos" ;;
    *.zip) archive_type="application/zip"; platform="windows" ;;
    *) echo "archive must be a .zip or .dmg: $archive_name" >&2; exit 2 ;;
esac

signature=$(sparkle_sign -p "$archive")
sparkle_sign --verify "$archive" "$signature" >/dev/null

python3 - "$appcast" "$version" "$release_notes_url" "$archive_url" "$archive_length" "$signature" "$archive_type" "$platform" <<'PY'
import datetime
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

appcast, version, notes, url, length, signature, archive_type, platform = sys.argv[1:]
sparkle = "http://www.andymatuschak.org/xml-namespaces/sparkle"
ET.register_namespace("sparkle", sparkle)
path = Path(appcast)

if path.exists():
    tree = ET.parse(path)
    root = tree.getroot()
    channel = root.find("channel")
    if channel is None:
        raise SystemExit("appcast has no channel")
else:
    root = ET.Element("rss", {"version": "2.0", f"{{{sparkle}}}schemaVersion": "2.0"})
    channel = ET.SubElement(root, "channel")
    ET.SubElement(channel, "title").text = "MeloPresto™ Score updates"
    ET.SubElement(channel, "link").text = "https://melopresto.com/updates/score/"
    tree = ET.ElementTree(root)

if root.findall(f".//{{{sparkle}}}channel"):
    raise SystemExit("beta channels are not permitted in the direct-download appcast")

item = None
for candidate in channel.findall("item"):
    if candidate.findtext(f"{{{sparkle}}}version") == version:
        item = candidate
        break
if item is None:
    item = ET.Element("item")
    ET.SubElement(item, f"{{{sparkle}}}version").text = version
    ET.SubElement(item, f"{{{sparkle}}}shortVersionString").text = version
    ET.SubElement(item, "title").text = f"MeloPresto™ Score {version}"
    ET.SubElement(item, "description").text = "Direct-download update"
    ET.SubElement(item, f"{{{sparkle}}}releaseNotesLink").text = notes
    ET.SubElement(item, "pubDate").text = datetime.datetime.now(datetime.timezone.utc).strftime("%a, %d %b %Y %H:%M:%S GMT")
    channel.insert(0, item)
else:
    release_notes = item.find(f"{{{sparkle}}}releaseNotesLink")
    if release_notes is None:
        release_notes = ET.SubElement(item, f"{{{sparkle}}}releaseNotesLink")
    release_notes.text = notes

for enclosure in list(item.findall("enclosure")):
    if enclosure.get(f"{{{sparkle}}}os") == platform:
        item.remove(enclosure)

ET.SubElement(item, "enclosure", {
    "url": url,
    "length": length,
    "type": archive_type,
    f"{{{sparkle}}}version": version,
    f"{{{sparkle}}}shortVersionString": version,
    f"{{{sparkle}}}edSignature": signature,
    f"{{{sparkle}}}os": platform,
})

tree.write(path, encoding="utf-8", xml_declaration=True)
PY

echo "updated $appcast for $version ($platform)"
