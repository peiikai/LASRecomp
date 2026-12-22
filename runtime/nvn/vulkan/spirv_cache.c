// Tidying of the SPIR-V disk cache (spirv_cache.h).
//
// Why: shaders.c keeps each compiled shader as cache/spirv/<hash of its GLSL>.spv. Another version or translator
// makes other GLSL, so other hashes, and the old files were never read again but stayed: the folder grew with every
// update (issue #1100). The first start of another build empties it, as cache/vk_binaries is emptied (device.c
// pb_setup); that start compiles its shaders anyway. The tag has no GPU in it: the file names already cover what
// differs between GPUs (Vulkan version, optimisation, Android's demote rewrite).
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif
#include "../../platform/dirent_compat.h"  // (not <dirent.h>: long names on Windows)
#include "spirv_cache.h"

static int tag_matches(const char *path, const char *tag) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char have[1024];
    size_t got = fread(have, 1, sizeof have - 1, f);
    fclose(f);
    have[got] = 0;
    return !strcmp(have, tag);
}

int vk_spirv_cache_check(const char *dir, const char *tag) {
    char tag_path[600], p[1600];
    snprintf(tag_path, sizeof tag_path, "%s.tag", dir);
    if (tag_matches(tag_path, tag)) return -1;
    int n = 0;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            // <hash>.spv, and <hash>.spv.<x>: a store cut off before its rename (shaders.c cache_store)
            const char *s = strstr(e->d_name, ".spv");
            if (!s || (s[4] && s[4] != '.')) continue;
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            n += remove(p) == 0;
        }
        closedir(d);
    }
    // the tag last: if this start ends before it, the next one checks again. (A half-written tag only means one more
    // emptying, so no temp file.) Its folder is made first: without it a first start would write no tag, and the
    // next start would empty what that one had stored.
    snprintf(p, sizeof p, "%s", dir);
    for (char *c = p + 1; *c; c++)
        if (*c == '/') *c = 0, make_dir(p), *c = '/';
    make_dir(p);
    FILE *f = fopen(tag_path, "wb");
    if (f) {
        fwrite(tag, 1, strlen(tag), f);
        fclose(f);
    }
    return n;
}
