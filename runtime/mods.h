// Mods (runtime/mods.c): folders in the data folder's mods/, each one mod, set up on the start screen (Mods, below
// Settings: runtime/ui/mods_ui.mm). A mod replaces or adds game files: its romfs/ is laid over the game's RomFS when the
// game opens it (runtime/services/fs.c), the same way a randomizer seed's files are. A seed's own files win over a
// mod's; between mods, the one higher in the list wins.
//
// A mod folder holds romfs/ and an optional mod.json:
//   { "name": "...", "version": "1.2", "author": "...", "description": "...", "game": ["1.0.0"], "gameplay": true }
// Without mod.json the folder's name is its name. Mods made for Switch emulators work as they are: romfs/ may sit a
// few folders down (atmosphere/contents/<program ID>/romfs). Their exefs/ code patches aren't applied (yet).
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
} Mod;

// The mods in mods/, in the list's order (read again by every call: the folder may have changed).
void mods_scan(void);
int mods_count(void);
const Mod *mods_at(int i);
// The list's changes, written to order.txt at once.
void mods_set_on(int i, bool on);
void mods_move(int i, int dir);  // up (-1) / down (+1)
bool mods_remove(int i);         // deletes the mod's folder
// A mod from a .zip: unpacked into mods/<the zip's name, or its one folder's>/ (id: that folder's name). Files
// only, no list: any thread (the Mods page runs it on its own, a big mod takes a while). false: why says why.
bool mods_unpack_zip(const char *zip, char *id, size_t id_cap, char *why, size_t why_size);
// That mod on, at the top of the list.
void mods_put_first(const char *id);
// The folder an import unpacks into, removed (one the app was closed during). Not while an import runs.
void mods_clean_adding(void);
// Both at once (tests).
bool mods_add_zip(const char *zip, char *why, size_t why_size);

// The game version a mod's "game" entry is checked against ("1.0.0", "1.0.1"...; NULL: not known, every mod loads).
void mods_set_game(const char *release);
bool mods_game_ok(const Mod *m);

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

#ifdef __cplusplus
}
#endif
