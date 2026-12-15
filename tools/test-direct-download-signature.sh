#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail

sparkle_bin="${MELO_SPARKLE_BIN:-$HOME/Developer/MeloPresto/tools/sparkle/bin}"
sign_update="$sparkle_bin/sign_update"
if [[ ! -x "$sign_update" ]]; then
    echo "Sparkle sign_update not found: $sign_update" >&2
    exit 2
fi

test_dir=$(mktemp -d /private/tmp/bobmu-row18-signature.XXXXXX)
trap 'rm -rf "$test_dir"' EXIT
archive="$test_dir/Score-1.0.1.zip"
key="$test_dir/throwaway-ed25519-key"
appcast="$test_dir/appcast.xml"

printf 'throwaway updater fixture\n' > "$archive"
openssl rand -base64 32 > "$key"
signature=$("$sign_update" --ed-key-file "$key" -p "$archive")
"$sign_update" --ed-key-file "$key" --verify "$archive" "$signature"

cat > "$appcast" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>MeloPresto™ Score updates</title>
    <item>
      <sparkle:version>1.0.1</sparkle:version>
      <enclosure url="https://melopresto.com/updates/score/Score-1.0.1.zip"
                 sparkle:version="1.0.1" sparkle:edSignature="$signature"
                 length="$(wc -c < "$archive" | tr -d ' ')" type="application/zip"/>
    </item>
  </channel>
</rss>
EOF

grep -F 'https://melopresto.com/updates/score/' "$appcast" >/dev/null
grep -F "sparkle:edSignature=\"$signature\"" "$appcast" >/dev/null
echo "throwaway appcast signature round trip passed"
