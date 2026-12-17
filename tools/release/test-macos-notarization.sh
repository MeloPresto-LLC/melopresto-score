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
spctl() {
    [[ "$3 ${!#}" != "$fail" ]]
}
check_failure() {
    if notarize_and_staple app dmg >/dev/null; then
        echo "Incorrectly accepted $result with $fail" >&2
        exit 1
    fi
}
result=Accepted
rc_mock=0
fail=none
if ! notarize_and_staple app dmg >/dev/null; then
    echo "Valid notarization rejected" >&2
    exit 1
fi
for fail in 'staple app' 'staple dmg' 'validate app' 'validate dmg' 'execute app' 'open dmg'; do
    check_failure
done
fail=none
rc_mock=1
check_failure
rc_mock=0
for result in Invalid Rejected 'In Progress'; do
    check_failure
done
echo "PASS: accepted submission and 10 simulated release failures"
