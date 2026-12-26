#!/bin/bash
# The self-updater's signed manifest for one release file (runtime/update_core.h): build/dist/update-<platform>.txt.
# release.yml and nightly.yml run it after each platform's build, with the UPDATE_SIGNING_KEY secret in the
# environment. Without the key it stops the build for a release or a nightly: their Update needs the manifest, so
# without it Update would fail for every player. Test builds (test-<name>, Download only) and forks only warn.
# Usage: tools/update_manifest.sh <version> <platform> <file> [<folder the zip holds>]
set -euo pipefail
cd "$(dirname "$0")/.."
[ $# -ge 3 ] || { echo "usage: tools/update_manifest.sh <version> <platform> <file> [<folder>]" >&2; exit 2; }
out=build/dist/update-$2.txt
rm -f "$out"
if [ -z "${UPDATE_SIGNING_KEY:-}" ]; then
    case "$1" in
    test-*|ci-test-*) ;;
    *) if [ "${GITHUB_REPOSITORY:-peiikai/LASRecomp}" = peiikai/LASRecomp ]; then
           echo "::error::UPDATE_SIGNING_KEY is not set: no update manifest for $2, so Update would fail for every player"
           exit 1
       fi ;;
    esac
    echo "::warning::UPDATE_SIGNING_KEY is not set: no update manifest for $2 (players there update with Download)"
    exit 0
fi
mkdir -p build/dist
"${CXX_UPDATE:-clang++}" -std=c++17 -O2 -Iruntime tools/update_sign.cpp -o build/update_sign
build/update_sign manifest "$@" > "$out.part"
# (read back from the file as the app reads it: catches anything the way out changed, e.g. CR LF line ends)
build/update_sign verify "$out.part" "$(build/update_sign public | awk '/^public /{print $2}')"
mv "$out.part" "$out"
head -4 "$out"
echo "$(grep -c '^file ' "$out" || true) files; $out"
