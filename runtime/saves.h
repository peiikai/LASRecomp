// Saves: export and import (runtime/saves.c; the start screen's Settings > Storage rows,
// runtime/ui/launcher.mm).
//
// A saves bundle is a .zip laid out as the data folder is, so it can also be unpacked by hand:
//   lasrecomp-saves.txt                         what made it (format, app and game version) and when each slot was saved
//   save/save_0/savedataN.bin (+ sidecars, screenshotN.bin)              the vanilla game's files 1-3 and autosave (N 0-3)
//   rando/<seed>/save/save_0/...                                          each seed's own slots
//   rando/<seed>/seed.json, exefs/*.pchtxt, spoiler.txt, ...              the seed itself, so it plays where it was never made
// Never game files: a seed folder's romfs/ (seeds made before seed.json) is left out, and so are those seeds.
//
// Import checks every save (size, version, both CRCs) before anything is written, zips the files it replaces into
// backups/ first, writes each file in one step (a temporary copy renamed over it) and takes a slot's sidecars with
// it, so a save and its .flagsx always match. It runs on the start screen only: the game holds no save open there.
//
// A bundle can also hold just one save (saves_export_one). Loose saves (an emulator's savedataN.bin files, or a .zip of
// them) go into the slots the player picks through a bundle made for them (saves_loose_import).

#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SAVES_SLOTS = 4 };

typedef struct {
    char seed[128];                 // "" the vanilla game, else the seed's folder name
    unsigned slots;                 // bit N: slot N (savedataN.bin) is in the bundle
    long long mtime[SAVES_SLOTS];   // when each was saved (seconds since 1970, UTC; 0 not known)
    bool seed_files;                // the bundle carries the seed itself
    const char *problem;            // NULL: can be imported; else why not (English, for L())
} SavesGame;

typedef struct {
    int n;
    SavesGame *g;                   // n games (saves_info_free)
    char app[32], game[48];         // what made it (from its lasrecomp-saves.txt)
} SavesInfo;

// NULL when the save file's bytes are a save of this game, else why not ("damaged (body checksum)", ...)
const char *saves_check(const unsigned char *b, size_t n);

// Every save (vanilla and each seed's, with the seeds) into a new bundle at zip. app: the app's version, for its
// lasrecomp-saves.txt. false: err says why (nothing is left at zip).
bool saves_export(const char *zip, const char *app, char *err, size_t n);
// One save (slot of the game seed, "" vanilla) into a new bundle at zip, with its seed: the same format, for Import
// saves elsewhere. false: err says why.
bool saves_export_one(const char *zip, const char *seed, int slot, char *err, size_t n);
// Every save of the nseeds games seeds ("" vanilla), with their seeds, into a new bundle at zip. false: err says why.
bool saves_export_games(const char *zip, const char *const *seeds, int nseeds, char *err, size_t n);
// The games here: vanilla and the seeds with a save (each with its slots and times). all: every seed folder too, even
// without a save (where loose saves can go; on Windows not one named like a device). false: out of memory.
bool saves_here(SavesInfo *info, bool all);
// What the bundle at zip holds, each save checked. false: it isn't a saves bundle (err says why). info starts zeroed
// or holds an earlier saves_inspect, which is freed first.
bool saves_inspect(const char *zip, SavesInfo *info, char *err, size_t n);
void saves_info_free(SavesInfo *info);
// The slots take[i] (info->n of them) of game i of info (saves_inspect of the same zip) into the data folder: the files they replace
// zipped into backups/ first. false: err says why; a failure before the first write leaves everything as it was.
bool saves_import(const char *zip, const SavesInfo *info, const unsigned *take, char *err, size_t n);
// ---- loose saves: savedataN.bin files from elsewhere (an emulator's save folder, a single file), and .zip files of
// them without lasrecomp-saves.txt. Each is put into the slot the player picks, through a bundle made for it (the same
// checks, backup and commit as a bundle's import).
typedef struct {
    char name[200];                 // as shown: the file's name, or "<zip's name>: <path in it>"
    const char *problem;            // NULL: a save of this game; else why not (English, for L())
    long long mtime;                // when it was saved (seconds since 1970; 0 not known)
    bool take;                      // imported (the player's tick; starts on for every good one)
    char to_seed[128];              // where it goes: the game ("" vanilla) and slot (starts as its name's N, else 0)
    int to_slot;
    char path[1024], entry[512];    // (saves.c: the file, and the save's path in it when it is a .zip; "" not)
} SavesLoose;
typedef struct { int n; SavesLoose *f; } SavesLooseList;

// A .zip made by Export saves (it has lasrecomp-saves.txt): saves_inspect / saves_import it
bool saves_is_bundle(const char *path);
// Every save in the picked files (n of them): loose .bin files and .zip files of them, each checked. A file with no
// save in it is listed with its problem. list starts zeroed or holds an earlier one, freed first. false: out of memory.
bool saves_loose_inspect(const char *const *paths, int n, SavesLooseList *list);
void saves_loose_free(SavesLooseList *list);
// The ticked ones of list into their slots: the saves they replace zipped into backups/ first. Two going to the same
// slot are refused. false: err says why.
bool saves_loose_import(const SavesLooseList *list, char *err, size_t n);
// Save folders a cut-off import or game save left half done, made whole (the start screen, before any game runs)
void saves_recover(void);
// One save folder made whole the same way (runtime/services/fs.c: every save mount, before it reads anything, so a
// game started without the start screen never reads a save whose old files a cut-off import set aside)
void saves_finish_dir(const char *dir);
// Any save at all in the data folder (Export has something to do)
bool saves_any(void);
// A slot as the start screen names it ("File 1" ... "Autosave"), English for L()
const char *saves_slot_name(int slot);
// The app's version, written into bundles (the start screen sets it)
void saves_app_version(const char *v);
#ifdef SAVES_TEST
// (tools/test_saves.c: an import cut off after this many working copies of a slot; 0 never. Not in the app)
extern int saves_test_cut;
#endif

#ifdef __cplusplus
}
#endif
