// The fences that stand in for a timeline semaphore (runtime/nvn/vulkan/vk_timeline.h), without a GPU: a thread plays it.
// clang -std=gnu11 -O1 -pthread tools/test_vk_timeline.c -o build/test-vk-timeline && build/test-vk-timeline   (needs the Vulkan headers)
#define VK_NO_PROTOTYPES
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan_core.h>

#define H(type, n) ((type)(uintptr_t)(n))
#define FENCES 256
static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gc = PTHREAD_COND_INITIALIZER;
static struct { bool signalled, submitted; int waiting; } fen[FENCES];  // (handle: index + 1)
static int nfences, order[1 << 16], submitted, finished, misuse, submits, resets;
static bool lost;
static struct { uint32_t nsig, nwait, ncb; VkSemaphore sig[4]; VkFence fence; } last;
static const void *created_next;
static int sems;

static VkResult vkCreateFence(VkDevice d, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *a, VkFence *f) {
    (void)d, (void)a;
    pthread_mutex_lock(&gm);
    if (nfences == FENCES || ci->flags) misuse++;
    *f = H(VkFence, ++nfences);
    pthread_mutex_unlock(&gm);
    return VK_SUCCESS;
}
static VkResult vkGetFenceStatus(VkDevice d, VkFence f) {
    (void)d;
    pthread_mutex_lock(&gm);
    VkResult r = lost ? VK_ERROR_DEVICE_LOST : fen[(uintptr_t)f - 1].signalled ? VK_SUCCESS : VK_NOT_READY;
    pthread_mutex_unlock(&gm);
    return r;
}
static VkResult vkResetFences(VkDevice d, uint32_t n, const VkFence *f) {
    (void)d;
    pthread_mutex_lock(&gm);
    int i = (int)(uintptr_t)f[0] - 1;
    if (n != 1 || fen[i].waiting || (fen[i].submitted && !fen[i].signalled)) misuse++;  // (in use by a waiter, or by the GPU)
    fen[i].signalled = fen[i].submitted = false, resets++;
    pthread_mutex_unlock(&gm);
    return VK_SUCCESS;
}
static VkResult vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout) {
    (void)d, (void)n, (void)all;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    uint64_t ns = (uint64_t)t.tv_nsec + (timeout > 5000000000ull ? 5000000000ull : timeout);
    t.tv_sec += (time_t)(ns / 1000000000ull), t.tv_nsec = (long)(ns % 1000000000ull);
    int i = (int)(uintptr_t)f[0] - 1;
    pthread_mutex_lock(&gm);
    fen[i].waiting++;
    int e = 0;
    while (!fen[i].signalled && !lost && !e) e = pthread_cond_timedwait(&gc, &gm, &t);
    VkResult r = lost ? VK_ERROR_DEVICE_LOST : fen[i].signalled ? VK_SUCCESS : VK_TIMEOUT;
    fen[i].waiting--;
    pthread_mutex_unlock(&gm);
    return r;
}
static VkResult mock_create(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *s) {
    (void)d, (void)a;
    created_next = ci->pNext;
    *s = H(VkSemaphore, 0x100 + ++sems);
    return VK_SUCCESS;
}
static VkResult submit_result;
static VkResult mock_submit(VkQueue q, uint32_t n, const VkSubmitInfo2 *si, VkFence f) {
    (void)q;
    if (submit_result != VK_SUCCESS) return submit_result;
    pthread_mutex_lock(&gm);
    if (n != 1) misuse++;
    last.nsig = si->signalSemaphoreInfoCount, last.nwait = si->waitSemaphoreInfoCount, last.ncb = si->commandBufferInfoCount;
    for (uint32_t i = 0; i < last.nsig; i++) last.sig[i] = si->pSignalSemaphoreInfos[i].semaphore;
    last.fence = f, submits++;
    if (f) {
        int i = (int)(uintptr_t)f - 1;
        if (fen[i].signalled || fen[i].submitted) misuse++;
        fen[i].submitted = true;
        order[submitted++] = i;
    }
    pthread_cond_broadcast(&gc);
    pthread_mutex_unlock(&gm);
    return VK_SUCCESS;
}
static void gpu_finish(int upto) {  // the first upto submissions with a fence are done
    pthread_mutex_lock(&gm);
    while (finished < upto) fen[order[finished++]].signalled = true;
    pthread_cond_broadcast(&gc);
    pthread_mutex_unlock(&gm);
}
static PFN_vkCreateSemaphore vkCreateSemaphore = mock_create;
static PFN_vkQueueSubmit2 vkQueueSubmit2 = mock_submit;
static PFN_vkWaitSemaphores vkWaitSemaphores;
static PFN_vkGetSemaphoreCounterValue vkGetSemaphoreCounterValue;
#include "../runtime/nvn/vulkan/vk_timeline.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
static const VkDevice dev = (VkDevice)(uintptr_t)1;
static VkSemaphore timeline, binary;

static uint64_t value(void) {
    uint64_t v = 0;
    return vkGetSemaphoreCounterValue(dev, timeline, &v) == VK_SUCCESS ? v : ~0ull;
}
static VkResult wait_for(uint64_t v, uint64_t timeout) {
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &v};
    return vkWaitSemaphores(dev, &wi, timeout);
}
static VkResult submit(uint64_t v, bool present) {
    VkCommandBufferSubmitInfo cb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    VkSemaphoreSubmitInfo sig[2] = {{.semaphore = timeline, .value = v}, {.semaphore = binary}}, wt = {.semaphore = binary};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb,
                        .signalSemaphoreInfoCount = present ? 2 : 1, .pSignalSemaphoreInfos = sig,
                        .waitSemaphoreInfoCount = present, .pWaitSemaphoreInfos = &wt};
    return vkQueueSubmit2(NULL, 1, &si, VK_NULL_HANDLE);
}

// The race: one thread submits, one plays the GPU, three read the value and wait for submissions
#define N 20000
static _Atomic uint64_t handed;
static _Atomic int bad;
static uint64_t base;  // the submissions before the race
static void *gpu(void *p) {
    (void)p;
    for (int done = 0; done < N;) {
        pthread_mutex_lock(&gm);
        while (submitted == finished) pthread_cond_wait(&gc, &gm);
        int upto = submitted - (submitted - finished > 3 ? (submitted * 7) % 3 : 0);
        pthread_mutex_unlock(&gm);
        gpu_finish(upto);
        pthread_mutex_lock(&gm);
        done = finished - (int)base;
        pthread_mutex_unlock(&gm);
    }
    return NULL;
}
static void *waiter(void *p) {
    uint64_t seed = (uintptr_t)p, prev = 0;
    while (prev < base + N) {
        uint64_t h = atomic_load(&handed);
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        uint64_t want = h > 4 ? h - (seed >> 33) % 4 : h;
        if (wait_for(want, 5000000000ull) != VK_SUCCESS) atomic_fetch_add(&bad, 1);
        uint64_t v = value();
        if (v < want || v < prev || v > atomic_load(&handed) + 1) atomic_fetch_add(&bad, 1);
        prev = v;
    }
    return NULL;
}

int main(void) {
    tl1_install(dev);
    VkSemaphoreTypeCreateInfo st = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &st};
    CHECK(vkCreateSemaphore(dev, &ci, NULL, &timeline) == VK_SUCCESS && !created_next);  // (the driver knows no such type)
    ci.pNext = NULL;
    CHECK(vkCreateSemaphore(dev, &ci, NULL, &binary) == VK_SUCCESS && tl1.sem == timeline && binary != timeline);
    CHECK(value() == 0 && wait_for(0, 0) == VK_SUCCESS);
    // a submission: the timeline is left out, a fence comes in; the binary semaphores stay
    CHECK(submit(1, false) == VK_SUCCESS && last.nsig == 0 && last.fence && last.ncb == 1);
    CHECK(submit(2, true) == VK_SUCCESS && last.nsig == 1 && last.sig[0] == binary && last.nwait == 1 && last.fence);
    CHECK(value() == 0 && wait_for(1, 1000000) == VK_TIMEOUT && wait_for(2, 0) == VK_TIMEOUT);
    gpu_finish(1);
    CHECK(value() == 1 && wait_for(1, 0) == VK_SUCCESS && wait_for(2, 1000000) == VK_TIMEOUT);
    gpu_finish(2);
    CHECK(wait_for(2, 0) == VK_SUCCESS && value() == 2);
    CHECK(wait_for(3, 1000000) == VK_TIMEOUT);  // (never submitted)
    // one that doesn't signal the timeline passes as it is, with the caller's fence
    VkSubmitInfo2 plain = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    int n = submitted;
    CHECK(vkQueueSubmit2(NULL, 1, &plain, VK_NULL_HANDLE) == VK_SUCCESS && !last.fence && submitted == n && value() == 2);
    // a failed submission doesn't count, and its fence is used again
    submit_result = VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(submit(3, false) == VK_ERROR_OUT_OF_HOST_MEMORY && tl1.count == 0);
    submit_result = VK_SUCCESS;
    CHECK(submit(3, false) == VK_SUCCESS && value() == 2);
    gpu_finish(3);
    CHECK(value() == 3);
    // a wait for an earlier submission returns although later ones run
    for (uint64_t v = 4; v <= 10; v++) submit(v, false);
    gpu_finish(6);
    CHECK(wait_for(5, 0) == VK_SUCCESS && value() == 6 && wait_for(7, 0) == VK_TIMEOUT);
    gpu_finish(10);
    CHECK(value() == 10);
    // the race
    base = 10;
    atomic_store(&handed, base);
    pthread_t t[4];
    pthread_create(&t[0], NULL, gpu, NULL);
    for (uintptr_t i = 1; i < 4; i++) pthread_create(&t[i], NULL, waiter, (void *)(i * 977));
    for (uint64_t v = base + 1; v <= base + N; v++) {
        if (submit(v, v & 1) != VK_SUCCESS) atomic_fetch_add(&bad, 1);
        atomic_store(&handed, v);
    }
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(!atomic_load(&bad) && value() == base + N);
    CHECK(nfences <= TL1_RING && resets > N / 2);
    // device lost: reported by the value, a wait and a submission
    submit(base + N + 1, false);
    lost = true;
    uint64_t v;
    CHECK(vkGetSemaphoreCounterValue(dev, timeline, &v) == VK_ERROR_DEVICE_LOST);
    CHECK(wait_for(base + N + 1, 1000000) == VK_ERROR_DEVICE_LOST && submit(base + N + 2, false) == VK_ERROR_DEVICE_LOST);
    CHECK(!misuse);
    printf("%d checks, %d failed (%d submissions, %d fences)\n", checks, failed, submits, nfences);
    return failed != 0;
}
