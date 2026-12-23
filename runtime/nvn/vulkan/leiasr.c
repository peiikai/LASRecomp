// LeiaSR displays on Windows: the two eyes' pictures woven for the lenticular screen by the Leia SR runtime's own weaver,
// which exists for Direct3D and OpenGL but not Vulkan. So: a Direct3D 11 device on the same adapter as the game's Vulkan
// device, a texture shared between the two (VK_KHR_external_memory_win32: the Vulkan side draws the left and right
// pictures side by side into it, exec.c vk_present_draw_eyes), and the SR weaver (SR::PredictingDX11Weaver, with the
// runtime's eye tracking) renders the woven picture from it into a DXGI swapchain on a child window laid over the game's
// (vk_leiasr_after_present). The game's own window keeps presenting the flat picture through Vulkan underneath (frame
// pacing, screenshots and the menu are unchanged); while a menu page is open the child window is hidden and the lens
// off, so the menu shows plainly.
// From Super Odyssey PC Recomp's runtime/nvn/vulkan/leiasr.c (MIT).
//
// The runtime is loaded at run time from where the SpatialLabs / Samsung Odyssey 3D software installs it (no SDK headers
// or import libraries are needed): the C API for the context and the lens (SimulatedRealityCore.dll,
// SimulatedRealityDisplays.dll) and the weaver's C++ members by their decorated names (SimulatedRealityDirectX.dll;
// x64 has one calling convention, `this` first). Its calls are wrapped in SEH: the runtime throws C++ exceptions when
// the SR service isn't running or no SR display is there - caught, the mode falls back to the flat picture with a
// reason the menu shows (vk_leiasr_status).
//
// Crosstalk - some of one eye's light reaching the other, seen as a ghost beside every bright edge that lies in front of
// or behind the screen - is the weaver's to correct, and it can only do so in linear light: the leak is a share of the
// other eye's light, not of its encoded value. The pictures here are sRGB-encoded, so the weaver is told to decode what
// it reads and encode what it writes (setShaderSRGBConversion); without that it blends and corrects encoded values and
// takes off too much in the dark and too little in the bright. What is left grows with the distance between an
// object's two pictures: the 3D depth setting, the screen plane on the subject (stereo.c) and the HUD at the screen's own
// depth keep that small where the eye looks.
//
// Synchronisation between the two APIs is by the CPU, off the critical path: the shared textures are two, the picture
// composed in frame N is woven in frame N + 1 (one frame of latency on the 3D display), by when the Vulkan work that
// wrote it is normally done (vk_wait_seq on its submission otherwise), and a Direct3D event query says when the weave
// that read a texture is over before Vulkan writes it again.
//
// LARECOMP_LEIASR_DIR=<folder>: the runtime's bin folder, if it isn't in one of the usual places. LARECOMP_LOG_LEIASR=1:
// the steps, counts every two seconds and the tracked eyes. LARECOMP_LEIASR_LINEAR=0, LARECOMP_LEIASR_LATE_LATCH=0,
// LARECOMP_LEIASR_ACT=<mode>[,<static>[,<dynamic>]], LARECOMP_LEIASR_LATENCY=<frames>: the weaver's controls (sr_tune).
// LARECOMP_LEIASR_DUMP=<n>, LARECOMP_LEIASR_SHARE=nt|kmt|keyed: below.
#if defined(_WIN32) && !defined(LEIASR_VK_TEST)  // (Linux: leiasr_linux.c)
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "leiasr.h"
#include "record.h"
#include <vulkan/vulkan_win32.h>
#include "../../rt.h"
#include "../../settings.h"
#include "../../ui/menu.h"
#include "../stereo.h"

extern bool g_vk_ext_mem_win32;  // (device.c)
extern void *vk_window_hwnd(void);
#define SR_FMT_DXGI DXGI_FORMAT_B8G8R8A8_UNORM
#define SR_FMT_VK LEIASR_FORMAT

typedef void *(*fn_new_ctx)(void);
typedef void (*fn_ctx)(void *);
typedef void *(*fn_new_hint)(void *);
typedef void *(*fn_weaver_ctor)(void *self, void *ctx, ID3D11Device *, ID3D11DeviceContext *, unsigned w, unsigned h, HWND);
typedef void (*fn_weaver_dtor)(void *self);
typedef void (*fn_set_input)(void *self, ID3D11ShaderResourceView *);
typedef void (*fn_weave)(void *self, unsigned w, unsigned h);
typedef bool (*fn_can_weave)(void *self);
typedef void (*fn_set_bools)(void *self, bool read, bool write);
typedef void (*fn_set_bool)(void *self, bool on);
typedef bool (*fn_get_bool)(const void *self);
typedef void (*fn_set_int)(void *self, int v);
typedef int (*fn_get_int)(const void *self);
typedef void (*fn_set_float)(void *self, float v);
typedef float (*fn_get_float)(const void *self);
typedef void (*fn_set_u64)(void *self, uint64_t v);

typedef struct {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    HANDLE handle;
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    IDXGIKeyedMutex *km; // (only where the driver gives no share without one: taken around the weave, key 0)
    bool kmt;            // the handle is a legacy (KMT) one: not closed
    ID3D11Query *done;   // the weave that read it (NULL: none pending)
    uint64_t seq;        // the Vulkan submission that composed it
    bool composed;
} SharedPic;

static struct {
    bool tried, ok, failed;
    char status[160];
    HMODULE core, displays, trackers, dx;
    fn_new_ctx new_ctx;
    fn_ctx init_ctx, del_ctx;
    fn_new_hint new_hint;
    fn_ctx lens_on, lens_off, del_hint;
    fn_weaver_ctor weaver_ctor;
    fn_weaver_dtor weaver_dtor;
    fn_set_input set_input;
    fn_weave weave;
    fn_can_weave can_weave;
    // (not every runtime has these: NULL then)
    fn_set_bools set_srgb;
    fn_set_bool set_late;
    fn_get_bool get_late;
    fn_set_int set_act;
    fn_get_int get_act;
    fn_set_float set_static, set_dynamic;
    fn_get_float get_static, get_dynamic;
    fn_set_u64 set_latency;
    void *ctx, *hint, *weaver;
    ID3D11Device *dev;
    ID3D11DeviceContext *dc;
    IDXGISwapChain1 *sc;
    ID3D11RenderTargetView *rtv;
    HWND parent;
    _Atomic(HWND) child;
    _Atomic bool child_shown, child_wanted;
    uint32_t w, h;      // the window / woven picture
    uint32_t tw, th;    // the shared picture: both eyes side by side (2w x h)
    SharedPic pic[2];
    int cur;            // the picture the next compose goes into
    uint64_t n_weaves, n_cannot, n_waits, log_ns;
    bool lens_said;
    bool now;           // this frame's eyes were asked for (vk_leiasr_eyes)
} L;

static int lg(void) { static int on = -1; if (on < 0) on = getenv("LARECOMP_LOG_LEIASR") != NULL; return on; }
static void fail(const char *why) {
    L.failed = true;
    snprintf(L.status, sizeof L.status, "%s", why);
    LOG("[leiasr] %s: the 3D display gets the flat picture\n", why);
}
const char *vk_leiasr_status(void) { return L.status; }

bool vk_leiasr_failed(void) { return L.failed; }

// ---- the runtime's folder: where the SpatialLabs / Odyssey 3D / Simulated Reality software put it. The runtime's own
// folder first - both makers' software can be there with a runtime of its own, and that one is the one last updated -,
// then the makers', then the search path.
static const char *const k_dirs[] = {
    "%ProgramFiles%\\LeiaSR\\Platform\\bin",
    "%ProgramFiles%\\Acer\\SpatialLabs\\Platform\\bin",
    "%ProgramFiles%\\Simulated Reality\\Platform\\bin",
    "%ProgramFiles(x86)%\\Simulated Reality\\Platform\\bin",
};
static bool runtime_dir(char *out, size_t n) {
    for (int i = -1; i < (int)(sizeof k_dirs / sizeof k_dirs[0]); i++) {
        char dir[1024], probe[1100];
        const char *e = getenv("LARECOMP_LEIASR_DIR");
        if (i < 0) snprintf(dir, sizeof dir, "%s", e ? e : "");
        else if (!ExpandEnvironmentStringsA(k_dirs[i], dir, sizeof dir)) continue;
        if (!*dir) continue;
        snprintf(probe, sizeof probe, "%s\\SimulatedRealityCore.dll", dir);
        if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) { snprintf(out, n, "%s", dir); return true; }
    }
    char found[1100], *file = NULL;
    if (!SearchPathA(NULL, "SimulatedRealityCore.dll", NULL, sizeof found, found, &file) || !file || file == found) return false;
    file[-1] = 0;
    snprintf(out, n, "%s", found);
    return true;
}
static void log_version(HMODULE m, const char *dir) {
    char path[1024];
    DWORD zero = 0, size = GetModuleFileNameA(m, path, sizeof path) ? GetFileVersionInfoSizeA(path, &zero) : 0;
    void *data = size ? malloc(size) : NULL;
    VS_FIXEDFILEINFO *v = NULL;
    UINT len = 0;
    if (data && GetFileVersionInfoA(path, 0, size, data) && VerQueryValueA(data, "\\", (void **)&v, &len) && v)
        LOG("[leiasr] runtime %u.%u.%u.%u loaded from %s\n", HIWORD(v->dwFileVersionMS), LOWORD(v->dwFileVersionMS),
            HIWORD(v->dwFileVersionLS), LOWORD(v->dwFileVersionLS), dir);
    else LOG("[leiasr] runtime loaded from %s\n", dir);
    free(data);
}
// (the menu: the runtime is installed here)
bool vk_leiasr_available(void) {
    static int have = -1;
    char d[1024];
    if (have < 0) have = runtime_dir(d, sizeof d);
    return have > 0;
}

static HMODULE load_sr(const char *dir, const char *name) {
    char path[1100];
    snprintf(path, sizeof path, "%s\\%s", dir, name);
    HMODULE m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m && lg()) LOG("[leiasr] %s: LoadLibrary error %lu\n", path, GetLastError());
    return m;
}
#define SYM(mod, var, name) do { *(FARPROC *)&(var) = GetProcAddress(mod, name); if (!(var)) { miss = name; } } while (0)

static bool load_runtime(void) {
    char dir[1024];
    if (!runtime_dir(dir, sizeof dir)) { fail("LeiaSR runtime not found (install the SpatialLabs or Odyssey 3D software)"); return false; }
    L.core = load_sr(dir, "SimulatedRealityCore.dll");
    L.displays = load_sr(dir, "SimulatedRealityDisplays.dll");
    L.trackers = load_sr(dir, "SimulatedRealityFaceTrackers.dll");
    L.dx = load_sr(dir, "SimulatedRealityDirectX.dll");
    if (!L.core || !L.displays || !L.dx) { fail("LeiaSR runtime DLLs could not be loaded"); return false; }
    const char *miss = NULL;
    SYM(L.core, L.new_ctx, "newSRContext");
    SYM(L.core, L.init_ctx, "initializeSRContext");
    SYM(L.core, L.del_ctx, "deleteSRContext");
    SYM(L.displays, L.new_hint, "createSwitchableLensHint");
    SYM(L.displays, L.lens_on, "lensEnableHint");
    SYM(L.displays, L.lens_off, "lensDisableHint");
    SYM(L.displays, L.del_hint, "deleteSwitchableLensHint");
    SYM(L.dx, L.weaver_ctor, "??0PredictingDX11Weaver@SR@@QEAA@AEAVSRContext@1@PEAUID3D11Device@@PEAUID3D11DeviceContext@@IIPEAUHWND__@@@Z");
    SYM(L.dx, L.weaver_dtor, "??1PredictingDX11Weaver@SR@@QEAA@XZ");
    SYM(L.dx, L.set_input, "?setInputFrameBuffer@DX11WeaverBase@SR@@QEAAXPEAUID3D11ShaderResourceView@@@Z");
    SYM(L.dx, L.weave, "?weave@DX11WeaverBase@SR@@QEAAXII@Z");
    SYM(L.dx, L.can_weave, "?canWeave@DX11WeaverBase@SR@@QEAA_NXZ");
    if (miss) {
        char why[200];
        snprintf(why, sizeof why, "LeiaSR runtime lacks %.120s (another version?)", miss);
        fail(why);
        return false;
    }
#define OPT(var, name) (*(FARPROC *)&(var) = GetProcAddress(L.dx, name))
    OPT(L.set_srgb, "?setShaderSRGBConversion@DX11WeaverBase@SR@@QEAAX_N0@Z");
    OPT(L.set_late, "?enableLateLatching@DX11WeaverBase@SR@@QEAAX_N@Z");
    OPT(L.get_late, "?isLateLatchingEnabled@DX11WeaverBase@SR@@QEBA_NXZ");
    OPT(L.set_act, "?setACTMode@DX11WeaverBase@SR@@QEAAXW4WeaverACTMode@@@Z");
    OPT(L.get_act, "?getACTMode@DX11WeaverBase@SR@@QEBA?AW4WeaverACTMode@@XZ");
    OPT(L.set_static, "?setCrosstalkStaticFactor@DX11WeaverBase@SR@@QEAAXM@Z");
    OPT(L.get_static, "?getCrosstalkStaticFactor@DX11WeaverBase@SR@@QEBAMXZ");
    OPT(L.set_dynamic, "?setCrosstalkDynamicFactor@DX11WeaverBase@SR@@QEAAXM@Z");
    OPT(L.get_dynamic, "?getCrosstalkDynamicFactor@DX11WeaverBase@SR@@QEBAMXZ");
    OPT(L.set_latency, "?setLatencyInFrames@PredictingDX11Weaver@SR@@QEAAX_K@Z");
    log_version(L.core, dir);
    return true;
}

// (the log: is a viewer tracked? The weaver shows the left eye's picture alone while the tracker sees no one)
typedef struct { uint64_t frame, time; double left[3], right[3]; } SrEyePair;
static _Atomic uint64_t g_eye_samples, g_eye_seen;  // (seen: with a viewer - both eyes in one place, 0 100 600 mm, is no one)
static _Atomic bool g_viewer;
static _Atomic int g_eye_mm[6];
static void eye_pair_cb(SrEyePair p) {
    bool seen = p.left[0] != p.right[0];
    atomic_fetch_add(&g_eye_samples, 1), atomic_fetch_add(&g_eye_seen, seen);
    atomic_store(&g_viewer, seen);
    for (int i = 0; i < 3; i++) atomic_store(&g_eye_mm[i], (int)p.left[i]), atomic_store(&g_eye_mm[3 + i], (int)p.right[i]);
}
static void sr_watch_eyes(void) {
    if (!L.trackers) return;
    void *(*mk_tracker)(void *) = (void *(*)(void *))(void *)GetProcAddress(L.trackers, "createEyeTracker");
    void *(*mk_listener)(void *, void (*)(SrEyePair)) = (void *(*)(void *, void (*)(SrEyePair)))(void *)GetProcAddress(L.trackers, "createEyePairListener");
    if (!mk_tracker || !mk_listener) return;
    __try {
        void *t = mk_tracker(L.ctx);
        if (t) mk_listener(t, eye_pair_cb);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- the SR runtime's calls, guarded (its C++ exceptions - no service, no display - would end the process)
static int sr_step;  // (which call failed)
static bool sr_make_context(void) {
    __try {
        sr_step = 1;
        L.ctx = L.new_ctx();
        if (!L.ctx) return false;
        sr_step = 2;
        L.hint = L.new_hint(L.ctx);
        if (lg()) sr_watch_eyes();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sr_make_weaver(HWND hwnd) {
    __try {
        sr_step = 3;
        void *mem = _aligned_malloc(65536, 64);  // (the object's size isn't known here: generous, zeroed)
        if (!mem) return false;
        memset(mem, 0, 65536);
        L.weaver = L.weaver_ctor(mem, L.ctx, L.dev, L.dc, L.tw, L.th, hwnd);
        if (!L.weaver) L.weaver = mem;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The weaver's controls, each guarded on its own: a runtime that refuses one still weaves.
#define TRY(what, call) __try { call; } __except (EXCEPTION_EXECUTE_HANDLER) { LOG("[leiasr] the weaver refused " what "\n"); }
static int env_on(const char *name) { const char *e = getenv(name); return !e || !*e || atoi(e); }
static void sr_tune(void) {
    // the pictures are sRGB-encoded: blended, and crosstalk taken off, in linear light (see above)
    bool linear = L.set_srgb && env_on("LARECOMP_LEIASR_LINEAR");
    if (L.set_srgb) TRY("sRGB conversion", L.set_srgb(L.weaver, linear, linear))
    // the newest eye position the tracker has when the GPU gets to the weave, instead of the one at the call: the weave
    // lags the head less, and what a lagging weave shows is the other eye's picture
    bool late = false;
    if (L.set_late && env_on("LARECOMP_LEIASR_LATE_LATCH")) TRY("late latching", L.set_late(L.weaver, true))
    if (L.get_late) TRY("late latching", late = L.get_late(L.weaver))
    const char *act = getenv("LARECOMP_LEIASR_ACT"), *lat = getenv("LARECOMP_LEIASR_LATENCY");
    if (act && *act) {  // (the anti-crosstalk mode - 0 off, 1 static, 2 dynamic - and its factors, instead of the runtime's own)
        int mode = 0;
        float st = 0, dy = 0;
        int n = sscanf(act, "%d,%f,%f", &mode, &st, &dy);
        if (n >= 1 && L.set_act) TRY("the anti-crosstalk mode", L.set_act(L.weaver, mode))
        if (n >= 2 && L.set_static) TRY("the static factor", L.set_static(L.weaver, st))
        if (n >= 3 && L.set_dynamic) TRY("the dynamic factor", L.set_dynamic(L.weaver, dy))
    }
    if (lat && *lat && L.set_latency) TRY("the latency", L.set_latency(L.weaver, (uint64_t)atoi(lat)))
    int mode = -1;
    float st = -1, dy = -1;
    if (L.get_act) TRY("the anti-crosstalk mode", mode = L.get_act(L.weaver))
    if (L.get_static) TRY("the static factor", st = L.get_static(L.weaver))
    if (L.get_dynamic) TRY("the dynamic factor", dy = L.get_dynamic(L.weaver))
    LOG("[leiasr] weaving in %s light, late latching %s, anti-crosstalk mode %d (static %.3f, dynamic %.3f)\n",
        linear ? "linear" : "encoded", late ? "on" : "off", mode, st, dy);
}
static bool sr_init_context(void) {
    __try {
        sr_step = 4;
        L.init_ctx(L.ctx);
        if (L.hint) L.lens_on(L.hint);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sr_weave(ID3D11ShaderResourceView *srv, unsigned w, unsigned h, bool *can) {
    __try {
        sr_step = 5;
        *can = L.can_weave(L.weaver);
        if (!*can) return true;
        L.set_input(L.weaver, srv);
        L.weave(L.weaver, w, h);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void sr_lens(bool on) {
    __try {
        if (L.hint) (on ? L.lens_on : L.lens_off)(L.hint);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- the child window (the SDL main thread owns it: its messages are pumped there, and a hit test passes through it
// to the game's window - HTTRANSPARENT works within one thread)
static LRESULT CALLBACK child_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    case WM_SETCURSOR: return 0;
    default: return DefWindowProcW(h, msg, wp, lp);
    }
}
static void child_create_cb(void *arg) {
    (void)arg;
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSW wc = {.lpfnWndProc = child_proc, .hInstance = inst, .lpszClassName = L"LARecompLeiaSRView", .hCursor = NULL,
                        .style = CS_OWNDC};
        registered = RegisterClassW(&wc) != 0;
    }
    RECT r;
    GetClientRect(L.parent, &r);
    HWND c = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"LARecompLeiaSRView", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0,
                             r.right - r.left, r.bottom - r.top, L.parent, NULL, inst, NULL);
    atomic_store(&L.child, c);
    if (lg()) LOG("[leiasr] child window %p over %p (%ldx%ld)\n", (void *)c, (void *)L.parent, r.right - r.left, r.bottom - r.top);
}
static void child_show_cb(void *arg) {
    HWND c = atomic_load(&L.child);
    bool show = arg != NULL;
    if (!c) return;
    if (show) {
        RECT r;
        GetClientRect(L.parent, &r);
        SetWindowPos(c, HWND_TOP, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else ShowWindow(c, SW_HIDE);
    atomic_store(&L.child_shown, show);
}
static void child_show(bool show) {
    if (atomic_load(&L.child_wanted) == show && atomic_load(&L.child_shown) == show) return;
    atomic_store(&L.child_wanted, show);
    SDL_RunOnMainThread(child_show_cb, show ? (void *)1 : NULL, false);  // (asynchronous: the main thread may be waiting for the render lock)
}

// ---- Direct3D 11 on the Vulkan device's adapter
static bool d3d_create(void) {
    VkPhysicalDeviceIDProperties idp = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &idp};
    vkGetPhysicalDeviceProperties2(g_vk.phys, &p2);
    IDXGIFactory1 *f = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f))) { fail("DXGI factory unavailable"); return false; }
    IDXGIAdapter1 *pick = NULL;
    for (UINT i = 0; ; i++) {
        IDXGIAdapter1 *a = NULL;
        if (IDXGIFactory1_EnumAdapters1(f, i, &a) != S_OK) break;
        DXGI_ADAPTER_DESC1 d;
        IDXGIAdapter1_GetDesc1(a, &d);
        if (idp.deviceLUIDValid && !memcmp(&d.AdapterLuid, idp.deviceLUID, sizeof d.AdapterLuid)) { pick = a; break; }
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(f);
    if (!pick) { fail("no Direct3D adapter matches the Vulkan device"); return false; }
    D3D_FEATURE_LEVEL lv = 0;
    static const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)pick, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2,
                                   D3D11_SDK_VERSION, &L.dev, &lv, &L.dc);
    IDXGIAdapter1_Release(pick);
    if (FAILED(hr)) { fail("Direct3D 11 device creation failed"); return false; }
    if (lg()) LOG("[leiasr] Direct3D 11 device on the Vulkan adapter (feature level %x)\n", (unsigned)lv);
    return true;
}

static void pic_destroy(SharedPic *p) {
    if (p->view) vkDestroyImageView(g_vk.dev, p->view, NULL);
    if (p->img) vkDestroyImage(g_vk.dev, p->img, NULL);
    if (p->mem) vkFreeMemory(g_vk.dev, p->mem, NULL);
    if (p->done) ID3D11Query_Release(p->done);
    if (p->srv) ID3D11ShaderResourceView_Release(p->srv);
    if (p->km) IDXGIKeyedMutex_Release(p->km);
    if (p->tex) ID3D11Texture2D_Release(p->tex);
    if (p->handle && !p->kmt) CloseHandle(p->handle);
    memset(p, 0, sizeof *p);
}

// A texture both sides can use: made by Direct3D, imported into Vulkan as a dedicated allocation. Neither side locks
// it - the CPU orders their work (above) - so the share is one without a keyed mutex: an NT handle (Windows 10's
// SHARED | SHARED_NTHANDLE), else a legacy handle. (A keyed-mutex texture reads as black in Direct3D unless the mutex
// is held: only where a driver offers nothing else, and then Direct3D takes it around the weave.)
// LARECOMP_LEIASR_SHARE=nt|kmt|keyed forces one.
static bool pic_make(SharedPic *p, uint32_t w, uint32_t h) {
    static const struct { UINT misc; const char *name; } k_share[] = {
        {D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE, "nt"},
        {D3D11_RESOURCE_MISC_SHARED, "kmt"},
        {D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, "keyed"},
    };
    const char *force = getenv("LARECOMP_LEIASR_SHARE");
    D3D11_TEXTURE2D_DESC td = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = SR_FMT_DXGI,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT,
                               .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET};
    VkExternalMemoryHandleTypeFlagBits htype = 0;
    const char *how = NULL;
    for (int i = 0; i < 3 && !how; i++) {
        if (force && *force && strcmp(force, k_share[i].name)) continue;
        td.MiscFlags = k_share[i].misc;
        if (FAILED(ID3D11Device_CreateTexture2D(L.dev, &td, NULL, &p->tex))) { p->tex = NULL; continue; }
        HRESULT hr;
        if (td.MiscFlags & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) {
            IDXGIResource1 *res = NULL;
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIResource1, (void **)&res);
            if (SUCCEEDED(hr)) {
                hr = IDXGIResource1_CreateSharedHandle(res, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &p->handle);
                IDXGIResource1_Release(res);
            }
            htype = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
            p->kmt = false;
        } else {
            IDXGIResource *res = NULL;
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIResource, (void **)&res);
            if (SUCCEEDED(hr)) {
                hr = IDXGIResource_GetSharedHandle(res, &p->handle);
                IDXGIResource_Release(res);
            }
            htype = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
            p->kmt = true;
        }
        if (SUCCEEDED(hr) && (td.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX))
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIKeyedMutex, (void **)&p->km);
        if (FAILED(hr) || !p->handle) {
            if (p->km) { IDXGIKeyedMutex_Release(p->km); p->km = NULL; }
            ID3D11Texture2D_Release(p->tex);
            p->tex = NULL, p->handle = NULL;
            continue;
        }
        how = k_share[i].name;
    }
    if (!how) { fail("shared texture creation failed"); return false; }
    if (FAILED(ID3D11Device_CreateShaderResourceView(L.dev, (ID3D11Resource *)p->tex, NULL, &p->srv))) { fail("shared texture: no shader view"); return false; }
    // Vulkan's side
    VkExternalMemoryImageCreateInfo emi = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .handleTypes = htype};
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &emi, .imageType = VK_IMAGE_TYPE_2D, .format = SR_FMT_VK,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    {   // (the driver supports importing this)
        VkPhysicalDeviceExternalImageFormatInfo xi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
                                                      .handleType = htype};
        VkPhysicalDeviceImageFormatInfo2 fi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .pNext = &xi,
                                               .format = ci.format, .type = ci.imageType, .tiling = ci.tiling, .usage = ci.usage};
        VkExternalImageFormatProperties xp = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 fp = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &xp};
        VkResult r = vkGetPhysicalDeviceImageFormatProperties2(g_vk.phys, &fi, &fp);
        if (r != VK_SUCCESS || !(xp.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) {
            fail("this Vulkan driver can't import a Direct3D 11 texture");
            return false;
        }
    }
    if (vkCreateImage(g_vk.dev, &ci, NULL, &p->img) != VK_SUCCESS) { fail("shared texture: Vulkan image creation failed"); return false; }
    VkMemoryDedicatedRequirements ded = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &ded};
    VkImageMemoryRequirementsInfo2 mi = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = p->img};
    vkGetImageMemoryRequirements2(g_vk.dev, &mi, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &mp);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((mr.memoryRequirements.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
    if (type == UINT32_MAX) for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if (mr.memoryRequirements.memoryTypeBits & (1u << i)) { type = i; break; }
    VkMemoryDedicatedAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = p->img};
    VkImportMemoryWin32HandleInfoKHR imp = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, .pNext = &dai,
                                            .handleType = htype, .handle = p->handle};
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &imp, .allocationSize = mr.memoryRequirements.size,
                               .memoryTypeIndex = type};
    VkResult r = vkAllocateMemory(g_vk.dev, &ai, NULL, &p->mem);
    if (r != VK_SUCCESS) { LOG("[leiasr] vkAllocateMemory (import): %d\n", r); fail("shared texture: Vulkan import failed"); return false; }
    if (vkBindImageMemory(g_vk.dev, p->img, p->mem, 0) != VK_SUCCESS) { fail("shared texture: Vulkan bind failed"); return false; }
    VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = p->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                 .format = SR_FMT_VK, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_vk.dev, &vci, NULL, &p->view) != VK_SUCCESS) { fail("shared texture: Vulkan view failed"); return false; }
    vk_image_init_layout(vk_cmd(), p->img, VK_IMAGE_ASPECT_COLOR_BIT);
    D3D11_QUERY_DESC qd = {.Query = D3D11_QUERY_EVENT};
    ID3D11Device_CreateQuery(L.dev, &qd, &p->done);
    if (p->done) { ID3D11Query_Release(p->done); p->done = NULL; }  // (made per weave: a fresh one each time)
    LOG("[leiasr] shared picture %ux%u (%s share)\n", w, h, how);
    return true;
}

// (LARECOMP_LEIASR_DUMP=<n>: from the nth picture on, three in a row, what Direct3D sees - the two eyes' picture, also
// without a 3D display there, and the woven one - as BMPs in the working folder (leiasr-eyes-0..2.bmp,
// leiasr-woven-0..2.bmp): is a black screen the share, the weaver or the window? What does a control of the weaver do?)
static void dump_tex(ID3D11Texture2D *tex, const char *path, uint32_t step) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(tex, &d);
    D3D11_TEXTURE2D_DESC sd = {.Width = d.Width, .Height = d.Height, .MipLevels = 1, .ArraySize = 1, .Format = d.Format, .SampleDesc = {1, 0},
                               .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *st = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(L.dev, &sd, NULL, &st))) return;
    ID3D11DeviceContext_CopyResource(L.dc, (ID3D11Resource *)st, (ID3D11Resource *)tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(L.dc, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) {
        uint32_t w = d.Width / step, h = d.Height / step, row = (w * 3 + 3) & ~3u;
        FILE *f = fopen(path, "wb");
        if (f) {
#pragma pack(push, 1)
            struct { uint16_t bm; uint32_t size; uint32_t rsv; uint32_t off; uint32_t hs; int32_t w, h; uint16_t planes, bpp; uint32_t comp, isz; int32_t xp, yp; uint32_t cu, ci; } hd =
                {0x4D42, 54 + row * h, 0, 54, 40, (int32_t)w, -(int32_t)h, 1, 24, 0, row * h, 2835, 2835, 0, 0};
#pragma pack(pop)
            fwrite(&hd, 1, sizeof hd, f);
            uint8_t *line = calloc(1, row);
            unsigned long long sum = 0;
            for (uint32_t y = 0; y < h; y++) {
                const uint8_t *src = (const uint8_t *)m.pData + (size_t)(y * step) * m.RowPitch, *px = src;
                for (uint32_t x = 0; x < w; x++, px += 4 * step) { memcpy(line + x * 3, px, 3); sum += px[0] + px[1] + px[2]; }
                fwrite(line, 1, row, f);
            }
            free(line);
            fclose(f);
            LOG("[leiasr] dump %s: %ux%u, mean level %.1f\n", path, d.Width, d.Height, (double)sum / (3.0 * w * h));
        }
        ID3D11DeviceContext_Unmap(L.dc, (ID3D11Resource *)st, 0);
    }
    ID3D11Texture2D_Release(st);
}

static bool swapchain_make(HWND child, uint32_t w, uint32_t h) {
    if (L.rtv) { ID3D11RenderTargetView_Release(L.rtv); L.rtv = NULL; }
    if (L.sc) {
        if (FAILED(IDXGISwapChain1_ResizeBuffers(L.sc, 0, w, h, DXGI_FORMAT_UNKNOWN, 0))) { fail("the weaver's swapchain could not be resized"); return false; }
    } else {
        IDXGIDevice *dd = NULL;
        IDXGIAdapter *ad = NULL;
        IDXGIFactory2 *f2 = NULL;
        if (FAILED(ID3D11Device_QueryInterface(L.dev, &IID_IDXGIDevice, (void **)&dd)) || FAILED(IDXGIDevice_GetAdapter(dd, &ad)) ||
            FAILED(IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory2, (void **)&f2))) { fail("DXGI factory 2 unavailable"); return false; }
        DXGI_SWAP_CHAIN_DESC1 sd = {.Width = w, .Height = h, .Format = SR_FMT_DXGI, .SampleDesc = {1, 0},
                                    .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .Scaling = DXGI_SCALING_STRETCH,
                                    .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD, .AlphaMode = DXGI_ALPHA_MODE_IGNORE};
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(f2, (IUnknown *)L.dev, child, &sd, NULL, NULL, &L.sc);
        IDXGIFactory2_MakeWindowAssociation(f2, child, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        IDXGIFactory2_Release(f2);
        IDXGIAdapter_Release(ad);
        IDXGIDevice_Release(dd);
        if (FAILED(hr)) { fail("the weaver's swapchain could not be made"); return false; }
    }
    ID3D11Texture2D *bb = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(L.sc, 0, &IID_ID3D11Texture2D, (void **)&bb))) { fail("the weaver's back buffer is missing"); return false; }
    HRESULT hr = ID3D11Device_CreateRenderTargetView(L.dev, (ID3D11Resource *)bb, NULL, &L.rtv);
    ID3D11Texture2D_Release(bb);
    if (FAILED(hr)) { fail("the weaver's render target view failed"); return false; }
    return true;
}

// Everything in place for the window's size (made at the first frame of the mode, remade at a size change)
static bool ensure(uint32_t w, uint32_t h) {
    if (L.failed) return false;
    if (!L.tried) {
        L.tried = true;
        if (!g_vk_ext_mem_win32) { fail("this Vulkan driver lacks VK_KHR_external_memory_win32"); return false; }
        L.parent = (HWND)vk_window_hwnd();
        if (!L.parent) { fail("no window handle"); return false; }
        if (!load_runtime() || !d3d_create()) return false;
        if (!sr_make_context()) { fail(sr_step == 1 ? "the SR service isn't running (is the SpatialLabs / Odyssey 3D software on?)" : "the SR lens hint failed"); return false; }
        if (!L.ctx) { fail("the SR service isn't running (is the SpatialLabs / Odyssey 3D software on?)"); return false; }
        SDL_RunOnMainThread(child_create_cb, NULL, false);
    }
    HWND child = atomic_load(&L.child);
    if (!child) return false;  // (the main thread hasn't made it yet: this frame goes flat)
    if (L.ok && L.w == w && L.h == h) return true;
    // (a new size: the pictures, the swapchain; the weaver once)
    bool first = !L.weaver;
    rec_drain();
    vkDeviceWaitIdle(g_vk.dev);
    for (int i = 0; i < 2; i++) pic_destroy(&L.pic[i]);
    L.w = w, L.h = h, L.tw = 2 * w, L.th = h;
    for (int i = 0; i < 2; i++) if (!pic_make(&L.pic[i], L.tw, L.th)) return false;
    if (!swapchain_make(child, w, h)) return false;
    if (first) {
        if (!sr_make_weaver(child)) { fail("the SR weaver could not be made (no SR display?)"); return false; }
        if (!sr_init_context()) { fail("the SR context failed to initialise (no SR display?)"); return false; }
        LOG("[leiasr] weaver ready: %ux%u, the two eyes %ux%u\n", w, h, L.tw, L.th);
        sr_tune();
    }
    L.cur = 0;
    L.ok = true;
    return true;
}

// The shared picture this frame's eyes go into: left in the left half
VkImageView vk_leiasr_eyes(VkCommandBuffer cb) {
    (void)cb;
    uint32_t w = g_vk.sc_extent.width, h = g_vk.sc_extent.height;
    L.now = false;
    if (!w || !h || menu_covers_game()) return VK_NULL_HANDLE;
    if ((!L.ok || L.w != w || L.h != h) && !ensure(w, h)) return VK_NULL_HANDLE;
    SharedPic *p = &L.pic[L.cur];
    if (p->done) {  // (the weave that read this picture must be over before it is written again)
        uint64_t t0 = plat_now_ns();
        while (ID3D11DeviceContext_GetData(L.dc, (ID3D11Asynchronous *)p->done, NULL, 0, 0) == S_FALSE) {
            if (plat_now_ns() - t0 > 200000000ull) break;
            Sleep(0);
        }
        ID3D11Query_Release(p->done);
        p->done = NULL;
    }
    L.now = true;
    return p->view;
}
VkImageView vk_leiasr_weave(VkCommandBuffer cb) {
    (void)cb;
    SharedPic *p = &L.pic[L.cur];
    p->seq = vk_pending_seq();
    p->composed = true;
    L.cur ^= 1;
    return VK_NULL_HANDLE;
}
VkImageView vk_leiasr_overlay(void) { return L.now ? L.pic[L.cur ^ 1].view : VK_NULL_HANDLE; }

// The picture composed last frame woven and shown; the child window hidden while a menu page is open or the mode is off
void vk_leiasr_after_present(void) {
    bool on = stereo_mode_wanted() == STEREO_LEIASR && L.ok && !L.failed;
    bool lens = on && !menu_covers_game();  // (the lens off with the mode, and for the menu: a flat picture, in 2D)
    L.now = false;
    if (L.ok && lens != L.lens_said) { sr_lens(lens); L.lens_said = lens; }
    if (!lens) {
        if (L.ok) child_show(false);
        L.pic[0].composed = L.pic[1].composed = false;  // (not the last picture from before the menu when it closes)
        return;
    }
    SharedPic *p = &L.pic[L.cur];  // (the one composed last frame: the next compose goes into the other)
    if (!p->composed) return;
    if (vk_completed_seq() < p->seq) { L.n_waits++; vk_wait_seq(p->seq); }
    ID3D11DeviceContext_OMSetRenderTargets(L.dc, 1, &L.rtv, NULL);
    D3D11_VIEWPORT vp = {0, 0, (float)L.w, (float)L.h, 0, 1};
    ID3D11DeviceContext_RSSetViewports(L.dc, 1, &vp);
    static int dump_at = -1, dump_n;
    static bool dump_viewer;  // (<n>:viewer: counted while someone is tracked)
    if (dump_at < 0) { const char *e = getenv("LARECOMP_LEIASR_DUMP"); dump_at = e ? atoi(e) : 0; dump_viewer = e && strstr(e, ":viewer"); }
    int dump = dump_at > 0 && (!dump_viewer || atomic_load(&g_viewer)) && ++dump_n >= dump_at && dump_n < dump_at + 3 ? dump_n - dump_at : -1;
    if (dump >= 0) {
        char name[64];
        bool mine = p->km && IDXGIKeyedMutex_AcquireSync(p->km, 0, 100) == S_OK;
        snprintf(name, sizeof name, "leiasr-eyes-%d.bmp", dump);
        dump_tex(p->tex, name, 1);
        if (mine) IDXGIKeyedMutex_ReleaseSync(p->km, 0);
    }
    bool can = false;
    bool held = p->km && IDXGIKeyedMutex_AcquireSync(p->km, 0, 100) == S_OK;
    bool wove = sr_weave(p->srv, L.w, L.h, &can);
    if (held) { ID3D11DeviceContext_Flush(L.dc); IDXGIKeyedMutex_ReleaseSync(p->km, 0); }
    if (!wove) { fail("the SR weaver failed while weaving"); child_show(false); return; }
    if (!can) {  // (no viewer in front of the display, or no SR display: the flat window shows)
        L.n_cannot++;
        child_show(false);
    } else {
        L.n_weaves++;
        if (dump >= 0) {
            ID3D11Texture2D *bb = NULL;
            char name[64];
            snprintf(name, sizeof name, "leiasr-woven-%d.bmp", dump);
            if (SUCCEEDED(IDXGISwapChain1_GetBuffer(L.sc, 0, &IID_ID3D11Texture2D, (void **)&bb))) { dump_tex(bb, name, 1); ID3D11Texture2D_Release(bb); }
        }
        child_show(true);
        IDXGISwapChain1_Present(L.sc, 0, 0);
        D3D11_QUERY_DESC qd = {.Query = D3D11_QUERY_EVENT};
        if (SUCCEEDED(ID3D11Device_CreateQuery(L.dev, &qd, &p->done))) ID3D11DeviceContext_End(L.dc, (ID3D11Asynchronous *)p->done);
    }
    ID3D11DeviceContext_OMSetRenderTargets(L.dc, 0, NULL, NULL);
    p->composed = false;
    uint64_t now = plat_now_ns();
    if (lg() && now - L.log_ns > 2000000000ull) {
        L.log_ns = now;
        LOG("[leiasr] 2 s: %llu woven, %llu not weavable, %llu waits for the GPU; %llu eye samples, %llu with a viewer, last left %d %d %d right %d %d %d mm\n",
            (unsigned long long)L.n_weaves, (unsigned long long)L.n_cannot, (unsigned long long)L.n_waits,
            (unsigned long long)atomic_exchange(&g_eye_samples, 0), (unsigned long long)atomic_exchange(&g_eye_seen, 0), atomic_load(&g_eye_mm[0]), atomic_load(&g_eye_mm[1]), atomic_load(&g_eye_mm[2]),
            atomic_load(&g_eye_mm[3]), atomic_load(&g_eye_mm[4]), atomic_load(&g_eye_mm[5]));
        L.n_weaves = L.n_cannot = L.n_waits = 0;
    }
}
#endif
