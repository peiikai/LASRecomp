// What the display showed: each game frame's image shown, dropped or held (display.c). Shared by Metal and Vulkan.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "vsync_lock.h"

// (game thread) frame is about to be presented: notes the emulated vsync it was made in and the time
void disp_game_present(uint64_t frame);
// (any thread) when the emulated vsync frame was made in was signalled (0: not known)
uint64_t disp_vsync_ns(uint64_t frame);
// (the presenting thread, Metal) frame's present call: its emulated vsync + 20 ms, whatever deadline it is presented
// with and however late the call is (0: the vsync isn't known). The vsync lock steers on where the image is shown
// against it (the Vulkan backend doesn't call this)
void disp_present_call(uint64_t frame, uint64_t vsync_deadline_ns);
// (any thread, Metal) when the GPU finished frame's image (for LARECOMP_LOG_SHOWN's lines)
void disp_gpu_done(uint64_t frame, uint64_t gpu_end_ns);
// (the main thread, now and then) the refresh rate of the display the window is on (SDL). Taken at once the first
// time, after that when two calls in a row gave the new rate
void disp_set_refresh_hz(double hz);
// (the main thread, with it) whether that display shows images at a fixed refresh rate: 1 yes, 0 no (adaptive sync,
// ProMotion). Not called while there is no answer (no screen). Until a backend says 1 the vsync lock stays off: what it steers on means nothing on a
// display that shows an image when it comes. "No" counts at once, "yes" after two calls in a row (the first: at once)
void disp_set_fixed_rate(int fixed);
bool disp_fixed_rate(void);
// (backends) where the vsync lock puts the deadline: this long before the refresh that shows it (default half a refresh)
void disp_set_lock_at(int64_t ns);
int64_t disp_lock_at(void);
// (runtime/hle/vi.c, its timer thread: no lock taken) where the presents' deadlines land on the display's refresh,
// for vl_tick. False: being written right now - keep the last one
bool disp_phase_report(VlReport *r);
// (any thread) frame's image reached the screen at shown_ns (plat_now_ns's clock), or never did (shown_ns 0)
void disp_shown(uint64_t frame, uint64_t shown_ns);
// (any thread) Vulkan's present wait: when frame's present completed (ok false: unknown). Two completions within a
// few ms of each other: the first was replaced before it was shown (mailbox), so it counts as dropped
void disp_present_done(uint64_t frame, uint64_t t, bool ok);
