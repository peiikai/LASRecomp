// Discord Rich Presence (runtime/discord.c): "Playing ReAwakening" on the player's Discord profile, through the
// Discord app's local IPC socket on a thread of its own. Interface > Enable Discord Rich Presence (on by default).
// macOS, Windows and Linux; compiled out on Android and iOS.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { DISCORD_START_SCREEN = 0, DISCORD_VANILLA = 1, DISCORD_RANDO = 2 };

// The setting may have changed (or the app just started): starts the client if it should run, wakes it. Off clears
// the presence right away. Any thread.
void discord_poke(void);
// What the player is doing: DISCORD_* (the start screen, or the game with or without a randomizer seed). Any thread.
void discord_set_scene(int scene);

#ifdef __cplusplus
}
#endif
