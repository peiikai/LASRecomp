// ASTC decoding on worker threads: see decode_pool.h.
//
// Opening the map uploads dozens of ASTC pictures in one frame. Decoded on the render thread alone that was one frame
// of about half a second. (ReTri: the same for its map at each trip outdoors, peiikai/ReTri#362.)
//
// The workers are the pool's own: shader and pipeline builds can keep exec.c's busy for seconds, and a submission
// waits for these.
#include "decode_pool.h"

#include <pthread.h>
#include <stdlib.h>

#include <SDL3/SDL.h>

#include "../../platform.h"
#include "../astc.h"

#define INLINE_TEXELS (64 * 64)   // (up to ~30 us: not worth a thread)
#define BAND_TEXELS (256 * 256)   // (~0.5 ms)
#define MAX_THREADS 8

struct DecodeGroup { int left; };                       // bands not done yet (mu)
typedef struct { uint8_t *blocks; int left; } Level;    // (mu) the blocks are freed with the last band
typedef struct Band {
    struct Band *next;
    DecodeGroup *group;
    Level *level;
    const uint8_t *src;
    uint8_t *out;
    uint32_t w, h, bw, bh;
    bool srgb;
} Band;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_work = PTHREAD_COND_INITIALIZER, cv_done = PTHREAD_COND_INITIALIZER;
static Band *head, *tail;     // (mu) in the order queued, so an earlier submission's bands come first
static DecodeGroup *current;  // (render thread)

static void decode(const uint8_t *src, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out) {
    extern void slow_note_decode(uint64_t ns);  // (slowframe.h)
    uint64_t t0 = plat_now_ns();
    astc_decode_ldr(src, w, h, bw, bh, srgb, out);
    slow_note_decode(plat_now_ns() - t0);
}

// mu held on entry and on return, not while decoding. The queue isn't empty.
static void run_head(void) {
    Band *b = head;
    head = b->next;
    if (!head) tail = NULL;
    pthread_mutex_unlock(&mu);
    decode(b->src, b->w, b->h, b->bw, b->bh, b->srgb, b->out);
    pthread_mutex_lock(&mu);
    if (!--b->level->left) {
        free(b->level->blocks);
        free(b->level);
    }
    if (!--b->group->left) pthread_cond_broadcast(&cv_done);
    free(b);
}

static void *worker(void *arg) {
    (void)arg;
    plat_thread_default_core();  // (not the big cores of the thread that started it: platform.h)
    pthread_mutex_lock(&mu);
    for (;;) {
        while (!head) pthread_cond_wait(&cv_work, &mu);
        run_head();
    }
    return NULL;
}

// LARECOMP_ASTC_THREADS=<n>: that many workers; 0: every level on the render thread, as before
static int threads(void) {
    static int n = -1;
    if (n >= 0) return n;
    const char *e = getenv("LARECOMP_ASTC_THREADS");
    int cpus = plat_cpu_count();  // (the process's affinity mask)
    if (cpus <= 0) cpus = SDL_GetNumLogicalCPUCores();
    n = e ? atoi(e) : cpus / 2;
    if (n < (e ? 0 : 1)) n = e ? 0 : 1;
    if (n > MAX_THREADS) n = MAX_THREADS;
    for (int i = 0; i < n; i++) {
        pthread_t t;
        if (!pthread_create(&t, NULL, worker, NULL)) pthread_detach(t);  // (without one the submission's thread decodes)
    }
    return n;
}

bool decode_pool_astc(uint8_t *blocks, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out) {
    if ((uint64_t)w * h <= INLINE_TEXELS || !threads()) {
        decode(blocks, w, h, bw, bh, srgb, out);
        free(blocks);
        return false;
    }
    uint32_t across = (w + bw - 1) / bw, down = (h + bh - 1) / bh;
    uint32_t rows = BAND_TEXELS / (w * bh);  // block rows a band
    if (!rows) rows = 1;
    Level *lv = malloc(sizeof *lv);
    *lv = (Level){.blocks = blocks};
    if (!current) current = calloc(1, sizeof *current);
    Band *first = NULL, **link = &first, *last = NULL;
    for (uint32_t y = 0; y < down; y += rows) {
        Band *b = malloc(sizeof *b);
        uint32_t top = y * bh, left = h - top;
        *b = (Band){.group = current, .level = lv, .src = blocks + (size_t)y * across * 16, .out = out + (size_t)top * w * 4,
                    .w = w, .h = left < rows * bh ? left : rows * bh, .bw = bw, .bh = bh, .srgb = srgb};
        *link = last = b;
        link = &b->next;
        lv->left++;
    }
    pthread_mutex_lock(&mu);
    current->left += lv->left;
    if (tail) tail->next = first; else head = first;
    tail = last;
    pthread_cond_broadcast(&cv_work);
    pthread_mutex_unlock(&mu);
    return true;
}

DecodeGroup *decode_pool_take(void) {
    DecodeGroup *g = current;
    current = NULL;
    return g;
}

void decode_pool_wait(DecodeGroup *g) {
    if (!g) return;
    pthread_mutex_lock(&mu);
    while (g->left) {
        // (g's own bands only: once they are all taken, those left are nearly done, and a later one would hold this up)
        if (head && head->group == g) run_head();
        else pthread_cond_wait(&cv_done, &mu);
    }
    pthread_mutex_unlock(&mu);
    free(g);
}
