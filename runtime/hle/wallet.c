// Wallet (seed setting "shuffle-wallet"; the generator's side: runtime/rando/solve/prepare.cpp wallet_patch_logic and
// apply/ours_items_texts.cpp wallet_apply): Link can't collect or carry rupees until he finds the wallet. The wallet
// item reaches AddItem (keysanity.c rt_add_item) with index WALLET_INDEX: it sets the found flag WALLET_FLAG (its
// Items.gsheet gettingFlag too) and adds nothing. While the flag is clear, rupee items add nothing, and the count is
// kept at 0 for any other way in (the raft shop pays out with Link.AddRupee); the Infinite rupees cheat wins.
#include "../game_addresses.h"
#include <stdio.h>
#include <string.h>

#include "../hle.h"
#include "../rando.h"
#include "../rando/seed.h"
#include "../settings.h"

enum { WALLET_INDEX = 93, WALLET_FLAG = 450 };  // (solve::WALLET_INDEX; unused0450 = GlobalFlags index 450)
enum { IT_RUPEE_FIRST = 101, IT_RUPEE_LAST = 108 };  // Items.gsheet Rupee1 .. Rupee300
#define RUPEES (GA(LIVE_SAVE) + 0x5540)

bool flags_ext_get(int idx);  // flags_ext.c
void flags_put(int idx, bool on);

static int g_wallet = -1;  // the running seed has it (read again after an in-place reboot)
RT_ON_RESET(wallet_reset) { g_wallet = -1; }

static bool wallet_seed(void) {
    if (g_wallet < 0) g_wallet = rando_seed_dir() && rando_setting("shuffle-wallet");
    return g_wallet;
}

// the wallet found (hint_sheet.c, tracker_overlay.mm); false in a seed without it
bool wallet_found(void) { return wallet_seed() && flags_ext_get(WALLET_FLAG); }

// the rupee count hidden (hud_corners.c): a wallet seed, the wallet not found yet, and no Infinite rupees cheat
bool wallet_hides_rupees(void) { return wallet_seed() && !flags_ext_get(WALLET_FLAG) && !g_settings.cheat_rupees; }

// rt_add_item (keysanity.c): x0 item, x2 index. Returns 1 when handled (nothing is added)
int rt_wallet_add_item(int item, int index) {
    if (!wallet_seed()) return 0;
    if (index == WALLET_INDEX) {
        flags_put(WALLET_FLAG, true);
        LOG("[wallet] found\n");
        return 1;
    }
    if (item >= IT_RUPEE_FIRST && item <= IT_RUPEE_LAST && !flags_ext_get(WALLET_FLAG)) {
        LOG("[wallet] rupee item %d: no wallet yet\n", item);
        return 1;
    }
    return 0;
}

void wallet_tick(void) {
    static uint32_t last;  // (the log shows each change of the count)
    if (!wallet_seed()) return;
    uint32_t r = LD32(RUPEES);
    if (r && !flags_ext_get(WALLET_FLAG) && !g_settings.cheat_rupees) {
        LOG("[wallet] %u rupees without the wallet: 0\n", r);
        ST32(RUPEES, 0);
        r = 0;
    }
    if (r != last) LOG("[wallet] rupees %u -> %u\n", last, r), last = r;
}
