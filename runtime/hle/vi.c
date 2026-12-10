// nn::vi (display/layer) and nv:: (graphics driver init), implemented on the host.
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "../hle.h"
#include "../kernel.h"
#include "../nvn/display.h"
#include "../waitstats.h"
#include "../settings.h"

static uint32_t vsync_r, vsync_w;
static KEvent *vsync_event;
uint32_t vi_vsync_handle(void) { return vsync_r; }
volatile uint64_t g_vsync_count;  // vsyncs signalled so far (runtime/hle/framepace.c, runtime/nvn/pace.c)
volatile uint64_t g_vsync_ns;     // plat_now_ns() of the latest (stored after the count: count >= the vsync it's from;
                                  // also frame interpolation's game timeline)
uint64_t g_native_window;

#define VSYNC_PERIOD 16666667ull
static volatile uint64_t timer_period = VSYNC_PERIOD;  // the timer's period now (ns)
uint64_t vi_vsync_period_ns(void) { return timer_period; }

// Locked to the display (LARECOMP_VSYNC_LOCK=0: off): the timer's ticks are moved (at most 0.25 ms a tick) until the
// presents' deadlines sit where the backend wants them on the display's refresh (runtime/nvn/display.c
// disp_phase_error), and its period follows the display's (an integral of that error: a 59.94 Hz display). Unlocked,
// its phase against the display is wherever it started and creeps, and while a deadline sits right at a refresh,
// images alternate between two refreshes: a 120 Hz display showed 100-130 of every 600 images for 25 ms and the next for
// 8.3 (M3 Max, 2026-12-09). After Super Odyssey PC Recomp (MIT, runtime/hle/vi.c), which takes its period from the
// spacing of shown images and its phase from a fixed time after them (55% of a period). Here neither: that spacing
// wanders exactly while images alternate (the lock never took hold), and the safe phase depends on where the deadline
// falls within the display's own refresh (55% of 16.7 ms is 0.8 ms past a 120 Hz refresh: the latch).
// Metal only (Vulkan's mailbox presents showed no held images to fix). Off while the reports stop (a pause, a hidden
// window, Frame Generation's own presenter) or on a display whose refresh the game's 60 doesn't divide (100 or 144 Hz:
// no phase is steady there).
static bool lock_on(void) {
    static int on = -1;
    if (on < 0) on = !getenv("LARECOMP_VSYNC_LOCK") || atoi(getenv("LARECOMP_VSYNC_LOCK"));
    return on;
}

static void *vsync_thread(void *arg) {
    (void)arg;
    waitstats_thread("vsync timer");
    const uint64_t period = VSYNC_PERIOD;
    plat_thread_realtime(period);
    plat_thread_perf_core(PLAT_PERF_VSYNC);
    uint64_t next = plat_now_ns();
    bool locked = false;
    for (;;) {
        int64_t err;
        if (lock_on() && disp_phase_error(&err)) {
            // (1/64 of the error a tick: it is a mean over the last ~16 images, so a faster step would overshoot; the
            // period's correction 1/4096 of it, within 1%)
            static double corr;
            corr += err / 4096.0;
            corr = corr > period / 100.0 ? period / 100.0 : corr < -(double)period / 100 ? -(double)period / 100 : corr;
            static double frac;  // (the period's fraction of a ns, carried)
            frac += (double)period + corr;
            uint64_t step = (uint64_t)frac;
            frac -= (double)step;
            int64_t adj = err / 64;
            adj = adj > 250000 ? 250000 : adj < -250000 ? -250000 : adj;
            next += step + adj;
            timer_period = (uint64_t)(period + corr);
            if (!locked) LOG("[vi] vsync timer locked to the display (deadline %+.2f ms from its place)\n", err / 1e6), locked = true;
        } else {
            if (locked) LOG("[vi] vsync timer unlocked (no steady display reports)\n"), locked = false;
            timer_period = period;
            next += period;
        }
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
