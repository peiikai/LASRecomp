// Mods (runtime/mods.c): folders in the data folder's mods/, each one mod, set up on the start screen (Mods, below
// Settings: runtime/ui/mods_ui.mm). A mod replaces or adds game files: its romfs/ is laid over the game's RomFS when the
// game opens it (runtime/services/fs.c), the same way a randomizer seed's files are. A seed's own files win over a
// mod's; between mods, the one higher in the list wins.
//
// A mod folder holds romfs/ and an optional mod.json:
//   { "name": "...", "version": "1.2", "author": "...", "description": "...", "game": ["1.0.0"], "gameplay": true,
//     "language": "..." }
// Without mod.json the folder's name is its name. Mods made for Switch emulators work as they are: romfs/ may sit a
// few folders down (atmosphere/contents/<program ID>/romfs). Their exefs/ code patches aren't applied (yet).
//
// A language mod (a translation): its romfs has message files (.msbt) in one of the game's language folders
// (regionUS/USen/message...), which it replaces - about half of that language's at least and no other language's,
// or mod.json names its language ("language"). While it's on, the game is told that language whatever the Language
// setting says (the menus keep theirs): the pack wins. Its font is a .ttf / .otf in its folder; right-to-left text
// (Arabic) is shaped and laid out by runtime/arabic.cpp, checked first against the font (mods_language.cpp). mod.json's
// "language" only names it. Of the language mods that are on, the one highest in the list is used.
//
// The list's order and which mods are on: mods/order.txt, one mod per line, "+<folder>" on, "-<folder>" off, top
// first. A folder not listed there (copied in by hand) is on, at the end.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MODS_DIR "mods"  // (in the data folder, the working directory)

typedef struct {
    char id[256];            // its folder's name (a longer one isn't listed: its path couldn't be rebuilt)
    char name[128], version[32], author[128], desc[512];
    char romfs[1100];        // its romfs folder ("" when it has none)
    char games[64];          // the game versions mod.json names ("" when it names none: any)
    bool on;
    bool gameplay;           // mod.json says it changes gameplay, not only looks or sound
    bool exefs;              // it has exefs code patches (not applied)
    bool bad_json;           // mod.json couldn't be read
    int files;               // its romfs files
    int shadowed;            // of those, how many a mod above it (on) also has: that mod's are used
    char over[160];          // the mods (on) whose files overlap with its own, by name ("" none)
    // a language mod: the game language its text replaces ("en-US"; "" not a language mod), that language's folder in
    // the romfs ("regionUS/USen"), mod.json's name for it, its own font ("" none)
    char lang[8], lang_dir[32], lang_name[64], font[1100];
    // a language mod that can't be used, and why (mods_language_check: its font lacks characters...; "" usable or
    // not checked)
    char lang_why[200];
    unsigned long long lang_sig;  // its language folder's files, by size and time (when its check is due again)
} Mod;

// What a language mod's text needs, as the check found it (mods_language.cpp)
typedef struct {
    bool rtl;         // right-to-left text (Arabic): shaped and laid out by runtime/arabic.cpp
    bool as_stored;   // made for the console (already joined and reversed): drawn as stored, no layout
    char font[1100];  // the font for the game's text: its own, else one that has every character it needs
    char why[200];    // "" usable; else why not (English, for the log; the Mods page shows mods_language_reason)
} ModsLangCheck;
// The check (mods_language.cpp, set by the app: tests have none, and every language mod counts as usable)
extern bool (*mods_language_checker)(const Mod *m, ModsLangCheck *out);

// The mods in mods/, in the list's order (read again by every call: the folder may have changed).
void mods_scan(void);
int mods_count(void);
const Mod *mods_at(int i);
// The list's changes, written to order.txt at once.
void mods_set_on(int i, bool on);
void mods_move(int i, int dir);  // up (-1) / down (+1)
bool mods_remove(int i);         // deletes the mod's folder
// A mod from a .zip: unpacked into mods/<the zip's name, or its one folder's>/ (id: that folder's name). Files
// only, no list: any thread (the Mods page runs it on its own, a big mod takes a while). MODS_FAILED: why says why.
// A mod that is there already is replaced by the zip's version when both have the same name in their mod.json
// (MODS_UPDATED: its order.txt line stays, so its place and on / off do too). With no such names its folder's name says
// little ("romfs.zip" from two places): MODS_ASK, id is the mod that's there, and the zip's files wait for
// mods_unpack_answer (until the next import or mods_clean_adding).
typedef enum { MODS_FAILED, MODS_ADDED, MODS_UPDATED, MODS_ASK } ModsImport;
ModsImport mods_unpack_zip(const char *zip, char *id, size_t id_cap, char *why, size_t why_size);
// The answer: nothing changed (MODS_FAILED, why ""), the mod that's there replaced, or the zip's beside it with a number
// after its folder's name. Any thread, as above.
typedef enum { MODS_CANCEL, MODS_KEEP_BOTH, MODS_REPLACE } ModsAnswer;
ModsImport mods_unpack_answer(ModsAnswer a, char *id, size_t id_cap, char *why, size_t why_size);
// That mod on, at the top of the list.
void mods_put_first(const char *id);
// What an import the app was closed during left: its folder removed, a mod it was replacing put back. Not while an
// import runs.
void mods_clean_adding(void);
// Unpacked and in the list at once, a question answered with Cancel (tests).
bool mods_add_zip(const char *zip, char *why, size_t why_size);

// The game version a mod's "game" entry is checked against ("1.0.0", "1.0.1"...; NULL: not known, every mod loads).
void mods_set_game(const char *release);
bool mods_game_ok(const Mod *m);
// on its game version and its mod.json read: the game gets its files when it's on (one whose mod.json couldn't be read
// is listed as Not used: it might be for another game version)
bool mods_usable(const Mod *m);

// ---- the game's side (runtime/services/fs.c), when it opens the RomFS: the mods that are on, their files
void mods_mount(void);
void mods_unmount(void);
// The mod file that replaces or adds romfs path `rel`: its host path in out. false: no mod has it.
bool mods_romfs_file(const char *rel, char *out, size_t cap);
// The mod files, in path order (to find the ones the game doesn't have): rel paths and host paths.
int mods_file_count(void);
const char *mods_file_rel(int i);
const char *mods_file_host(int i);
// The mods that are on, by name ("Name 1.2, Other": for the log and crash reports; "" none).
const char *mods_on_names(void);

// ---- the language mod, picked when the game boots (runtime/main.c, before the game asks for its language or fonts):
// the highest language mod that's on and usable. Its language goes to the game (settings.h g_game_language), its font
// to the game's Standard font (g_game_font), right-to-left to g_rtl_layout. A language mod that isn't usable is
// passed over (its files aren't laid over the game's either: its text would be drawn wrong), and logged.
// A mod's romfs files, as paths relative to its romfs folder, each handed to fn (path order; links passed over)
void mods_each_file(const Mod *m, void (*fn)(const char *rel, void *ctx), void *ctx);
// A language mod's check as the last scan made it (false: failed, or not checked)
bool mods_language_result(const Mod *m, ModsLangCheck *out);
// path's bytes (malloc'ed) if it's a regular file, not a link, FIFO or device, of at most max bytes; false: absent
// (*len 0) or refused (*len 1)
bool mods_read_small_file(const char *path, size_t max, char **out, size_t *len);
// The check put to use (mods_language_checker): the start screen's Mods page and the boot
void mods_language_init(void);
void mods_language_boot(const char *exefs);  // (exefs: the game version the mods are checked against)
// The game language codes' folder names ("en-US" -> "USen"), and back ("" / NULL: not one)
const char *mods_language_folder(const char *code);
const char *mods_language_code(const char *folder);

#ifdef __cplusplus
}
#endif
