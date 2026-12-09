// When each game frame's image reached the screen on Vulkan (VK_KHR_present_id + VK_KHR_present_wait), for
// runtime/nvn/display.c: shown, dropped or held. A thread waits for each present id in turn and passes on when it
// completed. Only game frames get an id (not repeats, not Frame Generation's in-betweens: its presenter keeps its own
// counts). After Super Odyssey PC Recomp (MIT, runtime/nvn/vulkan/pacing.c), which is built on this project.
// Only when asked for (LARECOMP_LOG_DISPLAY=1 or LARECOMP_VK_PRESENT_WAIT=1) and the driver has both extensions: the
// counts are only logged then, and present wait has a history of driver and overlay trouble (only NVIDIA on Windows
// has run it here). Otherwise the extensions aren't enabled, no present gets an id and no thread starts.
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "../../platform.h"
#include "../display.h"
#include "vk.h"

#ifdef VK_KHR_present_wait
static bool pw_on;
static PFN_vkWaitForPresentKHR wait_fn;
static uint64_t given;           // (the presenting thread) the last id handed out
static _Atomic uint64_t queued;  // the last id whose present call was made
static uint64_t done;            // (the thread) the last id it finished with
static struct {
    uint64_t frame;
    VkSwapchainKHR sc;
    _Atomic bool ok;  // (its present call succeeded)
} ids[256];
static pthread_mutex_t wait_mx = PTHREAD_MUTEX_INITIALIZER;  // held while waiting on a swapchain (vk_pw_retire)
static pthread_mutex_t cmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

bool vk_pw_want(void) {
    const char *e = getenv("LARECOMP_VK_PRESENT_WAIT"), *l = getenv("LARECOMP_LOG_DISPLAY");
    return (e && atoi(e)) || (l && atoi(l));
}

static void *pw_thread(void *arg) {
    (void)arg;
    plat_thread_realtime(0);  // (the completion times are the point: woken promptly)
    unsigned tries = 0, lost = 0, seen = 0;
    for (;;) {
        pthread_mutex_lock(&cmx);
        while (atomic_load(&queued) <= done) pthread_cond_wait(&cv, &cmx);
        pthread_mutex_unlock(&cmx);
        uint64_t k = done + 1;
        int i = (int)(k % 256);
        if (!atomic_load(&ids[i].ok)) { done = k, tries = 0; continue; }  // (its present failed)
        pthread_mutex_lock(&wait_mx);
        VkSwapchainKHR sc = ids[i].sc == g_vk.swapchain ? ids[i].sc : VK_NULL_HANDLE;
        VkResult r = sc ? wait_fn(g_vk.dev, sc, k, 5000000ull) : VK_ERROR_OUT_OF_DATE_KHR;
        pthread_mutex_unlock(&wait_mx);
        uint64_t t = plat_now_ns();
        if (r == VK_TIMEOUT && ++tries < 40) continue;  // (up to 200 ms: a long frame on the display, a pause)
        bool ok = r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
        disp_present_done(ids[i].frame, t, ok);
        done = k, tries = 0;
        seen += ok, lost += !ok;
        // (an overlay or driver layer that wraps the present - some capture and frame-generation tools do - can make
        // every wait time out: stop waiting after 8 such presents and nothing seen)
        if (!seen && lost >= 8) {
            pw_on = false;
            LOG("[display] present wait gives nothing on this swapchain: off\n");
            return NULL;
        }
    }
}

void vk_pw_init(bool enabled) {
    if (!enabled) return;
    wait_fn = (PFN_vkWaitForPresentKHR)vkGetDeviceProcAddr(g_vk.dev, "vkWaitForPresentKHR");
    pthread_t th;
    pw_on = wait_fn && pthread_create(&th, NULL, pw_thread, NULL) == 0;
    if (pw_on) pthread_detach(th);
    LOG("[display] present timing: %s\n", pw_on ? "on (present wait)" : "off");
}

// (the presenting thread) an id for game frame `frame`'s present (0: none - not timed)
uint64_t vk_pw_tag(uint64_t frame) {
    if (!pw_on) return 0;
    uint64_t k = ++given;
    int i = (int)(k % 256);
    ids[i].frame = frame, ids[i].sc = g_vk.swapchain;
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
    atomic_store(&ids[id % 256].ok, ok);
    pthread_mutex_lock(&cmx);
    atomic_store(&queued, id);
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&cmx);
}
// (create_swapchain) the old swapchain is about to be destroyed: no wait is on it after this returns
void vk_pw_retire(void) {
    pthread_mutex_lock(&wait_mx);
    pthread_mutex_unlock(&wait_mx);
}
#else
bool vk_pw_want(void) { return false; }
void vk_pw_init(bool enabled) { (void)enabled; }
uint64_t vk_pw_tag(uint64_t frame) { (void)frame; return 0; }
void vk_pw_presented(uint64_t id, uint64_t call_ns, bool ok) { (void)id, (void)call_ns, (void)ok; }
void vk_pw_retire(void) {}
#endif
