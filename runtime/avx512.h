// AVX-512 versions of the runtime's busiest loops over memory (avx512.c), picked at run time: the app itself is built
// for any x86-64 CPU, and only a CPU that has them ever runs them. Each gives exactly the result of the plain loop at
// its call site (tools/test_avx512.c), so a player's CPU changes how long something takes, never what comes out.
//
// The game code library is not built for AVX-512: tried (GENARCH=-march=x86-64-v4), it took 5 to 11% more cycles a frame
// than AVX2 on a Zen 5 - the lifted code is mostly scalar loads and stores, and what vectors it has are 128-bit. Nor is
// there a memcpy here: into the memory the renderer copies to, the C library's was as quick.
// LARECOMP_AVX512=0: the plain loops (A/B tests).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __x86_64__
extern bool g_avx512;  // (set before main)
static inline bool avx512_on(void) { return __builtin_expect(g_avx512, 1); }

uint64_t avx512_hash(const uint8_t *p, uint64_t n);                    // nvn/tex_hash.h tex_hash_full
bool avx512_same(const void *a, const void *b, uint64_t n);            // !memcmp
uint64_t avx512_merge_bytes(uint8_t *o, const uint8_t *c, const uint8_t *p, uint64_t size);  // vulkan/exec.c rs_merge_bytes
uint32_t avx512_max_index(const void *idx, int bytes, uint32_t n, uint32_t restart);         // vulkan/exec.c max_index_of
// nvn/tegra.c: block-linear to linear, whole rows of a surface
void avx512_deswizzle(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb, uint32_t bh_log2,
                      uint32_t bd_log2);
#else
static inline bool avx512_on(void) { return false; }
static inline uint64_t avx512_hash(const uint8_t *p, uint64_t n) { (void)p, (void)n; return 0; }
static inline bool avx512_same(const void *a, const void *b, uint64_t n) { return !memcmp(a, b, n); }
static inline uint64_t avx512_merge_bytes(uint8_t *o, const uint8_t *c, const uint8_t *p, uint64_t size) { (void)o, (void)c, (void)p, (void)size; return 0; }
static inline uint32_t avx512_max_index(const void *idx, int bytes, uint32_t n, uint32_t restart) { (void)idx, (void)bytes, (void)n, (void)restart; return 0; }
static inline void avx512_deswizzle(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb, uint32_t bh_log2,
                                    uint32_t bd_log2) { (void)src, (void)dst, (void)wb, (void)hb, (void)d, (void)bpb, (void)bh_log2, (void)bd_log2; }
#endif

// Whether two blocks are the same: for the render thread's per-draw compares (tens to hundreds of bytes)
static inline bool mem_same(const void *a, const void *b, uint64_t n) {
    return avx512_on() ? avx512_same(a, b, n) : !memcmp(a, b, n);
}
