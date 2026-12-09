// Windows waits on high-resolution timers (runtime/platform.h: plat_sleep_ns, plat_wake_*). Included once by
// runtime/platform/windows.c, and by tools/test_condvar.c so the kernel's wait tests run this path on Windows.
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <pthread.h>  // (nanosleep: winpthreads)
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#endif

uint64_t plat_now_ns(void);

// One high-resolution timer per thread (synchronization timer: a wait on it resets it; SetWaitableTimer too).
static HANDLE thread_timer(void) {
    static __thread HANDLE timer;
    static __thread bool tried;
    if (!tried) {
        tried = true;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);  // (before Windows 10 1803)
    }
    return timer;
}

static bool arm_timer(HANDLE timer, uint64_t ns) {  // relative
    LARGE_INTEGER due = {.QuadPart = -(LONGLONG)((ns + 99) / 100)};  // (100 ns units)
    return timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
}

bool plat_hires_waits(void) {
    static int on = -1;
    if (on < 0) on = !getenv("LARECOMP_HIRES_WAITS") || atoi(getenv("LARECOMP_HIRES_WAITS")) != 0;
    return on;
}

void plat_sleep_ns(uint64_t ns) {
    if (!ns) return;
    if (plat_hires_waits() && arm_timer(thread_timer(), ns)) { WaitForSingleObject(thread_timer(), INFINITE); return; }
    struct timespec ts = {(time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull)};
    nanosleep(&ts, NULL);
}

void *plat_wake_new(void) { return CreateEventW(NULL, FALSE, FALSE, NULL); }
void plat_wake_free(void *w) { if (w) CloseHandle(w); }
void plat_wake_signal(void *w) { SetEvent(w); }

bool plat_wake_wait(void *w, uint64_t deadline) {
    uint64_t now = plat_now_ns();
    if (deadline && now >= deadline) return WaitForSingleObject(w, 0) == WAIT_OBJECT_0;  // (first: deadline - now below)
    if (!deadline || deadline - now > 1000000000000000ull) { WaitForSingleObject(w, INFINITE); return true; }  // (none, or days away)
    HANDLE timer = thread_timer();
    if (!arm_timer(timer, deadline - now))
        return WaitForSingleObject(w, (DWORD)((deadline - now + 999999) / 1000000)) == WAIT_OBJECT_0;
    HANDLE hs[2] = {w, timer};
    if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) != WAIT_OBJECT_0) return false;
    CancelWaitableTimer(timer);  // (it stays unsignalled: the next wait sets it again)
    return true;
}
#endif
