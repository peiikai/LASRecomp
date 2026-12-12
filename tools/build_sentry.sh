#!/bin/bash
# make deps-sentry: sentry-native (MIT) with its crashpad backend, for opt-in crash reports (runtime/crashreport.cpp).
# Static libraries plus the crashpad_handler program into build/sentry (SENTRY_PREFIX overrides). Only CRASH_REPORTS=1
# builds (CI, with the SENTRY_DSN secret) link it; the rest compile crash reports out.
# macOS (arm64, MACOS_MIN, default 15.0), Linux x86-64, Windows x64 (MSYS2 UCRT64 clang).
# Needs: cmake, ninja, a C++ compiler; Linux: libcurl's headers (libcurl4-openssl-dev, for crashpad_handler only);
# Windows: uasm (MSYS2 UCRT64 package).
# Skipped when built already.
set -euo pipefail
cd "$(dirname "$0")/.."
VER=0.13.6
SHA=fef7a0a0de0cb621fe73d9815068b378b14a40e4c105f39d5b64f27ce16bec83
P=${SENTRY_PREFIX:-$PWD/build/sentry}
S=$P-src
# (PATCHES: what this script changes in sentry's source; a build without them - an older build/sentry - is built again)
PATCHES="no-environment-block-1"
[ -f "$P/lib/libsentry.a" ] && [ "$(cat "$P/patches" 2>/dev/null)" = "$PATCHES" ] &&
    { echo "$P: built already (delete it to rebuild)"; exit 0; }
mkdir -p "$S"
[ -f "$S/sentry-native-$VER.zip" ] || curl -fsSL -o "$S/sentry-native-$VER.zip.part" \
    "https://github.com/getsentry/sentry-native/releases/download/$VER/sentry-native.zip" &&
    { [ -f "$S/sentry-native-$VER.zip" ] || mv "$S/sentry-native-$VER.zip.part" "$S/sentry-native-$VER.zip"; }
echo "$SHA  $S/sentry-native-$VER.zip" | (command -v shasum >/dev/null && shasum -a 256 -c --quiet || sha256sum -c --quiet)
rm -rf "$S/src" && mkdir -p "$S/src" && (cd "$S/src" && unzip -q "../sentry-native-$VER.zip")
# Windows minidumps leave out the process environment: crashpad's handler copies the PEB's environment block into
# every dump (ProcessSnapshotWin::InitializePebData, no option to turn it off), and with it every variable of the
# shell or session the game was started from, tokens included (seen in a Windows test dump). Paths that hold the user
# name stay (command line, current folder, the program's and modules' paths). The game keeps its environment (DLL and
# driver search, child processes); only the dump goes without it. macOS / Linux: runtime/crashreport.cpp
# crashreport_move_env.
F="$S/src/external/crashpad/snapshot/win/process_snapshot_win.cc"
grep -q '^      process_parameters\.Environment,$' "$F" ||
    { echo "build_sentry: crashpad's environment capture not found (crashpad changed: look again)" >&2; exit 1; }
N=$(wc -l < "$F")
awk '/^  AddMemorySnapshot\($/ { held = $0; next }
     held != "" && /^      process_parameters\.Environment,$/ { held = ""; skip = 2; next }
     held != "" { print held; held = "" }
     skip > 0 { skip--; next }
     { print }' "$F" > "$F.new" && mv "$F.new" "$F"
[ $((N - $(wc -l < "$F"))) = 4 ] && ! grep -q 'process_parameters\.Environment' "$F" ||
    { echo "build_sentry: crashpad's environment capture not removed as expected" >&2; exit 1; }
echo "build_sentry: crashpad environment capture removed"

args=(-G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX="$P"
      -DSENTRY_BACKEND=crashpad -DSENTRY_BUILD_SHARED_LIBS=OFF -DSENTRY_BUILD_TESTS=OFF -DSENTRY_BUILD_EXAMPLES=OFF
      -DSENTRY_BUILD_BENCHMARKS=OFF -DCRASHPAD_ENABLE_INSTALL=ON
      # (no path of this machine in the libraries or the handler)
      -DCMAKE_C_FLAGS="-ffile-prefix-map=$S/src=sentry-native" -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$S/src=sentry-native")
case "$(uname -s)" in
    Darwin) args+=(-DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOS_MIN:-15.0}" -DCMAKE_OSX_ARCHITECTURES=arm64) ;;
    # (MinGW: crashpad's .asm files need uasm, as sentry-native's toolchains/msys2.cmake sets; MSYS2 package uasm)
    MINGW*|MSYS*) args+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_MASM_COMPILER=uasm
                         -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -DSENTRY_TRANSPORT=winhttp) ;;
    # (Linux: no in-process transport - crash reports go up from crashpad_handler, the only part that loads the
    #  system's libcurl, so the game itself never needs it)
    *) args+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DSENTRY_TRANSPORT=none) ;;
esac
cmake -S "$S/src" -B "$S/build" "${args[@]}"
cmake --build "$S/build" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 8)"
cmake --install "$S/build"
ls "$P"/bin/crashpad_handler* >/dev/null
echo "$PATCHES" > "$P/patches"
