#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Fault injection for the conditional call in macos-release.sh. No network or credentials.
set -euo pipefail
script="$(dirname "$0")/macos-release.sh"
NOTARY_KEY_ID=placeholder
NOTARY_ISSUER_ID=placeholder
MACOS_NOTARY_API_KEY_P8=fixture
# Load only the two functions, without starting a build.
source /dev/stdin <<EOF
$(sed -En '/^(submit_notary|notarize_and_staple)\(\)/,/^[})]$/p' "$script")
EOF

xcrun() {
    if [[ "$1" == notarytool ]]; then
        printf '{"id":"11111111-1111-1111-1111-111111111111","status":"%s"}\n' "$result"
        return "$rc_mock"
    fi
    [[ "$2 $3" != "$fail" ]]
}
codesign() {
    [[ "codesign ${!#}" != "$fail" ]]
}
spctl() {
    if [[ "$3 ${!#}" == "$fail" ]]; then
        return 1
    fi
    printf '%s: accepted\nsource=%s\n' "${!#}" "$spctl_source" >&2
    return 0
}
check_failure() {
    if notarize_and_staple app dmg >/dev/null 2>&1; then
        echo "Incorrectly accepted result=$result fail=$fail spctl_source=$spctl_source" >&2
        exit 1
    fi
}
result=Accepted
rc_mock=0
fail=none
spctl_source="Notarized Developer ID"
if ! notarize_and_staple app dmg >/dev/null 2>&1; then
    echo "Valid notarization rejected" >&2
    exit 1
fi
for fail in 'staple app' 'staple dmg' 'validate app' 'validate dmg' 'codesign app' 'codesign dmg' 'execute app' 'open dmg'; do
    check_failure
done
fail=none
spctl_source="Developer ID"
check_failure
spctl_source="Notarized Developer ID"
rc_mock=1
check_failure
rc_mock=0
for result in Invalid Rejected 'In Progress'; do
    check_failure
done
echo "PASS: accepted submission and 13 simulated release failures"
