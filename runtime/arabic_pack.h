// The checks an Arabic language pack gets at boot, before the game reads any of it.
#pragma once
#include <stdbool.h>

// Checks the selected pack's font against its text. A pack the game can't show is logged and deselected, so the game
// starts in English. Returns whether the text needs the right-to-left layout hooks (rtl_layout.h): not if it's stored
// already shaped and reversed, as packs made for the console are.
bool arabic_pack_check(void);
