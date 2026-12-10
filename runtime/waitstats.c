// Wait precision diagnostics: runtime/waitstats.h.
#include "waitstats.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#else
#include <sys/resource.h>
#endif

#include "platform.h"
#include "rt.h"

#define BUCKETS 501  // lateness in 0.1 ms steps; the last one is 50 ms and over
static _Atomic uint32_t hist[WS_N][BUCKETS];
static _Atomic uint64_t late_sum[WS_N], late_max[WS_N];
static _Atomic uint32_t presents, over17, over20;
static double interval = -1;

static bool on(void) {
    if (interval < 0) interval = getenv("LARECOMP_WAIT_STATS") ? atof(getenv("LARECOMP_WAIT_STATS")) : 0;
    return interval > 0;
}

static uint64_t process_cpu_ns(void) {
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
    return ((((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) * 100;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru)) return 0;
    return (uint64_t)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000000000ull + (uint64_t)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) * 1000ull;
#endif
}

#ifndef _WIN32
static bool plat_hires_waits(void) { return false; }  // (only Windows has them: platform.h)
#endif

// ---- per-thread CPU (Windows)
#ifdef _WIN32
typedef struct { DWORD tid; char label[56]; } Label;
static Label labels[512];
static _Atomic int nlabels;
void waitstats_thread(const char *label) {
    if (!on()) return;
    int i = atomic_fetch_add(&nlabels, 1);
    if (i >= 512) return;
    snprintf(labels[i].label, sizeof labels[i].label, "%s", label);
    __atomic_store_n(&labels[i].tid, GetCurrentThreadId(), __ATOMIC_RELEASE);
}

static void thread_name(DWORD tid, HANDLE h, char *out, size_t n) {
    for (int i = atomic_load(&nlabels) - 1; i >= 0; i--)  // (newest first: thread ids are reused)
        if (i < 512 && __atomic_load_n(&labels[i].tid, __ATOMIC_ACQUIRE) == tid) { snprintf(out, n, "%s", labels[i].label); return; }
    typedef HRESULT(WINAPI * GetDesc)(HANDLE, PWSTR *);
    static GetDesc get_desc;
    static bool looked;
    if (!looked) looked = true, get_desc = (GetDesc)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription");
    PWSTR w = NULL;
    if (get_desc && SUCCEEDED(get_desc(h, &w)) && w && w[0]) {
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL);
        LocalFree(w);
        return;
    }
    if (w) LocalFree(w);
    snprintf(out, n, "tid %lu", (unsigned long)tid);
}

typedef struct { DWORD tid; uint64_t cpu; } Prev;
typedef struct { uint64_t d; char name[56]; } Row;
static int row_cmp(const void *a, const void *b) {
    uint64_t x = ((const Row *)a)->d, y = ((const Row *)b)->d;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void report_threads(uint64_t span_ns) {
    static Prev prev[1024];
    static int nprev;
    static Prev cur[1024];
    static Row rows[1024];
    int ncur = 0, nrows = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te = {.dwSize = sizeof te};
    DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok && ncur < 1024; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        FILETIME c, e, k, u;
        if (GetThreadTimes(h, &c, &e, &k, &u)) {
            uint64_t cpu = ((((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) * 100;
            uint64_t before = 0;
            for (int i = 0; i < nprev; i++)
                if (prev[i].tid == te.th32ThreadID) { before = prev[i].cpu; break; }
            cur[ncur++] = (Prev){te.th32ThreadID, cpu};
            if (cpu > before && nrows < 1024) {
                rows[nrows].d = cpu - before;
                thread_name(te.th32ThreadID, h, rows[nrows].name, sizeof rows[nrows].name);
                nrows++;
            }
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    bool first = nprev == 0;
    memcpy(prev, cur, ncur * sizeof cur[0]);
    nprev = ncur;
    if (first) return;  // (the first period counts every thread's CPU since it started)
    qsort(rows, nrows, sizeof rows[0], row_cmp);
    char line[1400];
    int o = snprintf(line, sizeof line, "[threads] %d threads, %% of one core:", ncur);
    uint64_t rest = 0;
    for (int i = 0; i < nrows; i++) {
        if (i < 14 && o < (int)sizeof line - 80) o += snprintf(line + o, sizeof line - o, " %s %.1f%% |", rows[i].name, 100.0 * rows[i].d / span_ns);
        else rest += rows[i].d;
    }
    snprintf(line + o, sizeof line - o, " others %.1f%%\n", 100.0 * rest / span_ns);
    LOG("%s", line);
}
#else
void waitstats_thread(const char *label) { (void)label; }
#endif

static double pct(const uint32_t *h, uint32_t n, double p) {  // (ms)
    uint32_t want = (uint32_t)(n * p), acc = 0;
    for (int i = 0; i < BUCKETS; i++)
        if ((acc += h[i]) > want) return i / 10.0;
    return (BUCKETS - 1) / 10.0;
}

static void report(uint64_t now) {
    static uint64_t last, cpu_last;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    if (pthread_mutex_trylock(&mu)) return;
    uint64_t cpu = process_cpu_ns();
    if (!last) {
        last = now, cpu_last = cpu;
#ifdef _WIN32
        report_threads(0);  // (the baseline)
#endif
        pthread_mutex_unlock(&mu);
        return;
    }
    if (now - last < (uint64_t)(interval * 1e9)) { pthread_mutex_unlock(&mu); return; }
    static const char *names[WS_N] = {"kernel", "sleep"};
    char line[512];
    int o = snprintf(line, sizeof line, "[waits] %s", plat_hires_waits() ? "hires timers" : "plain waits");
    for (int k = 0; k < WS_N; k++) {
        uint32_t h[BUCKETS], n = 0;
        for (int i = 0; i < BUCKETS; i++) n += h[i] = atomic_exchange(&hist[k][i], 0);
        uint64_t sum = atomic_exchange(&late_sum[k], 0), mx = atomic_exchange(&late_max[k], 0);
        if (n)
            o += snprintf(line + o, sizeof line - o, " | %s %u late avg %.2f p50 %.1f p99 %.1f max %.1f ms", names[k], n,
                          sum / 1e6 / n, pct(h, n, 0.5), pct(h, n, 0.99), mx / 1e6);
        else o += snprintf(line + o, sizeof line - o, " | %s 0", names[k]);
    }
    uint32_t np = atomic_exchange(&presents, 0), n17 = atomic_exchange(&over17, 0), n20 = atomic_exchange(&over20, 0);
    double cores = (cpu - cpu_last) / (double)(now - last);
    snprintf(line + o, sizeof line - o, " | frames %u, over 17 ms %u, over 20 ms %u | cpu %.0f%% of one core\n", np, n17, n20,
             cores * 100);
    LOG("%s", line);
#ifdef _WIN32
    report_threads(now - last);
#endif
    last = now, cpu_last = cpu;
    pthread_mutex_unlock(&mu);
}

void waitstats_late(int kind, uint64_t late_ns) {
    if (!on()) return;
    uint64_t b = late_ns / 100000;
    atomic_fetch_add_explicit(&hist[kind][b < BUCKETS ? b : BUCKETS - 1], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&late_sum[kind], late_ns, memory_order_relaxed);
    uint64_t m = atomic_load_explicit(&late_max[kind], memory_order_relaxed);
    while (late_ns > m && !atomic_compare_exchange_weak(&late_max[kind], &m, late_ns)) {}
}

void waitstats_present(uint64_t gap_ns) {
    if (!on()) return;
    atomic_fetch_add_explicit(&presents, 1, memory_order_relaxed);
    if (gap_ns > 17000000) atomic_fetch_add_explicit(&over17, 1, memory_order_relaxed);
    if (gap_ns > 20000000) atomic_fetch_add_explicit(&over20, 1, memory_order_relaxed);
    report(plat_now_ns());
}

// ---- LARECOMP_WAIT_PROBE: each method, each requested length, SAMPLES times
#define SAMPLES 60
static pthread_mutex_t probe_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t probe_cv = PTHREAD_COND_INITIALIZER;

static void m_nanosleep(uint64_t ns) {
    struct timespec ts = {(time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull)};
    nanosleep(&ts, NULL);
}
static void m_cond(uint64_t ns) {  // (as kernel.c's waits before: a CLOCK_REALTIME deadline)
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(ns / 1000000000ull);
    ts.tv_nsec += (long)(ns % 1000000000ull);
    if (ts.tv_nsec >= 1000000000) ts.tv_sec++, ts.tv_nsec -= 1000000000;
    pthread_mutex_lock(&probe_mu);
    pthread_cond_timedwait(&probe_cv, &probe_mu, &ts);
    pthread_mutex_unlock(&probe_mu);
}
static void m_sleep_ns(uint64_t ns) { plat_sleep_ns(ns); }
static void m_sleep_until(uint64_t ns) { plat_sleep_until_ns(plat_now_ns() + ns); }
#ifdef _WIN32
static void m_win_sleep(uint64_t ns) { Sleep((DWORD)((ns + 999999) / 1000000)); }
static void *probe_wake;
static void m_wake(uint64_t ns) { plat_wake_wait(probe_wake, plat_now_ns() + ns); }
#endif

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

void wait_probe(void) {
    struct { const char *name; void (*fn)(uint64_t); } m[] = {
        {"nanosleep", m_nanosleep},
        {"pthread_cond_timedwait", m_cond},
#ifdef _WIN32
        {"Sleep", m_win_sleep},
        {"event+hires timer (new kernel waits)", m_wake},
#endif
        {"plat_sleep_ns (new sleeps)", m_sleep_ns},
        {"plat_sleep_until_ns (pacer, vsync)", m_sleep_until},
    };
#ifdef _WIN32
    probe_wake = plat_wake_new();
#endif
    static const double req_ms[] = {0.5, 1, 2, 3, 5, 8, 16};
    LOG("[wait-probe] %d samples each; times in ms (actual wait, and over the request)\n", SAMPLES);
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        uint64_t c0 = process_cpu_ns(), w0 = plat_now_ns();
        for (size_t r = 0; r < sizeof req_ms / sizeof req_ms[0]; r++) {
            uint64_t want = (uint64_t)(req_ms[r] * 1e6), got[SAMPLES], sum = 0;
            for (int s = 0; s < SAMPLES; s++) {
                uint64_t t0 = plat_now_ns();
                m[i].fn(want);
                sum += got[s] = plat_now_ns() - t0;
            }
            qsort(got, SAMPLES, sizeof got[0], cmp_u64);
            LOG("[wait-probe] %-38s req %5.1f  avg %6.2f  p50 %6.2f  p99 %6.2f  max %6.2f  (avg over %+.2f)\n", m[i].name,
                req_ms[r], sum / 1e6 / SAMPLES, got[SAMPLES / 2] / 1e6, got[SAMPLES * 99 / 100] / 1e6, got[SAMPLES - 1] / 1e6,
                (sum / (double)SAMPLES - (double)want) / 1e6);
        }
        LOG("[wait-probe] %-38s cpu %.1f%% of one core while waiting\n", m[i].name,
            100.0 * (process_cpu_ns() - c0) / (double)(plat_now_ns() - w0));
    }
    LOG("[wait-probe] done\n");
}
