// Mods list (runtime/mods.c): the order file, on / off, overlaps, game versions, emulator folder layouts, the files
// the game gets, and zip import. Run by tools/test_mods.py in a scratch folder it makes (the data root here), with zips
// it wrote there: good.zip (one folder "Cool Mod" holding romfs/), flat.zip (romfs/ at the top), empty.zip (no
// romfs), evil.zip (a "../" name), drive0-2.zip (a "C:" name, a \\?\ path, an NTFS stream), dev0-2.zip (parts
// named like Windows devices) and console.zip (a name that only starts like one). No game data.
#include <dirent.h>
#include <stdarg.h>
#include <stdint.h>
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
#include <pthread.h>
#include <time.h>

// ---- what mods.c takes from the runtime
char rt_mods_on[512];
void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}
#ifdef _WIN32  // (in UTF-16, as the app's own: mingw's readdir can't hold the 270-byte name below)
#include <windows.h>
static bool remove_tree_w(const wchar_t *dir) {
    DWORD a = GetFileAttributesW(dir);
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(dir);
    wchar_t pat[2048];
    _snwprintf(pat, 2048, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    while (h != INVALID_HANDLE_VALUE) {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) {
            wchar_t p[2048];
            _snwprintf(p, 2048, L"%ls\\%ls", dir, fd.cFileName);
            remove_tree_w(p);
        }
        if (!FindNextFileW(h, &fd)) FindClose(h), h = INVALID_HANDLE_VALUE;
    }
    return RemoveDirectoryW(dir);
}
bool plat_remove_tree(const char *dir) {
    wchar_t w[2048];
    return MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 2048) > 1 && remove_tree_w(w);
}
#else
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
#endif
#ifdef _WIN32  // (mods.c's wait between tries of a rename)
uint64_t plat_now_ns(void) { return 0; }
void plat_sleep_until_ns(uint64_t t) { (void)t; }
#endif
bool plat_replace_file(const char *from, const char *to) {
    remove(to);
    return rename(from, to) == 0;
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// false: the file couldn't be made (a name longer than this file system takes)
static bool put(const char *path, const char *text) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fputs(text, f);
    fclose(f);
    return true;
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

static bool refuse_all(const Mod *m, ModsLangCheck *c) {
    (void)m;
    snprintf(c->why, sizeof c->why, "its font lacks 3 characters the text needs");
    return false;
}

static void *update_race(void *arg) {
    char id[256], w[256];
    (void)arg;
    mods_unpack_zip("race.zip", id, sizeof id, w, sizeof w);
    return NULL;
}
static void sleep_a_bit(int i) {  // (0 to 12 ms, to meet the swap at different points)
    struct timespec ts = {0, i * 200000L};
    nanosleep(&ts, NULL);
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
    put("mods/c/romfs/region_common/x/2.bin", "c2");  // (a has it too: c, for another version, overlaps nothing)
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
    CHECK(mods_at(a)->files == 2 && mods_at(b)->files == 1 && mods_at(c)->files == 2, "files: %d %d", mods_at(a)->files, mods_at(b)->files);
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

    char why[256];
    CHECK(mods_add_zip("good.zip", why, sizeof why), "good.zip: %s", why);
    CHECK(find("Cool Mod") == 0 && mods_at(0)->on && exists("mods/Cool Mod/romfs/region_common/w.bin"),
          "good.zip as mods/Cool Mod, first, on");
    CHECK(mods_add_zip("good.zip", why, sizeof why), "good.zip twice: %s", why);
    {  // a new version: the old one's files gone, its place and off kept
        int n = mods_count();
        mods_move(0, 1), mods_set_on(1, false);
        CHECK(find("Cool Mod") == 1 && !mods_at(1)->on, "Cool Mod second, off");
        CHECK(mods_add_zip("good2.zip", why, sizeof why), "good2.zip: %s", why);
        CHECK(mods_count() == n && find("Cool Mod") == 1 && !mods_at(1)->on && !strcmp(mods_at(1)->version, "2"),
              "updated in its place, still off: %d", find("Cool Mod"));
        CHECK(exists("mods/Cool Mod/romfs/region_common/w2.bin") && !exists("mods/Cool Mod/romfs/region_common/w.bin"),
              "the new version's files only");
        CHECK(!exists("mods/.old") && !exists("mods/.adding"), "nothing left over");
        // the mod that's there untouched: another mod's name, no name (asked, answered Cancel: no message), a zip that
        // can't be unpacked
        const char *const no[] = {"named.zip", "nofiles.zip", "badzip.zip", "noname.zip"};
        for (int i = 0; i < 4; i++) {
            CHECK(!mods_add_zip(no[i], why, sizeof why) && !strcmp(why, i == 2 ? "Couldn't unpack the zip." : ""), "%s refused: %s",
                  no[i], why);
            mods_scan();
            CHECK(find("Cool Mod") == 1 && !strcmp(mods_at(1)->version, "2") && !exists("mods/.old") &&
                  !exists("mods/.adding") && !strcmp(slurp("mods/Cool Mod/romfs/region_common/w2.bin"), "w2"),
                  "%s left Cool Mod alone", no[i]);
        }
        if (exists("mods/cool mod")) {  // (a file system that ignores case: the same mod, its folder's spelling kept)
            CHECK(mods_add_zip("good3.zip", why, sizeof why) && mods_count() == n && find("Cool Mod") == 1 &&
                  !mods_at(1)->on && !strcmp(mods_at(1)->version, "3"), "cool mod is Cool Mod: %s", why);
        }
        // cut off between the renames: the old version is back in its place; after them: only the new one stays
        mkdir("mods/.old", 0755);
        CHECK(!rename("mods/Cool Mod", "mods/.old/Cool Mod"), "moved aside");
        put("mods/.adding/romfs/region_common/half.bin", "h");
        mods_clean_adding(), mods_scan();
        CHECK(mods_count() == n && find("Cool Mod") == 1 && !mods_at(1)->on && !exists("mods/.old") &&
              !exists("mods/.adding"), "a cut-off update undone");
        put("mods/.old/Cool Mod/romfs/region_common/old.bin", "o");
        mods_clean_adding();
        CHECK(!exists("mods/.old") && !exists("mods/Cool Mod/romfs/region_common/old.bin"), "the old version removed");
        // the new version can't move in: the old one is put back; the old one can't move aside: left as it is
        putenv((char *)"LARECOMP_TEST_SWAP_FAIL=1");
        CHECK(!mods_add_zip("good2.zip", why, sizeof why) && strstr(why, "Couldn't add"), "failed update: %s", why);
        putenv((char *)"LARECOMP_TEST_SWAP_FAIL=0");
        put("mods/.old", "in the way");
        CHECK(!mods_add_zip("good2.zip", why, sizeof why) && strstr(why, "Couldn't add"), "blocked update: %s", why);
        mods_scan();
        CHECK(mods_count() == n && find("Cool Mod") == 1 && !mods_at(1)->on && exists("mods/Cool Mod/mod.json") &&
              !exists("mods/.old") && !exists("mods/.adding"), "a failed update changes nothing");
        CHECK(mods_add_zip("good2.zip", why, sizeof why) && find("Cool Mod") == 1, "then it works: %s", why);
        // the name stored another way (e + accent, the zip has one letter): the same folder on macOS, its place kept
        put("mods/Cafe\xcc\x81/romfs/region_common/k.bin", "old");
        put("mods/Cafe\xcc\x81/mod.json", "{\"name\": \"Accent\"}");
        mods_scan();
        int at = find("Cafe\xcc\x81");
        mods_set_on(at, false);
        if (exists("mods/Caf\xc3\xa9")) {
            CHECK(mods_add_zip("accent.zip", why, sizeof why), "accent.zip: %s", why);
            CHECK(find("Cafe\xcc\x81") == at && !mods_at(at)->on &&
                  !strcmp(slurp("mods/Cafe\xcc\x81/romfs/region_common/k.bin"), "new"), "accent.zip in its place, off");
        }
        mods_remove(at);
        // Remove pressed while an update of the same mod runs: afterwards it's gone or whole, never half deleted
        int half = 0;
        for (int i = 0; i < 60; i++) {
            CHECK(mods_add_zip("race.zip", why, sizeof why), "race.zip: %s", why);
            pthread_t t;
            CHECK(!pthread_create(&t, NULL, update_race, NULL), "thread");
            sleep_a_bit(i);
            mods_remove(find("race"));
            pthread_join(t, NULL);
            mods_scan();
            int at2 = find("race");
            if (at2 >= 0 && mods_at(at2)->files != 60) half++;
            if (at2 >= 0) mods_remove(at2);
        }
        CHECK(!half, "removed during its update: half a mod left %d times of 60", half);
        mods_scan();
        mods_put_first("Cool Mod");
    }
    {  // two mods from emulators, both in a folder named after the program ID: the player is asked
        const char *one = "mods/0100000000000000/romfs/region_common/w.bin", *two = "mods/0100000000000000 2/romfs/region_common/w.bin";
        char id[256];
        CHECK(mods_add_zip("0100000000000000.zip", why, sizeof why) && !strcmp(slurp(one), "one"), "the first: %s", why);
        CHECK(mods_unpack_zip("other.zip", id, sizeof id, why, sizeof why) == MODS_ASK && !strcmp(id, "0100000000000000") &&
              !strcmp(slurp(one), "one"), "asked, nothing changed yet: %s", why);
        CHECK(mods_unpack_answer(MODS_KEEP_BOTH, id, sizeof id, why, sizeof why) == MODS_ADDED &&
              !strcmp(id, "0100000000000000 2") && !strcmp(slurp(one), "one") && !strcmp(slurp(two), "two") &&
              !exists("mods/.adding"), "keep both: %s %s", id, why);
        CHECK(mods_unpack_zip("other.zip", id, sizeof id, why, sizeof why) == MODS_ASK &&
              mods_unpack_answer(MODS_KEEP_BOTH, id, sizeof id, why, sizeof why) == MODS_ADDED &&
              !strcmp(id, "0100000000000000 3"), "and a third: %s %s", id, why);
        CHECK(mods_unpack_zip("other.zip", id, sizeof id, why, sizeof why) == MODS_ASK &&
              mods_unpack_answer(MODS_REPLACE, id, sizeof id, why, sizeof why) == MODS_UPDATED &&
              !strcmp(id, "0100000000000000") && !strcmp(slurp(one), "two") && !exists("mods/.old") && !exists("mods/.adding"),
              "replace: %s %s", id, why);
        CHECK(mods_unpack_answer(MODS_REPLACE, id, sizeof id, why, sizeof why) == MODS_FAILED, "nothing left to answer");
        // the game started, or the page opened again, with the question up: nothing changed
        CHECK(mods_unpack_zip("0100000000000000.zip", id, sizeof id, why, sizeof why) == MODS_ASK, "asked again");
        mods_clean_adding();
        CHECK(mods_unpack_answer(MODS_REPLACE, id, sizeof id, why, sizeof why) == MODS_FAILED && !strcmp(slurp(one), "two") &&
              !exists("mods/.adding"), "cleared: %s", why);
        mods_scan();
        for (int i; (i = find("0100000000000000")) >= 0 || (i = find("0100000000000000 2")) >= 0 ||
                    (i = find("0100000000000000 3")) >= 0;) if (!mods_remove(i)) break;
    }
    CHECK(mods_add_zip("long.zip", why, sizeof why) && !strncmp(mods_at(0)->id, "Long P", 6) && mods_at(0)->files == 1,
          "long.zip (258 characters on Windows): %s", why);
    mods_remove(0);
    CHECK(mods_add_zip("flat.zip", why, sizeof why) && exists("mods/flat/romfs/region_common/v.bin"), "flat.zip: %s",
          why);
    CHECK(!mods_add_zip("empty.zip", why, sizeof why) && strstr(why, "No romfs"), "empty.zip: %s", why);
    CHECK(!mods_add_zip("evil.zip", why, sizeof why), "evil.zip refused");
    CHECK(!exists("escaped.bin") && !exists("mods/evil"), "evil.zip wrote nothing outside");
    // a part named like a Windows device: refused everywhere, the reason said, nothing written (NUL, COM1/, "aux .txt",
    // a backslash, nul.tar.gz, "con.", COM¹, COM0, CONIN$, LPT³/, prn.txt)
    for (int i = 0; i < 11; i++) {
        char zip[32], dir[64];
        snprintf(zip, sizeof zip, "dev%d.zip", i);
        snprintf(dir, sizeof dir, "mods/dev%d", i);
        CHECK(!mods_add_zip(zip, why, sizeof why) && strstr(why, "devices") && !exists(dir) && !exists("mods/.adding"),
              "%s refused: %s", zip, why);
    }
    CHECK(mods_add_zip("order.txt.zip", why, sizeof why) && exists("mods/order.txt_/romfs/region_common/o.bin"),
          "order.txt.zip as order.txt_: %s", why);
    mods_set_on(find("order.txt_"), false);
    CHECK(strstr(slurp("mods/order.txt"), "-order.txt_\n") != NULL, "the order still saved after order.txt.zip");
    CHECK(mods_add_zip("console.zip", why, sizeof why) && exists("mods/console/romfs/con_tent/console.bin"),
          "console.zip (CON only in longer names) taken: %s", why);
    if (!(getenv("LARECOMP_TEST_DEVICE_NAMES") && *getenv("LARECOMP_TEST_DEVICE_NAMES"))) {  // (test_mods.py)
        CHECK(mods_add_zip("CON.zip", why, sizeof why) && exists("mods/CON_/romfs/region_common/c.bin"),
              "CON.zip as CON_: %s", why);
        CHECK(mods_add_zip("aux.v2.zip", why, sizeof why) && exists("mods/aux_.v2/romfs/region_common/a.bin"),
              "aux.v2.zip as aux_.v2: %s", why);
    }
    CHECK(mods_add_zip("mac.zip", why, sizeof why) && find("mac") >= 0 && mods_at(find("mac"))->files == 1 &&
          strstr(mods_at(find("mac"))->romfs, "atmosphere"), "mac.zip: the real romfs, not __MACOSX's");
    {  // Windows' path limit (a stand-in limit here): a shorter folder name, or refused when even that can't fit
        char cwd[1024], lim[32];
        size_t root = getcwd(cwd, sizeof cwd) ? strlen(cwd) : 0;
        snprintf(lim, sizeof lim, "LARECOMP_TEST_PATH_LIMIT=%zu", root + 1 + 4 + 1 + 1 + 25 + 16);  // (romfs/...p.bin)
        putenv(lim);
        CHECK(mods_add_zip("a very long mod name here.zip", why, sizeof why), "long name shortened: %s", why);
        bool shortened = false;
        for (int i = 0; i < mods_count(); i++)
            if (!strncmp(mods_at(i)->id, "a very", 6) && strlen(mods_at(i)->id) < 16) shortened = true;
        CHECK(shortened, "the folder name fits the limit");
        {  // the shortened name again: asked, and the second one's fits too
            char id[256];
            CHECK(mods_unpack_zip("a very long mod name here.zip", id, sizeof id, why, sizeof why) == MODS_ASK &&
                  mods_unpack_answer(MODS_KEEP_BOTH, id, sizeof id, why, sizeof why) == MODS_ADDED && strlen(id) < 16 &&
                  !strcmp(id + strlen(id) - 2, " 2"), "a second shortened name: '%s' %s", id, why);
        }
        CHECK(!mods_add_zip("deep.zip", why, sizeof why) && !exists("mods/deep"), "deep.zip refused: %s", why);
        // cut to order.txt, which gets a _: still within the 9 characters there's room for
        char lim2[32];
        snprintf(lim2, sizeof lim2, "LARECOMP_TEST_PATH_LIMIT=%zu", root + 1 + 4 + 1 + 1 + 40 + 10);
        putenv(lim2);
        CHECK(mods_add_zip("order.txts.zip", why, sizeof why) && strlen(mods_at(0)->id) <= 9 &&
              strcmp(mods_at(0)->id, "order.txt"), "order.txts.zip shortened: %s (%s)", mods_at(0)->id, why);
        putenv((char *)"LARECOMP_TEST_PATH_LIMIT=0");
    }
    for (int i = 0; i < 3; i++) {  // a drive letter, a \\?\ path, an NTFS stream: refused, nothing kept
        char zip[32], dir[64];
        snprintf(zip, sizeof zip, "drive%d.zip", i);
        snprintf(dir, sizeof dir, "mods/drive%d", i);
        CHECK(!mods_add_zip(zip, why, sizeof why) && !exists(dir), "%s refused", zip);
    }
    DIR *dd = opendir("mods");
    struct dirent *e;
    while (dd && (e = readdir(dd))) CHECK(strncmp(e->d_name, ".adding", 7), "left over: %s", e->d_name);
    if (dd) closedir(dd);

    // the romfs folder in any case, the shallowest one
    put("mods/f/Some Mod/ROMFS/region_common/f.bin", "f");
    put("mods/g/z/a/b/romfs/region_common/deep.bin", "deep");
    put("mods/g/m/romfs/region_common/shallow.bin", "shallow");
    mods_scan();
    CHECK(find("f") >= 0 && strstr(mods_at(find("f"))->romfs, "Some Mod/ROMFS"), "ROMFS found: %s",
          find("f") >= 0 ? mods_at(find("f"))->romfs : "-");
    CHECK(find("g") >= 0 && strstr(mods_at(find("g"))->romfs, "g/m/romfs"), "shallowest romfs: %s",
          find("g") >= 0 ? mods_at(find("g"))->romfs : "-");

    // long and non-ASCII names: a folder name longer than the list keeps is left out (rebuilt from a cut name, its
    // path would be another folder's); a long mod.json name is cut at a whole character
    char longer[400] = "mods/", fits[400] = "mods/", jp[] = "\xe3\x81\x82";  // (あ: 3 bytes)
    for (int i = 0; i < 90; i++) strcat(longer, jp);  // (270 bytes)
    for (int i = 0; i < 80; i++) strcat(fits, jp);    // (240 bytes)
    char p1[600], p2[600];
    snprintf(p1, sizeof p1, "%s/romfs/region_common/l.bin", longer);
    snprintf(p2, sizeof p2, "%s/romfs/region_common/l.bin", fits);
    bool long_ok = put(p1, "l");  // (Linux and Windows take 255: there, a name that long can't be made at all)
    CHECK(put(p2, "l"), "a 240-byte folder name made");
    char json[600];
    snprintf(json, sizeof json, "%s/mod.json", fits);
    char body[400] = "{\"name\": \"";
    for (int i = 0; i < 60; i++) strcat(body, jp);  // (180 bytes: more than a name keeps)
    strcat(body, "\"}");
    put(json, body);
    mods_scan();
    CHECK(!long_ok || find(longer + 5) < 0, "a 270-byte folder name isn't listed");
    int fi = find(fits + 5);
    CHECK(fi >= 0, "a 240-byte folder name is listed");
    if (fi >= 0) {
        const char *nm = mods_at(fi)->name;
        size_t l = strlen(nm);
        CHECK(l > 0 && l % 3 == 0 && l < 128, "name cut at whole characters: %zu bytes", l);
        CHECK(mods_remove(fi) && !exists(fits) && (!long_ok || exists(longer)), "the right folder removed");
    }
    plat_remove_tree(longer);

    // the crash dialog's list: three names, then a count
    mods_set_game("1.0.0");
    for (int i = 0; i < mods_count(); i++) if (!mods_at(i)->on) mods_set_on(i, true);
    mods_mount();
    {
        int on = 0;
        for (int i = 0; i < mods_count(); i++) on += mods_at(i)->on && mods_game_ok(mods_at(i));
        char want[32];
        snprintf(want, sizeof want, " and %d more", on - 3);
        CHECK(on > 3 && strstr(mods_on_names(), want) && strlen(mods_on_names()) < 200, "crash list: %s", mods_on_names());
    }

#ifndef _WIN32
    // a link inside a mod's romfs is passed over
    put("outside.bin", "outside");
    char cwd[1024], target[1100];
    if (getcwd(cwd, sizeof cwd)) {
        snprintf(target, sizeof target, "%s/outside.bin", cwd);
        put("mods/h/romfs/region_common/real.bin", "r");
        CHECK(!symlink(target, "mods/h/romfs/region_common/link.bin"), "symlink made");
        mods_scan();
        CHECK(find("h") >= 0 && mods_at(find("h"))->files == 1, "link not counted: %d",
              find("h") >= 0 ? mods_at(find("h"))->files : -1);
    }
#endif
#ifdef _WIN32
    // a junction inside a mod's romfs is passed over (one to C:\ was walked 16 folders deep, its files taken as the
    // mod's). A junction needs no rights to make, unlike a symbolic link.
    put("outside/o1.bin", "o"), put("outside/o2.bin", "o");
    put("mods/h/romfs/region_common/real.bin", "r");
    CHECK(system("mklink /J mods\\h\\romfs\\region_common\\j outside >NUL") == 0, "junction made");
    mods_scan();
    CHECK(find("h") >= 0 && mods_at(find("h"))->files == 1, "junction not followed: %d",
          find("h") >= 0 ? mods_at(find("h"))->files : -1);
    RemoveDirectoryW(L"mods\\h\\romfs\\region_common\\j");  // (the junction only: the test's removal would follow it)
    // a romfs that is itself a junction (to a folder outside): not walked, not mounted
    put("outside3/region_common/o.bin", "o");
    _mkdir("mods\\rl");
    CHECK(system("mklink /J mods\\rl\\romfs outside3 >NUL") == 0, "romfs junction made");
    mods_scan();
    CHECK(find("rl") >= 0 && !mods_at(find("rl"))->files, "a romfs junction isn't walked: %d files",
          find("rl") >= 0 ? mods_at(find("rl"))->files : -1);
    RemoveDirectoryW(L"mods\\rl\\romfs");
    mods_remove(find("rl"));
#endif

    // language mods (mods.h): the folder most of its message files are in, its font, mod.json's name; the check
    // (mods_language_checker) says one can't be used: it isn't laid over the game's files
    put("mods/la/Pack/romfs/regionUS/USen/message/System.msbt", "m");
    put("mods/la/Pack/romfs/regionUS/USen/message/Npc.msbt", "m");
    put("mods/la/Pack/romfs/regionEU/EUen/message/System.msbt", "m");
    put("mods/la/Pack/romfs/region_common/ui/Game.arc", "u");
    put("mods/la/Pack/font.ttf", "f");
    put("mods/la/mod.json", "{\"name\": \"Arabic\", \"language\": \"Arabic\"}");
    put("mods/lb/romfs/regionEU/EUfr/message/x.msbt", "m");  // (two files, no mod.json name: an ordinary mod)
    put("mods/lb/romfs/regionUS/USfr/message/x.msbt", "m");
    put("mods/lc/romfs/regionUS/USen/notmessage/x.msbt", "m");
    // translation-sized: 6 of one language's message files (ld); the same plus one German file (le: two languages, an
    // ordinary mod); a romfs root file whose name starts like a language folder (lf: it crashed the scan)
    for (int k = 0; k < 6; k++) {
        char p[128];
        snprintf(p, sizeof p, "mods/ld/romfs/regionUS/USen/message/m%d.msbt", k), put(p, "m");
        snprintf(p, sizeof p, "mods/le/romfs/regionEU/EUfr/message/m%d.msbt", k), put(p, "m");
        snprintf(p, sizeof p, "mods/lf/romfs/regionEU/EUfr/message/m%d.msbt", k), put(p, "m");
    }
    put("mods/le/romfs/regionEU/EUde/message/one.msbt", "m");
    put("mods/lf/romfs/regionEU-EUfr-readme.txt", "r");
    mods_scan();
    const Mod *la = mods_at(find("la")), *lb = mods_at(find("lb")), *lc = mods_at(find("lc"));
    CHECK(!strcmp(la->lang, "en-US") && !strcmp(la->lang_dir, "regionUS/USen") && !strcmp(la->lang_name, "Arabic"),
          "la: %s / %s / %s", la->lang, la->lang_dir, la->lang_name);
    CHECK(strstr(la->font, "Pack/font.ttf") != NULL, "la's font beside its romfs: %s", la->font);
    CHECK(!lb->lang[0], "lb (two message files) isn't a language mod: %s", lb->lang);
    CHECK(!lc->lang[0], "lc isn't a language mod: %s", lc->lang);
    const Mod *ld = mods_at(find("ld")), *le = mods_at(find("le")), *lf = mods_at(find("lf"));
    CHECK(!strcmp(ld->lang, "en-US") && !strcmp(ld->lang_dir, "regionUS/USen"), "ld: %s / %s", ld->lang, ld->lang_dir);
    CHECK(!le->lang[0], "le (French and German) isn't a language mod: %s", le->lang);
    CHECK(!strcmp(lf->lang, "fr") && !strcmp(lf->lang_dir, "regionEU/EUfr"), "lf: %s / %s", lf->lang, lf->lang_dir);
    unsigned long long sig = ld->lang_sig;
    FILE *grow = fopen("mods/ld/romfs/regionUS/USen/message/m0.msbt", "a");
    if (grow) fputs("more", grow), fclose(grow);
    mods_scan();
    CHECK(mods_at(find("ld"))->lang_sig != sig, "an edited message file changes the check's key");
    CHECK(!strcmp(mods_language_folder("en-GB"), "EUen") && !strcmp(mods_language_code("TWch"), "zh-Hant") &&
          !mods_language_code("XXyy"), "language folders");
    mods_language_checker = refuse_all;
    mods_scan();
    la = mods_at(find("la"));
    CHECK(la->lang_why[0], "la refused by the check");
    mods_mount();
    char lhost[1400];
    CHECK(!mods_romfs_file("regionUS/USen/message/System.msbt", lhost, sizeof lhost), "a refused language mod isn't laid over");
    mods_unmount();
    mods_language_checker = NULL;
    mods_remove(find("la")), mods_remove(find("lb")), mods_remove(find("lc"));
    mods_remove(find("ld")), mods_remove(find("le")), mods_remove(find("lf"));
#ifndef _WIN32
    // a font that is a link (to /dev/zero: reading it never ends) isn't taken
    for (int k = 0; k < 6; k++) {
        char p[128];
        snprintf(p, sizeof p, "mods/lg/romfs/regionUS/USen/message/m%d.msbt", k), put(p, "m");
    }
    CHECK(symlink("/dev/zero", "mods/lg/font.ttf") == 0, "font link made");
    mods_scan();
    CHECK(find("lg") >= 0 && !mods_at(find("lg"))->font[0], "a font link isn't taken: %s",
          find("lg") >= 0 ? mods_at(find("lg"))->font : "?");
    unlink("mods/lg/font.ttf");
    mods_remove(find("lg"));
#endif
#ifndef _WIN32
    // a romfs that is itself a link (to anywhere: / or ~), and a file link inside one: never followed
    put("outside2/region_common/o.bin", "o");
    mkdir("mods/rl", 0755);
    CHECK(symlink("../../outside2", "mods/rl/romfs") == 0, "romfs link made");
    put("mods/fl/romfs/region_common/real.bin", "r");
    CHECK(symlink("../../../../outside2/region_common/o.bin", "mods/fl/romfs/region_common/link.bin") == 0,
          "file link made");
    mods_scan();
    CHECK(find("rl") >= 0 && !mods_at(find("rl"))->files, "a romfs link isn't walked: %d files",
          find("rl") >= 0 ? mods_at(find("rl"))->files : -1);
    CHECK(find("fl") >= 0 && mods_at(find("fl"))->files == 1, "a file link isn't taken: %d",
          find("fl") >= 0 ? mods_at(find("fl"))->files : -1);
    // mod.json as a FIFO (its open would wait forever), a link to /dev/zero, or too big: not read, the scan goes on
    put("mods/fj/romfs/region_common/f.bin", "f");
    CHECK(mkfifo("mods/fj/mod.json", 0644) == 0, "fifo made");
    put("mods/zj/romfs/region_common/z.bin", "z");
    CHECK(symlink("/dev/zero", "mods/zj/mod.json") == 0, "zero link made");
    mods_scan();
    put("mods/pj/romfs/region_common/p.bin", "p");
    put("mods/pj/mod.json", "{\"game\": [\"9.9.9\"]}");
    chmod("mods/pj/mod.json", 0);  // (there but not opened: refused, not taken as no mod.json)
    mods_scan();
    CHECK(find("fj") >= 0 && find("zj") >= 0 && mods_at(find("fj"))->bad_json && mods_at(find("zj"))->bad_json,
          "unsafe mod.json files passed over");
    CHECK(find("pj") >= 0 && (mods_at(find("pj"))->bad_json || getuid() == 0), "an unreadable mod.json said so");
    chmod("mods/pj/mod.json", 0644);
    unlink("mods/fj/mod.json"), unlink("mods/zj/mod.json");
    mods_remove(find("fj")), mods_remove(find("zj")), mods_remove(find("pj"));
    unlink("mods/rl/romfs"), unlink("mods/fl/romfs/region_common/link.bin");
    mods_remove(find("rl")), mods_remove(find("fl"));
#endif

    // mod.json too big, or a folder: not read, the scan goes on (every system)
    put("mods/bj/romfs/region_common/b.bin", "b");
    FILE *big = fopen("mods/bj/mod.json", "wb");
    if (big) { fputc('{', big); fseek(big, 2 << 20, SEEK_SET); fputc('}', big); fclose(big); }
    put("mods/dj/romfs/region_common/d.bin", "d");
    put("mods/dj/mod.json/inside.txt", "x");
    mods_scan();
    CHECK(find("bj") >= 0 && mods_at(find("bj"))->bad_json && mods_at(find("bj"))->files == 1, "a 2 MB mod.json");
    CHECK(find("dj") >= 0 && mods_at(find("dj"))->bad_json && mods_at(find("dj"))->files == 1, "a mod.json folder");
    // such a mod isn't loaded (it may be for another game version: its "game" couldn't be read) and shows Not used
    CHECK(!mods_usable(mods_at(find("bj"))) && !mods_usable(mods_at(find("dj"))), "unreadable mod.json: not usable");
    mods_mount();
    char bhost[1400];
    CHECK(!mods_romfs_file("region_common/b.bin", bhost, sizeof bhost) &&
          !mods_romfs_file("region_common/d.bin", bhost, sizeof bhost), "unreadable mod.json: not mounted");
    mods_unmount();
    mods_remove(find("bj")), mods_remove(find("dj"));

    // a file two mods above it both have: counted once (it said "2 of its files")
    put("mods/s1/romfs/region_common/shared.bin", "1");
    put("mods/s2/romfs/region_common/shared.bin", "2");
    put("mods/s3/romfs/region_common/shared.bin", "3");
    mods_scan();
    mods_put_first("s3"), mods_put_first("s2"), mods_put_first("s1");  // (s1, s2, s3 top down)
    mods_scan();
    CHECK(find("s3") >= 0 && mods_at(find("s3"))->shadowed == 1, "a file under two mods counted once: %d",
          find("s3") >= 0 ? mods_at(find("s3"))->shadowed : -1);
    mods_remove(find("s1")), mods_remove(find("s2")), mods_remove(find("s3"));

    // remove
    CHECK(mods_remove(find("a")) && !exists("mods/a") && find("a") < 0, "a removed");
    CHECK(!strstr(slurp("mods/order.txt"), "+a\n"), "a gone from order.txt");

    if (fails) { printf("%d checks failed\n", fails); return 1; }
    printf("all checks passed\n");
    return 0;
}
