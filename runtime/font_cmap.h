// Which characters a font file has: the fonts the game is given (hle/pl.c) and one that comes with Arabic text
// (arabic_text.cpp).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// The glyph the font maps this character to, 0 for none (its cmap: format 4 or 12 subtables, Unicode
// encodings; a collection: face 0)
static inline uint32_t font_glyph(const uint8_t *f, size_t len, uint32_t cp) {
    if (len < 16) return 0;
    size_t dir = memcmp(f, "ttcf", 4) ? 0 : be32(f + 12);
    if (dir + 12 > len) return 0;
    uint32_t nt = (uint32_t)f[dir + 4] << 8 | f[dir + 5], cmap = 0, cmap_len = 0;
    for (uint32_t i = 0; i < nt && dir + 12 + 16 * (i + 1) <= len; i++) {
        const uint8_t *e = f + dir + 12 + 16 * i;
        if (!memcmp(e, "cmap", 4)) { cmap = be32(e + 8); cmap_len = be32(e + 12); }
    }
    if (!cmap || (size_t)cmap + cmap_len > len || cmap_len < 4) return 0;
    const uint8_t *c = f + cmap, *end = f + cmap + cmap_len;
    uint32_t ns = (uint32_t)c[2] << 8 | c[3];
    for (uint32_t i = 0; i < ns && c + 4 + 8 * (i + 1) <= end; i++) {
        uint32_t plat = (uint32_t)c[4 + 8 * i] << 8 | c[5 + 8 * i], enc = (uint32_t)c[6 + 8 * i] << 8 | c[7 + 8 * i];
        if (!(plat == 0 || (plat == 3 && (enc == 1 || enc == 10)))) continue;  // (Unicode subtables only)
        const uint8_t *t = c + be32(c + 8 + 8 * i);
        if (t + 4 > end) continue;
        uint32_t fmt = (uint32_t)t[0] << 8 | t[1];
        if (fmt == 4 && cp <= 0xFFFF && t + 14 <= end) {
            uint32_t segs = ((uint32_t)t[6] << 8 | t[7]) / 2;
            const uint8_t *ends = t + 14, *starts = ends + 2 * segs + 2, *deltas = starts + 2 * segs, *ranges = deltas + 2 * segs;
            if (ranges + 2 * segs > end) continue;
            for (uint32_t k = 0; k < segs; k++) {
                uint32_t e = (uint32_t)ends[2 * k] << 8 | ends[2 * k + 1], st = (uint32_t)starts[2 * k] << 8 | starts[2 * k + 1];
                if (cp > e) continue;
                if (cp < st) break;
                uint32_t ro = (uint32_t)ranges[2 * k] << 8 | ranges[2 * k + 1], d = (uint32_t)deltas[2 * k] << 8 | deltas[2 * k + 1];
                if (!ro) return (cp + d) & 0xFFFF;
                const uint8_t *g = ranges + 2 * k + ro + 2 * (cp - st);
                return g + 2 <= end ? (((uint32_t)g[0] << 8 | g[1]) + (g[0] | g[1] ? d : 0)) & 0xFFFF : 0;
            }
        } else if (fmt == 12 && t + 16 <= end) {
            uint32_t ng = be32(t + 12);
            for (uint32_t k = 0; k < ng && t + 16 + 12 * (k + 1) <= end; k++) {
                const uint8_t *gr = t + 16 + 12 * k;
                if (cp >= be32(gr) && cp <= be32(gr + 4)) return be32(gr + 8) + (cp - be32(gr));
            }
        }
    }
    return 0;
}
static inline bool font_has(const uint8_t *f, size_t len, uint32_t cp) { return font_glyph(f, len, cp) != 0; }

// The characters the game counts on in every font it's given: a space and "□" (U+25A1), its box for a missing
// character - it looks the box's glyph up at startup without checking for none, and crashed on a PC whose Yu Gothic
// lacked it (issue #45). A substitute without them is passed over for the next one.
static inline bool font_usable(const uint8_t *f, size_t len) { return font_has(f, len, 0x20) && font_has(f, len, 0x25A1); }
