// What the display showed (display.h): each game frame's image shown, dropped or held for an extra refresh.
// The game's frame times can be flat while the screen still stutters: its 60 Hz timer (runtime/hle/vi.c) is a CPU
// timer a hair off the display's refresh, so its phase against the display creeps, and now and then a frame lands
// right at the point where the display takes its next image - one image is shown twice and the next one late or not
// at all. The game's own counters never see that. Here each image's time on screen is compared with the game's own
// spacing (the emulated vsyncs between its presents):
//   shown    - images that reached the screen;
//   dropped  - never shown (Metal: presentedTime 0; Vulkan mailbox: replaced before the display took it);
//   held     - refreshes an image stayed on screen past the game's spacing (the display showed the previous image
//              again while the game's frame was on time - what a display-locked timer removes);
//   early    - images shown sooner than the game's spacing (usually the one right after a held image);
//   late     - game frames that took more than one emulated vsync (a slow frame, or the game's 30 fps mode).
// Metal: the drawable's presentedTime (metal.m present_direct). Vulkan: VK_KHR_present_wait (vulkan/device.c).
// Method after Super Odyssey PC Recomp (MIT, runtime/nvn/vulkan/pacing.c), which is built on this project.
// LARECOMP_LOG_DISPLAY=1: a [display] line every 10 s; LARECOMP_LOG_SHOWN=1: a [shown] line per image.
#include "display.h"

#include <math.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../rt.h"

extern volatile uint64_t g_vsync_count, g_vsync_ns;  // runtime/hle/vi.c
uint64_t vi_vsync_period_ns(void);                    // (vi.c: the timer's period now)

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
#define RING 256
static struct {
    uint64_t frame, tick, tick_ns, call_ns, deadline;
} ring[RING];  // (written by the game thread before the present, read once it was shown)

void disp_game_present(uint64_t frame) {
    uint64_t tn = __atomic_load_n(&g_vsync_ns, __ATOMIC_ACQUIRE);
    uint64_t tk = __atomic_load_n(&g_vsync_count, __ATOMIC_ACQUIRE);
    int i = (int)(frame % RING);
    ring[i].tick = tk, ring[i].tick_ns = tn, ring[i].call_ns = plat_now_ns(), ring[i].deadline = 0;
    __atomic_store_n(&ring[i].frame, frame + 1, __ATOMIC_RELEASE);  // (+1: 0 is "nothing")
}

uint64_t disp_vsync_ns(uint64_t frame) {
    int i = (int)(frame % RING);
    return __atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1 ? ring[i].tick_ns : 0;
}
void disp_present_call(uint64_t frame, uint64_t deadline_ns) {
    int i = (int)(frame % RING);
    if (__atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1) ring[i].deadline = deadline_ns;
}

// Where the presents' deadlines land on the display's refresh grid. An image is shown at the first refresh after its
// deadline, so a deadline right at a refresh is the latch: jitter of a fraction of a ms shows the image one refresh
// later or not, and images alternate (a 120 Hz display: 25 / 8.3 ms on screen instead of 16.7). So the phase of
// shown - deadline within a refresh is kept as a circular mean (a deadline just before or just after a refresh
// averages to "at the refresh", as it should), and vi.c moves its timer until that mean is half a refresh.
static _Atomic uint64_t refresh_ns = 16666667;
void disp_set_refresh_hz(double hz) {
    if (hz >= 30 && hz <= 500) atomic_store(&refresh_ns, (uint64_t)(1e9 / hz));
}
static _Atomic int64_t lock_at = -1;  // (the backend's target; -1: half a refresh)
void disp_set_lock_at(int64_t ns) { atomic_store(&lock_at, ns); }
static double ph_c, ph_s;     // (mx) the mean of the phase's unit vector (exponential, ~16 images)
static uint64_t ph_n, ph_at;  // (mx) images counted since the refresh changed, the latest one's time
static uint64_t ph_refresh;
bool disp_phase_error(int64_t *err_ns) {
    pthread_mutex_lock(&mx);
    // (a display the game's 60 divides: 60, 120, 240 Hz. And a phase that holds still: the mean vector's length)
    double per = 16666667.0 / (double)ph_refresh;
    bool ok = ph_n >= 30 && plat_now_ns() - ph_at < 500000000ull && ph_c * ph_c + ph_s * ph_s > 0.25 &&
              fabs(per - floor(per + 0.5)) < 0.02;
    double r = (double)ph_refresh, m = atan2(ph_s, ph_c) / (2 * M_PI) * r;  // (-r/2 .. r/2: the mean of shown - deadline)
    pthread_mutex_unlock(&mx);
    if (!ok) return false;
    if (m < 0) m += r;  // (0 .. r)
    static double at = -2;  // LARECOMP_VSYNC_LOCK_AT=<ms>: the deadline this long before the refresh that shows it (tests)
    if (at == -2) at = getenv("LARECOMP_VSYNC_LOCK_AT") ? atof(getenv("LARECOMP_VSYNC_LOCK_AT")) * 1e6 : -1;
    int64_t b = atomic_load(&lock_at);
    double want = at >= 0 ? fmod(at, r) : b >= 0 ? fmod((double)b, r) : r / 2, e = m - want;
    if (e > r / 2) e -= r;
    if (e < -r / 2) e += r;
    *err_ns = (int64_t)e;
    return true;
}

#define NS 1024
static struct {
    uint64_t t0, shown, dropped, held, early, late;
    float iv[NS];  // spacing of shown images, ms
    int niv;
    double lat_sum, lat_min, lat_max;  // emulated vsync to screen, ms
    int nlat;
    double dl_c, dl_s;  // deadline to screen, within a refresh (the phase's unit vector, summed)
    int ndl;
} st;
static uint64_t last_shown, last_tick, last_frame;
static uint64_t tot_shown, tot_dropped, tot_held;
static int cmpf(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}
static void report(uint64_t now) {
    float p50 = 0, p99 = 0, mx_ = 0;
    if (st.niv) {
        qsort(st.iv, (size_t)st.niv, sizeof st.iv[0], cmpf);
        p50 = st.iv[st.niv / 2], p99 = st.iv[(st.niv * 99) / 100], mx_ = st.iv[st.niv - 1];
    }
    double r = atomic_load(&refresh_ns) / 1e6, dm = atan2(st.dl_s, st.dl_c) / (2 * M_PI) * r;
    double spread = st.ndl ? sqrt(st.dl_c * st.dl_c + st.dl_s * st.dl_s) / st.ndl : 0;  // (1: all at one phase)
    LOG("[display] %.0fs: %llu shown, %llu dropped, %llu held, %llu early, %llu late; spacing p50 %.2f p99 %.2f max %.2f ms; "
        "vsync to screen %.1f ms (%.1f-%.1f); deadline to refresh %.2f of %.2f ms (steady %.2f); timer %.4f ms\n",
        (now - st.t0) / 1e9, (unsigned long long)st.shown, (unsigned long long)st.dropped, (unsigned long long)st.held,
        (unsigned long long)st.early, (unsigned long long)st.late, p50, p99, mx_, st.nlat ? st.lat_sum / st.nlat : 0,
        st.lat_min, st.lat_max, dm < 0 ? dm + r : dm, r, spread, vi_vsync_period_ns() / 1e6);
    memset(&st, 0, sizeof st);
    st.t0 = now;
}

void disp_shown(uint64_t frame, uint64_t shown_ns) {
    static int log = -1, log_shown;
    if (log < 0) {
        log = getenv("LARECOMP_LOG_DISPLAY") && atoi(getenv("LARECOMP_LOG_DISPLAY"));
        log_shown = getenv("LARECOMP_LOG_SHOWN") && atoi(getenv("LARECOMP_LOG_SHOWN"));
    }
    int i = (int)(frame % RING);
    bool known = __atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1;
    uint64_t tick = ring[i].tick, tick_ns = ring[i].tick_ns;
    pthread_mutex_lock(&mx);
    uint64_t now = plat_now_ns();
    if (!st.t0) st.t0 = now;
    if (!shown_ns) {
        st.dropped++, tot_dropped++;
        if (log_shown) LOG("[shown] frame %llu dropped\n", (unsigned long long)frame);
    } else {
        st.shown++, tot_shown++;
        uint64_t p = vi_vsync_period_ns();
        if (last_shown && shown_ns > last_shown && frame > last_frame && known && last_tick) {
            uint64_t dt = shown_ns - last_shown, gap = tick - last_tick;  // (the game's spacing, in emulated vsyncs)
            if (dt < 200000000ull && gap >= 1 && gap < 12) {  // (not across a pause or a load)
                if (st.niv < NS) st.iv[st.niv++] = (float)(dt / 1e6);
                uint64_t n = (dt + p / 2) / p;  // (refreshes at the game's rate, rounded: 25 ms on a 120 Hz panel is 2)
                if (gap >= 2) st.late++;
                if (n > gap) st.held += n - gap, tot_held += n - gap;
                else if (n < gap) st.early++;
                if (log_shown)
                    LOG("[shown] frame %llu at %.3f gap %.2f ms, game %llu vsync%s, vsync to screen %.2f ms%s\n",
                        (unsigned long long)frame, shown_ns / 1e6, dt / 1e6, (unsigned long long)gap, gap == 1 ? "" : "s",
                        shown_ns > tick_ns ? (shown_ns - tick_ns) / 1e6 : -1.0, n > gap ? " HELD" : n < gap ? " early" : "");
            }
        }
        if (known && tick_ns && shown_ns > tick_ns && shown_ns - tick_ns < 200000000ull) {
            double l = (shown_ns - tick_ns) / 1e6;
            if (!st.nlat || l < st.lat_min) st.lat_min = l;
            if (l > st.lat_max) st.lat_max = l;
            st.lat_sum += l, st.nlat++;
        }
        uint64_t dl = known ? ring[i].deadline : 0, r = atomic_load(&refresh_ns);
        if (dl && shown_ns + r > dl && shown_ns < dl + 100000000ull) {  // (the phase: see disp_phase_error)
            if (r != ph_refresh) ph_refresh = r, ph_n = 0, ph_c = ph_s = 0;
            double d = (double)((int64_t)shown_ns - (int64_t)dl), a = 2 * M_PI * fmod(d + r, (double)r) / r;
            double ca = cos(a), sa = sin(a), k = ph_n < 16 ? 1.0 / (ph_n + 1) : 1.0 / 16;
            ph_c += (ca - ph_c) * k, ph_s += (sa - ph_s) * k, ph_n++, ph_at = now;
            st.dl_c += ca, st.dl_s += sa, st.ndl++;
            if (log_shown) LOG("[shown] frame %llu deadline to screen %.2f ms\n", (unsigned long long)frame, d / 1e6);
        }
        if (frame > last_frame || !last_shown) last_shown = shown_ns, last_tick = known ? tick : 0, last_frame = frame;
    }
    if (log && now - st.t0 >= 10000000000ull) report(now);
    pthread_mutex_unlock(&mx);
}

void disp_present_done(uint64_t frame, uint64_t t, bool ok) {
    static uint64_t pend_frame, pend_t;  // (the previous completion: shown, unless this one came right after it)
    static bool pend;
    static pthread_mutex_t pmx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&pmx);
    uint64_t f = pend_frame, ft = pend_t;
    bool had = pend;
    pend = ok, pend_frame = frame, pend_t = t;
    pthread_mutex_unlock(&pmx);
    if (had) disp_shown(f, ok && t - ft < 3000000ull ? 0 : ft);
}
