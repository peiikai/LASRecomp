// Self-update for the Windows zip and the Linux AppImage: see update.h (what it does) and update_core.h (the manifest,
// the swap and its journal).
#include "update.h"

const char *const update_why_undo = "an update didn't finish: the next start undoes it";
const char *const update_why_busy = "another copy of the game is finishing an update";

#if !LARECOMP_SELF_UPDATE
void update_boot(void) {}
void update_reached_start_screen(void) {}
void update_release_lock(void) {}
int update_available(const char **why) { if (why) *why = "not on this platform"; return 0; }
void update_start(const char *, const char *, long long) {}
void update_cancel(void) {}
int update_status(double *frac, char *msg, int n) { if (frac) *frac = -1; if (n > 0) msg[0] = 0; return UPDATE_IDLE; }
void update_restart(void) {}
#else

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "platform.h"
#include "update_core.h"
#ifdef _WIN32
#include "zipfile.h"
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

extern "C" const char *larecomp_version(void);  // runtime/ui/launcher.mm (LARECOMP_VERSION)

// The public half of the key that signs every manifest (the UPDATE_SIGNING_KEY secret; tools/update_sign.cpp). The
// same key signs the macOS updates for Sparkle (SUPublicEDKey in tools/bundle_macos.sh, base64 there). Never change
// it: builds out there only accept manifests signed by this one.
#define UPDATE_PUBLIC_KEY "ff5d19bca25dab8d425793da6cdcd9736ed27b306b9e166f15dbf027fd8f7942"
#define DOWNLOAD_URL "https://github.com/peiikai/LASRecomp/releases/download"

// Where the app is: the folder whose files the manifest lists (Windows), or the AppImage's folder and its name
static bool app_location(std::string *dir, std::string *appimage_name, const char **why) {
#ifdef _WIN32
    if (const char *t = getenv("LARECOMP_UPDATE_APP")) { *dir = t; return true; }
#ifndef LARECOMP_ZIP_BUILD
    if (why) *why = "not the release zip (a build from source)";
    return false;
#endif
    char exe[1100];
    if (!plat_exe_path(exe, sizeof exe)) { if (why) *why = "can't find the exe"; return false; }
    std::string e = exe;
    for (char &c : e) if (c == '\\') c = '/';
    size_t sl = e.rfind('/');
    if (sl == std::string::npos) { if (why) *why = "can't find the exe"; return false; }
    *dir = e.substr(0, sl);
    (void)appimage_name;
    return true;
#else
    const char *a = getenv("APPIMAGE");
    if (!a || a[0] != '/') { if (why) *why = "not run as an AppImage"; return false; }
    // $APPIMAGE and $APPDIR are inherited: a build started from another AppImage's process tree (the tarball, a
    // build from source) has them too. Only the AppImage's own program, inside its mounted $APPDIR, may replace it.
    const char *d = getenv("APPDIR");
    char exe[1100], rd[PATH_MAX], re[PATH_MAX];
    size_t n;
    if (!d || !*d || !plat_exe_path(exe, sizeof exe) || !realpath(d, rd) || !realpath(exe, re) ||
        strncmp(re, rd, n = strlen(rd)) || (re[n] != '/' && rd[n - 1] != '/')) {
        if (why) *why = "not run from this AppImage";
        return false;
    }
    std::string p = a;
    size_t sl = p.rfind('/');
    *dir = sl == 0 ? "/" : p.substr(0, sl);
    *appimage_name = p.substr(sl + 1);
    return !appimage_name->empty();
#endif
}

static void end_process(void) {
#if defined(_WIN32) || defined(__linux__)
    plat_terminate();
#else
    _exit(0);  // (the end-to-end test on macOS)
#endif
}

// ---- start and start screen
static void restart_app(const std::string &dir, const std::string &appimage_name);

// One copy at a time looks after an update: a second copy started while the first is between its first start and
// the start screen would take that for a new version that never got there and roll back under the running one. The
// first takes <app>/.lasrecomp-update.lock (held until it ends, or until it starts the new version: restart_app);
// a copy that finds it held leaves the update alone. The copy that downloads and swaps takes it too (update_thread),
// so one started during the swap doesn't restore under it. Where the lock can't be made at all (a folder it can't
// write), nothing changes from before. On Windows the file is opened shared and the lock is a byte range past its
// end (LockFileEx, like flock): a sync client or a scan that has the file open is not taken for another copy.
#ifdef _WIN32
static HANDLE g_instance = INVALID_HANDLE_VALUE;
#else
static int g_instance = -1;
#endif
static pthread_mutex_t g_instance_lock = PTHREAD_MUTEX_INITIALIZER;  // (the update thread and the main thread use it)
#ifdef _WIN32
static bool g_instance_valid(void) { return g_instance != INVALID_HANDLE_VALUE; }
#else
static bool g_instance_valid(void) { return g_instance >= 0; }
#endif
#ifdef _WIN32
// (unlocked before the close: Windows lets go of a closed handle's locks in its own time, and the next start may be
//  looking for it right then)
static void instance_unlock_close(void) {
    OVERLAPPED ov = {};
    ov.OffsetHigh = 0x40000000;
    UnlockFileEx(g_instance, 0, 1, 0, &ov);
    CloseHandle(g_instance), g_instance = INVALID_HANDLE_VALUE;
}
#endif
// Set when this process's own update took the lock (update_thread): the start screen leaves it alone then
static std::atomic<bool> g_update_took_lock{false};
static bool another_copy_has_it_locked(const std::string &dir);
static bool another_copy_has_it(const std::string &dir) {
    pthread_mutex_lock(&g_instance_lock);
    bool r = another_copy_has_it_locked(dir);
    pthread_mutex_unlock(&g_instance_lock);
    return r;
}
static bool another_copy_has_it_locked(const std::string &dir) {
    std::string f = upd_join(dir, UPD_LOCK);
#ifdef _WIN32
    if (g_instance != INVALID_HANDLE_VALUE) return false;
    wchar_t w[1100];
    if (!MultiByteToWideChar(CP_UTF8, 0, f.c_str(), -1, w, 1100)) return false;
    g_instance = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, NULL);
    // (a sharing violation: an older nightly, from before LockFileEx here, holds it unshared)
    if (g_instance == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    OVERLAPPED ov = {};
    ov.OffsetHigh = 0x40000000;  // (a byte no reader touches: the lock blocks other locks, not reads)
    if (LockFileEx(g_instance, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) return false;
    bool held = GetLastError() == ERROR_LOCK_VIOLATION;
    CloseHandle(g_instance), g_instance = INVALID_HANDLE_VALUE;
    return held;
#else
    if (g_instance >= 0) return false;
    g_instance = open(f.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (g_instance < 0) return false;
    if (flock(g_instance, LOCK_EX | LOCK_NB) == 0) return false;
    bool held = errno == EWOULDBLOCK;
    close(g_instance), g_instance = -1;
    return held;
#endif
}
// Whether another copy holds the lock now, without keeping it (a quick try, let go at once when it's free). The
// answer is kept 2 s: the start screen asks every frame, and a copy starting in the instant it's tried sees it held
static bool lock_held_elsewhere(const std::string &dir) {
    static std::string last_dir;
    static bool last_held;
    static std::chrono::steady_clock::time_point last_at;
    auto now = std::chrono::steady_clock::now();
    pthread_mutex_lock(&g_instance_lock);
    bool mine = g_instance_valid(), held = false;
    if (!mine && dir == last_dir && now - last_at < std::chrono::seconds(2)) held = last_held;
    else if (!mine) {
        held = another_copy_has_it_locked(dir);
#ifdef _WIN32
        if (g_instance != INVALID_HANDLE_VALUE) instance_unlock_close();
#else
        if (g_instance >= 0) close(g_instance), g_instance = -1;
#endif
        last_dir = dir, last_held = held, last_at = now;
    }
    pthread_mutex_unlock(&g_instance_lock);
    return held;
}
static void instance_release(void) {
    pthread_mutex_lock(&g_instance_lock);
#ifdef _WIN32
    if (g_instance != INVALID_HANDLE_VALUE) instance_unlock_close();
#else
    if (g_instance >= 0) close(g_instance), g_instance = -1;
#endif
    pthread_mutex_unlock(&g_instance_lock);
}
// A swap that failed and couldn't be put back: its work folder (old/ and the journal) waits for the next start to undo
// it, and another try would delete that (update_thread starts by clearing the work folder). Update stays off till then;
// also when the start's own undo couldn't finish (update_boot: the journal is still there).
static std::atomic<bool> g_undo_pending{false};

void update_release_lock(void) { instance_release(); }

void update_boot(void) {
    std::string dir, name;
    if (!app_location(&dir, &name, NULL)) return;
    UpdPaths p{dir};
    if (!upd_exists(p.work())) return;
    if (another_copy_has_it(dir)) {
        fprintf(stderr, "[update] another copy is running from this folder: it looks after the update\n");
        return;
    }
    int r = upd_boot(p, larecomp_version());
    if (r == UPD_BOOT_RESTORED) {
        fprintf(stderr, "[update] the update didn't finish or the new version never reached the start screen: the "
                        "previous version is back\n");
        restart_app(dir, name);
    } else if (r == UPD_BOOT_STARTED) fprintf(stderr, "[update] first start of %s after the update\n", larecomp_version());
    else {
        UpdJournal j;
        if (upd_read_journal(p, &j) && (j.state == "swapping" || j.state == "started")) {
            g_undo_pending = true;
            fprintf(stderr, "[update] an unfinished update couldn't be undone yet (a file in use?): Update stays off, the "
                            "next start tries again\n");
        }
    }
}

void update_reached_start_screen(void) {
    // (done once it's decided; a copy that found the lock held by another tries again at its next start screen: the
    //  game booting after the start screen, or a "Title screen" reboot)
    static bool done;
    if (done) return;
    std::string dir, name;
    if (!app_location(&dir, &name, NULL)) { done = true; return; }
    UpdPaths p{dir};
    // (the undo update_boot couldn't finish: the work folder stays for the next start)
    if (g_undo_pending || !upd_exists(p.work())) { done = true; return; }
    if (g_update_took_lock) { done = true; return; }  // (this copy's own update: the lock is its own, till it restarts)
    // (ours already from update_boot, or taken now: a copy that held it at this one's start may have ended since,
    //  before its start screen, and this copy keeps the update for it)
    if (another_copy_has_it(dir)) return;
    done = true;
    UpdJournal j;
    bool have = upd_read_journal(p, &j);
    // Only the version the update installed keeps it: a copy of the old version that was started before the update
    // and reaches its start screen now must not commit a new version that never got there. "installed" for this
    // version: it started while another copy held the lock (update_boot left the journal alone) and got here
    bool ours = !have || j.version == larecomp_version();
    if (ours || (j.state != "started" && j.state != "installed")) {
        if (ours && have && j.state == "installed") upd_set_state(p, "started");
        upd_commit(p);
    }
    // Not kept (another version's, swapping, or the journal couldn't be marked): the lock goes. Held, the version
    // that keeps it would find "another copy" at its start and its start screen, and the next start after this copy
    // ends would put back a version that ran fine
    if (upd_exists(p.work())) instance_release();
}

int update_available(const char **why) {
    if (g_undo_pending) { if (why) *why = update_why_undo; return 0; }
    std::string dir, name;
    if (!app_location(&dir, &name, why)) return 0;
    {   // (another copy's: it failed and couldn't put it back, it's swapping, it's restarting into the new version
        //  (installed), or it's between its first start and the start screen)
        UpdPaths p{dir};
        UpdJournal j;
        if (upd_exists(p.work()) && upd_read_journal(p, &j) &&
            (j.state == "swapping" || j.state == "started" || j.state == "installed")) {
            // (that copy still running, or the new version about to start: nothing to undo, it finishes by itself)
            if (why) *why = j.state == "installed" || lock_held_elsewhere(dir) ? update_why_busy : update_why_undo;
            return 0;
        }
    }
    if (!upd_dir_writable(dir)) { if (why) *why = "the app's folder isn't writable"; return 0; }
#ifndef _WIN32
    if (access((dir + "/" + name).c_str(), W_OK) != 0) { if (why) *why = "the AppImage isn't writable"; return 0; }
#endif
    return 1;
}

// ---- the update itself (one background thread)
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_state = UPDATE_IDLE;
static std::string g_msg;
static std::atomic<uint64_t> g_total{0};
static std::string g_part;  // the file being downloaded (its size is the progress)
static std::atomic<bool> g_cancel{false};
static std::string g_dir, g_name;

static void set_status(int st, const std::string &msg) {
    pthread_mutex_lock(&g_lock);
    g_state = st, g_msg = msg;
    pthread_mutex_unlock(&g_lock);
    fprintf(stderr, "[update] %s\n", msg.c_str());
}

// url -> path with curl (the update check's: macOS and Windows 10+ ship it; Linux: the system's). false: not there.
// Only this thread touches the process: plat_proc_wait and plat_proc_kill both free it, so update_cancel just sets
// g_cancel and the download is stopped here.
static bool fetch(const std::string &url, const std::string &path, int max_secs) {
#ifdef _WIN32
    const char *sr = getenv("SystemRoot");
    std::string curl = std::string(sr ? sr : "C:\\Windows") + "\\System32\\curl.exe";
#else
    std::string curl = "/usr/bin/curl";
#endif
    std::string secs = std::to_string(max_secs), ua = std::string("LASRecomp/") + larecomp_version();
    const char *av[] = {curl.c_str(), "-fsSL", "--retry", "2", "--max-time", secs.c_str(), "-A", ua.c_str(), "-o",
                        path.c_str(), url.c_str(), NULL};
    remove(path.c_str());
    PlatProc pr = plat_spawn(av, NULL, false);
    if (!pr) return false;
    int rc;
    while ((rc = plat_proc_wait(pr, false)) < 0) {
        if (g_cancel) { plat_proc_kill(pr); return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return rc == 0 && !g_cancel;
}

static bool read_text(const std::string &path, std::string *out, size_t max) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char b[8192];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0 && out->size() <= max) out->append(b, n);
    fclose(f);
    return out->size() <= max;
}

struct Job { std::string tag, platform; long long min_stamp; };

static void *update_thread(void *arg) {
    Job job = *(Job *)arg;
    delete (Job *)arg;
    UpdPaths p{g_dir};
    auto fail = [&](const std::string &why) {
        upd_remove_tree(p.work());
        set_status(UPDATE_FAILED, g_cancel ? std::string("Cancelled.") : why);
        return (void *)NULL;
    };
    if (another_copy_has_it(g_dir)) {  // (theirs: leave the work folder alone, it may be mid-update)
        set_status(UPDATE_FAILED, "Another copy of the game is running from this folder. Close it, then try again.");
        return NULL;
    }
    g_update_took_lock = true;
    upd_remove_tree(p.work());  // (an earlier attempt's leftovers)
    if (upd_mkdir(p.work().c_str()) != 0) return fail("Can't write in the app's folder.");
    const char *base = getenv("LARECOMP_UPDATE_URL");
    std::string url = std::string(base && *base ? base : DOWNLOAD_URL) + "/" + job.tag + "/";

    // the manifest: signed by our key, for this platform, the version that was offered
    set_status(UPDATE_RUNNING, "Checking the update");
    std::string mpath = upd_join(p.work(), "manifest.txt"), text, why;
    if (!fetch(url + "update-" + job.platform + ".txt", mpath, 60) || !read_text(mpath, &text, 1 << 20))
        return fail("Couldn't get the update's details.");
    uint8_t pub[32];
    const char *k = base && *base ? getenv("LARECOMP_UPDATE_KEY") : NULL;  // (tests: their own key, own server)
    upd_hex(k && *k ? k : UPDATE_PUBLIC_KEY, pub, 32);
    UpdManifest m;
    if (!upd_parse_manifest(text, pub, &m, &why)) return fail("The update's details failed the check (" + why + ").");
    if (m.platform != job.platform) return fail("The update is for another platform.");
    if (job.tag == "nightly") {
        long long stamp = 0;  // nightly-<YYYYMMDDHHMM>-<commit>
        if (m.version.compare(0, 8, "nightly-") || sscanf(m.version.c_str() + 8, "%12lld", &stamp) != 1 ||
            stamp <= job.min_stamp)
            return fail("The update isn't newer than this version.");
    } else if (m.version != job.tag) return fail("The update's details are for another version.");
#ifdef _WIN32
    if (m.files.empty()) return fail("The update lists no files.");
#else
    if (!m.files.empty()) return fail("The update isn't an AppImage.");
#endif

    // the file
    set_status(UPDATE_RUNNING, "Downloading");
    std::string dl = upd_join(p.work(), "download");
    pthread_mutex_lock(&g_lock);
    g_part = dl, g_total = m.asset_size;
    pthread_mutex_unlock(&g_lock);
    bool got = fetch(url + m.asset, dl, 3600);
    pthread_mutex_lock(&g_lock);
    g_part.clear();
    pthread_mutex_unlock(&g_lock);
    if (!got) return fail("The download didn't finish.");
    set_status(UPDATE_RUNNING, "Checking the download");
    uint64_t size = 0;
    if (upd_file_sha256(dl, &size) != m.asset_sha256 || size != m.asset_size) return fail("The download is damaged.");

    // staged in new/, every file checked, then swapped
    std::vector<UpdFile> files = m.files;
#ifdef _WIN32
    set_status(UPDATE_RUNNING, "Unpacking");
    char zwhy[256] = "";
    ZipReader *z = zip_open(dl.c_str(), zwhy, sizeof zwhy);
    if (!z) return fail(std::string("Can't open the download (") + zwhy + ").");
    bool ok = zip_extract(z, "LAS Recomp", p.new_dir().c_str(), zwhy, sizeof zwhy, NULL);
    zip_close(z);
    if (!ok) return fail(std::string("Can't unpack the download (") + zwhy + ").");
#else
    upd_mkdir(p.new_dir().c_str());
    if (!upd_move(dl, upd_join(p.new_dir(), g_name)) || chmod(upd_join(p.new_dir(), g_name).c_str(), 0755) != 0)
        return fail("Can't prepare the AppImage.");
    files = {UpdFile{g_name, m.asset_size, m.asset_sha256}};
#endif
    if (!upd_check_staged(p.new_dir(), files, &why)) return fail("The update is damaged (" + why + ").");
    if (g_cancel) return fail("Cancelled.");
    set_status(UPDATE_RUNNING, "Installing");
    if (!upd_swap(p, files, m.version, larecomp_version(), &why)) {
        UpdJournal j;
        if (!upd_read_journal(p, &j) || upd_restore(p, j))  // (back to how it was)
            return fail("The update couldn't be installed (" + why + "). Nothing was changed.");
        // couldn't put it all back: the work folder (old/ and the journal) stays for the next start to finish it
        g_undo_pending = true;
        set_status(UPDATE_FAILED, "The update couldn't be installed (" + why + "). Start the game again to undo it.");
        return (void *)NULL;
    }
    remove(dl.c_str());
    upd_remove_tree(p.new_dir());
    set_status(UPDATE_DONE, "Installed " + m.version);
    return NULL;
}

void update_start(const char *tag, const char *platform, long long min_nightly_stamp) {
    pthread_mutex_lock(&g_lock);
    bool busy = g_state == UPDATE_RUNNING;
    pthread_mutex_unlock(&g_lock);
    if (busy) return;
    const char *why = NULL;
    if (!update_available(&why)) { set_status(UPDATE_FAILED, std::string("Update isn't possible here: ") + why + "."); return; }
    app_location(&g_dir, &g_name, NULL);
    g_cancel = false;
    set_status(UPDATE_RUNNING, std::string("Updating to ") + tag);
    pthread_t t;
    if (pthread_create(&t, NULL, update_thread, new Job{tag, platform, min_nightly_stamp}) == 0) pthread_detach(t);
    else set_status(UPDATE_FAILED, "Couldn't start the update.");
}

void update_cancel(void) { g_cancel = true; }  // (fetch stops curl; the update thread cleans up)

int update_status(double *frac, char *msg, int n) {
    pthread_mutex_lock(&g_lock);
    int st = g_state;
    if (n > 0) snprintf(msg, (size_t)n, "%s", g_msg.c_str());
    std::string part = g_part;
    pthread_mutex_unlock(&g_lock);
    if (frac) {
        *frac = -1;
        struct stat s;
        if (!part.empty() && g_total && stat(part.c_str(), &s) == 0) *frac = fmin(1.0, (double)s.st_size / (double)g_total);
    }
    return st;
}

// What this process passed down to its own relaunches (the same version): the new version starts as a fresh launch,
// its own session log with its own "[info]" header (runtime/main.c, runtime/platform/windows.c)
static void fresh_launch_env(void) {
    static const char *const vars[] = {"LASRECOMP_LOG_FILE", "LASRECOMP_INFO_LOGGED", "LARECOMP_REEXEC", "LARECOMP_REEXEC_WHY"};
    for (const char *v : vars) {
#ifdef _WIN32
        _putenv_s(v, "");
        SetEnvironmentVariableA(v, NULL);
#else
        unsetenv(v);
#endif
    }
}

static void restart_app(const std::string &dir, const std::string &appimage_name) {
    if (getenv("LARECOMP_UPDATE_NO_RESTART")) { fprintf(stderr, "[update] not restarting (test)\n"); fflush(stderr); end_process(); }
    fflush(stdout), fflush(stderr);
    instance_release();  // (the new start must find the lock free: this process ends right after)
#ifdef _WIN32
    (void)appimage_name;
    char exe[1100];
    std::string path = getenv("LARECOMP_UPDATE_APP") || !plat_exe_path(exe, sizeof exe) ? dir + "/lasrecomp.exe" : exe;
    std::string cmd = "\"" + path + "\"";
    wchar_t wpath[1100], wcmd[1200], wdir[1100];
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath, 1100);
    MultiByteToWideChar(CP_UTF8, 0, cmd.c_str(), -1, wcmd, 1200);
    // (started in the app's folder, as from Explorer: the current folder may be the data folder, where an extracted/
    //  would put the new start in dev mode - rt_paths_restart does the same)
    bool have_dir = MultiByteToWideChar(CP_UTF8, 0, dir.c_str(), -1, wdir, 1100) != 0;
    fresh_launch_env();
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    // (started on its own, not waited for: this process ends now, so nothing keeps the old files open)
    if (CreateProcessW(wpath, wcmd, NULL, NULL, FALSE, 0, NULL, have_dir ? wdir : NULL, &si, &pi)) {
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
        end_process();
    }
    fprintf(stderr, "[update] can't start %s (%lu)\n", path.c_str(), GetLastError());
#else
    std::string path = upd_join(dir, appimage_name);
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        // (the new AppImage's runtime sets its own; these name the old one's mount)
        unsetenv("APPIMAGE"), unsetenv("APPDIR"), unsetenv("ARGV0");
        fresh_launch_env();
        if (const char *owd = getenv("OWD")) { if (chdir(owd) != 0) {} }
        unsetenv("OWD");
        execl(path.c_str(), path.c_str(), (char *)NULL);
        _exit(127);
    }
    if (pid > 0) end_process();
    fprintf(stderr, "[update] can't start %s: %s\n", path.c_str(), strerror(errno));
#endif
}

void update_restart(void) {
    pthread_mutex_lock(&g_lock);
    bool done = g_state == UPDATE_DONE;
    pthread_mutex_unlock(&g_lock);
    if (done) restart_app(g_dir, g_name);
}
#endif
