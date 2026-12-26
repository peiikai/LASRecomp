// AVX-512 versions of the runtime's busiest loops over memory (avx512.h).
#include "avx512.h"

#ifdef __x86_64__
#include <immintrin.h>
#include <stdlib.h>

#include "nvn/tex_hash.h"

// Each function is built for AVX-512 on its own; nothing else in the app is.
#define AVX512 __attribute__((target("avx512f,avx512bw,avx512dq,avx512vl,bmi,bmi2,popcnt")))

bool g_avx512;

// VBMI2 isn't used: it tells the CPUs worth it (Intel from Ice Lake, AMD from Zen 4) from the first ones with AVX-512
// (Skylake-X, Cascade Lake), which lower their clock for 512-bit work - for these short loops between other code a loss.
// (__builtin_cpu_supports: also whether the OS keeps the registers.)
__attribute__((constructor)) static void avx512_init(void) {
    const char *e = getenv("LARECOMP_AVX512");
    if (e && !atoi(e)) return;
    __builtin_cpu_init();
    g_avx512 = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
               __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vbmi2") && __builtin_cpu_supports("bmi2");
}

// The first n bytes of a register (n < 64)
AVX512 static inline __mmask64 first_bytes(uint64_t n) { return _bzhi_u64(~0ull, (uint32_t)n); }

// ---- tex_hash_full
AVX512 static inline __m512i hash_step(__m512i h, __m512i v) {
    h = _mm512_mullo_epi64(_mm512_xor_si512(h, v), _mm512_set1_epi64((long long)TEX_HASH_MUL));
    return _mm512_xor_si512(h, _mm512_srli_epi64(h, 29));
}
AVX512 uint64_t avx512_hash(const uint8_t *p, uint64_t n) {
    uint64_t s[8], i = 0;
    const __m512i seed = _mm512_loadu_si512(tex_hash_seed), step = _mm512_set1_epi64((long long)TEX_HASH_LANE_STEP);
    __m512i h = _mm512_xor_si512(seed, _mm512_zextsi128_si512(_mm_cvtsi64_si128((long long)n)));
    if (n >= TEX_HASH_WIDE) {  // (four registers: one waits on its own multiply, 15 cycles on Intel)
        __m512i h1 = _mm512_add_epi64(seed, step), h2 = _mm512_add_epi64(h1, step), h3 = _mm512_add_epi64(h2, step);
        for (; i + 256 <= n; i += 256) {
            h = hash_step(h, _mm512_loadu_si512(p + i));
            h1 = hash_step(h1, _mm512_loadu_si512(p + i + 64));
            h2 = hash_step(h2, _mm512_loadu_si512(p + i + 128));
            h3 = hash_step(h3, _mm512_loadu_si512(p + i + 192));
        }
        h = hash_step(hash_step(hash_step(h, h1), h2), h3);
    }
    for (; i + 64 <= n; i += 64) h = hash_step(h, _mm512_loadu_si512(p + i));
    _mm512_storeu_si512(s, h);
    return tex_hash_end(s, p, i, n);
}

// ---- memcmp
AVX512 bool avx512_same(const void *pa, const void *pb, uint64_t n) {
    const uint8_t *a = pa, *b = pb;
    uint64_t i = 0;
    for (; i + 256 <= n; i += 256) {
        __m512i x = _mm512_xor_si512(_mm512_loadu_si512(a + i), _mm512_loadu_si512(b + i));
        __m512i y = _mm512_xor_si512(_mm512_loadu_si512(a + i + 64), _mm512_loadu_si512(b + i + 64));
        // (0xF6: first | (second ^ third))
        x = _mm512_ternarylogic_epi64(x, _mm512_loadu_si512(a + i + 128), _mm512_loadu_si512(b + i + 128), 0xF6);
        y = _mm512_ternarylogic_epi64(y, _mm512_loadu_si512(a + i + 192), _mm512_loadu_si512(b + i + 192), 0xF6);
        x = _mm512_or_si512(x, y);
        if (_mm512_test_epi64_mask(x, x)) return false;
    }
    for (; i + 64 <= n; i += 64)
        if (_mm512_cmpneq_epi64_mask(_mm512_loadu_si512(a + i), _mm512_loadu_si512(b + i))) return false;
    if (i == n) return true;
    __mmask64 m = first_bytes(n - i);
    return !_mm512_mask_cmpneq_epi8_mask(m, _mm512_maskz_loadu_epi8(m, a + i), _mm512_maskz_loadu_epi8(m, b + i));
}

// ---- rs_merge_words: only the words taken are stored, as in the plain loop (the game may be writing the others)
AVX512 uint64_t avx512_merge_words(uint8_t *o, const uint8_t *c, const uint8_t *p, uint64_t size) {
    uint64_t n = 0, i = 0;
    for (; i + 4 <= size; i += 64) {
        uint64_t left = (size - i) / 4;
        __mmask16 in = left >= 16 ? 0xFFFF : (__mmask16)((1u << left) - 1);
        __m512i vc = _mm512_maskz_loadu_epi32(in, c + i), vp = _mm512_maskz_loadu_epi32(in, p + i);
        __mmask16 m = _mm512_mask_cmpneq_epi32_mask(in, vc, vp);
        if (!m) continue;
        m = _mm512_mask_cmpeq_epi32_mask(m, _mm512_maskz_loadu_epi32(in, o + i), vp);
        if (!m) continue;
        _mm512_mask_storeu_epi32(o + i, m, vc);
        n += 4 * (uint64_t)_mm_popcnt_u32(m);
    }
    for (i = size & ~3ull; i < size; i++) if (c[i] != p[i] && o[i] == p[i]) { o[i] = c[i]; n++; }
    return n;
}

// ---- max_index_of
AVX512 uint32_t avx512_max_index(const void *idx, int bytes, uint32_t n, uint32_t restart) {
    __m512i m = _mm512_setzero_si512();
    uint32_t i = 0;
    if (bytes == 2) {
        const uint16_t *s = idx;
        const __m512i r = _mm512_set1_epi16((short)restart);
        for (; i < n; i += 32) {
            __mmask32 in = n - i >= 32 ? 0xFFFFFFFFu : (1u << (n - i)) - 1;
            __m512i v = _mm512_maskz_loadu_epi16(in, s + i);
            m = _mm512_mask_max_epu16(m, _mm512_cmpneq_epi16_mask(v, r), m, v);
            if (n - i < 32) break;
        }
        m = _mm512_max_epu32(_mm512_and_si512(m, _mm512_set1_epi32(0xFFFF)), _mm512_srli_epi32(m, 16));
    } else {
        const uint32_t *s = idx;
        const __m512i r = _mm512_set1_epi32((int)restart);
        for (; i < n; i += 16) {
            __mmask16 in = n - i >= 16 ? 0xFFFF : (__mmask16)((1u << (n - i)) - 1);
            __m512i v = _mm512_maskz_loadu_epi32(in, s + i);
            m = _mm512_mask_max_epu32(m, _mm512_cmpneq_epi32_mask(v, r), m, v);
            if (n - i < 16) break;
        }
    }
    return _mm512_reduce_max_epu32(m);
}

// ---- tegra_deswizzle
// A GOB (64 bytes x 8 rows) holds two rows in the 16-byte quarters of a 64-byte line: the left half of both rows in one
// line, the right half in the line 256 bytes on. So two rows of 64 bytes come out of two loads and two shuffles.
AVX512 void avx512_deswizzle(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb,
                             uint32_t bh_log2, uint32_t bd_log2) {
    uint32_t row = wb * bpb, gobs = (row + 63) / 64, gob_rows = 8u << bh_log2;
    uint64_t block_rows = (hb + gob_rows - 1) / gob_rows, block = 512ull << (bh_log2 + bd_log2);
    __mmask64 last = row & 63 ? first_bytes(row & 63) : ~0ull;
    for (uint32_t z = 0; z < d; z++) {
        uint64_t slice = (uint64_t)(z >> bd_log2) * block_rows, z_in = (uint64_t)(z & ((1u << bd_log2) - 1)) << bh_log2;
        for (uint32_t y = 0; y < hb; y += 2) {
            uint32_t gy = y >> 3;
            const uint8_t *s = src + (slice + (gy >> bh_log2)) * gobs * block + (z_in | (gy & ((1u << bh_log2) - 1))) * 512 +
                               ((y & 7) >> 1) * 64;
            uint8_t *o = dst + ((uint64_t)z * hb + y) * row;
            bool two = y + 1 < hb;
            for (uint32_t x = 0; x < gobs; x++, s += block, o += 64) {
                __mmask64 m = x + 1 < gobs ? ~0ull : last;
                __m512i a = _mm512_loadu_si512(s), b = _mm512_loadu_si512(s + 256);
                _mm512_mask_storeu_epi8(o, m, _mm512_shuffle_i64x2(a, b, 0x88));
                if (two) _mm512_mask_storeu_epi8(o + row, m, _mm512_shuffle_i64x2(a, b, 0xDD));
            }
        }
    }
}
#endif
