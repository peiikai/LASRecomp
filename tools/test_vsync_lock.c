// The vsync lock (runtime/nvn/vsync_lock.h) against model displays: no game, no window.
// Build + run: clang -std=gnu11 -O1 tools/test_vsync_lock.c -lm -o build/test-vsync-lock && build/test-vsync-lock
// (-v: one line per case)
//
// The model: the timer ticks; a frame made at a tick has its present deadline 20 ms later (as metal.m) and is shown
// at the display's first refresh at or after it, or, presented late, up to 50 ms after that; the lock hears of it once
// it was shown. An adaptive-sync display shows it at the deadline (or when it came, late) instead. Only one frame in
// `every` is reported (the game's 30 fps mode, dropped images). It is a model: what a real display did is in the pull
// requests' test notes.
#include <stdio.h>
#include <string.h>

#include "../runtime/nvn/vsync_lock.h"

static int fails;
static bool verbose;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define AT -1  // no backend's place for the deadline: half a refresh before the refresh (metal.m's 4 ms: places[] below)
#define MS 1000000.0
#define SEC 1000000000ull

static uint32_t rng = 1;
static double jitter(double ns) {  // (-ns .. ns)
    rng = rng * 1664525u + 1013904223u;
    return ((double)(rng >> 8) / 8388608.0 - 1.0) * ns;
}

typedef struct {
    double hz;            // the display's real refresh rate
    double phase;         // where its refreshes start against the timer, 0..1 of a refresh
    int every;            // one frame in this many is reported
    bool adaptive;        // shown at the deadline, whatever the refresh
    bool scatter;         // shown at a random point of the refresh (no steady phase)
    double secs;
    double stop_at, stop_for;  // no frames at all for this long (a pause, a load)
    double stop_every;         // ... and again every so often (0: once)
    double hz2, hz2_at;        // another refresh rate from here on
    int64_t place;             // a backend's place for the deadline, ns before the refresh (0: AT, half a refresh)
    double adaptive_ms;        // (adaptive) shown this long after the deadline (0: 0.3 ms)
    double late;               // this share of the frames is presented late: shown up to 50 ms after its refresh
} Case;

typedef struct {
    int locks, unlocks, guards;
    VlWhy last_why;
    double first_lock, last_lock, first_guard, last_unlock;  // s (-1: never)
    double max_corr;           // the largest |correction| while locked, ns
    unsigned max_at_limit, max_off;
    double locked_secs;
    double place_min, place_max;  // the deadlines of the last 5 s: how far before the next refresh, less the place, ms
    double off_secs;           // time the timer's step was more than 0.2% off the game's
    int held;                  // frames on screen a refresh too long in the last 5 s
    int stepped_stale;         // steps taken on a report older than VL_STALE_NS
    double period_unlocked_max;  // the largest |period - VL_PERIOD| seen while not locked, ns
    bool locked_end;
    double corr_end;
} Out;

#define QN 64
static Out run(Case c) {
    Out o = {.first_lock = -1, .last_lock = -1, .first_guard = -1, .last_unlock = -1, .place_min = 1e9, .place_max = -1e9};
    VlPhase ph = {0};
    VlLock lk = {0};
    struct { uint64_t shown, deadline, refresh; } q[QN];
    int qh = 0, qt = 0;
    double hz = c.hz, r = 1e9 / hz, told = r;
    double grid0 = c.phase * r;  // (a refresh happens at grid0 + k * r)
    uint64_t now = 10 * SEC, t0 = now, end = now + (uint64_t)(c.secs * 1e9), prev_shown = 0;
    for (uint64_t tick = 0; now < end; tick++) {
        double t = (double)(now - t0) / 1e9;
        if (c.hz2 > 0 && hz != c.hz2 && t >= c.hz2_at) {
            grid0 = (double)now + jitter(r);
            hz = c.hz2, r = 1e9 / hz, told = r;
        }
        while (qh != qt && q[qh % QN].shown <= now) {
            vl_phase_add(&ph, q[qh % QN].refresh, q[qh % QN].deadline, q[qh % QN].shown);
            qh++;
        }
        VlReport rep = vl_phase_report(&ph);
        VlEvent ev;
        uint64_t seq_before = lk.seq;
        int64_t at = c.place ? vl_place(c.place, (uint64_t)told) : AT;
        uint64_t step = vl_tick(&lk, &rep, now, at, &ev);
        // (every step: the game's vsync, at most the correction's 1% and 1/64 of half a refresh off it; unlocked, exactly it)
        double off = fabs((double)step - (double)VL_PERIOD);
        CHECK(off <= (double)VL_PERIOD / 100 + told / 128 + 1 && (lk.locked || step == VL_PERIOD), "%.2f Hz: a step of %llu ns (%s)",
              c.hz, (unsigned long long)step, lk.locked ? "locked" : "unlocked");
        if (off > (double)VL_PERIOD / 500) o.off_secs += (double)step / 1e9;
        if (lk.seq != seq_before && (int64_t)(now - rep.shown_ns) > (int64_t)VL_STALE_NS) o.stepped_stale++;
        if (ev == VL_EV_LOCKED) { o.locks++, o.last_lock = t; if (o.first_lock < 0) o.first_lock = t; }
        if (ev == VL_EV_UNLOCKED) {
            o.unlocks++, o.last_why = lk.why, o.last_unlock = t;
            if (lk.why == VL_WHY_GUARD) { o.guards++; if (o.first_guard < 0) o.first_guard = t; }
        }
        if (lk.locked) {
            o.locked_secs += (double)step / 1e9;
            if (fabs(lk.corr) > o.max_corr) o.max_corr = fabs(lk.corr);
            if (lk.at_limit > o.max_at_limit) o.max_at_limit = lk.at_limit;
            if (lk.off > o.max_off) o.max_off = lk.off;
        } else {
            double d = fabs((double)vl_period_ns(&lk) - (double)VL_PERIOD);
            if (d > o.period_unlocked_max) o.period_unlocked_max = d;
            if (step != VL_PERIOD) o.period_unlocked_max = 1e9;
        }
        bool stopped = c.stop_for > 0 && t >= c.stop_at && (c.stop_every > 0 ? fmod(t - c.stop_at, c.stop_every) : t - c.stop_at) < c.stop_for;
        if (!stopped) {
            double dl = (double)now + 20 * MS + jitter(30000), shown;  // (the timer thread's wake-up jitter)
            double came = dl + (c.late > 0 && jitter(0.5) + 0.5 < c.late ? (jitter(0.5) + 0.5) * 50 * MS : 0), first = grid0 + ceil((dl - grid0) / r) * r;
            if (c.adaptive) shown = came + (c.adaptive_ms > 0 ? c.adaptive_ms * MS : 300000) + jitter(50000);
            else if (c.scatter) shown = dl + (jitter(0.5) + 0.5) * r;
            else shown = grid0 + ceil((came - grid0) / r) * r;
            if (!c.adaptive && !c.scatter && prev_shown && shown <= (double)prev_shown) shown = (double)prev_shown + r;  // (one image a refresh)
            bool last5 = now + 5 * SEC >= end;
            if (last5 && prev_shown && c.every == 1 && c.late == 0) {
                uint64_t n = (uint64_t)((shown - (double)prev_shown + VL_PERIOD / 2.0) / VL_PERIOD);
                if (n > 1) o.held += (int)(n - 1);
            }
            prev_shown = (uint64_t)shown;
            if (tick % (uint64_t)c.every == 0 && qt - qh < QN) {
                q[qt % QN].shown = (uint64_t)shown, q[qt % QN].deadline = (uint64_t)dl, q[qt % QN].refresh = (uint64_t)told;
                qt++;
                if (last5) {
                    double d = ((c.adaptive || c.scatter ? shown : first) - dl - (at < 0 ? r / 2 : (double)at)) / MS;
                    if (d < o.place_min) o.place_min = d;
                    if (d > o.place_max) o.place_max = d;
                }
            }
        } else prev_shown = 0;
        now += step;
    }
    o.locked_end = lk.locked, o.corr_end = lk.corr;
    return o;
}

static void show(const char *name, Case c, Out o) {
    if (!verbose) return;
    printf("%-34s %7.2f Hz ph %.2f 1/%d: locks %d unlocks %d guards %d, first lock %.1f s, locked %.0f of %.0f s, "
           "corr max %.0f end %+.0f ns, at limit %u, off %u (%.0f s off speed), place %.2f-%.2f ms, held %d\n", name, c.hz, c.phase, c.every, o.locks,
           o.unlocks, o.guards, o.first_lock, o.locked_secs, c.secs, o.max_corr, o.corr_end, o.max_at_limit, o.max_off, o.off_secs, o.place_min,
           o.place_max, o.held);
}

int main(int argc, char **argv) {
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    const double lim = (double)VL_PERIOD / 100;

    // 1. Displays the lock is for, at every start phase and report rate: it locks once, the deadline ends half a
    //    refresh before the refresh, the period's correction never reaches its limit and no frame is held.
    static const double good[] = {60, 59.94, 120, 119.88, 240, 239.76, 60 * 1.004, 60 * 0.996, 120 * 1.004, 120 * 0.996, 240 * 1.004, 240 * 0.996};
    static const int everys[] = {1, 2, 4, 8};
    static const int64_t places[] = {0, 2000000, 4000000};  // (half a refresh; 2 and 4 ms, at most half a refresh)
    for (unsigned pl = 0; pl < sizeof places / sizeof *places; pl++)
    for (unsigned h = 0; h < sizeof good / sizeof *good; h++)
        for (unsigned e = 0; e < sizeof everys / sizeof *everys; e++)
            for (int p = 0; p < 16; p++) {
                Case c = {.hz = good[h], .phase = p / 16.0, .every = everys[e], .secs = 60, .place = places[pl]};
                Out o = run(c);
                show("locks", c, o);
                // (a display 0.4% off turns a whole refresh against the timer in 1-4 s. With every frame reported the
                // lock catches it; with few, at 240 Hz, it may never see a steady phase. Then it must
                // only do no harm)
                bool off = h >= 6;
                if (off && c.every > 1 && c.hz > 200) {
                    CHECK(o.guards == 0 && o.max_at_limit == 0 && o.locks <= 2, "%.2f Hz phase %d 1/%d: locks %d guards %d, at the limit %u ticks",
                          c.hz, p, c.every, o.locks, o.guards, o.max_at_limit);
                    continue;
                }
                CHECK(o.locks == 1 && o.unlocks == 0, "%.2f Hz phase %d 1/%d: locks %d unlocks %d (why %d)", c.hz, p, c.every, o.locks, o.unlocks, o.last_why);
                CHECK(o.first_lock >= 0 && o.first_lock < 0.6 * c.every + 0.2, "%.2f Hz phase %d 1/%d: first lock at %.2f s", c.hz, p, c.every, o.first_lock);
                CHECK(o.max_corr < lim && o.max_at_limit == 0, "%.2f Hz phase %d 1/%d: correction reached %.0f ns", c.hz, p, c.every, o.max_corr);
                CHECK(o.place_min > -0.5 && o.place_max < 0.5, "%.2f Hz phase %d 1/%d: deadline %+.2f to %+.2f ms from its place", c.hz, p, c.every, o.place_min, o.place_max);
                CHECK(o.held == 0, "%.2f Hz phase %d 1/%d: %d held", c.hz, p, c.every, o.held);
                // (the period follows the display's: 60 * 1.004 Hz is a period 0.4% shorter)
                double base = good[h] < 90 ? good[h] : good[h] < 180 ? good[h] / 2 : good[h] / 4, want = 1e9 / base - (double)VL_PERIOD;
                CHECK(fabs(o.corr_end - want) < 3000, "%.2f Hz phase %d 1/%d: correction %.0f ns, the display's is %.0f", c.hz, p, c.every, o.corr_end, want);
            }

    // 2. Adaptive sync (the image shown at its deadline): the error never follows the timer. The lock lets go, the
    //    period is the game's own again, and it stays off until the retry.
    for (int e = 0; e < 2; e++) {
        Case c = {.hz = e ? 120 : 60, .every = 1 + e, .adaptive = true, .secs = 290};
        Out o = run(c);
        show("adaptive sync", c, o);
        CHECK(o.guards == 1 && o.locks == 1 && !o.locked_end, "adaptive: locks %d guards %d", o.locks, o.guards);
        CHECK(o.first_guard > 0 && o.first_guard < 25, "adaptive: let go at %.1f s", o.first_guard);
        CHECK(o.locked_secs < 25 && o.period_unlocked_max == 0, "adaptive: locked %.1f s, period off by %.0f ns unlocked", o.locked_secs, o.period_unlocked_max);
        c.secs = 600;  // (one retry after 5 min, dropped again)
        o = run(c);
        show("adaptive sync, retry", c, o);
        CHECK(o.guards == 2 && o.locks == 2 && o.locked_secs < 50, "adaptive retry: locks %d guards %d locked %.1f s", o.locks, o.guards, o.locked_secs);
        c.secs = 1300;  // (dropped VL_GUARD_DROPS times at this refresh rate: no third try)
        o = run(c);
        show("adaptive sync, no third try", c, o);
        CHECK(o.guards == VL_GUARD_DROPS && o.locks == VL_GUARD_DROPS && !o.locked_end, "adaptive, 21 min: locks %d guards %d", o.locks, o.guards);
    }

    // 3. Reports stop (a pause, a load) and come back at another phase: unlocked while they are away, nothing stepped
    //    on the old mean, locked again on new images only.
    for (int p = 0; p < 8; p++) {
        Case c = {.hz = 120, .phase = p / 8.0, .every = 1, .secs = 40, .stop_at = 15, .stop_for = 2.345};
        Out o = run(c);
        show("pause", c, o);
        CHECK(o.locks == 2 && o.unlocks == 1 && o.last_why == VL_WHY_REPORTS, "pause: locks %d unlocks %d why %d", o.locks, o.unlocks, o.last_why);
        CHECK(o.last_unlock > 15.4 && o.last_unlock < 15.7, "pause: unlocked at %.2f s", o.last_unlock);
        CHECK(o.stepped_stale == 0 && o.period_unlocked_max == 0, "pause: %d steps on a stale mean", o.stepped_stale);
        CHECK(o.locked_end && o.place_min > -0.5 && o.place_max < 0.5 && o.held == 0, "pause: place %.2f-%.2f held %d", o.place_min, o.place_max, o.held);
    }

    // 4. The refresh rate changes mid-run: the lock starts over on the new one.
    static const double pairs[][2] = {{120, 60}, {60, 120}, {60, 59.94}, {120, 240}};
    for (unsigned i = 0; i < sizeof pairs / sizeof *pairs; i++) {
        Case c = {.hz = pairs[i][0], .phase = 0.3, .every = 1, .secs = 50, .hz2 = pairs[i][1], .hz2_at = 20};
        Out o = run(c);
        show("refresh change", c, o);
        CHECK(o.locks == 2 && o.unlocks == 1 && o.guards == 0 && o.locked_end, "%.0f -> %.2f Hz: locks %d unlocks %d guards %d", pairs[i][0], pairs[i][1], o.locks, o.unlocks, o.guards);
        CHECK(o.place_min > -0.5 && o.place_max < 0.5 && o.held == 0, "%.0f -> %.2f Hz: place %.2f-%.2f held %d", pairs[i][0], pairs[i][1], o.place_min, o.place_max, o.held);
    }
    {   // (to a rate the lock isn't for: off, and the reason says so)
        Case c = {.hz = 120, .every = 1, .secs = 40, .hz2 = 144, .hz2_at = 20};
        Out o = run(c);
        show("refresh change to 144", c, o);
        CHECK(o.locks == 1 && o.unlocks == 1 && !o.locked_end, "120 -> 144 Hz: locks %d unlocks %d", o.locks, o.unlocks);
    }
    {   // (adaptive sync dropped the lock; on another rate it is tried again at once)
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        uint64_t now = SEC;
        int guards = 0, locks = 0;
        for (int i = 0; i < 60 * 40; i++) {
            uint64_t refresh = i < 60 * 25 ? 16666667 : 8333333;
            vl_phase_add(&ph, refresh, now - refresh + 300000, now);  // (always 0.3 ms after its deadline)
            VlReport rep = vl_phase_report(&ph);
            now += vl_tick(&lk, &rep, now, AT, &ev);
            guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD, locks += ev == VL_EV_LOCKED;
        }
        CHECK(guards == 2 && locks == 2, "adaptive, 60 -> 120 Hz: locks %d guards %d", locks, guards);
    }
    {   // (the guard's count of drops is kept at one refresh rate however long a lock held since: forgotten after 5 min,
        // an error too small to reach the limit in that time tried for good. Another rate: from none, VL_GUARD_DROPS more)
        VlLock lk = {.guard_drops = 1, .refresh_ns = 8333333};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666, .steady = 1};
        uint64_t now = SEC;
        for (uint64_t i = 0; i < VL_RETRY_NS / VL_PERIOD + 600; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(lk.locked && lk.guard_drops == 1, "the guard's count forgotten after a lock held %d s", (int)(VL_RETRY_NS / SEC) + 10);
        int guards = 0, locks = 0;
        rep.phase_ns = 300000;  // (from here the error never follows the timer)
        for (int i = 0; i < 60 * 30 && lk.locked; i++) {
            rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
            guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
        }
        CHECK(guards == 1 && lk.guard_drops == VL_GUARD_DROPS && lk.off_until == UINT64_MAX, "the second drop at one rate isn't the last (drops %u)", lk.guard_drops);
        for (int i = 0; i < 60 * 700; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev), locks += ev == VL_EV_LOCKED;
        CHECK(locks == 0, "tried again at the same rate after %d drops", VL_GUARD_DROPS);
        rep.refresh_ns = 16666667, guards = 0;
        for (int i = 0; i < 60 * 700; i++) {
            rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
            locks += ev == VL_EV_LOCKED, guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
        }
        CHECK(locks == VL_GUARD_DROPS && guards == VL_GUARD_DROPS && lk.off_until == UINT64_MAX, "another rate after %d drops: locks %d guards %d", VL_GUARD_DROPS, locks, guards);
    }
    {   // (a small constant error, 10 us, on a display that shows at the deadline: over 19 min to the limit each time.
        // Two tries and no more in 3 h)
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666 + 10000, .steady = 1};
        uint64_t now = SEC;
        int guards = 0, locks = 0;
        for (int i = 0; i < 60 * 3600 * 3; i++) {
            rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
            locks += ev == VL_EV_LOCKED, guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
        }
        CHECK(locks == VL_GUARD_DROPS && guards == VL_GUARD_DROPS && !lk.locked, "a 10 us constant error, 3 h: locks %d guards %d", locks, guards);
    }
    {   // (back from 60 to 120 Hz, as seen in game: the reports come back while display.c still says 60 Hz, a 0.6 s stall
        // follows, and 2 s after the switch the new rate is known. One lock on the old rate at most, then the new one)
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        uint64_t now = SEC, t0 = now, stall_at = now + 600000000ull, known_at = now + 2 * SEC;
        int locks = 0, unlocks = 0;
        while (now < t0 + 6 * SEC) {
            uint64_t refresh = now < known_at ? 16666667 : 8333333;
            bool stalled = now >= stall_at && now < stall_at + 600000000ull;
            if (!stalled) vl_phase_add(&ph, refresh, now - 4000000, now);  // (shown 4 ms after its deadline)
            VlReport rep = vl_phase_report(&ph);
            now += vl_tick(&lk, &rep, now, AT, &ev);
            locks += ev == VL_EV_LOCKED, unlocks += ev == VL_EV_UNLOCKED;
        }
        CHECK(locks <= 2 && unlocks <= 1 && lk.locked && lk.refresh_ns == 8333333, "60 -> 120 Hz with a stall: locks %d unlocks %d", locks, unlocks);
    }

    // 5. Displays the lock isn't for: never locked, the period untouched.
    static const double bad[] = {50, 59, 59.55, 60.45, 61, 75, 90, 100, 119.1, 120.9, 144, 165, 180, 238.2, 360, 480};
    for (unsigned h = 0; h < sizeof bad / sizeof *bad; h++) {
        Case c = {.hz = bad[h], .every = 1, .secs = 30};
        Out o = run(c);
        show("not for", c, o);
        CHECK(o.locks == 0 && o.period_unlocked_max == 0, "%.0f Hz: locks %d", bad[h], o.locks);
        CHECK(!vl_refresh_ok((uint64_t)(1e9 / bad[h])), "%.0f Hz let in", bad[h]);
    }

    // 6. No steady phase (images land anywhere on the refresh): never locked.
    for (int e = 1; e <= 4; e *= 2) {
        Case c = {.hz = 120, .every = e, .scatter = true, .secs = 120};
        Out o = run(c);
        show("scatter", c, o);
        CHECK(o.locks <= 1 && o.unlocks <= 1 && o.locked_secs < 2, "scatter 1/%d: locks %d, locked %.1f s", e, o.locks, o.locked_secs);
    }
    {   // (the two steadiness limits: a phase between them neither locks nor unlocks)
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666, .steady = 0.4};
        vl_tick(&lk, &rep, SEC, AT, &ev);
        CHECK(!lk.locked, "locked at steadiness 0.4");
        rep.steady = 0.6, rep.seq++;
        vl_tick(&lk, &rep, SEC, AT, &ev);
        CHECK(lk.locked && ev == VL_EV_LOCKED, "not locked at steadiness 0.6");
        rep.steady = 0.4, rep.seq++;
        vl_tick(&lk, &rep, SEC, AT, &ev);
        CHECK(lk.locked && ev == VL_EV_NONE, "unlocked at steadiness 0.4");
        rep.steady = 0.2, rep.seq++;
        vl_tick(&lk, &rep, SEC, AT, &ev);
        CHECK(!lk.locked && ev == VL_EV_UNLOCKED && lk.why == VL_WHY_UNSTEADY, "still locked at steadiness 0.2");
        // (dropped for an unsteady phase: not taken again for VL_UNSTEADY_NS, but at once on another refresh rate)
        rep.steady = 0.9, rep.seq++, rep.shown_ns = SEC + VL_UNSTEADY_NS - 1000000;
        vl_tick(&lk, &rep, SEC + VL_UNSTEADY_NS - 1000000, AT, &ev);
        CHECK(!lk.locked, "locked again %.1f s after an unsteady phase", (VL_UNSTEADY_NS - 1000000) / 1e9);
        rep.seq++, rep.shown_ns = SEC + VL_UNSTEADY_NS;
        vl_tick(&lk, &rep, SEC + VL_UNSTEADY_NS, AT, &ev);
        CHECK(lk.locked && ev == VL_EV_LOCKED, "not locked again %.1f s after an unsteady phase", VL_UNSTEADY_NS / 1e9);
        rep.steady = 0.2, rep.seq++;
        vl_tick(&lk, &rep, SEC + VL_UNSTEADY_NS, AT, &ev);
        rep.steady = 0.9, rep.seq++, rep.refresh_ns = 16666667, rep.phase_ns = 8333333;
        vl_tick(&lk, &rep, SEC + VL_UNSTEADY_NS, AT, &ev);
        CHECK(lk.locked && ev == VL_EV_LOCKED, "not locked at once on another refresh rate");
    }

    // 7. A backend's place: at most half a refresh (2 ms before a 480 Hz refresh would be 0.08 ms after the one before).
    CHECK(vl_place(2000000, 8333333) == 2000000 && vl_place(2000000, 4166667) == 2000000, "2 ms isn't kept at 120 / 240 Hz");
    CHECK(vl_place(AT, 2083333) == 1041666 && vl_place(-1, 8333333) == 4166666, "the place isn't half a refresh");
    CHECK(vl_place(2000000, 2083333) == 1041666 && vl_place(4000000, 4166667) == 2083333 && vl_place(4000000, 8333333) == 4000000,
          "a place past half a refresh isn't brought back to it (4 ms at 240 Hz, 2 ms at 480 Hz)");

    // 8. A tick without a new report steps nothing.
    {
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666 + 1000000, .steady = 1};
        uint64_t a = vl_tick(&lk, &rep, SEC, AT, &ev);
        double corr = lk.corr;
        uint64_t b = vl_tick(&lk, &rep, SEC + a, AT, &ev);
        CHECK(a > VL_PERIOD + 10000 && lk.corr == corr && b <= VL_PERIOD + 1 + (uint64_t)corr, "steps %llu then %llu ns, correction %.1f -> %.1f",
              (unsigned long long)a, (unsigned long long)b, corr, lk.corr);
    }

    // 9. Late presents (the image is shown refreshes after the first one past its vsync + 20 ms): they are reported
    //    too, and on a fixed display they say where the timer stands as well as the others. With every present late
    //    (a full queue at 60 Hz after a hitch: nothing was reported, and the lock stayed off) it locks all the same.
    static const double late_hz[] = {60, 59.94, 60 * 1.004, 120, 119.88};
    static const double lates[] = {0.3, 1.0};
    for (unsigned h = 0; h < sizeof late_hz / sizeof *late_hz; h++)
        for (unsigned l = 0; l < sizeof lates / sizeof *lates; l++)
            for (int p = 0; p < 8; p++) {
                Case c = {.hz = late_hz[h], .phase = p / 8.0, .every = 1, .secs = 60, .place = 4000000, .late = lates[l]};
                Out o = run(c);
                show("late presents", c, o);
                CHECK(o.locks == 1 && o.unlocks == 0 && o.first_lock < 0.8, "%.2f Hz, %.0f%% late: locks %d unlocks %d (why %d), first at %.2f s", c.hz, c.late * 100, o.locks, o.unlocks, o.last_why, o.first_lock);
                CHECK(o.max_at_limit == 0 && o.place_min > -0.5 && o.place_max < 0.5, "%.2f Hz, %.0f%% late: at the limit %u ticks, place %+.2f to %+.2f ms", c.hz, c.late * 100, o.max_at_limit, o.place_min, o.place_max);
            }
    //    On adaptive sync a late image is shown when it came, anywhere on the "refresh": with few of them the guard
    //    lets go as before, with many the phase isn't steady and the lock isn't taken. Either way the timer is off
    //    its speed for seconds, not minutes.
    static const double alates[] = {0.1, 0.3, 0.5, 0.7, 0.9};
    for (unsigned l = 0; l < sizeof alates / sizeof *alates; l++) {
        Case c = {.hz = 120, .every = 1, .adaptive = true, .secs = 1300, .late = alates[l]};
        Out o = run(c);
        show("adaptive sync, late presents", c, o);
        CHECK(!o.locked_end && o.off_secs < 200 && o.period_unlocked_max == 0, "adaptive, %.0f%% late: locks %d guards %d, %.0f s off speed", c.late * 100, o.locks, o.guards, o.off_secs);
    }

    //    The same with the images stopping for 0.6 s every few seconds (each drop zeroes the correction, which then
    //    never stays at its limit for 2 s): the error's size lets go, VL_OFF_TICKS steps in all, and a try every
    //    VL_RETRY_NS after that (a drop for the error's size is never the last one: section 11).
    for (int every_s = 4; every_s <= 8; every_s += 2) {
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        uint64_t now = SEC, t0 = now;
        int guards = 0, locks = 0;
        double off_secs = 0;
        while (now < t0 + 1300 * SEC) {
            if ((now - t0) % ((uint64_t)every_s * SEC) < (uint64_t)every_s * SEC - 600000000ull) vl_phase_add(&ph, 8333333, now + 20000000, now + 20300000);
            VlReport rep = vl_phase_report(&ph);
            uint64_t step = vl_tick(&lk, &rep, now, AT, &ev);
            locks += ev == VL_EV_LOCKED, guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
            if (fabs((double)step - (double)VL_PERIOD) > (double)VL_PERIOD / 500) off_secs += (double)step / 1e9;
            now += step;
        }
        if (verbose) printf("adaptive sync, a stall every %d s: locks %d guards %d, %.0f s off speed\n", every_s, locks, guards, off_secs);
        CHECK(guards >= 2 && guards <= 5 && off_secs < 200, "adaptive, a stall every %d s: locks %d guards %d, %.0f s off speed", every_s, locks, guards, off_secs);
    }

    // 10. The loop's state and its constants.
    {   // (the correction at its limit for a second, then the error turns: no guard. At the limit again, a second:
        // still none - VL_GUARD_TICKS steps in a row, 2 s. A third time and left there: dropped 2 s in)
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666 + 4000000, .steady = 1};
        uint64_t now = SEC;
        int guards = 0, at = 0;
        for (int round = 0; round < 3; round++) {
            rep.phase_ns = 4166666 + 4000000;
            for (at = 0; at < (round < 2 ? 60 : 1000) && !guards;) {
                rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
                guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
                at += lk.corr >= (double)VL_PERIOD / 100;
            }
            CHECK(round == 2 || (lk.locked && !guards), "let go after %d steps at the limit (round %d)", at, round);
            rep.phase_ns = 4166666 - 4000000;
            for (int i = 0; i < 3 && round < 2; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
            CHECK(round == 2 || (lk.locked && lk.at_limit == 0), "left the limit and still counts %u steps there", lk.at_limit);
        }
        CHECK(guards == 1 && at >= 110 && at <= 125, "the guard let go after %d steps at the limit (2 s: 120)", at);
        CHECK(!lk.locked && lk.corr == 0 && lk.frac == 0 && lk.at_limit == 0 && lk.since == 0 && lk.run == 0, "unlocked with loop state left: corr %.0f at_limit %u since %u run %u", lk.corr, lk.at_limit, lk.since, lk.run);
    }
    {   // (a report steers for as many ticks as it took to come: one image in 20 on a display 0.4% off is still
        // followed. No longer than VL_STALE_NS: without a report for that long the lock is dropped)
        static const double hzs[] = {60 * 1.004, 60 * 0.996, 120 * 1.004, 120 * 0.996};
        for (unsigned h = 0; h < 4; h++)
            for (int p = 0; p < 8; p++) {
                Case c = {.hz = hzs[h], .phase = p / 8.0, .every = 20, .secs = 120};
                Out o = run(c);
                show("one image in 20", c, o);
                CHECK(o.locks == 1 && o.unlocks == 0 && o.max_at_limit == 0 && o.place_min > -1.0 && o.place_max < 1.0,
                      "%.2f Hz phase %d 1/20: locks %d unlocks %d (why %d), place %+.2f to %+.2f ms", c.hz, p, o.locks, o.unlocks, o.last_why, o.place_min, o.place_max);
            }
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666 + 1000000, .steady = 1};
        uint64_t now = SEC;
        now += vl_tick(&lk, &rep, now, AT, &ev);
        for (int i = 0; i < 100 && now - rep.shown_ns < VL_STALE_NS; i++) now += vl_tick(&lk, &rep, now, AT, &ev);
        rep.seq++, rep.shown_ns = now;
        int stepped = 0;
        for (int i = 0; i < 25; i++) {
            double corr = lk.corr;
            now += vl_tick(&lk, &rep, now, AT, &ev), rep.shown_ns = now;
            stepped += lk.corr != corr;
        }
        CHECK(lk.locked && stepped == 25, "a report that took 29 ticks to come stepped %d of the next 25", stepped);
    }
    {   // (the mean starts over after VL_STALE_NS without an image, and on another refresh rate: the lock waits for
        // VL_MIN_IMAGES new ones)
        VlPhase ph = {0};
        for (int i = 0; i < 40; i++) vl_phase_add(&ph, 8333333, SEC + i * VL_PERIOD, SEC + i * VL_PERIOD + 4000000);
        CHECK(ph.n == 40 && ph.agree > 0.99, "40 images: n %llu steady %.2f", (unsigned long long)ph.n, ph.agree);
        uint64_t t = SEC + 40 * VL_PERIOD + VL_STALE_NS + 1000000;
        vl_phase_add(&ph, 8333333, t, t + 1000000);
        CHECK(ph.n == 1 && ph.seq == 41 && ph.agree == 0, "after %.1f s without an image: n %llu steady %.2f", VL_STALE_NS / 1e9, (unsigned long long)ph.n, ph.agree);
        vl_phase_add(&ph, 8333333, t + VL_PERIOD, t + VL_PERIOD + 1000000);
        vl_phase_add(&ph, 16666667, t + 2 * VL_PERIOD, t + 2 * VL_PERIOD + 1000000);
        CHECK(ph.n == 1 && ph.seq == 43 && ph.refresh_ns == 16666667, "another refresh rate: n %llu", (unsigned long long)ph.n);
    }
    for (int p = 0; p < 8; p++) {  // (a pause shorter than the hold-off: locked again when that ends, on new images)
        Case c = {.hz = 120, .phase = p / 8.0, .every = 1, .secs = 40, .stop_at = 15, .stop_for = 0.8};
        Out o = run(c);
        show("short pause", c, o);
        CHECK(o.locks == 2 && o.unlocks == 1 && o.last_why == VL_WHY_REPORTS && o.last_lock > 15.5 + VL_UNSTEADY_NS / 1e9 - 0.05 && o.last_lock < 15.5 + VL_UNSTEADY_NS / 1e9 + 0.1,
              "short pause: locks %d unlocks %d, locked again at %.2f s", o.locks, o.unlocks, o.last_lock);
        c.stop_for = 2.345;  // (a longer one: VL_MIN_IMAGES images after they are back, 0.5 s)
        o = run(c);
        CHECK(o.locks == 2 && o.last_lock > 15 + 2.345 + 0.45 && o.last_lock < 15 + 2.345 + 0.6, "pause: locked again at %.2f s", o.last_lock);
    }
    // (a display 0.4% off with a 1 s pause every 15 s, 10 min: every lock starts 1-2 ms out and takes seconds to come
    // in, 41 times. That is a lock that works - the steps counted on a large error start from none once it is small)
    for (int h = 0; h < 2; h++) {
        Case c = {.hz = h ? 60 * 1.004 : 120 * 0.996, .phase = 0.3, .every = 1, .secs = 600, .stop_at = 10, .stop_for = 1, .stop_every = 15, .place = 4000000};
        Out o = run(c);
        show("a pause every 15 s", c, o);
        CHECK(o.guards == 0 && o.locks == 41 && o.locked_end && o.max_off > 100 && o.max_off < VL_OFF_TICKS / 2, "%.2f Hz, a pause every 15 s: locks %d guards %d, %u steps on a large error", c.hz, o.locks, o.guards, o.max_off);
    }
    {   // (those steps are of one refresh rate)
        VlLock lk = {.off = VL_OFF_TICKS - 10, .refresh_ns = 8333333};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 16666667, .phase_ns = 8333333 + 3000000, .steady = 1};
        uint64_t now = SEC;
        int guards = 0;
        for (int i = 0; i < 60; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev), guards += ev == VL_EV_UNLOCKED;
        CHECK(lk.locked && !guards && lk.off <= 60, "steps on a large error kept from another refresh rate (%u)", lk.off);
    }
    // (a report without a refresh rate - the backend found the display's rate variable, or doesn't know: never locked)
    {
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666, .steady = 1};
        uint64_t now = SEC;
        now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(lk.locked, "not locked on a steady report");
        rep.seq++, rep.shown_ns = now, rep.refresh_ns = 0;
        uint64_t step = vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(!lk.locked && ev == VL_EV_UNLOCKED && lk.why == VL_WHY_REFRESH && step == VL_PERIOD, "locked on a report without a refresh rate");
    }

    {   // (... and it isn't another refresh rate: the guard's memory stays. No screen for a moment, then the same
        // rate again: still off for good)
        VlLock lk = {.guard_drops = VL_GUARD_DROPS, .off_until = UINT64_MAX, .off = 77, .refresh_ns = 8333333};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 0, .phase_ns = 4166666, .steady = 1};
        uint64_t now = SEC;
        int locks = 0;
        for (int i = 0; i < 120; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
        rep.refresh_ns = 8333333;
        for (int i = 0; i < 600; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev), locks += ev == VL_EV_LOCKED;
        CHECK(!locks && lk.guard_drops == VL_GUARD_DROPS && lk.off_until == UINT64_MAX && lk.off == 77 && lk.refresh_ns == 8333333,
              "a report without a refresh rate wiped the guard's memory: locks %d drops %u off %u", locks, lk.guard_drops, lk.off);
    }

    // 11. The error's size (the guard's second sign) on displays with a fixed rate: it can drop a lock that works,
    //     never for good. 59.94 Hz with the images stopping for 0.6 s every 4.1 s: each lock starts 2-3 ms out with no
    //     correction and is gone before the error is in. An hour of that: 45 s of tries, then VL_RETRY_NS off, each time
    //     (locked a ninth of the hour - on locks that never came in). Two 3 min
    //     stretches of it 20 min apart, quiet otherwise: locked in the quiet, locked at the end.
    for (int quiet = 0; quiet < 2; quiet++) {
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        const double r = 1e9 / 59.94;
        uint64_t now = SEC, t0 = now;
        int guards = 0, locks = 0;
        double locked_s = 0, locked_quiet_s = 0;
        bool perma = false;
        while (now < t0 + 3600 * SEC) {
            double t = (double)(now - t0) / 1e9;
            bool rough = !quiet || t < 180 || (t >= 1380 && t < 1560);
            bool gap = rough && fmod(t, 4.1) > 3.5;
            double dl = (double)now + 20 * MS;
            if (!gap) vl_phase_add(&ph, (uint64_t)r, (uint64_t)dl, (uint64_t)(ceil(dl / r) * r));
            VlReport rep = vl_phase_report(&ph);
            uint64_t step = vl_tick(&lk, &rep, now, 4000000, &ev);
            locks += ev == VL_EV_LOCKED, guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
            perma |= lk.off_until == UINT64_MAX;
            if (lk.locked) locked_s += (double)step / 1e9, locked_quiet_s += rough ? 0 : (double)step / 1e9;
            now += step;
        }
        if (verbose) printf("59.94 Hz, a gap every 4.1 s%s: locks %d guards %d, locked %.0f s (%.0f s of the quiet)\n", quiet ? " for 3 min twice" : "", locks, guards, locked_s, locked_quiet_s);
        CHECK(!perma && guards >= 1 && lk.guard_drops == 0, "59.94 Hz with gaps: guards %d, off for good %d, drops counted %u", guards, perma, lk.guard_drops);
        if (!quiet) CHECK(guards >= 8 && locked_s > 300, "59.94 Hz, an hour of gaps: %d tries, locked %.0f s", guards, locked_s);
        else CHECK(lk.locked && locked_quiet_s > 2400, "59.94 Hz, gaps for 3 min twice: locked %.0f s of the 3240 quiet ones, at the end %d", locked_quiet_s, lk.locked);
    }

    // 12. The error's mean size, and what it counts.
    {
        VlLock lk = {0};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666 + 100000, .steady = 1};
        uint64_t now = SEC;
        int guards = 0;
#define STEPS(n, e_ns) for (int i_ = 0; i_ < (n); i_++) { rep.seq++, rep.shown_ns = now, rep.phase_ns = 4166666 + ((i_ & 1) ? (e_ns) : -(e_ns)); \
                                                          now += vl_tick(&lk, &rep, now, AT, &ev), guards += ev == VL_EV_UNLOCKED; }
        // (errors of one size, in turn to either side: the correction goes nowhere, only the size counts)
        STEPS(40, 100000);
        CHECK(lk.locked && lk.aerr > 90000 && lk.aerr < 110000 && lk.off == 0, "0.1 ms errors: mean size %.0f ns, %u steps counted", lk.aerr, lk.off);
        // (the mean is of the last 16 reports or so: 0.6 ms errors are over VL_OFF_NS after 4-8 of them, not at once)
        STEPS(3, 600000);
        CHECK(lk.off == 0 && lk.aerr < 250000, "3 errors of 0.6 ms after small ones already count: mean %.0f ns, %u steps", lk.aerr, lk.off);
        STEPS(40, 600000);
        CHECK(lk.off >= 12 && lk.off <= 36 && lk.aerr > 550000, "40 more: mean %.0f ns, %u steps counted", lk.aerr, lk.off);
        STEPS(1000, 600000);
        // (0.4 ms, between half of VL_OFF_NS and VL_OFF_NS: neither counted nor forgotten)
        STEPS(40, 400000);
        unsigned counted = lk.off;
        STEPS(200, 400000);
        CHECK(lk.locked && lk.off == counted && counted > 1000 && lk.aerr < 420000, "0.4 ms errors: %u steps counted, were %u (mean %.0f ns)", lk.off, counted, lk.aerr);
        // (0.6 ms again: counted on from there, VL_OFF_TICKS in all, and the lock lets go - for VL_RETRY_NS, not for good)
        STEPS((int)(VL_OFF_TICKS - counted) - 40, 600000);
        CHECK(lk.locked && !guards, "let go %u steps early", VL_OFF_TICKS - lk.off);
        STEPS(80, 600000);
        CHECK(!lk.locked && guards == 1 && lk.why == VL_WHY_GUARD && lk.guard_drops == 0 && lk.off_until != UINT64_MAX && lk.off_until > now + VL_RETRY_NS - SEC && lk.off == 0,
              "after %d steps on 0.6 ms errors: locked %d, drops counted %u", VL_OFF_TICKS, lk.locked, lk.guard_drops);
        // (under half of VL_OFF_NS the count starts from none: 1000 steps on 0.6 ms, some on 0.2 ms, 1000 more - no drop)
        VlLock l2 = {0};
        lk = l2, guards = 0;
        STEPS(1000, 600000);
        STEPS(60, 200000);
        CHECK(lk.off == 0, "0.2 ms errors: still %u steps counted", lk.off);
        STEPS(1000, 600000);
        CHECK(lk.locked && !guards, "1000 steps on a large error twice, small between: let go");
        // (a new lock's mean starts at its first error, not at the last lock's mean)
        rep.shown_ns = now - SEC;
        now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(!lk.locked && lk.why == VL_WHY_REPORTS, "still locked a second after the last image");
        now += VL_UNSTEADY_NS;
        rep.seq++, rep.shown_ns = now, rep.phase_ns = 4166666 + 3000000;
        now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(lk.locked && fabs(lk.aerr - 3000000) < 2, "a new lock 3 ms out: mean size %.0f ns", lk.aerr);
#undef STEPS
    }
    {   // (0.7 ms to one side on adaptive sync, the images stopping every 4 s: over VL_OFF_NS, so the lock lets go)
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        uint64_t now = SEC, t0 = now;
        int guards = 0;
        while (now < t0 + 600 * SEC) {
            if ((now - t0) % (4 * SEC) < 4 * SEC - 600000000ull) vl_phase_add(&ph, 8333333, now, now + 4166666 + 700000);
            VlReport rep = vl_phase_report(&ph);
            now += vl_tick(&lk, &rep, now, AT, &ev);
            guards += ev == VL_EV_UNLOCKED && lk.why == VL_WHY_GUARD;
        }
        CHECK(guards >= 1, "adaptive, 0.7 ms out with stalls: never let go");
    }
    {   // (back to 120 Hz as display.c learns it: the rate asked every second and taken when two answers agree, so up to
        // 2 s after the switch, whose stall drops the lock half a second in. The hold-off outlasts that: one drop)
        VlPhase ph = {0};
        VlLock lk = {0};
        VlEvent ev;
        uint64_t now = SEC, t0 = now + 5 * SEC;
        int locks = 0, unlocks = 0;
        while (now < t0 + 6 * SEC) {
            uint64_t refresh = now < t0 + 1950000000ull ? 16666667 : 8333333;
            bool stalled = now >= t0 && now < t0 + 600000000ull;
            if (!stalled) vl_phase_add(&ph, refresh, now - 4000000, now);
            VlReport rep = vl_phase_report(&ph);
            now += vl_tick(&lk, &rep, now, AT, &ev);
            locks += ev == VL_EV_LOCKED, unlocks += ev == VL_EV_UNLOCKED;
        }
        CHECK(locks == 2 && unlocks == 1 && lk.locked && lk.refresh_ns == 8333333, "60 -> 120 Hz, the rate known 2 s later: locks %d unlocks %d", locks, unlocks);
    }

    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("vsync lock: ok\n");
    return 0;
}
