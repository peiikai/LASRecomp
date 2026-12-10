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
//   late     - game frames that took more than one emulated vsync (a slow frame, or the game's 30 fps mode);
//   untimed  - (Vulkan, in the line only when there were any) images among the shown whose time on screen nobody
//              saw: they came out of a stall of the process or the machine (vulkan/present_time.h). The images
//              around one are measured across it (display.h disp_gap): a hitch there is held and in the spacing.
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
bool vi_vsync_locked(void);                           // (vi.c: locked to the display)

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

// Where the presents' deadlines land on the display's refresh grid, for the vsync lock (vsync_lock.h, runtime/hle/vi.c).
static _Atomic uint64_t refresh_ns = VL_PERIOD;
uint64_t disp_refresh_ns(void) { return atomic_load(&refresh_ns); }
void disp_set_refresh_hz(double hz) {
    // (the first rate at once; another one when two calls in a row gave it: a rate seen once, while the mode changes
    // or the window crosses displays, would start the lock over twice)
    static uint64_t seen;
    if (!(hz >= 30 && hz <= 500)) return;
    uint64_t r = (uint64_t)(1e9 / hz);
    if (!seen || r == seen) atomic_store(&refresh_ns, r);
    seen = r;
}
static _Atomic int64_t lock_at = -1;  // (the backend's place for the deadline; -1: half a refresh)
void disp_set_lock_at(int64_t ns) { atomic_store(&lock_at, ns); }
int64_t disp_lock_at(void) {
    static _Atomic int64_t at = -2;  // LARECOMP_VSYNC_LOCK_AT=<ms>: the deadline this long before the refresh that shows it (tests)
    int64_t a = atomic_load(&at);
    if (a == -2) a = getenv("LARECOMP_VSYNC_LOCK_AT") ? (int64_t)(atof(getenv("LARECOMP_VSYNC_LOCK_AT")) * 1e6) : -1, atomic_store(&at, a);
    return a >= 0 ? a : vl_place(atomic_load(&lock_at), atomic_load(&refresh_ns));
}
static VlPhase ph;  // (mx)
// The latest report, for the timer's thread: it is a real-time thread and takes no lock here (mx is held across the
// log line and its sort). Written under mx, between two steps of pub_seq (odd while it changes).
static _Atomic uint32_t pub_seq;
static _Atomic uint64_t pub[6];
static void publish(void) {
    VlReport r = vl_phase_report(&ph);
    atomic_fetch_add(&pub_seq, 1);
    atomic_store(&pub[0], r.seq), atomic_store(&pub[1], r.n), atomic_store(&pub[2], r.shown_ns);
    atomic_store(&pub[3], r.refresh_ns), atomic_store(&pub[4], (uint64_t)r.phase_ns);
    atomic_store(&pub[5], (uint64_t)(r.steady * 1e9));
    atomic_fetch_add(&pub_seq, 1);
}
bool disp_phase_report(VlReport *r) {
    uint32_t s = atomic_load(&pub_seq);
    if (s & 1) return false;
    VlReport t = {atomic_load(&pub[0]), atomic_load(&pub[1]), atomic_load(&pub[2]), atomic_load(&pub[3]),
                  (int64_t)atomic_load(&pub[4]), (double)atomic_load(&pub[5]) / 1e9};
    if (atomic_load(&pub_seq) != s) return false;
    *r = t;
    return true;
}

#define NS 1024
static struct {
    uint64_t t0, shown, dropped, held, early, late, untimed;
    float iv[NS];  // spacing of shown images, ms
    int niv;
    double lat_sum, lat_min, lat_max;  // emulated vsync to screen, ms
    int nlat;
    double dl_c, dl_s;  // deadline to screen, within a refresh (the phase's unit vector, summed)
    int ndl;
} st;
static uint64_t last_shown, last_tick, last_frame;
static uint64_t last_untimed;  // (untimed images since last_shown: Vulkan's present wait)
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
    char unt[40] = "";
    if (st.untimed) snprintf(unt, sizeof unt, ", %llu untimed", (unsigned long long)st.untimed);
    LOG("[display] %.0fs: %llu shown, %llu dropped, %llu held, %llu early, %llu late%s; spacing p50 %.2f p99 %.2f max %.2f ms; "
        "vsync to screen %.1f ms (%.1f-%.1f); deadline to refresh %.2f of %.2f ms (steady %.2f); timer %.4f ms%s\n",
        (now - st.t0) / 1e9, (unsigned long long)st.shown, (unsigned long long)st.dropped, (unsigned long long)st.held,
        (unsigned long long)st.early, (unsigned long long)st.late, unt, p50, p99, mx_, st.nlat ? st.lat_sum / st.nlat : 0,
        st.lat_min, st.lat_max, dm < 0 ? dm + r : dm, r, spread, vi_vsync_period_ns() / 1e6, vi_vsync_locked() ? " (locked)" : "");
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
                DispGap g = disp_gap(dt, gap, p, last_untimed);
                if (st.niv < NS) st.iv[st.niv++] = (float)(g.sample_ns / 1e6);
                if (g.late) st.late++;
                st.held += g.held, tot_held += g.held;
                if (g.early) st.early++;
                if (log_shown)
                    LOG("[shown] frame %llu at %.3f gap %.2f ms, game %llu vsync%s, vsync to screen %.2f ms%s\n",
                        (unsigned long long)frame, shown_ns / 1e6, dt / 1e6, (unsigned long long)gap, gap == 1 ? "" : "s",
                        shown_ns > tick_ns ? (shown_ns - tick_ns) / 1e6 : -1.0, g.held ? " HELD" : g.early ? " early" : "");
            }
        }
        if (known && tick_ns && shown_ns > tick_ns && shown_ns - tick_ns < 200000000ull) {
            double l = (shown_ns - tick_ns) / 1e6;
            if (!st.nlat || l < st.lat_min) st.lat_min = l;
            if (l > st.lat_max) st.lat_max = l;
            st.lat_sum += l, st.nlat++;
        }
        uint64_t dl = known ? ring[i].deadline : 0, r = atomic_load(&refresh_ns);
        if (dl && shown_ns + r > dl && shown_ns < dl + 100000000ull) {  // (the phase, for the vsync lock)
            // LARECOMP_VSYNC_LOCK_FAKE_ADAPTIVE=1 (test): the lock is told every image was shown 0.3 ms after its
            // deadline, as an adaptive-sync display would show it (the lock's guard)
            static int fake = -1;
            if (fake < 0) fake = getenv("LARECOMP_VSYNC_LOCK_FAKE_ADAPTIVE") != NULL;
            vl_phase_add(&ph, r, fake ? shown_ns - 300000 : dl, shown_ns);
            publish();
            double d = (double)((int64_t)shown_ns - (int64_t)dl), a = 2 * M_PI * fmod(d + r, (double)r) / r;
            st.dl_c += cos(a), st.dl_s += sin(a), st.ndl++;
            if (log_shown) LOG("[shown] frame %llu deadline to screen %.2f ms\n", (unsigned long long)frame, d / 1e6);
        }
        if (frame > last_frame || !last_shown)
            last_shown = shown_ns, last_tick = known ? tick : 0, last_frame = frame, last_untimed = 0;
    }
    if (log && now - st.t0 >= 10000000000ull) report(now);
    pthread_mutex_unlock(&mx);
}

void disp_present_done(uint64_t frame, uint64_t t, int what) {
    static uint64_t pend_frame, pend_t;  // (the previous timed completion: shown, unless this one came right after it)
    static bool pend;
    static pthread_mutex_t pmx = PTHREAD_MUTEX_INITIALIZER;
    bool timed = what == DISP_PW_TIMED;
    pthread_mutex_lock(&pmx);
    uint64_t f = pend_frame, ft = pend_t;
    bool had = pend;
    pend = timed, pend_frame = frame, pend_t = t;
    pthread_mutex_unlock(&pmx);
    if (had) disp_shown(f, timed && t - ft < 3000000ull ? 0 : ft);
    if (what == DISP_PW_UNTIMED) {  // (shown, at a time not known)
        pthread_mutex_lock(&mx);
        if (!st.t0) st.t0 = plat_now_ns();
        st.shown++, st.untimed++, tot_shown++;
        last_untimed++;  // (the next image is measured across this one: disp_gap)
        pthread_mutex_unlock(&mx);
    }
}
