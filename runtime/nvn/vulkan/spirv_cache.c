// Tidying of the SPIR-V disk cache (spirv_cache.h).
//
// Why: shaders.c keeps each compiled shader as cache/spirv/<hash of its GLSL>.spv. Another translator makes other
// GLSL, so other hashes, and the old files were never read again but stayed: the folder grew with every update
// (issue #1100). The first start with another translator empties it; that start translates its shaders anew anyway.
// The tag (shader_translator_tag) has no build version: a release that leaves the translator alone makes the same
// GLSL, so its files are still exact hits and are kept. No GPU either: the file names already cover what differs
// between GPUs (Vulkan version, optimisation, Android's demote rewrite).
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

// <16 hex digits>.spv (shaders.c cache_store), or <that>.<hex>: a store cut off before its rename. Nothing else.
static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }
static int ours(const char *name) {
    for (int i = 0; i < 16; i++)
        if (!is_hex(name[i])) return 0;
    if (strncmp(name + 16, ".spv", 4)) return 0;
    const char *s = name + 20;
    if (!*s) return 1;
    if (*s++ != '.' || !*s) return 0;
    for (; *s; s++)
        if (!is_hex(*s)) return 0;
    return 1;
}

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
            if (!ours(e->d_name)) continue;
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
