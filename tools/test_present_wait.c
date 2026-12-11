// Which present-wait completions' times count (runtime/nvn/vulkan/present_time.h): no Vulkan, no window.
// Build + run: clang -std=gnu11 -O1 tools/test_present_wait.c -o build/test-present-wait && build/test-present-wait
// Each case is what present_wait.c's thread sees from vkWaitForPresentKHR in one situation, in its own clock.
#include <stdio.h>

#include "../runtime/nvn/display.h"
#include "../runtime/nvn/vulkan/present_time.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define US 1000ull
#define MS 1000000ull

int main(void) {
    {   // a steady 60 fps: every wait blocks until its image is shown
        PwClock c = {0};
        uint64_t t = 1000 * MS;
        for (int i = 0; i < 600; i++, t += 16667 * US) {
            pw_begin(&c, t);
            CHECK(pw_waited(&c, t + 50 * US, t + 7 * MS, true), "steady frame %d untimed", i);
        }
    }
    {   // mailbox: an image replaced in the queue completes together with the one that replaced it: the second wait
        // returns at once, right after a timed one - both are timed
        PwClock c = {0};
        pw_begin(&c, 100 * MS);
        CHECK(pw_waited(&c, 100 * MS + 50 * US, 108 * MS, true), "replaced image untimed");
        pw_begin(&c, 103 * MS);  // (its present was made while the thread waited for the first)
        CHECK(pw_waited(&c, 108 * MS + 60 * US, 108 * MS + 70 * US, true), "replacing image untimed");
        // ... also with a log line written between the two
        pw_begin(&c, 120 * MS);
        CHECK(pw_waited(&c, 120 * MS + 50 * US, 125 * MS, true), "replaced image untimed");
        pw_begin(&c, 122 * MS);
        CHECK(pw_waited(&c, 127 * MS, 127 * MS + 10 * US, true), "replacing image untimed after a log line");
    }
    {   // the whole machine stands still for 110 ms inside a wait: that image's time is not known; the next is fine
        PwClock c = {0};
        pw_begin(&c, 200 * MS);
        CHECK(!pw_waited(&c, 200 * MS + 50 * US, 312 * MS, true), "image out of a 110 ms freeze was timed");
        pw_begin(&c, 313 * MS);
        CHECK(pw_waited(&c, 313 * MS + 50 * US, 320 * MS, true), "image after the freeze untimed");
    }
    {   // only this thread is held up for 100 ms while the game goes on: the ids that piled up come back at once, at
        // times nobody saw - none is timed (before: all but the last counted as dropped)
        PwClock c = {0};
        pw_begin(&c, 400 * MS);
        CHECK(!pw_waited(&c, 400 * MS + 50 * US, 505 * MS, true), "image out of a stall was timed");
        for (int i = 1; i <= 5; i++) {
            pw_begin(&c, 400 * MS + (uint64_t)i * 16667 * US);
            uint64_t t0 = 505 * MS + (uint64_t)i * 40 * US;
            CHECK(!pw_waited(&c, t0, t0 + 10 * US, true), "piled-up image %d was timed", i);
        }
        pw_begin(&c, 506 * MS);
        CHECK(pw_waited(&c, 506 * MS + 50 * US, 512 * MS, true), "image after the stall untimed");
    }
    {   // held up before the wait began (not inside one): the id is complete when asked for, since when is not known
        PwClock c = {0};
        pw_begin(&c, 600 * MS);
        CHECK(!pw_waited(&c, 640 * MS, 640 * MS + 10 * US, true), "image seen 40 ms late was timed");
    }
    {   // held up before the wait began, but the id wasn't complete yet: the wait blocks, and its end is the time
        PwClock c = {0};
        pw_begin(&c, 600 * MS);
        CHECK(pw_waited(&c, 640 * MS, 646 * MS, true), "image that blocked a late wait untimed");
    }
    {   // nothing known yet (no present time, no wait before): complete at once is at no known time
        PwClock c = {0};
        CHECK(!pw_waited(&c, 1 * MS, 1 * MS + 10 * US, true), "image with nothing known before it was timed");
    }
    {   // a wait times out, the next one returns at once: it completed between the two - timed
        PwClock c = {0};
        pw_begin(&c, 700 * MS);
        CHECK(!pw_waited(&c, 700 * MS + 50 * US, 705 * MS + 80 * US, false), "a timeout is no completion");
        CHECK(pw_waited(&c, 705 * MS + 90 * US, 705 * MS + 100 * US, true), "image right after a timeout untimed");
    }
    {   // a coarse timer: 5 ms timeouts that take 15.6 ms are no stall
        PwClock c = {0};
        pw_begin(&c, 800 * MS);
        CHECK(!pw_waited(&c, 800 * MS, 815600 * US, false), "a timeout is no completion");
        CHECK(pw_waited(&c, 815610 * US, 815620 * US, true), "image right after a coarse timeout untimed");
        pw_begin(&c, 820 * MS);
        CHECK(pw_waited(&c, 820 * MS + 50 * US, 835 * MS, true), "image 15 ms into a wait untimed");
    }
    {   // a timeout that overran (a stall), then complete at once: not timed
        PwClock c = {0};
        pw_begin(&c, 900 * MS);
        CHECK(!pw_waited(&c, 900 * MS, 990 * MS, false), "a timeout is no completion");
        CHECK(!pw_waited(&c, 990 * MS + 10 * US, 990 * MS + 20 * US, true), "image out of a stalled timeout was timed");
    }
    {   // immediate mode: complete as soon as presented, the thread asked right away - timed
        PwClock c = {0};
        pw_begin(&c, 1000 * MS);
        CHECK(pw_waited(&c, 1000 * MS + 80 * US, 1000 * MS + 90 * US, true), "immediate image untimed");
    }
    {   // FIFO at 60 Hz on NVIDIA / Windows, the queue full (measured 2026-12-10): the driver keeps each call until the
        // image is shown, about one refresh, whatever the 5 ms timeout - 15.9 to 17.4 ms here. Nothing is wrong and
        // every image is timed (a limit of one refresh made a quarter of them untimed)
        PwClock c = {0};
        uint64_t t = 1100 * MS;
        for (int i = 0; i < 600; i++) {
            uint64_t dur = 15900 * US + (uint64_t)((i * 7919) % 1500) * US;
            pw_begin(&c, t);
            CHECK(pw_waited(&c, t + 50 * US, t + 50 * US + dur, true), "FIFO frame %d (wait %llu us) untimed", i,
                  (unsigned long long)(dur / US));
            t += 16667 * US;
        }
        // ... the same at 30 fps in FIFO: 23 ms waits are timed too
        pw_begin(&c, t);
        CHECK(pw_waited(&c, t, t + 23 * MS, true), "23 ms wait untimed");
    }
    {   // the limit itself: a wait of PW_STALL_NS is timed, one longer is not
        PwClock c = {0};
        pw_begin(&c, 2000 * MS);
        CHECK(pw_waited(&c, 2000 * MS, 2000 * MS + PW_STALL_NS, true), "a wait of the limit untimed");
        pw_begin(&c, 2100 * MS);
        CHECK(!pw_waited(&c, 2100 * MS, 2100 * MS + PW_STALL_NS + 1, true), "a wait past the limit was timed");
        pw_begin(&c, 2150 * MS);  // (in ms: over any refresh the game runs at, under a stall worth the name)
        CHECK(!pw_waited(&c, 2150 * MS, 2180 * MS, true), "a 30 ms wait was timed");
        // ... and a real late image (a slow frame on the GPU): timeouts one by one, the last wait short - timed
        pw_begin(&c, 2200 * MS);
        uint64_t t = 2200 * MS;
        for (int i = 0; i < 12; i++, t += 5100 * US) CHECK(!pw_waited(&c, t, t + 5 * MS + 80 * US, false), "timeout");
        CHECK(pw_waited(&c, t, t + 2 * MS, true), "image 63 ms late on the GPU untimed");
    }
    {   // display.c's spacing (display.h disp_gap). Nothing in between (Metal, and Vulkan's usual case): as it always was
        const uint64_t P = 16666667;
        DispGap g = disp_gap(P, 1, P, 0);
        CHECK(!g.held && !g.early && !g.late && g.sample_ns == P, "an on-time image");
        g = disp_gap(2 * P, 1, P, 0);
        CHECK(g.held == 1 && !g.early && !g.late && g.sample_ns == 2 * P, "an image held one refresh");
        g = disp_gap(2 * P, 2, P, 0);
        CHECK(!g.held && !g.early && g.late && g.sample_ns == 2 * P, "a late game frame");
        g = disp_gap(9 * MS, 1, P, 0);
        CHECK(!g.held && !g.early && g.sample_ns == 9 * MS, "25 ms / 8 ms pairs on a 120 Hz panel: the short one");
        g = disp_gap(8 * MS, 2, P, 0);
        CHECK(!g.held && g.early, "an early image");
        // one untimed image in between, nothing wrong: not late, not held, an ordinary spacing in the samples
        g = disp_gap(2 * P, 2, P, 1);
        CHECK(!g.held && !g.early && !g.late, "across an untimed image: held %llu late %d", (unsigned long long)g.held, g.late);
        CHECK(g.sample_ns > 16 * MS && g.sample_ns < 17 * MS, "across an untimed image: sample %llu", (unsigned long long)g.sample_ns);
        // a hitch around an untimed image (the screen stood still 100 ms, the game lost no vsync): held in full and
        // in the samples - the log is there to show it
        g = disp_gap(100 * MS, 2, P, 1);
        CHECK(g.held == 4 && !g.late, "hitch across an untimed image: held %llu late %d", (unsigned long long)g.held, g.late);
        CHECK(g.sample_ns > 83 * MS && g.sample_ns < 84 * MS, "hitch across an untimed image: sample %llu", (unsigned long long)g.sample_ns);
        // ... and the game skipped vsyncs too (a room load, 5 vsyncs for one frame): late
        g = disp_gap(100 * MS, 6, P, 1);
        CHECK(!g.held && g.late, "slow game frame across an untimed image: held %llu late %d", (unsigned long long)g.held, g.late);
    }
    printf(fails ? "%d FAILED\n" : "present wait times: ok\n", fails);
    return fails != 0;
}
