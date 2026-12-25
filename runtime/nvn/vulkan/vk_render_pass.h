// Drivers without dynamic rendering (Android, below Vulkan 1.3): the backend's passes through Vulkan 1.0's render passes
// and framebuffers. device.c compat_aliases puts these in the place of the functions the backend calls (rp1_install), so
// the passes and pipelines are written once, for dynamic rendering:
// - vkCmdBeginRendering begins a render pass made from the attachments' formats, samples, load / store operations and
//   layouts, with a framebuffer of their views. Both are kept: a pass's are made the first time only.
// - a pipeline gets a render pass compatible with the formats in its VkPipelineRenderingCreateInfo, and so does a
//   secondary command buffer with the ones it inherits.
// - a VkRenderingInfo has neither formats, samples nor sizes, so images and views are noted as they are made. A view's
//   framebuffers go with it: the backend destroys a view once the GPU is past the work that uses it.
// tools/test_vk_render_pass.c checks them without a GPU. From mamcjr's LASRecompAndroid (MIT).
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RP1_VIEWS 9  // 8 colours, then the depth / stencil one

// ---- what is known of an image or a view, by handle (open addressing, no gaps in a probe)
typedef struct {
    uint64_t handle;  // 0: free
    VkFormat format;
    VkSampleCountFlagBits samples;
    uint32_t w, h;    // (a view's: its level's; 0: not known, a swapchain image)
    uint32_t fbs;     // framebuffers with this view
} Rp1Info;
typedef struct { Rp1Info *e; uint32_t n, cap; } Rp1Table;  // (cap: a power of two)

static uint32_t rp1_home(const Rp1Table *t, uint64_t handle) {
    return (uint32_t)((handle * 0x9E3779B97F4A7C15ull) >> 32) & (t->cap - 1);
}
static Rp1Info *rp1_find(const Rp1Table *t, uint64_t handle) {
    if (!t->cap || !handle) return NULL;
    for (uint32_t s = rp1_home(t, handle); t->e[s].handle; s = (s + 1) & (t->cap - 1))
        if (t->e[s].handle == handle) return &t->e[s];
    return NULL;
}
static void rp1_put(Rp1Table *t, const Rp1Info *i) {
    Rp1Info *old = rp1_find(t, i->handle);
    if (old) { *old = *i; return; }
    if ((t->n + 1) * 4 > t->cap * 3) {
        Rp1Table b = {.cap = t->cap ? t->cap * 2 : 1024};
        b.e = calloc(b.cap, sizeof *b.e);
        if (!b.e) FATAL("[vk] render passes: out of memory\n");
        for (uint32_t s = 0; s < t->cap; s++) if (t->e[s].handle) rp1_put(&b, &t->e[s]);
        free(t->e);
        *t = b;
    }
    uint32_t s = rp1_home(t, i->handle);
    while (t->e[s].handle) s = (s + 1) & (t->cap - 1);
    t->e[s] = *i;
    t->n++;
}
static void rp1_drop(Rp1Table *t, uint64_t handle) {
    Rp1Info *i = rp1_find(t, handle);
    if (!i) return;
    uint32_t hole = (uint32_t)(i - t->e), mask = t->cap - 1;
    for (uint32_t s = (hole + 1) & mask; t->e[s].handle; s = (s + 1) & mask)  // (the ones after it that may move up)
        if (((s - rp1_home(t, t->e[s].handle)) & mask) >= ((s - hole) & mask)) t->e[hole] = t->e[s], hole = s;
    memset(&t->e[hole], 0, sizeof t->e[hole]);
    t->n--;
}

// ---- state (the recorder thread begins passes, others make pipelines and views)
typedef struct {  // (compared as bytes: zeroed first)
    uint32_t ncolor;
    VkFormat format[RP1_VIEWS];  // (VK_FORMAT_UNDEFINED: nothing there)
    VkSampleCountFlagBits samples;
    VkAttachmentLoadOp load[RP1_VIEWS], sload;
    VkAttachmentStoreOp store[RP1_VIEWS], sstore;
    VkImageLayout layout[RP1_VIEWS];
} Rp1Key;
typedef struct { VkRenderPass rp; uint32_t n, w, h; VkImageView v[RP1_VIEWS]; } Rp1FbKey;  // (as above)

static struct {
    pthread_mutex_t lock;
    VkDevice dev;
    Rp1Table images, views;
    struct { Rp1Key k; VkRenderPass rp; } *rps;
    struct { Rp1FbKey k; VkFramebuffer fb; } *fbs;
    int nrps, cap_rps, nfbs, cap_fbs;
    PFN_vkCreateImage create_image;  // the driver's
    PFN_vkDestroyImage destroy_image;
    PFN_vkCreateImageView create_view;
    PFN_vkDestroyImageView destroy_view;
    PFN_vkCreateGraphicsPipelines create_pipelines;
    PFN_vkBeginCommandBuffer begin_cmd;
} rp1 = {.lock = PTHREAD_MUTEX_INITIALIZER};

#define RP1_GROW(a, n, cap) do { \
    if ((n) == (cap)) { \
        (cap) = (cap) ? (cap) * 2 : 64; \
        (a) = realloc((a), (size_t)(cap) * sizeof *(a)); \
        if (!(a)) FATAL("[vk] render passes: out of memory\n"); \
    } } while (0)

// ---- render passes (lock held)
static VkRenderPass rp1_pass(const Rp1Key *k) {
    for (int i = 0; i < rp1.nrps; i++) if (!memcmp(&rp1.rps[i].k, k, sizeof *k)) return rp1.rps[i].rp;
    VkAttachmentDescription a[RP1_VIEWS];
    VkAttachmentReference ref[RP1_VIEWS];
    uint32_t n = 0;
    for (uint32_t i = 0; i < RP1_VIEWS; i++) {
        ref[i] = (VkAttachmentReference){VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL};
        if (k->format[i] == VK_FORMAT_UNDEFINED) continue;
        bool ds = i == RP1_VIEWS - 1;
        a[n] = (VkAttachmentDescription){.format = k->format[i], .samples = k->samples, .loadOp = k->load[i], .storeOp = k->store[i],
                                         .stencilLoadOp = ds ? k->sload : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                         .stencilStoreOp = ds ? k->sstore : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                         .initialLayout = k->layout[i], .finalLayout = k->layout[i]};
        ref[i] = (VkAttachmentReference){n++, k->layout[i]};
    }
    // (no dependencies: the backend's barriers are all between passes)
    VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = k->ncolor,
                               .pColorAttachments = ref, .pDepthStencilAttachment = &ref[RP1_VIEWS - 1]};
    VkRenderPassCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = n, .pAttachments = a,
                                 .subpassCount = 1, .pSubpasses = &sp};
    VkRenderPass rp = VK_NULL_HANDLE;
    VkResult r = vkCreateRenderPass(rp1.dev, &ci, NULL, &rp);
    if (r != VK_SUCCESS) FATAL("[vk] vkCreateRenderPass (%u colours, depth / stencil format %d): %d\n", k->ncolor, k->format[RP1_VIEWS - 1], r);
    RP1_GROW(rp1.rps, rp1.nrps, rp1.cap_rps);
    rp1.rps[rp1.nrps].k = *k;
    rp1.rps[rp1.nrps++].rp = rp;
    return rp;
}

// Every attachment loaded and stored, in the general layout. Compatibility is only about formats and samples, so the
// pipelines' passes are these; a depth or stencil aspect a pass leaves out keeps its contents the same way.
static void rp1_key(Rp1Key *k, uint32_t ncolor) {
    memset(k, 0, sizeof *k);
    if (ncolor > RP1_VIEWS - 1) FATAL("[vk] render passes: %u colour attachments\n", ncolor);
    k->ncolor = ncolor;
    k->samples = VK_SAMPLE_COUNT_1_BIT;
}
static void rp1_attach(Rp1Key *k, uint32_t i, VkFormat f) {
    k->format[i] = f;
    if (f == VK_FORMAT_UNDEFINED) return;
    k->load[i] = VK_ATTACHMENT_LOAD_OP_LOAD, k->store[i] = VK_ATTACHMENT_STORE_OP_STORE, k->layout[i] = VK_IMAGE_LAYOUT_GENERAL;
    if (i == RP1_VIEWS - 1) k->sload = VK_ATTACHMENT_LOAD_OP_LOAD, k->sstore = VK_ATTACHMENT_STORE_OP_STORE;
}

static VkRenderPass rp1_compatible(uint32_t ncolor, const VkFormat *color, VkFormat depth, VkFormat stencil, VkSampleCountFlagBits samples) {
    Rp1Key k;
    rp1_key(&k, ncolor);
    for (uint32_t i = 0; i < ncolor; i++) rp1_attach(&k, i, color[i]);
    rp1_attach(&k, RP1_VIEWS - 1, depth != VK_FORMAT_UNDEFINED ? depth : stencil);
    if (samples) k.samples = samples;
    pthread_mutex_lock(&rp1.lock);
    VkRenderPass rp = rp1_pass(&k);
    pthread_mutex_unlock(&rp1.lock);
    return rp;
}

// ---- framebuffers (lock held)
static VkFramebuffer rp1_framebuffer(const Rp1FbKey *k) {
    for (int i = 0; i < rp1.nfbs; i++) if (!memcmp(&rp1.fbs[i].k, k, sizeof *k)) return rp1.fbs[i].fb;
    VkFramebufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = k->rp, .attachmentCount = k->n,
                                  .pAttachments = k->v, .width = k->w, .height = k->h, .layers = 1};
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkResult r = vkCreateFramebuffer(rp1.dev, &ci, NULL, &fb);
    if (r != VK_SUCCESS) FATAL("[vk] vkCreateFramebuffer (%ux%u, %u views): %d\n", k->w, k->h, k->n, r);
    RP1_GROW(rp1.fbs, rp1.nfbs, rp1.cap_fbs);
    rp1.fbs[rp1.nfbs].k = *k;
    rp1.fbs[rp1.nfbs++].fb = fb;
    for (uint32_t i = 0; i < k->n; i++) {
        Rp1Info *v = rp1_find(&rp1.views, (uint64_t)(uintptr_t)k->v[i]);
        if (v) v->fbs++;
    }
    return fb;
}

static void rp1_forget_view(VkImageView view) {
    Rp1Info *v = rp1_find(&rp1.views, (uint64_t)(uintptr_t)view);
    if (!v) return;
    for (int i = 0; v->fbs && i < rp1.nfbs;) {
        const Rp1FbKey *k = &rp1.fbs[i].k;
        bool has = false;
        for (uint32_t j = 0; j < k->n && !has; j++) has = k->v[j] == view;
        if (!has) { i++; continue; }
        for (uint32_t j = 0; j < k->n; j++) {
            Rp1Info *o = rp1_find(&rp1.views, (uint64_t)(uintptr_t)k->v[j]);
            if (o && o->fbs) o->fbs--;
        }
        vkDestroyFramebuffer(rp1.dev, rp1.fbs[i].fb, NULL);
        rp1.fbs[i] = rp1.fbs[--rp1.nfbs];
    }
    rp1_drop(&rp1.views, (uint64_t)(uintptr_t)view);
}

// ---- in the place of the driver's
static VKAPI_ATTR VkResult VKAPI_CALL rp1_create_image(VkDevice dev, const VkImageCreateInfo *ci, const VkAllocationCallbacks *ac, VkImage *out) {
    VkResult r = rp1.create_image(dev, ci, ac, out);
    if (r != VK_SUCCESS) return r;
    Rp1Info i = {.handle = (uint64_t)(uintptr_t)*out, .format = ci->format, .samples = ci->samples, .w = ci->extent.width, .h = ci->extent.height};
    pthread_mutex_lock(&rp1.lock);
    rp1_put(&rp1.images, &i);
    pthread_mutex_unlock(&rp1.lock);
    return r;
}
static VKAPI_ATTR void VKAPI_CALL rp1_destroy_image(VkDevice dev, VkImage image, const VkAllocationCallbacks *ac) {
    pthread_mutex_lock(&rp1.lock);  // (forgotten first: the driver may give the handle out again right away)
    rp1_drop(&rp1.images, (uint64_t)(uintptr_t)image);
    pthread_mutex_unlock(&rp1.lock);
    rp1.destroy_image(dev, image, ac);
}
static VKAPI_ATTR VkResult VKAPI_CALL rp1_create_view(VkDevice dev, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *ac, VkImageView *out) {
    VkResult r = rp1.create_view(dev, ci, ac, out);
    if (r != VK_SUCCESS) return r;
    Rp1Info v = {.handle = (uint64_t)(uintptr_t)*out, .format = ci->format, .samples = VK_SAMPLE_COUNT_1_BIT};
    pthread_mutex_lock(&rp1.lock);
    const Rp1Info *i = rp1_find(&rp1.images, (uint64_t)(uintptr_t)ci->image);
    if (i) {
        uint32_t lv = ci->subresourceRange.baseMipLevel;
        v.samples = i->samples;
        v.w = i->w >> lv ? i->w >> lv : 1, v.h = i->h >> lv ? i->h >> lv : 1;
    }
    rp1_put(&rp1.views, &v);
    pthread_mutex_unlock(&rp1.lock);
    return r;
}
static VKAPI_ATTR void VKAPI_CALL rp1_destroy_view(VkDevice dev, VkImageView view, const VkAllocationCallbacks *ac) {
    pthread_mutex_lock(&rp1.lock);
    rp1_forget_view(view);
    pthread_mutex_unlock(&rp1.lock);
    rp1.destroy_view(dev, view, ac);
}

static const void *rp1_chained(const void *next, VkStructureType type) {
    for (const VkBaseInStructure *s = next; s; s = s->pNext) if (s->sType == type) return s;
    return NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL rp1_create_pipelines(VkDevice dev, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *ci,
                                                           const VkAllocationCallbacks *ac, VkPipeline *out) {
    VkResult all = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        VkGraphicsPipelineCreateInfo c = ci[i];
        const VkPipelineRenderingCreateInfo *ri = rp1_chained(c.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        if (ri && !c.renderPass) {
            c.renderPass = rp1_compatible(ri->colorAttachmentCount, ri->pColorAttachmentFormats, ri->depthAttachmentFormat, ri->stencilAttachmentFormat,
                                          c.pMultisampleState ? c.pMultisampleState->rasterizationSamples : VK_SAMPLE_COUNT_1_BIT);
            c.subpass = 0;
            if (c.pNext == ri) c.pNext = ri->pNext;  // (after another structure it stays: drivers skip what they don't know)
        }
        VkResult r = rp1.create_pipelines(dev, cache, 1, &c, ac, &out[i]);
        if (r != VK_SUCCESS) all = r;
    }
    return all;
}

static VKAPI_ATTR VkResult VKAPI_CALL rp1_begin_cmd(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi) {
    const VkCommandBufferInheritanceRenderingInfo *ir =
        bi->pInheritanceInfo ? rp1_chained(bi->pInheritanceInfo->pNext, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO) : NULL;
    if (!ir) return rp1.begin_cmd(cb, bi);
    VkCommandBufferInheritanceInfo ii = *bi->pInheritanceInfo;
    VkCommandBufferBeginInfo b = *bi;
    if (ii.pNext == ir) ii.pNext = ir->pNext;
    ii.renderPass = rp1_compatible(ir->colorAttachmentCount, ir->pColorAttachmentFormats, ir->depthAttachmentFormat, ir->stencilAttachmentFormat,
                                   ir->rasterizationSamples);
    ii.subpass = 0;
    b.pInheritanceInfo = &ii;
    return rp1.begin_cmd(cb, &b);
}

static VKAPI_ATTR void VKAPI_CALL rp1_begin(VkCommandBuffer cb, const VkRenderingInfo *ri) {
    const VkRenderingAttachmentInfo *d = ri->pDepthAttachment && ri->pDepthAttachment->imageView ? ri->pDepthAttachment : NULL;
    const VkRenderingAttachmentInfo *s = ri->pStencilAttachment && ri->pStencilAttachment->imageView ? ri->pStencilAttachment : NULL;
    if (d && s && d->imageView != s->imageView) FATAL("[vk] render passes: depth and stencil of two views\n");
    Rp1Key k;
    Rp1FbKey f;
    VkClearValue clear[RP1_VIEWS];
    rp1_key(&k, ri->colorAttachmentCount);
    memset(&f, 0, sizeof f);
    pthread_mutex_lock(&rp1.lock);
    for (uint32_t i = 0; i < RP1_VIEWS; i++) {
        bool ds = i == RP1_VIEWS - 1;
        const VkRenderingAttachmentInfo *a = ds ? d ? d : s : i < k.ncolor ? &ri->pColorAttachments[i] : NULL;
        if (!a || !a->imageView) continue;  // (an empty slot)
        const Rp1Info *v = rp1_find(&rp1.views, (uint64_t)(uintptr_t)a->imageView);
        if (!v) FATAL("[vk] render passes: a view that was not made here\n");
        rp1_attach(&k, i, v->format);
        k.samples = v->samples;
        k.layout[i] = a->imageLayout;
        clear[f.n] = a->clearValue;
        if (!ds || d) k.load[i] = a->loadOp, k.store[i] = a->storeOp;
        if (ds && s) k.sload = s->loadOp, k.sstore = s->storeOp, clear[f.n].depthStencil.stencil = s->clearValue.depthStencil.stencil;
        if (v->w && (!f.w || v->w < f.w)) f.w = v->w;
        if (v->h && (!f.h || v->h < f.h)) f.h = v->h;
        f.v[f.n++] = a->imageView;
    }
    // (the views' size, not the area's: with dynamic resolution the area changes and the framebuffer stays)
    if (!f.w) f.w = (uint32_t)ri->renderArea.offset.x + ri->renderArea.extent.width;
    if (!f.h) f.h = (uint32_t)ri->renderArea.offset.y + ri->renderArea.extent.height;
    f.rp = rp1_pass(&k);
    VkFramebuffer fb = rp1_framebuffer(&f);
    pthread_mutex_unlock(&rp1.lock);
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = f.rp, .framebuffer = fb,
                                .renderArea = ri->renderArea, .clearValueCount = f.n, .pClearValues = clear};
    vkCmdBeginRenderPass(cb, &bi, ri->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT
                                      ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
}
static VKAPI_ATTR void VKAPI_CALL rp1_end(VkCommandBuffer cb) { vkCmdEndRenderPass(cb); }

// Before the first image is made. VMA has pointers of its own: it needs vkCreateImage and vkDestroyImage from here.
static void rp1_install(VkDevice dev) {
    rp1.dev = dev;
    rp1.create_image = vkCreateImage, vkCreateImage = rp1_create_image;
    rp1.destroy_image = vkDestroyImage, vkDestroyImage = rp1_destroy_image;
    rp1.create_view = vkCreateImageView, vkCreateImageView = rp1_create_view;
    rp1.destroy_view = vkDestroyImageView, vkDestroyImageView = rp1_destroy_view;
    rp1.create_pipelines = vkCreateGraphicsPipelines, vkCreateGraphicsPipelines = rp1_create_pipelines;
    rp1.begin_cmd = vkBeginCommandBuffer, vkBeginCommandBuffer = rp1_begin_cmd;
    vkCmdBeginRendering = rp1_begin;
    vkCmdEndRendering = rp1_end;
}
