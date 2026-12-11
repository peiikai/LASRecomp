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
bool vi_vsync_locked(void);                           // (vi.c: locked to the display)

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
#define RING 256
static struct {
    uint64_t frame, tick, tick_ns, call_ns, deadline, present_ns, gpu_ns;
} ring[RING];  // (written by the game thread before the present, read once it was shown)

void disp_game_present(uint64_t frame) {
    uint64_t tn = __atomic_load_n(&g_vsync_ns, __ATOMIC_ACQUIRE);
    uint64_t tk = __atomic_load_n(&g_vsync_count, __ATOMIC_ACQUIRE);
    int i = (int)(frame % RING);
    ring[i].tick = tk, ring[i].tick_ns = tn, ring[i].call_ns = plat_now_ns(), ring[i].deadline = ring[i].present_ns = ring[i].gpu_ns = 0;
    __atomic_store_n(&ring[i].frame, frame + 1, __ATOMIC_RELEASE);  // (+1: 0 is "nothing")
}

uint64_t disp_vsync_ns(uint64_t frame) {
    int i = (int)(frame % RING);
    return __atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1 ? ring[i].tick_ns : 0;
}
void disp_gpu_done(uint64_t frame, uint64_t gpu_end_ns) {
    int i = (int)(frame % RING);
    if (__atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1) ring[i].gpu_ns = gpu_end_ns;
}
void disp_present_call(uint64_t frame, uint64_t deadline_ns) {
    int i = (int)(frame % RING);
    if (__atomic_load_n(&ring[i].frame, __ATOMIC_ACQUIRE) == frame + 1) ring[i].deadline = deadline_ns, ring[i].present_ns = plat_now_ns();
}

// Where the presents' deadlines land on the display's refresh grid, for the vsync lock (vsync_lock.h, runtime/hle/vi.c).
static _Atomic uint64_t refresh_ns = VL_PERIOD;
void disp_set_refresh_hz(double hz) {
    // (the first rate at once; another one when two calls in a row gave it: a rate seen once, while the mode changes
    // or the window crosses displays, would start the lock over twice)
    static uint64_t seen;
    if (!(hz >= 30 && hz <= 500)) return;
    uint64_t r = (uint64_t)(1e9 / hz);
    if (!seen || r == seen) atomic_store(&refresh_ns, r);
    seen = r;
}
static _Atomic int fixed_rate;
void disp_set_fixed_rate(int fixed) {
    static int seen = -1;
    if (!fixed || seen < 0 || seen == fixed) atomic_store(&fixed_rate, fixed);
    seen = fixed;
}
bool disp_fixed_rate(void) { return atomic_load(&fixed_rate) != 0; }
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
        "vsync to screen %.1f ms (%.1f-%.1f); deadline to refresh %.2f of %.2f ms (steady %.2f); timer %.4f ms%s\n",
        (now - st.t0) / 1e9, (unsigned long long)st.shown, (unsigned long long)st.dropped, (unsigned long long)st.held,
        (unsigned long long)st.early, (unsigned long long)st.late, p50, p99, mx_, st.nlat ? st.lat_sum / st.nlat : 0,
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
                if (st.niv < NS) st.iv[st.niv++] = (float)(dt / 1e6);
                // (refreshes at the game's rate, rounded, halves up: 25 ms on a 120 Hz panel is 2 and 8.3 ms is 1, so
                // an image a refresh late and the short one after it count as one held. p / 8 keeps the halves from
                // the coin toss they were: a locked timer's period is the display's own to the ns, 25 ms is 1.5 of it
                // exactly, and half of them counted as held and half of the 8.3 ms ones as early - unlocked, the
                // period is a hair shorter, all the 25 ms ones were held and no 8.3 ms one early)
                uint64_t n = (dt + p / 2 + p / 8) / p;
                if (gap >= 2) st.late++;
                if (n > gap) st.held += n - gap, tot_held += n - gap;
                else if (n < gap) st.early++;
                if (log_shown)
                    // (and when the game and the backend made their present calls and the GPU finished the image,
                    // from the frame's vsync: an image that isn't ready a few ms before a refresh is shown at the next)
                    LOG("[shown] frame %llu at %.3f gap %.2f ms, game %llu vsync%s, vsync to screen %.2f ms%s (calls +%.2f +%.2f ms, gpu +%.2f)\n",
                        (unsigned long long)frame, shown_ns / 1e6, dt / 1e6, (unsigned long long)gap, gap == 1 ? "" : "s",
                        shown_ns > tick_ns ? (shown_ns - tick_ns) / 1e6 : -1.0, n > gap ? " HELD" : n < gap ? " early" : "",
                        ((double)ring[i].call_ns - (double)tick_ns) / 1e6, ring[i].present_ns ? ((double)ring[i].present_ns - (double)tick_ns) / 1e6 : -1.0,
                        ring[i].gpu_ns ? ((double)ring[i].gpu_ns - (double)tick_ns) / 1e6 : -1.0);
            }
        }
        if (known && tick_ns && shown_ns > tick_ns && shown_ns - tick_ns < 200000000ull) {
            double l = (shown_ns - tick_ns) / 1e6;
            if (!st.nlat || l < st.lat_min) st.lat_min = l;
            if (l > st.lat_max) st.lat_max = l;
            st.lat_sum += l, st.nlat++;
        }
        uint64_t dl = known ? ring[i].deadline : 0, r = atomic_load(&refresh_ns);
        // (the phase, for the vsync lock: of every image, also one presented late and shown refreshes after its
        // vsync + 20 ms - on a display with a fixed rate that is a refresh all the same. Left out, a 60 Hz
        // display whose every present came late, a full queue after a hitch, reported nothing and stayed unlocked)
        // (an image shown before it - presented with the call's deadline, early - counts as well: the phase is of the
        // difference either way round)
        if (dl && shown_ns < dl + 200000000ull) {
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
