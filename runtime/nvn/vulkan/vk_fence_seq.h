// Submission numbers without a timeline semaphore (record.c, exec.c vk_completed_seq / vk_wait_seq): one fence per
// submission and a thread that waits for them in order and publishes the number of the last one done.
//
// For Turnip on Android's KGSL kernel driver. Mesa builds timeline semaphores there from one sync object per value and
// polls the pending ones, under the semaphore's lock, whenever a value is read and whenever a submission signals one.
// Before Mesa's e984ef29 (October 2026, "tu/kgsl: Prevent indefinite wait times for 0 timeout waits") that poll waited
// until the GPU was done. So the window image's submission blocked until the GPU had finished the game's work, and the
// game thread's look at the counter blocked with it: CPU and GPU took turns although the frame fence is waited one
// frame late (overlap_on), and an Adreno 740 with 5 ms of CPU and 11 ms of GPU work a frame fell to the 30 fps mode.
// A fence's wait is meant to block, and here it blocks only the thread below. Reading the number is an atomic load.
//
// Needs plat_now_ns and the Vulkan prototypes; tools/test_vk_fence_seq.c checks it without a GPU.
#pragma once
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define FSEQ_RING 32  // (more than the submissions in flight, VK_SUBS)
static struct {
    bool on;
    VkDevice dev;
    pthread_mutex_t mu;
    pthread_cond_t cv;          // a submission was made / is done
    VkFence fence[FSEQ_RING];   // submission n's: n % FSEQ_RING, unsignalled again before n is published as done
    _Atomic uint64_t done;      // the last submission the GPU finished
    uint64_t submitted;         // (mu) the last one the driver has
    VkResult err;               // (mu) a fence wait's error (device lost): every wait returns it
} fseq = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};

static void *fseq_run(void *arg) {
    (void)arg;
    for (uint64_t n = 1;; n++) {
        pthread_mutex_lock(&fseq.mu);
        while (fseq.submitted < n) pthread_cond_wait(&fseq.cv, &fseq.mu);
        pthread_mutex_unlock(&fseq.mu);
        VkFence *f = &fseq.fence[n % FSEQ_RING];
        VkResult r;
        do r = vkWaitForFences(fseq.dev, 1, f, VK_TRUE, UINT64_MAX); while (r == VK_TIMEOUT);
        if (r == VK_SUCCESS) r = vkResetFences(fseq.dev, 1, f);
        pthread_mutex_lock(&fseq.mu);
        if (r == VK_SUCCESS) atomic_store_explicit(&fseq.done, n, memory_order_release);
        else fseq.err = r;
        pthread_cond_broadcast(&fseq.cv);
        pthread_mutex_unlock(&fseq.mu);
        if (r != VK_SUCCESS) return NULL;
    }
}

// Before the first submission. False: no fences or no thread (the timeline is used then).
static bool fseq_init(VkDevice dev) {
    fseq.dev = dev;
    VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    int n = 0;
    while (n < FSEQ_RING && vkCreateFence(dev, &fi, NULL, &fseq.fence[n]) == VK_SUCCESS) n++;
    pthread_t th;
    if (n == FSEQ_RING && pthread_create(&th, NULL, fseq_run, NULL) == 0) {
        pthread_detach(th);
        return fseq.on = true;
    }
    while (n) vkDestroyFence(dev, fseq.fence[--n], NULL);
    return false;
}

static uint64_t fseq_done(void) { return atomic_load_explicit(&fseq.done, memory_order_acquire); }

// Until the GPU finished submission n, which the driver must have. VK_TIMEOUT after timeout_ns.
static VkResult fseq_wait(uint64_t n, uint64_t timeout_ns) {
    if (fseq_done() >= n) return VK_SUCCESS;
    uint64_t t0 = plat_now_ns();
    VkResult r = VK_SUCCESS;
    pthread_mutex_lock(&fseq.mu);
    while (fseq_done() < n) {
        if ((r = fseq.err) != VK_SUCCESS) break;
        uint64_t spent = plat_now_ns() - t0;
        if (spent >= timeout_ns) { r = VK_TIMEOUT; break; }
        uint64_t ns = timeout_ns - spent < 1000000000ull ? timeout_ns - spent : 1000000000ull;
        struct timespec ts;  // (the wall clock can jump: slices of a second at most, the time counted above)
        clock_gettime(CLOCK_REALTIME, &ts);
        ns += (uint64_t)ts.tv_nsec;
        ts.tv_sec += (time_t)(ns / 1000000000ull);
        ts.tv_nsec = (long)(ns % 1000000000ull);
        pthread_cond_timedwait(&fseq.cv, &fseq.mu, &ts);
    }
    pthread_mutex_unlock(&fseq.mu);
    return r;
}

// The fence for submission n (numbers go up by one), then fseq_submitted once the driver took it
static VkFence fseq_fence(uint64_t n) {
    if (n > FSEQ_RING) fseq_wait(n - FSEQ_RING, UINT64_MAX);  // (never waits with FSEQ_RING above the submissions in flight)
    return fseq.fence[n % FSEQ_RING];
}
static void fseq_submitted(uint64_t n) {
    pthread_mutex_lock(&fseq.mu);
    fseq.submitted = n;
    pthread_cond_broadcast(&fseq.cv);
    pthread_mutex_unlock(&fseq.mu);
}
