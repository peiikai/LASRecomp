// Mods: the list on the start screen and the files the game reads from them (runtime/mods.h).
#include "mods.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../third_party/yyjson/yyjson.h"
#include "i18n_mark.h"  // (the reasons below: shown on the Mods page in the menus' language)
#include "platform.h"  // (Windows: win_compat.h's mkdir)
#include "rt.h"
#if LARECOMP_IOSEXPORT
#include "zipfile.h"
#endif

static Mod *g_mods;
static int g_nmods;
static char g_game[32];  // the game's release ("1.0.1"); "" not known

static bool is_dir(const char *p) {
    struct stat sb;
    return stat(p, &sb) == 0 && S_ISDIR(sb.st_mode);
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

// every file under root/rel, as paths relative to root ("region_common/ui/x.bfres"), sorted
static void walk(const char *root, const char *rel, Names *out, int depth) {
    char p[1400];
    snprintf(p, sizeof p, "%s%s%s", root, rel[0] ? "/" : "", rel);
    DIR *d = opendir(p);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;  // (".", "..", and the hidden files Finder and Explorer leave)
        char r2[1024], h2[1400];
        snprintf(r2, sizeof r2, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        snprintf(h2, sizeof h2, "%s/%s", root, r2);
        struct stat sb;
        if (stat(h2, &sb)) continue;
        if (S_ISDIR(sb.st_mode)) { if (depth < 16) walk(root, r2, out, depth + 1); }
        else if (S_ISREG(sb.st_mode)) names_add(out, r2);
    }
    closedir(d);
}
static void mod_files(const Mod *m, Names *out) {
    memset(out, 0, sizeof *out);
    if (m->romfs[0]) walk(m->romfs, "", out, 0);
    if (out->n) qsort(out->v, out->n, sizeof *out->v, str_cmp);
}

// A mod's romfs folder: dir/romfs, or one a few folders down - mods made for emulators come in their folder layouts
// (atmosphere/contents/<program ID>/romfs, or a folder named after the mod around it)
static bool find_named(const char *dir, const char *name, int depth, char *out, size_t cap) {
    char p[1400];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    if (is_dir(p)) { snprintf(out, cap, "%s", p); return true; }
    if (depth >= 4) return false;
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (is_dir(p)) found = find_named(p, name, depth + 1, out, cap);
    }
    closedir(d);
    return found;
}

static void read_json(Mod *m, const char *dir) {
    char p[1400];
    snprintf(p, sizeof p, "%s/mod.json", dir);
    struct stat sb;
    if (stat(p, &sb)) return;
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_file(p, YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_COMMENTS, NULL, &err);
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
        if (s && s[0]) snprintf(strs[k].dst, strs[k].cap, "%s", s);
    }
    m->gameplay = yyjson_get_bool(yyjson_obj_get(root, "gameplay"));
    yyjson_val *games = yyjson_obj_get(root, "game");
    if (yyjson_is_str(games)) snprintf(m->games, sizeof m->games, "%s", yyjson_get_str(games));
    else if (yyjson_is_arr(games)) {
        size_t i, n;
        yyjson_val *g;
        yyjson_arr_foreach(games, i, n, g) {
            if (!yyjson_is_str(g)) continue;
            size_t l = strlen(m->games);
            snprintf(m->games + l, sizeof m->games - l, "%s%s", l ? ", " : "", yyjson_get_str(g));
        }
    }
    yyjson_doc_free(doc);
}

static void read_mod(Mod *m, const char *id) {
    memset(m, 0, sizeof *m);
    snprintf(m->id, sizeof m->id, "%s", id);
    snprintf(m->name, sizeof m->name, "%s", id);
    char dir[1100], p[1400];
    snprintf(dir, sizeof dir, MODS_DIR "/%s", id);
    read_json(m, dir);
    if (!find_named(dir, "romfs", 0, m->romfs, sizeof m->romfs)) m->romfs[0] = 0;
    m->exefs = find_named(dir, "exefs", 0, p, sizeof p) || find_named(dir, "exefs_patches", 0, p, sizeof p);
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

// which files of each mod (on) a mod above it also has, and with which mods it overlaps
static void find_overlaps(void) {
    Names *files = calloc(g_nmods ? g_nmods : 1, sizeof *files);
    for (int i = 0; i < g_nmods; i++)
        if (g_mods[i].on && mods_game_ok(&g_mods[i])) mod_files(&g_mods[i], &files[i]);
    for (int i = 0; i < g_nmods; i++) {
        Mod *m = &g_mods[i];
        m->files = files[i].n;
        if (!files[i].n) mod_files(m, &files[i]), m->files = files[i].n;  // (off: counted all the same)
        if (!m->on) continue;
        for (int j = 0; j < g_nmods; j++) {
            if (j == i || !g_mods[j].on || !files[j].n) continue;
            int both = 0;
            for (int k = 0; k < files[i].n; k++) both += names_has(&files[j], files[i].v[k]);
            if (!both) continue;
            if (j < i) m->shadowed += both;
            size_t l = strlen(m->over);
            if (l < sizeof m->over - 8) snprintf(m->over + l, sizeof m->over - l, "%s%s", l ? ", " : "", g_mods[j].name);
        }
    }
    for (int i = 0; i < g_nmods; i++) names_free(&files[i]);
    free(files);
}

void mods_scan(void) {
    free(g_mods), g_mods = NULL, g_nmods = 0;
    Names ids = {0};
    DIR *d = opendir(MODS_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            char p[1100];
            if (e->d_name[0] == '.') continue;  // (".adding-...": a zip being unpacked)
            snprintf(p, sizeof p, MODS_DIR "/%s", e->d_name);
            if (is_dir(p)) names_add(&ids, e->d_name);
        }
        closedir(d);
    }
    if (ids.n) qsort(ids.v, ids.n, sizeof *ids.v, str_cmp);
    g_mods = calloc(ids.n ? ids.n : 1, sizeof *g_mods);
    bool *placed = calloc(ids.n ? ids.n : 1, 1);
    FILE *f = fopen(MODS_DIR "/order.txt", "r");
    char line[256];
    while (f && fgets(line, sizeof line, f)) {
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
    bool ok = plat_remove_tree(p);
    LOG("[mods] removed %s%s\n", g_mods[i].id, ok ? "" : " (failed)");
    mods_scan();
    write_order();
    return ok;
}

#if LARECOMP_IOSEXPORT
static bool same_ci(const char *a, const char *b) {  // (ASCII, case ignored: strcasecmp isn't on Windows)
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

// the zip's own name without .zip, made safe for a folder name
static void zip_stem(const char *zip, char *out, size_t cap) {
    const char *b = zip;
    for (const char *c = zip; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    size_t n = 0;
    for (const char *c = b; *c && n + 1 < cap; c++) {
        if (same_ci(c, ".zip")) break;
        char ch = *c;
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') ch = '_';
        out[n++] = ch;
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '.')) n--;  // (Windows refuses a folder ending in either)
    out[n] = 0;
    if (!n || out[0] == '.') snprintf(out, cap, "mod");
}

bool mods_add_zip(const char *zip, char *why, size_t why_size) {
    char stem[128], tmp[1100], from[1100], to[1100], p[1400];
    zip_stem(zip, stem, sizeof stem);
    mkdir(MODS_DIR, 0755);
    snprintf(tmp, sizeof tmp, MODS_DIR "/.adding-%s", stem);
    plat_remove_tree(tmp);  // (left from an import cut off partway)
    mkdir(tmp, 0755);
    char zwhy[300] = "";
    ZipReader *z = zip_open(zip, zwhy, sizeof zwhy);
    bool ok = z && zip_extract(z, NULL, tmp, zwhy, sizeof zwhy, NULL);
    if (z) zip_close(z);
    if (!ok) {
        LOG("[mods] can't unpack %s: %s\n", zip, zwhy);
        snprintf(why, why_size, LN("Couldn't unpack the zip."));
        plat_remove_tree(tmp);
        return false;
    }
    // a zip holding one folder (the mod's, by its name): that folder is the mod. Not when that folder is romfs or
    // an emulator's layout: the zip itself is the mod then.
    snprintf(from, sizeof from, "%s", tmp);
    DIR *d = opendir(tmp);
    int n = 0;
    char only[256] = "";
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "__MACOSX")) continue;
        n++;
        snprintf(p, sizeof p, "%s/%s", tmp, e->d_name);
        if (is_dir(p)) snprintf(only, sizeof only, "%s", e->d_name);
        else only[0] = 0, n += 100;  // (files at the top: the zip is the mod)
    }
    if (d) closedir(d);
    if (n == 1 && only[0] && !same_ci(only, "romfs") && !same_ci(only, "exefs") && !same_ci(only, "atmosphere") &&
        !same_ci(only, "contents")) {
        snprintf(from, sizeof from, "%s/%s", tmp, only);
        snprintf(stem, sizeof stem, "%s", only);
    }
    char found[1100];
    snprintf(p, sizeof p, "%s/mod.json", from);
    struct stat sb;
    if (!find_named(from, "romfs", 0, found, sizeof found) && stat(p, &sb)) {
        snprintf(why, why_size, LN("No romfs folder in this zip."));
        plat_remove_tree(tmp);
        return false;
    }
    snprintf(to, sizeof to, MODS_DIR "/%s", stem);
    if (is_dir(to)) {
        snprintf(why, why_size, "%s", LN("A mod with this name is already there."));
        plat_remove_tree(tmp);
        return false;
    }
    if (rename(from, to)) {
        LOG("[mods] can't move %s to %s: %s\n", from, to, strerror(errno));
        snprintf(why, why_size, LN("Couldn't add the mod."));
        plat_remove_tree(tmp);
        return false;
    }
    plat_remove_tree(tmp);
    LOG("[mods] added %s from %s\n", stem, zip);
    // on, at the top of the list
    mods_scan();
    for (int i = 0; i < g_nmods; i++) {
        if (strcmp(g_mods[i].id, stem)) continue;
        Mod m = g_mods[i];
        memmove(g_mods + 1, g_mods, sizeof *g_mods * i);
        g_mods[0] = m;
        g_mods[0].on = true;
        break;
    }
    write_order();
    mods_scan();
    return true;
}
#else
bool mods_add_zip(const char *zip, char *why, size_t why_size) {
    (void)zip;
    snprintf(why, why_size, LN("Adding a zip isn't supported here yet."));
    return false;
}
#endif

// ------------------------------------------------------------------ the game's side
// The files of the mods that are on, one per romfs path (the mod highest in the list), sorted by path
typedef struct { char *rel, *host; } ModFile;
static ModFile *g_files;
static int g_nfiles;
extern char rt_mods_on[512];  // (runtime/crash_explain.c: the crash dialog names them)
#define g_on_names rt_mods_on
static int file_cmp(const void *a, const void *b) { return strcmp(((const ModFile *)a)->rel, ((const ModFile *)b)->rel); }

void mods_unmount(void) {
    for (int i = 0; i < g_nfiles; i++) free(g_files[i].rel), free(g_files[i].host);
    free(g_files), g_files = NULL, g_nfiles = 0;
    g_on_names[0] = 0;
}

void mods_mount(void) {
    mods_unmount();
    if (getenv("LARECOMP_NO_MODS")) {  // (Start without mods; tests)
        LOG("[mods] off for this start\n");
        return;
    }
    mods_scan();
    int cap = 0, on = 0;
    for (int i = 0; i < g_nmods; i++) {
        const Mod *m = &g_mods[i];
        if (!m->on) continue;
        if (!mods_game_ok(m)) {
            LOG("[mods] %s: made for game %s, this is %s: not loaded\n", m->name, m->games, g_game);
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
        size_t l = strlen(g_on_names);
        snprintf(g_on_names + l, sizeof g_on_names - l, "%s%s%s%s", l ? ", " : "", m->name, m->version[0] ? " " : "",
                 m->version);
        on++;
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
const char *mods_on_names(void) { return g_on_names; }
