// Submissions counted with fences (runtime/nvn/vulkan/vk_fence_seq.h) against a pretend GPU that takes a while, without
// a real one: reading the number and submitting never wait for the GPU, numbers complete in order, errors end waits.
// clang -std=gnu11 -O1 tools/test_vk_fence_seq.c -o build/test-vk-fence-seq && build/test-vk-fence-seq   (needs the Vulkan headers)
#define VK_NO_PROTOTYPES
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan_core.h>

static uint64_t plat_now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

// The GPU: work[] in order, each work_us long; a fence is an index + 1
static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gc = PTHREAD_COND_INITIALIZER;
static struct { bool signalled, queued; } fences[64];
static int nfences, fail_create_at = -1, reused_busy, resets_unsignalled;
static uint64_t work[4096], nwork;
static bool lost;
static int work_us = 5000;

static VkResult vkCreateFence(VkDevice d, const VkFenceCreateInfo *i, const VkAllocationCallbacks *a, VkFence *f) {
    (void)d, (void)i, (void)a;
    if (nfences == fail_create_at) return VK_ERROR_OUT_OF_HOST_MEMORY;
    memset(&fences[nfences], 0, sizeof fences[0]);
    *f = (VkFence)(uintptr_t)++nfences;
    return VK_SUCCESS;
}
static void vkDestroyFence(VkDevice d, VkFence f, const VkAllocationCallbacks *a) { (void)d, (void)f, (void)a; nfences--; }
static VkResult vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t) {
    (void)d, (void)n, (void)all, (void)t;
    pthread_mutex_lock(&gm);
    while (!lost && !fences[(uintptr_t)*f - 1].signalled) pthread_cond_wait(&gc, &gm);
    VkResult r = lost ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
    pthread_mutex_unlock(&gm);
    return r;
}
static VkResult vkResetFences(VkDevice d, uint32_t n, const VkFence *f) {
    (void)d, (void)n;
    pthread_mutex_lock(&gm);
    if (!fences[(uintptr_t)*f - 1].signalled) resets_unsignalled++;
    fences[(uintptr_t)*f - 1].signalled = fences[(uintptr_t)*f - 1].queued = false;
    pthread_mutex_unlock(&gm);
    return VK_SUCCESS;
}
#include "../runtime/nvn/vulkan/vk_fence_seq.h"

static _Atomic uint64_t gpu_finished;  // (set before the fence signals: done may never run ahead of it)
static void *gpu(void *arg) {
    (void)arg;
    for (uint64_t i = 0;; i++) {
        pthread_mutex_lock(&gm);
        while (nwork <= i) pthread_cond_wait(&gc, &gm);
        uint64_t f = work[i % 4096];
        pthread_mutex_unlock(&gm);
        if (work_us) usleep((useconds_t)work_us);
        gpu_finished = i + 1;
        pthread_mutex_lock(&gm);
        fences[f - 1].signalled = true;
        pthread_cond_broadcast(&gc);
        pthread_mutex_unlock(&gm);
    }
    return NULL;
}
static void submit(uint64_t n) {
    VkFence f = fseq_fence(n);
    pthread_mutex_lock(&gm);
    if (fences[(uintptr_t)f - 1].queued) reused_busy++;
    fences[(uintptr_t)f - 1].queued = true;
    work[nwork++ % 4096] = (uintptr_t)f;
    pthread_cond_broadcast(&gc);
    pthread_mutex_unlock(&gm);
    fseq_submitted(n);
}

static int fails;
#define CHECK(c, what) do { bool ok_ = (c); printf("%s %s\n", ok_ ? "ok  " : "FAIL", what); fails += !ok_; } while (0)

int main(void) {
    fail_create_at = 5;
    CHECK(!fseq_init(VK_NULL_HANDLE) && !fseq.on && nfences == 0, "no fences: off, what was made is destroyed");
    fail_create_at = -1;
    CHECK(fseq_init(VK_NULL_HANDLE) && fseq.on, "on");
    CHECK(fseq_done() == 0 && fseq_wait(0, 0) == VK_SUCCESS, "nothing submitted: 0 done, waiting for 0 returns");
    pthread_t th;
    pthread_create(&th, NULL, gpu, NULL);

    work_us = 200000;  // (long against any scheduling delay)
    uint64_t t0 = plat_now_ns();
    submit(1);
    submit(2);
    uint64_t d = fseq_done(), dt = plat_now_ns() - t0;
    CHECK(d == 0 && dt < 100000000ull, "submitting behind unfinished work and reading the number don't wait for the GPU");
    CHECK(fseq_wait(1, 1000000) == VK_TIMEOUT, "a wait that runs out: VK_TIMEOUT");
    CHECK(fseq_wait(1, 10000000000ull) == VK_SUCCESS && fseq_done() >= 1 && gpu_finished >= 1, "a wait ends once its submission is done");
    CHECK(fseq_wait(2, 10000000000ull) == VK_SUCCESS && fseq_done() == 2, "and the next one");

    work_us = 0;
    uint64_t last = 0;
    bool ordered = true, ahead = false;
    for (uint64_t n = 3; n < 3000; n++) {  // (as sub(): at most 24 in flight)
        if (n > 24 && fseq_wait(n - 24, 10000000000ull) != VK_SUCCESS) ordered = false;
        submit(n);
        uint64_t now = fseq_done();
        if (now < last) ordered = false;
        if (now > gpu_finished) ahead = true;
        last = now;
    }
    CHECK(fseq_wait(2999, 10000000000ull) == VK_SUCCESS && ordered, "3000 submissions round the ring, in order");
    CHECK(!ahead, "a number is never done before the GPU finished it");
    CHECK(!reused_busy && !resets_unsignalled, "a fence is reused only after its wait and reset");

    work_us = 200000;
    submit(3000);
    pthread_mutex_lock(&gm);
    lost = true;
    pthread_cond_broadcast(&gc);
    pthread_mutex_unlock(&gm);
    CHECK(fseq_wait(3000, 10000000000ull) == VK_ERROR_DEVICE_LOST && fseq_done() == 2999, "device lost: the wait returns it, the number stays");
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
