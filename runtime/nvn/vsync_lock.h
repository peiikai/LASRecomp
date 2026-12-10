// The vsync lock's arithmetic (runtime/hle/vi.c moves the game's 60 Hz timer with it, runtime/nvn/display.c feeds it):
// no clocks, threads or log here, so tools/test_vsync_lock.c runs it against model displays.
//
// An image is shown at the first refresh after its present deadline (metal.m: the vsync the frame was made in + 20 ms),
// so a deadline right at a refresh is the latch: a fraction of a ms either way shows the image one refresh later or
// not, and images alternate (a 120 Hz display: 25 / 8.3 ms on screen instead of 16.7). The lock moves the timer until
// the deadlines sit a set time before a refresh, and its period follows the display's.
// It assumes that moving the timer moves where the deadlines land. Where that doesn't hold, it lets go (vl_tick).
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define VL_PERIOD 16666667ull     // the game's vsync, ns
#define VL_STALE_NS 500000000ull  // no image for this long: what was on screen before says nothing of the phase now
#define VL_MIN_IMAGES 30          // images in a mean before the lock steers on it
#define VL_STEADY_LOCK 0.5        // how steady the phase is (VlPhase.agree) to lock ...
#define VL_STEADY_UNLOCK 0.3      // ... and to stay locked (apart, so a phase near one of them doesn't flap)
#define VL_UNSTEADY_NS 2000000000ull  // after the lock was dropped for an unsteady phase: no lock for this long
#define VL_HOLD_TICKS 30          // a report steers for as many ticks as it took to come, at most this many
#define VL_GUARD_TICKS 120        // steps with the period's correction at its limit before the lock lets go (2 s)
#define VL_RETRY_NS 300000000000ull  // and how long it stays off then (5 min; another refresh rate: at once)
#define VL_GUARD_DROPS 2          // that many times at one refresh rate: off until the rate changes

// ---- where the deadlines land on the display's refresh grid: the phase of shown - deadline within a refresh, as a
// circular mean (a deadline just before and one just after a refresh average to "at the refresh", as they should)
typedef struct {
    double c, s;          // the mean of the phase's unit vector
    double agree;         // how steady it is: the mean, over the last 16 images, of the cosine of each one's distance
                          // from the mean before it (1: each lands where the last ones did; 0: anywhere)
    uint64_t n;           // images in this mean
    uint64_t seq;         // images ever (never reset: a new one is a new report)
    uint64_t shown_ns;    // the latest image
    uint64_t refresh_ns;  // the display's refresh this mean is of
} VlPhase;

// An image with deadline deadline_ns was shown at shown_ns (shown_ns + refresh_ns > deadline_ns).
// The mean starts over on another refresh rate and after VL_STALE_NS without an image (a pause, a load, a hidden
// window, late presents - metal.m doesn't report those). An image weighs by the time since the one before, 1/16 per
// vsync, so the mean is of the last 16 vsyncs however few images they hold: by count, sparse reports made it seconds
// old. How steady the phase is goes by count instead: the length of a mean of a few images says little (four at
// random phases average 0.5).
static inline void vl_phase_add(VlPhase *p, uint64_t refresh_ns, uint64_t deadline_ns, uint64_t shown_ns) {
    if (refresh_ns != p->refresh_ns || shown_ns > p->shown_ns + VL_STALE_NS)
        p->refresh_ns = refresh_ns, p->n = 0, p->c = p->s = p->agree = 0;
    double r = (double)refresh_ns, d = fmod((double)((int64_t)shown_ns - (int64_t)deadline_ns), r);
    double a = 2 * M_PI * (d < 0 ? d + r : d) / r, ca = cos(a), sa = sin(a), len = sqrt(p->c * p->c + p->s * p->s);
    if (p->n && len > 0) p->agree += ((ca * p->c + sa * p->s) / len - p->agree) * (p->n <= 16 ? 1.0 / (double)p->n : 1.0 / 16);
    double k = p->n < 16 ? 1.0 / (double)(p->n + 1) : 1.0 / 16;
    if (p->n && shown_ns > p->shown_ns) {
        double kt = (double)(shown_ns - p->shown_ns) / (16.0 * VL_PERIOD);
        k = kt > 1 ? 1 : kt > k ? kt : k;
    }
    p->c += (ca - p->c) * k, p->s += (sa - p->s) * k;
    p->n++, p->seq++;
    if (shown_ns > p->shown_ns) p->shown_ns = shown_ns;
}

// What the timer reads of it
typedef struct {
    uint64_t seq, n, shown_ns, refresh_ns;
    int64_t phase_ns;  // the mean of shown - deadline within a refresh, 0 .. refresh_ns
    double steady;     // VlPhase.agree, 0 .. 1
} VlReport;

static inline VlReport vl_phase_report(const VlPhase *p) {
    double m = atan2(p->s, p->c) / (2 * M_PI) * (double)p->refresh_ns;
    VlReport r = {p->seq, p->n, p->shown_ns, p->refresh_ns, (int64_t)(m < 0 ? m + (double)p->refresh_ns : m),
                  p->agree > 0 ? p->agree : 0};
    return r;
}

// The displays the lock is for: 60, 120 and 240 Hz within 0.5% (59.94, 119.88). The period's correction reaches 1%, so
// it settles clear of its limit on all of them. Measured in game at 60 and 120 Hz; 240 Hz is let in on the same
// arithmetic and wasn't measured. A rate the game's 60 doesn't divide (90, 100, 144 Hz) has no steady
// phase to lock to, and 59 or 61 Hz modes (1.7% off) can't be followed.
static inline bool vl_refresh_ok(uint64_t refresh_ns) {
    if (!refresh_ns) return false;
    double per = (double)VL_PERIOD / (double)refresh_ns, whole = floor(per + 0.5);
    return (whole == 1 || whole == 2 || whole == 4) && fabs(per - whole) < 0.005 * whole;
}

// A backend's place for the deadline, at most half a refresh: past it, it is nearer the refresh before (2 ms before a
// 240 Hz refresh is fine; before a 480 Hz one it would be 0.08 ms after the one before it).
static inline int64_t vl_place(int64_t at_ns, uint64_t refresh_ns) {
    return at_ns < 0 || (uint64_t)at_ns > refresh_ns / 2 ? (int64_t)(refresh_ns / 2) : at_ns;
}

// ---- the timer's side
typedef enum {
    VL_WHY_NONE,
    VL_WHY_REPORTS,   // no reports for VL_STALE_NS, or too few since they started again
    VL_WHY_UNSTEADY,  // the deadlines land all over the refresh
    VL_WHY_REFRESH,   // not a 60 / 120 / 240 Hz display
    VL_WHY_GUARD,     // the error doesn't follow the timer (below)
} VlWhy;
typedef enum { VL_EV_NONE, VL_EV_LOCKED, VL_EV_UNLOCKED } VlEvent;

typedef struct {
    bool locked;
    VlWhy why;            // (unlocked) why
    double corr, frac;    // the period's correction, ns; the period's fraction of a ns, carried
    double err;           // the latest report's error, ns
    uint64_t seq;         // the latest report seen
    unsigned since, run;  // ticks since it came; ticks it still steers for
    unsigned at_limit;    // steps in a row with corr at its limit
    uint64_t off_until;   // the guard: no lock before this (UINT64_MAX: not at this refresh rate again)
    unsigned guard_drops; // times the guard let go at this refresh rate
    unsigned held;        // ticks locked since the lock was taken, up to a retry's worth
    uint64_t unsteady_until;  // dropped for an unsteady phase: no lock before this
    uint64_t refresh_ns;  // the refresh rate off_until is for
} VlLock;

static inline uint64_t vl_period_ns(const VlLock *l) { return (uint64_t)((double)VL_PERIOD + l->corr); }

// One tick of the timer at now_ns: the time to the next tick. r: display.c's latest report (seq 0: none yet); at_ns:
// where the deadline should sit, this long before the refresh that shows it (negative: half a refresh); *ev: the lock
// was taken or dropped at this tick.
//
// Locked, each tick a report steers is one step of the loop: 1/64 of the error onto the next tick (at most 0.25 ms)
// and 1/4096 onto the period's correction (at most 1%). A report steers for as many ticks as it took to come (one
// when every frame is reported, more when most presents are late or in the 30 fps mode), then nothing is stepped until
// the next: the timer never runs on a mean that has stopped moving.
//
// A lock dropped for an unsteady phase isn't taken again for VL_UNSTEADY_NS (another refresh rate: at once). After a
// switch from 60 to 120 Hz, until the new rate is known here, images land on two refreshes in turn and the steadiness
// swings across both limits: the lock went on and off four times in 2 s (ReAwakening, M3 Max, 2026-12-10).
//
// The guard: on a display that shows an image at its deadline whatever the timer does (adaptive sync), the error is
// constant, the correction runs to its limit and the game would run 1% fast or slow from then on. A lock that works
// never keeps the correction at its limit (tools/test_vsync_lock.c), so after VL_GUARD_TICKS steps there the lock is
// dropped and stays off for VL_RETRY_NS, or until the refresh rate changes. Each try runs the timer off its speed for
// a few seconds, so after VL_GUARD_DROPS of them at one refresh rate the lock stays off until the rate changes (a lock
// that then held for VL_RETRY_NS counts from none again).
// The correction is zero whenever the lock isn't held.
static inline uint64_t vl_tick(VlLock *l, const VlReport *r, uint64_t now_ns, int64_t at_ns, VlEvent *ev) {
    VlWhy why = VL_WHY_NONE;
    *ev = VL_EV_NONE;
    if (r->seq && r->refresh_ns != l->refresh_ns) l->refresh_ns = r->refresh_ns, l->off_until = l->unsteady_until = 0, l->guard_drops = 0;
    if (!r->seq || (int64_t)(now_ns - r->shown_ns) > (int64_t)VL_STALE_NS || r->n < VL_MIN_IMAGES) why = VL_WHY_REPORTS;
    else if (!vl_refresh_ok(r->refresh_ns)) why = VL_WHY_REFRESH;
    else if (now_ns < l->off_until) why = VL_WHY_GUARD;
    else if (r->steady < (l->locked ? VL_STEADY_UNLOCK : VL_STEADY_LOCK) || now_ns < l->unsteady_until) why = VL_WHY_UNSTEADY;
    int64_t adj = 0;
    if (!why) {
        const double lim = (double)VL_PERIOD / 100, rr = (double)r->refresh_ns;
        if (r->seq != l->seq) {
            double want = at_ns >= 0 ? fmod((double)at_ns, rr) : rr / 2, e = (double)r->phase_ns - want;
            if (e > rr / 2) e -= rr;
            if (e < -rr / 2) e += rr;
            l->seq = r->seq, l->err = e;
            l->run = !l->locked || l->since < 1 ? 1 : l->since > VL_HOLD_TICKS ? VL_HOLD_TICKS : l->since;
            l->since = 0;
        }
        l->since++;
        if (l->run) {
            l->run--;
            l->corr += l->err / 4096;
            l->corr = l->corr > lim ? lim : l->corr < -lim ? -lim : l->corr;
            l->at_limit = l->corr >= lim || l->corr <= -lim ? l->at_limit + 1 : 0;
            if (l->at_limit >= VL_GUARD_TICKS)
                why = VL_WHY_GUARD, l->off_until = ++l->guard_drops >= VL_GUARD_DROPS ? UINT64_MAX : now_ns + VL_RETRY_NS;
            else adj = (int64_t)(l->err / 64), adj = adj > 250000 ? 250000 : adj < -250000 ? -250000 : adj;
        }
    }
    if (why) {
        if (l->locked) {
            l->locked = false, l->why = why, *ev = VL_EV_UNLOCKED;
            if (why == VL_WHY_UNSTEADY) l->unsteady_until = now_ns + VL_UNSTEADY_NS;
        }
        l->corr = l->frac = 0, l->at_limit = l->since = l->run = l->held = 0;
        return VL_PERIOD;
    }
    if (!l->locked) l->locked = true, l->why = VL_WHY_NONE, *ev = VL_EV_LOCKED;
    if (l->held < VL_RETRY_NS / VL_PERIOD && ++l->held == VL_RETRY_NS / VL_PERIOD) l->guard_drops = 0;
    l->frac += (double)VL_PERIOD + l->corr;
    uint64_t step = (uint64_t)l->frac;
    l->frac -= (double)step;
    return (uint64_t)((int64_t)step + adj);
}
