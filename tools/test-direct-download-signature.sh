#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail

sparkle_bin="${MELO_SPARKLE_BIN:-$HOME/Developer/MeloPresto/tools/sparkle/bin}"
sign_update="$sparkle_bin/sign_update"
if [[ ! -x "$sign_update" ]]; then
    echo "Sparkle sign_update not found: $sign_update" >&2
    exit 2
fi

test_dir=$(mktemp -d "${TMPDIR:-/tmp}/score-signature.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
archive="$test_dir/Score-1.0.1.zip"
appcast="$test_dir/appcast.xml"

printf 'throwaway updater fixture\n' > "$archive"
key=$(openssl rand -base64 32)
MELO_SPARKLE_PRIVATE_KEY="$key" MELO_SPARKLE_SIGN_UPDATE="$sign_update" \
    "$(dirname "$0")/make-appcast.sh" "$archive" 1.0.1 https://melopresto.com/updates/score/1.0.1.html
signature=$(python3 - "$appcast" <<'PY'
import sys
import xml.etree.ElementTree as ET
entry = ET.parse(sys.argv[1]).find("./channel/item/enclosure")
if entry.attrib["url"] != "https://melopresto.com/updates/score/Score-1.0.1.zip":
    raise SystemExit("Incorrect enclosure URL")
print(entry.attrib["{http://www.andymatuschak.org/xml-namespaces/sparkle}edSignature"])
PY
)
verify() {
    printf '%s' "$key" | "$sign_update" --ed-key-file - --verify "$archive" "$signature"
}
verify
printf 'tampered\n' >> "$archive"
if verify >/dev/null 2>&1; then
    echo "Sparkle accepted a modified archive" >&2
    exit 1
fi
echo "throwaway appcast signature round trip passed"
