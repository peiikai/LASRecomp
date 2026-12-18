// "Untouchable" (achievement_rules.inc, Missable): the game beaten on a file that was never hit. Each save file is
// known by its UUID (save +8, 16 bytes). A file is followed only from a new game (nothing in the bag, the Wind Fish
// asleep); its first hit (health going down), a cheat or a Save Editor change marks it in a list in the data folder,
// at once, so reloading an earlier save of that file doesn't bring it back. Not in randomizer seeds (rando_ach.c).
#include "../game_addresses.h"
#include "../rando.h"
#include "../settings.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ach_events.h"
#include "../cpu.h"
#include "../hle.h"
#include "../rt.h"

const char *rt_data_root(void);
void ach_events_raise(int ev, const char *why);
int game_in_play(void);

enum { NONE, CLEAN, HIT };
static char g_uuid[33];  // the live file's UUID as hex ("" before one is in play)
static int g_state;      // NONE (not followed), CLEAN or HIT

static void path(char *p, size_t cap) {
    const char *o = getenv("LARECOMP_NOHIT_FILE");  // (tests)
    snprintf(p, cap, "%s", o ? o : "");
    if (!o) snprintf(p, cap, "%s/achievements-nohit.log", rt_data_root());
}
static int lookup(const char *uuid) {  // the last line for this file wins
    char p[1100], line[64];
    path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return NONE;
    int st = NONE;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, uuid, 32) && line[32] == ' ') st = line[33] == 'H' ? HIT : CLEAN;
    fclose(f);
    return st;
}
static void record(int st, const char *why) {
    if (!g_uuid[0] || g_state == st) return;
    char p[1100];
    path(p, sizeof p);
    FILE *f = fopen(p, "a");
    if (f) { fprintf(f, "%s %c\n", g_uuid, st == HIT ? 'H' : 'C'); fclose(f); }
    g_state = st;
    LOG("[achievements] no-hit file %.8s: %s\n", g_uuid, why);
}

// menu.mm: the Save Editor or the Cheats page changed the save (a seed's Randomizer achievements, or this)
void ach_save_tampered(void) {
    extern void rando_ach_save_edited(void);
    if (rando_seed_dir()) rando_ach_save_edited();
    else if (g_state == CLEAN) record(HIT, "the save was edited");
}

static bool g_fresh = true;
RT_ON_RESET(nohit_reset) { g_fresh = true; g_uuid[0] = 0; }

// Game thread, every frame (ach_events.c)
void nohit_tick(void) {
    static int hp_was;
    if (rando_seed_dir() || !game_in_play()) { g_fresh = true; return; }
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    char uuid[33];
    for (int i = 0; i < 16; i++) snprintf(uuid + 2 * i, 3, "%02x", s[8 + i]);
    int hp = (int16_t)(s[0x5544] | s[0x5545] << 8);
    if (strcmp(uuid, g_uuid)) {  // (another file, or the first frame of play)
        memcpy(g_uuid, uuid, sizeof g_uuid);
        g_state = lookup(uuid);
        uint32_t bag;
        memcpy(&bag, s + 0x5568, 4);
        if (g_state == NONE && bag == 0 && !(s[0x5dde] & 1)) record(CLEAN, "a new game, followed from here");
        g_fresh = true;
    }
    if (g_state == CLEAN) {
        if (g_settings.cheat_hearts || g_settings.cheat_ammo || g_settings.cheat_rupees) record(HIT, "a cheat is on");
        else if (!g_fresh && hp < hp_was) record(HIT, "Link was hit");
    }
    hp_was = hp, g_fresh = false;
}

// achievements_overlay.mm: the file in play can't earn Untouchable (hit, or not followed from a new game)
bool nohit_file_ruled_out(void) { return g_uuid[0] && g_state != CLEAN; }

// run_timer.c: the ending outside a seed
void nohit_game_beaten(void) {
    if (g_state == CLEAN && !rando_seed_dir()) ach_events_raise(ACH_EV_NOHIT, "the game beaten without a hit");
}
