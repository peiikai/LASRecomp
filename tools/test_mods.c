// Mods list (runtime/mods.c): the order file, on / off, overlaps, game versions, emulator folder layouts, the files
// the game gets, and zip import. Run by tools/test_mods.py in a scratch folder it makes (the data root here), with zips
// it wrote there: good.zip (one folder "Cool Mod" holding romfs/), flat.zip (romfs/ at the top), empty.zip (no
// romfs), evil.zip (a "../" name), drive0-2.zip (a "C:" name, a \\?\ path, an NTFS stream). No game data.
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir(p, m) _mkdir(p)
#endif

#include "mods.h"

// ---- what mods.c takes from the runtime
char rt_mods_on[512];
void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}
bool plat_remove_tree(const char *dir) {
    struct stat sb;
    if (stat(dir, &sb)) return true;
    if (!S_ISDIR(sb.st_mode)) return remove(dir) == 0;
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        plat_remove_tree(p);
    }
    if (d) closedir(d);
    return rmdir(dir) == 0;
}
bool plat_replace_file(const char *from, const char *to) {
    remove(to);
    return rename(from, to) == 0;
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void put(const char *path, const char *text) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    FILE *f = fopen(path, "w");
    fputs(text, f);
    fclose(f);
}
static bool exists(const char *p) {
    struct stat sb;
    return stat(p, &sb) == 0;
}
static int find(const char *id) {
    for (int i = 0; i < mods_count(); i++) if (!strcmp(mods_at(i)->id, id)) return i;
    return -1;
}
static char *slurp(const char *p) {
    static char buf[4096];
    buf[0] = 0;
    FILE *f = fopen(p, "r");
    if (f) { size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f); }
    return buf;
}

int main(void) {
    mods_scan();
    CHECK(mods_count() == 0, "no mods folder: %d mods", mods_count());

    // a: plain romfs; b: an emulator layout with a file a has too; c: mod.json for another game version
    put("mods/a/romfs/region_common/x/1.bin", "a1");
    put("mods/a/romfs/region_common/x/2.bin", "a2");
    put("mods/b/atmosphere/contents/0100000000000000/romfs/region_common/x/1.bin", "b1");
    put("mods/b/atmosphere/contents/0100000000000000/exefs/main.ips", "");
    put("mods/c/romfs/region_common/y.bin", "c");
    put("mods/c/mod.json", "{\"name\": \"Cee\", \"version\": \"2\", \"game\": [\"1.0.1\", \"1.1.0\"], \"gameplay\": true,}");
    put("mods/d/readme.txt", "no romfs");
    mods_set_game("1.0.0");
    mods_scan();
    CHECK(mods_count() == 4, "4 mods: %d", mods_count());
    int a = find("a"), b = find("b"), c = find("c"), d = find("d");
    CHECK(a == 0 && b == 1 && c == 2 && d == 3, "folder order without order.txt: %d %d %d %d", a, b, c, d);
    CHECK(mods_at(b)->romfs[0] && strstr(mods_at(b)->romfs, "contents/0100000000000000/romfs"), "emulator layout's romfs: %s",
          mods_at(b)->romfs);
    CHECK(mods_at(b)->exefs, "b's exefs seen");
    CHECK(!mods_at(d)->romfs[0], "d has no romfs");
    CHECK(!strcmp(mods_at(c)->name, "Cee") && mods_at(c)->gameplay && !strcmp(mods_at(c)->games, "1.0.1, 1.1.0"),
          "c's mod.json: %s / %d / %s", mods_at(c)->name, mods_at(c)->gameplay, mods_at(c)->games);
    CHECK(!mods_game_ok(mods_at(c)), "c isn't for 1.0.0");
    mods_set_game("1.1.0");
    CHECK(mods_game_ok(mods_at(c)), "c is for 1.1.0");
    mods_set_game("1.0.10");
    CHECK(!mods_game_ok(mods_at(c)), "1.0.10 isn't 1.0.1");
    mods_set_game("1.0.0");
    CHECK(mods_at(a)->files == 2 && mods_at(b)->files == 1, "files: %d %d", mods_at(a)->files, mods_at(b)->files);
    CHECK(mods_at(b)->shadowed == 1 && !strcmp(mods_at(b)->over, "a"), "b under a: %d '%s'", mods_at(b)->shadowed,
          mods_at(b)->over);
    CHECK(mods_at(a)->shadowed == 0 && !strcmp(mods_at(a)->over, "b"), "a over b: %d '%s'", mods_at(a)->shadowed,
          mods_at(a)->over);

    // the game's files: a's 1.bin (higher up), a's 2.bin; not c's (another game version)
    char host[1400];
    mods_mount();
    CHECK(mods_file_count() == 2, "mounted files: %d", mods_file_count());
    CHECK(mods_romfs_file("region_common/x/1.bin", host, sizeof host) && !strcmp(slurp(host), "a1"), "1.bin from a: %s",
          host);
    CHECK(!mods_romfs_file("region_common/y.bin", host, sizeof host), "c not mounted");
    CHECK(strstr(mods_on_names(), "a") && !strstr(mods_on_names(), "Cee"), "names on: %s", mods_on_names());

    // b moved up: its 1.bin wins
    mods_move(b, -1);
    CHECK(find("b") == 0, "b first after moving up");
    CHECK(!strcmp(slurp("mods/order.txt"), "+b\n+a\n+c\n+d\n"), "order.txt: %s", slurp("mods/order.txt"));
    mods_mount();
    CHECK(mods_romfs_file("region_common/x/1.bin", host, sizeof host) && !strcmp(slurp(host), "b1"), "1.bin from b");

    // b off: a's again, no overlap left
    mods_set_on(find("b"), false);
    CHECK(!mods_at(find("b"))->on && !mods_at(find("a"))->over[0], "b off, a overlaps nothing");
    mods_scan();
    CHECK(!mods_at(find("b"))->on, "b stays off after a rescan");
    mods_mount();
    CHECK(mods_romfs_file("region_common/x/1.bin", host, sizeof host) && !strcmp(slurp(host), "a1"), "1.bin from a");

    // a folder copied in by hand: on, at the end
    put("mods/e/romfs/region_common/z.bin", "e");
    mods_scan();
    CHECK(find("e") == 4 && mods_at(4)->on, "e at the end, on: %d", find("e"));

    // Start without mods
    putenv((char *)"LARECOMP_NO_MODS=1");
    mods_mount();
    CHECK(mods_file_count() == 0, "LARECOMP_NO_MODS: %d files", mods_file_count());
    putenv((char *)"LARECOMP_NO_MODS=");
#ifndef _WIN32
    unsetenv("LARECOMP_NO_MODS");
#endif

#if LARECOMP_IOSEXPORT
    char why[256];
    CHECK(mods_add_zip("good.zip", why, sizeof why), "good.zip: %s", why);
    CHECK(find("Cool Mod") == 0 && mods_at(0)->on && exists("mods/Cool Mod/romfs/region_common/w.bin"),
          "good.zip as mods/Cool Mod, first, on");
    CHECK(!mods_add_zip("good.zip", why, sizeof why) && strstr(why, "already there"), "good.zip twice: %s", why);
    CHECK(mods_add_zip("flat.zip", why, sizeof why) && exists("mods/flat/romfs/region_common/v.bin"), "flat.zip: %s",
          why);
    CHECK(!mods_add_zip("empty.zip", why, sizeof why) && strstr(why, "No romfs"), "empty.zip: %s", why);
    CHECK(!mods_add_zip("evil.zip", why, sizeof why), "evil.zip refused");
    CHECK(!exists("escaped.bin") && !exists("mods/evil"), "evil.zip wrote nothing outside");
    for (int i = 0; i < 3; i++) {  // a drive letter, a \\?\ path, an NTFS stream: refused, nothing kept
        char zip[32], dir[64];
        snprintf(zip, sizeof zip, "drive%d.zip", i);
        snprintf(dir, sizeof dir, "mods/drive%d", i);
        CHECK(!mods_add_zip(zip, why, sizeof why) && !exists(dir), "%s refused", zip);
    }
    DIR *dd = opendir("mods");
    struct dirent *e;
    while (dd && (e = readdir(dd))) CHECK(strncmp(e->d_name, ".adding-", 8), "left over: %s", e->d_name);
    if (dd) closedir(dd);
#endif

    // remove
    CHECK(mods_remove(find("a")) && !exists("mods/a") && find("a") < 0, "a removed");
    CHECK(!strstr(slurp("mods/order.txt"), "+a\n"), "a gone from order.txt");

    if (fails) { printf("%d checks failed\n", fails); return 1; }
    printf("all checks passed\n");
    return 0;
}
