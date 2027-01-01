// The self-updater's AppImage path end to end (runtime/update.cpp, built with LARECOMP_SELF_UPDATE_TEST), driven by
// tools/test_update_e2e.sh against a local web server: fetch the manifest, check it, download, check, swap, restart,
// first start, keep or roll back. This file stands in for the platform layer (curl as a child process, the exe path).
// Usage: test-update-e2e start <tag> <platform> <min nightly stamp> [restart]  |  boot [commit]  |  commit  |  available
//   (start: TEST_START_SCREEN reaches the start screen again after the update, before TEST_LOCK_PROBE;
//    commit: TEST_LOCK_PROBE says whether the lock is still held after it; TEST_BETWEEN runs, then a second start screen)
//   (start: TEST_CANCEL=<n> cancels the download n times as it runs, each followed by a new start;
//    the file TEST_STALL is removed before the last one)
//   (TEST_VERSION: the version this "build" is; APPIMAGE: the file it updates; APPDIR + TEST_EXE: where it runs)
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <mutex>
#include <set>

#include "platform.h"
#include "update.h"

extern char **environ;
// As on Windows, where plat_proc_wait (once it has ended) and plat_proc_kill free the process: using it after that,
// or both doing it, ends the test.
static std::mutex g_live_lock;
static std::set<PlatProc> g_live;
static void gone(PlatProc p) {
    std::lock_guard<std::mutex> l(g_live_lock);
    if (g_live.erase(p)) return;
    printf("a process was waited for or killed after it was gone\n");
    fflush(stdout);
    _exit(99);
}
extern "C" {
const char *larecomp_version(void) { return getenv("TEST_VERSION") ? getenv("TEST_VERSION") : "v1"; }
PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    (void)log_path, (void)append_log;
    pid_t pid;
    if (posix_spawn(&pid, argv[0], NULL, NULL, (char *const *)argv, environ) != 0) return 0;
    std::lock_guard<std::mutex> l(g_live_lock);
    g_live.insert((PlatProc)pid);
    return (PlatProc)pid;
}
int plat_proc_wait(PlatProc p, bool block) {
    int st = 0;
    if (waitpid((pid_t)p, &st, block ? 0 : WNOHANG) == 0) return -1;
    gone(p);
    return WIFEXITED(st) ? WEXITSTATUS(st) : PLAT_PROC_SIGNALED + WTERMSIG(st);
}
void plat_proc_kill(PlatProc p) {
    kill((pid_t)p, SIGKILL);
    waitpid((pid_t)p, NULL, 0);
    gone(p);
}
bool plat_exe_path(char *buf, size_t size) {  // (TEST_EXE: the program inside the "mounted AppImage", $APPDIR)
    return snprintf(buf, size, "%s", getenv("TEST_EXE") ? getenv("TEST_EXE") : "/nonexistent") > 0;
}
#ifdef __linux__
void plat_terminate(void) { _exit(0); }
#endif
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "";
    if (!strcmp(cmd, "available")) {
        const char *why = "";
        int a = update_available(&why);
        printf("available %d %s\n", a, a ? "" : why);
        return a ? 0 : 1;
    }
    if (!strcmp(cmd, "boot")) {
        update_boot();
        const char *why = "";
        int a = update_available(&why);
        printf("boot: continued\navailable %d %s\n", a, a ? "" : why);
        if (argc > 2 && !strcmp(argv[2], "commit")) update_reached_start_screen(), printf("committed\n");  // (same process)
        return 0;
    }
    if (!strcmp(cmd, "commit")) {
        update_reached_start_screen();
        printf("committed\n");
        if (const char *probe = getenv("TEST_LOCK_PROBE"))  // (a start screen that didn't keep it lets go of the lock)
            printf("lock after the start screen: %s\n", system(probe) ? "held" : "free");
        if (const char *between = getenv("TEST_BETWEEN")) {  // (then a second start screen: the game booting after it)
            if (system(between) != 0) return 1;
            update_reached_start_screen();
            printf("committed again\n");
        }
        return 0;
    }
    if (!strcmp(cmd, "start") && argc >= 5) {
        char msg[256];
        double frac;
        int st;
        for (int i = getenv("TEST_CANCEL") ? atoi(getenv("TEST_CANCEL")) : 0; i > 0; i--) {
            update_start(argv[2], argv[3], atoll(argv[4]));
            while ((st = update_status(&frac, msg, sizeof msg)) == UPDATE_RUNNING && strcmp(msg, "Downloading")) usleep(1000);
            usleep(i % 4 * 20000);  // (right away too, before curl runs)
            update_cancel();
            int ms = 0;
            while ((st = update_status(&frac, msg, sizeof msg)) == UPDATE_RUNNING && ms < 3000) usleep(1000), ms++;
            printf("%s: %s\n", st == UPDATE_FAILED && ms < 2000 ? "cancelled" : "not cancelled", msg);
        }
        if (const char *stall = getenv("TEST_STALL")) remove(stall);
        update_start(argv[2], argv[3], atoll(argv[4]));
        while ((st = update_status(&frac, msg, sizeof msg)) == UPDATE_RUNNING) usleep(20000);
        printf("%s: %s\n", st == UPDATE_DONE ? "done" : "failed", msg);
        fflush(stdout);
        if (getenv("TEST_START_SCREEN")) update_reached_start_screen();  // (its own update: leaves its lock alone)
        if (const char *probe = getenv("TEST_LOCK_PROBE")) {  // (exits 1 while someone holds the lock, 0 when it's free)
            printf("lock after the update: %s\n", system(probe) ? "held" : "free");
            update_release_lock();
            printf("lock after update_release_lock: %s\n", system(probe) ? "held" : "free");
            fflush(stdout);
        }
        if (st == UPDATE_DONE && argc > 5 && !strcmp(argv[5], "restart")) update_restart();
        return st == UPDATE_DONE ? 0 : 1;
    }
    fprintf(stderr, "usage: see the top of tools/test_update_e2e.cpp\n");
    return 2;
}
