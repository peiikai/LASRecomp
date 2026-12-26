// Drivers without timeline semaphores (Android, below Vulkan 1.2): the backend's one timeline, g_vk.timeline, with a
// Vulkan 1.0 fence for each submission. tl1_install puts these in the place of vkCreateSemaphore, vkQueueSubmit2,
// vkWaitSemaphores and vkGetSemaphoreCounterValue. tools/test_vk_timeline.c checks them without a GPU.
// The timeline is a semaphore the driver never sees used: a submission that signals it gets a fence instead, and the
// timeline's value is the highest one whose fence is signalled. Everything is submitted to one queue, whose fences are
// signalled in order.
// Submissions come from one thread at a time, as for any queue (record.c); values are read and waited for from any.
// After ES-Six's Vulkan 1.0 support in mamcjr's LASRecompAndroid (MIT).
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Submissions in flight. The backend waits long before (exec.c SUBS); a full ring waits for its oldest.
#define TL1_RING 64

static struct {
    pthread_mutex_t mu;  // (all but dev, sem and submit: those are set before the first submission)
    VkDevice dev;
    VkSemaphore sem;  // the timeline
    PFN_vkCreateSemaphore create;
    PFN_vkQueueSubmit2 submit;
    struct { VkFence fence; uint64_t value; unsigned waiters; } slot[TL1_RING];
    unsigned head, count;  // the submissions not known to be done: slot[head] is the oldest
    uint64_t done;         // the timeline's value
} tl1 = {.mu = PTHREAD_MUTEX_INITIALIZER};

static uint64_t tl1_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static void tl1_nap(void) { nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL); }

// (mu held) takes the finished submissions off the ring
static VkResult tl1_poll(void) {
    while (tl1.count) {
        VkResult r = vkGetFenceStatus(tl1.dev, tl1.slot[tl1.head].fence);
        if (r != VK_SUCCESS) return r == VK_NOT_READY ? VK_SUCCESS : r;  // (else the device is lost)
        tl1.done = tl1.slot[tl1.head].value;
        tl1.head = (tl1.head + 1) % TL1_RING, tl1.count--;
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL tl1_value(VkDevice dev, VkSemaphore sem, uint64_t *value) {
    (void)dev, (void)sem;
    pthread_mutex_lock(&tl1.mu);
    VkResult r = tl1_poll();
    *value = tl1.done;
    pthread_mutex_unlock(&tl1.mu);
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL tl1_wait(VkDevice dev, const VkSemaphoreWaitInfo *wi, uint64_t timeout) {
    uint64_t value = wi->pValues[0], t0 = tl1_now();
    for (;;) {
        VkFence fence = VK_NULL_HANDLE;
        unsigned at = 0;
        pthread_mutex_lock(&tl1.mu);
        VkResult r = tl1_poll();
        if (r != VK_SUCCESS || tl1.done >= value) { pthread_mutex_unlock(&tl1.mu); return r; }
        for (unsigned k = 0; k < tl1.count && !fence; k++) {
            at = (tl1.head + k) % TL1_RING;
            if (tl1.slot[at].value >= value) fence = tl1.slot[at].fence, tl1.slot[at].waiters++;
        }
        pthread_mutex_unlock(&tl1.mu);
        uint64_t spent = tl1_now() - t0, left = spent < timeout ? timeout - spent : 0;
        if (fence) {
            r = vkWaitForFences(dev, 1, &fence, VK_TRUE, left);
            pthread_mutex_lock(&tl1.mu);
            tl1.slot[at].waiters--;
            pthread_mutex_unlock(&tl1.mu);
            if (r != VK_SUCCESS) return r;
        } else if (!left) return VK_TIMEOUT;
        else tl1_nap();  // (not submitted yet: the backend doesn't ask, vk_wait_seq)
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL tl1_create(VkDevice dev, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a,
                                                 VkSemaphore *sem) {
    const VkSemaphoreTypeCreateInfo *t = ci->pNext;  // (the only structure the backend chains)
    if (!t || t->sType != VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO || t->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE)
        return tl1.create(dev, ci, a, sem);
    VkSemaphoreCreateInfo binary = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .flags = ci->flags};
    VkResult r = tl1.create(dev, &binary, a, sem);
    if (r == VK_SUCCESS) tl1.sem = *sem, tl1.done = t->initialValue;
    return r;
}

// A fence for the next submission: the ring's next slot, once it is done and nobody waits on it
static VkResult tl1_fence(unsigned *at) {
    for (;;) {
        pthread_mutex_lock(&tl1.mu);
        VkResult r = tl1_poll();
        *at = (tl1.head + tl1.count) % TL1_RING;
        bool full = tl1.count == TL1_RING, busy = tl1.slot[*at].waiters != 0;
        pthread_mutex_unlock(&tl1.mu);
        if (r != VK_SUCCESS) return r;
        VkFence *f = &tl1.slot[*at].fence;  // (only this thread puts a slot back in use)
        if (full) {
            r = vkWaitForFences(tl1.dev, 1, f, VK_TRUE, UINT64_MAX);
            if (r != VK_SUCCESS) return r;
        } else if (busy) tl1_nap();  // (its fence is signalled: the waiter is about to return)
        else if (*f) return vkResetFences(tl1.dev, 1, f);
        else {
            VkFenceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            return vkCreateFence(tl1.dev, &ci, NULL, f);
        }
    }
}

// One submission at a time (all the backend makes), with no fence of its own when it signals the timeline
static VKAPI_ATTR VkResult VKAPI_CALL tl1_submit(VkQueue queue, uint32_t n, const VkSubmitInfo2 *si, VkFence fence) {
    VkSemaphoreSubmitInfo sig[4];
    uint32_t nsig = 0;
    uint64_t value = 0;
    if (n != 1 || si->signalSemaphoreInfoCount > 4) return VK_ERROR_UNKNOWN;
    for (uint32_t i = 0; i < si->signalSemaphoreInfoCount; i++) {
        if (si->pSignalSemaphoreInfos[i].semaphore == tl1.sem) value = si->pSignalSemaphoreInfos[i].value;
        else sig[nsig++] = si->pSignalSemaphoreInfos[i];
    }
    if (!value) return tl1.submit(queue, n, si, fence);
    if (fence) return VK_ERROR_UNKNOWN;
    unsigned at;
    VkResult r = tl1_fence(&at);
    if (r != VK_SUCCESS) return r;
    VkSubmitInfo2 s = *si;
    s.signalSemaphoreInfoCount = nsig, s.pSignalSemaphoreInfos = sig;
    r = tl1.submit(queue, 1, &s, tl1.slot[at].fence);
    if (r != VK_SUCCESS) return r;
    pthread_mutex_lock(&tl1.mu);
    tl1.slot[at].value = value;
    tl1.count++;
    pthread_mutex_unlock(&tl1.mu);
    return r;
}

// After the other stand-ins (vkQueueSubmit2 may be vk_sync1.h's)
static void tl1_install(VkDevice dev) {
    tl1.dev = dev, tl1.create = vkCreateSemaphore, tl1.submit = vkQueueSubmit2;
    vkCreateSemaphore = tl1_create;
    vkQueueSubmit2 = tl1_submit;
    vkWaitSemaphores = tl1_wait;
    vkGetSemaphoreCounterValue = tl1_value;
}
