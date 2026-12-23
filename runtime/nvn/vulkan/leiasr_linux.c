// LeiaSR displays on Linux: the two eyes' pictures woven by the LeiaSR runtime (github.com/LeiaInc/LeiaSR-Runtime, 1.39
// and later: a .deb with the SR service, the eye tracker and libLeiaSR_runtime.so). Unlike the Windows software that
// leiasr.c talks to (C++ classes, Direct3D 11, a window over the game's), this runtime has a C API with a Vulkan weaver,
// so everything stays on the game's own device: both eyes go into one picture side by side, the weaver records its pass
// into the frame's command buffer, into an image of the window's size, and that image is drawn pixel for pixel into the
// window. The FPS counter goes over it as over the 2D picture; with a menu page open the flat picture shows and the lens
// goes to 2D.
//
// The runtime is loaded at run time, found as Leia's own loader finds it: SR_RUNTIME_PATH, the "library_path" of
// /etc/leia/sr/1/active_runtime.json (the package writes it), the library search path. srNegotiateVersion and
// srGetDispatchTable hand over a table of functions whose order is the API's frozen ABI (the SDK's sr_loader.h: slots
// are only ever appended), so the few used here are declared at their place and no SDK file is needed. There is no arm64
// runtime: there the library isn't found and the menu's option stays off.
//
// Where the weave lands on the panel decides which pixels each eye sees. X11 and XWayland: the weaver reads the window's
// place from its X11 id. Native Wayland tells a client nothing of the kind, so only a window that fills the 3D screen is
// woven there (origin 0, 0), as in Leia's own example. The window has to be in the panel's own pixels: under XWayland
// with a fractional desktop scale it isn't (SDL_VIDEO_DRIVER=wayland and full screen then).
// From Super Odyssey PC Recomp's runtime/nvn/vulkan/leiasr_linux.c (MIT).
// The weaver records its pass itself, and may use the queue: it runs on the recorder's thread, which owns both, in its
// place among the frame's commands (record.h rec_CmdCall). It converts the encoded pictures to linear light and back by
// itself, from the UNORM formats it is given: its crosstalk correction needs that (leiasr.c).
// LARECOMP_LOG_LEIASR=1: the steps, per-second counts and the tracked eyes.
// LEIASR_VK_TEST (a test build): this file on Windows too, against a stand-in runtime.
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(LEIASR_VK_TEST)
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "leiasr.h"
#include "record.h"
#include "../../rt.h"
#include "../../settings.h"
#include "../../ui/menu.h"
#include "../stereo.h"

extern void *vk_window_sdl(void);  // (device.c)
#define SR_FMT LEIASR_FORMAT

// ---- the API (sr_*.h, 1.0): results are 0 for success, negative for errors
typedef int32_t SrResult;
typedef void *SrHandle;
typedef struct { float x, y, z; } SrPoint3f;
enum { SR_TYPE_INSTANCE = 1, SR_TYPE_DISPLAY = 2, SR_TYPE_WEAVER_VULKAN = 9, SR_TYPE_LENS = 10 };
#define SR_API_VERSION_1_0 (1ull << 48)
typedef struct { int32_t type; const void *next; uint64_t api_version; int32_t network_mode; uint32_t lens_preference; const char *name; } SrInstanceInfo;
typedef struct { int32_t type; const void *next; void *more[2]; } SrDisplayInfo;  // (more: room, nothing of it is used)
typedef struct { int32_t type; const void *next; uint32_t admin; } SrLensInfo;
typedef struct { int32_t type; const void *next; VkDevice device; VkPhysicalDevice phys; VkQueue queue; VkCommandPool pool; uint64_t window; } SrWeaverInfo;

typedef void (*SrSlot)(void);
typedef struct {  // (the table's order on every platform but Windows, up to the last one used)
    SrResult (*CreateInstance)(const SrInstanceInfo *, SrHandle *);                               // 0
    SrSlot s1;
    SrResult (*Initialize)(SrHandle inst);                                                        // 2
    SrResult (*GetRuntimeVersion)(SrHandle inst, char *, uint32_t);                               // 3
    SrResult (*CreateDisplay)(SrHandle inst, const SrDisplayInfo *, SrHandle *);                  // 4
    SrSlot s5[2];
    SrResult (*DisplayGetPhysicalResolution)(SrHandle display, int32_t *, int32_t *);             // 7
    SrSlot s8[5];
    SrResult (*DisplayIsValid)(SrHandle display, uint32_t *);                                     // 13
    SrSlot s14[13];
    SrResult (*WeaverWeave)(SrHandle weaver);                                                     // 27
    SrSlot s28[7];
    SrResult (*WeaverGetPredictedEyePositions)(SrHandle weaver, SrPoint3f *, SrPoint3f *);        // 35
    SrSlot s36[6];
    SrResult (*CreateLens)(SrHandle inst, const SrLensInfo *, SrHandle *);                        // 42
    SrSlot s43;
    SrResult (*LensEnable)(SrHandle lens);                                                        // 44
    SrResult (*LensDisable)(SrHandle lens);                                                       // 45
    SrSlot s46[12];
    SrResult (*CreateWeaverVulkan)(SrHandle inst, const SrWeaverInfo *, SrHandle *);              // 58
    SrResult (*WeaverSetInputTextureVulkan)(SrHandle weaver, VkImageView, int32_t w, int32_t h, VkFormat);
    SrResult (*WeaverSetOutputFrameBufferVulkan)(SrHandle weaver, VkFramebuffer, int32_t w, int32_t h, VkFormat);
    SrResult (*WeaverSetCommandBufferVulkan)(SrHandle weaver, VkCommandBuffer);
    SrResult (*WeaverSetViewportVulkan)(SrHandle weaver, int32_t left, int32_t top, int32_t right, int32_t bottom);
    SrResult (*WeaverSetScissorRectVulkan)(SrHandle weaver, int32_t left, int32_t top, int32_t right, int32_t bottom);
    SrResult (*WeaverSetPresentOrigin)(SrHandle weaver, int32_t x, int32_t y);                    // 64
} SrTable;
#define SLOT_IS(f, n) _Static_assert(offsetof(SrTable, f) == (n) * sizeof(void *), #f)
SLOT_IS(Initialize, 2); SLOT_IS(DisplayGetPhysicalResolution, 7); SLOT_IS(DisplayIsValid, 13); SLOT_IS(WeaverWeave, 27);
SLOT_IS(WeaverGetPredictedEyePositions, 35); SLOT_IS(CreateLens, 42); SLOT_IS(LensEnable, 44); SLOT_IS(CreateWeaverVulkan, 58);
SLOT_IS(WeaverSetPresentOrigin, 64);
_Static_assert(sizeof(SrInstanceInfo) == 40 && sizeof(SrWeaverInfo) == 56, "the LeiaSR ABI is 64-bit");

static struct {
    bool tried, failed;  // (failed: nothing more is tried until the next start)
    char status[200];
    SrTable sr;
    SrHandle inst, display, lens, weaver;
    bool wayland, display_ok;
    uint64_t display_ns;         // when the display was last asked about
    int32_t panel_w, panel_h;
    VkCommandPool pool;          // the weaver's own uploads
    VkRenderPass rp;
    TexBackend eyes, woven;      // both eyes side by side; the weaver's output, the window's size
    VkFramebuffer fb;            // (woven)
    int lens_now;                // 1 on, -1 off, 0 not said yet
    int32_t weave_error;         // (the recorder's thread) what srWeaverWeave said when it failed
    uint64_t n_weaves, n_flat, log_ns;
} L;

static int lg(void) { static int on = -1; if (on < 0) on = getenv("LARECOMP_LOG_LEIASR") != NULL; return on; }
static void say(const char *why) {  // (the menu shows it; logged when it changes)
    if (!strcmp(L.status, why)) return;
    snprintf(L.status, sizeof L.status, "%s", why);
    if (*why) LOG("[leiasr] %s: the 3D display gets the flat picture\n", why);
}
static bool fail(const char *why) { L.failed = true; say(why); return false; }
const char *vk_leiasr_status(void) { return L.status; }
bool vk_leiasr_failed(void) { return L.failed; }

// ---- the runtime's library
static bool runtime_path(char *out, size_t n) {
    const char *e = getenv("SR_RUNTIME_PATH");
    if (e && *e) { snprintf(out, n, "%s", e); return true; }
    FILE *f = fopen("/etc/leia/sr/1/active_runtime.json", "rb");
    if (!f) return false;
    char b[4096];
    b[fread(b, 1, sizeof b - 1, f)] = 0;
    fclose(f);
    char *p = strstr(b, "\"library_path\"");
    p = p ? strchr(p + 14, ':') : NULL;
    p = p ? strchr(p, '"') : NULL;
    char *end = p ? strchr(p + 1, '"') : NULL;
    if (!end || end == p + 1) return false;
    *end = 0;
    snprintf(out, n, "%s", p + 1);
    return true;
}
static SDL_SharedObject *runtime_open(void) {
    char path[1024];
    SDL_SharedObject *so = runtime_path(path, sizeof path) ? SDL_LoadObject(path) : NULL;
    return so ? so : SDL_LoadObject("libLeiaSR_runtime.so");
}
// (the menu, asked once: the runtime is installed here)
bool vk_leiasr_available(void) {
    static int have = -1;
    if (have < 0) {
        char path[1024];
        FILE *f = runtime_path(path, sizeof path) ? fopen(path, "rb") : NULL;
        have = f != NULL;
        if (f) fclose(f);
        if (!have) {
            SDL_SharedObject *so = SDL_LoadObject("libLeiaSR_runtime.so");
            have = so != NULL;
            if (so) SDL_UnloadObject(so);
        }
    }
    return have > 0;
}

static bool load_runtime(void) {
    SDL_SharedObject *so = runtime_open();
    if (!so) {
        LOG("[leiasr] %s\n", SDL_GetError());
        return fail("the LeiaSR runtime isn't installed");
    }
    SrResult (*negotiate)(uint64_t) = (SrResult (*)(uint64_t))SDL_LoadFunction(so, "srNegotiateVersion");
    SrResult (*get_table)(SrTable *, size_t) = (SrResult (*)(SrTable *, size_t))SDL_LoadFunction(so, "srGetDispatchTable");
    if (!negotiate || !get_table || negotiate(SR_API_VERSION_1_0) < 0 || get_table(&L.sr, sizeof L.sr) < 0)
        return fail("this LeiaSR runtime's API isn't the one the game uses (1.39 or later is needed)");
    const SrTable *t = &L.sr;
    if (!t->CreateInstance || !t->Initialize || !t->CreateDisplay || !t->DisplayGetPhysicalResolution || !t->DisplayIsValid ||
        !t->WeaverWeave || !t->CreateLens || !t->LensEnable || !t->LensDisable || !t->CreateWeaverVulkan ||
        !t->WeaverSetInputTextureVulkan || !t->WeaverSetOutputFrameBufferVulkan || !t->WeaverSetCommandBufferVulkan ||
        !t->WeaverSetViewportVulkan || !t->WeaverSetScissorRectVulkan || !t->WeaverSetPresentOrigin)
        return fail("this LeiaSR runtime has no Vulkan weaver (1.39 or later is needed)");
    return true;
}

static bool start(void) {
    if (!load_runtime()) return false;
    SDL_Window *win = vk_window_sdl();
    const char *drv = SDL_GetCurrentVideoDriver();
    L.wayland = drv && !strcmp(drv, "wayland");
    SrInstanceInfo ii = {.type = SR_TYPE_INSTANCE, .api_version = SR_API_VERSION_1_0, .name = "ReAwakening"};
    SrResult r = L.sr.CreateInstance(&ii, &L.inst);
    if (r < 0 || !L.inst) { LOG("[leiasr] srCreateInstance: %d\n", r); return fail("the SR service isn't running"); }
    char ver[64] = "";
    if (L.sr.GetRuntimeVersion) L.sr.GetRuntimeVersion(L.inst, ver, sizeof ver);
    SrDisplayInfo di = {.type = SR_TYPE_DISPLAY};
    r = L.sr.CreateDisplay(L.inst, &di, &L.display);
    if (r < 0 || !L.display) { LOG("[leiasr] srCreateDisplay: %d\n", r); return fail("no SR display was found"); }

    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_vk.qfam,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT};
    VK_CHECK(vkCreateCommandPool(g_vk.dev, &pi, NULL, &L.pool));
    // (Wayland: the window is only a key to the weaver, its origin is said below)
    uint64_t id = L.wayland ? (uint64_t)(uintptr_t)win
                            : (uint64_t)SDL_GetNumberProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    SrWeaverInfo wi = {SR_TYPE_WEAVER_VULKAN, NULL, g_vk.dev, g_vk.phys, g_vk.queue, L.pool, id};
    rec_drain();  // (it uploads its tables through the queue and waits for it: the recorder idle)
    r = L.sr.CreateWeaverVulkan(L.inst, &wi, &L.weaver);
    if (r < 0 || !L.weaver) { LOG("[leiasr] srCreateWeaverVulkan: %d\n", r); L.weaver = NULL; return fail("the SR weaver could not be made"); }
    if (L.wayland) L.sr.WeaverSetPresentOrigin(L.weaver, 0, 0);
    SrLensInfo li = {.type = SR_TYPE_LENS};
    r = L.sr.CreateLens(L.inst, &li, &L.lens);
    if (r < 0) { LOG("[leiasr] srCreateLens: %d\n", r); L.lens = NULL; }  // (no service: no lens to switch)
    r = L.sr.Initialize(L.inst);
    if (r < 0) { LOG("[leiasr] srInitialize: %d\n", r); return fail("the LeiaSR runtime failed to start"); }
    LOG("[leiasr] runtime %s, %s window\n", *ver ? ver : "(no version)", L.wayland ? "Wayland" : "X11");
    return true;
}

// ---- the pictures
static void pic_drop(TexBackend *t) {
    if (t->image) { vk_views_forget(t); vk_defer_image(t->image, t->mem); }
    memset(t, 0, sizeof *t);
}
static void pic_make(TexBackend *t, uint32_t w, uint32_t h) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = SR_FMT,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    *t = (TexBackend){.format = SR_FMT, .base_type = VK_IMAGE_VIEW_TYPE_2D, .width = w, .height = h, .depth = 1, .layers = 1,
                      .levels = 1, .samples = 1, .aspect = VK_IMAGE_ASPECT_COLOR_BIT, .sx = 1, .sy = 1, .gpu_owned = true, .uploaded = true};
    VK_CHECK(vmaCreateImage(g_vk.vma, &ci, &ai, &t->image, &t->mem, NULL));
    vk_image_init_layout(vk_cmd(), t->image, VK_IMAGE_ASPECT_COLOR_BIT);  // (general)
}
static VkImageView pic_view(TexBackend *t) {
    return vk_image_view(t, VK_IMAGE_VIEW_TYPE_2D, t->format, 0, 1, 0, 1, (VkComponentMapping){0}, VK_IMAGE_ASPECT_COLOR_BIT);
}
static void layout(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .oldLayout = from, .newLayout = to,
                               .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    rec_CmdPipelineBarrier2(cb, &di);
}
static void size_to(uint32_t w, uint32_t h) {
    if (L.woven.image && L.woven.width == w && L.woven.height == h) return;
    if (L.fb) {  // (a resize: rare enough to wait for the GPU)
        rec_drain();
        vkDeviceWaitIdle(g_vk.dev);
        vkDestroyFramebuffer(g_vk.dev, L.fb, NULL);
    }
    pic_drop(&L.eyes);
    pic_drop(&L.woven);
    pic_make(&L.eyes, 2 * w, h);
    pic_make(&L.woven, w, h);
    if (!L.rp) {  // (what the weaver's pipeline is made for: one colour attachment, no subpass dependencies)
        VkAttachmentDescription at = {.format = SR_FMT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                      .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                      .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                      .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref};
        VkRenderPassCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &at,
                                     .subpassCount = 1, .pSubpasses = &sub};
        VK_CHECK(vkCreateRenderPass(g_vk.dev, &ri, NULL, &L.rp));
    }
    VkImageView view = pic_view(&L.woven);
    VkFramebufferCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = L.rp, .attachmentCount = 1,
                                  .pAttachments = &view, .width = w, .height = h, .layers = 1};
    VK_CHECK(vkCreateFramebuffer(g_vk.dev, &fi, NULL, &L.fb));
    LOG("[leiasr] window %ux%u, the two eyes %ux%u\n", w, h, 2 * w, h);
}

// This frame can be woven; says why not otherwise. (The display is asked about twice a second: it can be switched on,
// off and unplugged.)
static bool can_weave(uint32_t w, uint32_t h) {
    if (L.failed) return false;
    if (!L.tried) {
        L.tried = true;
        if (!start()) return false;
    }
    uint64_t now = plat_now_ns();
    if (!L.display_ns || now - L.display_ns > 500000000ull) {
        uint32_t valid = 0;
        L.display_ns = now;
        L.display_ok = L.sr.DisplayIsValid(L.display, &valid) >= 0 && valid;
        if (L.display_ok && L.sr.DisplayGetPhysicalResolution(L.display, &L.panel_w, &L.panel_h) < 0) L.panel_w = L.panel_h = 0;
    }
    if (!L.display_ok) { say("no SR display was found"); return false; }
    if (L.wayland) {
        bool full = SDL_GetWindowFlags(vk_window_sdl()) & SDL_WINDOW_FULLSCREEN;
        uint32_t pw = (uint32_t)L.panel_w, ph = (uint32_t)L.panel_h;
        bool panel = !pw || (w == pw && h == ph) || (w == ph && h == pw);
        if (!full || !panel) { say("on Wayland the window has to fill the 3D screen (borderless)"); return false; }
    }
    return true;
}

VkImageView vk_leiasr_eyes(VkCommandBuffer cb) {
    (void)cb;
    uint32_t w = g_vk.sc_extent.width, h = g_vk.sc_extent.height;
    if (!w || !h || menu_covers_game() || !can_weave(w, h)) { L.n_flat++; return VK_NULL_HANDLE; }
    size_to(w, h);
    return pic_view(&L.eyes);
}
typedef struct { VkImageView eyes; VkFramebuffer fb; int32_t w, h; } WeaveArgs;
static void weave_run(VkCommandBuffer cb, const void *data) {  // (the recorder's thread)
    WeaveArgs a;
    memcpy(&a, data, sizeof a);
    const SrTable *sr = &L.sr;
    sr->WeaverSetInputTextureVulkan(L.weaver, a.eyes, 2 * a.w, a.h, SR_FMT);
    sr->WeaverSetOutputFrameBufferVulkan(L.weaver, a.fb, a.w, a.h, SR_FMT);
    sr->WeaverSetViewportVulkan(L.weaver, 0, 0, a.w, a.h);  // (edges, not sizes)
    sr->WeaverSetScissorRectVulkan(L.weaver, 0, 0, a.w, a.h);
    sr->WeaverSetCommandBufferVulkan(L.weaver, cb);
    SrResult r = sr->WeaverWeave(L.weaver);
    if (r < 0 && !__atomic_exchange_n(&L.weave_error, r, __ATOMIC_RELAXED)) LOG("[leiasr] srWeaverWeave: %d\n", r);
}
VkImageView vk_leiasr_weave(VkCommandBuffer cb) {
    layout(cb, L.eyes.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    layout(cb, L.woven.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    WeaveArgs a = {pic_view(&L.eyes), L.fb, (int32_t)L.woven.width, (int32_t)L.woven.height};
    rec_CmdCall(cb, weave_run, &a, sizeof a);
    layout(cb, L.eyes.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    layout(cb, L.woven.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    if (__atomic_load_n(&L.weave_error, __ATOMIC_RELAXED)) {  // (known a frame late)
        fail("the SR weaver failed while weaving");
        return VK_NULL_HANDLE;
    }
    say("");
    L.n_weaves++;
    return pic_view(&L.woven);
}
VkImageView vk_leiasr_overlay(void) { return VK_NULL_HANDLE; }  // (the overlays are drawn over the woven picture)

// The lens: 3D while pairs are woven, 2D with the mode off and for the menu
void vk_leiasr_after_present(void) {
    if (!L.weaver) return;
    int want = stereo_mode_wanted() == STEREO_LEIASR && !L.failed && !L.status[0] && !menu_covers_game() ? 1 : -1;
    if (L.lens && want != L.lens_now) {
        SrResult r = want > 0 ? L.sr.LensEnable(L.lens) : L.sr.LensDisable(L.lens);
        LOG("[leiasr] lens %s%s\n", want > 0 ? "on (3D)" : "off (2D)", r < 0 ? ": refused" : "");
        L.lens_now = want;
    }
    uint64_t now = plat_now_ns();
    if (lg() && now - L.log_ns > 2000000000ull) {
        SrPoint3f a = {0}, b = {0};
        if (L.sr.WeaverGetPredictedEyePositions) L.sr.WeaverGetPredictedEyePositions(L.weaver, &a, &b);
        LOG("[leiasr] 2 s: %llu woven, %llu flat; eyes left %.0f %.0f %.0f right %.0f %.0f %.0f mm\n", (unsigned long long)L.n_weaves,
            (unsigned long long)L.n_flat, a.x, a.y, a.z, b.x, b.y, b.z);
        L.n_weaves = L.n_flat = 0;
        L.log_ns = now;
    }
}
#endif
