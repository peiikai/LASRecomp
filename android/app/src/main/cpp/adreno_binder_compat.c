// Recent Qualcomm driver packages (891.x) on Android 15 and older. Built into libadrenotools' hook_impl (CMakeLists.txt),
// which it loads into the driver's own linker namespace before the driver.
//
// A helper library in those packages imports AIBinder_Class_setTransactionCodeToFunctionNameMap, new in Android 16's
// libbinder_ndk.so. On an older Android the linker can't find it, the driver doesn't load, and the phone's own runs
// instead. hook_impl is linked with -z global, so the driver's libraries find the function here: it hands over to the
// system's where there is one. Elsewhere it does nothing, which loses only the names of a Binder interface's calls in
// system traces; the calls themselves don't use it.
//
// The cause is from igawa6's notes in peanuts-native; the code is from LASRecompAndroid by mamcjr (MIT).
#include <dlfcn.h>
#include <stddef.h>

typedef struct AIBinder_Class AIBinder_Class;
typedef void (*set_map_fn)(AIBinder_Class *, const char **, size_t);

__attribute__((visibility("default"))) void AIBinder_Class_setTransactionCodeToFunctionNameMap(
    AIBinder_Class *clazz, const char **names, size_t length) {
    void *h = dlopen("libbinder_ndk.so", RTLD_NOW);
    set_map_fn f = h ? (set_map_fn)dlsym(h, "AIBinder_Class_setTransactionCodeToFunctionNameMap") : NULL;
    if (f && f != AIBinder_Class_setTransactionCodeToFunctionNameMap) f(clazz, names, length);
}
