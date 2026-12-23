// Saves: export and import (runtime/saves.h). Runs in the data folder (the working directory).
#include "saves.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <sys/utime.h>
#else
#include <unistd.h>
#include <utime.h>
#endif

#include "i18n_mark.h"
#include "platform.h"
#include "rt.h"
#include "zipfile.h"

#define MANIFEST "lasrecomp-saves.txt"
#define FORMAT 1                       // lasrecomp-saves.txt's first line: "ReAwakening saves <FORMAT>"
#define BACKUPS "backups"
#define KEEP_BACKUPS 20
enum { SAVE_SIZE = 0x5EE0, SAVE_VERSION = 0xE };
enum { MAX_ENTRY = 64 << 20 };         // no file of a bundle is bigger (a seed.json is about 1 MB)
enum { MAX_MANIFEST = 1 << 20 };       // lasrecomp-saves.txt: a line a slot (a few KB even with hundreds of seeds)
enum { MAX_SEED_FILES = 4096 };        // the files of one seed in a bundle (a seed has a few dozen)
#ifndef MAX_SEED_BYTES                 // (tools/test_saves.py sets a small one)
#define MAX_SEED_BYTES (256LL << 20)   // and their size together (a seed is a few MB)
#endif
enum { MAX_LOOSE = 256 };              // saves listed from the picked files (a save folder has 4)
enum { NAME_MAX_SAVES = 96 };          // a file name in a save folder (savedataN.bin and its sidecars)

// ---- small file helpers
static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}
static long long file_mtime(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode) ? (long long)st.st_mtime : 0;
}
static void mkdirs(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
}
// Written in full and flushed to the disk (a cut-off write never replaces anything: the caller renames it into place)
static bool write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n && fflush(f) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
    ok &= fclose(f) == 0;
    if (!ok) remove(path);
    return ok;
}
// A file another writer finished (a zip) flushed to the disk, so a rename of it - or what replaces the saves after it -
// never leaves it short after a power cut
static bool sync_file(const char *path) {
#ifdef _WIN32
    int fd = _open(path, _O_RDWR | _O_BINARY);
    bool ok = fd >= 0 && _commit(fd) == 0;
    if (fd >= 0) _close(fd);
#else
    int fd = open(path, O_RDONLY);
    bool ok = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
#endif
    return ok;
}
static bool replace_file(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from, to) == 0;
#endif
}
// A rename lasts only once its folder is on the disk too (as runtime/services/fs.c's sync_dir_of; Windows' renames
// are written through: MOVEFILE_WRITE_THROUGH)
static void sync_dir(const char *dir) {
#ifndef _WIN32
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
#else
    (void)dir;
#endif
}
static void sync_dir_of(const char *path) {
    char d[1100];
    snprintf(d, sizeof d, "%s", path);
    char *slash = strrchr(d, '/');
    sync_dir(slash ? (*slash = 0, d) : ".");
}
// A time from a saves file is kept only within what a zip holds (1980-2099): a bogus one (a crafted file, a device with
// a reset clock) would make Windows' stat give -1, and the file keeps the time it was written instead
static void set_mtime(const char *path, long long t) {
    if (t < 315619200 || t > 4102358400LL) return;
#ifdef _WIN32
    struct _utimbuf u = {(time_t)t, (time_t)t};
    _utime(path, &u);
#else
    struct utimbuf u = {(time_t)t, (time_t)t};
    utime(path, &u);
#endif
}
static void say(char *err, size_t n, const char *msg) {
    if (err && n) snprintf(err, n, "%s", msg);
}

// ---- the save itself (docs/save-format.md)
static uint32_t la_crc(const uint8_t *p, size_t n) {  // (reflected CRC32 table, initial value 0xEDB88320, no final XOR)
    static uint32_t t[256];
    if (!t[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
            t[i] = c;
        }
    uint32_t c = 0xEDB88320u;
    for (size_t i = 0; i < n; i++) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

const char *saves_check(const unsigned char *b, size_t n) {  // (the reasons are for the log)
    if (n < SAVE_SIZE) return "too short for a save";
    if (rd32(b) != SAVE_VERSION) return "not a save of this game";
    uint8_t h[0xE0];
    memcpy(h, b, sizeof h);
    memset(h + 4, 0, 4);  // (each CRC is computed with its own field zeroed)
    if (la_crc(h, sizeof h) != rd32(b + 4)) return "damaged (header checksum)";
    uint32_t want = rd32(b + 0x5EC4);
    uint8_t *body = malloc(SAVE_SIZE - 0xE0);
    if (!body) return "damaged (body checksum)";
    memcpy(body, b + 0xE0, SAVE_SIZE - 0xE0);
    memset(body + (0x5EC4 - 0xE0), 0, 4);
    bool ok = la_crc(body, SAVE_SIZE - 0xE0) == want;
    free(body);
    return ok ? NULL : "damaged (body checksum)";
}

static const char *const SLOT_NAMES[SAVES_SLOTS] = {LN("File 1"), LN("File 2"), LN("File 3"), LN("Autosave")};
const char *saves_slot_name(int slot) { return slot >= 0 && slot < SAVES_SLOTS ? SLOT_NAMES[slot] : ""; }

// ---- names in a bundle (and in the data folder: the same layout)
#ifdef _WIN32
// A Windows device name (CON, NUL, COM1, ... with or without an extension): there it opens the device, not a file
static bool device_name(const char *s, size_t n) {
    size_t b = 0;
    while (b < n && s[b] != '.') b++;
    static const char *const dev[] = {"CON", "PRN", "AUX", "NUL"};
    for (int i = 0; i < 4; i++)
        if (b == 3 && !SDL_strncasecmp(s, dev[i], 3)) return true;
    return b == 4 && (!SDL_strncasecmp(s, "COM", 3) || !SDL_strncasecmp(s, "LPT", 3)) && s[3] >= '1' && s[3] <= '9';
}
#endif
// A name that means the same on every system: no separators or characters Windows refuses (a ':' would write an
// NTFS stream of another file), no dot or space last (Windows drops them: "abc." is "abc"). Windows: no device name.
static bool plain_name_ok(const char *s, size_t n) {
    if (!n || s[n - 1] == '.' || s[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|' || c == 0x7F)
            return false;
    }
    return true;
}
static bool name_ok(const char *s, size_t n) {
#ifdef _WIN32
    if (device_name(s, n)) return false;
#endif
    return plain_name_ok(s, n);
}
// A seed's folder name as the app makes them; nothing that could leave rando/ (no separators, no "..", no dot
// first), and not an import's working folder (<seed>.import). A device name passes: older seeds may have one (the
// rando tab made them), and on Windows such a seed is shown as one that can't be imported (inspect).
static bool seed_name_ok(const char *s, size_t n) {
    if (!n || n >= sizeof(((SavesGame *)0)->seed) || s[0] == '.' || !plain_name_ok(s, n)) return false;
    return !(n >= 7 && !memcmp(s + n - 7, ".import", 7));
}
// The save folder of a game: "save/save_0" or "rando/<seed>/save/save_0"
static void save_dir(const char *seed, char *out, size_t n) {
    if (*seed) snprintf(out, n, "rando/%s/save/save_0", seed);
    else snprintf(out, n, "save/save_0");
}
// A file of slot N in a save folder: savedataN.bin, its sidecars (savedataN.bin.flagsx, ...), screenshotN.bin.
// -1: not one (a working copy, .pending, never is).
static int slot_of_file(const char *f) {
    size_t k = strlen(f);
    if (k > 8 && !strcmp(f + k - 8, ".pending")) return -1;
    if (k > 7 && !strcmp(f + k - 7, ".import")) return -1;
    if (!strncmp(f, "savedata", 8) && f[8] >= '0' && f[8] < '0' + SAVES_SLOTS && !strncmp(f + 9, ".bin", 4) &&
        (!f[13] || (f[13] == '.' && f[14] && name_ok(f, k))))
        return f[8] - '0';
    if (!strncmp(f, "screenshot", 10) && f[10] >= '0' && f[10] < '0' + SAVES_SLOTS && !strcmp(f + 11, ".bin"))
        return f[10] - '0';
    return -1;
}
static bool is_data_file(const char *f) { return !strncmp(f, "savedata", 8) && !strcmp(f + 9, ".bin"); }
// A file of a seed folder that goes along with its saves: a plain file at its top (not hidden, not a working copy),
// or exefs/*.pchtxt (the seed's patches). Never romfs/ (game files) or anything else in a folder.
static bool seed_file_ok(const char *rel) {
    if (!rel[0] || rel[0] == '.') return false;
    size_t k = strlen(rel);
    if ((k > 4 && !strcmp(rel + k - 4, ".tmp")) || (k > 8 && !strcmp(rel + k - 8, ".pending"))) return false;
    if (!strncmp(rel, "exefs/", 6)) {
        const char *f = rel + 6;
        size_t m = strlen(f);
        return m > 7 && f[0] != '.' && name_ok(f, m) && !strcmp(f + m - 7, ".pchtxt");
    }
    return name_ok(rel, k);
}

typedef enum { E_OTHER, E_MANIFEST, E_SLOT, E_SEED } EntryKind;
typedef struct { EntryKind kind; char seed[128]; int slot; const char *file; } Entry;  // file: points into the name
static Entry classify(const char *name) {
    Entry e = {E_OTHER, "", -1, NULL};
    if (!strcmp(name, MANIFEST)) { e.kind = E_MANIFEST; return e; }
    if (strstr(name, "..") || strchr(name, '\\') || name[0] == '/') return e;
    const char *rest = NULL;
    if (!strncmp(name, "save/save_0/", 12)) rest = name + 12;
    else if (!strncmp(name, "rando/", 6)) {
        const char *s = name + 6, *sl = strchr(s, '/');
        if (!sl || !seed_name_ok(s, (size_t)(sl - s))) return e;
        snprintf(e.seed, sizeof e.seed, "%.*s", (int)(sl - s), s);
        if (!strncmp(sl + 1, "save/save_0/", 12)) rest = sl + 13;
        else if (seed_file_ok(sl + 1)) { e.kind = E_SEED, e.file = sl + 1; return e; }
        else return e;
    } else return e;
    if (strchr(rest, '/')) return e;
    int s = slot_of_file(rest);
    if (s < 0) return e;
    e.kind = E_SLOT, e.slot = s, e.file = rest;
    return e;
}

// ---- the games in the data folder
typedef struct { char seed[128]; long long mtime[SAVES_SLOTS]; bool seed_files; } LocalGame;
typedef struct { int n; LocalGame *g; } Local;  // (as many as there are; local_free)
static LocalGame *local_add(Local *l) {
    LocalGame *g = realloc(l->g, (size_t)(l->n + 1) * sizeof *g);
    if (!g) return NULL;
    l->g = g;
    memset(&g[l->n], 0, sizeof *g);
    return &g[l->n++];
}
static void local_free(Local *l) { free(l->g), l->g = NULL, l->n = 0; }

// The slots of one game (0 for each missing)
static void local_slots(const char *seed, long long mt[SAVES_SLOTS]) {
    char d[400], p[600];
    save_dir(seed, d, sizeof d);
    for (int s = 0; s < SAVES_SLOTS; s++) {
        snprintf(p, sizeof p, "%s/savedata%d.bin", d, s);
        mt[s] = file_mtime(p);
    }
}
static bool has_seed_record(const char *seed) {
    char p[400];
    snprintf(p, sizeof p, "rando/%s/seed.json", seed);
    return file_mtime(p) != 0;
}
// Every game with at least one save: vanilla first, then the seeds. false: out of memory (l is freed).
static bool local_scan(Local *l) {
    memset(l, 0, sizeof *l);
    long long mt[SAVES_SLOTS];
    local_slots("", mt);
    LocalGame *g;
    if (mt[0] || mt[1] || mt[2] || mt[3]) {
        if (!(g = local_add(l))) return false;
        memcpy(g->mtime, mt, sizeof mt);
    }
    DIR *d = opendir("rando");
    if (!d) return true;
    struct dirent *e;
    bool ok = true;
    while (ok && (e = readdir(d))) {
        if (!seed_name_ok(e->d_name, strlen(e->d_name))) continue;
        char p[400];
        snprintf(p, sizeof p, "rando/%s", e->d_name);
        if (!is_dir(p)) continue;
        local_slots(e->d_name, mt);
        if (!(mt[0] || mt[1] || mt[2] || mt[3])) continue;
        if (!(g = local_add(l))) { ok = false; break; }
        snprintf(g->seed, sizeof g->seed, "%s", e->d_name);
        memcpy(g->mtime, mt, sizeof mt);
        g->seed_files = has_seed_record(e->d_name);
    }
    closedir(d);
    if (!ok) local_free(l);
    return ok;
}

bool saves_any(void) {
    Local l;
    bool any = local_scan(&l) && l.n > 0;
    local_free(&l);
    return any;
}

static SavesGame *info_game(SavesInfo *info, const char *seed);
static int game_order(const void *a, const void *b) {
    return SDL_strcasecmp(((const SavesGame *)a)->seed, ((const SavesGame *)b)->seed);
}
static bool here_add(SavesInfo *info, const char *seed, bool all) {
    long long mt[SAVES_SLOTS];
    local_slots(seed, mt);
    if (!all && !(mt[0] || mt[1] || mt[2] || mt[3])) return true;
    SavesGame *g = info_game(info, seed);
    if (!g) return false;
    for (int s = 0; s < SAVES_SLOTS; s++)
        if (mt[s]) g->slots |= 1u << s, g->mtime[s] = mt[s];
    g->seed_files = *seed && has_seed_record(seed);
    return true;
}
bool saves_here(SavesInfo *info, bool all) {
    saves_info_free(info);
    memset(info, 0, sizeof *info);
    bool ok = here_add(info, "", all);
    DIR *d = opendir("rando");
    struct dirent *e;
    while (ok && d && (e = readdir(d))) {
        char p[400];
        size_t k = strlen(e->d_name);
        if (!seed_name_ok(e->d_name, k)) continue;
#ifdef _WIN32
        if (all && device_name(e->d_name, k)) continue;  // (its saves can't be written here: see inspect)
#endif
        snprintf(p, sizeof p, "rando/%s", e->d_name);
        if (is_dir(p)) ok = here_add(info, e->d_name, all);
    }
    if (d) closedir(d);
    if (!ok) { saves_info_free(info); return false; }
    int v = info->n && !*info->g[0].seed;  // (vanilla first, then the seeds by name)
    if (info->n > v) qsort(info->g + v, (size_t)(info->n - v), sizeof *info->g, game_order);
    return true;
}

// ---- reading a bundle
// NULL: out of memory
static SavesGame *info_game(SavesInfo *info, const char *seed) {
    for (int i = 0; i < info->n; i++)
        if (!strcmp(info->g[i].seed, seed)) return &info->g[i];
    SavesGame *all = realloc(info->g, (size_t)(info->n + 1) * sizeof *all);
    if (!all) return NULL;
    info->g = all;
    SavesGame *g = &all[info->n++];
    memset(g, 0, sizeof *g);
    snprintf(g->seed, sizeof g->seed, "%s", seed);
    return g;
}
// The manifest's lines: "ReAwakening saves 1", "app <v>", "game <v>", "slot <seed or -> <N> <mtime>"
static bool read_manifest(ZipReader *z, SavesInfo *info, char *err, size_t n) {
    int i = zip_find(z, MANIFEST);
    size_t sz = 0;
    ZipEntry me;
    char *t = i >= 0 && zip_entry_at(z, i, &me) && !me.is_dir && !me.is_symlink && me.size <= MAX_MANIFEST ? zip_read(z, i, &sz)
                                                                                                         : NULL;
    if (!t) { say(err, n, LN("That file isn't a ReAwakening saves file.")); return false; }
    int fmt = 0;
    // ("LAS Recomp saves": the files of the test builds before the rename)
    if (sscanf(t, "ReAwakening saves %d", &fmt) != 1 && sscanf(t, "LAS Recomp saves %d", &fmt) != 1) {
        free(t);
        say(err, n, LN("That file isn't a ReAwakening saves file."));
        return false;
    }
    if (fmt > FORMAT) {
        free(t);
        say(err, n, LN("That saves file is from a newer ReAwakening. Update ReAwakening first."));
        return false;
    }
    for (char *line = strtok(t, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (!strncmp(line, "app ", 4)) snprintf(info->app, sizeof info->app, "%s", line + 4);
        else if (!strncmp(line, "game ", 5)) snprintf(info->game, sizeof info->game, "%s", line + 5);
        else if (!strncmp(line, "slot ", 5)) {
            // the seed name may hold spaces: the slot and time are the last two fields
            char *b = strrchr(line, ' ');
            if (!b) continue;
            long long mt = atoll(b + 1);
            *b = 0;
            char *a = strrchr(line + 5, ' ');
            if (!a) continue;
            int s = atoi(a + 1);
            *a = 0;
            const char *seed = !strcmp(line + 5, "-") ? "" : line + 5;
            if (s < 0 || s >= SAVES_SLOTS || (*seed && !seed_name_ok(seed, strlen(seed)))) continue;
            SavesGame *g = info_game(info, seed);
            if (!g) { free(t); say(err, n, LN("That file isn't a ReAwakening saves file.")); return false; }
            g->mtime[s] = mt;
        }
    }
    free(t);
    return true;
}

static void *read_entry(ZipReader *z, int i, size_t *sz) {
    ZipEntry e;
    if (!zip_entry_at(z, i, &e) || e.is_dir || e.is_symlink || e.size > MAX_ENTRY) return NULL;
    return zip_read(z, i, sz);
}

// A seed's id (seed_id.txt) here and in the bundle; "" where it has none
static void seed_id_here(const char *seed, char *out, size_t n) {
    char p[300];
    snprintf(p, sizeof p, "rando/%s/seed_id.txt", seed);
    FILE *f = fopen(p, "rb");
    size_t k = f ? fread(out, 1, n - 1, f) : 0;
    if (f) fclose(f);
    out[k] = 0;
    out[strcspn(out, "\r\n")] = 0;
}
static void seed_id_there(ZipReader *z, const char *seed, char *out, size_t n) {
    char p[300];
    snprintf(p, sizeof p, "rando/%s/seed_id.txt", seed);
    out[0] = 0;
    int i = zip_find(z, p);
    size_t sz = 0;
    char *t = i >= 0 ? read_entry(z, i, &sz) : NULL;
    if (t) snprintf(out, n, "%.*s", (int)strcspn(t, "\r\n"), t);
    free(t);
}

// The seed's files in the bundle within the caps import_seed holds them to (refused here, before anything is backed
// up or imported, not halfway through an import)
static bool seed_fits(ZipReader *z, const char *seed) {
    int files = 0;
    long long bytes = 0;
    for (int i = 0, k = zip_count(z); i < k; i++) {
        ZipEntry ze;
        if (!zip_entry_at(z, i, &ze) || ze.is_dir) continue;
        Entry e = classify(ze.name);
        if (e.kind != E_SEED || strcmp(e.seed, seed)) continue;
        bytes += (long long)ze.size;
        if (++files > MAX_SEED_FILES || bytes > MAX_SEED_BYTES || ze.size > MAX_ENTRY || ze.is_symlink ||
            strlen(seed) + strlen(e.file) + 16 >= 700)  // (read_entry and import_seed's path, rando/<seed>.import/<file>)
            return false;
    }
    return true;
}

// info from an open bundle; every save read and checked
static bool inspect(ZipReader *z, SavesInfo *info, char *err, size_t n) {
    saves_info_free(info);
    memset(info, 0, sizeof *info);
    if (!read_manifest(z, info, err, n)) { saves_info_free(info); return false; }
    for (int i = 0, k = zip_count(z); i < k; i++) {
        ZipEntry ze;
        if (!zip_entry_at(z, i, &ze) || ze.is_dir) continue;
        Entry e = classify(ze.name);
        if (e.kind == E_SEED) {
            SavesGame *g = info_game(info, e.seed);
            if (!g) goto no_memory;
            if (!strcmp(e.file, "seed.json")) g->seed_files = true;
            continue;
        }
        if (e.kind != E_SLOT || !is_data_file(e.file)) continue;
        SavesGame *g = info_game(info, e.seed);
        if (!g) goto no_memory;
        size_t sz = 0;
        unsigned char *b = read_entry(z, i, &sz);
        const char *why = b ? saves_check(b, sz) : "damaged (can't be read)";
        free(b);
        if (why) {
            LOG("[saves] %s: %s\n", ze.name, why);
            if (!g->problem) g->problem = LN("A save in it is damaged.");
            continue;
        }
        g->slots |= 1u << e.slot;
    }
    // games named only in the manifest, or with no good save, are dropped; the rest checked against this data folder
    int w = 0;
    for (int i = 0; i < info->n; i++) {
        SavesGame g = info->g[i];
        if (!g.slots && !g.problem) continue;
        for (int s = 0; s < SAVES_SLOTS; s++)
            if (!(g.slots >> s & 1)) g.mtime[s] = 0;
#ifdef _WIN32
        if (*g.seed && !g.problem && device_name(g.seed, strlen(g.seed)))
            g.problem = LN("Windows can't use this seed's name.");
#endif
        if (*g.seed && !g.problem) {
            char p[400];
            snprintf(p, sizeof p, "rando/%s", g.seed);
            if (is_dir(p)) {
                // a seed here by that name must be the same seed: both ids the same, or neither has one (seeds
                // older than seed_id.txt, which can't be told apart)
                char here[128], there[128];
                seed_id_here(g.seed, here, sizeof here);
                seed_id_there(z, g.seed, there, sizeof there);
                if (strcmp(here, there)) g.problem = LN("Another seed with the same name is here.");
            } else if (!g.seed_files) g.problem = LN("Its seed isn't here and isn't in the file.");
            else if (!seed_fits(z, g.seed)) g.problem = LN("Its seed in the file is too big.");
        }
        info->g[w++] = g;
    }
    info->n = w;
    if (!info->n) { say(err, n, LN("There are no saves in that file.")); return false; }
    return true;
no_memory:
    saves_info_free(info);
    say(err, n, LN("That file isn't a ReAwakening saves file."));
    return false;
}

void saves_info_free(SavesInfo *info) {
    free(info->g);
    info->g = NULL;
    info->n = 0;
}

bool saves_inspect(const char *zip, SavesInfo *info, char *err, size_t n) {
    char why[200];
    ZipReader *z = zip_open(zip, why, sizeof why);
    if (!z) {
        LOG("[saves] %s: %s\n", zip, why);
        say(err, n, LN("That file isn't a ReAwakening saves file."));
        return false;
    }
    bool ok = inspect(z, info, err, n);
    zip_close(z);
    return ok;
}

// ---- writing a bundle: each slot and seed from the data folder

static bool add_local_slot(ZipWriter *w, const char *seed, int slot) {
    char d[400];
    save_dir(seed, d, sizeof d);
    DIR *dir = opendir(d);
    if (!dir) return false;
    struct dirent *e;
    bool ok = true;
    while ((e = readdir(dir)) && ok) {
        if (slot_of_file(e->d_name) != slot) continue;
        char p[700], name[700];
        snprintf(p, sizeof p, "%s/%s", d, e->d_name);
        if (file_mtime(p) == 0) continue;
        snprintf(name, sizeof name, "%s/%s", d, e->d_name);
        ok = zip_add_file(w, name, p, true);
    }
    closedir(dir);
    return ok;
}
static bool add_local_seed_files(ZipWriter *w, const char *seed) {
    char d[400];
    snprintf(d, sizeof d, "rando/%s", seed);
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++) {  // the folder's own files, then exefs/
        char dd[450];
        snprintf(dd, sizeof dd, pass ? "%s/exefs" : "%s", d);
        DIR *dir = opendir(dd);
        if (!dir) continue;
        struct dirent *e;
        while ((e = readdir(dir)) && ok) {
            char rel[300], p[800], name[800];
            snprintf(rel, sizeof rel, pass ? "exefs/%s" : "%s", e->d_name);
            snprintf(p, sizeof p, "%s/%s", d, rel);
            if (!seed_file_ok(rel) || file_mtime(p) == 0) continue;
            snprintf(name, sizeof name, "rando/%s/%s", seed, rel);
            ok = zip_add_file(w, name, p, true);
        }
        closedir(dir);
    }
    return ok;
}

static const char *game_version_shown(void);

// What goes in: seeds NULL every game, else only the nseeds games named ("" vanilla); slot -1 every slot, else that one
typedef struct { const char *const *seeds; int nseeds, slot; } Pick;
static bool picked(const Pick *k, const char *seed) {
    if (!k->seeds) return true;
    for (int i = 0; i < k->nseeds; i++)
        if (!strcmp(k->seeds[i] ? k->seeds[i] : "", seed)) return true;
    return false;
}
static bool build(const char *out, const char *app, const Pick *k, char *err, size_t n) {
    Local lg, *l = &lg;
    if (!local_scan(l)) { say(err, n, LN("Couldn't write the saves file.")); return false; }
    char why[200];
    ZipWriter *w = zip_create(out, why, sizeof why);
    if (!w) {
        LOG("[saves] %s: %s\n", out, why);
        local_free(l);
        say(err, n, LN("Couldn't write the saves file."));
        return false;
    }
    size_t cap = 4096 + (size_t)l->n * SAVES_SLOTS * 200, used = 0;
    char *man = malloc(cap);
    bool ok = man != NULL;
    if (ok) used = (size_t)snprintf(man, cap, "ReAwakening saves %d\napp %s\ngame %s\n", FORMAT, app ? app : "",
                                    game_version_shown());
    bool any_save = false;
    for (int i = 0; i < l->n && ok; i++) {
        const char *seed = l->g[i].seed;
        if (!picked(k, seed)) continue;
        bool any = false;
        for (int s = 0; s < SAVES_SLOTS && ok; s++) {
            long long lt = l->g[i].mtime[s];
            if (!lt || (k->slot >= 0 && s != k->slot)) continue;
            // a save that doesn't check out stays out
            char p[500];
            char d[400];
            save_dir(seed, d, sizeof d);
            snprintf(p, sizeof p, "%s/savedata%d.bin", d, s);
            FILE *f = fopen(p, "rb");
            unsigned char *buf = malloc(SAVE_SIZE + 1);
            size_t got = f && buf ? fread(buf, 1, SAVE_SIZE + 1, f) : 0;
            if (f) fclose(f);
            const char *bad = buf ? saves_check(buf, got) : "";
            free(buf);
            if (bad) { LOG("[saves] %s left out: %s\n", p, bad); continue; }
            ok = add_local_slot(w, seed, s);
            any = any_save = true;
            if (ok && used + 300 < cap)
                used += (size_t)snprintf(man + used, cap - used, "slot %s %d %lld\n", *seed ? seed : "-", s, lt);
        }
        if (any && *seed && ok && l->g[i].seed_files) ok = add_local_seed_files(w, seed);
    }
    if (ok) ok = zip_add_mem(w, MANIFEST, man, used);
    free(man);
    local_free(l);
    if (!zip_finish(w) || !ok || !any_save) {
        remove(out);
        say(err, n, ok && !any_save ? LN("There are no saves to export.") : LN("Couldn't write the saves file."));
        return false;
    }
    return true;
}

static const char *g_app_version = "";
void saves_app_version(const char *v) { g_app_version = v ? v : ""; }
static bool export_to(const char *zip, const Pick *k, char *err, size_t n) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.part", zip);
    if (!build(tmp, g_app_version, k, err, n)) return false;
    if (!sync_file(tmp) || !replace_file(tmp, zip)) {
        remove(tmp);
        say(err, n, LN("Couldn't write the saves file."));
        return false;
    }
    sync_dir_of(zip);
    LOG("[saves] exported to %s\n", zip);
    return true;
}
bool saves_export(const char *zip, const char *app, char *err, size_t n) {
    if (app) g_app_version = app;
    Pick k = {NULL, 0, -1};
    return export_to(zip, &k, err, n);
}
bool saves_export_one(const char *zip, const char *seed, int slot, char *err, size_t n) {
    const char *one[1] = {seed ? seed : ""};
    Pick k = {one, 1, slot};
    return export_to(zip, &k, err, n);
}
bool saves_export_games(const char *zip, const char *const *seeds, int nseeds, char *err, size_t n) {
    Pick k = {seeds, nseeds, -1};
    return export_to(zip, &k, err, n);
}

// ---- import
// Backups by age, oldest first: saves-<date>-<time>.zip, then -2.zip, -3.zip, ... made in the same second
static int backup_number(const char *name) {
    const char *dash = strlen(name) > 21 ? name + 21 : "";  // (after "saves-YYYYMMDD-HHMMSS")
    return *dash == '-' ? atoi(dash + 1) : 1;
}
static int backup_order(const void *a, const void *b) {
    int c = strncmp(a, b, 21);
    return c ? c : backup_number(a) - backup_number(b);
}
// Only the names backup() makes: saves-YYYYMMDD-HHMMSS.zip or saves-YYYYMMDD-HHMMSS-N.zip (never a file of the player's)
static bool backup_name(const char *n) {
    if (strncmp(n, "saves-", 6)) return false;
    for (int i = 6; i < 21; i++)
        if (i == 14 ? n[i] != '-' : (n[i] < '0' || n[i] > '9')) return false;
    const char *t = n + 21;
    if (*t == '-') {
        if (t[1] < '0' || t[1] > '9') return false;
        for (t++; *t >= '0' && *t <= '9'; t++) {}
    }
    return !strcmp(t, ".zip");
}
// By age, oldest first. Names are local time (a daylight-saving or time-zone step back makes the newest sort first),
// so by each file's modified time (UTC); one modified after now was made while the clock was ahead of where it is now
// (a reset clock: every backup before the reset), older than every other, those in name order. Same time: by name.
typedef struct { char name[64]; long long t; bool ahead; } Backup;
static int prune_order(const void *a, const void *b) {
    const Backup *x = a, *y = b;
    if (x->ahead != y->ahead) return x->ahead ? -1 : 1;
    if (!x->ahead && x->t != y->t) return x->t < y->t ? -1 : 1;
    return backup_order(x->name, y->name);
}
// The oldest backups past KEEP_BACKUPS removed; never keep (the one just made), and with the clock behind the
// backups the earlier imports made while it was behind stay too (by age as prune_order has it, not by name)
static void prune_backups(const char *keep) {
    DIR *d = opendir(BACKUPS);
    if (!d) return;
    const char *keep_name = strrchr(keep, '/') ? strrchr(keep, '/') + 1 : keep;
    static Backup b[256];
    int k = 0;
    long long now = (long long)time(NULL);
    struct dirent *e;
    while ((e = readdir(d)) && k < 256)
        if (backup_name(e->d_name) && strlen(e->d_name) < 64 && strcmp(e->d_name, keep_name)) {
            char p[100];
            snprintf(b[k].name, 64, "%s", e->d_name);
            snprintf(p, sizeof p, BACKUPS "/%s", e->d_name);
            b[k].t = file_mtime(p);
            b[k].ahead = b[k].t > now;
            k++;
        }
    closedir(d);
    if (k < KEEP_BACKUPS) return;  // (k: the others; with the new one, KEEP_BACKUPS stay)
    qsort(b, (size_t)k, sizeof *b, prune_order);
    for (int i = 0; i < k - (KEEP_BACKUPS - 1); i++) {
        char p[100];
        snprintf(p, sizeof p, BACKUPS "/%s", b[i].name);
        remove(p);
    }
}
// The files the import replaces (each slot taken that is here), zipped into backups/saves-<date>.zip
static bool backup(const SavesInfo *info, const unsigned *take, char *made, size_t made_n) {
    made[0] = 0;
    bool any = false;
    for (int i = 0; i < info->n; i++) {
        long long mt[SAVES_SLOTS];
        local_slots(info->g[i].seed, mt);
        for (int s = 0; s < SAVES_SLOTS; s++) any |= (take[i] >> s & 1) && mt[s];
    }
    if (!any) return true;
    mkdir(BACKUPS, 0755);
    time_t now = time(NULL);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char p[100];
    for (int k = 1; k < 100; k++) {  // (two in the same second: the second one numbered)
        int m = snprintf(p, sizeof p, BACKUPS "/saves-%04d%02d%02d-%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1,
                         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        snprintf(p + m, sizeof p - (size_t)m, k > 1 ? "-%d.zip" : ".zip", k);
        if (!file_mtime(p)) break;
    }
    char why[200];
    ZipWriter *w = zip_create(p, why, sizeof why);
    if (!w) { LOG("[saves] backup %s: %s\n", p, why); return false; }
    size_t cap = 4096 + (size_t)info->n * SAVES_SLOTS * 200;
    char *man = malloc(cap);
    if (!man) { zip_finish(w); remove(p); return false; }
    size_t used = (size_t)snprintf(man, cap, "ReAwakening saves %d\napp %s\ngame %s\n", FORMAT, g_app_version,
                                   game_version_shown());
    bool ok = true;
    for (int i = 0; i < info->n && ok; i++) {
        long long mt[SAVES_SLOTS];
        local_slots(info->g[i].seed, mt);
        for (int s = 0; s < SAVES_SLOTS && ok; s++) {
            if (!(take[i] >> s & 1) || !mt[s]) continue;
            ok = add_local_slot(w, info->g[i].seed, s);
            if (used + 200 < cap)
                used += (size_t)snprintf(man + used, cap - used, "slot %s %d %lld\n",
                                         *info->g[i].seed ? info->g[i].seed : "-", s, mt[s]);
        }
    }
    ok = ok && zip_add_mem(w, MANIFEST, man, used);
    free(man);
    if (!zip_finish(w) || !ok || !sync_file(p)) { remove(p); LOG("[saves] backup %s failed\n", p); return false; }
    sync_dir(BACKUPS);
    snprintf(made, made_n, "%s", p);
    prune_backups(p);
    return true;
}

// A seed the data folder doesn't have, from the bundle: into rando/<seed>.import, then renamed into place. A failure
// leaves nothing behind (the rando tab would list a half-written folder, and the next try would add to it).
static bool import_seed(ZipReader *z, const char *seed) {
    char tmp[300], dst[300], ex[320];
    snprintf(tmp, sizeof tmp, "rando/%s.import", seed);
    snprintf(dst, sizeof dst, "rando/%s", seed);
    snprintf(ex, sizeof ex, "%s/exefs", tmp);
    if (is_dir(tmp)) plat_remove_tree(tmp);  // (an import cut off earlier)
    mkdirs(ex);
    bool ok = true;
    int files = 0;
    long long bytes = 0;
    for (int i = 0, k = zip_count(z); i < k && ok; i++) {
        ZipEntry ze;
        if (!zip_entry_at(z, i, &ze) || ze.is_dir) continue;
        Entry e = classify(ze.name);
        if (e.kind != E_SEED || strcmp(e.seed, seed)) continue;
        bytes += (long long)ze.size;
        if (++files > MAX_SEED_FILES || bytes > MAX_SEED_BYTES) {
            LOG("[saves] seed %s in the file is too big: left out\n", seed);
            ok = false;
            break;
        }
        char p[700];
        if ((size_t)snprintf(p, sizeof p, "%s/%s", tmp, e.file) >= sizeof p) { ok = false; break; }
        size_t sz = 0;
        void *b = read_entry(z, i, &sz);
        ok = b && write_file(p, b, sz);
        free(b);
    }
    if (ok) {
        sync_dir(ex);
        sync_dir(tmp);
        ok = rename(tmp, dst) == 0;
    }
    if (ok) sync_dir("rando");
    else {
        plat_remove_tree(tmp);
        LOG("[saves] couldn't add seed %s\n", seed);
    }
    return ok;
}

// A save folder as a cut-off import or save left it, made whole before anything reads or replaces it:
// - an import's old files set aside (<file>.import): put back if its save wasn't replaced yet (savedataN.bin.pending
//   still there), else removed
// - a save whose sidecar's rename didn't happen (savedataN.bin.flagsx.pending, its data already renamed): finished, as
//   runtime/services/fs.c's mount does (recover_save_flags), so a backup holds the save with its own flags
void saves_finish_dir(const char *d) {
    DIR *dir = opendir(d);
    if (!dir) return;
    char names[64][NAME_MAX_SAVES];
    int k = 0;
    struct dirent *e;
    while ((e = readdir(dir)) && k < 64) {
        size_t m = strlen(e->d_name);
        if (m < NAME_MAX_SAVES && ((m > 7 && !strcmp(e->d_name + m - 7, ".import")) ||
                                   (m > 15 && !strcmp(e->d_name + m - 15, ".flagsx.pending"))))
            snprintf(names[k++], NAME_MAX_SAVES, "%s", e->d_name);
    }
    closedir(dir);
    for (int pass = 0; pass < 2; pass++)  // (the set-aside files first: they decide nothing about the sidecars)
        for (int i = 0; i < k; i++) {
            size_t m = strlen(names[i]);
            bool aside = !strcmp(names[i] + m - 7, ".import");
            if (aside != !pass) continue;
            char p[700], base[700], data_pending[700];
            snprintf(p, sizeof p, "%s/%s", d, names[i]);
            snprintf(base, sizeof base, "%s/%.*s", d, (int)(m - (aside ? 7 : 15)), names[i]);
            int slot = slot_of_file(strrchr(base, '/') + 1);
            if (slot < 0) continue;
            snprintf(data_pending, sizeof data_pending, "%s/savedata%d.bin.pending", d, slot);
            bool replaced = !file_mtime(data_pending);
            if (aside) {
                if (replaced || file_mtime(base)) remove(p);
                else replace_file(p, base);
            } else if (replaced) {
                char flags[700];
                snprintf(flags, sizeof flags, "%s.flagsx", base);
                if (replace_file(p, flags)) LOG("[saves] finished %s\n", flags);
            }
        }
    sync_dir(d);
}
void saves_recover(void) {
    saves_finish_dir("save/save_0");
    DIR *r = opendir("rando");
    struct dirent *e;
    while (r && (e = readdir(r))) {
        if (!seed_name_ok(e->d_name, strlen(e->d_name))) continue;
        char d[400];
        save_dir(e->d_name, d, sizeof d);
        saves_finish_dir(d);
    }
    if (r) closedir(r);
}

#ifdef SAVES_TEST
int saves_test_cut;  // (tools/test_saves.c: import_slot stops dead after this many working copies, or the save's
                    // rename after them, as if cut off)
#endif

// One slot, in the order runtime/services/fs.c commits a save (its mount finishes a cut-off one the same way):
// every file of it in the bundle written as a working copy (.pending), the old files the bundle doesn't have set
// aside (<file>.import: a .flagsx of the old save must never pair with the new one, and the old save must never lose
// its own), the save renamed into place, the set-aside files removed, its sidecars renamed after it. A cut-off import
// is made whole by saves_finish_dir. false: the save wasn't replaced (the slot is as it was).
static bool import_slot(ZipReader *z, const char *seed, int slot, long long mtime) {
    enum { MAX_FILES = 16 };
    char d[400];
    save_dir(seed, d, sizeof d);
    mkdirs(d);
    // working copies of this slot left behind (saves_finish_dir already finished a pair whose save was renamed): this
    // import replaces the slot whole. The save's own working copy goes last: while it is there, a sidecar's working copy
    // means "not committed" (runtime/services/fs.c recover_save_flags, saves_finish_dir), never "the save is in place"
    char data_pending[700];
    snprintf(data_pending, sizeof data_pending, "%s/savedata%d.bin.pending", d, slot);
    DIR *dir = opendir(d);
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        char base[300];
        size_t k = strlen(e->d_name);
        if (k <= 8 || k - 8 >= sizeof base || strcmp(e->d_name + k - 8, ".pending")) continue;
        snprintf(base, sizeof base, "%.*s", (int)(k - 8), e->d_name);
        if (slot_of_file(base) != slot || is_data_file(base)) continue;
        char p[700];
        snprintf(p, sizeof p, "%s/%s", d, e->d_name);
        remove(p);
    }
    if (dir) closedir(dir);
    remove(data_pending);

    char files[MAX_FILES][NAME_MAX_SAVES], aside[MAX_FILES][NAME_MAX_SAVES];
    int nf = 0, na = 0;
    bool ok = true;
    // the save's working copy first, then its sidecars' (whatever order the zip has them in): a cut-off import never
    // leaves a sidecar's working copy without the save's, which would read as "the save is in place, finish its sidecar"
    for (int pass = 0; pass < 2 && ok; pass++)
    for (int i = 0, k = zip_count(z); i < k && ok; i++) {
        ZipEntry ze;
        if (!zip_entry_at(z, i, &ze) || ze.is_dir) continue;
        Entry en = classify(ze.name);
        if (en.kind != E_SLOT || en.slot != slot || strcmp(en.seed, seed)) continue;
        if (is_data_file(en.file) != (pass == 0)) continue;
        if (pass == 1 && nf == 0) { ok = false; break; }  // (a sidecar with no save: never a working copy of it alone)
        if (nf == MAX_FILES || strlen(en.file) + 8 >= NAME_MAX_SAVES) { ok = false; break; }
        size_t sz = 0;
        unsigned char *b = read_entry(z, i, &sz);
        if (!b || (is_data_file(en.file) && saves_check(b, sz))) { free(b); ok = false; break; }
        char p[600];
        snprintf(p, sizeof p, "%s/%s.pending", d, en.file);
        snprintf(files[nf++], NAME_MAX_SAVES, "%s", en.file);
        ok = write_file(p, b, sz);
        free(b);
#ifdef SAVES_TEST
        if (ok && saves_test_cut > 0 && --saves_test_cut == 0) return false;  // (tools/test_saves.c: cut off here)
#endif
    }
    int data = -1;
    for (int f = 0; f < nf; f++)
        if (is_data_file(files[f])) data = f;
    if (data < 0) ok = false;
    char from[600], to[600];
    if (ok) {  // this slot's files here that the bundle doesn't have (a sidecar of the old save, its screenshot)
        dir = opendir(d);
        while (ok && dir && (e = readdir(dir))) {
            if (slot_of_file(e->d_name) != slot) continue;
            bool keep = false;
            for (int f = 0; f < nf; f++) keep |= !strcmp(files[f], e->d_name);
            if (keep) continue;
            if (na == MAX_FILES || strlen(e->d_name) + 7 >= NAME_MAX_SAVES) { ok = false; break; }
            snprintf(to, sizeof to, "%s/%s", d, e->d_name);
            snprintf(from, sizeof from, "%s.import", to);
            if (replace_file(to, from)) snprintf(aside[na++], NAME_MAX_SAVES, "%s", e->d_name);
            else ok = false;
        }
        if (dir) closedir(dir);
    }
    if (ok) {
        snprintf(to, sizeof to, "%s/%s", d, files[data]);
        snprintf(from, sizeof from, "%s.pending", to);
        ok = replace_file(from, to);
#ifdef SAVES_TEST
        if (ok && saves_test_cut > 0 && --saves_test_cut == 0) return false;  // (cut off with only the save in place)
#endif
    }
    if (!ok) {  // (the save isn't replaced: the set-aside files back, every working copy gone)
        for (int a = 0; a < na; a++) {
            snprintf(to, sizeof to, "%s/%s", d, aside[a]);
            snprintf(from, sizeof from, "%s.import", to);
            replace_file(from, to);
        }
        for (int f = 0; f < nf; f++) {  // (the save's own working copy last, as above)
            if (f == data) continue;
            snprintf(from, sizeof from, "%s/%s.pending", d, files[f]);
            remove(from);
        }
        if (data >= 0) {
            snprintf(from, sizeof from, "%s/%s.pending", d, files[data]);
            remove(from);
        }
        return false;
    }
    set_mtime(to, mtime);
    sync_dir(d);
    for (int a = 0; a < na; a++) {
        snprintf(from, sizeof from, "%s/%s.import", d, aside[a]);
        remove(from);
    }
    // (a sidecar that can't be renamed now keeps its working copy: the game's next mount, or saves_finish_dir, finishes
    // it. The save is imported either way.)
    for (int f = 0; f < nf; f++) {
        if (f == data) continue;
        snprintf(to, sizeof to, "%s/%s", d, files[f]);
        snprintf(from, sizeof from, "%s.pending", to);
        if (replace_file(from, to)) set_mtime(to, mtime);
        else LOG("[saves] imported %s, but not %s yet: it is finished the next time the saves are opened\n",
                 files[data], files[f]);
    }
    sync_dir(d);
    return true;
}

bool saves_import(const char *zip, const SavesInfo *info, const unsigned *take, char *err, size_t n) {
    char why[200];
    ZipReader *z = zip_open(zip, why, sizeof why);
    if (!z) { say(err, n, LN("That file isn't a ReAwakening saves file.")); return false; }
    // checked again, as it is now (the file may have changed since it was inspected)
    SavesInfo nowi = {0}, *now = &nowi;
    bool ok = inspect(z, now, err, n);
    unsigned *t = ok ? calloc((size_t)now->n, sizeof *t) : NULL;
    ok = ok && t;
    for (int i = 0; ok && i < info->n; i++) {
        if (!take[i]) continue;
        int j = 0;
        while (j < now->n && strcmp(now->g[j].seed, info->g[i].seed)) j++;
        if (j == now->n || now->g[j].problem || (take[i] & ~now->g[j].slots)) {
            say(err, n, LN("That file changed. Pick it again."));
            ok = false;
        } else t[j] = take[i];
    }
    for (int i = 0; ok && i < now->n; i++)  // (a cut-off import or save made whole first, so the backup holds it whole)
        if (t[i]) {
            char d[400];
            save_dir(now->g[i].seed, d, sizeof d);
            saves_finish_dir(d);
        }
    char made[200] = "";
    if (ok && !backup(now, t, made, sizeof made)) {
        say(err, n, LN("Couldn't back up your saves first. Nothing was changed."));
        ok = false;
    }
    if (ok && *made) LOG("[saves] backed up the saves being replaced: %s\n", made);
    for (int i = 0; ok && i < now->n; i++) {
        const SavesGame *g = &now->g[i];
        if (!t[i]) continue;
        if (*g->seed) {
            char p[300];
            snprintf(p, sizeof p, "rando/%s", g->seed);
            if (!is_dir(p) && !import_seed(z, g->seed)) { say(err, n, LN("Couldn't add a seed.")); ok = false; break; }
        }
        for (int s = 0; s < SAVES_SLOTS && ok; s++) {
            if (!(t[i] >> s & 1)) continue;
            if (!import_slot(z, g->seed, s, g->mtime[s])) {
                say(err, n, LN("Couldn't write a save. The ones before it were imported."));
                ok = false;
            } else LOG("[saves] imported %s %s\n", *g->seed ? g->seed : "vanilla", saves_slot_name(s));
        }
    }
    free(t);
    saves_info_free(now);
    zip_close(z);
    return ok;
}

// ---- loose saves
static const char *base_name(const char *p) {
    const char *a = strrchr(p, '/');
#ifdef _WIN32
    const char *b = strrchr(p, '\\');
    if (b && (!a || b > a)) a = b;
#endif
    return a ? a + 1 : p;
}
static int loose_slot_of(const char *name) {  // savedataN.bin: N
    return !strncmp(name, "savedata", 8) && name[8] >= '0' && name[8] < '0' + SAVES_SLOTS && !strcmp(name + 9, ".bin")
               ? name[8] - '0'
               : -1;
}
static const char *loose_problem(const unsigned char *b, size_t n) {
    const char *why = b ? saves_check(b, n) : "can't be read";
    return !why ? NULL : !strncmp(why, "damaged", 7) ? LN("This save is damaged.") : LN("Not a save of this game.");
}
static unsigned char *read_disk(const char *p, size_t *sz) {  // NULL: can't be read, or too big for a save
    enum { CAP = 1 << 20 };
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    unsigned char *b = malloc(CAP + 1);
    size_t k = b ? fread(b, 1, CAP + 1, f) : 0;
    fclose(f);
    if (!b || k > CAP) { free(b); return NULL; }
    *sz = k;
    return b;
}
static SavesLoose *loose_add(SavesLooseList *l, const char *path) {
    SavesLoose *f = realloc(l->f, (size_t)(l->n + 1) * sizeof *f);
    if (!f) return NULL;
    l->f = f;
    f = &f[l->n++];
    memset(f, 0, sizeof *f);
    snprintf(f->path, sizeof f->path, "%s", path);
    return f;
}
void saves_loose_free(SavesLooseList *l) { free(l->f), l->f = NULL, l->n = 0; }

bool saves_is_bundle(const char *path) {
    char why[200];
    ZipReader *z = zip_open(path, why, sizeof why);
    bool yes = z && zip_find(z, MANIFEST) >= 0;
    if (z) zip_close(z);
    return yes;
}

bool saves_loose_inspect(const char *const *paths, int n, SavesLooseList *list) {
    saves_loose_free(list);
    for (int i = 0; i < n; i++) {
        if (list->n >= MAX_LOOSE) {  // (the rest of the picked files left out, not listed as having no save)
            LOG("[saves] %d saves listed: the other files picked are left out\n", list->n);
            break;
        }
        const char *p = paths[i], *bn = base_name(p);
        char why[200];
        ZipReader *z = zip_open(p, why, sizeof why);
        SavesLoose *f;
        if (z) {  // every savedataN.bin in it, in any folder (an emulator's save folder, zipped)
            int found = 0;
            for (int k = 0, m = zip_count(z); k < m; k++) {
                ZipEntry ze;
                if (!zip_entry_at(z, k, &ze) || ze.is_dir || ze.is_symlink) continue;
                int slot = loose_slot_of(base_name(ze.name));
                if (slot < 0 || strlen(ze.name) >= sizeof f->entry) continue;
                if (list->n >= MAX_LOOSE) { found++; break; }  // (full: this zip had saves, the list has no room)
                if (!(f = loose_add(list, p))) { zip_close(z); goto no_memory; }
                snprintf(f->name, sizeof f->name, "%s: %s", bn, ze.name);
                snprintf(f->entry, sizeof f->entry, "%s", ze.name);
                f->mtime = (long long)ze.mtime, f->to_slot = slot;
                size_t sz = 0;
                unsigned char *b = ze.size <= MAX_ENTRY ? read_entry(z, k, &sz) : NULL;
                f->problem = loose_problem(b, sz);
                free(b);
                f->take = !f->problem;
                found++;
            }
            zip_close(z);
            if (!found) {
                if (!(f = loose_add(list, p))) goto no_memory;
                snprintf(f->name, sizeof f->name, "%s", bn);
                f->problem = LN("There are no saves in that file.");
            }
            continue;
        }
        if (!(f = loose_add(list, p))) goto no_memory;
        snprintf(f->name, sizeof f->name, "%s", bn);
        f->mtime = file_mtime(p);
        f->to_slot = SDL_max(loose_slot_of(bn), 0);
        size_t sz = 0;
        unsigned char *b = read_disk(p, &sz);
        f->problem = loose_problem(b, sz);
        free(b);
        f->take = !f->problem;
    }
    return true;
no_memory:
    saves_loose_free(list);
    return false;
}

static unsigned char *loose_read(const SavesLoose *f, size_t *sz) {
    if (!*f->entry) return read_disk(f->path, sz);
    char why[200];
    ZipReader *z = zip_open(f->path, why, sizeof why);
    int i = z ? zip_find(z, f->entry) : -1;
    unsigned char *b = i >= 0 ? read_entry(z, i, sz) : NULL;
    if (z) zip_close(z);
    return b;
}
// A file that goes with a loose save named savedataN.bin: its sidecars (savedataN.bin.<x>) and screenshotN.bin, in its
// folder (of the zip, or on the disk). The name it gets in slot to; "" when it isn't one.
static void loose_companion(const char *name, int from, int to, char *out, size_t n) {
    out[0] = 0;
    char want[32];
    snprintf(want, sizeof want, "savedata%d.bin.", from);
    if (!strncmp(name, want, strlen(want)) || (!strncmp(name, "screenshot", 10) && name[10] == '0' + from &&
                                               !strcmp(name + 11, ".bin"))) {
        snprintf(out, n, "%s", name);
        out[name[0] == 's' && name[1] == 'a' ? 8 : 10] = (char)('0' + to);
        if (slot_of_file(out) != to) out[0] = 0;
    }
}
static bool loose_add_companions(ZipWriter *w, const SavesLoose *f, const char *dst_dir) {
    int from = loose_slot_of(base_name(*f->entry ? f->entry : f->path));
    if (from < 0) return true;
    char to[NAME_MAX_SAVES], name[700];
    bool ok = true;
    if (*f->entry) {
        size_t dir = (size_t)(base_name(f->entry) - f->entry);
        char why[200];
        ZipReader *z = zip_open(f->path, why, sizeof why);
        for (int i = 0, m = z ? zip_count(z) : 0; i < m && ok; i++) {
            ZipEntry ze;
            if (!zip_entry_at(z, i, &ze) || ze.is_dir || ze.is_symlink || strncmp(ze.name, f->entry, dir) ||
                strchr(ze.name + dir, '/'))
                continue;
            loose_companion(ze.name + dir, from, f->to_slot, to, sizeof to);
            if (!*to) continue;
            size_t sz = 0;
            void *b = read_entry(z, i, &sz);
            snprintf(name, sizeof name, "%s/%s", dst_dir, to);
            if (b) ok = zip_add_mem(w, name, b, sz);
            free(b);
        }
        if (z) zip_close(z);
        return ok;
    }
    char d[1100];
    snprintf(d, sizeof d, "%.*s", (int)(base_name(f->path) - f->path), f->path);
    if (!*d) snprintf(d, sizeof d, ".");
    DIR *dir = opendir(d);
    struct dirent *e;
    while (ok && dir && (e = readdir(dir))) {
        loose_companion(e->d_name, from, f->to_slot, to, sizeof to);
        if (!*to) continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", d, e->d_name);
        if (!file_mtime(p)) continue;
        snprintf(name, sizeof name, "%s/%s", dst_dir, to);
        ok = zip_add_file(w, name, p, true);
    }
    if (dir) closedir(dir);
    return ok;
}

bool saves_loose_import(const SavesLooseList *list, char *err, size_t n) {
    int taken = 0;
    for (int i = 0; i < list->n; i++) {
        const SavesLoose *f = &list->f[i];
        if (!f->take) continue;
        char p[400];
        snprintf(p, sizeof p, "rando/%s", f->to_seed);
        if (f->problem || f->to_slot < 0 || f->to_slot >= SAVES_SLOTS ||
            (*f->to_seed && (!seed_name_ok(f->to_seed, strlen(f->to_seed)) || !is_dir(p)))) {
            say(err, n, LN("That file changed. Pick it again."));
            return false;
        }
        for (int j = 0; j < i; j++)
            if (list->f[j].take && list->f[j].to_slot == f->to_slot && !strcmp(list->f[j].to_seed, f->to_seed)) {
                say(err, n, LN("Two saves go to the same slot."));
                return false;
            }
        taken++;
    }
    if (!taken) { say(err, n, LN("There are no saves in that file.")); return false; }
    // a bundle of them, as Export saves makes one: imported as any other
    mkdir("cache", 0755);
    const char *tmp = "cache/saves-loose.zip";
    char why[200];
    ZipWriter *w = zip_create(tmp, why, sizeof why);
    if (!w) { LOG("[saves] %s: %s\n", tmp, why); say(err, n, LN("Couldn't write a save. Nothing was changed.")); return false; }
    size_t cap = 4096 + (size_t)taken * 200, used = 0;
    char *man = malloc(cap);
    bool ok = man != NULL, changed = false;
    if (ok) used = (size_t)snprintf(man, cap, "ReAwakening saves %d\napp %s\ngame %s\n", FORMAT, g_app_version,
                                    game_version_shown());
    for (int i = 0; ok && i < list->n; i++) {
        const SavesLoose *f = &list->f[i];
        if (!f->take) continue;
        size_t sz = 0;
        unsigned char *b = loose_read(f, &sz);
        if (loose_problem(b, sz)) { free(b); ok = false, changed = true; break; }
        char d[400], name[500];
        save_dir(f->to_seed, d, sizeof d);
        snprintf(name, sizeof name, "%s/savedata%d.bin", d, f->to_slot);
        ok = zip_add_mem(w, name, b, sz) && loose_add_companions(w, f, d);
        free(b);
        if (ok && used + 300 < cap)
            used += (size_t)snprintf(man + used, cap - used, "slot %s %d %lld\n", *f->to_seed ? f->to_seed : "-",
                                     f->to_slot, f->mtime);
        bool first = true;  // (a seed's id along, once: inspect matches it with the seed here)
        for (int j = 0; j < i; j++) first &= !(list->f[j].take && !strcmp(list->f[j].to_seed, f->to_seed));
        char idp[300];
        snprintf(idp, sizeof idp, "rando/%s/seed_id.txt", f->to_seed);
        if (ok && *f->to_seed && first && file_mtime(idp)) ok = zip_add_file(w, idp, idp, true);
    }
    ok = ok && zip_add_mem(w, MANIFEST, man, used);
    free(man);
    if (!zip_finish(w) || !ok) {
        remove(tmp);
        say(err, n, changed ? LN("That file changed. Pick it again.") : LN("Couldn't write a save. Nothing was changed."));
        return false;
    }
    SavesInfo info = {0};
    ok = saves_inspect(tmp, &info, err, n);
    unsigned *take = ok ? calloc((size_t)info.n, sizeof *take) : NULL;
    ok = ok && take;
    for (int i = 0; ok && i < info.n; i++) {
        if (info.g[i].problem) { say(err, n, info.g[i].problem); ok = false; }
        else take[i] = info.g[i].slots;
    }
    ok = ok && saves_import(tmp, &info, take, err, n);
    free(take);
    saves_info_free(&info);
    remove(tmp);
    return ok;
}

// ---- the game version, for the manifest (a save is the same on all of them: docs/save-format.md)
#include "game_addresses.h"
static const char *game_version_shown(void) {
    static char v[48];
    if (!v[0]) {
        const GameVersion *g = game_version_of("extracted");
        snprintf(v, sizeof v, "%s", g ? g->label : "");
    }
    return v;
}
