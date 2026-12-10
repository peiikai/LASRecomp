// What the display showed: each game frame's image shown, dropped or held (display.c). Shared by Metal and Vulkan.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// (game thread) frame is about to be presented: notes the emulated vsync it was made in and the time
void disp_game_present(uint64_t frame);
// (any thread) when the emulated vsync frame was made in was signalled (0: not known)
uint64_t disp_vsync_ns(uint64_t frame);
// (the presenting thread) frame's present call: the earliest time the display may show it (Metal's present deadline;
// Vulkan: the call itself)
void disp_present_call(uint64_t frame, uint64_t deadline_ns);
// (backends, now and then) the refresh rate of the display the window is on (SDL)
void disp_set_refresh_hz(double hz);
// (backends) where the vsync lock puts the deadline: this long before the refresh that shows it (default half a refresh)
void disp_set_lock_at(int64_t ns);
// (runtime/hle/vi.c) how far the presents' deadlines sit from where the lock wants them, ns: positive - the timer
// should tick later. False: not known (no steady reports lately)
bool disp_phase_error(int64_t *err_ns);
// (any thread) frame's image reached the screen at shown_ns (plat_now_ns's clock), or never did (shown_ns 0)
void disp_shown(uint64_t frame, uint64_t shown_ns);
// (any thread) Vulkan's present wait: when frame's present completed (ok false: unknown). Two completions within a
// few ms of each other: the first was replaced before it was shown (mailbox), so it counts as dropped
void disp_present_done(uint64_t frame, uint64_t t, bool ok);
