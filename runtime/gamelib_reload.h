// The loaded game code library (runtime/gamelib.h) when the game files change after a game was played: the start screen
// after Quit > Return to Launcher. Its own header: gamelib.h is part of the library's id, and a change there makes
// every player's setup compile the game code again.
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
// Lets go of the loaded library before the game files are deleted, moved or set up again (no game is running then).
// Windows can't delete or replace a loaded DLL. Nothing loaded: does nothing.
void gamelib_unload(void);
// True when the game can't boot in this process any more: the library was unloaded, or the loaded one is for another
// game version than game_dir's. Hooks and symbol addresses of the first boot stay for the process, so loading the new
// library here isn't enough: PLAY restarts the app.
bool gamelib_needs_restart(const char *game_dir);
void dispatch_clear(void);  // runtime/dispatch.c: forgets the library's function tables
#ifdef __cplusplus
}
#endif
