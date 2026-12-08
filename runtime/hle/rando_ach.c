// Randomizer achievements (the LR- rules in runtime/achievement_rules.inc, Section::Randomizer): earned only in seeds,
// each when its goal happens - the seed beaten (run_timer.c's ending, both goals) or a dungeon boss beaten (the boss's
// own defeat flag) - while the active seed's settings (seed.json, runtime/rando/seed.h) match its row.
// The overlay (achievements_overlay.mm) takes the rows met and records them; vanilla rules never count in a seed.
//
// What the seed can't tell is kept per seed as marker files in its folder: the Hint Sheet used (hint_sheet.c), the
// check tracker turned on while it was played (an app setting, not a seed one), and the Save Editor used (menu.mm),
// which rules the whole seed out.
#include "../game_addresses.h"
#include "../rando.h"
#include "../rando/seed.h"
#include "../settings.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../cpu.h"
#include "../hle.h"
#include "../rt.h"

enum { GOAL_SEED = 1, GOAL_BOSS = 2 };
enum { ROWS = 40 };

static _Atomic uint64_t g_met;  // rows met (bit n-1 = LR-00n), not yet taken by the overlay
uint64_t rando_ach_take(void) { return atomic_exchange(&g_met, 0); }

static bool marker(const char *name) {
    const char *dir = rando_seed_dir();
    if (!dir) return false;
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    return access(p, F_OK) == 0;
}
static void set_marker(const char *name) {
    const char *dir = rando_seed_dir();
    if (!dir || marker(name)) return;
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "w");
    if (f) fclose(f);
    LOG("[achievements] rando: %s\n", name);
}
// menu.mm: the Save Editor changed the save - no Randomizer achievement for this seed any more
void rando_ach_save_edited(void) { set_marker("ach_save_edited"); }
// hint_sheet.c: the Hint Sheet was shown
void rando_ach_hint_used(void) { set_marker("ach_hint_sheet_used"); }

static bool on(const char *k) { return rando_setting(k); }
static bool str_is(const char *k, const char *v) {
    const char *s = rando_seed_str(rando_seed(), k);
    return s && !strcmp(s, v);
}
static int64_t num(const char *k) { return rando_seed_int(rando_seed(), k, 0); }
static bool entrances(void) { return on("shuffle-dungeons") || num("entrance-tier") >= 2; }
static bool decoupled(void) { return num("entrance-tier") >= 2 && on("entrance-decoupled"); }
static bool all_dungeon_items(void) {  // maps, compasses and stone beaks all shuffled
    int n = rando_seed_list_len(rando_seed(), "dungeon-items-start");
    return n == 0 || (n < 0 && str_is("dungeon-items", "all"));
}

static int goal(int row) { return (row >= 19 && row <= 28) || row == 37 || row == 38 ? GOAL_BOSS : GOAL_SEED; }

static bool row_on(int row, bool companion) {
    const RandoSeed *s = rando_seed();
    switch (row) {
    case 1: return true;
    case 2: return num("triforce-hunt") > 0;
    case 3: return on("digs");
    case 4: return on("bushes");
    case 5: return on("pots");
    case 6: return on("rocks");
    case 7: return on("apples");
    case 8: return on("shellsanity");
    case 9: return str_is("traps", "trapsanity");
    case 10: return !str_is("keysanity", "off") && rando_seed_str(s, "keysanity");
    case 11: return entrances() && !decoupled();
    case 12: return decoupled();
    case 13: return str_is("dungeon-room-shuffle", "coupled");
    case 14: return str_is("dungeon-room-shuffle", "decoupled");
    case 15: return on("boss-souls");
    case 16: return on("randomize-enemies");
    case 17: return on("no-buff-drops");
    case 18:
        return on("digs") && on("bushes") && on("pots") && on("rocks") && on("apples") && on("shellsanity") &&
               str_is("traps", "trapsanity") && str_is("keysanity", "all") && decoupled() &&
               str_is("dungeon-room-shuffle", "decoupled") && on("boss-souls") && on("miniboss-souls") &&
               on("randomize-enemies");
    case 19: return on("weather-cycle");
    case 20: return on("randomize-music");
    case 21: return on("random-cosmetics");
    case 22: return on("randomize-environments");
    case 23: return on("hookshot-anything");
    case 24: return rando_seed_format(s) == 1 && on("stealing");  // (true: Steal without sword; older seeds: plain stealing)
    case 25: return str_is("shopsanity", "random") && rando_seed_has(s, "stealing") && !on("stealing") &&
                    !rando_seed_str(s, "stealing");
    case 26: return str_is("traps", "several") || str_is("traps", "many") || str_is("traps", "trapsanity");
    case 27: return on("bad-pets") && companion;
    case 28: return on("randomize-enemies") && on("enemy-minibosses") && num("miniboss-frequency") >= 2;
    case 29: return rando_seed_str(s, "shopsanity") && !str_is("shopsanity", "off");
    case 30: return on("include-dampe");
    case 31: return on("include-fishing");
    case 32: return on("include-rapids");
    case 33: {
        static const char *const kShells[] = {"5-seashell-reward", "15-seashell-reward", "30-seashell-reward",
                                              "40-seashell-reward", "50-seashell-reward"};
        for (int i = 0; i < 5; i++)
            if (rando_seed_list_has(s, "excluded-locations", kShells[i])) return false;
        return true;
    }
    case 34: return on("shuffle-instruments");
    case 35: return all_dungeon_items();
    case 36: return on("miniboss-souls");
    case 37: return rando_seed_list_len(s, "starting-items") >= 0 && !rando_seed_list_has(s, "starting-items", "sword");
    case 38: return on("chest-looks");
    case 39: return !on("hints") && !marker("ach_hint_sheet_used");
    case 40: return decoupled() && !marker("ach_tracker_used");
    }
    return false;
}

// A goal reached: every row with that goal (the seed beaten covers the boss rows too) whose settings match
static void reached(int g, bool companion) {
    if (!rando_seed()) return;
    if (marker("ach_save_edited")) { LOG("[achievements] rando: the Save Editor was used in this seed\n"); return; }
    uint64_t met = 0;
    for (int row = 1; row <= ROWS; row++)
        if ((goal(row) == g || g == GOAL_SEED) && row_on(row, companion)) met |= 1ull << (row - 1);
    LOG("[achievements] rando: %s, rows %llx\n", g == GOAL_SEED ? "seed beaten" : "dungeon boss beaten", (unsigned long long)met);
    atomic_fetch_or(&g_met, met);
}
// run_timer.c: the ending (the Wind Fish or the Triforce hunt)
void rando_ach_seed_beaten(void) {
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    reached(GOAL_SEED, s[0x555d] != 0);
}

// Each dungeon boss's defeat flag (the same bytes as LA-096..104): Moldorm, Genie, Slime Eye, Angler Fish, Slime Eel,
// Facade, Evil Eagle, Hot Head, Evil Orb
static const struct { uint16_t off; uint8_t mask; } kBosses[] = {
    {0x5e20, 0x02}, {0x5e23, 0x80}, {0x5e27, 0x10}, {0x5e29, 0x04}, {0x5e2f, 0x80},
    {0x5e31, 0x08}, {0x5e36, 0x20}, {0x5e3b, 0x08}, {0x5e3f, 0x40},
};
static bool g_fresh = true;
RT_ON_RESET(rando_ach_reset) { g_fresh = true; }

// Game thread, every frame (ach_events.c)
int game_in_play(void);
void rando_ach_tick(void) {
    static uint16_t was;
    if (!rando_seed_dir() || !game_in_play()) { g_fresh = true; return; }
    if (g_settings.tracker) set_marker("ach_tracker_used");
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    uint16_t now = 0;
    for (int i = 0; i < 9; i++)
        if (s[kBosses[i].off] & kBosses[i].mask) now |= 1u << i;
    if (!g_fresh && (now & ~was)) reached(GOAL_BOSS, s[0x555d] != 0);
    was = now, g_fresh = false;
}
