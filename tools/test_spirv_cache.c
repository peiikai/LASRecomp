// The SPIR-V disk cache's tidying (runtime/nvn/vulkan/spirv_cache.c, issue #1100): the same translator keeps
// cache/spirv, another one empties it (<16 hex>.spv files and interrupted stores only, nothing with another name), and
// a missing tag or folder counts as another translator without losing what the first start then stores.
// Usage: test-spirv-cache <scratch folder> (created; the test works inside it)
#undef NDEBUG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define chdir _chdir
#define mkdir(p, m) _mkdir(p)
#else
#include <unistd.h>
#endif

#include "../runtime/nvn/vulkan/spirv_cache.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); g_fail = 1; } } while (0)

static void put(const char *p, const char *s) {
    FILE *f = fopen(p, "wb");
    if (!f) { fprintf(stderr, "can't write %s\n", p); exit(2); }
    fputs(s, f);
    fclose(f);
}
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int tag_is(const char *s) {
    char have[256] = "";
    FILE *f = fopen("cache/spirv.tag", "rb");
    if (!f) return 0;
    have[fread(have, 1, sizeof have - 1, f)] = 0;
    fclose(f);
    return !strcmp(have, s);
}
static void fill(void) {
    put("cache/spirv/0123456789abcdef.spv", "old");
    put("cache/spirv/fedcba9876543210.spv", "old");
    put("cache/spirv/0011223344556677.spv.7ff3a0", "cut-off store");
    put("cache/spirv/notes.txt", "not ours");
    put("cache/spirv/notes.spv.txt", "not ours");
    put("cache/spirv/0123456789abcdef.spv.bak", "not ours");
    put("cache/spirv/0123456789abcdeg.spv", "not ours");
    put("cache/spirv/abc.spv", "not ours");
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <scratch folder>\n", argv[0]); return 2; }
    mkdir(argv[1], 0755);
    if (chdir(argv[1])) { fprintf(stderr, "can't enter %s\n", argv[1]); return 2; }
    remove("cache/spirv.tag");
    const char *v1 = "translator abc cache 1 | spirv", *v2 = "translator def cache 1 | spirv";

    // a first start: no cache folder at all. The tag (and its folder) must exist afterwards, so the next start of the
    // same build keeps what this one stores.
    if (!exists("cache/spirv")) {
        int n = vk_spirv_cache_check("cache/spirv", v1);
        CHECK(n == 0, "fresh start removed %d", n);
        CHECK(tag_is(v1), "fresh start wrote no tag");
        CHECK(exists("cache/spirv"), "fresh start made no folder");
    }

    // an older install: files but no tag (every install from before this change) -> emptied, tagged
    mkdir("cache", 0755), mkdir("cache/spirv", 0755);
    remove("cache/spirv.tag");
    fill();
    int n = vk_spirv_cache_check("cache/spirv", v1);
    CHECK(n == 3, "missing tag: removed %d, want 3", n);
    CHECK(!exists("cache/spirv/0123456789abcdef.spv") && !exists("cache/spirv/0011223344556677.spv.7ff3a0"),
          "missing tag: old files left");
    CHECK(exists("cache/spirv/notes.txt") && exists("cache/spirv/notes.spv.txt") && exists("cache/spirv/0123456789abcdef.spv.bak")
          && exists("cache/spirv/0123456789abcdeg.spv") && exists("cache/spirv/abc.spv"),
          "missing tag: removed a file that isn't a shader");
    CHECK(tag_is(v1), "missing tag: tag not written");

    // the same build again -> nothing removed
    fill();
    n = vk_spirv_cache_check("cache/spirv", v1);
    CHECK(n == -1, "same build: got %d, want -1 (kept)", n);
    CHECK(exists("cache/spirv/0123456789abcdef.spv") && exists("cache/spirv/fedcba9876543210.spv"), "same build: files gone");

    // another build -> emptied, new tag; then kept again
    n = vk_spirv_cache_check("cache/spirv", v2);
    CHECK(n == 3, "new build: removed %d, want 3", n);
    CHECK(!exists("cache/spirv/0123456789abcdef.spv") && !exists("cache/spirv/fedcba9876543210.spv"), "new build: files left");
    CHECK(tag_is(v2), "new build: tag not updated");
    put("cache/spirv/aaaaaaaaaaaaaaaa.spv", "new");
    CHECK(vk_spirv_cache_check("cache/spirv", v2) == -1 && exists("cache/spirv/aaaaaaaaaaaaaaaa.spv"), "new build: second start lost files");

    // a tag cut off mid-write (or a tag of a longer build string) is another build
    put("cache/spirv.tag", "translator d");
    n = vk_spirv_cache_check("cache/spirv", v2);
    CHECK(n == 1 && tag_is(v2), "partial tag: got %d", n);

    puts(g_fail ? "spirv cache: FAILED" : "spirv cache: ok");
    return g_fail;
}
