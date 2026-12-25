// The render passes and framebuffers made without dynamic rendering (runtime/nvn/vulkan/vk_render_pass.h): what reaches
// the driver, without a GPU.
// clang -std=gnu11 -O1 -pthread tools/test_vk_render_pass.c -o build/test-vk-render-pass && build/test-vk-render-pass   (needs the Vulkan headers)
#define VK_NO_PROTOTYPES
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan_core.h>

#define FATAL(...) (printf(__VA_ARGS__), exit(2))
#define H(type, n) ((type)(uintptr_t)(n))

static struct {
    int rps, fbs, fbs_gone, begins, ends, images_gone, views_gone;
    uint32_t natt, ncolor;
    VkAttachmentDescription att[9];
    VkAttachmentReference ref[8], ds;
    uint32_t ndep;
    VkFramebufferCreateInfo fb;
    VkImageView fbv[9];
    VkRenderPassBeginInfo bi;
    VkClearValue clear[9];
    VkSubpassContents contents;
    VkRenderPass pipe_rp, inherit_rp;
    const void *pipe_next, *inherit_next;
    int pipes;
    VkResult pipe_result;
} got;
static uint64_t next_handle = 0x1000;

static VkResult mock_create_image(VkDevice d, const VkImageCreateInfo *ci, const VkAllocationCallbacks *a, VkImage *o) {
    (void)d, (void)ci, (void)a;
    *o = H(VkImage, next_handle += 16);
    return VK_SUCCESS;
}
static void mock_destroy_image(VkDevice d, VkImage i, const VkAllocationCallbacks *a) { (void)d, (void)i, (void)a; got.images_gone++; }
static VkResult mock_create_view(VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *a, VkImageView *o) {
    (void)d, (void)ci, (void)a;
    *o = H(VkImageView, next_handle += 16);
    return VK_SUCCESS;
}
static void mock_destroy_view(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)v, (void)a; got.views_gone++; }
static VkResult mock_pipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *ci,
                               const VkAllocationCallbacks *a, VkPipeline *o) {
    (void)d, (void)c, (void)n, (void)a;
    got.pipe_rp = ci->renderPass, got.pipe_next = ci->pNext;
    *o = H(VkPipeline, ++got.pipes);
    return got.pipe_result;
}
static VkResult mock_begin_cmd(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi) {
    (void)cb;
    if (bi->pInheritanceInfo) got.inherit_rp = bi->pInheritanceInfo->renderPass, got.inherit_next = bi->pInheritanceInfo->pNext;
    return VK_SUCCESS;
}
static VkResult vkCreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *a, VkRenderPass *o) {
    (void)d, (void)a;
    got.natt = ci->attachmentCount, got.ncolor = ci->pSubpasses[0].colorAttachmentCount, got.ndep = ci->dependencyCount;
    for (uint32_t i = 0; i < got.natt; i++) got.att[i] = ci->pAttachments[i];
    for (uint32_t i = 0; i < got.ncolor; i++) got.ref[i] = ci->pSubpasses[0].pColorAttachments[i];
    got.ds = *ci->pSubpasses[0].pDepthStencilAttachment;
    *o = H(VkRenderPass, 0x100 + ++got.rps);
    return VK_SUCCESS;
}
static VkResult vkCreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo *ci, const VkAllocationCallbacks *a, VkFramebuffer *o) {
    (void)d, (void)a;
    got.fb = *ci;
    for (uint32_t i = 0; i < ci->attachmentCount; i++) got.fbv[i] = ci->pAttachments[i];
    *o = H(VkFramebuffer, 0x200 + ++got.fbs);
    return VK_SUCCESS;
}
static void vkDestroyFramebuffer(VkDevice d, VkFramebuffer f, const VkAllocationCallbacks *a) { (void)d, (void)f, (void)a; got.fbs_gone++; }
static void vkCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, VkSubpassContents c) {
    (void)cb;
    got.begins++, got.bi = *bi, got.contents = c;
    for (uint32_t i = 0; i < bi->clearValueCount; i++) got.clear[i] = bi->pClearValues[i];
}
static void vkCmdEndRenderPass(VkCommandBuffer cb) { (void)cb; got.ends++; }
static PFN_vkCreateImage vkCreateImage = mock_create_image;
static PFN_vkDestroyImage vkDestroyImage = mock_destroy_image;
static PFN_vkCreateImageView vkCreateImageView = mock_create_view;
static PFN_vkDestroyImageView vkDestroyImageView = mock_destroy_view;
static PFN_vkCreateGraphicsPipelines vkCreateGraphicsPipelines = mock_pipelines;
static PFN_vkBeginCommandBuffer vkBeginCommandBuffer = mock_begin_cmd;
static PFN_vkCmdBeginRendering vkCmdBeginRendering;
static PFN_vkCmdEndRendering vkCmdEndRendering;
#include "../runtime/nvn/vulkan/vk_render_pass.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static VkImage image(VkFormat f, uint32_t w, uint32_t h, int samples) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .format = f, .extent = {w, h, 1}, .samples = (VkSampleCountFlagBits)samples};
    VkImage i;
    vkCreateImage(NULL, &ci, NULL, &i);
    return i;
}
static VkImageView view(VkImage i, VkFormat f, uint32_t level) {
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = i, .format = f, .subresourceRange = {.baseMipLevel = level}};
    VkImageView v;
    vkCreateImageView(NULL, &ci, NULL, &v);
    return v;
}
static VkRenderingAttachmentInfo att(VkImageView v, VkAttachmentLoadOp l, VkAttachmentStoreOp s) {
    return (VkRenderingAttachmentInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                       .loadOp = l, .storeOp = s};
}
enum { LOAD = VK_ATTACHMENT_LOAD_OP_LOAD, CLEAR = VK_ATTACHMENT_LOAD_OP_CLEAR, STORE = VK_ATTACHMENT_STORE_OP_STORE, DROP = VK_ATTACHMENT_STORE_OP_DONT_CARE };

int main(void) {
    const VkFormat RGBA = VK_FORMAT_R8G8B8A8_UNORM, R8 = VK_FORMAT_R8_UNORM, D24S8 = VK_FORMAT_D24_UNORM_S8_UINT;
    rp1_install(NULL);
    CHECK(vkCreateImage == rp1_create_image && vkCmdBeginRendering == rp1_begin && vkCmdEndRendering == rp1_end);
    VkImage ci = image(RGBA, 1280, 720, 1), di = image(D24S8, 1280, 720, 1);
    VkImageView cv = view(ci, RGBA, 0), dv = view(di, D24S8, 0), cv2 = view(ci, RGBA, 2);

    // a colour and a depth / stencil: formats, operations, layouts, clears, the framebuffer's size
    VkRenderingAttachmentInfo c[3] = {att(cv, CLEAR, STORE)}, d = att(dv, CLEAR, STORE), s = att(dv, LOAD, DROP);
    c[0].clearValue.color.float32[3] = 0.5f;
    d.clearValue.depthStencil.depth = 0.25f, s.clearValue.depthStencil.stencil = 7;
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {640, 360}}, .layerCount = 1, .colorAttachmentCount = 1,
                          .pColorAttachments = c, .pDepthAttachment = &d, .pStencilAttachment = &s};
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.rps == 1 && got.fbs == 1 && got.begins == 1 && got.natt == 2 && got.ncolor == 1 && got.ndep == 0);
    CHECK(got.att[0].format == RGBA && got.att[0].loadOp == CLEAR && got.att[0].storeOp == STORE);
    CHECK(got.att[0].initialLayout == VK_IMAGE_LAYOUT_GENERAL && got.att[0].finalLayout == VK_IMAGE_LAYOUT_GENERAL);
    CHECK(got.att[1].format == D24S8 && got.att[1].loadOp == CLEAR && got.att[1].storeOp == STORE);
    CHECK(got.att[1].stencilLoadOp == LOAD && got.att[1].stencilStoreOp == DROP);
    CHECK(got.ref[0].attachment == 0 && got.ds.attachment == 1);
    CHECK(got.fb.width == 1280 && got.fb.height == 720 && got.fb.layers == 1 && got.fbv[0] == cv && got.fbv[1] == dv);
    CHECK(got.bi.renderArea.extent.width == 640 && got.contents == VK_SUBPASS_CONTENTS_INLINE && got.bi.clearValueCount == 2);
    CHECK(got.clear[0].color.float32[3] == 0.5f && got.clear[1].depthStencil.depth == 0.25f && got.clear[1].depthStencil.stencil == 7);
    vkCmdEndRendering(NULL);
    CHECK(got.ends == 1);
    // the same again, then another area: nothing new
    vkCmdBeginRendering(NULL, &ri);
    ri.renderArea.extent.width = 700;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.rps == 1 && got.fbs == 1 && got.begins == 3 && got.bi.renderArea.extent.width == 700);
    // other operations: another pass, and its framebuffer
    c[0].loadOp = LOAD;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.rps == 2 && got.fbs == 2 && got.att[0].loadOp == LOAD);

    // depth alone keeps the stencil, and stencil alone the depth
    ri.pStencilAttachment = NULL;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.att[1].loadOp == CLEAR && got.att[1].stencilLoadOp == LOAD && got.att[1].stencilStoreOp == STORE);
    ri.pDepthAttachment = NULL, ri.pStencilAttachment = &s, s.loadOp = CLEAR;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.att[1].loadOp == LOAD && got.att[1].storeOp == STORE && got.att[1].stencilLoadOp == CLEAR && got.clear[1].depthStencil.stencil == 7);
    ri.pStencilAttachment = NULL;

    // a mip level: its size; an empty slot in the middle: unused
    VkImage small = image(R8, 320, 180, 1);
    VkImageView sv = view(small, R8, 0);
    c[0] = att(cv2, LOAD, STORE), c[1] = att(VK_NULL_HANDLE, LOAD, STORE), c[2] = att(sv, LOAD, STORE);
    ri.colorAttachmentCount = 3;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.fb.width == 320 && got.fb.height == 180 && got.natt == 2 && got.ncolor == 3 && got.fb.attachmentCount == 2);
    CHECK(got.ref[0].attachment == 0 && got.ref[1].attachment == VK_ATTACHMENT_UNUSED && got.ref[2].attachment == 1);
    CHECK(got.ds.attachment == VK_ATTACHMENT_UNUSED && got.att[1].format == R8);

    // samples come from the image
    VkImage ms = image(RGBA, 64, 64, 4);
    c[0] = att(view(ms, RGBA, 0), LOAD, STORE), ri.colorAttachmentCount = 1;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.att[0].samples == VK_SAMPLE_COUNT_4_BIT);

    // an image that wasn't made here (the swapchain's): the area's size; its layout; secondary command buffers
    VkImageView wv = view(H(VkImage, 0x77), VK_FORMAT_B8G8R8A8_UNORM, 0);
    c[0] = att(wv, CLEAR, STORE), c[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ri.renderArea = (VkRect2D){{8, 4}, {1000, 500}}, ri.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.fb.width == 1008 && got.fb.height == 504 && got.att[0].samples == VK_SAMPLE_COUNT_1_BIT);
    CHECK(got.att[0].finalLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && got.contents == VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
    ri.flags = 0;
    // no attachments at all
    ri.colorAttachmentCount = 0, ri.renderArea = (VkRect2D){{0, 0}, {16, 16}};
    vkCmdBeginRendering(NULL, &ri);
    CHECK(got.natt == 0 && got.fb.attachmentCount == 0 && got.fb.width == 16 && got.bi.clearValueCount == 0);

    // pipelines: a pass with the same formats and samples, made once; the structure taken out when it comes first
    VkFormat cf[2] = {RGBA, VK_FORMAT_UNDEFINED};
    VkPipelineRenderingCreateInfo pr = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 2,
                                        .pColorAttachmentFormats = cf, .depthAttachmentFormat = D24S8, .stencilAttachmentFormat = D24S8};
    VkPipelineMultisampleStateCreateInfo pm = {.rasterizationSamples = VK_SAMPLE_COUNT_2_BIT};
    VkGraphicsPipelineCreateInfo pi[2] = {{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &pr, .pMultisampleState = &pm}};
    VkPipeline p[2];
    int n = got.rps;
    CHECK(vkCreateGraphicsPipelines(NULL, VK_NULL_HANDLE, 1, pi, NULL, p) == VK_SUCCESS);
    CHECK(got.rps == n + 1 && got.pipe_rp && !got.pipe_next && got.natt == 2 && got.ncolor == 2 && got.ref[1].attachment == VK_ATTACHMENT_UNUSED);
    CHECK(got.att[0].samples == VK_SAMPLE_COUNT_2_BIT && got.att[1].format == D24S8);
    VkRenderPass first = got.pipe_rp;
    VkPipelineCreationFeedbackCreateInfo fb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, .pNext = &pr};
    pi[1] = pi[0], pi[1].pNext = &fb;
    CHECK(vkCreateGraphicsPipelines(NULL, VK_NULL_HANDLE, 2, pi, NULL, p) == VK_SUCCESS && got.pipes == 3 && p[0] != p[1]);
    CHECK(got.rps == n + 1 && got.pipe_rp == first && got.pipe_next == &fb);  // (behind the feedback: found)
    pi[0].pNext = NULL, pi[0].renderPass = H(VkRenderPass, 0x55);  // (ImGui's own)
    vkCreateGraphicsPipelines(NULL, VK_NULL_HANDLE, 1, pi, NULL, p);
    CHECK(got.pipe_rp == H(VkRenderPass, 0x55));
    got.pipe_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(vkCreateGraphicsPipelines(NULL, VK_NULL_HANDLE, 1, pi, NULL, p) == VK_ERROR_OUT_OF_DEVICE_MEMORY);

    // a secondary command buffer inherits one too
    VkCommandBufferInheritanceRenderingInfo ir = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO, .colorAttachmentCount = 1,
                                                  .pColorAttachmentFormats = cf, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkCommandBufferInheritanceInfo ii = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .pNext = &ir};
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .pInheritanceInfo = &ii};
    vkBeginCommandBuffer(NULL, &bi);
    CHECK(got.inherit_rp == rp1_compatible(1, cf, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT) && !got.inherit_next);

    // a view takes its framebuffers with it, and only those
    int live = rp1.nfbs, gone = got.fbs_gone;
    uint32_t with_dv = rp1_find(&rp1.views, (uint64_t)(uintptr_t)dv)->fbs;
    CHECK(with_dv == 4 && rp1_find(&rp1.views, (uint64_t)(uintptr_t)cv)->fbs == 4);
    vkDestroyImageView(NULL, dv, NULL);
    CHECK(got.fbs_gone == gone + 4 && rp1.nfbs == live - 4 && got.views_gone == 1);
    CHECK(rp1_find(&rp1.views, (uint64_t)(uintptr_t)cv)->fbs == 0 && !rp1_find(&rp1.views, (uint64_t)(uintptr_t)dv));
    vkDestroyImageView(NULL, cv, NULL);
    CHECK(got.fbs_gone == gone + 4);
    vkDestroyImage(NULL, di, NULL);
    CHECK(got.images_gone == 1 && !rp1_find(&rp1.images, (uint64_t)(uintptr_t)di));

    // the handle table against a plain list: many added and dropped, all found
    enum { N = 5000 };
    static uint64_t h[N];
    static bool in[N];
    Rp1Table t = {0};
    srand(1);
    for (int i = 0; i < N; i++) h[i] = (uint64_t)(i + 1) * 64 + 0x7000000000ull;
    for (int k = 0; k < 60000; k++) {
        int i = rand() % N;
        if (in[i]) rp1_drop(&t, h[i]);
        else rp1_put(&t, &(Rp1Info){.handle = h[i], .w = (uint32_t)i});
        in[i] = !in[i];
    }
    uint32_t count = 0;
    bool ok = true;
    for (int i = 0; i < N; i++) {
        const Rp1Info *e = rp1_find(&t, h[i]);
        if (in[i] ? !e || e->w != (uint32_t)i : e != NULL) ok = false;
        count += in[i];
    }
    CHECK(ok && t.n == count);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
