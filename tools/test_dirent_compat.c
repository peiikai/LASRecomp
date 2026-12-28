// Folder listings (runtime/platform/dirent_compat.h): on Windows, names longer than mingw's readdir can hold (more
// than 259 UTF-8 bytes) come back whole as UTF-8, and rewinddir / telldir / seekdir (runtime/services/fs.c
// GetEntryCount) keep their places. Elsewhere it is the system's <dirent.h>, checked the same way with short names.
// Usage: test-dirent-compat <scratch folder> (created and removed)
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../runtime/platform/dirent_compat.h"
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); g_fail = 1; } } while (0)

// n copies of s
static void repeat(char *out, const char *s, int n) {
    out[0] = 0;
    for (int i = 0; i < n; i++) strcat(out, s);
}

// The test exe has no UTF-8 manifest: on Windows its files are made through the wide functions.
static int make_dir(const char *p) {
#ifdef _WIN32
    wchar_t w[1024];
    return plat_utf8_to_utf16(p, w, 1024) ? _wmkdir(w) : -1;
#else
    return mkdir(p, 0755);
#endif
}
static int make_file(const char *p) {
#ifdef _WIN32
    wchar_t w[1024];
    FILE *f = plat_utf8_to_utf16(p, w, 1024) ? _wfopen(w, L"wb") : NULL;
#else
    FILE *f = fopen(p, "wb");
#endif
    if (!f) return -1;
    fclose(f);
    return 0;
}
static int remove_path(const char *p, int dir) {
#ifdef _WIN32
    wchar_t w[1024];
    if (!plat_utf8_to_utf16(p, w, 1024)) return -1;
    return dir ? _wrmdir(w) : _wremove(w);
#else
    return dir ? rmdir(p) : remove(p);
#endif
}

#define MAXN 8
static const char *g_names[MAXN];
static int g_n;

// Every expected name exactly once, "." and ".." aside; returns the count read
static int list_all(DIR *d, int seen[MAXN]) {
    memset(seen, 0, MAXN * sizeof *seen);
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        count++;
        int k = -1;
        for (int i = 0; i < g_n; i++)
            if (!strcmp(e->d_name, g_names[i])) k = i;
        CHECK(k >= 0, "unexpected name (%zu bytes)", strlen(e->d_name));
        if (k >= 0) seen[k]++;
    }
    return count;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <scratch folder>\n", argv[0]); return 2; }
    const char *root = argv[1];
    char jp[1024], cjk_dir[1024], emoji[1024], ascii[1024];
#ifdef _WIN32  // (a whole path stays under 260 UTF-16 units: the app isn't long-path aware, nor is this test)
    repeat(jp, "\xE3\x81\x82", 90);           // 90 x U+3042: 270 UTF-8 bytes (the #1082 crash in mingw's readdir)
    repeat(cjk_dir, "\xE6\xBC\xA2", 150);     // 150 x U+6F22: 450 bytes
    repeat(emoji, "\xF0\x9F\x8C\xB2", 50);    // 50 x U+1F332: surrogate pairs, 100 units, 200 bytes
    repeat(ascii, "a", 200);
#else  // (most file systems here take 255 bytes)
    repeat(jp, "\xE3\x81\x82", 80);
    repeat(cjk_dir, "\xE6\xBC\xA2", 60);
    repeat(emoji, "\xF0\x9F\x8C\xB2", 50);
    repeat(ascii, "a", 200);
#endif
    g_names[g_n++] = jp;
    g_names[g_n++] = cjk_dir;
    g_names[g_n++] = emoji;
    g_names[g_n++] = ascii;
    g_names[g_n++] = "plain.txt";

    // the conversions (Windows only; a no-op check elsewhere)
#ifdef _WIN32
    {
        wchar_t w[300];
        char back[1024];
        for (int i = 0; i < g_n; i++) {
            CHECK(plat_utf8_to_utf16(g_names[i], w, 300), "to UTF-16: name %d", i);
            CHECK(plat_utf16_to_utf8(w, back, sizeof back) && !strcmp(back, g_names[i]), "round trip: name %d", i);
        }
        CHECK(plat_utf8_to_utf16(emoji, w, 300) && wcslen(w) == 100, "emoji: 100 units");
        CHECK(!plat_utf8_to_utf16("\xC0\x80", w, 300), "overlong UTF-8 refused");
        CHECK(!plat_utf8_to_utf16("\xED\xA0\x80", w, 300), "UTF-8 surrogate refused");
        CHECK(!plat_utf8_to_utf16("\xE3\x81", w, 300), "cut-off UTF-8 refused");
        CHECK(!plat_utf8_to_utf16(jp, w, 90), "no room refused");
        wchar_t lone[] = {L'a', 0xD800, L'b', 0};
        CHECK(!plat_utf16_to_utf8(lone, back, sizeof back), "lone surrogate refused");
        CHECK(!plat_utf16_to_utf8(w, back, 10), "no room refused (UTF-8)");
    }
#endif

    CHECK(make_dir(root) == 0, "can't make %s (%d)", root, errno);
    char p[2048];
    for (int i = 0; i < g_n; i++) {
        snprintf(p, sizeof p, "%s/%s", root, g_names[i]);
        int r = g_names[i] == cjk_dir ? make_dir(p) : make_file(p);
        CHECK(r == 0, "can't make name %d (%d)", i, errno);
    }

    // a folder with names over 259 bytes: listed whole (mingw's readdir ended the program here)
    DIR *d = opendir(root);
    CHECK(d, "opendir failed (%d)", errno);
    if (d) {
        int seen[MAXN];
        CHECK(list_all(d, seen) == g_n, "count");
        for (int i = 0; i < g_n; i++) CHECK(seen[i] == 1, "name %d seen %d times", i, seen[i]);
        CHECK(!readdir(d), "readdir after the end gives NULL");
        rewinddir(d);  // (the end of a folder leaves errno alone, as POSIX's readdir)
        errno = 0;
        while (readdir(d)) {}
        CHECK(errno == 0, "errno %d after the last entry", errno);

        // rewinddir, then telldir / seekdir as fs.c's GetEntryCount uses them
        rewinddir(d);
        struct dirent *e = readdir(d);
        CHECK(e, "readdir after rewinddir");
        char first[1024];
        snprintf(first, sizeof first, "%s", e ? e->d_name : "");
        long pos = telldir(d);
        e = readdir(d);
        char second[1024];
        snprintf(second, sizeof second, "%s", e ? e->d_name : "");
        seekdir(d, pos);
        e = readdir(d);
        CHECK(e && !strcmp(e->d_name, second), "seekdir back to the second entry");
#ifndef __APPLE__  // (Apple's rewinddir forgets earlier telldir positions)
        rewinddir(d);
        list_all(d, seen);
        seekdir(d, pos);
        e = readdir(d);
        CHECK(e && !strcmp(e->d_name, second), "seekdir back to the second entry after a rewinddir");
#endif
        CHECK(strcmp(first, second), "first and second differ");
        closedir(d);
    }

    // the same with a trailing separator, and inside the longest-named folder
    snprintf(p, sizeof p, "%s/", root);
    d = opendir(p);
    CHECK(d, "opendir with a trailing / failed (%d)", errno);
    if (d) closedir(d);
    snprintf(p, sizeof p, "%s/%s", root, cjk_dir);
    d = opendir(p);
    CHECK(d, "opendir of the long-named folder failed (%d)", errno);
    if (d) {
        int n = 0;
        for (struct dirent *e; (e = readdir(d));) n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
        CHECK(n == 0, "the long-named folder is empty (%d)", n);
        closedir(d);
    }

    // a missing folder and a file: NULL
    snprintf(p, sizeof p, "%s/missing", root);
    errno = 0;
    CHECK(!opendir(p) && errno, "missing folder: NULL with errno");
    snprintf(p, sizeof p, "%s/plain.txt", root);
    CHECK(!opendir(p), "a file: NULL");

    for (int i = 0; i < g_n; i++) {
        snprintf(p, sizeof p, "%s/%s", root, g_names[i]);
        CHECK(remove_path(p, g_names[i] == cjk_dir) == 0, "can't remove name %d", i);
    }
    CHECK(remove_path(root, 1) == 0, "can't remove %s", root);
    if (!g_fail) printf("dirent_compat: OK (%d names)\n", g_n);
    return g_fail;
}
