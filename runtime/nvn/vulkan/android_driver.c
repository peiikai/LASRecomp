// Android: which Vulkan driver the backend uses. LARECOMP_VK_DRIVER=<path of a driver library in the app's internal
// storage> (the activity sets it from the player's driver package, e.g. Turnip): loaded through libadrenotools, in a
// linker namespace of its own (its hook libraries are in nativeLibraryDir, LARECOMP_NATIVE_LIB_DIR). Otherwise, or when
// that fails or offers no GPU, the system's driver. volk then takes every Vulkan function from it (device.c).
// From LASRecompAndroid by mamcjr (MIT). (Empty elsewhere: the desktop builds compile every file here.)
#ifdef __ANDROID__
#include <adrenotools/driver.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../settings.h"
#include "vk.h"
#include "vk_compat.h"

// Does this driver offer a GPU the backend can use at all (vk_compat.h vk_compat_usable)?
// (Turnip v26.0.0 R8, built for the A7xx: none on an Adreno 830 - the app stopped at "no Vulkan device" on every start,
// its settings out of reach.)
static bool driver_has_gpu(PFN_vkGetInstanceProcAddr gipa) {
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    if (!create) return false;
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    if (create(&ci, NULL, &inst) != VK_SUCCESS) return false;
    PFN_vkEnumeratePhysicalDevices enumerate = (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties props = (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    PFN_vkEnumerateDeviceExtensionProperties exts =
        (PFN_vkEnumerateDeviceExtensionProperties)gipa(inst, "vkEnumerateDeviceExtensionProperties");
    PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");
    bool ok = false;
    uint32_t n = 0;
    if (enumerate && props && enumerate(inst, &n, NULL) == VK_SUCCESS && n) {
        VkPhysicalDevice pd[8];
        if (n > 8) n = 8;
        if (enumerate(inst, &n, pd) >= 0)
            for (uint32_t i = 0; i < n && !ok; i++) {
                VkPhysicalDeviceProperties p;
                props(pd[i], &p);
                uint32_t ne = 0;
                VkExtensionProperties *ep = NULL;
                if (p.apiVersion < VK_API_VERSION_1_1 && exts && exts(pd[i], NULL, &ne, NULL) == VK_SUCCESS)
                    ep = calloc(ne ? ne : 1, sizeof *ep);
                if (!ep || exts(pd[i], NULL, &ne, ep) != VK_SUCCESS) ne = 0;
                ok = vk_compat_usable(p.apiVersion, ep, ne);
                free(ep);
            }
    }
    if (destroy) destroy(inst, NULL);
    return ok;
}

// Is the package's own library the one that runs? adrenotools gives a libvulkan either way: when the package's library
// can't be loaded, its hook opens the phone's driver instead and says so only in logcat; and one with the file name of
// the phone's driver (vulkan.adreno.so) gets the phone's, already loaded. A library that did load is mapped from its
// file, so once an instance was made (driver_has_gpu) it is in the process's memory map. (Not told by the driver's name:
// some packages are Qualcomm's own driver.) True when the map can't be read: the package keeps its name.
static bool package_mapped(const char *drv) {
    const char *file = strstr(drv, "/drivers/");  // (what comes before can be written another way: /data/data, /data/user/0)
    if (!file) file = drv;
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return true;
    char *line = NULL;
    size_t cap = 0;
    bool any = false, found = false;
    while (!found && getline(&line, &cap, f) > 0) {
        any = true;
        found = strstr(line, file) != NULL;
    }
    bool bad = ferror(f);
    free(line);
    fclose(f);
    return found || !any || bad;
}

// ---- the start check (issue #1097): a driver package that ends the app at its first frames, without a crash the
// runtime sees (a Turnip build on a Snapdragon 888 closed it right after the start screen's first frame, nothing in
// the log; every start the same, and the Settings rows that change the driver were out of reach). A file in internal
// storage names the package before it is loaded, and goes once the app has run START_OK_S seconds, went to the
// background, quit (the window's quit event, not every exit(): a driver can end the process with exit(), which runs
// atexit), or reported an error of its own (vk_android_start_ok); a restart by the app removes it too
// (LASRecompActivity.restartApp). Still there at the next start with the
// same package: the last start ended without a word - the driver error dialog, which can choose another package or
// the phone's own driver; "Try again" starts with this one anyway. <internal files>/driver_start_check.
#define START_OK_S 30
static char start_check[1024];
static atomic_bool start_armed;  // (the file is there: cleared once, from whichever thread gets there first)

void android_driver_dialog_retry(bool on);  // runtime/platform/android_storage.c: the dialog's Close is "Try again"
bool android_driver_error_dialog(const char *text);

void vk_android_start_ok(const char *why) {
    if (atomic_exchange(&start_armed, false) && !unlink(start_check)) LOG("[vk] driver start check cleared: %s\n", why);
}
static void *start_ok_later(void *arg) {
    (void)arg;
    sleep(START_OK_S);
    vk_android_start_ok("the driver package got through its start");
    return NULL;
}

static void start_check_begin(const char *drv) {
    const char *at = strstr(drv, "/drivers/");  // (<internal files>/drivers/<package>/<library>, LASRecompActivity.customDriver)
    if (!at || (size_t)snprintf(start_check, sizeof start_check, "%.*s/driver_start_check", (int)(at - drv), drv) >= sizeof start_check) {
        start_check[0] = 0;
        return;
    }
    char last[1024] = "";
    FILE *f = fopen(start_check, "r");
    if (f) {
        if (!fgets(last, sizeof last, f)) last[0] = 0;
        fclose(f);
    }
    if (!strcmp(last, drv)) {
        const char *pkg = at + strlen("/drivers/");
        char name[256], text[1024];
        const char *end = strchr(pkg, '/');
        snprintf(name, sizeof name, "%.*s", end ? (int)(end - pkg) : (int)strlen(pkg), pkg);
        LOG("[vk] driver %s: the last start with it ended without an error message - asking which driver to use\n", drv);
        snprintf(text, sizeof text,
                 "The app closed during its last start, while it used the graphics driver package \"%s\". That package%s "
                 "may not work on this phone.\n\nChoose another driver package, go back to the phone's own driver, or "
                 "try this one again.", name,
                 // (a switch the driver can't take ends the app the same way; the phone's own driver opens Settings again)
                 g_settings.driver_env[0] ? ", or the driver variables set in Settings > System," : "");
        android_driver_dialog_retry(true);
        android_driver_error_dialog(text);  // (returns on "Try again"; the other two start the app again)
        android_driver_dialog_retry(false);
    }
    f = fopen(start_check, "w");
    if (!f) { start_check[0] = 0; return; }
    fputs(drv, f);
    fclose(f);
    atomic_store(&start_armed, true);
    pthread_t t;
    if (!pthread_create(&t, NULL, start_ok_later, NULL)) pthread_detach(t);
}

// The driver package in use, always with a version to tell several apart; "" with the phone's own driver. The FPS overlay
// (menu.mm) and the Vulkan driver row (launcher.mm) show it. Its own name (LASRecompActivity.driverPackage: "Turnip
// v26.3.0-R6"); one without a version ("26.3") gets the driver's own after it, and without a name the GPU's comes first
// ("Turnip Adreno (TM) 740 - Mesa 26.3.0-devel").
const char *vk_driver_package(void) {
    const char *used = getenv("LARECOMP_VK_DRIVER_IN_USE"), *name = getenv("LARECOMP_VK_DRIVER_NAME");
    if (!used || !*used) return "";
    if (!name) name = "";
    for (const char *s = name; *s; s++)
        if (s[0] >= '0' && s[0] <= '9' && s[1] == '.' && s[2] >= '0' && s[2] <= '9') return name;
    if (!*name) name = vk_gpu_name();
    const char *info = vk_driver_info();
    int n = 0;  // (up to its details: "Mesa 26.3.0-devel (git-a995eaeda4)")
    while (n < 40 && (unsigned char)info[n] >= ' ' && (unsigned char)info[n] < 0x7f && info[n] != '(') n++;
    while (n && info[n - 1] == ' ') n--;
    static char text[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE + 64];
    if (!*name && !n) return used;  // (no device yet)
    snprintf(text, sizeof text, "%s%s%.*s", name, *name && n ? " - " : "", n, info);
    return text;
}

void vk_android_load(void) {
    void *lib = NULL;
    bool package = false;  // (the package's driver runs, not the phone's own)
    const char *drv = getenv("LARECOMP_VK_DRIVER"), *hooks = getenv("LARECOMP_NATIVE_LIB_DIR");
    if (drv && *drv && hooks && *hooks) {
        start_check_begin(drv);
        const char *slash = strrchr(drv, '/');
        char dir[1024];
        if (slash && (size_t)snprintf(dir, sizeof dir, "%.*s/", (int)(slash - drv), drv) < sizeof dir)
            lib = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, NULL, hooks, dir, slash + 1,
                                             NULL, NULL);
        LOG("[vk] driver %s: %s\n", drv, lib ? "loaded through adrenotools" : "FAILED, using the system driver");
        PFN_vkGetInstanceProcAddr g = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
        if (lib && (!g || !driver_has_gpu(g))) {
            LOG("[vk] driver %s: no GPU it supports here with Vulkan 1.3 (or 1.1 / 1.2 and the extensions) - using the system driver\n", drv);
            lib = NULL;  // (left loaded: a driver doesn't always unload cleanly)
        }
        package = lib && package_mapped(drv);
        if (lib && !package)  // (lib stays: it is the phone's driver already)
            LOG("[vk] driver %s: its library didn't load - the phone's own driver is in use\n", drv);
        if (!package) vk_android_start_ok("the system driver in use");  // (the system's driver after all: not the package's start)
    }
    // (what is in use, for the start screen's Graphics driver row: the package's library, or "" for the system's)
    setenv("LARECOMP_VK_DRIVER_IN_USE", package ? (strrchr(drv, '/') ? strrchr(drv, '/') + 1 : drv) : "", 1);
    if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) FATAL("no Vulkan driver: %s\n", dlerror());
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    if (!gipa) FATAL("the Vulkan driver has no vkGetInstanceProcAddr\n");
    volkInitializeCustom(gipa);
}
#endif
