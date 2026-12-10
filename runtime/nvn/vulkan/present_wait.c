// When each game frame's image reached the screen on Vulkan (VK_KHR_present_id + VK_KHR_present_wait), for
// runtime/nvn/display.c: shown, dropped or held. A thread waits for each present id in turn and passes on when it
// completed. Only game frames get an id (not repeats, not Frame Generation's in-betweens: its presenter keeps its own
// counts). After Super Odyssey PC Recomp (MIT, runtime/nvn/vulkan/pacing.c), which is built on this project.
// Only when asked for (LARECOMP_LOG_DISPLAY=1 or LARECOMP_VK_PRESENT_WAIT=1) and the driver has both extensions: the
// counts are only logged then, and present wait has a history of driver and overlay trouble (only NVIDIA on Windows
// has run it here). Otherwise the extensions aren't enabled, no present gets an id and no thread starts.
//
// The swapchain and the thread. vkWaitForPresentKHR's swapchain "may be simultaneously used by other threads in calls
// to functions other than vkDestroySwapchainKHR" (the spec's exception to external synchronization for this call), so
// the render thread's acquire and the recorder's present need no lock against the wait. What the wait may not meet:
// the swapchain destroyed, or retired ("swapchain must not be in the retired state": a swapchain is retired once it
// was passed on as oldSwapchain). So vk_pw_retire comes before either: it waits for the wait in flight (wait_mx) and
// starts a new generation; ids of an older generation are never waited for. A generation and not the handle: a new
// swapchain can get the old one's handle.
// The thread runs at normal priority: a driver that polls inside the wait would hold a core at a real-time priority,
// and a wake-up a fraction of a ms late changes no count (a held image is half a game frame late). present_time.h
// says which completions' times count.
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "../../platform.h"
#include "../display.h"
#include "present_time.h"
#include "vk.h"

#ifdef VK_KHR_present_wait
#define PW_IDS 256                   // ids in flight; vk_pw_tag gives none out past that
#define PW_BEHIND 16                 // this many ids waiting: on with the newest (their times are long gone)
#define PW_GIVE_UP_NS 200000000ull   // an id not complete this long after its wait began: lost (a pause, a long frame)
static _Atomic bool pw_on, stop;
static PFN_vkWaitForPresentKHR wait_fn;
static uint64_t given;            // (the presenting thread) the last id handed out
static _Atomic uint64_t queued;   // the last id whose present call was made
static _Atomic uint64_t done;     // the last id the thread finished with
static _Atomic uint32_t gen;      // the swapchain's generation (written with wait_mx held)
static _Atomic int retiring;      // vk_pw_retire wants wait_mx: the thread keeps off it meanwhile
static struct {
    uint64_t frame, ready_ns;  // (ready_ns: its present call returned)
    VkSwapchainKHR sc;
    uint32_t gen;
    _Atomic bool ok;  // (its present call succeeded)
} ids[PW_IDS];  // (a slot is written before `queued` reaches its id and not again until `done` passed it)
static pthread_mutex_t wait_mx = PTHREAD_MUTEX_INITIALIZER;  // held while waiting on a swapchain (vk_pw_retire)
static pthread_mutex_t cmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

bool vk_pw_want(void) {
    const char *e = getenv("LARECOMP_VK_PRESENT_WAIT"), *l = getenv("LARECOMP_LOG_DISPLAY");
    return (e && atoi(e)) || (l && atoi(l));
}

static void *pw_thread(void *arg) {
    (void)arg;
    PwClock clk = {0};
    unsigned lost = 0, seen = 0;
    uint64_t began = 0;  // when the wait for the id in hand began (0: a new id)
    for (;;) {
        uint64_t d = atomic_load(&done);
        pthread_mutex_lock(&cmx);
        while (!atomic_load(&stop) && atomic_load(&queued) <= d) pthread_cond_wait(&cv, &cmx);
        pthread_mutex_unlock(&cmx);
        if (atomic_load(&stop)) return NULL;
        uint64_t q = atomic_load(&queued), k = d + 1;
        if (q - d > PW_BEHIND) {  // (every wait timing out - a covered window, a pause: the ids between are not reported)
            atomic_store(&done, q - 1);
            k = q, began = 0;
        }
        int i = (int)(k % PW_IDS);
        uint64_t t = 0;
        int what = DISP_PW_LOST;
        if (atomic_load(&ids[i].ok)) {  // (else its present failed)
            if (!began) began = plat_now_ns(), clk.stall = pw_stall_ns(disp_refresh_ns()), pw_begin(&clk, ids[i].ready_ns);
            // (on the timeout path the thread is back at wait_mx within microseconds: without this the render thread
            // could wait for it through many waits)
            while (atomic_load(&retiring)) plat_sleep_until_ns(plat_now_ns() + 200000);
            pthread_mutex_lock(&wait_mx);
            bool live = !atomic_load(&stop) && ids[i].gen == atomic_load(&gen);
            uint64_t t0 = plat_now_ns();
            VkResult r = live ? wait_fn(g_vk.dev, ids[i].sc, k, PW_WAIT_NS) : VK_ERROR_OUT_OF_DATE_KHR;
            pthread_mutex_unlock(&wait_mx);
            t = plat_now_ns();
            if (r == VK_TIMEOUT) {
                pw_waited(&clk, t0, t, false);
                // (a driver whose wait returns without waiting must not turn this into a busy loop)
                if (t - t0 < PW_WAIT_NS / 4) plat_sleep_until_ns(t + PW_WAIT_NS / 2);
                if (t - began < PW_GIVE_UP_NS) continue;
                // (an overlay or driver layer that wraps the present - some capture and frame-generation tools do -
                // can make every wait time out: stop after 8 such presents and nothing seen. Only waits that timed
                // out on the swapchain in use count, not the presents a new swapchain or a failed present left behind)
                if (!seen && ++lost >= 8) {
                    atomic_store(&pw_on, false);
                    LOG("[display] present wait gives nothing on this swapchain: off\n");
                    return NULL;
                }
            } else if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
                what = pw_waited(&clk, t0, t, true) ? DISP_PW_TIMED : DISP_PW_UNTIMED;
                seen++;
            } else if (r == VK_ERROR_DEVICE_LOST) {  // (the render thread reports it)
                atomic_store(&pw_on, false);
                return NULL;
            }
        }
        disp_present_done(ids[i].frame, t, what);
        atomic_store(&done, k);
        began = 0;
    }
}

void vk_pw_init(bool enabled) {
    if (!enabled) return;
    wait_fn = (PFN_vkWaitForPresentKHR)vkGetDeviceProcAddr(g_vk.dev, "vkWaitForPresentKHR");
    pthread_t th;
    bool on = wait_fn && pthread_create(&th, NULL, pw_thread, NULL) == 0;
    if (on) pthread_detach(th);
    atomic_store(&pw_on, on);
    LOG("[display] present timing: %s\n", on ? "on (present wait)" : "off");
}

// (the presenting thread) an id for game frame `frame`'s present (0: none - not timed)
uint64_t vk_pw_tag(uint64_t frame) {
    if (!atomic_load(&pw_on)) return 0;
    if (given - atomic_load(&done) >= PW_IDS - 1) return 0;  // (the thread is that far behind: its slots stay as they are)
    uint64_t k = ++given;
    int i = (int)(k % PW_IDS);
    ids[i].frame = frame, ids[i].sc = g_vk.swapchain, ids[i].gen = atomic_load(&gen), ids[i].ready_ns = 0;
    atomic_store(&ids[i].ok, false);
    return k;
}
// (the present call's thread: record.c present_run) after id's present call: in flight, or never (failed)
void vk_pw_presented(uint64_t id, uint64_t call_ns, bool ok) {
    if (!id) return;
    // (no deadline for the vsync lock here: measured on an RTX 3080 Ti at 120 Hz, 2026-12-09, mailbox replaces a queued
    // image instead of holding it a refresh, so no images were held with or without the lock, and the lock only chased
    // noise - locking and unlocking every second, its period at the 1% limit)
    (void)call_ns;
    ids[id % PW_IDS].ready_ns = plat_now_ns();
    atomic_store(&ids[id % PW_IDS].ok, ok);
    pthread_mutex_lock(&cmx);
    atomic_store(&queued, id);
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&cmx);
}
// (create_swapchain, recreate_surface; every present of the swapchain in use made - rec_drain) that swapchain is about
// to be retired or destroyed: no wait is on it when this returns, and none begins on it after
void vk_pw_retire(void) {
    atomic_fetch_add(&retiring, 1);
    pthread_mutex_lock(&wait_mx);
    atomic_fetch_add(&gen, 1);
    pthread_mutex_unlock(&wait_mx);
    atomic_fetch_sub(&retiring, 1);
}
// (backend_quit, after the recorder stopped) no wait is in the driver when this returns, and none begins: layers tear
// their swapchain state down as the process exits
void vk_pw_quit(void) {
    atomic_store(&pw_on, false);
    pthread_mutex_lock(&cmx);
    atomic_store(&stop, true);
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&cmx);
    // (a wait ends within its timeout; a driver whose wait hangs must not hang the exit: on after 100 ms)
    for (uint64_t t0 = plat_now_ns(); plat_now_ns() - t0 < 100000000ull; plat_sleep_until_ns(plat_now_ns() + 1000000))
        if (pthread_mutex_trylock(&wait_mx) == 0) { pthread_mutex_unlock(&wait_mx); break; }
}
#else
bool vk_pw_want(void) { return false; }
void vk_pw_init(bool enabled) { (void)enabled; }
uint64_t vk_pw_tag(uint64_t frame) { (void)frame; return 0; }
void vk_pw_presented(uint64_t id, uint64_t call_ns, bool ok) { (void)id, (void)call_ns, (void)ok; }
void vk_pw_retire(void) {}
void vk_pw_quit(void) {}
#endif
