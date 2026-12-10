// The vsync lock (runtime/nvn/vsync_lock.h) against model displays: no game, no window.
// Build + run: clang -std=gnu11 -O1 tools/test_vsync_lock.c -lm -o build/test-vsync-lock && build/test-vsync-lock
// (-v: one line per case)
//
// The model: the timer ticks; a frame made at a tick has its present deadline 20 ms later (as metal.m) and is shown
// at the display's first refresh at or after it; the lock hears of it once it was shown. An adaptive-sync display
// shows it at the deadline instead. Only one frame in `every` is reported (metal.m leaves out presents that came
// after their deadline). It is a model: what a real display did is in the pull requests' test notes.
#include <stdio.h>
#include <string.h>

#include "../runtime/nvn/vsync_lock.h"

static int fails;
static bool verbose;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define AT -1  // metal.m's place for the deadline: half a refresh before the refresh
#define MS 1000000.0
#define SEC 1000000000ull

static uint32_t rng = 1;
static double jitter(double ns) {  // (-ns .. ns)
    rng = rng * 1664525u + 1013904223u;
    return ((double)(rng >> 8) / 8388608.0 - 1.0) * ns;
}

typedef struct {
    double hz;            // the display's real refresh rate
    double told_hz;       // what the system says it is (0: the same)
    double phase;         // where its refreshes start against the timer, 0..1 of a refresh
    int every;            // one frame in this many is reported
    bool adaptive;        // shown at the deadline, whatever the refresh
    bool scatter;         // shown at a random point of the refresh (no steady phase)
    double secs;
    double stop_at, stop_for;  // no frames at all for this long (a pause, a load)
    double hz2, hz2_at;        // another refresh rate from here on
    int64_t place;             // a backend's place for the deadline, ns before the refresh (0: AT, half a refresh)
} Case;

typedef struct {
    int locks, unlocks, guards;
    VlWhy last_why;
    double first_lock, first_guard, last_unlock;  // s (-1: never)
    double max_corr;           // the largest |correction| while locked, ns
    unsigned max_at_limit;
    double locked_secs;
    double place_min, place_max;  // shown - deadline of reported frames in the last 5 s, from half a refresh, ms
    int held;                  // frames on screen a refresh too long in the last 5 s
    int stepped_stale;         // steps taken on a report older than VL_STALE_NS
    double period_unlocked_max;  // the largest |period - VL_PERIOD| seen while not locked, ns
    bool locked_end;
    double corr_end;
} Out;

#define QN 64
static Out run(Case c) {
    Out o = {.first_lock = -1, .first_guard = -1, .last_unlock = -1, .place_min = 1e9, .place_max = -1e9};
    VlPhase ph = {0};
    VlLock lk = {0};
    struct { uint64_t shown, deadline, refresh; } q[QN];
    int qh = 0, qt = 0;
    double hz = c.hz, r = 1e9 / hz, told = 1e9 / (c.told_hz > 0 ? c.told_hz : c.hz);
    double grid0 = c.phase * r;  // (a refresh happens at grid0 + k * r)
    uint64_t now = 10 * SEC, t0 = now, end = now + (uint64_t)(c.secs * 1e9), prev_shown = 0;
    uint64_t prev_seq = 0;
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
        // (every step: the game's vsync, at most the correction's 1% and one tick's 0.25 ms off it; unlocked, exactly it)
        double off = fabs((double)step - (double)VL_PERIOD);
        CHECK(off <= (double)VL_PERIOD / 100 + 250000 + 1 && (lk.locked || step == VL_PERIOD), "%.2f Hz: a step of %llu ns (%s)",
              c.hz, (unsigned long long)step, lk.locked ? "locked" : "unlocked");
        if (lk.seq != seq_before && (int64_t)(now - rep.shown_ns) > (int64_t)VL_STALE_NS) o.stepped_stale++;
        if (ev == VL_EV_LOCKED) { o.locks++; if (o.first_lock < 0) o.first_lock = t; }
        if (ev == VL_EV_UNLOCKED) {
            o.unlocks++, o.last_why = lk.why, o.last_unlock = t;
            if (lk.why == VL_WHY_GUARD) { o.guards++; if (o.first_guard < 0) o.first_guard = t; }
        }
        if (lk.locked) {
            o.locked_secs += (double)step / 1e9;
            if (fabs(lk.corr) > o.max_corr) o.max_corr = fabs(lk.corr);
            if (lk.at_limit > o.max_at_limit) o.max_at_limit = lk.at_limit;
        } else {
            double d = fabs((double)vl_period_ns(&lk) - (double)VL_PERIOD);
            if (d > o.period_unlocked_max) o.period_unlocked_max = d;
            if (step != VL_PERIOD) o.period_unlocked_max = 1e9;
        }
        (void)prev_seq;
        bool stopped = c.stop_for > 0 && t >= c.stop_at && t < c.stop_at + c.stop_for;
        if (!stopped) {
            double dl = (double)now + 20 * MS + jitter(30000), shown;  // (the timer thread's wake-up jitter)
            if (c.adaptive) shown = dl + 300000 + jitter(50000);
            else if (c.scatter) shown = dl + (jitter(0.5) + 0.5) * r;
            else shown = grid0 + ceil((dl - grid0) / r) * r;
            bool last5 = now + 5 * SEC >= end;
            if (last5 && prev_shown && c.every == 1 && !stopped) {
                uint64_t n = (uint64_t)((shown - (double)prev_shown + VL_PERIOD / 2.0) / VL_PERIOD);
                if (n > 1) o.held += (int)(n - 1);
            }
            prev_shown = (uint64_t)shown;
            if (tick % (uint64_t)c.every == 0 && qt - qh < QN) {
                q[qt % QN].shown = (uint64_t)shown, q[qt % QN].deadline = (uint64_t)dl, q[qt % QN].refresh = (uint64_t)told;
                qt++;
                if (last5) {
                    double d = (shown - dl - (at < 0 ? r / 2 : (double)at)) / MS;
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
           "corr max %.0f end %+.0f ns, at limit %u, place %.2f-%.2f ms, held %d\n", name, c.hz, c.phase, c.every, o.locks,
           o.unlocks, o.guards, o.first_lock, o.locked_secs, c.secs, o.max_corr, o.corr_end, o.max_at_limit, o.place_min,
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
    {   // (the guard's count of drops: kept while the lock is off, from none again once a lock held for a retry's time)
        VlLock lk = {.guard_drops = 1, .refresh_ns = 8333333};
        VlEvent ev;
        VlReport rep = {.seq = 100, .n = 100, .shown_ns = SEC, .refresh_ns = 8333333, .phase_ns = 4166666, .steady = 1};
        uint64_t now = SEC;
        for (uint64_t i = 0; i + 1 < VL_RETRY_NS / VL_PERIOD; i++) rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(lk.locked && lk.guard_drops == 1, "the guard's count forgotten before a lock held %d s", (int)(VL_RETRY_NS / SEC));
        rep.seq++, rep.shown_ns = now, now += vl_tick(&lk, &rep, now, AT, &ev);
        CHECK(lk.locked && lk.guard_drops == 0, "the guard's count kept after a lock held %d s", (int)(VL_RETRY_NS / SEC));
    }

    // 5. Displays the lock isn't for: never locked, the period untouched.
    static const double bad[] = {50, 59, 61, 75, 90, 100, 144, 165, 180, 360, 480};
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

    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("vsync lock: ok\n");
    return 0;
}
