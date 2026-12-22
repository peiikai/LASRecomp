// opendir / readdir / closedir (and rewinddir, telldir, seekdir) for every folder listing in the runtime: include this
// instead of <dirent.h>. Elsewhere it is <dirent.h> itself; on Windows the same calls go to the functions below.
//
// Why: mingw-w64's readdir keeps a name in 260 bytes. Under the app's UTF-8 code page (windows.manifest) a name of
// more than 259 UTF-8 bytes, which Windows allows (255 UTF-16 units: 90 Japanese characters are 270 bytes), made the
// C library end the program from inside readdir (0xC0000409). Here a folder is read in UTF-16 (_wfindfirst64, a name
// in 260 units) and each name given as UTF-8 in a buffer that holds the longest one (255 units: 765 bytes).
// Header-only and without <windows.h> (its IN / OUT / near / far macros would reach every file that includes this);
// the UTF-8 <-> UTF-16 conversion is done here.
#pragma once
#include <dirent.h>
#ifdef _WIN32
#include <errno.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wchar.h>

struct plat_dirent {
    char d_name[1024];
};
typedef struct {
    intptr_t h;                // _wfindfirst64's handle, -1 at the end
    struct _wfinddata64_t fd;  // the entry readdir gives next (when have)
    int have;
    long pos;                  // entries given since the start (telldir)
    struct plat_dirent ent;
    wchar_t pat[1];            // "<path>\*" (allocated with the struct)
} plat_DIR;

// UTF-8 -> UTF-16 (NUL-terminated); false if it doesn't fit or isn't UTF-8
static inline int plat_utf8_to_utf16(const char *s, wchar_t *out, size_t cap) {
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p) {
        uint32_t c = *p++;
        int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0) return 0;
        if (more) c &= 0x3F >> more;
        for (int i = 0; i < more; i++) {
            if ((*p & 0xC0) != 0x80) return 0;
            c = c << 6 | (*p++ & 0x3F);
        }
        if ((more == 1 && c < 0x80) || (more == 2 && c < 0x800) || (more == 3 && (c < 0x10000 || c > 0x10FFFF)) ||
            (c >= 0xD800 && c <= 0xDFFF))
            return 0;
        if (c >= 0x10000) {
            if (n + 2 >= cap) return 0;
            c -= 0x10000;
            out[n++] = (wchar_t)(0xD800 | c >> 10);
            out[n++] = (wchar_t)(0xDC00 | (c & 0x3FF));
        } else {
            if (n + 1 >= cap) return 0;
            out[n++] = (wchar_t)c;
        }
    }
    if (n >= cap) return 0;
    out[n] = 0;
    return 1;
}

// UTF-16 -> UTF-8 (NUL-terminated); false if it doesn't fit or has a lone surrogate (no UTF-8 form: such a name
// couldn't be opened by its UTF-8 path either)
static inline int plat_utf16_to_utf8(const wchar_t *w, char *out, size_t cap) {
    size_t n = 0;
    for (; *w; w++) {
        uint32_t c = (uint16_t)*w;
        if (c >= 0xD800 && c <= 0xDBFF) {
            uint32_t lo = (uint16_t)w[1];
            if (lo < 0xDC00 || lo > 0xDFFF) return 0;
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            w++;
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            return 0;
        }
        int len = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (n + len >= cap) return 0;
        if (len == 1) out[n++] = (char)c;
        else {
            out[n++] = (char)((len == 2 ? 0xC0 : len == 3 ? 0xE0 : 0xF0) | c >> (6 * (len - 1)));
            for (int i = len - 2; i >= 0; i--) out[n++] = (char)(0x80 | ((c >> (6 * i)) & 0x3F));
        }
    }
    out[n] = 0;
    return 1;
}

static inline int plat_dir_first(plat_DIR *d) {
    d->h = _wfindfirst64(d->pat, &d->fd);
    d->have = d->h != -1;
    d->pos = 0;
    return d->have;
}

static inline plat_DIR *plat_opendir(const char *path) {
    if (!path || !*path) { errno = ENOENT; return NULL; }
    size_t cap = strlen(path) + 3;  // (UTF-16 units never outnumber UTF-8 bytes) + "\*"
    plat_DIR *d = (plat_DIR *)malloc(sizeof *d + cap * sizeof(wchar_t));
    if (!d) { errno = ENOMEM; return NULL; }
    if (!plat_utf8_to_utf16(path, d->pat, cap)) { free(d); errno = ENOENT; return NULL; }
    size_t n = wcslen(d->pat);
    if (d->pat[n - 1] != L'/' && d->pat[n - 1] != L'\\') d->pat[n++] = L'\\';
    d->pat[n++] = L'*';
    d->pat[n] = 0;
    if (!plat_dir_first(d)) {  // (errno from _wfindfirst64: ENOENT for a missing folder or a file)
        int e = errno;
        // An empty drive root has no "." or "..": nothing found, yet a folder. "<path>\." is the folder itself (Win32
        // drops a trailing "\."), so a file or a missing path is still refused.
        struct _stat64 sb;
        d->pat[n - 1] = L'.';
        int empty_dir = e == ENOENT && !_wstat64(d->pat, &sb) && (sb.st_mode & _S_IFMT) == _S_IFDIR;
        d->pat[n - 1] = L'*';
        if (empty_dir) return d;  // (h -1, nothing to give; rewinddir looks again)
        free(d);
        errno = e;
        return NULL;
    }
    return d;
}

// (errno as it was at the end, as POSIX's readdir: _wfindnext64 sets ENOENT after the last entry)
static inline struct plat_dirent *plat_readdir(plat_DIR *d) {
    while (d->have) {
        int ok = plat_utf16_to_utf8(d->fd.name, d->ent.d_name, sizeof d->ent.d_name), e = errno;
        d->have = _wfindnext64(d->h, &d->fd) == 0;
        errno = e;
        if (ok) {
            d->pos++;
            return &d->ent;
        }
    }
    return NULL;
}

static inline int plat_closedir(plat_DIR *d) {
    if (!d) { errno = EBADF; return -1; }
    if (d->h != -1) _findclose(d->h);
    free(d);
    return 0;
}

static inline void plat_rewinddir(plat_DIR *d) {
    if (d->h != -1) _findclose(d->h);
    plat_dir_first(d);
}

static inline long plat_telldir(plat_DIR *d) { return d->pos; }

static inline void plat_seekdir(plat_DIR *d, long pos) {
    plat_rewinddir(d);
    while (d->pos < pos && plat_readdir(d)) {}
}

// (the functions as function-like macros: only a call is renamed, not another use of the name, such as C++'s
// std::ios_base::seekdir in a file that includes <iostream> after this)
#define DIR plat_DIR
#define dirent plat_dirent
#define opendir(p) plat_opendir(p)
#define readdir(d) plat_readdir(d)
#define closedir(d) plat_closedir(d)
#define rewinddir(d) plat_rewinddir(d)
#define telldir(d) plat_telldir(d)
#define seekdir(d, pos) plat_seekdir(d, pos)
#endif
