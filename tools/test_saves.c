// Save bundles (runtime/saves.c) on synthetic saves, without game data: export, inspect and import (backups,
// sidecars, seeds, damaged saves, unsafe names, a different seed by the same name, many seeds, cut-off imports, loose
// saves, the Android fork's export, imports cut off at every working copy, backups with the clock behind, size caps).
//
// python3 tools/test_saves.py (CI too; it builds this with the flags each platform needs)
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#endif

#include "game_addresses.h"
#include "saves.h"
#include "zipfile.h"
#include "test_saves_fork_zip.h"

void test_saves_mount(const char *save_dir);  // (tools/test_saves_mount.c)
const GameVersion *game_version_of(const char *game_dir) { (void)game_dir; return NULL; }  // (no game files here)
// (every platform: no shell; a folder's files, its folders, then itself)
bool plat_remove_tree(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return remove(dir) == 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) plat_remove_tree(p);
        else remove(p);
    }
    closedir(d);
    return rmdir(dir) == 0;
}

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static uint32_t crc(const uint8_t *p, size_t n) {
    uint32_t c = 0xEDB88320u;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return c;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24; }
// A save that passes the game's checks; tag marks it apart
static void make_save(uint8_t *b, uint8_t tag) {
    memset(b, 0, 0x5EE0);
    put32(b, 0xE);
    b[0x40] = tag;
    b[0x1000] = tag;
    put32(b + 0x5EC4, 0);
    put32(b + 0x5EC4, crc(b + 0xE0, 0x5EE0 - 0xE0));
    put32(b + 4, 0);
    put32(b + 4, crc(b, 0xE0));
}
static void mkdirs(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
}
static void write_bytes(const char *path, const void *b, size_t n, long long mtime) {
    char d[1024];
    snprintf(d, sizeof d, "%s", path);
    char *s = strrchr(d, '/');
    if (s) *s = 0, mkdirs(d);
    FILE *f = fopen(path, "wb");
    fwrite(b, 1, n, f);
    fclose(f);
    if (mtime) {
        struct utimbuf u = {(time_t)mtime, (time_t)mtime};
        utime(path, &u);
    }
}
static void write_save(const char *path, uint8_t tag, long long mtime) {
    static uint8_t b[0x5EE0];
    make_save(b, tag);
    write_bytes(path, b, sizeof b, mtime);
}
static int tag_of(const char *path) {
    uint8_t b[0x5EE0];
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    return n == sizeof b ? b[0x40] : -1;
}
static bool exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}
static long long mtime_of(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 ? (long long)st.st_mtime : 0;
}
static int count_files(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int k = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.') k++;
    closedir(d);
    return k;
}
static const SavesGame *game(const SavesInfo *i, const char *seed) {
    for (int k = 0; k < i->n; k++)
        if (!strcmp(i->g[k].seed, seed)) return &i->g[k];
    return NULL;
}

int main(void) {
    char root[400];
    const char *tmp = getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp || !*tmp) tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMP");
#endif
    snprintf(root, sizeof root, "%s/lasrecomp-test-saves-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(root)) return 1;
    char A[300], B[300], bundle[300];
    snprintf(A, sizeof A, "%s/A", root), snprintf(B, sizeof B, "%s/B", root);
    snprintf(bundle, sizeof bundle, "%s/bundle.zip", root);
    mkdirs(A), mkdirs(B);
    long long t0 = 1700000000;

    // ---- data folder A: vanilla files 1 and autosave, a seed with two slots (one with a flags sidecar), an old seed
    chdir(A);
    write_save("save/save_0/savedata0.bin", 1, t0);
    write_bytes("save/save_0/screenshot0.bin", "shot", 4, t0);
    write_save("save/save_0/savedata3.bin", 4, t0);
    write_bytes("save/save_0/savedata3.bin.pending", "junk", 4, t0);  // (a working copy: never exported)
    write_save("rando/Zora1/save/save_0/savedata0.bin", 11, t0);
    write_bytes("rando/Zora1/save/save_0/savedata0.bin.flagsx", "FLAGS-A", 7, t0);
    write_save("rando/Zora1/save/save_0/savedata1.bin", 12, t0);
    write_bytes("rando/Zora1/seed.json", "{\"seed\":1}", 10, 0);
    write_bytes("rando/Zora1/seed_id.txt", "AAAAA-11111\n", 12, 0);
    write_bytes("rando/Zora1/exefs/1.0.0.pchtxt", "patch", 5, 0);
    write_bytes("rando/Zora1/romfs/Game.bin", "GAMEFILE", 8, 0);  // (game files: never exported)
    write_save("rando/Old2/save/save_0/savedata2.bin", 22, t0);    // (an older seed: no seed.json)
    write_bytes("rando/Old2/romfs/x.bin", "GAMEFILE", 8, 0);
    write_bytes("rando/NoSaves/seed.json", "{}", 2, 0);           // (a seed nobody played: not exported)

    char err[200];
    CHECK(saves_any());
    CHECK(saves_export(bundle, "vtest", err, sizeof err));
    ZipReader *z = zip_open(bundle, err, sizeof err);
    CHECK(z != NULL);
    if (z) {
        CHECK(zip_find(z, "save/save_0/savedata0.bin") >= 0);
        CHECK(zip_find(z, "save/save_0/screenshot0.bin") >= 0);
        CHECK(zip_find(z, "save/save_0/savedata3.bin.pending") < 0);
        CHECK(zip_find(z, "rando/Zora1/save/save_0/savedata0.bin.flagsx") >= 0);
        CHECK(zip_find(z, "rando/Zora1/seed.json") >= 0);
        CHECK(zip_find(z, "rando/Zora1/exefs/1.0.0.pchtxt") >= 0);
        CHECK(zip_find(z, "rando/Zora1/romfs/Game.bin") < 0);
        CHECK(zip_find(z, "rando/Old2/romfs/x.bin") < 0);
        CHECK(zip_find(z, "rando/NoSaves/seed.json") < 0);
        size_t msz = 0;
        int mi = zip_find(z, "lasrecomp-saves.txt");
        char *m = mi >= 0 ? zip_read(z, mi, &msz) : NULL;
        CHECK(m && msz > 20 && !strncmp(m, "ReAwakening saves 1\n", 20));
        free(m);
        zip_close(z);
    }
    SavesInfo info = {0};
    CHECK(saves_inspect(bundle, &info, err, sizeof err));
    CHECK(info.n == 3 && !strcmp(info.app, "vtest"));
    const SavesGame *v = game(&info, ""), *zr = game(&info, "Zora1"), *old = game(&info, "Old2");
    CHECK(v && v->slots == 0x9 && v->mtime[0] == t0 && !v->problem);
    CHECK(zr && zr->slots == 0x3 && zr->seed_files && !zr->problem);
    CHECK(old && old->slots == 0x4 && !old->seed_files && !old->problem);  // (the seed is here in A)

    // ---- into an empty data folder B: vanilla and Zora1 import; Old2 can't (its seed isn't in B or in the file)
    chdir(B);
    CHECK(saves_inspect(bundle, &info, err, sizeof err));
    old = game(&info, "Old2");
    CHECK(old && old->problem);
    unsigned take[8] = {0};
    for (int i = 0; i < info.n; i++) take[i] = info.g[i].problem ? 0 : info.g[i].slots;
    CHECK(saves_import(bundle, &info, take, err, sizeof err));
    CHECK(tag_of("save/save_0/savedata0.bin") == 1 && tag_of("save/save_0/savedata3.bin") == 4);
    CHECK(exists("save/save_0/screenshot0.bin"));
    CHECK(mtime_of("save/save_0/savedata0.bin") == t0);
    CHECK(tag_of("rando/Zora1/save/save_0/savedata0.bin") == 11 && exists("rando/Zora1/save/save_0/savedata0.bin.flagsx"));
    CHECK(exists("rando/Zora1/seed.json") && exists("rando/Zora1/exefs/1.0.0.pchtxt"));
    CHECK(!exists("rando/Zora1/romfs") && !exists("rando/Old2"));
    CHECK(!exists("backups"));  // (nothing was replaced: no backup)

    // ---- over existing slots: backup first, an old sidecar the bundle lacks goes
    write_save("save/save_0/savedata0.bin", 99, t0 + 50);
    write_bytes("save/save_0/savedata0.bin.dpad", "old", 3, t0 + 50);
    CHECK(saves_inspect(bundle, &info, err, sizeof err));
    memset(take, 0, sizeof take);
    for (int i = 0; i < info.n; i++)
        if (!info.g[i].seed[0]) take[i] = 1;  // (file 1 only)
    CHECK(saves_import(bundle, &info, take, err, sizeof err));
    CHECK(tag_of("save/save_0/savedata0.bin") == 1 && !exists("save/save_0/savedata0.bin.dpad"));
    CHECK(!exists("save/save_0/savedata0.bin.dpad.import"));
    CHECK(count_files("backups") == 1);
    CHECK(!exists("save/save_0/savedata0.bin.pending"));

    // ---- a damaged save, unsafe names, a different seed by the same name
    char bad[300];
    snprintf(bad, sizeof bad, "%s/bad.zip", root);
    ZipWriter *w = zip_create(bad, err, sizeof err);
    static uint8_t sb[0x5EE0];
    make_save(sb, 7);
    sb[0x2000] ^= 1;  // (body CRC no longer matches)
    zip_add_mem(w, "save/save_0/savedata1.bin", sb, sizeof sb);
    make_save(sb, 8);
    zip_add_mem(w, "../escape.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/../save/save_0/savedata2.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Zora1/../../x/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Zora1/save/save_0/savedata2.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Zora1/seed_id.txt", "BBBBB-22222\n", 12);
    const char *man = "ReAwakening saves 1\napp x\ngame y\nslot - 1 5\nslot Zora1 2 5\n";
    zip_add_mem(w, "lasrecomp-saves.txt", man, strlen(man));
    CHECK(zip_finish(w));
    CHECK(saves_inspect(bad, &info, err, sizeof err));
    v = game(&info, ""), zr = game(&info, "Zora1");
    CHECK(v && v->problem && !v->slots);
    CHECK(zr && zr->problem);  // (another seed called Zora1)
    CHECK(info.n == 2);
    // a newer format, and not a bundle at all
    w = zip_create(bad, err, sizeof err);
    zip_add_mem(w, "lasrecomp-saves.txt", "ReAwakening saves 9\n", 20);
    zip_finish(w);
    CHECK(!saves_inspect(bad, &info, err, sizeof err) && strstr(err, "newer"));
    write_bytes(bad, "not a zip", 9, 0);
    CHECK(!saves_inspect(bad, &info, err, sizeof err));

    // ---- many seeds: none left out (the list grows as needed)
    char C[300];
    snprintf(C, sizeof C, "%s/C", root);
    mkdirs(C);
    chdir(C);
    enum { MANY = 150 };
    for (int i = 0; i < MANY; i++) {
        char p[200];
        snprintf(p, sizeof p, "rando/Many%03d/save/save_0/savedata0.bin", i);
        write_save(p, (uint8_t)i, t0);
        snprintf(p, sizeof p, "rando/Many%03d/seed.json", i);
        write_bytes(p, "{}", 2, 0);
    }
    char many[300];
    snprintf(many, sizeof many, "%s/many.zip", root);
    CHECK(saves_export(many, "vtest", err, sizeof err));
    CHECK(saves_inspect(many, &info, err, sizeof err));
    CHECK(info.n == MANY && game(&info, "Many000") && game(&info, "Many149"));

    // ---- back in B: an import cut off earlier (a seed's .import folder, a sidecar's working copy) is cleared
    chdir(B);
    write_bytes("rando/Zora2.import/stale.txt", "old", 3, 0);
    write_save("save/save_0/savedata1.bin", 55, t0);
    write_bytes("save/save_0/savedata1.bin.flagsx.pending", "OLD", 3, t0);
    w = zip_create(bad, err, sizeof err);
    make_save(sb, 61);
    zip_add_mem(w, "save/save_0/savedata1.bin", sb, sizeof sb);
    make_save(sb, 62);
    zip_add_mem(w, "rando/Zora2/save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Zora2/seed.json", "{}", 2);
    zip_add_mem(w, "rando/Zora2/seed_id.txt", "CCCCC-33333\n", 12);
    // (the name before the rename: earlier test builds' files still import)
    man = "LAS Recomp saves 1\napp x\ngame y\nslot - 1 5\nslot Zora2 0 5\n";
    zip_add_mem(w, "lasrecomp-saves.txt", man, strlen(man));
    CHECK(zip_finish(w));
    // old backups, one made in the same second as the oldest: the oldest goes first when the import makes the 21st
    // (each modified when its name says, as backups are pruned by that: not now, which is newer than the backup an
    // earlier step made)
    write_bytes("backups/saves-20200101-000000.zip", "x", 1, 1577836800);
    write_bytes("backups/saves-20200101-000000-2.zip", "x", 1, 1577836800);
    for (int i = 1; i <= 17; i++) {
        char p[100];
        snprintf(p, sizeof p, "backups/saves-20200101-0000%02d.zip", i);
        write_bytes(p, "x", 1, 1577836800 + i);
    }
    CHECK(count_files("backups") == 20);
    CHECK(saves_inspect(bad, &info, err, sizeof err) && info.n == 2);
    unsigned all[2] = {info.g[0].slots, info.g[1].slots};
    CHECK(saves_import(bad, &info, all, err, sizeof err));
    CHECK(tag_of("save/save_0/savedata1.bin") == 61 && !exists("save/save_0/savedata1.bin.flagsx.pending"));
    CHECK(!exists("save/save_0/savedata1.bin.flagsx") && !exists("save/save_0/savedata1.bin.flagsx.import"));
    CHECK(tag_of("rando/Zora2/save/save_0/savedata0.bin") == 62 && exists("rando/Zora2/seed.json"));
    CHECK(!exists("rando/Zora2.import") && !exists("rando/Zora2/stale.txt"));
    CHECK(count_files("backups") == 20);
    CHECK(!exists("backups/saves-20200101-000000.zip") && exists("backups/saves-20200101-000000-2.zip"));

    // ---- a seed here without a seed_id.txt, and the bundle's has one: can't be the same seed
    remove("rando/Zora2/seed_id.txt");
    CHECK(saves_inspect(bad, &info, err, sizeof err));
    zr = game(&info, "Zora2");
    CHECK(zr && zr->problem);

    // ---- names Windows reads as another file: left out
    w = zip_create(bad, err, sizeof err);
    make_save(sb, 70);
    zip_add_mem(w, "save/save_0/savedata2.bin", sb, sizeof sb);
    zip_add_mem(w, "save/save_0/savedata2.bin.x:stream", "s", 1);
    zip_add_mem(w, "save/save_0/savedata2.bin.flagsx.", "s", 1);
    zip_add_mem(w, "rando/Dot./save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Space /save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/con.txt/save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/COM3/save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Fine/a:b", "s", 1);
    zip_add_mem(w, "rando/Fine/save/save_0/savedata0.bin", sb, sizeof sb);
    zip_add_mem(w, "rando/Fine/seed.json", "{}", 2);
    man = "ReAwakening saves 1\napp x\ngame y\n";
    zip_add_mem(w, "lasrecomp-saves.txt", man, strlen(man));
    CHECK(zip_finish(w));
    CHECK(saves_inspect(bad, &info, err, sizeof err));
    // (device names are seed names everywhere but Windows, where they are listed as not importable; here neither
    // seed is in the file or the folder)
    CHECK(info.n == 4 && game(&info, "") && game(&info, "Fine"));
    CHECK(game(&info, "COM3") && game(&info, "COM3")->problem && game(&info, "con.txt")->problem);
    unsigned two[4] = {0};
    for (int i = 0; i < info.n; i++) two[i] = info.g[i].problem ? 0 : info.g[i].slots;
    CHECK(saves_import(bad, &info, two, err, sizeof err));
    CHECK(tag_of("save/save_0/savedata2.bin") == 70 && count_files("rando/Fine") == 3);  // (save, seed.json, exefs)
    CHECK(!exists("save/save_0/savedata2.bin.x:stream"));

    // ---- cut off mid-import: old files set aside before the save was replaced come back; after, they go
    write_save("save/save_0/savedata2.bin.pending", 80, t0);
    write_bytes("save/save_0/savedata2.bin.flagsx.import", "KEEP", 4, t0);
    write_save("save/save_0/savedata0.bin", 81, t0);
    write_bytes("save/save_0/savedata0.bin.flagsx.import", "GONE", 4, t0);
    // a game save whose sidecar rename didn't happen (its data already renamed): finished, not dropped
    write_save("save/save_0/savedata3.bin", 82, t0);
    write_bytes("save/save_0/savedata3.bin.flagsx", "OLD", 3, t0);
    write_bytes("save/save_0/savedata3.bin.flagsx.pending", "NEW", 3, t0);
    saves_recover();
    CHECK(tag_of("save/save_0/savedata2.bin") == 70 && exists("save/save_0/savedata2.bin.flagsx"));
    CHECK(!exists("save/save_0/savedata2.bin.flagsx.import") && !exists("save/save_0/savedata0.bin.flagsx.import"));
    CHECK(!exists("save/save_0/savedata0.bin.flagsx"));
    FILE *ff = fopen("save/save_0/savedata3.bin.flagsx", "rb");
    char fl[8] = "";
    if (ff) fread(fl, 1, 7, ff), fclose(ff);
    CHECK(!strcmp(fl, "NEW") && !exists("save/save_0/savedata3.bin.flagsx.pending"));
    saves_info_free(&info);

    // ---- one save out of A: only that slot (with its sidecar) and its seed; a slot with no save is refused
    chdir(A);
    char one[300];
    snprintf(one, sizeof one, "%s/one.zip", root);
    CHECK(saves_export_one(one, "Zora1", 0, err, sizeof err));
    z = zip_open(one, err, sizeof err);
    CHECK(z != NULL);
    if (z) {
        CHECK(zip_find(z, "rando/Zora1/save/save_0/savedata0.bin") >= 0);
        CHECK(zip_find(z, "rando/Zora1/save/save_0/savedata0.bin.flagsx") >= 0);
        CHECK(zip_find(z, "rando/Zora1/save/save_0/savedata1.bin") < 0 && zip_find(z, "save/save_0/savedata0.bin") < 0);
        CHECK(zip_find(z, "rando/Zora1/seed.json") >= 0);
        zip_close(z);
    }
    CHECK(saves_is_bundle(one));
    CHECK(!saves_export_one(one, "", 1, err, sizeof err) && strstr(err, "no saves"));
    // some games: every slot of each ticked one with its seed, nothing of the others
    const char *some[2] = {"", "Zora1"};
    CHECK(saves_export_games(one, some, 2, err, sizeof err));
    z = zip_open(one, err, sizeof err);
    CHECK(z != NULL);
    if (z) {
        CHECK(zip_find(z, "save/save_0/savedata0.bin") >= 0 && zip_find(z, "save/save_0/savedata3.bin") >= 0);
        CHECK(zip_find(z, "rando/Zora1/save/save_0/savedata0.bin") >= 0 && zip_find(z, "rando/Zora1/save/save_0/savedata1.bin") >= 0);
        CHECK(zip_find(z, "rando/Zora1/seed.json") >= 0);
        CHECK(zip_find(z, "rando/Old2/save/save_0/savedata2.bin") < 0);
        zip_close(z);
    }
    const char *none[1] = {"NoSuchSeed"};
    CHECK(!saves_export_games(one, none, 1, err, sizeof err) && strstr(err, "no saves"));
    // the games here: with saves only, vanilla first and the seeds by name; all: every seed folder
    CHECK(saves_here(&info, false));
    CHECK(info.n == 3 && !*info.g[0].seed && !strcmp(info.g[1].seed, "Old2") && !strcmp(info.g[2].seed, "Zora1"));
    CHECK(info.g[2].slots == 0x3 && info.g[0].slots == 0x9);
    CHECK(saves_here(&info, true) && info.n == 4 && game(&info, "NoSaves") && !game(&info, "NoSaves")->slots);
    saves_info_free(&info);

    // ---- loose saves into data folder L: an emulator's files, one with sidecars next to it, a zip of a save folder
    char L[300], E[300];
    snprintf(L, sizeof L, "%s/L", root), snprintf(E, sizeof E, "%s/E", root);
    mkdirs(L), mkdirs(E);
    chdir(E);
    write_save("emu/savedata0.bin", 90, t0);
    uint8_t dmg[0x5EE0];
    make_save(dmg, 91);
    dmg[0x1000] ^= 0xFF;
    write_bytes("emu/savedata1.bin", dmg, sizeof dmg, t0);
    write_save("other/savedata2.bin", 92, t0);
    write_bytes("other/savedata2.bin.flagsx", "EMUFLAGS", 8, t0);
    write_bytes("other/screenshot2.bin", "SHOT2", 5, t0);
    write_bytes("other/savedata0.bin.flagsx", "NOTMINE", 7, t0);  // (another slot's: stays behind)
    write_bytes("notes.txt", "hello", 5, t0);
    uint8_t sv[0x5EE0];
    make_save(sv, 93);
    w = zip_create("loose.zip", err, sizeof err);
    zip_add_mem(w, "0100/0/savedata3.bin", sv, sizeof sv);
    zip_add_mem(w, "0100/0/savedata3.bin.dpad", "DPAD", 4);
    zip_add_mem(w, "0100/savedata3.bin.dpad", "WRONGDIR", 8);
    CHECK(zip_finish(w));
    w = zip_create("empty.zip", err, sizeof err);
    zip_add_mem(w, "readme.txt", "x", 1);
    CHECK(zip_finish(w));
    CHECK(!saves_is_bundle("loose.zip"));
    char lp[6][400];
    const char *names[6] = {"emu/savedata0.bin", "emu/savedata1.bin", "other/savedata2.bin", "loose.zip", "notes.txt",
                            "empty.zip"};
    const char *paths[6];
    for (int i = 0; i < 6; i++) snprintf(lp[i], sizeof lp[i], "%s/%s", E, names[i]), paths[i] = lp[i];
    chdir(L);
    write_save("save/save_0/savedata0.bin", 50, t0);
    write_bytes("rando/Seed9/seed_id.txt", "SEED9\n", 6, 0);
    write_bytes("rando/Seed9/seed.json", "{}", 2, 0);
    SavesLooseList ll = {0};
    CHECK(saves_loose_inspect(paths, 6, &ll) && ll.n == 6);
    if (ll.n == 6) {
        CHECK(!ll.f[0].problem && ll.f[0].take && ll.f[0].to_slot == 0 && !strcmp(ll.f[0].name, "savedata0.bin"));
        CHECK(ll.f[1].problem && strstr(ll.f[1].problem, "damaged") && !ll.f[1].take);
        CHECK(!ll.f[2].problem && ll.f[2].to_slot == 2);
        CHECK(!ll.f[3].problem && ll.f[3].to_slot == 3 && !strcmp(ll.f[3].name, "loose.zip: 0100/0/savedata3.bin"));
        CHECK(ll.f[4].problem && strstr(ll.f[4].problem, "Not a save"));
        CHECK(ll.f[5].problem && strstr(ll.f[5].problem, "no saves"));
        // two going to one slot: refused, nothing written
        ll.f[3].to_slot = 0;
        CHECK(!saves_loose_import(&ll, err, sizeof err) && strstr(err, "same slot"));
        CHECK(tag_of("save/save_0/savedata0.bin") == 50 && !exists("backups"));
        ll.f[3].to_slot = 1;
        snprintf(ll.f[2].to_seed, sizeof ll.f[2].to_seed, "Seed9"), ll.f[2].to_slot = 1;
        CHECK(saves_loose_import(&ll, err, sizeof err));
        CHECK(tag_of("save/save_0/savedata0.bin") == 90 && count_files("backups") == 1);
        CHECK(tag_of("save/save_0/savedata1.bin") == 93 && exists("save/save_0/savedata1.bin.dpad"));
        CHECK(!exists("save/save_0/savedata3.bin.dpad") && !exists("save/save_0/savedata1.bin.flagsx"));
        CHECK(tag_of("rando/Seed9/save/save_0/savedata1.bin") == 92);
        CHECK(exists("rando/Seed9/save/save_0/savedata1.bin.flagsx") && exists("rando/Seed9/save/save_0/screenshot1.bin"));
        CHECK(!exists("rando/Seed9/save/save_0/savedata0.bin.flagsx") && !exists("rando/Seed9/save/save_0/savedata2.bin"));
        CHECK(mtime_of("save/save_0/savedata0.bin") == t0 && !exists("cache/saves-loose.zip"));
        // a seed that isn't here any more: refused
        snprintf(ll.f[2].to_seed, sizeof ll.f[2].to_seed, "Gone");
        CHECK(!saves_loose_import(&ll, err, sizeof err));
    }
    saves_loose_free(&ll);

    // ---- the Android fork's Export saves ZIP (#1067) into a new data folder F, as after reinstalling
    char F[300], fz[400];
    snprintf(F, sizeof F, "%s/F", root), snprintf(fz, sizeof fz, "%s/Links-Awakening-saves.zip", E);
    mkdirs(F);
    write_bytes(fz, fork_export_zip, sizeof fork_export_zip, t0);
    chdir(F);
    const char *fp[1] = {fz};
    CHECK(!saves_is_bundle(fz));
    CHECK(saves_loose_inspect(fp, 1, &ll) && ll.n == 3);
    if (ll.n == 3) {
        for (int i = 0; i < 3; i++) CHECK(!ll.f[i].problem && ll.f[i].take && ll.f[i].to_slot == i);
        CHECK(!strcmp(ll.f[1].name, "Links-Awakening-saves.zip: savedata1.bin"));
        CHECK(saves_loose_import(&ll, err, sizeof err));
        CHECK(tag_of("save/save_0/savedata0.bin") == 70 && tag_of("save/save_0/savedata1.bin") == 71);
        CHECK(tag_of("save/save_0/savedata2.bin") == 72 && exists("save/save_0/screenshot1.bin"));
        CHECK(!exists("backups") && !exists("cache/saves-loose.zip"));
    }
    saves_loose_free(&ll);

    // ---- an import cut off after each working copy, from a bundle that lists the .flagsx before its save (as Export
    // can, in a folder's order): once made whole (saves_recover, then the game's mount: runtime/services/fs.c finishes a
    // .flagsx.pending only without the save's own .pending), the slot holds the old save with its own flags, or the new
    // one with the new flags - never one with the other's
    char cz[300];
    snprintf(cz, sizeof cz, "%s/cut.zip", root);
    {
        ZipWriter *w = zip_create(cz, err, sizeof err);
        static uint8_t nb[0x5EE0];
        make_save(nb, 81);
        const char *man = "LAS Recomp saves 1\napp x\ngame y\nslot - 1 5\n";
        CHECK(w && zip_add_mem(w, "save/save_0/savedata1.bin.flagsx", "NEWFLAG", 7) &&
              zip_add_mem(w, "save/save_0/savedata1.bin", nb, sizeof nb) &&
              zip_add_mem(w, "save/save_0/savedata1.bin.season", "S", 1) &&
              zip_add_mem(w, "lasrecomp-saves.txt", man, strlen(man)) && zip_finish(w));
    }
    // (cut 1-3: after each working copy; 4: the save renamed, its sidecars not yet; 5: not cut off. The odd ones are
    // made whole by the start screen's saves_recover and then the mount, the even ones by the mount alone, as when the
    // game starts without the start screen)
    for (int cut = 1; cut <= 5; cut++) {
        char C[300];
        snprintf(C, sizeof C, "%s/C%d", root, cut);
        mkdirs(C);
        chdir(C);
        write_save("save/save_0/savedata1.bin", 80, t0);
        write_bytes("save/save_0/savedata1.bin.flagsx", "OLDFLAG", 7, t0);
        write_bytes("save/save_0/screenshot1.bin", "OLDSHOT", 7, t0);  // (the bundle has none: set aside, then removed)
        SavesInfo ci = {0};
        CHECK(saves_inspect(cz, &ci, err, sizeof err) && ci.n == 1 && ci.g[0].slots == 0x2);
        unsigned take[1] = {0x2};
        saves_test_cut = cut;
        bool ok = saves_import(cz, &ci, take, err, sizeof err);
        CHECK(ok == (cut == 5));
        saves_test_cut = 0;
        if (cut % 2) saves_recover();
        test_saves_mount("save");  // (the game's own mount: runtime/services/fs.c)
        CHECK(!exists("save/save_0/savedata1.bin.pending") && !exists("save/save_0/savedata1.bin.flagsx.pending"));
        CHECK(!exists("save/save_0/savedata1.bin.import") && !exists("save/save_0/savedata1.bin.flagsx.import"));
        char fl[8] = "";
        FILE *ff = fopen("save/save_0/savedata1.bin.flagsx", "rb");
        if (ff) fread(fl, 1, 7, ff), fclose(ff);
        int t = tag_of("save/save_0/savedata1.bin");
        CHECK((t == 80 && !strcmp(fl, "OLDFLAG") && exists("save/save_0/screenshot1.bin")) ||
              (t == 81 && !strcmp(fl, "NEWFLAG") && !exists("save/save_0/screenshot1.bin")));
        CHECK((t == 81) == (cut >= 4));
        // the next import finishes it
        CHECK(saves_import(cz, &ci, take, err, sizeof err));
        fl[0] = 0;
        ff = fopen("save/save_0/savedata1.bin.flagsx", "rb");
        if (ff) fread(fl, 1, 7, ff), fclose(ff);
        CHECK(tag_of("save/save_0/savedata1.bin") == 81 && !strcmp(fl, "NEWFLAG"));
        CHECK(!exists("save/save_0/savedata1.bin.pending") && !exists("save/save_0/savedata1.bin.flagsx.pending"));
        saves_info_free(&ci);
    }

    // ---- backups with the clock behind them: the one just made stays, and so does the one the import before it made
    // (both dated now, before every older one by name), 20 in all; a player's own file never goes
    {
        char P[300];
        snprintf(P, sizeof P, "%s/P", root);
        mkdirs(P);
        chdir(P);
        write_save("save/save_0/savedata1.bin", 90, t0);
        for (int i = 0; i < 25; i++) {
            char b[100];
            snprintf(b, sizeof b, "backups/saves-29991231-2359%02d.zip", i);
            write_bytes(b, "old", 3, 4000000000LL + i);  // (made while the clock was ahead: modified after now too)
        }
        write_bytes("backups/saves-mine.zip", "mine", 4, 0);
        write_bytes("backups/saves-1.zip", "mine", 4, 0);  // (a player's own: sorts before every backup)
        SavesInfo ci = {0};
        CHECK(saves_inspect(cz, &ci, err, sizeof err));
        unsigned take[1] = {0x2};
        CHECK(saves_import(cz, &ci, take, err, sizeof err));
        write_save("save/save_0/savedata1.bin", 91, t0);  // (played on, then the same bundle imported again)
        CHECK(saves_import(cz, &ci, take, err, sizeof err));
        saves_info_free(&ci);
        CHECK(exists("backups/saves-mine.zip") && exists("backups/saves-1.zip") && count_files("backups") == 22);
        DIR *d = opendir("backups");
        struct dirent *e;
        int now = 0;
        while (d && (e = readdir(d)))
            now += !strncmp(e->d_name, "saves-2", 7) && strncmp(e->d_name, "saves-2999", 10);
        if (d) closedir(d);
        CHECK(now == 2);  // (both backups dated now are kept, though they sort before the others by name)
        CHECK(!exists("backups/saves-29991231-235906.zip") && exists("backups/saves-29991231-235907.zip"));
    }

    // ---- backups after a step back of the clock (daylight saving ends): one named an hour from now, made a minute
    // ago, is newer than every one named before it and stays; the oldest go
    {
        char Q[300], b[100];
        snprintf(Q, sizeof Q, "%s/Q", root);
        mkdirs(Q);
        chdir(Q);
        write_save("save/save_0/savedata1.bin", 90, t0);
        for (int i = 0; i < 25; i++) {
            snprintf(b, sizeof b, "backups/saves-20231114-2213%02d.zip", i);
            write_bytes(b, "old", 3, t0 + i);
        }
        time_t later = time(NULL) + 3600;
        struct tm *tm = localtime(&later);
        snprintf(b, sizeof b, "backups/saves-%04d%02d%02d-%02d%02d%02d.zip", tm->tm_year + 1900, tm->tm_mon + 1,
                 tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
        write_bytes(b, "recent", 6, (long long)time(NULL) - 60);
        SavesInfo ci = {0};
        CHECK(saves_inspect(cz, &ci, err, sizeof err));
        unsigned take[1] = {0x2};
        CHECK(saves_import(cz, &ci, take, err, sizeof err));
        saves_info_free(&ci);
        CHECK(exists(b) && count_files("backups") == 20);
        CHECK(!exists("backups/saves-20231114-221306.zip") && exists("backups/saves-20231114-221307.zip"));
    }

    // ---- a manifest past its cap: not read (a crafted file never takes the memory), though the file is otherwise a
    // good bundle
    {
        char big[300];
        snprintf(big, sizeof big, "%s/big.zip", root);
        ZipWriter *w = zip_create(big, err, sizeof err);
        static uint8_t bs[0x5EE0];
        make_save(bs, 95);
        const char *head = "ReAwakening saves 1\napp x\ngame y\nslot - 1 5\n";
        size_t n = (2 << 20) + 10;
        char *man = malloc(n);
        memset(man, '\n', n);
        memcpy(man, head, strlen(head));
        CHECK(w && zip_add_mem(w, "save/save_0/savedata1.bin", bs, sizeof bs) &&
              zip_add_mem(w, "lasrecomp-saves.txt", man, n) && zip_finish(w));
        SavesInfo bi = {0};
        CHECK(!saves_inspect(big, &bi, err, sizeof err) && strstr(err, "isn't a ReAwakening saves file"));
        saves_info_free(&bi);
        // the same bundle with the manifest under its cap imports (so the cap is what refused it)
        w = zip_create(big, err, sizeof err);
        n = 1 << 19;
        memset(man, '\n', n);
        memcpy(man, head, strlen(head));
        CHECK(w && zip_add_mem(w, "save/save_0/savedata1.bin", bs, sizeof bs) &&
              zip_add_mem(w, "lasrecomp-saves.txt", man, n) && zip_finish(w));
        free(man);
        CHECK(saves_inspect(big, &bi, err, sizeof err) && bi.n == 1 && bi.g[0].slots == 0x2);
        saves_info_free(&bi);
    }

    // ---- a seed past its size cap (tools/test_saves.py: 1 MB here): refused when the file is inspected, so an import
    // that takes it anyway (the vanilla save with it, here) stops before anything is backed up or written
    {
        char S[300], sz[300];
        snprintf(S, sizeof S, "%s/S", root), snprintf(sz, sizeof sz, "%s/seedbig.zip", root);
        mkdirs(S);
        chdir(S);
        ZipWriter *w = zip_create(sz, err, sizeof err);
        static uint8_t bs[0x5EE0];
        make_save(bs, 96);
        static char blob[700 << 10];
        memset(blob, 'x', sizeof blob);
        const char *man = "ReAwakening saves 1\napp x\ngame y\nslot - 0 5\nslot Huge 0 5\n";
        write_save("save/save_0/savedata0.bin", 95, t0);
        CHECK(w && zip_add_mem(w, "save/save_0/savedata0.bin", bs, sizeof bs) &&
              zip_add_mem(w, "rando/Huge/save/save_0/savedata0.bin", bs, sizeof bs) &&
              zip_add_mem(w, "rando/Huge/seed.json", blob, sizeof blob) &&
              zip_add_mem(w, "rando/Huge/spoiler.txt", blob, sizeof blob) &&
              zip_add_mem(w, "lasrecomp-saves.txt", man, strlen(man)) && zip_finish(w));
        SavesInfo si = {0};
        CHECK(saves_inspect(sz, &si, err, sizeof err) && si.n == 2);
        int huge = si.n == 2 && *si.g[0].seed ? 0 : 1;
        CHECK(si.n == 2 && si.g[huge].problem && strstr(si.g[huge].problem, "too big") && !si.g[1 - huge].problem);
        unsigned take[2] = {0x1, 0x1};
        CHECK(!saves_import(sz, &si, take, err, sizeof err) && strstr(err, "changed"));
        CHECK(!exists("rando/Huge") && !exists("rando/Huge.import") && !exists("backups"));
        CHECK(tag_of("save/save_0/savedata0.bin") == 95);
        saves_info_free(&si);
    }

    // ---- loose saves past their cap (256): the list stops there; a file picked after it gets no "no saves" row
    {
        char lz[300], lb[300];
        snprintf(lz, sizeof lz, "%s/many.zip", root), snprintf(lb, sizeof lb, "%s/savedata1.bin", root);
        ZipWriter *w = zip_create(lz, err, sizeof err);
        static uint8_t bs[0x5EE0];
        make_save(bs, 97);
        bool ok = w != NULL;
        for (int i = 0; i < 300 && ok; i++) {
            char e[64];
            snprintf(e, sizeof e, "s%03d/savedata0.bin", i);
            ok = zip_add_mem(w, e, bs, sizeof bs);
        }
        CHECK(ok && zip_finish(w));
        write_save(lb, 98, t0);
        const char *picked[3] = {lz, lz, lb};
        SavesLooseList ml = {0};
        CHECK(saves_loose_inspect(picked, 3, &ml) && ml.n == 256);
        int none = 0;
        for (int i = 0; i < ml.n; i++) none += ml.f[i].problem != NULL;
        CHECK(none == 0);
        saves_loose_free(&ml);
    }

    // ---- times a zip can't hold: a saves file whose slot time is 5 (1970) doesn't give the save that time (Windows'
    // stat reads it as -1 west of UTC, and the next backup crashed in miniz), and a file already that old zips with a
    // time in the zip's range
    {
        char T[300];
        snprintf(T, sizeof T, "%s/T", root);
        mkdirs(T);
        chdir(T);
        write_save("save/save_0/savedata1.bin", 80, t0);
        SavesInfo ti = {0};
        unsigned take[1] = {0x2};
        CHECK(saves_inspect(cz, &ti, err, sizeof err) && ti.n == 1 && ti.g[0].slots == 0x2);
        CHECK(saves_import(cz, &ti, take, err, sizeof err) && tag_of("save/save_0/savedata1.bin") == 81);
        CHECK(mtime_of("save/save_0/savedata1.bin") >= 315619200);
        CHECK(saves_import(cz, &ti, take, err, sizeof err));  // (its backup zips the save just imported)
        saves_info_free(&ti);
        write_bytes("old.bin", "x", 1, 5);
        ZipWriter *w = zip_create("old.zip", err, sizeof err);
        CHECK(w && zip_add_file(w, "old.bin", "old.bin", true) && zip_finish(w));
        ZipReader *z = zip_open("old.zip", err, sizeof err);
        ZipEntry ze;
        CHECK(z && zip_entry_at(z, 0, &ze) && ze.mtime >= 315532800 && ze.mtime < 315532800 + 3 * 86400);
        if (z) zip_close(z);
    }

    chdir(root);
    chdir("..");
    plat_remove_tree(root);
    if (g_fail) { fprintf(stderr, "%d failed\n", g_fail); return 1; }
    printf("test_saves: all passed\n");
    return 0;
}
