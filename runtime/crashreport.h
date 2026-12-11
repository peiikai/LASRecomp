// Opt-in crash reports (runtime/crashreport.cpp): sentry-native with its crashpad backend. Only builds made with
// CRASH_REPORTS=1 and a SENTRY_DSN (the release and nightly CI builds) have it; elsewhere every call is a no-op and
// crashreport_available() is false. Nothing is sent until the player says yes (settings.crash_reports = 1).
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// First thing in main(): the environment's strings copied to the heap and the originals cleared - macOS and Linux keep
// them at the top of the main thread's stack, which a crash report's minidump holds whole. main()'s arguments: envp
// (NULL where SDL calls main), apple (macOS's fourth; NULL elsewhere).
void crashreport_move_env(int argc, char **argv, char **envp, char **apple);
// Started in main() once the data folder and settings are known (not for --prepare / --list-settings / --build-ios).
// Before the game's own crash handlers are installed, so ours run first and hand the crash on (runtime/platform/*).
void crashreport_init(void);
void crashreport_shutdown(void);
// Built in (a DSN, crashpad_handler beside the program): the consent window and the Settings row are shown only then.
// sentry-native / crashpad themselves start only with the player's yes - at startup, or the moment they pick it.
bool crashreport_available(void);
// crashpad runs and the player's yes stands: the crash handlers (runtime/platform/*) hand the crash on to it only
// then. Otherwise they end the process as they always did, abort().
bool crashreport_active(void);
// A guest thread starts (runtime/dispatch.c crash_handler_install)
void crashreport_game_started(void);
// The one-time question: available, the player hasn't answered (crash_reports = -1), and not a test run
// (LARECOMP_NO_LAUNCHER, LARECOMP_INPUT), which must never wait on a window. RecompLauncher starts are asked too; its
// headless --prepare never starts crash reports at all.
bool crashreport_should_ask(void);
// The player's answer (consent window, Settings row): saved in larecomp.ini. Yes starts crash reports now; no stops
// sending (crashpad, if it ran, stays until the game quits and doesn't start again).
void crashreport_set(bool on);
// From the crash handler, before the crash is handed to crashpad: the report's copy of lasrecomp.log, with the home
// folder written as ~. Only plain file calls (no malloc), so it also works after heap corruption.
void crashreport_on_crash(void);

#ifdef __cplusplus
}
#endif
