#!/bin/bash
# The self-updater end to end on its AppImage path (runtime/update.cpp), on macOS or Linux, with no network beyond
# this machine: a throwaway signing key, a local web server (python3 -m http.server) holding a signed manifest and a
# fake AppImage (a shell script), and tools/test_update_e2e.cpp standing in for the app. Covers: an update (nightly
# and release) and its restart, the first start and the start screen keeping it, a new version that never gets there (rolled back), and
# the failures that must leave the app as it was: bad signature, truncated or damaged download, a manifest for
# another platform or an older nightly, no manifest, a folder that can't be written, a program that isn't the
# AppImage's own.
# Usage: tools/test_update_e2e.sh   (from anywhere; prints "all passed" and exits 0)
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$(pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/lasrecomp-e2e.XXXXXX")
PORT=$((20000 + RANDOM % 20000))
SERVER=
SLOW=
cleanup() { [ -n "$SERVER" ] && kill "$SERVER" 2>/dev/null; [ -n "$SLOW" ] && kill "$SLOW" 2>/dev/null; chmod -R u+w "$T" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
fails=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }

CXX=${CXX:-clang++}
CC=${CC:-clang}
mkdir -p "$T/obj"
$CXX -std=c++17 -O1 -Iruntime -o "$T/update_sign" tools/update_sign.cpp || exit 1
for f in update_crypto update_crypto_ed25519; do
    $CC -O1 -DLARECOMP_SELF_UPDATE_TEST -Iruntime -c runtime/$f.c -o "$T/obj/$f.o" || exit 1
done
$CXX -std=c++17 -O1 -DLARECOMP_SELF_UPDATE_TEST -Iruntime -Iruntime/nvn -o "$T/app" tools/test_update_e2e.cpp \
    runtime/update.cpp "$T/obj/update_crypto.o" "$T/obj/update_crypto_ed25519.o" -lpthread || exit 1
"$T/update_sign" keygen "$T/key" > "$T/pub" || exit 1
export UPDATE_SIGNING_KEY=$(cat "$T/key")
export LARECOMP_UPDATE_KEY=$(awk '/^public /{print $2}' "$T/pub")
export LARECOMP_UPDATE_URL=http://127.0.0.1:$PORT
export LARECOMP_UPDATE_NO_RESTART=1
PLAT=linux-x86_64
NEW=nightly-202611171000-abc1234
FILE=${E2E_PREFIX:-ReAwakening}-$NEW-$PLAT.AppImage  # (E2E_PREFIX=LAS.Recomp: the name before the rename)

# the "AppImages": scripts that say which version they are (and leave a mark when started)
appimage() { printf '#!/bin/sh\necho %s > "%s/started"\n' "$1" "$T"; }
mkdir -p "$T/srv/nightly" "$T/app1"
appimage v2 > "$T/srv/nightly/$FILE"
manifest() {  # <version> <platform> -> srv/nightly/update-<platform>.txt
    "$T/update_sign" manifest "$1" "$2" "$T/srv/nightly/$FILE" > "$T/srv/nightly/update-$2.txt"
}
manifest "$NEW" "$PLAT"
(cd "$T/srv" && exec python3 -m http.server "$PORT" --bind 127.0.0.1 >/dev/null 2>&1) &
SERVER=$!
for _ in $(seq 50); do curl -fs "http://127.0.0.1:$PORT/nightly/update-$PLAT.txt" >/dev/null && break; sleep 0.1; done

fresh() { rm -rf "$T/app1"; mkdir -p "$T/app1"; appimage v1 > "$T/app1/LAS.AppImage"; chmod 755 "$T/app1/LAS.AppImage"; rm -f "$T/started"; }
export APPIMAGE=$T/app1/LAS.AppImage
mkdir -p "$T/mnt/usr/bin" && touch "$T/mnt/usr/bin/lasrecomp"  # (the mounted AppImage and the program in it)
export APPDIR=$T/mnt TEST_EXE=$T/mnt/usr/bin/lasrecomp
is_v1() { grep -q 'echo v1' "$APPIMAGE"; }
is_v2() { grep -q 'echo v2' "$APPIMAGE"; }
app() { TEST_VERSION=${V:-nightly-202611151000-0000000} "$T/app" "$@" > "$T/out" 2>&1; }

# an update, its restart into the new file, the first start, the start screen
fresh
check "update available" 'app available'
check "update installs" 'app start nightly $PLAT 202611151000 && grep -q "^done" "$T/out"'
check "new AppImage in place, executable" 'is_v2 && [ -x "$APPIMAGE" ]'
check "old AppImage kept" '[ -f "$T/app1/.lasrecomp-update/old/LAS.AppImage" ]'
check "first start of the new version" 'V=$NEW app boot && grep -q "first start" "$T/out"'
check "start screen keeps it, old gone" 'V=$NEW app commit && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
fresh
unset LARECOMP_UPDATE_NO_RESTART
check "restart starts the new file" 'app start nightly $PLAT 202611151000 restart; sleep 0.5; [ "$(cat "$T/started" 2>/dev/null)" = v2 ]'
export LARECOMP_UPDATE_NO_RESTART=1
# the new version starts once and never reaches the start screen: the next start puts the old one back
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
check "never reached the start screen: rolled back" 'V=$NEW app boot; grep -q "previous version is back" "$T/out" && is_v1 && [ ! -e "$T/app1/.lasrecomp-update" ]'

# the start's undo can't finish (something in the way): the work folder stays, Update stays off that session
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
: > "$T/app1/.lasrecomp-update/trash"  # (a file where the restore needs its trash/ folder)
check "undo blocked at start: work kept, Update off, no commit at the start screen" 'V=$NEW app boot commit; grep -q "couldn.t be undone yet" "$T/out" && grep -q "^available 0 an update didn.t finish" "$T/out" && grep -q "^state started" "$T/app1/.lasrecomp-update/state" && is_v2'
rm -f "$T/app1/.lasrecomp-update/trash"
check "the next start undoes it" 'V=$NEW app boot; grep -q "previous version is back" "$T/out" && is_v1 && [ ! -e "$T/app1/.lasrecomp-update" ]'

# another copy's unfinished update (its journal on disk): Update off here too
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
check "another copy's update between first start and start screen: Update off" '! V=$NEW app available; grep -q "^available 0 an update didn.t finish" "$T/out" && [ -e "$T/app1/.lasrecomp-update/state" ]'

# a second copy started while the first is between its first start and the start screen leaves the update alone
held() {  # <command...>: runs it while another "copy" holds the app folder's update lock
    python3 -c 'import fcntl,subprocess,sys; f=open(sys.argv[1],"a"); fcntl.flock(f,fcntl.LOCK_EX); sys.exit(subprocess.call(sys.argv[2:]))' \
        "$T/app1/.lasrecomp-update.lock" "$@"
}
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
check "a second copy: no rollback under the first" 'V=$NEW held "$T/app" boot > "$T/out" 2>&1; grep -q "another copy" "$T/out" && is_v2 && [ -e "$T/app1/.lasrecomp-update" ]'
check "a second copy: no commit either" 'V=$NEW held "$T/app" commit > /dev/null 2>&1; [ -e "$T/app1/.lasrecomp-update" ]'
check "a second copy while the first is before its start screen: Update off, says it's finishing" '! V=$NEW held "$T/app" available > "$T/out" 2>&1; grep -q "^available 0 another copy of the game is finishing an update" "$T/out" && [ -e "$T/app1/.lasrecomp-update" ]'
check "the first copy still commits" 'V=$NEW app commit && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
# a copy of the old version, started before the update, reaches its start screen after the new one's first start:
# it doesn't keep the new version for it
fresh
app start nightly $PLAT 202611151000
check "just installed (restarting into it): Update off, says it's finishing" '! app available; grep -q "^available 0 another copy of the game is finishing an update" "$T/out"'
V=$NEW app boot
check "an old-version copy's start screen: no commit" 'app commit; [ -e "$T/app1/.lasrecomp-update" ] && grep -q "^state started" "$T/app1/.lasrecomp-update/state"'
check "the new version's start screen still keeps it" 'V=$NEW app commit && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
# a swap in the journal: finishing while the copy that swaps still runs, waiting to be undone once it's gone
fresh
app start nightly $PLAT 202611151000
sed 's/^state installed/state swapping/' "$T/app1/.lasrecomp-update/state" > "$T/swapping" && cp "$T/swapping" "$T/app1/.lasrecomp-update/state"
check "another copy is swapping: Update off, says it's finishing" '! held "$T/app" available > "$T/out" 2>&1; grep -q "^available 0 another copy of the game is finishing an update" "$T/out"'
check "a swap that was cut off: Update off, says the next start undoes it" '! app available; grep -q "^available 0 an update didn.t finish" "$T/out"'
# the updating copy holds the lock itself through the swap (until it restarts, or lets go to restart another way)
fresh
cat > "$T/probe" <<EOP
#!/bin/sh
exec python3 -c 'import fcntl,sys; fcntl.flock(open(sys.argv[1],"a"),fcntl.LOCK_EX|fcntl.LOCK_NB)' "$T/app1/.lasrecomp-update.lock" 2>/dev/null
EOP
chmod 755 "$T/probe"
check "the updating copy holds the lock; update_release_lock frees it" 'TEST_LOCK_PROBE="$T/probe" app start nightly $PLAT 202611151000 && grep -q "lock after the update: held" "$T/out" && grep -q "lock after update_release_lock: free" "$T/out"'
# an old-version copy whose start screen doesn't keep the update lets go of the lock: the new version can still keep
# it, and nothing is put back later
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
check "an old-version start screen that doesn't keep it lets go of the lock" 'TEST_LOCK_PROBE="$T/probe" app commit && grep -q "lock after the start screen: free" "$T/out" && grep -q "^state started" "$T/app1/.lasrecomp-update/state"'
check "the new version keeps it while that old copy still runs" 'rm -f "$T/out2"; TEST_BETWEEN="env -u TEST_BETWEEN -u TEST_LOCK_PROBE TEST_VERSION=$NEW \"$T/app\" commit > \"$T/out2\" 2>&1" app commit && grep -q "committed again" "$T/out" && grep -q "^committed" "$T/out2" && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
fresh
app start nightly $PLAT 202611151000
check "an old-version start screen before the new version's first start lets go of the lock" 'TEST_LOCK_PROBE="$T/probe" app commit && grep -q "lock after the start screen: free" "$T/out" && grep -q "^state installed" "$T/app1/.lasrecomp-update/state"'
check "a start screen that keeps it holds on to the lock" 'V=$NEW app boot && V=$NEW TEST_LOCK_PROBE="$T/probe" app commit && grep -q "lock after the start screen: held" "$T/out" && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
# the new version started while another copy held the lock (its first start left the journal alone): its start screen
# keeps it all the same
fresh
app start nightly $PLAT 202611151000
check "new version started under another copy's lock: its start screen keeps it" 'V=$NEW held "$T/app" boot > /dev/null 2>&1 && grep -q "^state installed" "$T/app1/.lasrecomp-update/state" && V=$NEW app commit && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
# the lock held elsewhere at the first start screen: the next one (the game booting) tries again
fresh
app start nightly $PLAT 202611151000
V=$NEW app boot
python3 -c 'import fcntl,sys,time; f=open(sys.argv[1],"a"); fcntl.flock(f,fcntl.LOCK_EX); open(sys.argv[2],"w").close(); time.sleep(1)' "$T/app1/.lasrecomp-update.lock" "$T/holding" &
HOLDER=$!
for _ in $(seq 50); do [ -e "$T/holding" ] && break; sleep 0.05; done
check "lock held at the first start screen: kept at the next one" 'V=$NEW TEST_BETWEEN="[ -e \"$T/app1/.lasrecomp-update\" ] && sleep 1.5" app commit && grep -q "committed again" "$T/out" && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
wait "$HOLDER"
rm -f "$T/holding"
# this copy's own update: a start screen after it (a "Title screen" reboot) leaves the update thread's lock alone
fresh
check "own update: a later start screen keeps the update thread's lock" 'TEST_START_SCREEN=1 TEST_LOCK_PROBE="$T/probe" app start nightly $PLAT 202611151000 && grep -q "lock after the update: held" "$T/out" && grep -q "^state installed" "$T/app1/.lasrecomp-update/state"'
# an update started while another copy has the lock (it may be mid-swap) leaves its work folder alone
fresh
mkdir -p "$T/app1/.lasrecomp-update" && echo theirs > "$T/app1/.lasrecomp-update/state"
check "an update while another copy has it: refused, its work kept" '! held "$T/app" start nightly $PLAT 202611151000 > "$T/out" 2>&1; grep -q "Another copy" "$T/out" && is_v1 && [ "$(cat "$T/app1/.lasrecomp-update/state")" = theirs ]'

# cancelled while downloading, from a server that stalls them halfway while $T/stall exists: each stops at once,
# nothing stays behind, and the next update in the same session installs
cat > "$T/slow.py" <<'EOP'
import http.server, os, sys, time
class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if not self.path.endswith(".AppImage") or not os.path.exists(sys.argv[2]): return super().do_GET()
        self.send_response(200)
        self.send_header("Content-Length", str(os.path.getsize(self.translate_path(self.path))))
        self.end_headers()
        self.wfile.write(b"#!")
        self.wfile.flush()
        time.sleep(60)
http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
EOP
(cd "$T/srv" && exec python3 "$T/slow.py" $((PORT + 1)) "$T/stall" >/dev/null 2>&1) &
SLOW=$!
for _ in $(seq 50); do curl -fs "http://127.0.0.1:$((PORT + 1))/nightly/update-$PLAT.txt" >/dev/null && break; sleep 0.1; done
fresh
touch "$T/stall"
check "cancelled downloads stop at once, the next update installs" 'TEST_CANCEL=8 TEST_STALL="$T/stall" LARECOMP_UPDATE_URL=http://127.0.0.1:$((PORT + 1)) app start nightly $PLAT 202611151000; [ "$(grep -c "^cancelled: Cancelled" "$T/out")" = 8 ] && grep -q "^done" "$T/out" && is_v2'
check "no curl left from a cancelled download" '! pgrep -f "curl .*127.0.0.1:$((PORT + 1))/" >/dev/null'

# failures: nothing changes, nothing left behind
fails_clean() { ! app "$@" && grep -q "^failed" "$T/out" && is_v1 && [ ! -e "$T/app1/.lasrecomp-update" ]; }
fresh
check "older nightly refused" 'fails_clean start nightly $PLAT 202611180000'
check "same nightly refused" 'fails_clean start nightly $PLAT 202611171000'
check "no manifest for the platform" 'fails_clean start nightly linux-aarch64 202611151000'
cp "$T/srv/nightly/update-$PLAT.txt" "$T/srv/nightly/update-linux-aarch64.txt"
check "manifest for another platform" 'fails_clean start nightly linux-aarch64 202611151000 && grep -q "another platform" "$T/out"'
check "a release tag gets no nightly" 'fails_clean start v0.7.0 $PLAT 0'
mkdir -p "$T/srv/v0.7.0" && cp "$T/srv/nightly/"* "$T/srv/v0.7.0/"
check "a release whose manifest names another version" 'fails_clean start v0.7.0 $PLAT 0 && grep -q "another version" "$T/out"'
# a release updates the same way (release builds have Update: LARECOMP_UPDATE_RELEASES)
RFILE=${E2E_PREFIX:-ReAwakening}-v0.7.0-$PLAT.AppImage
appimage v2 > "$T/srv/v0.7.0/$RFILE"
"$T/update_sign" manifest v0.7.0 "$PLAT" "$T/srv/v0.7.0/$RFILE" > "$T/srv/v0.7.0/update-$PLAT.txt"
fresh
check "a release installs" 'V=v0.6.3 app start v0.7.0 $PLAT 0 && grep -q "^done" "$T/out" && is_v2'
check "release: first start, start screen keeps it" 'V=v0.7.0 app boot && grep -q "first start" "$T/out" && V=v0.7.0 app commit && is_v2 && [ ! -e "$T/app1/.lasrecomp-update" ]'
fresh
cp "$T/srv/nightly/update-$PLAT.txt" "$T/good"
sed 's/^version .*/version nightly-202611171001-abc1234/' "$T/good" > "$T/srv/nightly/update-$PLAT.txt"
check "changed manifest (bad signature)" 'fails_clean start nightly $PLAT 202611151000 && grep -q "signature does not match" "$T/out"'
LARECOMP_UPDATE_KEY=$(printf '%064d' 1) check "another key" 'fails_clean start nightly $PLAT 202611151000'
cp "$T/good" "$T/srv/nightly/update-$PLAT.txt"
cp "$T/srv/nightly/$FILE" "$T/full"
head -c 20 "$T/full" > "$T/srv/nightly/$FILE"
check "truncated download" 'fails_clean start nightly $PLAT 202611151000 && grep -q "damaged" "$T/out"'
sed 's/v2/v3/' "$T/full" > "$T/srv/nightly/$FILE"
check "damaged download (same size)" 'fails_clean start nightly $PLAT 202611151000 && grep -q "damaged" "$T/out"'
rm "$T/srv/nightly/$FILE"
check "download missing" 'fails_clean start nightly $PLAT 202611151000'
cp "$T/full" "$T/srv/nightly/$FILE"
if [ "$(id -u)" != 0 ]; then
    chmod 555 "$T/app1"
    check "read-only folder: Update off" '! app available && grep -q "writable" "$T/out"'
    check "read-only folder: refused, unchanged" '! app start nightly $PLAT 202611151000 && is_v1'
    chmod 755 "$T/app1"
fi
mkdir -p "$T/elsewhere" && touch "$T/elsewhere/lasrecomp"
TEST_EXE=$T/elsewhere/lasrecomp check "another program with the AppImage's env (its process tree): Update off" \
    '! app available && grep -q "not run from this AppImage" "$T/out"'
TEST_EXE=$T/elsewhere/lasrecomp check "another program: its boot leaves the AppImage alone" \
    'fresh; mkdir -p "$T/app1/.lasrecomp-update"; app boot; is_v1 && [ -d "$T/app1/.lasrecomp-update" ]'
rm -rf "$T/app1/.lasrecomp-update"
check "no APPDIR: Update off" '(unset APPDIR; ! app available) && grep -q "not run from this AppImage" "$T/out"'
unset APPIMAGE
check "not an AppImage: Update off" '! app available && grep -q "AppImage" "$T/out"'

[ $fails = 0 ] && echo "all passed" || echo "$fails FAILED"
exit $((fails != 0))
