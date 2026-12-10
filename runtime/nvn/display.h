// What the display showed: each game frame's image shown, dropped or held (display.c). Shared by Metal and Vulkan.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "vsync_lock.h"

// (game thread) frame is about to be presented: notes the emulated vsync it was made in and the time
void disp_game_present(uint64_t frame);
// (any thread) when the emulated vsync frame was made in was signalled (0: not known)
uint64_t disp_vsync_ns(uint64_t frame);
// (the presenting thread, Metal) frame's present call: the earliest time the display may show it when that came from
// the frame's vsync, else 0 - the vsync lock steers on it (the Vulkan backend doesn't call this)
void disp_present_call(uint64_t frame, uint64_t deadline_ns);
// (the main thread, now and then) the refresh rate of the display the window is on (SDL). Taken at once the first
// time, after that when two calls in a row gave the new rate
void disp_set_refresh_hz(double hz);
// (backends) where the vsync lock puts the deadline: this long before the refresh that shows it (default half a refresh)
void disp_set_lock_at(int64_t ns);
int64_t disp_lock_at(void);
// (runtime/hle/vi.c, its timer thread: no lock taken) where the presents' deadlines land on the display's refresh,
// for vl_tick. False: being written right now - keep the last one
bool disp_phase_report(VlReport *r);
// (any thread) frame's image reached the screen at shown_ns (plat_now_ns's clock), or never did (shown_ns 0)
void disp_shown(uint64_t frame, uint64_t shown_ns);
// (Vulkan's present wait thread) frame's present completed. DISP_PW_TIMED: at t. Two of those within a few ms of each
// other: the first was replaced before it was shown (mailbox), so it counts as dropped. DISP_PW_UNTIMED: at a time
// nobody saw (it came out of a stall; vulkan/present_time.h): counted as shown and as untimed, in no spacing.
// DISP_PW_LOST: not known to have completed at all: not counted
enum { DISP_PW_LOST, DISP_PW_TIMED, DISP_PW_UNTIMED };
void disp_present_done(uint64_t frame, uint64_t t, int what);
