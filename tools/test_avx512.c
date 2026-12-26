// The AVX-512 loops (runtime/avx512.c) against the plain ones: the same results over random sizes, alignments and
// contents, with nothing read or written outside the ranges given (each buffer ends or starts at a page no access is
// allowed to). On a CPU without AVX-512 only the plain loops run, against the references here.
//   clang -O2 -Iruntime tools/test_avx512.c runtime/avx512.c runtime/nvn/tegra.c -o build/test-avx512 && build/test-avx512
// `bench`: the speed of both.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "avx512.h"
#include "nvn/tegra.h"
#include "nvn/tex_hash.h"

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf(" (line %d)\n", __LINE__); exit(1); } } while (0)

static uint64_t rng = 1;
static uint64_t rnd64(void) {  // splitmix64
    uint64_t z = (rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static uint32_t rnd(uint32_t n) { return (uint32_t)(rnd64() % n); }
static void fill(void *p, uint64_t n) { for (uint64_t i = 0; i < n; i++) ((uint8_t *)p)[i] = (uint8_t)(rnd64() >> 40); }

// AREA bytes between two pages without access
#define AREA (4u << 20)
#define PAGE 65536u
static uint8_t *area(void) {
#ifdef _WIN32
    uint8_t *p = VirtualAlloc(NULL, AREA + 2 * PAGE, MEM_RESERVE, PAGE_NOACCESS);
    CHECK(p && VirtualAlloc(p + PAGE, AREA, MEM_COMMIT, PAGE_READWRITE), "no memory");
#else
    uint8_t *p = mmap(NULL, AREA + 2 * PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED && !mprotect(p + PAGE, AREA, PROT_READ | PROT_WRITE), "no memory");
#endif
    return p + PAGE;
}
static uint8_t *A, *B, *C, *D;
static uint8_t *place(uint8_t *a, uint64_t n) {  // a range of n bytes at one of the area's ends, or anywhere
    uint32_t k = rnd(3);
    return k == 0 ? a : k == 1 ? a + AREA - n : a + rnd((uint32_t)(AREA - n) + 1);
}
static uint32_t size_of(int i) { return i < 1200 ? (uint32_t)i : rnd(4) ? rnd(6000) : rnd(200000); }

static bool have;  // this CPU has the AVX-512 versions
static void plain(bool on) {
#ifdef __x86_64__
    g_avx512 = !on && have;
#else
    (void)on;
#endif
}

static void test_hash(void) {
    for (int i = 0; i < 4000; i++) {
        uint32_t n = size_of(i);
        uint8_t *p = place(A, n);
        fill(p, n < 4096 ? n : 4096);
        plain(true);
        uint64_t h = tex_hash_full(p, n);
        plain(false);
        CHECK(tex_hash_full(p, n) == h, "hash of %u bytes", n);
        if (!n) continue;
        uint32_t at = rnd(n);  // any one bit changed shows
        p[at] ^= (uint8_t)(1u << rnd(8));
        CHECK(tex_hash_full(p, n) != h, "hash of %u bytes: a change at %u unseen", n, at);
    }
}

static void test_same(void) {
    for (int i = 0; i < 4000; i++) {
        uint32_t n = size_of(i);
        uint8_t *a = place(A, n), *b = place(B, n);
        fill(a, n), memcpy(b, a, n);
        CHECK(mem_same(a, b, n), "%u equal bytes", n);
        if (!n) continue;
        uint32_t at = rnd(n);
        b[at] ^= (uint8_t)(1u << rnd(8));
        CHECK(!mem_same(a, b, n), "%u bytes: a difference at %u unseen", n, at);
    }
}

static uint64_t merge_ref(uint8_t *o, const uint8_t *c, const uint8_t *p, uint64_t size) {  // exec.c rs_merge_words
    uint64_t n = 0, i = 0;
    for (; i + 4 <= size; i += 4)
        if (memcmp(c + i, p + i, 4) && !memcmp(o + i, p + i, 4)) { memcpy(o + i, c + i, 4); n += 4; }
    for (; i < size; i++) if (c[i] != p[i] && o[i] == p[i]) { o[i] = c[i]; n++; }
    return n;
}
static void test_merge(void) {
    if (!have) return;
    for (int i = 0; i < 3000; i++) {
        uint32_t n = size_of(i), rate = 1 + rnd(40);
        uint8_t *o = place(A, n), *c = place(B, n), *p = place(C, n), *want = place(D, n);
        fill(p, n);
        memcpy(c, p, n), memcpy(o, p, n);
        for (uint32_t k = 0; k < n; k++) {
            if (!rnd(rate)) c[k] = (uint8_t)rnd64();
            if (!rnd(rate * 2)) o[k] = (uint8_t)rnd64();
        }
        memcpy(want, o, n);
        uint64_t w = merge_ref(want, c, p, n), got = avx512_merge_words(o, c, p, n);
        CHECK(w == got && !memcmp(want, o, n), "merge of %u bytes: %llu taken, not %llu", n, (unsigned long long)got, (unsigned long long)w);
    }
}

static void test_max_index(void) {
    if (!have) return;
    for (int i = 0; i < 6000; i++) {
        int bytes = rnd(2) ? 2 : 4;
        uint32_t n = i < 400 ? (uint32_t)i / 2 : rnd(5000), top = 1 + rnd(rnd(2) ? 300 : 0xFFFFFFFF);
        uint32_t restart = rnd(4) ? 0xFFFFFFFF : rnd(300), want = 0;
        uint8_t *p = place(A, (uint64_t)n * bytes);
        if (bytes == 2) p = (uint8_t *)((uintptr_t)p & ~1ull); else p = (uint8_t *)((uintptr_t)p & ~3ull);
        for (uint32_t k = 0; k < n; k++) {
            uint32_t v = rnd(10) ? rnd(top) : restart;
            if (bytes == 2) { ((uint16_t *)p)[k] = (uint16_t)v; v = (uint16_t)v; if (v != (uint16_t)restart && v > want) want = v; }
            else { ((uint32_t *)p)[k] = v; if (v != restart && v > want) want = v; }
        }
        uint32_t got = avx512_max_index(p, bytes, n, restart);
        CHECK(got == want, "largest of %u indices of %d bytes: %u, not %u", n, bytes, got, want);
    }
}

static uint64_t surface_size(uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb, uint32_t bh, uint32_t bd) {
    uint32_t rows = 8u << bh, depth = 1u << bd;
    return (uint64_t)((wb * bpb + 63) / 64) * ((hb + rows - 1) / rows) * ((d + depth - 1) / depth) * (512ull << (bh + bd));
}
static void test_deswizzle(void) {
    static const uint32_t sizes[] = {1, 2, 3, 4, 8, 12, 16};
    for (int i = 0; i < 6000; i++) {
        uint32_t bpb = sizes[rnd(7)], wb = 1 + rnd(rnd(3) ? 70 : 300), hb = 1 + rnd(rnd(3) ? 40 : 200), d = rnd(4) ? 1 : 1 + rnd(9);
        uint32_t bh = rnd(6), bd = d > 1 ? rnd(4) : 0;
        uint64_t in = surface_size(wb, hb, d, bpb, bh, bd), out = (uint64_t)wb * bpb * hb * d;
        if (in > AREA || out > AREA) continue;
        uint8_t *s = place(A, in), *x = place(B, out), *y = place(C, out), *back = place(D, in);
        fill(s, in);
        memset(B, 0x5A, AREA), memset(C, 0x5A, AREA);
        plain(true);
        tegra_deswizzle(s, x, wb, hb, d, bpb, bh, bd);
        plain(false);
        tegra_deswizzle(s, y, wb, hb, d, bpb, bh, bd);
        CHECK(!memcmp(x, y, out), "%ux%ux%u, %u bytes a block, block height %u depth %u", wb, hb, d, bpb, bh, bd);
        CHECK((y == C || y[-1] == 0x5A) && (y + out == C + AREA || y[out] == 0x5A), "%ux%ux%u: written past its ends", wb, hb, d);
        // and back to block-linear, and out of it again
        tegra_swizzle(y, back, wb, hb, d, bpb, bh, bd);
        memset(x, 0, out);
        tegra_deswizzle(back, x, wb, hb, d, bpb, bh, bd);
        CHECK(!memcmp(x, y, out), "%ux%ux%u: not the same after swizzling it back", wb, hb, d);
    }
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void bench(void) {
    static volatile uint64_t sink;
    fill(A, AREA), memcpy(B, A, AREA), memcpy(C, A, AREA);
#define RATE(bytes, call) ({ double best = 1e9; uint64_t reps = (64ull << 20) / (bytes) + 1; \
        for (int k_ = 0; k_ < 5; k_++) { double t_ = now(); for (uint64_t r_ = 0; r_ < reps; r_++) { call; } t_ = (now() - t_) / (double)reps; if (t_ < best) best = t_; } \
        (double)(bytes) / best / 1e9; })
#define ROW(name, bytes, call) do { plain(true); double p_ = RATE(bytes, call); plain(false); double v_ = RATE(bytes, call); \
        printf("  %-10s %8u bytes: %6.1f GB/s plain, %6.1f AVX-512\n", name, (unsigned)(bytes), p_, v_); } while (0)
    static const uint32_t n[] = {64, 256, 700, 4096, 65536, 1u << 20};
    for (int i = 0; i < 6; i++) ROW("hash", n[i], sink += tex_hash_full(A, n[i]));
    for (int i = 0; i < 4; i++) ROW("same", n[i], sink += mem_same(A, B, n[i]));
    ROW("deswizzle", 256 * 256 * 4, tegra_deswizzle(A, C, 256, 256, 1, 4, 4, 0));
    ROW("deswizzle", 256 * 256 * 16, tegra_deswizzle(A, C, 256, 256, 1, 16, 4, 0));
}

int main(int argc, char **argv) {
#ifdef __x86_64__
    have = g_avx512;
#endif
    A = area(), B = area(), C = area(), D = area();
    if (argc > 1 && !strcmp(argv[1], "bench")) { bench(); return 0; }
    if (argc > 1) rng = strtoull(argv[1], NULL, 0);
    test_hash();
    test_same();
    test_merge();
    test_max_index();
    test_deswizzle();
    printf("OK (%s)\n", have ? "AVX-512 and plain" : "plain only: no AVX-512 here");
    return 0;
}
