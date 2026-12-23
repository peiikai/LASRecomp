// Texture upload checks' hashes (vulkan/textures.c and metal.m upload_texture), written for this project.
// LARECOMP_TEX_FASTHASH=0: each backend's previous hashes instead (A/B tests).
//
// tex_hash_full: eight independent lanes, each a chain of bijective steps (xor the next word, multiply by an odd
// constant, xor-shift), folded in order at the end. A change of any one 64-bit word always changes its lane, so it
// can't go unseen; the lanes keep the CPU's multipliers busy (M3 Max: 33 GB/s, against 19 for the 4-lane hash and
// 5 for the 1-lane one before; about memory speed). A hardware CRC32C was measured no faster here and keeps only 32
// bits per lane. Values are only compared within a run.
// On x86-64, blocks of 1 KB and more run 32 lanes, folded into the first eight by the same steps: what AVX-512
// (../avx512.c, the same values) needs to keep several registers going.
//
// tex_hash_sample: the change detector for textures not seen changing: the same 4096 strided places as before, but
// 8 bytes at each (more of the data seen) in four chains (the old byte-at-a-time chain waited on each multiply);
// textures up to 64 KB are hashed in full instead, which is quicker than the old 4096-step sample and misses nothing.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../avx512.h"

#define TEX_HASH_MUL 0x100000001B3ull
#ifdef __x86_64__
#define TEX_HASH_LANES 32
#define TEX_HASH_WIDE 1024  // bytes from which all lanes are used
#else
#define TEX_HASH_LANES 8
#endif
#define TEX_HASH_LANE_STEP 0xD6E8FEB86659FD93ull  // (added to the first eight lanes' seeds for each eight after them)
static const uint64_t tex_hash_seed[8] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull,
                                          0x85EBCA77C2B2AE63ull, 0xFF51AFD7ED558CCDull, 0xC4CEB9FE1A85EC53ull, 0x94D049BB133111EBull};
// The first eight lanes folded, and the bytes from i on (under 64)
static inline uint64_t tex_hash_end(const uint64_t h[8], const uint8_t *p, uint64_t i, uint64_t n) {
    uint64_t r = 0;
    for (int k = 0; k < 8; k++) {
        r = (r ^ h[k]) * 0x9E3779B97F4A7C15ull;
        r ^= r >> 32;
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        r = (r ^ v) * TEX_HASH_MUL;
        r ^= r >> 29;
    }
    for (; i < n; i++) r = (r ^ p[i]) * TEX_HASH_MUL;
    return r ^ (r >> 31);
}
static inline void tex_hash_block(uint64_t h[8], const void *block) {
    uint64_t v[8];
    memcpy(v, block, 64);
    for (int k = 0; k < 8; k++) {
        h[k] = (h[k] ^ v[k]) * TEX_HASH_MUL;
        h[k] ^= h[k] >> 29;
    }
}
static inline uint64_t tex_hash_plain(const uint8_t *p, uint64_t n) {
    uint64_t h[TEX_HASH_LANES], i = 0;
    memcpy(h, tex_hash_seed, sizeof tex_hash_seed);
    h[0] ^= n;
#ifdef TEX_HASH_WIDE
    if (n >= TEX_HASH_WIDE) {
        for (int k = 8; k < TEX_HASH_LANES; k++) h[k] = tex_hash_seed[k & 7] + (uint64_t)(k >> 3) * TEX_HASH_LANE_STEP;
        for (; i + 256 <= n; i += 256)
            for (int k = 0; k < 4; k++) tex_hash_block(h + 8 * k, p + i + 64 * k);
        for (int k = 1; k < 4; k++) tex_hash_block(h, h + 8 * k);
    }
#endif
    for (; i + 64 <= n; i += 64) tex_hash_block(h, p + i);
    return tex_hash_end(h, p, i, n);
}
static inline uint64_t tex_hash_full(const uint8_t *p, uint64_t n) { return avx512_on() ? avx512_hash(p, n) : tex_hash_plain(p, n); }

static inline uint64_t tex_hash_sample(const uint8_t *p, uint64_t n) {
    if (n <= 65536) return tex_hash_full(p, n);
    uint64_t step = n / 4096;  // (>= 16 here)
    uint64_t a = 1469598103934665603ull ^ n, b = 0xC2B2AE3D27D4EB4Full, c = 0x165667B19E3779F9ull, d = 0x27D4EB2F165667C5ull;
    uint64_t i = 0;
    for (; i + 3 * step + 8 <= n; i += 4 * step) {
        uint64_t v0, v1, v2, v3;
        memcpy(&v0, p + i, 8);
        memcpy(&v1, p + i + step, 8);
        memcpy(&v2, p + i + 2 * step, 8);
        memcpy(&v3, p + i + 3 * step, 8);
        a = (a ^ v0) * 1099511628211ull;
        b = (b ^ v1) * 1099511628211ull;
        c = (c ^ v2) * 1099511628211ull;
        d = (d ^ v3) * 1099511628211ull;
    }
    for (; i < n; i += step) {  // (the last few places; the very end byte by byte)
        if (i + 8 <= n) {
            uint64_t v;
            memcpy(&v, p + i, 8);
            a = (a ^ v) * 1099511628211ull;
        } else
            for (uint64_t j = i; j < n; j++) a = (a ^ p[j]) * 1099511628211ull;
    }
    uint64_t r = a;
    r = (r ^ (r >> 29)) * 0x9E3779B97F4A7C15ull ^ b;
    r = (r ^ (r >> 29)) * 0x9E3779B97F4A7C15ull ^ c;
    r = (r ^ (r >> 29)) * 0x9E3779B97F4A7C15ull ^ d;
    return r ^ (r >> 31);
}

// LARECOMP_TEX_FASTHASH (default on)
static inline int tex_fast_hash(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("LARECOMP_TEX_FASTHASH"); on = !e || atoi(e) != 0; }
    return on;
}
