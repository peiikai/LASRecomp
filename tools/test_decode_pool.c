// The ASTC decode pool (runtime/nvn/vulkan/decode_pool.c) writes what astc_decode_ldr writes, whatever the size and
// thread count, with several submissions' levels queued at once and waited for on another thread, as the recorder does.
//   clang -std=gnu11 -O2 -pthread -I<SDL3 include> tools/test_decode_pool.c runtime/nvn/astc.c -o build/test-decode-pool
//   build/test-decode-pool; LARECOMP_ASTC_THREADS=0 (and 1, 3) build/test-decode-pool
#include "../runtime/nvn/vulkan/decode_pool.c"

#include <stdio.h>
#include <string.h>
#include <time.h>

uint64_t plat_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
int plat_cpu_count(void) { return 0; }
#ifdef __linux__
void plat_thread_default_core(void) {}  // (platform.h: inline elsewhere)
#endif
int SDL_GetNumLogicalCPUCores(void) { return 8; }
static uint64_t noted;
void slow_note_decode(uint64_t ns) { __atomic_fetch_add(&noted, ns, __ATOMIC_RELAXED); }

static uint64_t seed = 362;
static uint32_t rnd(void) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(seed >> 33); }

enum { LEVELS = 5, GROUPS = 40, GUARD = 64 };
typedef struct { uint8_t *out, *want; size_t size; } Check;
typedef struct { DecodeGroup *g; Check c[LEVELS]; int n; } Sub;
static Sub subs[GROUPS];
static int made, bad;  // (lock)
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

static void *recorder(void *a) {
    (void)a;
    for (int i = 0; i < GROUPS; i++) {
        pthread_mutex_lock(&lock);
        while (made <= i) pthread_cond_wait(&cv, &lock);
        pthread_mutex_unlock(&lock);
        decode_pool_wait(subs[i].g);
        for (int k = 0; k < subs[i].n; k++) {
            Check *c = &subs[i].c[k];
            if (memcmp(c->out, c->want, c->size + GUARD)) bad++, printf("FAIL: submission %d level %d differs\n", i, k);
            free(c->out), free(c->want);
        }
    }
    return NULL;
}

int main(void) {
    static const uint8_t foot[][2] = {{4, 4}, {5, 4}, {6, 5}, {6, 6}, {8, 5}, {8, 8}, {10, 6}, {12, 12}};
    pthread_t t;
    pthread_create(&t, NULL, recorder, NULL);
    for (int i = 0; i < GROUPS; i++) {
        Sub *s = &subs[i];
        s->n = i % 7 == 3 ? 0 : 1 + (int)(rnd() % LEVELS);  // (some submissions have none)
        for (int k = 0; k < s->n; k++) {
            const uint8_t *f = foot[rnd() % 8];
            uint32_t w = 1 + rnd() % 900, h = 1 + rnd() % 700;
            if (rnd() % 4 == 0) w = 1 + rnd() % 64, h = 1 + rnd() % 64;
            if (i == 5 && k == 0) f = foot[3], w = 4037, h = 2907;  // (ReTri's map: peiikai/ReTri#362)
            if (i == 6 && k == 0) w = 16384, h = 40;                // (wider than a band)
            if (i == 8 && k == 0) w = f[0], h = 3000;               // (one block wide: decoded in place)
            size_t nb = (size_t)((w + f[0] - 1) / f[0]) * ((h + f[1] - 1) / f[1]) * 16, size = (size_t)w * h * 4;
            uint8_t *blocks = malloc(nb);
            for (size_t j = 0; j < nb; j++) blocks[j] = (uint8_t)rnd();
            Check *c = &s->c[k];
            *c = (Check){malloc(size + GUARD), malloc(size + GUARD), size};
            memset(c->out, 0xA5, size + GUARD), memset(c->want, 0xA5, size + GUARD);
            astc_decode_ldr(blocks, w, h, f[0], f[1], k & 1, c->want);
            decode_pool_astc(blocks, w, h, f[0], f[1], k & 1, c->out);
        }
        s->g = decode_pool_take();
        pthread_mutex_lock(&lock);
        made = i + 1;
        pthread_cond_signal(&cv);
        pthread_mutex_unlock(&lock);
    }
    pthread_join(t, NULL);
    if (head || current) bad++, puts("FAIL: something is still queued");
    if (!noted) bad++, puts("FAIL: no decode time noted");
    printf("%s: %d submissions, %d worker threads\n", bad ? "FAIL" : "ok", GROUPS, threads());
    return bad != 0;
}
