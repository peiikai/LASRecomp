#include "language_pack.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *pack;

bool language_pack_file(const char *relative, char *out, size_t cap) {
    if (!pack || !*relative || *relative == '/' || strpbrk(relative, ":\\") || strstr(relative, "..")) return false;
    int n = snprintf(out, cap, "languages/%s/%s", pack, relative);
    struct stat sb;
    return n > 0 && (size_t)n < cap && !stat(out, &sb) && S_ISREG(sb.st_mode) && sb.st_size > 0;
}

void language_pack_select(const char *code) {
    // Freeze the choice until restart. The UI can change language while the game still owns the old glyph cache.
    pack = !strcmp(code, "ar") ? "ar" : NULL;
    char path[128];
    // Both full and text-only packs replace the US English system messages.
    if (pack && (!language_pack_file("font.ttf", path, sizeof path) ||
                 !language_pack_file("romfs/regionUS/USen/message/System.msbt", path, sizeof path)))
        pack = NULL;
}

bool language_pack_arabic(void) { return pack && !strcmp(pack, "ar"); }
