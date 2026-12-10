// nn::vi (display/layer) and nv:: (graphics driver init), implemented on the host.
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "../hle.h"
#include "../kernel.h"
#include "../nvn/display.h"
#include "../settings.h"

static uint32_t vsync_r, vsync_w;
static KEvent *vsync_event;
uint32_t vi_vsync_handle(void) { return vsync_r; }
volatile uint64_t g_vsync_count;  // vsyncs signalled so far (runtime/hle/framepace.c, runtime/nvn/pace.c)
volatile uint64_t g_vsync_ns;     // plat_now_ns() of the latest (stored after the count: count >= the vsync it's from;
                                  // also frame interpolation's game timeline)
uint64_t g_native_window;

static volatile uint64_t timer_period = VL_PERIOD;  // the timer's period now (ns)
static volatile bool timer_locked;
uint64_t vi_vsync_period_ns(void) { return timer_period; }
bool vi_vsync_locked(void) { return timer_locked; }

// Locked to the display (LARECOMP_VSYNC_LOCK=0: off): the timer's ticks are moved until the presents' deadlines
// (metal.m, while locked: this vsync + 20 ms) sit where the backend wants them on the display's refresh, and its
// period follows the display's. Unlocked, its phase against the display is wherever it started and creeps, and while
// a deadline sits right at a refresh, images alternate between two refreshes: a 120 Hz display showed 100-130 of
// every 600 images for 25 ms and the next for 8.3 (M3 Max, 2026-12-09).
// Only on a display the backend found to have a fixed refresh rate (disp_fixed_rate): on adaptive sync or ProMotion
// an image is shown when it comes, there is nothing to lock to, and the timer and the presents are left as they
// were before the lock existed.
// The loop, the displays it is for and when it lets go: runtime/nvn/vsync_lock.h (shared with peiikai/ReTri, whose
// module it is; tools/test_vsync_lock.c runs it against model displays).
// After Super Odyssey PC Recomp (MIT, runtime/hle/vi.c), which takes its period from the spacing of shown images and
// its phase from a fixed time after them (55% of a period). Here neither: that spacing wanders exactly while images
// alternate (the lock never took hold), and the safe phase depends on where the deadline falls within the display's
// own refresh. Metal only (Vulkan's mailbox presents showed no held images to fix).
static bool lock_on(void) {
#ifdef __APPLE__  // (the Metal backend: only it gives its presents' deadlines to display.c)
    static int on = -1;
    if (on < 0) on = !getenv("LARECOMP_VSYNC_LOCK") || atoi(getenv("LARECOMP_VSYNC_LOCK"));
    return on;
#else
    return false;
#endif
}

// (the lock's log lines: the first 200, then one a minute and how many were left out. A pause or a load that stops
// the reports for 0.5 s is an unlock and a lock)
static void lock_log(const VlLock *l, VlEvent ev, const VlReport *r, uint64_t now) {
    static unsigned n, left_out;
    static uint64_t at;
    if (n >= 200 && now - at < 60000000000ull) { left_out++; return; }
    if (left_out) LOG("[vi] vsync timer: %u lock lines left out\n", left_out), left_out = 0;
    n++, at = now;
    double hz = r->refresh_ns ? 1e9 / (double)r->refresh_ns : 0;
    if (ev == VL_EV_LOCKED) LOG("[vi] vsync timer locked to the display (%.2f Hz, deadline %+.2f ms from its place)\n", hz, l->err / 1e6);
    else if (l->why == VL_WHY_REFRESH && !r->refresh_ns) LOG("[vi] vsync timer unlocked: the display's refresh rate isn't fixed (adaptive sync, ProMotion)\n");
    else if (l->why == VL_WHY_REFRESH) LOG("[vi] vsync timer unlocked: the display is at %.2f Hz (locked at 60, 120 and 240)\n", hz);
    else if (l->why == VL_WHY_UNSTEADY) LOG("[vi] vsync timer unlocked: the deadlines' place on the refresh isn't steady (%.2f)\n", r->steady);
    else if (l->why == VL_WHY_GUARD)
        LOG("[vi] vsync timer unlocked: the deadline stays %+.2f ms from its place whatever the timer does (adaptive "
            "sync?); tried again %s\n", l->err / 1e6,
            l->guard_drops >= VL_GUARD_DROPS ? "at another refresh rate only" : "in 5 min or at another refresh rate");
    else LOG("[vi] vsync timer unlocked: no display reports (a pause, a load, late frames, a covered window)\n");
}

static void *vsync_thread(void *arg) {
    (void)arg;
    const uint64_t period = VL_PERIOD;
    plat_thread_realtime(period);
    plat_thread_perf_core(PLAT_PERF_VSYNC);
    uint64_t next = plat_now_ns();
    VlLock lock = {0};
    VlReport rep = {0};
    for (;;) {
        if (lock_on()) {
            VlEvent ev;
            disp_phase_report(&rep);  // (false: the last one again)
            VlReport r = rep;
            if (!disp_fixed_rate()) r.refresh_ns = 0;  // (no rate to lock to: vl_tick lets go)
            next += vl_tick(&lock, &r, next, disp_lock_at(), &ev);
            timer_period = vl_period_ns(&lock), timer_locked = lock.locked;
            if (ev) lock_log(&lock, ev, &r, next);
        } else next += period;
        plat_sleep_until_ns(next);
        uint64_t now = plat_now_ns();
        if (now > next + period * 3) {
            // (~100 ms late every frame: macOS coalescing the timers of a thread that lost its real-time policy while
            // the app isn't frontmost - checked and set again here; the window's focus says whether it was frontmost)
            static int warned;
            int rt = plat_thread_realtime_check(period);
            extern bool ui_window_focused(void);
            if (warned++ < 40) LOG("[vi] vsync timer late by %llums (window focused %d, real-time policy %s)\n", (unsigned long long)((now - next) / 1000000),
                                    ui_window_focused(), rt == 0 ? "holds" : rt == 1 ? "was gone: set again" : "unknown");
            next = now;  // don't burst-signal to catch up
        }
        // Pause on focus lost (Video tab): no vsync while the window isn't in front, so the game waits on it - still
        // (test runs' windows don't take the focus: never there)
        extern bool ui_window_focused(void);
        static int test_run = -1;
        if (test_run < 0) test_run = getenv("LARECOMP_HIDDEN") || getenv("LARECOMP_WINDOW_SHOT");
        if (g_settings.pause_unfocused && !test_run && !ui_window_focused()) continue;
        __atomic_add_fetch(&g_vsync_count, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&g_vsync_ns, now, __ATOMIC_RELEASE);
        pthread_mutex_lock(&g_klock);
        kernel_signal(vsync_event);
        pthread_mutex_unlock(&g_klock);
    }
    return NULL;
}

HLE_FUNC("_ZN2nn2vi10InitializeEv", vi_initialize) { (void)c; }
HLE_FUNC("_ZN2nn2vi8FinalizeEv", vi_finalize) { (void)c; }

HLE_FUNC("_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", vi_open_default_display) {
    *(uint64_t *)(uintptr_t)c->x[0] = (uint64_t)hle_alloc(0x100);
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE", vi_close_display) { (void)c; }

HLE_FUNC("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", vi_create_layer) {
    *(uint64_t *)(uintptr_t)c->x[0] = (uint64_t)hle_alloc(0x100);
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn2vi12DestroyLayerEPNS0_5LayerE", vi_destroy_layer) { (void)c; }
HLE_FUNC("_ZN2nn2vi12SetLayerCropEPNS0_5LayerEiiii", vi_set_layer_crop) { c->x[0] = 0; }

HLE_FUNC("_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", vi_get_native_window) {
    if (!g_native_window) g_native_window = (uint64_t)hle_alloc(0x100);
    *(uint64_t *)(uintptr_t)c->x[0] = g_native_window;
    c->x[0] = 0;
}

// Reboot: the vsync timer and its event live on (the kernel's handle table doesn't): new handles at the next boot.
RT_ON_RESET(vi_reset) {
    vsync_r = vsync_w = 0;
    g_native_window = 0;  // (HLE heap)
}

HLE_FUNC("_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE", vi_get_vsync_event) {
    if (!vsync_event) {
        vsync_event = kernel_create_event_pair(&vsync_w, &vsync_r);
        pthread_t t;
        pthread_create(&t, NULL, vsync_thread, NULL);
    } else if (!vsync_r) {
        vsync_w = kernel_new_handle(vsync_event);
        vsync_r = kernel_new_handle(vsync_event);
    }
    // nn::os::AttachReadableHandleToSystemEvent(event, handle, managed=false, clear_mode=AutoClear)
    c->x[1] = vsync_r;
    c->x[2] = 0;
    c->x[3] = 1;
    guest_call(c, guest_sym("_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE"));
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nv18InitializeGraphicsEPvm", nv_initialize_graphics) { (void)c; }
HLE_FUNC("_ZN2nv16FinalizeGraphicsEv", nv_finalize_graphics) { (void)c; }
HLE_FUNC("_ZN2nv20SetGraphicsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_set_allocator) { (void)c; }
HLE_FUNC("_ZN2nv28SetGraphicsDevtoolsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_set_dt_allocator) { (void)c; }
