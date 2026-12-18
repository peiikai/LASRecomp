// Achievement events the save doesn't show (runtime/ach_events.h, Rule::Event): watched here on the game thread, once
// per frame, mostly from the level's placed actors (GA(ACTOR_REGISTRY): nodes {next, .., key +0x10, actor +0x18}, the
// key as in the level's files); the overlay awards them (achievements_overlay.mm, ach_events_take).
//
// An enemy that is defeated leaves the registry; so does one whose room is unloaded, two or more rooms away from
// Link's. Enemies with a state machine first go to state 13 (asleep) when their room is left behind and to their
// own end state when defeated (Goponga Flower: 14, ten frames before it goes) - measured with LARECOMP_ACH_PROBE.
#include "../game_addresses.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../ach_events.h"
#include "../cpu.h"
#include "../hle.h"
#include "../rt.h"

static _Atomic uint64_t g_pending;  // event bits raised, not yet taken by the overlay
uint64_t ach_events_take(void) { return atomic_exchange(&g_pending, 0); }
void ach_events_raise(int ev, const char *why);  // (other watchers: nohit.c)
void ach_events_raise(int ev, const char *why) {
    atomic_fetch_or(&g_pending, 1ull << ev);
    LOG("[achievements] event %d: %s\n", ev, why);
}
#define raise_event ach_events_raise

static const char *level_name(void) {
    uint64_t ps = LD64(GA(PLAYER_STATUS_PTR));
    return ps ? (const char *)(uintptr_t)ps : "";
}

bool doorjump_player_xz(uint64_t frame, float *x, float *z);
static char g_cell[4];  // Link's room this frame ("08C"), "" unknown
static void update_cell(uint64_t frame) {
    float x, z;
    g_cell[0] = 0;
    if (!doorjump_player_xz(frame, &x, &z)) return;
    int c = (int)floorf(x / 15.0f), r = (int)floorf(z / 12.0f);
    if (c >= 0 && c < 26 && r >= 0 && r < 98) snprintf(g_cell, sizeof g_cell, "%02d%c", r + 1, 'A' + c);
}

static bool heap_ptr(uint64_t q, uint64_t size) { return q >= HEAP_BASE && q + size <= HEAP_BASE + HEAP_MAX && !(q & 7); }

// An enemy's hit points (its life component, the first member with the enemy life vtable; +0x168), -1: none found
static int enemy_hp(uint64_t a) {
    for (uint64_t o = 0x80; o < 0x3000; o += 8) {
        uint64_t q = LD64(a + o);
        if (heap_ptr(q, 0x200) && LD64(q) == GA(ENEMY_LIFE_VTABLE)) return (int32_t)LD32(q + 0x168);
    }
    return -1;
}

static bool code_ptr(uint64_t p) { return p >= MAIN_BASE && p < GA(MAIN_CODE_SCAN_END); }
// An actor's first state machine (its state byte at +0xd), 0: none (ctx at +0x40 = the actor, a state's enter /
// exec member function after it - miniboss.c's LARECOMP_MB_SCAN)
static uint64_t state_machine(uint64_t o) {
    for (uint64_t off = 0; off < 0x2400; off += 8)
        if (LD64(o + off + 0x40) == o && (code_ptr(LD64(o + off + 0x48)) || code_ptr(LD64(o + off + 0x50)))) return off;
    return 0;
}

// LARECOMP_ACH_PROBE=1 (RE): the level's placed enemies - seen, hit points and state changing, gone
static void probe_tick(uint64_t frame) {
    static uint64_t keys[128], actors[128], sms[128];
    static uint8_t st[128];
    static int hp[128], n;
    static char lv[32];
    if (strcmp(lv, level_name())) { n = 0; strncpy(lv, level_name(), sizeof lv - 1); }
    uint64_t map = LD64(GA(ACTOR_REGISTRY));
    bool here[128] = {0};
    int count = 0;
    for (uint64_t node = map ? LD64(map + 0x10) : 0; node && count < 8192; node = LD64(node), count++) {
        uint64_t key = LD64(node + 0x10), a = LD64(node + 0x18);
        if (!heap_ptr(a, 0x400)) continue;
        const char *nm = (const char *)(uintptr_t)(a + 0x18);
        if (memcmp(nm, "Enemy", 5) && memcmp(nm, "Npc", 3)) continue;
        int i = 0;
        while (i < n && keys[i] != key) i++;
        int h = memcmp(nm, "Enemy", 5) ? -1 : enemy_hp(a);
        if (i == n) {
            int f = 0;
            while (f < n && actors[f]) f++;
            if (f == 128) continue;
            if (f == n) n++;
            i = f, keys[i] = key, actors[i] = a, hp[i] = h, sms[i] = state_machine(a), st[i] = sms[i] ? LD8(a + sms[i] + 0xd) : 0;
            LOG("[ach-probe] f%llu %s seen: key %llx actor %llx vt main+%#llx hp %d sm +%#llx\n", (unsigned long long)frame, nm,
                (unsigned long long)key, (unsigned long long)a, (unsigned long long)(LD64(a) - MAIN_BASE), h, (unsigned long long)sms[i]);
        } else if (hp[i] != h || actors[i] != a) {
            LOG("[ach-probe] f%llu %s hp %d -> %d%s\n", (unsigned long long)frame, nm, hp[i], h, actors[i] != a ? " (new actor)" : "");
            hp[i] = h, actors[i] = a;
        }
        if (sms[i] && actors[i] == a && LD8(a + sms[i] + 0xd) != st[i]) {
            LOG("[ach-probe] f%llu %s state %u -> %u (sm +%#llx)\n", (unsigned long long)frame, nm, st[i], LD8(a + sms[i] + 0xd),
                (unsigned long long)sms[i]);
            st[i] = LD8(a + sms[i] + 0xd);
        }
        here[i] = true;
    }
    for (int i = 0; i < n; i++)
        if (!here[i] && actors[i]) {
            LOG("[ach-probe] f%llu key %llx gone (Link in %s)\n", (unsigned long long)frame, (unsigned long long)keys[i], g_cell);
            actors[i] = 0;
        }
}

// LARECOMP_ACH_KILL=<frame>:<key hex>,... (test): remove placed actors through the game's own kill at that frame
static void kill_tick(Cpu *c, uint64_t frame) {
    const char *e = getenv("LARECOMP_ACH_KILL");
    if (!e) return;
    for (const char *p = e; p && *p;) {
        unsigned long at = strtoul(p, (char **)&p, 10);
        uint64_t key = *p == ':' ? strtoull(p + 1, (char **)&p, 16) : 0;
        if (frame == at && key) {
            uint64_t map = LD64(GA(ACTOR_REGISTRY));
            int n = 0;
            for (uint64_t node = map ? LD64(map + 0x10) : 0; node && n < 8192; node = LD64(node), n++) {
                if (LD64(node + 0x10) != key) continue;
                uint64_t saved[31], sp = c->sp;
                memcpy(saved, c->x, sizeof saved);
                c->x[0] = LD64(node + 0x18);
                guest_call(c, GA(ACTOR_KILL));
                memcpy(c->x, saved, sizeof saved);
                c->sp = sp;
                LOG("[ach-probe] f%llu key %llx killed\n", (unsigned long long)frame, (unsigned long long)key);
                break;
            }
        }
        while (*p == ',') p++;
    }
}

// ---- the watched enemies
typedef struct {
    bool present;
    uint8_t state;  // its state machine's state, 0xff none
} Seen;
// One walk of the registry: which of keys[] are placed now, and their states
static void watch(const uint64_t *keys, int n, Seen *now) {
    for (int i = 0; i < n; i++) now[i] = (Seen){false, 0xff};
    uint64_t map = LD64(GA(ACTOR_REGISTRY));
    int count = 0;
    for (uint64_t node = map ? LD64(map + 0x10) : 0; node && count < 8192; node = LD64(node), count++) {
        uint64_t key = LD64(node + 0x10), a = LD64(node + 0x18);
        for (int i = 0; i < n; i++) {
            if (keys[i] != key || !heap_ptr(a, 0x400)) continue;
            uint64_t sm = state_machine(a);
            now[i] = (Seen){true, sm ? LD8(a + sm + 0xd) : 0xff};
        }
    }
}
// Defeated this frame: there last frame, awake, gone now
static bool defeated(const Seen *was, const Seen *now) { return was->present && was->state != 13 && !now->present; }

static int cell_row(const char *cell) { return (cell[0] - '0') * 10 + cell[1] - '0'; }
static bool cell_near(const char *a, const char *b) {  // the same room or a neighbour (diagonals too)
    return a[0] && b[0] && abs(cell_row(a) - cell_row(b)) <= 1 && abs(a[2] - b[2]) <= 1;
}

extern uint64_t renderer_present_count(void);
static bool g_log;  // LARECOMP_ACH_LIVE_LOG
static bool g_beetles_in, g_swamp_in;  // (Link in the room / area since the last frame)
static uint64_t g_held_at[4];  // the last frame A, B, X, Y were held

// Beetles Are the Bomb: the two Hardhat Beetles in Tail Cave 08C, left of the entrance, defeated within a quarter of a
// second of each other (RA: "simultaneously") while Link is in the room
static const uint64_t kBeetles[2] = {0x1f0315005cff5da9ULL, 0x1f0316005cff5da9ULL};
static void beetles_tick(const char *lv, uint64_t frame) {
    static Seen was[2];
    static uint64_t gone_at[2];
    static bool done;
    bool here = !strcmp(lv, "Lv01TailCave") && !strcmp(g_cell, "08C");
    if (!here) { g_beetles_in = false; return; }
    Seen now[2];
    watch(kBeetles, 2, now);
    if (!g_beetles_in) g_beetles_in = true, done = false, gone_at[0] = gone_at[1] = 0;
    else
        for (int i = 0; i < 2; i++)
            if (defeated(&was[i], &now[i])) {
                gone_at[i] = frame;
                if (g_log) LOG("[achievements] live: f%llu Hardhat Beetle %d defeated\n", (unsigned long long)frame, i);
            }
    memcpy(was, now, sizeof was);
    if (!done && gone_at[0] && gone_at[1] && llabs((long long)gone_at[0] - (long long)gone_at[1]) <= 15) {
        done = true;
        raise_event(ACH_EV_BEETLES, "both Hardhat Beetles at once");
    }
}

// Where the Swamp Flowers Grow: Bow-Wow eats all 9 Goponga Flowers (the 7 small, 2 large of Goponga Swamp) during one
// visit to the swamp's rooms, with no health lost and A, B, X and Y never pressed (RA: "without pressing A or B", the
// original's every attack); leave the swamp to retry
static const struct { uint64_t key; const char *cell; } kFlowers[9] = {
    {0x6202e2005cd3fc25ULL, "03C"}, {0x6202e3005cd3fc25ULL, "03C"}, {0x6202fd005cd3fc25ULL, "03D"},
    {0x6a0016005d0c5fb9ULL, "03E"}, {0x6a002b005d0c5fb9ULL, "03E"}, {0x6a0025005d0c5fb9ULL, "03E"},
    {0x6a0013005d0c5fb9ULL, "03E"}, {0x8d00c6005b83cc13ULL, "04D"}, {0x8d00b1005b83cc13ULL, "04D"},
};
static const char *const kSwamp[] = {"03C", "03D", "03E", "04C", "04D"};
static void swamp_tick(const char *lv, uint64_t frame, int hp, int hp_was) {
    static Seen was[9];
    static bool clean, done;
    static uint16_t eaten;
    bool here = false;
    for (size_t i = 0; i < sizeof kSwamp / sizeof *kSwamp; i++) here |= !strcmp(lv, "Field") && !strcmp(g_cell, kSwamp[i]);
    if (!here) { g_swamp_in = false; return; }
    uint64_t keys[9];
    for (int i = 0; i < 9; i++) keys[i] = kFlowers[i].key;
    Seen now[9];
    watch(keys, 9, now);
    if (!g_swamp_in) {
        g_swamp_in = true, clean = true, done = false, eaten = 0;
        if (g_log) LOG("[achievements] live: f%llu swamp attempt starts\n", (unsigned long long)frame);
    } else {
        for (int i = 0; i < 9; i++)
            if (defeated(&was[i], &now[i]) && cell_near(g_cell, kFlowers[i].cell)) {
                eaten |= 1u << i;
                if (g_log) LOG("[achievements] live: f%llu Goponga Flower %d gone (%d of 9)\n", (unsigned long long)frame, i, __builtin_popcount(eaten));
            }
        const char *why = NULL;
        if (hp < hp_was) why = "hurt";
        else if (frame - g_held_at[0] < 2 || frame - g_held_at[1] < 2 || frame - g_held_at[2] < 2 || frame - g_held_at[3] < 2) why = "A, B, X or Y pressed";
        else if (LD8(GA(LIVE_SAVE) + 0x555d) != 1) why = "Bow-Wow not along";
        if (why && clean && g_log) LOG("[achievements] live: f%llu swamp attempt spoiled (%s)\n", (unsigned long long)frame, why);
        if (why) clean = false;
    }
    memcpy(was, now, sizeof was);
    if (!done && clean && eaten == 0x1ff) {
        done = true;
        raise_event(ACH_EV_SWAMP, "every Goponga Flower eaten");
    }
}

// Am I Not Supposed to Use These?: Master Stalfos's first fight (Catfish's Maw 05F; its win sets flag 882) won with a
// Bomb Arrow fired in the room shortly before. A Bomb Arrow is an arrow (actor type 0xfa) made while both item buttons
// are pressed with the Bow and Bombs on them: the game makes no bomb actor for it (LARECOMP_LOG_SPAWN)
static uint64_t g_bomb_arrow_at;
void ach_events_spawn(uint32_t type) {
    if (type != 0xfa || strcmp(level_name(), "Lv05CatfishsMaw") || strcmp(g_cell, "05F")) return;
    const uint8_t *save = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    uint8_t x = save[0x5562], y = save[0x5563];  // (item bits: Bow 3, Bombs 2)
    uint64_t f = renderer_present_count();
    if (((x == 3 && y == 2) || (x == 2 && y == 3)) && f - g_held_at[2] < 12 && f - g_held_at[3] < 12) {
        g_bomb_arrow_at = f;
        if (g_log) LOG("[achievements] live: f%llu Bomb Arrow at Master Stalfos\n", (unsigned long long)f);
    }
}
static void bomb_arrows_tick(const char *lv, uint64_t frame, bool first) {
    static bool was;
    bool on = LD8(GA(LIVE_SAVE) + 0x5e2e) & 0x04;  // flag 882
    if (!first && on && !was && !strcmp(lv, "Lv05CatfishsMaw") && !strcmp(g_cell, "05F")) {
        if (g_bomb_arrow_at && frame - g_bomb_arrow_at <= 600) raise_event(ACH_EV_BOMB_ARROWS, "Master Stalfos beaten with Bomb Arrows");
        else if (g_log) LOG("[achievements] live: f%llu Master Stalfos beaten, no Bomb Arrow\n", (unsigned long long)frame);
    }
    was = on;
}

// A set of placed enemies all defeated during one visit to their rooms (an attempt starts when Link comes into the
// rooms, leaving them starts over); near: Link within a room of each enemy's own (rooms further away unload theirs)
typedef struct {
    const char *level;
    const char *const *cells;
    int ncells;
    const uint64_t *keys;
    const char *const *key_cells;  // each enemy's room
    int nkeys;
    bool in;
    Seen was[16];
    uint32_t down;
} KillSet;
static bool killset_in(const KillSet *k, const char *lv) {
    if (strcmp(lv, k->level)) return false;
    for (int i = 0; i < k->ncells; i++)
        if (!strcmp(g_cell, k->cells[i])) return true;
    return false;
}
// Returns the enemies defeated this frame (bits), -1 when Link just came in (a new attempt)
static int killset_tick(KillSet *k, const char *lv) {
    if (!killset_in(k, lv)) { k->in = false; return 0; }
    Seen now[16];
    watch(k->keys, k->nkeys, now);
    int got = 0;
    if (!k->in) k->in = true, k->down = 0, got = -1;
    else
        for (int i = 0; i < k->nkeys; i++)
            if (defeated(&k->was[i], &now[i]) && cell_near(g_cell, k->key_cells[i])) got |= 1 << i;
    memcpy(k->was, now, sizeof now[0] * k->nkeys);
    if (got > 0) k->down |= (uint32_t)got;
    return got;
}

// The Giant Ghini and Friends: the four Ghini of the graveyard's top-right rooms in one visit
static const char *const kGraveyard[] = {"07G", "07H", "08G", "08H"};
static const uint64_t kGhini[] = {0x8d0034005b7e91edULL, 0x8d0093005b8370ccULL, 0x620148005ce2406bULL, 0x8d0048005b837056ULL};
static KillSet g_ghini = {"Field", kGraveyard, 4, kGhini, kGraveyard, 4};
static void ghini_tick(const char *lv, uint64_t frame) {
    int got = killset_tick(&g_ghini, lv);
    if (got > 0 && g_log) LOG("[achievements] live: f%llu Ghini down (%d of 4)\n", (unsigned long long)frame, __builtin_popcount(g_ghini.down));
    if (got > 0 && g_ghini.down == 0xf) raise_event(ACH_EV_GHINI, "the graveyard's four Ghini");
}

// Ballad of the Pol's Voice: the three Pol's Voices of Face Shrine 04H defeated by the Ocarina: each one goes within
// ten seconds of a press of the button the Ocarina is on (item bit 12; the song takes a few seconds)
static const char *const kPolsRoom[] = {"04H", "04H", "04H"};
static const uint64_t kPols[] = {0x4a0090005cf11d4dULL, 0x4a0082005cf11d4dULL, 0x4a008f005cf11d4dULL};
static KillSet g_pols = {"Lv06FaceShrine", kPolsRoom, 1, kPols, kPolsRoom, 3};
static uint64_t g_ocarina_at;  // the last frame the Ocarina's button was pressed
static void pols_tick(const char *lv, uint64_t frame) {
    static bool clean;
    int got = killset_tick(&g_pols, lv);
    if (got < 0) clean = true;
    if (got <= 0) return;
    bool song = g_ocarina_at && frame - g_ocarina_at <= 600;
    if (!song) clean = false;
    if (g_log) LOG("[achievements] live: f%llu Pol's Voice down (%d of 3)%s\n", (unsigned long long)frame, __builtin_popcount(g_pols.down), song ? " by the Ocarina" : ", no Ocarina");
    if (clean && g_pols.down == 0x7) raise_event(ACH_EV_POLS_VOICE, "Pol's Voices by the Ocarina");
}

// Session challenges: since the save was loaded (the title screen, a load or a reset starts over)
static uint16_t g_owls;  // owl statues read (kOwls)
static uint8_t g_fairies;  // Great Fairies healed at: FairyFountain01, 02, 03, the Field's (06D)
static bool g_ghost_house, g_ghost_grave;
static int16_t max_health(void) {  // (quarter hearts: 3 hearts, the containers and every 4 pieces; the Hearts rule's count)
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    uint16_t c = (uint16_t)(s[0x5558] | s[0x5559] << 8) & 0x1ff;
    uint32_t p = (uint32_t)(s[0x5550] | s[0x5551] << 8 | s[0x5552] << 16 | (uint32_t)s[0x5553] << 24);
    return (int16_t)(4 * (3 + __builtin_popcount(c) + __builtin_popcount(p) / 4));
}
static void session_tick(const char *lv, uint64_t frame, int hp, int hp_was) {
    // The Great Fairies of Koholint Island: healed to full by all four in one session
    int f = -1;
    if (!strncmp(lv, "FairyFountain0", 14) && lv[14] >= '1' && lv[14] <= '3' && !lv[15]) f = lv[14] - '1';
    else if (!strcmp(lv, "Field") && !strcmp(g_cell, "06D")) f = 3;
    if (f >= 0 && hp > hp_was && hp >= max_health() && !(g_fairies & 1 << f)) {
        g_fairies |= 1 << f;
        if (g_log) LOG("[achievements] live: f%llu healed by Great Fairy %d (%d of 4)\n", (unsigned long long)frame, f, __builtin_popcount(g_fairies));
        if (g_fairies == 0xf) raise_event(ACH_EV_FAIRIES, "healed by all four Great Fairies");
    }
    // A Ghostly Escort: the Ghost along (companion 3) both at his house and at his grave (Field 07E) in one session
    uint8_t comp = LD8(GA(LIVE_SAVE) + 0x555d);
    if (comp == 3) {
        bool house = !strcmp(lv, "GhostHouse"), grave = !strcmp(lv, "Field") && !strcmp(g_cell, "07E");
        if ((house && !g_ghost_house) || (grave && !g_ghost_grave)) {
            g_ghost_house |= house, g_ghost_grave |= grave;
            if (g_log) LOG("[achievements] live: f%llu the Ghost along at his %s\n", (unsigned long long)frame, house ? "house" : "grave");
            if (g_ghost_house && g_ghost_grave) raise_event(ACH_EV_GHOST_ESCORT, "the Ghost at his house and grave");
        }
    }
}

// Date Night - All Is Not Well: into Mabe's well (TownWell, the hole in Field 11A) with Marin along (companion 2)
// Money over Troubled Water: 100 Rupees during one raft ride - from leaving the ticket hut (RapidsRideTicket) until
// the next level
static void level_tick(const char *lv, uint64_t frame, bool first) {
    static char prev[32];
    static bool riding;
    static uint32_t rupees_at;
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    uint32_t rupees = (uint32_t)(s[0x5540] | s[0x5541] << 8 | s[0x5542] << 16 | (uint32_t)s[0x5543] << 24);
    if (!first && strcmp(prev, lv)) {
        if (!strcmp(lv, "TownWell") && s[0x555d] == 2) raise_event(ACH_EV_WELL_MARIN, "into the well with Marin");
        riding = !strcmp(prev, "RapidsRideTicket") && !strcmp(lv, "Field");
        rupees_at = rupees;
        if (riding && g_log) LOG("[achievements] live: f%llu raft ride starts (%u Rupees)\n", (unsigned long long)frame, rupees);
    }
    if (riding && rupees >= rupees_at + 100) {
        riding = false;
        raise_event(ACH_EV_RAFT_RUPEES, "100 Rupees on one raft ride");
    }
    strlcpy(prev, lv, sizeof prev);
}

// Dialogue achievements, by the labels of the messages shown (msbt labels, as the event flows name them after the
// file's "Name:"): any one of a set; all of a set's groups in one session; all in one visit to the level; or all
// without leaving the room
enum { MSG_ANY, MSG_SESSION, MSG_VISIT, MSG_ROOM };
typedef struct {
    int ev, scope;
    const char *what;
    const char *const *labels;  // ("Lv4MarinBeach*": any label starting so)
    const uint8_t *group;       // each label's group (MSG_SESSION / MSG_VISIT; all groups needed)
    int n, groups;
    uint32_t got;
    char level[32], cell[4];
} MsgSet;
static const char *const kTree[] = {"TalkingTree", "TalkingTree2"};
static const char *const kSkull[] = {"TalkingDesertScull"};
static const char *const kKiki[] = {"KiKiVSBowwow"};
static const char *const kRichard[] = {"RichardHateBowwow1", "RichardHateBowwow2"};
static const char *const kGrave[] = {"GhostGrave"};  // (GhostsGrave.bfevfl: only its powder entry shows it)
static const char *const kMarinCrane[] = {"AngryGameCreek"};  // (the owner after Marin plays; WantPlayGameMarin2 is Link saying no)
static const char *const kClosed[] = {"CloseGameShop"};
static const char *const kHippo[] = {"Hippo", "AngryHippo1", "AngryHippo2"};
static const uint8_t kHippoG[] = {0, 1, 2};
static const char *const kWorry[] = {"MarineWorry1", "MarineWorry2", "MarineWorry3", "MarineWorry4"};  // (PlayerStart: every dungeon exit)
static const char *const kBadBoy[] = {"MarinBreakPot1", "MarinBreakPot2"};  // (her second pot line is a 1 in 64 roll)
static const char *const kBeach[] = {"MarinLetter", "Lv4MarinBeach*", "MarinCapeDate1"};
static const uint8_t kBeachG[] = {0, 1, 2};
static const char *const kCukeman[] = {"Nomos1", "Nomos2", "Nomos3", "Nomos4"};  // (Nomos.bfevfl: in turn, from the first on spawn)
static const uint8_t kCukemanG[] = {0, 1, 2, 3};
static const char *const kWalrus[] = {"Lv4WalrusWithMarin"};  // (Walrus.bfevfl windfish_repop: only once he is awake)
static MsgSet kMsgSets[] = {
    {ACH_EV_TALKING_TREE, MSG_ANY, "a talking tree", kTree, NULL, 2, 1},
    {ACH_EV_DESERT_SKULL, MSG_ANY, "the desert's skull", kSkull, NULL, 1, 1},
    {ACH_EV_KIKI_BOWWOW, MSG_ANY, "Kiki chased off by Bow-Wow", kKiki, NULL, 1, 1},
    {ACH_EV_RICHARD_BOWWOW, MSG_ANY, "Richard and Bow-Wow", kRichard, NULL, 2, 1},
    {ACH_EV_DUST, MSG_ANY, "powder on the Ghost's grave", kGrave, NULL, 1, 1},
    {ACH_EV_MARIN_CRANE, MSG_ANY, "Marin plays the Trendy Game", kMarinCrane, NULL, 1, 1},
    {ACH_EV_SHOP_CLOSED, MSG_ANY, "the Trendy Game closes", kClosed, NULL, 1, 1},
    {ACH_EV_HIPPO, MSG_VISIT, "the hippo's lines", kHippo, kHippoG, 3, 3},
    {ACH_EV_MARIN_WORRY, MSG_ANY, "Marin's line as you leave a dungeon", kWorry, NULL, 4, 1},
    {ACH_EV_BAD_BOYS, MSG_ANY, "Marin sees a pot broken", kBadBoy, NULL, 2, 1},
    {ACH_EV_BEACH_DATE, MSG_SESSION, "Marin's note, the beach and the cliff", kBeach, kBeachG, 3, 3},
    {ACH_EV_CUKEMAN, MSG_ROOM, "the Cukeman's four lines", kCukeman, kCukemanG, 4, 4},
    {ACH_EV_WALRUS, MSG_ANY, "the Walrus resurfaces", kWalrus, NULL, 1, 1},
};

// Nutty Power Freak: Link's buff is one byte on his actor (+0x640: 1 Piece of Power, 2 Guardian Acorn, 0 none), so
// one switching straight to the other means the second was picked up while the first was still active
static void nutty_tick(void) {
    static uint8_t was;
    uint64_t gm = LD64(GA(GAME_MGR)), e = heap_ptr(gm, 0x4b0) ? LD64(gm + 0x4a8) : 0, o = heap_ptr(e, 0x90) ? LD64(e + 0x88) : 0;
    if (!heap_ptr(o, 0x648)) { was = 0; return; }
    uint8_t now = LD8(o + 0x640);
    if (now > 2) return;
    if (now && was && now != was) raise_event(ACH_EV_NUTTY, "a Guardian Acorn and a Piece of Power at once");
    was = now;
}

// The Shroomless Raccoon: Magic Powder on the raccoon sets RescueTarin (210); it counts while the witch has never made
// powder from a Sleepy Toadstool (MagicPowderFirstMessage, 319: Syrup.bfevfl) and none is in the bag (item bit 15)
static void raccoon_tick(bool first) {
    static int was = -1;
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    int now = s[0x5DC0 + 210 / 8] >> (210 % 8) & 1;
    if (!first && was == 0 && now) {
        bool witch = s[0x5DC0 + 319 / 8] >> (319 % 8) & 1, held = s[0x5568 + 1] >> 7 & 1;
        if (g_log) LOG("[achievements] live: raccoon rescued (witch's toadstool %d, toadstool held %d)\n", witch, held);
        if (!witch && !held) raise_event(ACH_EV_RACCOON, "the raccoon without a toadstool");
    }
    was = now;
}

// The Goodest of Metal Doges: Bow-Wow's bark ("BowwowDigHole") only points at a buried treasure, so it arms the
// achievement; it unlocks once a Secret Seashell or Heart Piece is dug up in that level with Bow-Wow still along
static uint64_t g_dig_at;
static char g_dig_level[32];
static uint64_t g_dig_have;
static uint64_t dig_items(const uint8_t *s) {
    uint64_t shells = 0, pieces = 0;
    memcpy(&shells, s + 0x5548, 8);
    memcpy(&pieces, s + 0x5550, 8);
    return (uint64_t)__builtin_popcountll(shells) << 32 | (uint64_t)__builtin_popcountll(pieces);
}
static void dig_tick(const char *lv, uint64_t frame) {
    if (!g_dig_at) return;
    const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
    uint64_t have = dig_items(s);
    if (strcmp(lv, g_dig_level) || s[0x555d] != 1 || frame - g_dig_at > 60 * 60 * 5) {
        g_dig_at = 0;  // (left, lost Bow-Wow, or five minutes went by)
        return;
    }
    if ((have >> 32) > (g_dig_have >> 32) || (have & 0xffffffff) > (g_dig_have & 0xffffffff)) {
        g_dig_at = 0;
        raise_event(ACH_EV_METAL_DOGE, "a treasure Bow-Wow sniffed out");
    }
    g_dig_have = have;
}

// A message looked up by its label as its window opens (hooks.c MSG_LABEL_SITE): "TalkingTree" for Npc:TalkingTree
void ach_events_message(uint64_t label, uint64_t len) {
    if (!label || len == 0 || len > 63) return;
    char lb[64];
    memcpy(lb, (const void *)(uintptr_t)label, len);
    lb[len] = 0;
    if (g_log) LOG("[achievements] live: f%llu message %s in %s %s\n", (unsigned long long)renderer_present_count(), lb, level_name(), g_cell);
    if (!strcmp(lb, "BowwowDigHole") && LD8(GA(LIVE_SAVE) + 0x555d) == 1) {
        g_dig_at = renderer_present_count() ? renderer_present_count() : 1;
        strlcpy(g_dig_level, level_name(), sizeof g_dig_level);
        g_dig_have = dig_items((const uint8_t *)(uintptr_t)GA(LIVE_SAVE));
        if (g_log) LOG("[achievements] live: Bow-Wow found a buried treasure\n");
    }
    for (size_t i = 0; i < sizeof kMsgSets / sizeof *kMsgSets; i++) {
        MsgSet *m = &kMsgSets[i];
        for (int k = 0; k < m->n; k++) {
            const char *want = m->labels[k];
            size_t wl = strlen(want);
            bool hit = want[wl - 1] == '*' ? !strncmp(lb, want, wl - 1) : !strcmp(lb, want);
            if (!hit) continue;
            bool room = m->scope == MSG_ROOM;
            if ((m->scope == MSG_VISIT || room) && (strcmp(m->level, level_name()) || (room && strcmp(m->cell, g_cell))))
                m->got = 0;  // (a new visit, or another room)
            if (m->scope == MSG_VISIT || room) strlcpy(m->level, level_name(), sizeof m->level), strlcpy(m->cell, g_cell, sizeof m->cell);
            uint32_t all = m->scope == MSG_ANY ? 1 : (1u << m->groups) - 1;
            uint32_t before = m->got;
            m->got |= m->scope == MSG_ANY ? 1 : 1u << m->group[k];
            if (g_log && m->got != before && m->scope != MSG_ANY)
                LOG("[achievements] live: %s %d of %d\n", m->what, __builtin_popcount(m->got), m->groups);
            if (m->got == all && before != all) raise_event(m->ev, m->what);
        }
    }
}

static _Atomic bool g_name_song;  // (heard on the file select: it counts once a file is in play)
// A song started by name (hooks.c BGM_PLAY_SITE): the file select's secret names (main+0xeb05d0) and the song Richard's
// house plays once Link has waited there 150 s (main+0xa25d20)
void ach_events_bgm(uint64_t name, uint64_t len) {
    if (!name || len == 0 || len > 47) return;
    char nm[48];
    memcpy(nm, (const void *)(uintptr_t)name, len);
    nm[len] = 0;
    if (g_log) LOG("[achievements] live: f%llu song %s in %s\n", (unsigned long long)renderer_present_count(), nm, level_name());
    if (!strcmp(nm, "BGM_ZELDA_NAME") || !strcmp(nm, "BGM_TOTAKEKE_SONG") || !strcmp(nm, "BGM_MARINE_NAME"))
        g_name_song = true;
    if (!strcmp(nm, "BGM_RICHARD_230") && !strcmp(level_name(), "RichardHouse")) raise_event(ACH_EV_COMPOSER, "the song in Richard's house");
}

// A cucco out of life calls its flock (hooks.c CUCCO_ATTACK_SITE)
void ach_events_cucco(void) { raise_event(ACH_EV_CUCCOS, "a cucco calls its flock"); }

// An actor's event request (hooks.c ACTOR_EVENT_SITE, through quick_pickup.c): the actor and its event's name
void ach_events_actor_event(uint64_t actor, const char *event, size_t len) {
    if (!heap_ptr(actor, 0x400)) return;
    const char *nm = (const char *)(uintptr_t)(actor + 0x18);
    if (g_log) LOG("[achievements] live: f%llu %.40s requests %.*s in %s %s\n", (unsigned long long)renderer_present_count(), nm, (int)len, event, level_name(), g_cell);
    // The Confusing Owl Statues: all nine overworld statues (FieldOwlStatue.bfevfl, one examine_<area> each) in one session
    static const char *const kOwls[] = {"examine_tarutaru", "examine_anaboko", "examine_ukuku", "examine_kouti", "examine_area05",
                                        "examine_yana", "examine_kao", "examine_sannmyaku", "examine_ride"};
    if (!strncmp(nm, "ObjFieldOwlStatue", 17) || !strncmp(nm, "ObjFieldOwlS", 12))
        for (int i = 0; i < 9; i++)
            if (strlen(kOwls[i]) == len && !memcmp(event, kOwls[i], len) && !(g_owls & 1u << i)) {
                g_owls |= 1u << i;
                if (g_log) LOG("[achievements] live: owl statue %d (%d of 9)\n", i, __builtin_popcount(g_owls));
                if (g_owls == 0x1ff) raise_event(ACH_EV_OWLS, "all nine owl statues");
            }
}

static bool g_fresh = true;  // (a load or reset: read everything again before anything counts)
RT_ON_RESET(ach_events_reset) { g_fresh = true; }

int game_in_play(void);
uint64_t input_buttons_now(void);
void ach_events_tick(Cpu *c, uint64_t frame) {
    update_cell(frame);
    extern void rando_ach_tick(void), nohit_tick(void);  // (randomizer achievements: rando_ach.c; Untouchable: nohit.c)
    rando_ach_tick();
    nohit_tick();
    kill_tick(c, frame);
    static int probe = -1;
    if (probe < 0) probe = getenv("LARECOMP_ACH_PROBE") != NULL, g_log = getenv("LARECOMP_ACH_LIVE_LOG") != NULL;
    if (probe) probe_tick(frame);
    if (!game_in_play()) { g_fresh = true; return; }
    if (atomic_exchange(&g_name_song, false)) raise_event(ACH_EV_NAME_SONG, "a secret name's song");
    uint64_t b = input_buttons_now();
    for (int i = 0; i < 4; i++)
        if (b & (1ull << i)) g_held_at[i] = frame;
    const char *lv = level_name();
    static int hp_was;
    int hp = (int16_t)(LD8(GA(LIVE_SAVE) + 0x5544) | LD8(GA(LIVE_SAVE) + 0x5545) << 8);
    if (g_fresh) {
        hp_was = hp, g_beetles_in = g_swamp_in = g_ghini.in = g_pols.in = false;
        g_fairies = 0, g_owls = 0, g_ghost_house = g_ghost_grave = false, g_ocarina_at = 0, g_dig_at = 0;
        for (size_t i = 0; i < sizeof kMsgSets / sizeof *kMsgSets; i++) kMsgSets[i].got = 0;
    }
    {  // (the Ocarina's button: X or Y, whichever holds item bit 12)
        const uint8_t *s = (const uint8_t *)(uintptr_t)GA(LIVE_SAVE);
        if ((s[0x5562] == 12 && g_held_at[2] == frame) || (s[0x5563] == 12 && g_held_at[3] == frame)) g_ocarina_at = frame;
    }
    beetles_tick(lv, frame);
    swamp_tick(lv, frame, hp, hp_was);
    bomb_arrows_tick(lv, frame, g_fresh);
    ghini_tick(lv, frame);
    pols_tick(lv, frame);
    session_tick(lv, frame, hp, hp_was);
    level_tick(lv, frame, g_fresh);
    dig_tick(lv, frame);
    nutty_tick();
    raccoon_tick(g_fresh);
    hp_was = hp, g_fresh = false;
}
