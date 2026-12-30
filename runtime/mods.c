// Mods: the list on the start screen and the files the game reads from them (runtime/mods.h).
#include "mods.h"

#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../third_party/yyjson/yyjson.h"
#include "i18n_mark.h"  // (the reasons below: shown on the Mods page in the menus' language)
#include "platform.h"  // (Windows: win_compat.h's mkdir)
#include "rt.h"
#include "zipfile.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static Mod *g_mods;
static int g_nmods;
static char g_game[32];  // the game's release ("1.0.1"); "" not known

// A folder's names, one at a time ("." and ".." too). Windows: read in UTF-16 and given as UTF-8. mingw's readdir
// holds a name in 260 bytes, and under the UTF-8 manifest a longer one (90 Japanese characters: 270 bytes, a name
// Windows takes) made the C library end the program from inside readdir.
#ifdef _WIN32
// A listing entry that redirects (never followed): a reparse point whose tag says it names another place (the
// name-surrogate bit: junctions, symbolic links...), or that gives no tag (some network shares), or any folder with a
// reparse point but a cloud one (OneDrive's files on demand are real). A file with a tag that doesn't redirect (Data
// Deduplication, HSM, Azure File Sync, WOF) is a real file and is read. Folders are judged as platform/windows.c
// remove_tree_w deletes them: what's walked as a folder is removed as one.
static bool win_is_link(DWORD attr, DWORD tag) {
    if (!(attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    bool cloud = (tag & 0xFFFF0FFF) == 0x9000001A;
    return (tag & 0x20000000) || tag == 0 || ((attr & FILE_ATTRIBUTE_DIRECTORY) && !cloud);
}
#endif

typedef struct {
#ifdef _WIN32
    HANDLE h;
    WIN32_FIND_DATAW fd;
    bool more;
    bool link;  // the last name given is a junction or a symbolic link
#else
    DIR *d;
#endif
    char name[1024];  // (a name is at most 255 UTF-16 units: 765 bytes)
} ModDir;
static bool dir_open(ModDir *d, const char *path) {
#ifdef _WIN32
    wchar_t w[2048];
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 2048 - 3);
    if (n <= 1) return false;
    wcscpy(w + n - 1, L"\\*");
    d->h = FindFirstFileExW(w, FindExInfoBasic, &d->fd, FindExSearchNameMatch, NULL, 0);
    d->more = d->h != INVALID_HANDLE_VALUE;
    return d->more;
#else
    return (d->d = opendir(path)) != NULL;
#endif
}
static const char *dir_next(ModDir *d) {
#ifdef _WIN32
    while (d->more) {
        int ok = WideCharToMultiByte(CP_UTF8, 0, d->fd.cFileName, -1, d->name, sizeof d->name, NULL, NULL);
        d->link = win_is_link(d->fd.dwFileAttributes, d->fd.dwReserved0);
        d->more = FindNextFileW(d->h, &d->fd);
        if (ok > 1) return d->name;
    }
    return NULL;
#else
    struct dirent *e = readdir(d->d);
    if (!e) return NULL;
    snprintf(d->name, sizeof d->name, "%s", e->d_name);
    return d->name;
#endif
}
static void dir_close(ModDir *d) {
#ifdef _WIN32
    if (d->h != INVALID_HANDLE_VALUE) FindClose(d->h);
#else
    closedir(d->d);
#endif
}

// the name dir_next just gave (at path) is a link: a junction or symbolic link (Windows: by its reparse tag, read with
// the listing), a symbolic link elsewhere. Links in a mod are never followed: one could reach anywhere (C:\, ~)
static bool entry_is_link(const ModDir *d, const char *path) {
#ifdef _WIN32
    (void)path;
    return d->link;
#else
    (void)d;
    struct stat sb;
    return lstat(path, &sb) == 0 && S_ISLNK(sb.st_mode);
#endif
}
// logged once per path, not at every scan (the Mods page scans at every change)
// (the first 64; past them one line says more were skipped. Locked: Add mod...'s worker thread looks for a mod's romfs
// (find_named) while the start screen scans)
static void log_link(const char *path) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static char *seen[64];
    static int n;
    static bool capped;
    pthread_mutex_lock(&lock);
    bool known = false;
    for (int i = 0; i < n && !known; i++) known = !strcmp(seen[i], path);
    if (!known && n < 64) {
        char *c = strdup(path);
        if (c) seen[n++] = c;
        LOG("[mods] a link, skipped: %s\n", path);
    } else if (!known && !capped) capped = true, LOG("[mods] more links skipped (not listed)\n");
    pthread_mutex_unlock(&lock);
}

static bool is_dir(const char *p) {
    struct stat sb;
    return stat(p, &sb) == 0 && S_ISDIR(sb.st_mode);
}

static bool same_ci(const char *a, const char *b);
// Windows' reserved device names, with or without an extension (CON, NUL, COM1...): the first len bytes of s, before
// its first '.', spaces at the end not counted (Windows drops them too)
static bool is_device(const char *s, size_t len) {
    // (COM0 / LPT0 and the superscript digits ¹ ² ³ too: Windows reserves them; CONIN$ / CONOUT$, the console)
    static const char *const dev[] = {"con", "prn", "aux", "nul", "com0", "com1", "com2", "com3", "com4", "com5", "com6",
                                      "com7", "com8", "com9", "com\xC2\xB9", "com\xC2\xB2", "com\xC2\xB3", "lpt0", "lpt1",
                                      "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9", "lpt\xC2\xB9",
                                      "lpt\xC2\xB2", "lpt\xC2\xB3", "conin$", "conout$"};
    while (len && s[len - 1] == ' ') len--;
    char base[12];
    if (len >= sizeof base) return false;
    memcpy(base, s, len), base[len] = 0;
    for (size_t k = 0; k < sizeof dev / sizeof *dev; k++)
        if (same_ci(base, dev[k])) return true;
    return false;
}
static bool same_ci(const char *a, const char *b) {  // (ASCII, case ignored: strcasecmp isn't on Windows)
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

// src into dst, cut at a whole UTF-8 character when it doesn't fit (a cut inside one makes the text invalid: macOS's
// crash alert came up blank for one)
static void copy_utf8(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xC0) == 0x80) n--;  // (back to the start of the character cut)
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

// ------------------------------------------------------------------ a mod's files
typedef struct { char **v; int n, cap; } Names;
static void names_add(Names *s, const char *x) {
    if (s->n == s->cap) s->v = realloc(s->v, sizeof *s->v * (s->cap = s->cap ? s->cap * 2 : 256));
    s->v[s->n++] = strdup(x);
}
static void names_free(Names *s) {
    for (int i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    memset(s, 0, sizeof *s);
}
static int str_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static bool names_has(const Names *s, const char *x) { return bsearch(&x, s->v, s->n, sizeof *s->v, str_cmp) != NULL; }

// ---- language mods: the game's language folders (regionXX/<folder>/message) and the codes the game is told
static const char *const k_lang_folders[][2] = {
    {"USen", "en-US"}, {"EUen", "en-GB"}, {"USes", "es-419"}, {"EUes", "es"}, {"USfr", "fr-CA"}, {"EUfr", "fr"},
    {"EUde", "de"},    {"EUit", "it"},    {"EUnl", "nl"},     {"EUru", "ru"}, {"JPja", "ja"},    {"KRkr", "ko"},
    {"CNch", "zh-Hans"}, {"TWch", "zh-Hant"}};
#define N_LANG_FOLDERS (int)(sizeof k_lang_folders / sizeof *k_lang_folders)
const char *mods_language_folder(const char *code) {
    for (int k = 0; code && k < N_LANG_FOLDERS; k++)
        if (!strcmp(k_lang_folders[k][1], code)) return k_lang_folders[k][0];
    return NULL;
}
const char *mods_language_code(const char *folder) {
    for (int k = 0; folder && k < N_LANG_FOLDERS; k++)
        if (!strcmp(k_lang_folders[k][0], folder)) return k_lang_folders[k][1];
    return NULL;
}

bool (*mods_language_checker)(const Mod *m, ModsLangCheck *out);

// every file under root/rel, as paths relative to root ("region_common/ui/x.bfres"). Links in it are passed over (a
// link in a mod could reach anywhere: a junction to C:\ was walked 16 folders deep at every scan, and its files taken
// as the mod's); a file that can't be read is logged, not dropped silently.
static void walk(const char *root, const char *rel, Names *out, int depth) {
    char p[1400];
    snprintf(p, sizeof p, "%s%s%s", root, rel[0] ? "/" : "", rel);
    ModDir d;
    if (!dir_open(&d, p)) return;
    for (const char *nm; (nm = dir_next(&d));) {
        if (nm[0] == '.') continue;  // (".", "..", and the hidden files Finder and Explorer leave)
        char r2[1024], h2[1400];
        if ((size_t)snprintf(r2, sizeof r2, "%s%s%s", rel, rel[0] ? "/" : "", nm) >= sizeof r2 ||
            (size_t)snprintf(h2, sizeof h2, "%s/%s", root, r2) >= sizeof h2) {
            LOG("[mods] path too long, skipped: %s/%s/%s\n", root, rel, nm);
            continue;
        }
        struct stat sb;
#ifdef _WIN32
        if (d.link) { log_link(h2); continue; }
        int r = stat(h2, &sb);
#else
        int r = lstat(h2, &sb);  // (one call: a link is passed over, anything else read from it)
        if (!r && S_ISLNK(sb.st_mode)) { log_link(h2); continue; }
#endif
        if (r) { LOG("[mods] can't read %s (%s), skipped\n", h2, strerror(errno)); continue; }
        if (S_ISDIR(sb.st_mode)) { if (depth < 16) walk(root, r2, out, depth + 1); }
        else if (S_ISREG(sb.st_mode)) names_add(out, r2);
    }
    dir_close(&d);
}
static void mod_files(const Mod *m, Names *out) {
    memset(out, 0, sizeof *out);
    if (m->romfs[0]) walk(m->romfs, "", out, 0);
    if (out->n) qsort(out->v, out->n, sizeof *out->v, str_cmp);
}

// A mod's romfs folder: dir/romfs, or one a few folders down - mods made for emulators come in their folder layouts
// (atmosphere/contents/<program ID>/romfs, or a folder named after the mod around it). The shallowest one, its name
// in any case (Windows and macOS ignore case, Linux and Android don't: the same mod finds the same folder on each).
static bool find_named(const char *dir, const char *name, char *out, size_t cap) {
    Names level = {0}, next = {0};
    names_add(&level, dir);
    bool found = false;
    for (int depth = 0; depth <= 4 && level.n && !found; depth++) {
        if (level.n > 1) qsort(level.v, level.n, sizeof *level.v, str_cmp);  // (the same pick in any readdir order)
        for (int i = 0; i < level.n && !found; i++) {
            ModDir d;
            bool opened = dir_open(&d, level.v[i]);
            Names hits = {0};
            for (const char *nm; opened && (nm = dir_next(&d));) {
                if (nm[0] == '.') continue;
                char p[1400];
                if (!strcmp(nm, "__MACOSX")) continue;  // (a Mac zip's ._ copies: every file there is skipped)
                if ((size_t)snprintf(p, sizeof p, "%s/%s", level.v[i], nm) >= sizeof p) continue;
                // (a link isn't searched or picked: a romfs that is a junction to C:\ was walked 16 deep at every
                // scan; the mod's own folder in mods/ may be one - a mod moved to another drive)
                if (entry_is_link(&d, p)) { log_link(p); continue; }
                if (!is_dir(p)) continue;
                if (same_ci(nm, name)) names_add(&hits, p);
                else if (depth < 4) names_add(&next, p);
            }
            if (opened) dir_close(&d);
            if (hits.n) {
                qsort(hits.v, hits.n, sizeof *hits.v, str_cmp);
                found = strlen(hits.v[0]) < cap;
                if (found) snprintf(out, cap, "%s", hits.v[0]);
            }
            names_free(&hits);
        }
        names_free(&level);
        level = next;
        memset(&next, 0, sizeof next);
    }
    names_free(&level);
    names_free(&next);
    return found;
}

// path's bytes, malloc'ed, if it's a regular file (not a link, FIFO or device) of at most max bytes. false: absent
// (len 0) or refused (len 1).
bool mods_read_small_file(const char *path, size_t max, char **out, size_t *len) {
    *out = NULL, *len = 0;
#ifdef _WIN32
    wchar_t w[2048];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 2048) <= 0) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(w, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || win_is_link(fd.dwFileAttributes, fd.dwReserved0) || size > max) {
        *len = 1;
        return false;
    }
    // (there but not opened - antivirus or an indexer holding it just after an unpack: refused, not taken as absent,
    // or a mod for another game version would load with no "game" read)
    FILE *f = fopen(path, "rb");
    if (!f) { *len = 1; return false; }
#else
    // opened without following a link and without waiting (a FIFO), then checked on what was opened: nothing can be
    // swapped in between
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) { *len = errno == ENOENT ? 0 : 1; return false; }
    struct stat sb;
    if (fstat(fd, &sb) || !S_ISREG(sb.st_mode) || (uint64_t)sb.st_size > max) { close(fd); *len = 1; return false; }
    uint64_t size = (uint64_t)sb.st_size;
    FILE *f = fdopen(fd, "rb");
    if (!f) { close(fd); *len = 1; return false; }
#endif
    char *buf = malloc((size_t)size + 1);
    size_t n = buf ? fread(buf, 1, (size_t)size + 1, f) : 0;
    fclose(f);
    if (!buf || n > size) { free(buf); *len = 1; return false; }  // (changed since: refused all the same)
    *out = buf, *len = n;
    if (!n) { free(buf), *out = NULL, *len = 1; return false; }  // (empty: no mod.json to read, said as unreadable)
    return true;
}

static void read_json(Mod *m, const char *dir) {
    char p[1400];
    snprintf(p, sizeof p, "%s/mod.json", dir);
    // a plain file only, and a small one: read at every scan, on or off. A link (to /dev/zero), a FIFO (its open
    // waits forever) or a huge file would hang or fill memory at the start screen and the game's start.
    char *text = NULL;
    size_t len = 0;
    if (!mods_read_small_file(p, 1 << 20, &text, &len)) {
        if (len) m->bad_json = true, LOG("[mods] %s/mod.json: not read (empty, locked, or not a plain file under 1 MB)\n", m->id);
        return;
    }
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_opts(text, len, YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_COMMENTS, NULL, &err);
    free(text);
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    if (!yyjson_is_obj(root)) {
        m->bad_json = true;
        LOG("[mods] %s/mod.json: %s\n", m->id, doc ? "not an object" : err.msg);
        yyjson_doc_free(doc);
        return;
    }
    struct { const char *key; char *dst; size_t cap; } strs[] = {
        {"name", m->name, sizeof m->name}, {"version", m->version, sizeof m->version},
        {"author", m->author, sizeof m->author}, {"description", m->desc, sizeof m->desc}};
    for (size_t k = 0; k < sizeof strs / sizeof *strs; k++) {
        const char *s = yyjson_get_str(yyjson_obj_get(root, strs[k].key));
        if (s && s[0]) copy_utf8(strs[k].dst, strs[k].cap, s);
    }
    m->gameplay = yyjson_get_bool(yyjson_obj_get(root, "gameplay"));
    yyjson_val *lang = yyjson_obj_get(root, "language");
    if (yyjson_is_str(lang)) copy_utf8(m->lang_name, sizeof m->lang_name, yyjson_get_str(lang));
    yyjson_val *games = yyjson_obj_get(root, "game");
    if (yyjson_is_str(games)) copy_utf8(m->games, sizeof m->games, yyjson_get_str(games));
    else if (yyjson_is_arr(games)) {
        size_t i, n;
        yyjson_val *g;
        yyjson_arr_foreach(games, i, n, g) {
            if (!yyjson_is_str(g)) continue;
            size_t l = strlen(m->games);
            if (l + 3 + strlen(yyjson_get_str(g)) >= sizeof m->games) break;  // (whole entries only)
            snprintf(m->games + l, sizeof m->games - l, "%s%s", l ? ", " : "", yyjson_get_str(g));
        }
    }
    yyjson_doc_free(doc);
}

static void read_mod(Mod *m, const char *id) {
    memset(m, 0, sizeof *m);
    snprintf(m->id, sizeof m->id, "%s", id);  // (fits: mods_scan passes over longer names)
    copy_utf8(m->name, sizeof m->name, id);
    char dir[1100], p[1400];
    snprintf(dir, sizeof dir, MODS_DIR "/%s", id);
    read_json(m, dir);
    if (!find_named(dir, "romfs", m->romfs, sizeof m->romfs)) m->romfs[0] = 0;
    m->exefs = find_named(dir, "exefs", p, sizeof p) || find_named(dir, "exefs_patches", p, sizeof p);
    m->on = true;
}

// ------------------------------------------------------------------ the list
static void write_order(void) {
    mkdir(MODS_DIR, 0755);
    FILE *f = fopen(MODS_DIR "/order.txt.tmp", "w");
    if (!f) return;
    for (int i = 0; i < g_nmods; i++) fprintf(f, "%c%s\n", g_mods[i].on ? '+' : '-', g_mods[i].id);
    bool ok = fclose(f) == 0;
    if (ok) plat_replace_file(MODS_DIR "/order.txt.tmp", MODS_DIR "/order.txt");
}

void mods_set_game(const char *release) { snprintf(g_game, sizeof g_game, "%s", release ? release : ""); }

// a mod the game gets files from when it's on: its mod.json read (one that couldn't be - locked, too big, broken - may
// name game versions it isn't for: it's never loaded) and made for this game version (from the ReTri port, #319)
bool mods_usable(const Mod *m) { return !m->bad_json && mods_game_ok(m); }

bool mods_game_ok(const Mod *m) {
    if (!m->games[0] || !g_game[0]) return true;
    // ("1.0.1, 1.1.0": each entry against the release, whole words only - "1.0.1" isn't "1.0.10")
    size_t gl = strlen(g_game);
    for (const char *s = m->games; (s = strstr(s, g_game)); s += gl) {
        bool start = s == m->games || s[-1] == ' ' || s[-1] == ',';
        bool end = !s[gl] || s[gl] == ',' || s[gl] == ' ';
        if (start && end) return true;
    }
    return false;
}

void mods_each_file(const Mod *m, void (*fn)(const char *rel, void *ctx), void *ctx) {
    Names fs;
    mod_files(m, &fs);
    for (int k = 0; k < fs.n; k++) fn(fs.v[k], ctx);
    names_free(&fs);
}

// ---- a language mod's language, folder and font, from its files
static bool ends_ci(const char *s, const char *end) {
    size_t a = strlen(s), b = strlen(end);
    return a >= b && same_ci(s + a - b, end);
}
// Whether it's a language mod, its language and folder. A translation, not a mod that edits a few lines: mod.json names
// its language, or its message files cover about half of one language's at least (the game has 11 to 13 per
// folder) and no other language's (a US / EU pair of one language counts as one: a pack often replaces both). A
// gameplay mod editing one German message, or a text fix in every language, stays an ordinary mod: it doesn't take
// the game's language from the player (Fable check of #1138). The folder: the one with most of its files (a tie: the
// first in k_lang_folders, US English before UK English).
#define LANG_MOD_MIN_FILES 6
static const char *lang_family(const char *code) {  // ("en-US" and "en-GB": "en"; "zh-Hans" stays itself)
    static char f[8];
    snprintf(f, sizeof f, "%s", code);
    if (strncmp(f, "zh", 2)) f[strcspn(f, "-")] = 0;
    return f;
}
static void detect_language(Mod *m, const Names *files) {
    int count[N_LANG_FOLDERS] = {0}, first[N_LANG_FOLDERS], best = -1;
    for (int j = 0; j < N_LANG_FOLDERS; j++) first[j] = -1;
    for (int k = 0; k < files->n; k++) {
        const char *r = files->v[k], *a = strchr(r, '/'), *b = a ? strchr(a + 1, '/') : NULL;
        if (strncmp(r, "region", 6) || !b || strncmp(b, "/message/", 9) || !ends_ci(r, ".msbt")) continue;
        char folder[16];
        size_t n = (size_t)(b - a - 1);
        if (n >= sizeof folder) continue;
        memcpy(folder, a + 1, n), folder[n] = 0;
        for (int j = 0; j < N_LANG_FOLDERS; j++)
            if (!strcmp(folder, k_lang_folders[j][0])) {
                if (first[j] < 0) first[j] = k;  // (its path: regionUS/USen/message/x.msbt - two '/' checked above)
                count[j]++;
            }
    }
    for (int j = 0; j < N_LANG_FOLDERS; j++)
        if (count[j] && (best < 0 || count[j] > count[best])) best = j;
    if (best < 0) return;
    char fam[8];
    snprintf(fam, sizeof fam, "%s", lang_family(k_lang_folders[best][1]));
    bool other = false;  // (message files of another language too)
    for (int j = 0; j < N_LANG_FOLDERS; j++)
        if (count[j] && strcmp(lang_family(k_lang_folders[j][1]), fam)) other = true;
    if (!m->lang_name[0] && (other || count[best] < LANG_MOD_MIN_FILES)) return;
    snprintf(m->lang, sizeof m->lang, "%s", k_lang_folders[best][1]);
    const char *r = files->v[first[best]], *b = strchr(strchr(r, '/') + 1, '/');
    snprintf(m->lang_dir, sizeof m->lang_dir, "%.*s", (int)(b - r), r);
    // what its check depends on (mods_language.cpp reads these files): their sizes and times, to know when it's due
    // again (the Mods page scans at every change)
    unsigned long long sig = 0;
    for (int k = 0; k < files->n; k++) {
        if (strncmp(files->v[k], m->lang_dir, strlen(m->lang_dir)) || files->v[k][strlen(m->lang_dir)] != '/') continue;
        char p[1400];
        struct stat sb;
        snprintf(p, sizeof p, "%s/%s", m->romfs, files->v[k]);
        if (!stat(p, &sb)) sig = sig * 1000003u + (unsigned long long)sb.st_size * 31u + (unsigned long long)sb.st_mtime;
    }
    m->lang_sig = sig;
}
// its font: a .ttf / .otf in its folder, or beside its romfs folder (emulator layouts); the first by name
static void find_font(Mod *m) {
    char dirs[2][1100];
    int nd = 0;
    snprintf(dirs[nd++], sizeof dirs[0], MODS_DIR "/%s", m->id);
    if (m->romfs[0]) {
        snprintf(dirs[nd], sizeof dirs[0], "%s", m->romfs);
        char *sl = strrchr(dirs[nd], '/');
        if (sl) *sl = 0, nd += strcmp(dirs[nd], dirs[0]) != 0;
    }
    for (int i = 0; i < nd && !m->font[0]; i++) {
        Names fonts = {0};
        ModDir d;
        if (dir_open(&d, dirs[i])) {
            for (const char *nm; (nm = dir_next(&d));) {
                char p[1400];
                if (nm[0] == '.' || !(ends_ci(nm, ".ttf") || ends_ci(nm, ".otf"))) continue;
                snprintf(p, sizeof p, "%s/%s", dirs[i], nm);
                if (entry_is_link(&d, p)) { log_link(p); continue; }  // (a link to a device or FIFO would stall)
                names_add(&fonts, nm);
            }
            dir_close(&d);
        }
        if (fonts.n) {
            qsort(fonts.v, fonts.n, sizeof *fonts.v, str_cmp);
            snprintf(m->font, sizeof m->font, "%s/%s", dirs[i], fonts.v[0]);
        }
        names_free(&fonts);
    }
}

// the language mods' checks (mods_language_checker), kept per mod while its files and font stay the same: the Mods
// page scans again at every change
typedef struct { char id[256], font[1100]; unsigned long long sig; ModsLangCheck c; bool ok; } LangCache;
static LangCache *g_lang_cache;
static int g_nlang_cache;
static void check_language(Mod *m) {
    if (!m->lang[0] || !mods_language_checker) return;
    for (int i = 0; i < g_nlang_cache; i++) {
        LangCache *e = &g_lang_cache[i];
        if (strcmp(e->id, m->id) || strcmp(e->font, m->font) || e->sig != m->lang_sig) continue;
        if (!e->ok) snprintf(m->lang_why, sizeof m->lang_why, "%s", e->c.why);
        return;
    }
    LangCache e;
    memset(&e, 0, sizeof e);
    snprintf(e.id, sizeof e.id, "%s", m->id), snprintf(e.font, sizeof e.font, "%s", m->font), e.sig = m->lang_sig;
    e.ok = mods_language_checker(m, &e.c);
    if (!e.ok) snprintf(m->lang_why, sizeof m->lang_why, "%s", e.c.why);
    LangCache *grown = realloc(g_lang_cache, sizeof *g_lang_cache * (g_nlang_cache + 1));
    if (grown) g_lang_cache = grown, g_lang_cache[g_nlang_cache++] = e;
}

bool mods_language_result(const Mod *m, ModsLangCheck *out) {
    for (int i = 0; i < g_nlang_cache; i++) {
        const LangCache *e = &g_lang_cache[i];
        if (strcmp(e->id, m->id) || strcmp(e->font, m->font) || e->sig != m->lang_sig) continue;
        *out = e->c;
        return e->ok;
    }
    return false;
}

// which files of each mod the game gets a mod above it also has, and with which of those mods it overlaps (mods
// that are off or for another game version give the game nothing: they overlap with none)
static void find_overlaps(void) {
    Names *files = calloc(g_nmods ? g_nmods : 1, sizeof *files);
    for (int i = 0; i < g_nmods; i++) mod_files(&g_mods[i], &files[i]);
    for (int i = 0; i < g_nmods; i++) {
        Mod *m = &g_mods[i];
        m->files = files[i].n;
        detect_language(m, &files[i]);
        if (m->lang[0]) find_font(m);
        if (!m->on || !mods_usable(m)) continue;
        check_language(m);
        for (int j = 0; j < g_nmods; j++) {
            if (j == i || !g_mods[j].on || !mods_usable(&g_mods[j]) || !files[j].n) continue;
            int both = 0;
            for (int k = 0; k < files[i].n; k++) both += names_has(&files[j], files[i].v[k]);
            if (!both) continue;
            size_t l = strlen(m->over);
            if (l + 2 + strlen(g_mods[j].name) < sizeof m->over)
                snprintf(m->over + l, sizeof m->over - l, "%s%s", l ? ", " : "", g_mods[j].name);
        }
        // its files a mod above it has (each counted once, however many mods above have it: a file under two mods
        // counted twice - found porting the mods to ReTri)
        for (int k = 0; k < files[i].n; k++)
            for (int j = 0; j < i; j++)
                if (g_mods[j].on && mods_usable(&g_mods[j]) && names_has(&files[j], files[i].v[k])) {
                    m->shadowed++;
                    break;
                }
    }
    for (int i = 0; i < g_nmods; i++) names_free(&files[i]);
    free(files);
}

// held while an update swaps a mod's folder (another thread's: mods_unpack_zip) and while the folder is read: a scan in
// between would miss the mod, and the next order.txt written would lose its place
static pthread_mutex_t g_swap_lock = PTHREAD_MUTEX_INITIALIZER;

static void scan_locked(void) {
    free(g_mods), g_mods = NULL, g_nmods = 0;
    Names ids = {0};
    ModDir d;
    if (dir_open(&d, MODS_DIR)) {
        for (const char *nm; (nm = dir_next(&d));) {
            char p[1100];
            if (nm[0] == '.') continue;  // (".adding": a zip being unpacked)
            if (strlen(nm) >= sizeof g_mods->id) {  // (rebuilt from a cut name, its path would be another's)
                LOG("[mods] folder name too long, skipped: %s\n", nm);
                continue;
            }
            snprintf(p, sizeof p, MODS_DIR "/%s", nm);
            if (is_dir(p)) names_add(&ids, nm);
        }
        dir_close(&d);
    }
    if (ids.n) qsort(ids.v, ids.n, sizeof *ids.v, str_cmp);
    g_mods = calloc(ids.n ? ids.n : 1, sizeof *g_mods);
    bool *placed = calloc(ids.n ? ids.n : 1, 1);
    FILE *f = fopen(MODS_DIR "/order.txt", "r");
    char line[1100];  // (longer than any id: a hand-edited line too long to be one is dropped whole, not split)
    while (f && fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n') && !feof(f)) {  // (the rest of an overlong line: passed over)
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        if ((line[0] != '+' && line[0] != '-') || !line[1]) continue;
        const char *id = line + 1;
        char **hit = bsearch(&id, ids.v, ids.n, sizeof *ids.v, str_cmp);
        if (!hit || placed[hit - ids.v]) continue;  // (a mod deleted by hand: dropped from the list)
        placed[hit - ids.v] = true;
        read_mod(&g_mods[g_nmods], id);
        g_mods[g_nmods++].on = line[0] == '+';
    }
    if (f) fclose(f);
    for (int i = 0; i < ids.n; i++)  // copied in by hand: on, at the end
        if (!placed[i]) read_mod(&g_mods[g_nmods++], ids.v[i]);
    free(placed);
    names_free(&ids);
    find_overlaps();
}
void mods_scan(void) {
    pthread_mutex_lock(&g_swap_lock);
    scan_locked();
    pthread_mutex_unlock(&g_swap_lock);
}

int mods_count(void) { return g_nmods; }
const Mod *mods_at(int i) { return i >= 0 && i < g_nmods ? &g_mods[i] : NULL; }

void mods_set_on(int i, bool on) {
    if (i < 0 || i >= g_nmods) return;
    g_mods[i].on = on;
    write_order();
    mods_scan();
}

void mods_move(int i, int dir) {
    int j = i + dir;
    if (i < 0 || i >= g_nmods || j < 0 || j >= g_nmods) return;
    Mod t = g_mods[i];
    g_mods[i] = g_mods[j], g_mods[j] = t;
    write_order();
    mods_scan();
}

bool mods_remove(int i) {
    if (i < 0 || i >= g_nmods) return false;
    char p[1100];
    snprintf(p, sizeof p, MODS_DIR "/%s", g_mods[i].id);
    pthread_mutex_lock(&g_swap_lock);  // (an update of this mod moving in meanwhile: its new files would be deleted too)
    bool ok = plat_remove_tree(p);
    LOG("[mods] removed %s%s\n", g_mods[i].id, ok ? "" : " (failed)");
    scan_locked();
    pthread_mutex_unlock(&g_swap_lock);
    write_order();
    return ok;
}

#define ADDING MODS_DIR "/.adding"  // (one import at a time: the Mods page waits for each)
#define OLD MODS_DIR "/.old"        // (OLD/<id>: a mod's old version, only while the new one takes its place)
static bool rename_dir(const char *from, const char *to);

// An update cut off between its two renames (the app killed): the old version goes back to its place.
static void put_old_back(void) {
    ModDir d;
    if (!dir_open(&d, OLD)) return;
    Names ids = {0};
    for (const char *nm; (nm = dir_next(&d));)
        if (strcmp(nm, ".") && strcmp(nm, "..")) names_add(&ids, nm);
    dir_close(&d);
    bool kept = false;
    pthread_mutex_lock(&g_swap_lock);
    for (int i = 0; i < ids.n; i++) {
        char old[1100], to[1100];
        snprintf(old, sizeof old, OLD "/%s", ids.v[i]);
        snprintf(to, sizeof to, MODS_DIR "/%s", ids.v[i]);
        if (is_dir(to)) continue;  // (the new version is in: the old one goes below)
        bool ok = rename_dir(old, to);
        LOG("[mods] %s: its update didn't finish, the old version %s\n", ids.v[i], ok ? "is back" : "couldn't be put back");
        if (!ok) kept = true;  // (tried again at the next start, not deleted)
    }
    pthread_mutex_unlock(&g_swap_lock);
    names_free(&ids);
    if (!kept) plat_remove_tree(OLD);
}

// An import that waits for its question's answer (mods_unpack_answer): its files, the mod that's there, the folder name
// it asked for, and how long that name can be (Windows' path limit; 0: any)
static struct { char from[1100], have[256], stem[256]; size_t room; } g_ask;

void mods_clean_adding(void) {
    put_old_back();
    g_ask.from[0] = 0;
    struct stat sb;
    if (stat(ADDING, &sb) == 0) LOG("[mods] removing an unfinished import\n"), plat_remove_tree(ADDING);
}

void mods_put_first(const char *id) {
    mods_scan();
    for (int i = 0; i < g_nmods; i++) {
        if (strcmp(g_mods[i].id, id)) continue;
        Mod m = g_mods[i];
        memmove(g_mods + 1, g_mods, sizeof *g_mods * i);
        g_mods[0] = m;
        g_mods[0].on = true;
        break;
    }
    write_order();
    mods_scan();
}

// the zip's own name without .zip, made safe for a folder name on every system
static void safe_folder_name(const char *name, char *out, size_t cap) {
    char tmp[1024];
    size_t n = 0;
    for (const char *c = name; *c && n + 1 < sizeof tmp; c++) {
        if (same_ci(c, ".zip")) break;
        char ch = *c;
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|' || ch == '/' ||
            ch == '\\' || (unsigned char)ch < 0x20)
            ch = '_';
        tmp[n++] = ch;
    }
    tmp[n] = 0;
    copy_utf8(out, cap, tmp);
    n = strlen(out);
    while (n && (out[n - 1] == ' ' || out[n - 1] == '.')) out[--n] = 0;  // (Windows refuses a folder ending in either)
    if (!n || out[0] == '.') { snprintf(out, cap, "mod"); return; }
    size_t bl = strcspn(out, ".");
    if (is_device(out, bl) && n + 1 < cap)  // (the _ after the name itself: "aux_.v2" - "aux.v2_" is still AUX)
        memmove(out + bl + 1, out + bl, n - bl + 1), out[bl] = '_';
    // the list's own files: a mod folder named order.txt stopped the order and on / off from being saved
    if ((same_ci(out, "order.txt") || same_ci(out, "order.txt.tmp")) && strlen(out) + 1 < cap) strcat(out, "_");
}

// a zip entry with a part named like a device ("romfs/NUL", "x/COM1.bin"): Windows opens the device for it
static bool has_device_part(const char *name) {
    for (const char *c = name; *c;) {
        size_t part = strcspn(c, "/\\");
        if (is_device(c, strcspn(c, "./\\"))) return true;
        c += part;
        while (*c == '/' || *c == '\\') c++;
    }
    return false;
}

// a path's length as Windows counts it (UTF-16)
static size_t path_units(const char *s) {
    size_t n = 0;
    for (; *s; s++) n += ((*s & 0xC0) != 0x80) + ((unsigned char)*s >= 0xF0);
    return n;
}

// The one folder everything in the zip is in (the mod's, by its name). false: there's none, or it's romfs or an
// emulator's layout: the zip itself is the mod then.
static bool zip_top_folder(ZipReader *z, char *top, size_t cap) {
    top[0] = 0;
    for (int i = 0, n = zip_count(z); i < n; i++) {
        ZipEntry e;
        if (!zip_entry_at(z, i, &e) || strstr(e.name, "..") || strchr(e.name, ':')) return false;  // (zip_extract refuses it)
        size_t l = strcspn(e.name, "/\\");
        if (e.name[0] == '.' || (l == 8 && !strncmp(e.name, "__MACOSX", 8))) continue;
        if (!l || e.name[l] != '/' || l >= cap) return false;
        if (!top[0]) memcpy(top, e.name, l), top[l] = 0;
        else if (strlen(top) != l || strncmp(top, e.name, l)) return false;
    }
    return top[0] && !same_ci(top, "romfs") && !same_ci(top, "exefs") && !same_ci(top, "atmosphere") &&
           !same_ci(top, "contents");
}

// the zip's longest path, in its folder `top` ("" none), and its longest folder path
static size_t zip_longest(ZipReader *z, const char *top, size_t *folder) {
    size_t most = 0, skip = top[0] ? strlen(top) + 1 : 0;
    *folder = 0;
    for (int i = 0, n = zip_count(z); i < n; i++) {
        ZipEntry e;
        char p[1024];
        if (!zip_entry_at(z, i, &e) || (skip && (strncmp(e.name, top, skip - 1) || e.name[skip - 1] != '/'))) continue;
        snprintf(p, sizeof p, "%s", e.name + skip);
        size_t l = path_units(p);
        if (l > most) most = l;
        char *end = NULL;
        for (char *c = p; *c; c++) if (*c == '/' || *c == '\\') end = c;
        if (end) *end = 0, l = path_units(p);
        if (end && l > *folder) *folder = l;
    }
    return most;
}

// Windows: a folder just unpacked can be held a moment (the indexer, an antivirus scan): a few tries
static bool rename_dir(const char *from, const char *to) {
    for (int tries = 0;; tries++) {
        if (!rename(from, to)) return true;
#ifdef _WIN32
        if (tries < 10) { plat_sleep_until_ns(plat_now_ns() + 100000000ull); continue; }
#endif
        (void)tries;
        return false;
    }
}

// The folder in mods/ called `name`, spelled as it is there, the way its order.txt line has it. macOS and Windows
// ignore case ("cool mod" is "Cool Mod"), and macOS how an accent or a Korean syllable is stored, so the file system
// says which folder it is. false: there is none.
static bool find_mod_dir(const char *name, char *out, size_t cap) {
    char p[1100];
    snprintf(p, sizeof p, MODS_DIR "/%s", name);
    if (!is_dir(p)) return false;
    snprintf(out, cap, "%s", name);
#ifdef _WIN32
    wchar_t w[2048];
    char real[1024];
    WIN32_FIND_DATAW fd;
    if (MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 2048) <= 0) return true;
    HANDLE h = FindFirstFileExW(w, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, real, sizeof real, NULL, NULL) > 0 && strlen(real) < cap)
        snprintf(out, cap, "%s", real);
#else
    struct stat want, sb;
    ModDir d;
    if (stat(p, &want) || !dir_open(&d, MODS_DIR)) return true;
    for (const char *nm; (nm = dir_next(&d));) {
        if (!strcmp(nm, name)) { snprintf(out, cap, "%s", name); break; }
        if (nm[0] == '.' || strlen(nm) >= cap) continue;
        snprintf(p, sizeof p, MODS_DIR "/%s", nm);
        if (!stat(p, &sb) && sb.st_dev == want.st_dev && sb.st_ino == want.st_ino) snprintf(out, cap, "%s", nm);
    }
    dir_close(&d);
#endif
    return true;
}

// Whether the mod in dir `a` is another version of the one in dir `b`: the same name in both mod.json files. Their
// folders' names alone don't say it: an emulator's mod has no mod.json, and its zip may be called "romfs.zip" or hold
// one folder named after the program ID, as another mod's does.
static bool same_mod(const char *a, const char *b) {
    Mod *m = calloc(2, sizeof *m);
    if (!m) return false;
    const char *dirs[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        snprintf(m[i].id, sizeof m[i].id, "%s", strrchr(dirs[i], '/') + 1);  // (for the log)
        read_json(&m[i], dirs[i]);
    }
    bool same = m[0].name[0] && !strcmp(m[0].name, m[1].name);
    free(m);
    return same;
}

// The new version at `from` in the place of mods/<id>. The old one is only moved aside until the new one is in, and
// goes back if that fails. false: nothing changed.
static bool swap_in(const char *from, const char *id) {
    char to[1100], old[1100];
    snprintf(to, sizeof to, MODS_DIR "/%s", id);
    snprintf(old, sizeof old, OLD "/%s", id);
    mkdir(OLD, 0755);
    const char *fail = getenv("LARECOMP_TEST_SWAP_FAIL");  // (tests: the new version can't move in)
    if (fail && atoi(fail)) from = MODS_DIR "/.none";
    pthread_mutex_lock(&g_swap_lock);
    bool aside = rename_dir(to, old), ok = aside && rename_dir(from, to);
    int err = errno;
    bool back = ok || !aside || rename_dir(old, to);
    pthread_mutex_unlock(&g_swap_lock);
    if (!ok) {
        LOG("[mods] can't replace %s: %s%s\n", to, strerror(err), back ? "" : " (the old version is in " OLD ")");
        if (back) plat_remove_tree(OLD);
        return false;
    }
    // (the old version as an unfinished import first: were it still in OLD after a cut-off delete, and the mod then
    // removed by the player, the next start would bring back what's left of it)
    plat_remove_tree(ADDING);
    if (rename_dir(old, ADDING)) plat_remove_tree(ADDING);
    plat_remove_tree(OLD);
    return true;
}

static ModsImport import_failed(char *why, size_t why_size, const char *text) {
    snprintf(why, why_size, "%s", text);
    plat_remove_tree(ADDING);
    return MODS_FAILED;
}

// the unpacked mod at `from` as mods/<stem>, a folder that isn't there yet
static ModsImport import_add(const char *from, const char *stem, char *id, size_t id_cap, char *why, size_t why_size) {
    char to[1100];
    snprintf(to, sizeof to, MODS_DIR "/%s", stem);
    if (!rename_dir(from, to)) {
        LOG("[mods] can't move %s to %s: %s\n", from, to, strerror(errno));
        return import_failed(why, why_size, LN("Couldn't add the mod."));
    }
    plat_remove_tree(ADDING);
    LOG("[mods] added %s\n", stem);
    snprintf(id, id_cap, "%s", stem);
    return MODS_ADDED;
}

static ModsImport import_replace(const char *from, const char *have, char *id, size_t id_cap, char *why, size_t why_size) {
    if (!swap_in(from, have)) return import_failed(why, why_size, LN("Couldn't add the mod."));
    LOG("[mods] updated %s\n", have);
    snprintf(id, id_cap, "%s", have);
    return MODS_UPDATED;
}

ModsImport mods_unpack_zip(const char *zip, char *id, size_t id_cap, char *why, size_t why_size) {
    char stem[sizeof g_mods->id], from[1100], to[1100], p[1400], top[sizeof g_mods->id] = "";
    const char *base = zip;
    for (const char *c = zip; *c; c++) if (*c == '/' || *c == '\\') base = c + 1;
    safe_folder_name(base, stem, sizeof stem);
    mkdir(MODS_DIR, 0755);
    put_old_back();
    g_ask.from[0] = 0;
    plat_remove_tree(ADDING);  // (left from an import cut off partway)
    char zwhy[300] = "";
    ZipReader *z = zip_open(zip, zwhy, sizeof zwhy);
    bool ok = z != NULL, device = false;
    for (int i = 0, nz = ok ? zip_count(z) : 0; i < nz && ok; i++) {  // (refused on every system: the mod is for all)
        ZipEntry e;
        if (zip_entry_at(z, i, &e) && has_device_part(e.name))
            snprintf(zwhy, sizeof zwhy, "%s: named like a Windows device", e.name), ok = false, device = true;
    }
    // a zip holding one folder: that folder is the mod, unpacked without it (a shorter path: see the limit below)
    if (ok && zip_top_folder(z, top, sizeof top)) safe_folder_name(top, stem, sizeof stem);
    else top[0] = 0;
    // Windows' path limit (260, the app isn't long-path aware): the mod's longest path under its final folder has to
    // fit - a shorter folder name when it doesn't, else refused (its files would be skipped: "added", changing nothing).
    // It has to fit where it's unpacked first too (a folder can have 12 characters less than a file).
    size_t limit = 0, room = 0;
    bool cut = false;
#ifdef _WIN32
    limit = 260;
#endif
    if (getenv("LARECOMP_TEST_PATH_LIMIT")) limit = (size_t)atoi(getenv("LARECOMP_TEST_PATH_LIMIT"));  // (tests)
    if (ok && limit) {
        char cwd[1100];
        size_t folder, rel = zip_longest(z, top, &folder), root = getcwd(cwd, sizeof cwd) ? path_units(cwd) : 200;
        size_t fixed = root + 1 + strlen(MODS_DIR) + 1 + 1 + rel;  // root\mods\<stem>\<rel>
        size_t first = root + 1 + strlen(ADDING) + 1 + (rel > folder + 12 ? rel : folder + 12);
        if (fixed + 3 >= limit || first >= limit) {
            LOG("[mods] %s: its paths are too long for Windows (%zu characters)\n", zip, fixed > first ? fixed : first);
            zip_close(z);
            return import_failed(why, why_size, LN("Couldn't add the mod."));
        }
        room = limit - fixed - 1;
        if (path_units(stem) > room) {
            char whole[sizeof stem], shorter[sizeof stem];
            snprintf(whole, sizeof whole, "%s", stem);
            for (size_t n = room; n && path_units(stem) > room; n--) {  // (again when it's cut to CON, made CON_)
                copy_utf8(shorter, n + 1 < sizeof shorter ? n + 1 : sizeof shorter, whole);
                safe_folder_name(shorter, stem, sizeof stem);
            }
            cut = true;
            LOG("[mods] folder name shortened to %s (Windows' path limit)\n", stem);
        }
    }
    if (ok) mkdir(ADDING, 0755);
    ok = ok && zip_extract(z, top[0] ? top : NULL, ADDING, zwhy, sizeof zwhy, NULL);
    if (z) zip_close(z);
    if (!ok) {
        LOG("[mods] can't unpack %s: %s\n", zip, zwhy);
        return import_failed(why, why_size, device ? LN("Couldn't add the mod: a file in the zip has a name Windows keeps for "
                                                        "devices (NUL, CON, COM1...). Rename it, then add the zip again.")
                                                   : LN("Couldn't unpack the zip."));
    }
    // (one folder the zip's names didn't show as one: written with \\, or in two cases)
    snprintf(from, sizeof from, "%s", ADDING);
    ModDir d;
    bool opened = !top[0] && dir_open(&d, ADDING);
    int n = 0;
    char only[1024] = "";
    for (const char *nm; opened && (nm = dir_next(&d));) {
        if (nm[0] == '.' || !strcmp(nm, "__MACOSX")) continue;
        n++;
        snprintf(p, sizeof p, ADDING "/%s", nm);
        if (is_dir(p)) snprintf(only, sizeof only, "%s", nm);
        else only[0] = 0, n += 100;  // (files at the top: the zip is the mod)
    }
    if (opened) dir_close(&d);
    if (n == 1 && only[0] && !same_ci(only, "romfs") && !same_ci(only, "exefs") && !same_ci(only, "atmosphere") &&
        !same_ci(only, "contents")) {
        snprintf(from, sizeof from, ADDING "/%s", only);
        if (!cut) safe_folder_name(only, stem, sizeof stem);
    }
    char found[1100];
    snprintf(p, sizeof p, "%s/mod.json", from);
    struct stat sb;
    if (!find_named(from, "romfs", found, sizeof found) && stat(p, &sb))
        return import_failed(why, why_size, LN("No romfs folder in this zip."));
    char have[sizeof stem];
    if (!find_mod_dir(stem, have, sizeof have)) return import_add(from, stem, id, id_cap, why, why_size);
    snprintf(to, sizeof to, MODS_DIR "/%s", have);
    if (!cut && same_mod(from, to)) return import_replace(from, have, id, id_cap, why, why_size);
    // (a shortened name can be two mods' alike)
    LOG("[mods] %s: mods/%s is there, maybe another mod: asking\n", zip, have);
    snprintf(g_ask.from, sizeof g_ask.from, "%s", from);
    snprintf(g_ask.have, sizeof g_ask.have, "%s", have);
    snprintf(g_ask.stem, sizeof g_ask.stem, "%s", stem);
    g_ask.room = room;
    snprintf(id, id_cap, "%s", have);
    return MODS_ASK;
}

ModsImport mods_unpack_answer(ModsAnswer a, char *id, size_t id_cap, char *why, size_t why_size) {
    char from[sizeof g_ask.from], have[sizeof g_ask.have];
    snprintf(from, sizeof from, "%s", g_ask.from);
    g_ask.from[0] = 0;
    if (a == MODS_CANCEL || !from[0]) return import_failed(why, why_size, "");
    if (a == MODS_REPLACE && find_mod_dir(g_ask.have, have, sizeof have))
        return import_replace(from, have, id, id_cap, why, why_size);
    if (a == MODS_REPLACE) return import_add(from, g_ask.stem, id, id_cap, why, why_size);  // (gone meanwhile)
    for (int k = 2; k < 100; k++) {  // "romfs 2", the first number that's free
        char name[sizeof g_ask.stem], tail[8];
        size_t t = (size_t)snprintf(tail, sizeof tail, " %d", k), cap = sizeof name;
        if (g_ask.room && g_ask.room + 1 < cap) cap = g_ask.room + 1;
        if (cap < t + 2) break;
        copy_utf8(name, cap - t, g_ask.stem);
        strcat(name, tail);
        struct stat sb;
        char p[1100];
        snprintf(p, sizeof p, MODS_DIR "/%s", name);
        if (stat(p, &sb)) return import_add(from, name, id, id_cap, why, why_size);
    }
    return import_failed(why, why_size, LN("Couldn't add the mod."));
}

bool mods_add_zip(const char *zip, char *why, size_t why_size) {
    char id[sizeof g_mods->id];
    ModsImport r = mods_unpack_zip(zip, id, sizeof id, why, why_size);
    if (r == MODS_ASK) r = mods_unpack_answer(MODS_CANCEL, id, sizeof id, why, why_size);
    if (r == MODS_FAILED) return false;
    if (r == MODS_UPDATED) mods_scan();  // (its place and on / off kept)
    else mods_put_first(id);
    return true;
}

// ------------------------------------------------------------------ the game's side
// The files of the mods that are on, one per romfs path (the mod highest in the list), sorted by path
typedef struct { char *rel, *host; } ModFile;
static ModFile *g_files;
static int g_nfiles;
extern char rt_mods_on[512];  // (runtime/crash_explain.c: the crash dialog names them)
static int file_cmp(const void *a, const void *b) { return strcmp(((const ModFile *)a)->rel, ((const ModFile *)b)->rel); }

void mods_unmount(void) {
    for (int i = 0; i < g_nfiles; i++) free(g_files[i].rel), free(g_files[i].host);
    free(g_files), g_files = NULL, g_nfiles = 0;
    rt_mods_on[0] = 0;
}

void mods_mount(void) {
    mods_unmount();
    mods_clean_adding();  // (the start screen is gone: no import runs now)
    if (getenv("LARECOMP_NO_MODS") && *getenv("LARECOMP_NO_MODS")) {  // (tests; a start without mods)
        LOG("[mods] off for this start\n");
        return;
    }
    mods_scan();
    int cap = 0, on = 0, named = 0;
    for (int i = 0; i < g_nmods; i++) {
        const Mod *m = &g_mods[i];
        if (!m->on) continue;
        if (m->bad_json) {
            LOG("[mods] %s: its mod.json couldn't be read: not loaded\n", m->name);
            continue;
        }
        if (!mods_game_ok(m)) {
            LOG("[mods] %s: made for game %s, this is %s: not loaded\n", m->name, m->games, g_game);
            continue;
        }
        if (m->lang_why[0]) {  // (its text would be drawn wrong: the game keeps its own)
            LOG("[mods] %s: language mod not used: %s\n", m->name, m->lang_why);
            continue;
        }
        Names fs;
        mod_files(m, &fs);
        int used = 0, before = g_nfiles;
        for (int k = 0; k < fs.n; k++) {
            ModFile key = {fs.v[k], NULL};
            // (mods above it come first: a path already there is theirs; theirs are sorted, the first `before`)
            if (before && bsearch(&key, g_files, before, sizeof *g_files, file_cmp)) continue;
            if (g_nfiles == cap) g_files = realloc(g_files, sizeof *g_files * (cap = cap ? cap * 2 : 256));
            char host[1400];
            snprintf(host, sizeof host, "%s/%s", m->romfs, fs.v[k]);
            g_files[g_nfiles++] = (ModFile){strdup(fs.v[k]), strdup(host)};
            used++;
        }
        names_free(&fs);
        if (g_nfiles) qsort(g_files, g_nfiles, sizeof *g_files, file_cmp);
        LOG("[mods] on: %s%s%s (%s): %d files%s%s\n", m->name, m->version[0] ? " " : "", m->version, m->id, used,
            m->exefs ? ", exefs code patches not applied" : "", m->gameplay ? ", changes gameplay" : "");
        // the crash dialog's list: the first three by name (each cut to a short length, whole characters), then a
        // count - it has to fit beside the rest of the dialog's text
        if (named < 3) {
            char nm[48];
            copy_utf8(nm, sizeof nm, m->name);
            size_t l = strlen(rt_mods_on);
            snprintf(rt_mods_on + l, sizeof rt_mods_on - l, "%s%s", l ? ", " : "", nm);
            named++;
        }
        on++;
    }
    if (on > named) {
        size_t l = strlen(rt_mods_on);
        snprintf(rt_mods_on + l, sizeof rt_mods_on - l, " and %d more", on - named);
    }
    if (on || g_nmods) LOG("[mods] %d of %d on, %d files\n", on, g_nmods, g_nfiles);
}

bool mods_romfs_file(const char *rel, char *out, size_t cap) {
    if (!g_nfiles) return false;
    ModFile key = {(char *)rel, NULL};
    const ModFile *f = bsearch(&key, g_files, g_nfiles, sizeof *g_files, file_cmp);
    if (!f) return false;
    snprintf(out, cap, "%s", f->host);
    return true;
}

int mods_file_count(void) { return g_nfiles; }
const char *mods_file_rel(int i) { return g_files[i].rel; }
const char *mods_file_host(int i) { return g_files[i].host; }
const char *mods_on_names(void) { return rt_mods_on; }
