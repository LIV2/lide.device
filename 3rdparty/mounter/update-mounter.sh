#!/bin/bash
set -e -u -o pipefail
REPO="https://github.com/A4091/mounter"
CURRENT=$(cat upstream-commit)
TMPDIR=$(mktemp -d)

cleanup() {
    rm -rf "${TMPDIR}"
}

trap cleanup EXIT

git clone "${REPO}" "${TMPDIR}"
NEW=$(git -C "${TMPDIR}" rev-parse HEAD)

if [[ "${NEW}" = "${CURRENT}" ]]; then
    echo "Already up to date."
    exit 0
fi

git -C "${TMPDIR}" format-patch "${CURRENT}" --stdout > "${TMPDIR}/mounter.patch"
git am --directory "3rdparty/mounter" "${TMPDIR}/mounter.patch"
echo "${NEW}" > upstream-commit
