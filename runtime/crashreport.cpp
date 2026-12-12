// Opt-in crash reports (runtime/crashreport.h): sentry-native with its crashpad backend.
//
// The setup follows borealis' sentry module (github.com/encounter/borealis, src/sentry.cpp and
// src/sentry_config.cpp, MIT licence, Copyright (c) 2026 Luke Street), as used by Dusklight: consent required before
// anything is sent, the database in the cache folder, the log attached, release <app>@<version>, branch and build type
// tags, environment overrides for debugging. Ours keeps the consent in larecomp.ini (settings.crash_reports) and
// attaches a copy of the log with the home folder written as ~ (crashreport_on_crash).
//
// Debug overrides (environment):
//   LARECOMP_SENTRY_ENABLED=0     no crash reporting this run
//   LARECOMP_SENTRY_DSN=<dsn>     report to another project (also makes a CRASH_REPORTS=1 build without a DSN report)
//   LARECOMP_SENTRY_DEBUG=1       sentry's own log lines in lasrecomp.log
//   LARECOMP_SENTRY_ENVIRONMENT=x the report's environment instead of the build's (release / nightly / development)
//   LARECOMP_CRASH_TEST=<kind>[:<seconds>]  a deliberate crash after <seconds> (default 5) on its own thread, to test
//                                 the whole path: segv (a bad write), abort (abort()), fatal (the runtime's FATAL)
#include "crashreport.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern "C" {
#include "platform.h"
#include "settings.h"
}

#ifndef LARECOMP_SENTRY
#define LARECOMP_SENTRY 0
#endif

#if LARECOMP_SENTRY
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include <sentry.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif
#ifdef __APPLE__
#include <sys/param.h>
#include <mach/mach.h>
#endif
#ifndef O_BINARY
#define O_BINARY 0
#endif

#ifndef LARECOMP_SENTRY_DSN
#define LARECOMP_SENTRY_DSN ""
#endif
#ifndef LARECOMP_SENTRY_ENV
#define LARECOMP_SENTRY_ENV "development"
#endif
#ifndef LARECOMP_GIT_BRANCH
#define LARECOMP_GIT_BRANCH "unknown"
#endif

extern "C" const char *larecomp_version(void);  // runtime/ui/launcher.mm
extern "C" const char *rt_data_root(void);      // runtime/paths.h
extern "C" const char *plat_log_path(void);     // runtime/platform/<os>.c: lasrecomp.log ("" when none)
extern "C" void rt_fatal_trace(void);

static const char *g_env_scrub = "not run";  // crashreport_move_env's path, for the log (crashreport_init)
static size_t g_env_cleared;                 // (strings, or the block's bytes)
static bool g_ready;                  // built in, a DSN and crashpad_handler: the question and the Settings row show
static bool g_on;                     // sentry_init succeeded: only once the player said yes (user 2026-12-06 - with no
                                      // or no answer crashpad never runs, so no crash dump is ever written)
static volatile bool g_started;       // guest threads have run
static char g_dsn[300], g_handler[1100], g_db[1100];
static char g_log[1100];              // the log the report copies
static char g_copy[1100];             // the copy (in the database folder): the report's attachment
static char g_home[2][600];           // the home folder as the log may spell it (Windows: \ and /)
static size_t g_home_len[2];

static bool truthy(const char *v) {
    return v && (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on"));
}

// lasrecomp.log, or (a run from a terminal or test script) the file stderr goes to
static void find_log(void) {
    const char *p = plat_log_path();
    if (p && *p) { snprintf(g_log, sizeof g_log, "%s", p); return; }
#if defined(__APPLE__)
    char path[MAXPATHLEN];
    struct stat st;
    if (!fstat(2, &st) && S_ISREG(st.st_mode) && fcntl(2, F_GETPATH, path) != -1) snprintf(g_log, sizeof g_log, "%s", path);
#elif defined(__linux__)
    char path[1024];
    struct stat st;
    ssize_t n = readlink("/proc/self/fd/2", path, sizeof path - 1);
    if (n > 0 && !fstat(2, &st) && S_ISREG(st.st_mode)) path[n] = 0, snprintf(g_log, sizeof g_log, "%s", path);
#elif defined(_WIN32)
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    wchar_t w[1024];
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) == FILE_TYPE_DISK) {
        DWORD n = GetFinalPathNameByHandleW(h, w, 1024, FILE_NAME_NORMALIZED);
        if (n > 0 && n < 1024) {
            const wchar_t *p = wcsncmp(w, L"\\\\?\\", 4) ? w : w + 4;  // (without the \\?\ prefix)
            WideCharToMultiByte(CP_UTF8, 0, p, -1, g_log, sizeof g_log, NULL, NULL);
        }
    }
#endif
}

static void find_home(void) {
#ifdef _WIN32
    const char *h = getenv("USERPROFILE");
#else
    const char *h = getenv("HOME");
#endif
    if (!h || strlen(h) < 4 || strlen(h) >= sizeof g_home[0]) return;  // (a home of "/" or "C:\": nothing to hide)
    snprintf(g_home[0], sizeof g_home[0], "%s", h);
    while (g_home[0][0] && strchr("/\\", g_home[0][strlen(g_home[0]) - 1])) g_home[0][strlen(g_home[0]) - 1] = 0;
    g_home_len[0] = strlen(g_home[0]);
#ifdef _WIN32
    snprintf(g_home[1], sizeof g_home[1], "%s", g_home[0]);
    for (char *c = g_home[1]; *c; c++) if (*c == '\\') *c = '/';
    g_home_len[1] = strcmp(g_home[0], g_home[1]) ? g_home_len[0] : 0;
#endif
}

#ifdef _WIN32
static std::wstring wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}
#endif

static void make_dir(const char *p) {
#ifdef _WIN32
    _wmkdir(wide(p).c_str());
#else
    mkdir(p, 0755);
#endif
}

static void *crash_test_thread(void *arg) {
    const char *spec = (const char *)arg;
    const char *colon = strchr(spec, ':');
    int secs = colon ? atoi(colon + 1) : 5;
    for (int i = 0; i < secs * 10; i++) usleep(100000);
    fprintf(stderr, "[crashreport] LARECOMP_CRASH_TEST: crashing now (%s)\n", spec);
    if (!strncmp(spec, "abort", 5)) abort();
    if (!strncmp(spec, "fatal", 5)) { fprintf(stderr, "LARECOMP_CRASH_TEST fatal error\n"); rt_fatal_trace(); }
    *(volatile int *)(uintptr_t)0x10 = 1;  // segv
    return NULL;
}

// sentry-native and crashpad up: only with the player's yes
static bool start(void) {
    if (g_on) return true;
    const char *env = getenv("LARECOMP_SENTRY_ENVIRONMENT");
    if (!env || !*env) env = LARECOMP_SENTRY_ENV;
    const char *ver = larecomp_version();
    std::string release = std::string("reawakening@") + ver;
    const char *kind = !strncmp(ver, "nightly-", 8) ? "nightly" : !strncmp(ver, "test-", 5) ? "test" : env;
    make_dir(g_db);
    sentry_options_t *o = sentry_options_new();
    if (!o) return false;
    sentry_options_set_dsn(o, g_dsn);
    sentry_options_set_release(o, release.c_str());
    sentry_options_set_environment(o, env);
    sentry_options_set_debug(o, truthy(getenv("LARECOMP_SENTRY_DEBUG")));
    sentry_options_set_require_user_consent(o, 1);  // (given right after: started only for a yes)
    sentry_options_set_auto_session_tracking(o, 0);  // (crash reports only: no per-launch session pings)
    sentry_options_set_max_breadcrumbs(o, 0);
    sentry_options_set_cache_keep(o, 1);
#ifdef _WIN32
    sentry_options_set_handler_pathw(o, wide(g_handler).c_str());
    sentry_options_set_database_pathw(o, wide(g_db).c_str());
    if (g_log[0]) sentry_options_add_attachmentw(o, wide(g_copy).c_str());
#else
    sentry_options_set_handler_path(o, g_handler);
    sentry_options_set_database_path(o, g_db);
    if (g_log[0]) sentry_options_add_attachment(o, g_copy);
#endif
    if (sentry_init(o) != 0) { fprintf(stderr, "[crashreport] sentry_init failed\n"); return false; }
    g_on = true;
    sentry_user_consent_give();
    sentry_set_tag("git_branch", LARECOMP_GIT_BRANCH);
    sentry_set_tag("build_type", kind);
    // ours first again (crashpad's handlers went in on top when it started after them: Linux signal handlers,
    // Windows' unhandled-exception filter), handing the crash on to crashpad's
    plat_crash_handler_install();
    fprintf(stderr, "[crashreport] sending crash reports (%s, %s)\n", release.c_str(), env);
    return true;
}

void crashreport_init(void) {
    if (g_ready) return;
#ifndef _WIN32
    fprintf(stderr, "[crashreport] environment off the stack: %s (%zu)\n", g_env_scrub, g_env_cleared);
#endif
    const char *en = getenv("LARECOMP_SENTRY_ENABLED");
    if (en && *en && !truthy(en)) { fprintf(stderr, "[crashreport] off (LARECOMP_SENTRY_ENABLED)\n"); return; }
    const char *dsn = getenv("LARECOMP_SENTRY_DSN");
    if (!dsn || !*dsn) dsn = LARECOMP_SENTRY_DSN;
    if (!*dsn) { fprintf(stderr, "[crashreport] not set up in this build\n"); return; }
    snprintf(g_dsn, sizeof g_dsn, "%s", dsn);

    char exe[1024];
    if (!plat_exe_path(exe, sizeof exe)) return;
    char *slash = strrchr(exe, '/');
#ifdef _WIN32
    char *bs = strrchr(exe, '\\');
    if (!slash || (bs && bs > slash)) slash = bs;
    snprintf(g_handler, sizeof g_handler, "%.*s/crashpad_handler.exe", slash ? (int)(slash - exe) : 1, slash ? exe : ".");
#else
    snprintf(g_handler, sizeof g_handler, "%.*s/crashpad_handler", slash ? (int)(slash - exe) : 1, slash ? exe : ".");
#endif
    struct stat st;
    if (stat(g_handler, &st)) { fprintf(stderr, "[crashreport] off: no crashpad_handler next to the program\n"); return; }
    char cache[1100];
    snprintf(cache, sizeof cache, "%s/cache", rt_data_root());
    make_dir(cache);
    snprintf(g_db, sizeof g_db, "%s/crashreports", cache);
    snprintf(g_copy, sizeof g_copy, "%s/lasrecomp.log", g_db);
    remove(g_copy);  // (an earlier crash's copy: never attached to this run's report)
    find_log();
    find_home();
    g_ready = true;
    if (g_settings.crash_reports > 0) start();
    else fprintf(stderr, "[crashreport] built in; not sending (%s)\n", g_settings.crash_reports == 0 ? "turned off" : "not asked yet");

    static char test[64];
    const char *t = getenv("LARECOMP_CRASH_TEST");
    if (t && *t) {
        snprintf(test, sizeof test, "%s", t);
        pthread_t th;
        if (!pthread_create(&th, NULL, crash_test_thread, test)) pthread_detach(th);
    }
}

void crashreport_shutdown(void) {
    if (g_on) sentry_close(), g_on = false;
}

bool crashreport_available(void) { return g_ready; }

bool crashreport_active(void) { return g_on && g_settings.crash_reports > 0; }
void crashreport_game_started(void) { g_started = true; }

#ifdef __APPLE__
// macOS: crashpad gets crashes from the kernel, on these ports, not from our handlers. Taken off with the player's no
// (else it goes on writing dumps until the game quits), back on with a yes.
static void crash_ports(bool on) {
    static exception_mask_t masks[EXC_TYPES_COUNT];
    static mach_port_t ports[EXC_TYPES_COUNT];
    static exception_behavior_t behaviors[EXC_TYPES_COUNT];
    static thread_state_flavor_t flavors[EXC_TYPES_COUNT];
    static mach_msg_type_number_t n;
    static bool off;
    if (on != off) return;
    if (!on) {
        n = EXC_TYPES_COUNT;
        if (task_swap_exception_ports(mach_task_self(), EXC_MASK_CRASH | EXC_MASK_RESOURCE | EXC_MASK_GUARD, MACH_PORT_NULL,
                                      EXCEPTION_DEFAULT, THREAD_STATE_NONE, masks, &n, ports, behaviors, flavors) != KERN_SUCCESS)
            return;
    } else
        for (mach_msg_type_number_t i = 0; i < n; i++)
            task_set_exception_ports(mach_task_self(), masks[i], ports[i], behaviors[i], flavors[i]);
    off = !on;
}
#endif

// Yes: crashpad starts now (Linux with the game running: at the next start). No: nothing more is sent; crashpad
// (already running from a yes earlier this session) stays until the game quits, our handlers hand it no crash and the
// consent is taken back - stopping it under the handlers chained to it isn't safe - and doesn't start next time.
void crashreport_set(bool on) {
    g_settings.crash_reports = on ? 1 : 0;
    settings_save();
    if (!g_ready) return;
#ifdef __APPLE__
    if (g_on) crash_ports(on);
#endif
    if (on && g_on) sentry_user_consent_give();  // (yes again after a no)
#ifdef __linux__
    // crashpad's SIGSEGV handler is on top of ours until start() puts ours back: a page-tracking fault of the
    // running game in between would count as a crash
    else if (on && g_started) fprintf(stderr, "[crashreport] sending from the next start\n");
#endif
    else if (on) start();
    else if (g_on) sentry_user_consent_revoke();
    fprintf(stderr, "[crashreport] crash reports: %s\n", on ? "yes" : "no");
}

// ---- the crash: the log copied for the report, the home folder written as ~ (plain file calls, a static buffer)

static char g_buf[1 << 20];

static void put(int fd, const char *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return;
        p += w, n -= (size_t)w;
    }
}

// [from, to) of the log into out, home replaced
static void copy_scrubbed(int in, int out, long long from, long long to) {
    if (lseek(in, (off_t)from, SEEK_SET) < 0) return;
    size_t keep = 0, longest = g_home_len[0] > g_home_len[1] ? g_home_len[0] : g_home_len[1];
    long long left = to - from;
    for (;;) {
        size_t want = sizeof g_buf - keep;
        if ((long long)want > left) want = (size_t)left;
        ssize_t n = want ? read(in, g_buf + keep, want) : 0;
        bool last = n <= 0;
        if (n > 0) left -= n;
        size_t len = keep + (n > 0 ? (size_t)n : 0);
        // a match may start below `limit` only (the rest waits for the next read, unless this was the last)
        size_t limit = last ? len : !longest ? len : len >= longest ? len - (longest - 1) : 0;
        size_t done = 0, i = 0;
        while (i < limit) {
            size_t hit = 0;
            for (int h = 0; h < 2 && !hit; h++)
                if (g_home_len[h] && i + g_home_len[h] <= len && !memcmp(g_buf + i, g_home[h], g_home_len[h]))
                    hit = g_home_len[h];
            if (!hit) { i++; continue; }
            put(out, g_buf + done, i - done);
            put(out, "~", 1);
            i += hit, done = i;
        }
        if (done < limit) put(out, g_buf + done, limit - done), done = limit;
        if (last) { if (done < len) put(out, g_buf + done, len - done); return; }
        keep = len - done;
        memmove(g_buf, g_buf + done, keep);
    }
}

void crashreport_on_crash(void) {
    if (!g_on || !g_log[0] || g_settings.crash_reports <= 0) return;  // (no yes: no copy either)
    fflush(stderr);
    int in = open(g_log, O_RDONLY | O_BINARY);
    if (in < 0) return;
    int out = open(g_copy, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
    if (out < 0) { close(in); return; }
    struct stat st;
    long long size = fstat(in, &st) ? 0 : (long long)st.st_size;
    const long long head = 256 << 10, tail = 3 << 20;  // (a long session: its start and its last 3 MB)
    if (size <= head + tail) copy_scrubbed(in, out, 0, size);
    else {
        copy_scrubbed(in, out, 0, head);
        static const char cut[] = "\n[crashreport] ... (the middle of the log left out) ...\n";
        put(out, cut, sizeof cut - 1);
        copy_scrubbed(in, out, size - tail, size);
    }
    close(out);
    close(in);
}

#ifndef _WIN32
#ifndef __APPLE__
#include <sys/auxv.h>
#endif
extern char **environ;
// macOS and Linux start a program with its environment's strings at the top of the main thread's stack, and the
// minidump holds that stack whole: every variable of the shell the game was started from went into a report, tokens
// included (seen in a test dump). From here on getenv() reads heap copies, which the minidump doesn't hold, and the
// strings on the stack are cleared. First in main(), before anything keeps a getenv() pointer.
//
// Which strings: not just the ones environ names. A library injected before main() (DYLD_INSERT_LIBRARIES,
// LD_PRELOAD) may have put in its own with putenv / setenv: a read-only literal or libc's heap (clearing a putenv
// literal faulted, SIGBUS), and the stack string of a variable it replaced is then named by nothing (envp, main()'s
// own array, is environ until a variable is added: it changes too - seen on macOS). So the whole block: the kernel
// writes the environment's strings one after another right after the arguments' (argv), and the next strings after
// them are macOS's apple[] ones / Linux's program path (AT_EXECFN). Cleared only when every string envp still has
// on the stack lies in that block; otherwise those strings alone.
static bool main_stack(uintptr_t *lo, uintptr_t *hi) {
#ifdef __APPLE__
    *hi = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    *lo = *hi - pthread_get_stacksize_np(pthread_self());
    return *hi > *lo;
#else
    pthread_attr_t a;
    void *addr;
    size_t size;
    if (pthread_getattr_np(pthread_self(), &a)) return false;
    bool ok = !pthread_attr_getstack(&a, &addr, &size);
    pthread_attr_destroy(&a);
    *lo = (uintptr_t)addr, *hi = *lo + size;
    if (!ok || !size) return false;
    // glibc gives the main thread's top as the page above __libc_stack_end (argc's place), not the stack mapping's
    // end: the kernel's strings above it can lie past that page (some launches on the Linux VM: then none counted
    // as on the stack). The last string the kernel writes there, the program path (AT_EXECFN), ends the block.
    // (measured from that reported top, not the bottom: with a large or unlimited stack limit the bottom is far away)
    uintptr_t fn = (uintptr_t)getauxval(AT_EXECFN);
    if (fn >= *hi && fn - *hi < (64u << 20)) {
        uintptr_t end = fn + strlen((const char *)fn) + 1;
        if (end > *hi) *hi = end;
    }
    return true;
#endif
}
void crashreport_move_env(int argc, char **argv, char **envp, char **apple) {
    size_t n = 0;
    while (environ[n]) n++;
    char **e = (char **)malloc((n + 1) * sizeof *e);
    if (!e) return;
    for (size_t i = 0; i < n; i++)
        if (!(e[i] = strdup(environ[i]))) return;  // (out of memory at startup: left as it was)
    e[n] = NULL;
    environ = e;
    if (!envp) { g_env_scrub = "nothing (no envp)"; return; }
    uintptr_t lo = 0, hi = 0;
    bool bounds = main_stack(&lo, &hi);
    auto on_stack = [&](const char *p) { return bounds && (uintptr_t)p >= lo && (uintptr_t)p < hi; };
    // the block: from the end of the last argument to the next string the kernel wrote after the environment's
    uintptr_t from = 0, to = 0;
    if (argc > 0 && argv && on_stack(argv[argc - 1])) from = (uintptr_t)argv[argc - 1] + strlen(argv[argc - 1]) + 1;
#ifdef __APPLE__
    for (size_t i = 0; apple && apple[i]; i++)
        if (on_stack(apple[i]) && (uintptr_t)apple[i] >= from && (!to || (uintptr_t)apple[i] < to)) to = (uintptr_t)apple[i];
#else
    (void)apple;
    to = (uintptr_t)getauxval(AT_EXECFN);
#endif
    bool block = from && to > from && to <= hi && to - from < (8u << 20);
    size_t named = 0;
    for (size_t i = 0; envp[i]; i++) {
        if (!on_stack(envp[i])) continue;
        named++;
        uintptr_t s = (uintptr_t)envp[i], end = s + strlen(envp[i]) + 1;
        if (s < from || end > to) block = false;
    }
    if (block) {
        memset((void *)from, 0, to - from);
        g_env_scrub = "block", g_env_cleared = to - from;
    } else if (named) {
        for (size_t i = 0; envp[i]; i++)
            if (on_stack(envp[i])) memset(envp[i], 0, strlen(envp[i]));
        g_env_scrub = "strings", g_env_cleared = named;
    } else {
        // no stack bounds (glibc reads them from /proc/self/maps) or none of envp's strings inside them (a split
        // stack mapping, musl): on Linux the strings envp names above this function's frame - the stack grows down,
        // and libraries and the heap lie below it. Not on macOS: the shared cache and malloc's large zones lie above
        // the main stack there (a putenv literal would fault), and its stack bounds are always known.
#ifndef __APPLE__
        uintptr_t frame = (uintptr_t)__builtin_frame_address(0);
        for (size_t i = 0; envp[i]; i++)
            if ((uintptr_t)envp[i] > frame) memset(envp[i], 0, strlen(envp[i])), g_env_cleared++;
#endif
        g_env_scrub = g_env_cleared ? "strings above the frame" : "nothing";
    }
}
#else
void crashreport_move_env(int, char **, char **, char **) {}  // (Windows: crashpad leaves the environment block out, tools/build_sentry.sh)
#endif

#else  // built without crash reports

void crashreport_move_env(int, char **, char **, char **) {}

void crashreport_init(void) {}
void crashreport_shutdown(void) {}
bool crashreport_available(void) { return false; }
void crashreport_set(bool on) { g_settings.crash_reports = on ? 1 : 0; settings_save(); }
void crashreport_on_crash(void) {}
bool crashreport_active(void) { return false; }
void crashreport_game_started(void) {}

#endif

bool crashreport_should_ask(void) {
    if (!crashreport_available() || g_settings.crash_reports >= 0) return false;
    // (RecompLauncher starts are asked too - user 2026-12-06; its headless --prepare never starts crash reports)
    const char *nl = getenv("LARECOMP_NO_LAUNCHER");
    if ((nl && *nl && strcmp(nl, "0")) || getenv("LARECOMP_INPUT")) return false;  // (test runs)
    return true;
}
