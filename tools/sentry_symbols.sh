#!/bin/bash
# Debug symbols to Sentry, so crash reports (runtime/crashreport.cpp) show function names and lines instead of raw
# addresses. CI only (release.yml, nightly.yml), after the build; skipped without SENTRY_AUTH_TOKEN (or SENTRY_ORG /
# SENTRY_PROJECT). The files go to Sentry only, never into a release package.
# Usage: tools/sentry_symbols.sh <file or folder>...
#   macOS: the executable (a .dSYM is made from it first), Linux: the unstripped executable, Windows: the .exe and its .pdb
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -z "${SENTRY_AUTH_TOKEN:-}" ] || [ -z "${SENTRY_ORG:-}" ] || [ -z "${SENTRY_PROJECT:-}" ]; then
    echo "sentry_symbols: no SENTRY_AUTH_TOKEN / SENTRY_ORG / SENTRY_PROJECT, skipped"; exit 0
fi
VER=3.8.2
case "$(uname -s)" in
    Darwin) A=sentry-cli-Darwin-universal SHA=2d1b118fa46960ba5e8e0cca9a6e197366905776a0ddc5a89c7d05a3908b77db ;;
    Linux) A=sentry-cli-Linux-x86_64 SHA=c958865f9d4000183509ea21b1f04925d5390de6d8d87386b9e69f2b305070c3 ;;
    *) A=sentry-cli-Windows-x86_64.exe SHA=50009f23c49d6e9ff7624204c7035855303b49c5e326708ee783c1fdf783ac83 ;;
esac
CLI=build/sentry-cli-$VER/$A
if [ ! -x "$CLI" ]; then
    mkdir -p "$(dirname "$CLI")"
    curl -fsSL -o "$CLI.part" "https://github.com/getsentry/sentry-cli/releases/download/$VER/$A"
    echo "$SHA  $CLI.part" | (command -v shasum >/dev/null && shasum -a 256 -c --quiet || sha256sum -c --quiet)
    chmod +x "$CLI.part" && mv "$CLI.part" "$CLI"
fi
files=()
for f in "$@"; do
    [ -e "$f" ] || { echo "sentry_symbols: no $f"; exit 1; }
    if [ "$(uname -s)" = Darwin ] && [ -f "$f" ] && file -b "$f" | grep -q Mach-O; then
        dsymutil "$f" -o "$f.dSYM"  # (the debug info from the object files the executable's debug map names)
        files+=("$f.dSYM")
    fi
    files+=("$f")
done
"$CLI" debug-files upload --wait "${files[@]}"
