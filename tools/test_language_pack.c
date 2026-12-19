#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "language_pack.h"
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir(p, 0700)
#endif

static void put(const char *path) {
    FILE *f = fopen(path, "wb");
    assert(f);
    fputs("fixture", f);
    fclose(f);
}

int main(void) {
    char path[128];
    assert(!make_dir("languages"));
    assert(!make_dir("languages/ar"));
    assert(!make_dir("languages/ar/romfs"));
    put("languages/ar/romfs/test");
    language_pack_select("ar");
    assert(!language_pack_arabic());
    put("languages/ar/font.ttf");
    language_pack_select("ar");
    assert(!language_pack_arabic());
    assert(!make_dir("languages/ar/romfs/regionUS"));
    assert(!make_dir("languages/ar/romfs/regionUS/USen"));
    assert(!make_dir("languages/ar/romfs/regionUS/USen/message"));
    put("languages/ar/romfs/regionUS/USen/message/System.msbt");
    language_pack_select("en-US");
    assert(!language_pack_file("romfs/test", path, sizeof path));
    language_pack_select("ar");
    assert(language_pack_arabic());
    assert(language_pack_file("romfs/test", path, sizeof path));
    assert(!strcmp(path, "languages/ar/romfs/test"));
    assert(!language_pack_file("romfs/test", path, 8));
    assert(!language_pack_file("romfs/../font.ttf", path, sizeof path));
    assert(!language_pack_file("romfs", path, sizeof path));
    assert(!language_pack_file("missing", path, sizeof path));
    language_pack_select("ja");
    assert(!language_pack_arabic() && !language_pack_file("font.ttf", path, sizeof path));
    return 0;
}
