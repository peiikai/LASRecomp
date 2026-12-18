// macOS: the Sparkle updater (runtime/ui/sparkle.mm). Elsewhere these do nothing.
#pragma once
#include "../platform.h"

// Loads Sparkle (when the app has it) and starts it; check_now: the one background check of this launch. false: none.
bool sparkle_start(bool check_now);
bool sparkle_available(void);
// The update dialog's Update: Sparkle checks now and shows its own window
void sparkle_check_now(void);
// While hold is on (a data-folder move: runtime/ui/launcher.mm), Sparkle's "Install and Relaunch" waits: quitting
// would cut the move off. Turning it off lets a waiting one go on; true: one went on (Sparkle quits the app now).
bool sparkle_hold_relaunch(bool hold);
