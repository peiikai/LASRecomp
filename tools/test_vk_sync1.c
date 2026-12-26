// The Vulkan 1.0 stand-ins for synchronization2 (runtime/nvn/vulkan/vk_sync1.h): what reaches the driver, without a GPU.
// clang -std=gnu11 -O1 tools/test_vk_sync1.c -o build/test-vk-sync1 && build/test-vk-sync1   (needs the Vulkan headers)
#define VK_NO_PROTOTYPES
#include <stdbool.h>
#include <stdio.h>
#include <vulkan/vulkan_core.h>

static struct {
    int barriers, stamps, submits;
    struct { VkPipelineStageFlags src, dst; VkDependencyFlags flags; uint32_t nm, nb, ni; VkMemoryBarrier m; VkBufferMemoryBarrier b; VkImageMemoryBarrier i; } bar[4];
    VkPipelineStageFlagBits stamp;
    uint32_t query;
    VkSubmitInfo si;
    VkTimelineSemaphoreSubmitInfo tl;
    VkCommandBuffer cbs[2];
    VkSemaphore wait, sig[2];
    VkPipelineStageFlags wait_stage;
    uint64_t sig_value[2];
    VkFence fence;
} got;

static void vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags flags,
                                 uint32_t nm, const VkMemoryBarrier *m, uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                                 const VkImageMemoryBarrier *i) {
    (void)cb;
    int k = got.barriers++ & 3;
    got.bar[k].src = src, got.bar[k].dst = dst, got.bar[k].flags = flags;
    got.bar[k].nm = nm, got.bar[k].nb = nb, got.bar[k].ni = ni;
    if (nm) got.bar[k].m = *m;
    if (nb) got.bar[k].b = *b;
    if (ni) got.bar[k].i = *i;
}
static void vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits s, VkQueryPool pool, uint32_t q) {
    (void)cb, (void)pool;
    got.stamps++, got.stamp = s, got.query = q;
}
static VkResult vkQueueSubmit(VkQueue queue, uint32_t n, const VkSubmitInfo *s, VkFence fence) {
    (void)queue, (void)n;
    got.submits++, got.si = *s, got.tl = s->pNext ? *(const VkTimelineSemaphoreSubmitInfo *)s->pNext : (VkTimelineSemaphoreSubmitInfo){0}, got.fence = fence;
    for (uint32_t i = 0; i < s->commandBufferCount && i < 2; i++) got.cbs[i] = s->pCommandBuffers[i];
    if (s->waitSemaphoreCount) got.wait = s->pWaitSemaphores[0], got.wait_stage = s->pWaitDstStageMask[0];
    for (uint32_t i = 0; i < s->signalSemaphoreCount && i < 2; i++)
        got.sig[i] = s->pSignalSemaphores[i], got.sig_value[i] = s->pNext ? got.tl.pSignalSemaphoreValues[i] : 0;
    return VK_SUCCESS;
}
#include "../runtime/nvn/vulkan/vk_sync1.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

int main(void) {
    // stages: 1.0's as they are, the split-up ones as the bit they came from, none as the end of the pipe that waits for nothing
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, true) == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, true) == VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_HOST_BIT, true) == (VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT));
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, false) == VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT, false) == VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_NONE, true) == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    CHECK(sync1_stages(VK_PIPELINE_STAGE_2_NONE, false) == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(sync1_access(VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT) == (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT));
    CHECK(sync1_access(VK_ACCESS_2_SHADER_SAMPLED_READ_BIT) == VK_ACCESS_SHADER_READ_BIT);
    CHECK(sync1_access(VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT) == (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));

    // two memory barriers with stages of their own (exec.c's split pass barrier): one call each, stages not mixed
    VkMemoryBarrier2 mb[2] = {
        {.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT},
        {.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT}};
    VkBufferMemoryBarrier2 bb = {.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
                                 .srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT, .dstAccessMask = VK_ACCESS_2_INDEX_READ_BIT,
                                 .srcQueueFamilyIndex = 1, .dstQueueFamilyIndex = 2, .buffer = (VkBuffer)(uintptr_t)7, .offset = 64, .size = 128};
    VkImageMemoryBarrier2 ib = {.srcStageMask = VK_PIPELINE_STAGE_2_NONE, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = (VkImage)(uintptr_t)9,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 3, 4}};
    VkDependencyInfo di = {.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT, .memoryBarrierCount = 2, .pMemoryBarriers = mb,
                           .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &bb, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    sync1_barrier(VK_NULL_HANDLE, &di);
    CHECK(got.barriers == 4);
    CHECK(got.bar[0].nm == 1 && !got.bar[0].nb && !got.bar[0].ni && got.bar[0].flags == VK_DEPENDENCY_BY_REGION_BIT);
    CHECK(got.bar[0].src == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT && got.bar[0].dst == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    CHECK(got.bar[0].m.sType == VK_STRUCTURE_TYPE_MEMORY_BARRIER && got.bar[0].m.srcAccessMask == VK_ACCESS_MEMORY_WRITE_BIT &&
          got.bar[0].m.dstAccessMask == VK_ACCESS_MEMORY_READ_BIT);
    CHECK(got.bar[1].src == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT && got.bar[1].dst == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    CHECK(got.bar[2].nb == 1 && !got.bar[2].nm && got.bar[2].b.buffer == bb.buffer && got.bar[2].b.offset == 64 && got.bar[2].b.size == 128);
    CHECK(got.bar[2].b.srcQueueFamilyIndex == 1 && got.bar[2].b.dstQueueFamilyIndex == 2 && got.bar[2].src == VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(got.bar[3].ni == 1 && got.bar[3].src == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT && !got.bar[3].i.srcAccessMask);
    CHECK(got.bar[3].i.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && got.bar[3].i.newLayout == VK_IMAGE_LAYOUT_GENERAL && got.bar[3].i.image == ib.image);
    CHECK(got.bar[3].i.subresourceRange.baseMipLevel == 1 && got.bar[3].i.subresourceRange.layerCount == 4);

    // timestamps: one stage, the start for none, the end for all
    sync1_timestamp(VK_NULL_HANDLE, VK_PIPELINE_STAGE_2_NONE, VK_NULL_HANDLE, 3);
    CHECK(got.stamps == 1 && got.stamp == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT && got.query == 3);
    sync1_timestamp(VK_NULL_HANDLE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_NULL_HANDLE, 4);
    CHECK(got.stamp == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT && got.query == 4);

    // a submission as exec.c makes it: an acquire to wait for, the timeline's value and a present semaphore signalled
    VkCommandBufferSubmitInfo cbs[2] = {{.commandBuffer = (VkCommandBuffer)(uintptr_t)11}, {.commandBuffer = (VkCommandBuffer)(uintptr_t)12}};
    VkSemaphoreSubmitInfo wt = {.semaphore = (VkSemaphore)(uintptr_t)21, .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSemaphoreSubmitInfo sg[2] = {{.semaphore = (VkSemaphore)(uintptr_t)31, .value = 5000000001ull, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
                                   {.semaphore = (VkSemaphore)(uintptr_t)32, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
    VkSubmitInfo2 si = {.commandBufferInfoCount = 2, .pCommandBufferInfos = cbs, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wt,
                        .signalSemaphoreInfoCount = 2, .pSignalSemaphoreInfos = sg};
    CHECK(sync1_submit(VK_NULL_HANDLE, 1, &si, (VkFence)(uintptr_t)41) == VK_SUCCESS && got.submits == 1 && got.fence == (VkFence)(uintptr_t)41);
    CHECK(got.si.commandBufferCount == 2 && got.cbs[0] == cbs[0].commandBuffer && got.cbs[1] == cbs[1].commandBuffer);
    CHECK(got.si.waitSemaphoreCount == 1 && got.wait == wt.semaphore && got.wait_stage == VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    CHECK(got.si.signalSemaphoreCount == 2 && got.sig[0] == sg[0].semaphore && got.sig[1] == sg[1].semaphore);
    CHECK(got.tl.sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO && got.tl.waitSemaphoreValueCount == 1 &&
          got.tl.signalSemaphoreValueCount == 2 && got.sig_value[0] == 5000000001ull);
    sg[0].value = 0;  // (binary semaphores only: no structure of an extension the driver may lack)
    CHECK(sync1_submit(VK_NULL_HANDLE, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && got.submits == 2 && !got.si.pNext);
    si.commandBufferInfoCount = SYNC1_MAX + 1;  // (more than it can carry: refused, not cut short)
    CHECK(sync1_submit(VK_NULL_HANDLE, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS && got.submits == 2);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
