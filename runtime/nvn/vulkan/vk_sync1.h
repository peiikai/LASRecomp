// Drivers without synchronization2 (Android, below Vulkan 1.3): the backend's barriers, submissions and timestamps
// through Vulkan 1.0's functions. device.c compat_aliases puts these in the place of vkCmdPipelineBarrier2,
// vkQueueSubmit2 and vkCmdWriteTimestamp2. tools/test_vk_sync1.c checks them without a GPU.
// From mamcjr's LASRecompAndroid (MIT).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The stage and access bits below 32 are 1.0's own. The ones above split a 1.0 bit up: that bit stands for them.
// No stage (NONE) is 1.0's top of the pipe as a source, the bottom as a destination.
static inline VkPipelineStageFlags sync1_stages(VkPipelineStageFlags2 s, bool src) {
    VkPipelineStageFlags r = (VkPipelineStageFlags)(s & 0xFFFFFFFFull);
    if (s & (VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT |
             VK_PIPELINE_STAGE_2_CLEAR_BIT)) r |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (s & (VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT)) r |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT) r |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;  // (no other kind here)
    return r ? r : src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
}

static inline VkAccessFlags sync1_access(VkAccessFlags2 a) {
    VkAccessFlags r = (VkAccessFlags)(a & 0xFFFFFFFFull);
    if (a & (VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT)) r |= VK_ACCESS_SHADER_READ_BIT;
    if (a & VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT) r |= VK_ACCESS_SHADER_WRITE_BIT;
    return r;
}

// 1.0 has one pair of stages per call, not per barrier: one call for each, so that none waits for more than it asks.
static VKAPI_ATTR void VKAPI_CALL sync1_barrier(VkCommandBuffer cb, const VkDependencyInfo *d) {
    for (uint32_t i = 0; i < d->memoryBarrierCount; i++) {
        const VkMemoryBarrier2 *m = &d->pMemoryBarriers[i];
        VkMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = sync1_access(m->srcAccessMask),
                             .dstAccessMask = sync1_access(m->dstAccessMask)};
        vkCmdPipelineBarrier(cb, sync1_stages(m->srcStageMask, true), sync1_stages(m->dstStageMask, false), d->dependencyFlags,
                             1, &b, 0, NULL, 0, NULL);
    }
    for (uint32_t i = 0; i < d->bufferMemoryBarrierCount; i++) {
        const VkBufferMemoryBarrier2 *m = &d->pBufferMemoryBarriers[i];
        VkBufferMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = sync1_access(m->srcAccessMask),
                                   .dstAccessMask = sync1_access(m->dstAccessMask), .srcQueueFamilyIndex = m->srcQueueFamilyIndex,
                                   .dstQueueFamilyIndex = m->dstQueueFamilyIndex, .buffer = m->buffer, .offset = m->offset,
                                   .size = m->size};
        vkCmdPipelineBarrier(cb, sync1_stages(m->srcStageMask, true), sync1_stages(m->dstStageMask, false), d->dependencyFlags,
                             0, NULL, 1, &b, 0, NULL);
    }
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *m = &d->pImageMemoryBarriers[i];
        VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = sync1_access(m->srcAccessMask),
                                  .dstAccessMask = sync1_access(m->dstAccessMask), .oldLayout = m->oldLayout,
                                  .newLayout = m->newLayout, .srcQueueFamilyIndex = m->srcQueueFamilyIndex,
                                  .dstQueueFamilyIndex = m->dstQueueFamilyIndex, .image = m->image,
                                  .subresourceRange = m->subresourceRange};
        vkCmdPipelineBarrier(cb, sync1_stages(m->srcStageMask, true), sync1_stages(m->dstStageMask, false), d->dependencyFlags,
                             0, NULL, 0, NULL, 1, &b);
    }
}

static VKAPI_ATTR void VKAPI_CALL sync1_timestamp(VkCommandBuffer cb, VkPipelineStageFlags2 s, VkQueryPool pool, uint32_t q) {
    VkPipelineStageFlags f = !s ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                             : s & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : sync1_stages(s, false);
    vkCmdWriteTimestamp(cb, (VkPipelineStageFlagBits)(f & -f), pool, q);  // (1.0 takes one stage: the earliest)
}

// One submission at a time (all the backend makes). A semaphore's value counts for a timeline one only, as in
// VkSemaphoreSubmitInfo, and a signal has no stage: 1.0 signals once everything is done.
#define SYNC1_MAX 4
static VKAPI_ATTR VkResult VKAPI_CALL sync1_submit(VkQueue queue, uint32_t n, const VkSubmitInfo2 *si, VkFence fence) {
    if (n != 1 || si->commandBufferInfoCount > SYNC1_MAX || si->waitSemaphoreInfoCount > SYNC1_MAX ||
        si->signalSemaphoreInfoCount > SYNC1_MAX) return VK_ERROR_UNKNOWN;
    VkCommandBuffer cbs[SYNC1_MAX];
    VkSemaphore wait[SYNC1_MAX], sig[SYNC1_MAX];
    uint64_t wait_value[SYNC1_MAX], sig_value[SYNC1_MAX];
    VkPipelineStageFlags wait_stage[SYNC1_MAX];
    for (uint32_t i = 0; i < si->commandBufferInfoCount; i++) cbs[i] = si->pCommandBufferInfos[i].commandBuffer;
    for (uint32_t i = 0; i < si->waitSemaphoreInfoCount; i++) {
        const VkSemaphoreSubmitInfo *w = &si->pWaitSemaphoreInfos[i];
        wait[i] = w->semaphore, wait_value[i] = w->value, wait_stage[i] = sync1_stages(w->stageMask, false);
    }
    bool timeline = false;  // (a binary semaphore's value is 0; without a timeline one the driver may not know the structure)
    for (uint32_t i = 0; i < si->signalSemaphoreInfoCount; i++) {
        sig[i] = si->pSignalSemaphoreInfos[i].semaphore, sig_value[i] = si->pSignalSemaphoreInfos[i].value;
        timeline |= sig_value[i] != 0;
    }
    for (uint32_t i = 0; i < si->waitSemaphoreInfoCount; i++) timeline |= wait_value[i] != 0;
    VkTimelineSemaphoreSubmitInfo tl = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                        .waitSemaphoreValueCount = si->waitSemaphoreInfoCount, .pWaitSemaphoreValues = wait_value,
                                        .signalSemaphoreValueCount = si->signalSemaphoreInfoCount, .pSignalSemaphoreValues = sig_value};
    VkSubmitInfo s = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = timeline ? &tl : NULL, .waitSemaphoreCount = si->waitSemaphoreInfoCount,
                      .pWaitSemaphores = wait, .pWaitDstStageMask = wait_stage, .commandBufferCount = si->commandBufferInfoCount,
                      .pCommandBuffers = cbs, .signalSemaphoreCount = si->signalSemaphoreInfoCount, .pSignalSemaphores = sig};
    return vkQueueSubmit(queue, 1, &s, fence);
}
