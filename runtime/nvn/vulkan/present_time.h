// Whether the time a present wait returned at is the time its image reached the screen (present_wait.c).
// vkWaitForPresentKHR only says "this id is complete": the time is the caller's clock when the call returned. That is
// the completion's time only when the thread was inside the call as the id completed, and woke up then. It is not when
//   - the call came back at once: the id was complete before it was asked for, at a time nobody saw (the thread was
//     behind, or was held up before it asked). Unless the thread knew a moment ago that it wasn't complete yet: the id
//     before it completed just now (mailbox: an image replaced in the queue completes together with the one that
//     replaced it), a wait for it just timed out, or its present call was only just made;
//   - the call took far longer than its timeout: the thread, the process or the whole machine stood still meanwhile,
//     and the id completed somewhere in that time.
// Such completions are "untimed": the image counts as shown, at a time not known, and display.c measures the images
// around it across it (display.h disp_gap), so a real hitch there still shows. Before this, every id that came out of
// a stall together was taken for a replaced image (dropped), and the stall for its time on screen.
// "Far longer than its timeout" is one refresh of the display (pw_stall_ns). A wait ends within its timeout, so one
// that took a refresh or more woke up late by most of it - under load, at this thread's normal priority, that
// happens. And that is the case that would count a shown image as dropped: the image completed at one refresh, the
// thread woke after the next, when the image after it was complete too - two completions "together". A real late
// image is no such case: the waits before it time out one by one, and the last one is short.
// A wake-up late by less than that can't be told from a late image and still counts as the image's time.
// No Vulkan, no clock: tools/test_present_wait.c runs it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PW_WAIT_NS 5000000ull    // one wait's timeout
#define PW_STALL_NS 25000000ull  // a wait that took this long overran its timeout, whatever the display (the most)
#define PW_STALL_MIN_NS (PW_WAIT_NS + 3000000ull)  // (the least: a timeout itself comes back a little late)
#define PW_BLOCK_NS 300000ull    // a wait shorter than this didn't block
#define PW_NEAR_NS 3000000ull    // "a moment ago" (the thread's own bookkeeping and a log line fit in it)

typedef struct {
    uint64_t low;    // the id waited for didn't complete before this (0: not known)
    uint64_t stall;  // a wait this long overran (pw_stall_ns; 0: PW_STALL_NS)
} PwClock;

// The display refreshes every refresh_ns: a wait that long was a refresh late. Not under PW_STALL_MIN_NS (displays
// over 125 Hz: a wake-up a whole refresh late can pass there) and not over PW_STALL_NS.
static inline uint64_t pw_stall_ns(uint64_t refresh_ns) {
    return refresh_ns < PW_STALL_MIN_NS ? PW_STALL_MIN_NS : refresh_ns > PW_STALL_NS ? PW_STALL_NS : refresh_ns;
}

// The next id's wait begins; its present call returned at ready_ns.
static inline void pw_begin(PwClock *c, uint64_t ready_ns) {
    if (ready_ns > c->low) c->low = ready_ns;
}

// One wait for the id, from t0 to t; done: it is complete (else the wait timed out).
// True: t is when it completed. False with done: complete, at a time not known (untimed).
static inline bool pw_waited(PwClock *c, uint64_t t0, uint64_t t, bool done) {
    uint64_t dur = t - t0;
    bool stalled = dur >= (c->stall ? c->stall : PW_STALL_NS);
    if (!done) {
        uint64_t l = stalled ? t0 : t;  // (not complete when the wait gave up: at t, or somewhere after t0)
        if (l > c->low) c->low = l;
        return false;
    }
    bool timed = !stalled && (dur >= PW_BLOCK_NS || (c->low && t0 < c->low + PW_NEAR_NS));
    if (timed) c->low = t;
    return timed;
}
