// (diagnostics) LARECOMP_WAIT_STATS=<s>: every that many seconds a "[waits]" log line: how late timed waits woke
// (guest kernel waits that timed out, guest sleeps), present gaps over 17 and 20 ms, and the process's CPU use.
// Windows wait precision (platform.h plat_sleep_ns): before / after numbers with LARECOMP_HIRES_WAITS=0 / 1.
// LARECOMP_WAIT_PROBE=1: time each wait method against requested lengths, log the table and exit (runtime/main.c).
#pragma once
#include <stdint.h>

enum { WS_KERNEL, WS_SLEEP, WS_N };
void waitstats_late(int kind, uint64_t late_ns);  // a timed wait ended that long after its deadline
void waitstats_present(uint64_t gap_ns);          // the time since the previous present
void wait_probe(void);
// Windows: with LARECOMP_WAIT_STATS, a "[threads]" line per period too: each thread's CPU, busiest first. Threads
// name themselves here (the calling thread); others show their OS description or id.
void waitstats_thread(const char *label);
