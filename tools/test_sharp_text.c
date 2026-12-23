// The glyph sheet at twice the size (runtime/sharp_text.c): places, limits, the check against the game's bitmap, what
// the renderer gets, damaged fonts, and which textures are a pane's own.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SHARP_TEXT_TEST
#define LOG(...) ((void)0)
#define GA(name) TEST_##name
#define TEST_PANE_SHADOW_TEXTURE_LR 0x1001
#define TEST_PANE_CAPTURE_TEXTURE_LR 0x1002
#define TEST_PANE_CAPTURE_RESULT_LR 0x1003
#define LD8(a) (*(const uint8_t *)(uintptr_t)(a))
#define LD64(a) (*(const uint64_t *)(uintptr_t)(a))
static uint64_t guest[64];
#define GUEST_LO ((uint64_t)(uintptr_t)guest)
#define GUEST_HI ((uint64_t)(uintptr_t)(guest + 64))
// What the guest writes while a glyph is drawn: stb_truetype gets memory for an outline in the middle of reading it.
static struct { uint8_t *at; const void *bytes; size_t n; } meanwhile;
static void *stb_malloc(size_t n) {
    if (meanwhile.n) memcpy(meanwhile.at, meanwhile.bytes, meanwhile.n);
    return malloc(n);
}
#define STBTT_malloc(n, u) ((void)(u), stb_malloc(n))
#define STBTT_free(p, u) ((void)(u), free(p))
#ifdef __clang__  // (stb_truetype on a damaged font: bytes shifted into the sign bit, coordinates too large for their type)
#pragma clang attribute push(__attribute__((no_sanitize("shift", "float-cast-overflow"))), apply_to = function)
#endif
#include "../runtime/sharp_text.c"
#ifdef __clang__
#pragma clang attribute pop
#endif

#undef NDEBUG
#include <assert.h>

enum { W = 256, H = 256, SIZE = 42, ASCENT = 45 };
static uint8_t copy[W * S * H * S], sheet[W * H];

static uint8_t *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *d = malloc((size_t)n);
    assert(d && fread(d, 1, (size_t)n, f) == (size_t)n);
    fclose(f);
    *size = (size_t)n;
    return d;
}

// The bitmap the game would have for a character, and where it is from the pen. lower: how many pixels its hinting takes
// off the height (about 1.1 for round letters, whose tops are then as high as straight ones, or lower).
static SharpGlyph hinted_glyph(const SharpFont *font, uint32_t code, int x, int y, uint8_t *px, float lower) {
    const stbtt_fontinfo *f = &font->info;
    int g = stbtt_FindGlyphIndex(f, (int)code), x0, y0, x1, y1;
    float scale = stbtt_ScaleForMappingEmToPixels(f, SIZE), sy = scale;
    if (stbtt_GetGlyphBox(f, g, &x0, &y0, &x1, &y1) && lower > 0) sy *= 1 - lower / ((float)(y1 > -y0 ? y1 : -y0) * scale);
    stbtt_GetGlyphBitmapBox(f, g, scale, sy, &x0, &y0, &x1, &y1);
    assert(x1 - x0 <= 128 && y1 - y0 <= 128);
    memset(px, 0, 128 * 128);
    stbtt_MakeGlyphBitmap(f, px, x1 - x0, y1 - y0, x1 - x0, scale, sy, g);
    return (SharpGlyph){.code = code, .size = SIZE, .x = (uint16_t)x, .y = (uint16_t)y, .left = (int16_t)x0, .top = (int16_t)-y0,
                        .ascent = ASCENT, .w = (int16_t)(x1 - x0), .h = (int16_t)(y1 - y0)};
}

static void put(const SharpPlace *r) {
    assert(r->x + r->w <= W * S && r->y + r->h <= H * S);
    for (uint32_t y = 0; y < r->h; y++) memcpy(copy + (size_t)(r->y + y) * W * S + r->x, r->pixels + (size_t)y * r->w, r->w);
}
static int draw(const SharpFont *f, const SharpGlyph *g, const uint8_t *px, uint32_t rows[2]) {
    SharpPlace r;
    int how = sharp_text_draw(&r, W, H, f, g, px);
    assert((how == SHARP_GLYPH_NONE) == !r.pixels);
    rows[0] = r.y;
    rows[1] = r.y + r.h;
    if (r.pixels) put(&r);
    free(r.pixels);
    return how;
}

static int in_copy(int x, int y) { return copy[(size_t)(H * S - 1 - y) * W * S + x]; }  // y: as the game counts

// Everything outside [x0, x1) x [y0, y1) still has the fill
static void untouched(int fill, int x0, int y0, int x1, int y1) {
    for (int y = 0; y < H * S; y++)
        for (int x = 0; x < W * S; x++)
            if (x < x0 || x >= x1 || y < y0 || y >= y1) assert(in_copy(x, y) == fill);
}

// The bitmap without its outermost pixels on some sides: hinting moves edges, and the game's box goes with them.
static SharpGlyph cropped(SharpGlyph g, const uint8_t *from, int left, int top, int right, int bottom, uint8_t *px) {
    SharpGlyph c = g;
    c.w -= left + right;
    c.h -= top + bottom;
    c.left += left;
    c.top -= top;
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) px[y * c.w + x] = from[(y + top) * g.w + x + left];
    return c;
}

// How long the outermost column with ink is: of an image, and of a glyph in the copy
static int side(const uint8_t *px, int w, int h, int x) {
    int n = 0;
    for (int step = x ? -1 : 1; !n; x += step)
        for (int y = 0; y < h; y++) n += px[y * w + x] >= 128;
    return n;
}
static int edge(const SharpGlyph *g, bool last) {
    int w = (g->w + 2) * S, h = (ASCENT - g->top + g->h + 2) * S;
    uint8_t *px = malloc((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) px[y * w + x] = (uint8_t)in_copy(g->x * S + (last ? w - 1 - x : x), g->y * S + y);
    int n = side(px, w, h, 0);
    free(px);
    return n;
}

// A glyph in the copy against its whole outline. exact: the same pixels. Otherwise it was made to fit, by a pixel at
// most, and a round letter still has a round side: a straight cut would leave a long edge.
static void whole(const SharpFont *font, const SharpGlyph *g, bool exact) {
    const stbtt_fontinfo *f = &font->info;
    int gi = stbtt_FindGlyphIndex(f, (int)g->code), a0, b0, a1, b1;
    float scale = stbtt_ScaleForMappingEmToPixels(f, SIZE * S);
    stbtt_GetGlyphBitmapBox(f, gi, scale, scale, &a0, &b0, &a1, &b1);
    int w = a1 - a0, h = b1 - b0, pen = (g->x + 1 - g->left) * S, base = (g->y + ASCENT) * S;
    uint8_t *big = calloc((size_t)w * h, 1);
    stbtt_MakeGlyphBitmap(f, big, w, h, w, scale, scale, gi);
    long want = 0, got = 0;
    for (int i = 0; i < w * h; i++) want += big[i];
    for (int y = g->y * S; y < (g->y + ASCENT - g->top + g->h + 2) * S; y++)
        for (int x = g->x * S; x < (g->x + g->w + 2) * S; x++) {
            int X = x - pen - a0, Y = y - base - b0, there = X >= 0 && Y >= 0 && X < w && Y < h ? big[Y * w + X] : 0;
            got += in_copy(x, y);
            if (exact) assert(in_copy(x, y) == there);
        }
    if (exact) assert(got == want);
    else {
        assert(got * (w - 2) >= want * (w - 3.5));
        if (g->code < 0x7F && strchr("OQCGoecdqbp", (int)g->code)) {
            // (a round side's last column has up to a fifth of the height, by where the pixels fall; a cut one two fifths)
            int l = side(big, w, h, 0), r = side(big, w, h, w - 1);
            assert(edge(g, false) <= (l + 2 > h / 4 ? l + 2 : h / 4) && edge(g, true) <= (r + 2 > h / 4 ? r + 2 : h / 4));
        }
    }
    free(big);
}

// Every character of some ranges, from the bitmap the game would have, and from ones its hinting made smaller
static int characters(const SharpFont *font, const uint32_t (*ranges)[2], int n) {
    static uint8_t px[128 * 128], low[128 * 128], part[128 * 128];
    uint32_t rows[2];
    int tried = 0;
    for (int r = 0; r < n; r++)
        for (uint32_t code = ranges[r][0]; code < ranges[r][1]; code++) {
            if (!stbtt_FindGlyphIndex(&font->info, (int)code)) continue;
            SharpGlyph g = hinted_glyph(font, code, 60, 70, px, 0);
            if (!g.w || !g.h) continue;
            tried++;
            // The whole bitmap, then lower ones, and without its first or last row: no pixel of the outline may be missing.
            for (int k = 0; k < 5; k++) {
                if (k && g.h < 9) continue;  // (a dash or dot is not much more than those rows)
                SharpGlyph c = hinted_glyph(font, code, 60, 70, low, k == 1 ? 0.5f : k == 2 ? 1.2f : 0);
                if (k >= 3) c = cropped(g, px, 0, k == 3, 0, k == 4, part);
                memset(copy, 7, sizeof copy);
                int y1 = (70 + ASCENT - c.top + c.h + 2) * S;
                assert(draw(font, &c, k < 3 ? low : part, rows) == SHARP_GLYPH_OUTLINE);
                whole(font, &c, true);
                untouched(7, 60 * S, 70 * S, (60 + c.w + 2) * S, y1);
                assert(rows[0] == (uint32_t)(H * S - y1) && rows[1] == (H - 70) * S);
            }
            // without its first or last column: up to half a pixel less room than the outline needs
            for (int k = 1; k < 3; k++) {
                SharpGlyph c = cropped(g, px, k & 1, 0, k >> 1, 0, part);
                memset(copy, 7, sizeof copy);
                if (c.w < 1) continue;
                if (draw(font, &c, part, rows) != SHARP_GLYPH_OUTLINE) { assert(c.w < 12); continue; }
                untouched(7, 60 * S, 70 * S, (60 + c.w + 2) * S, (70 + ASCENT - c.top + c.h + 2) * S);
                whole(font, &c, false);
            }
        }
    return tried;
}

// The game's own part: a glyph's bitmap in its sheet
static void in_sheet(const SharpGlyph *g, const uint8_t *px) {
    for (int y = 0; y < g->h; y++) memcpy(sheet + (H - 1 - (g->y + g->ascent - g->top + y)) * W + g->x + 1, px + y * g->w, (size_t)g->w);
}

// ---- damaged fonts: the game's bitmap or an outline, and no read outside the file (run with a sanitizer)
static void set16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint8_t *glyph_data(const SharpFont *f, uint32_t code) {
    return f->info.data + stbtt__GetGlyfOffset(&f->info, stbtt_FindGlyphIndex(&f->info, (int)code));
}
// Draws a character from a font where n bytes at `at` are others
static int with(SharpFont *f, uint32_t code, uint8_t *at, const void *bytes, size_t n) {
    static uint8_t px[128 * 128], was[64];
    uint32_t rows[2];
    SharpGlyph g = hinted_glyph(f, code, 60, 70, px, 0);
    assert(n <= sizeof was && draw(f, &g, px, rows) == SHARP_GLYPH_OUTLINE);
    memcpy(was, at, n);
    memcpy(at, bytes, n);
    int how = draw(f, &g, px, rows);
    memcpy(at, was, n);
    return how;
}
// The same outline as before when the font changes while the glyph is drawn (run with a sanitizer)
static void changing(SharpFont *f, const SharpGlyph *g, const uint8_t *px, uint8_t *at, const void *bytes, size_t n) {
    static uint8_t before[sizeof copy];
    uint8_t *was = malloc(n);
    uint32_t rows[2];
    memset(copy, 0, sizeof copy);
    assert(draw(f, g, px, rows) == SHARP_GLYPH_OUTLINE);
    memcpy(before, copy, sizeof copy);
    memset(copy, 0, sizeof copy);
    assert(memcmp(at, bytes, n));
    memcpy(was, at, n);
    meanwhile.at = at; meanwhile.bytes = bytes; meanwhile.n = n;
    assert(draw(f, g, px, rows) == SHARP_GLYPH_OUTLINE && !memcmp(copy, before, sizeof copy) && !memcmp(at, bytes, n));
    meanwhile.n = 0;
    memcpy(at, was, n);
    free(was);
}
static void damaged(const uint8_t *file, size_t size) {
    static const uint32_t some[] = {'A', 'j', '@', 0xC5, 0xE9, 0x15E, 0x3A9, 0x416};
    enum { N = sizeof some / sizeof *some };
    static uint8_t px[N][128 * 128];
    SharpGlyph g[N];
    uint32_t rows[2];
    uint8_t *data = malloc(size), b[64];
    memcpy(data, file, size);
    SharpFont f;
    assert(open_font(&f, data, size));
    for (int i = 0; i < N; i++) g[i] = hinted_glyph(&f, some[i], 60, 70, px[i], 0);

    // one thing at a time
    uint8_t *a = glyph_data(&f, 'A'), *e = glyph_data(&f, 0xE9), *map = data + f.info.index_map;
    uint8_t *loca = data + f.info.loca + stbtt_FindGlyphIndex(&f.info, 'A') * 4;
    assert(ttSHORT(a) > 0 && ttSHORT(e) < 0 && f.info.indexToLocFormat == 1);
    memset(b, 0xFF, sizeof b);
    assert(with(&f, 'A', loca, b, 4) == SHARP_GLYPH_ENLARGED);  // nowhere in the file
    assert(with(&f, 'A', loca, "\x7F\xFF\xFF\xFF", 4) == SHARP_GLYPH_ENLARGED);
    assert(with(&f, 'A', a, "\x7F\xFF", 2) == SHARP_GLYPH_ENLARGED);  // too many contours
    assert(with(&f, 'A', a + 10, b, 2) == SHARP_GLYPH_ENLARGED);  // contours that end out of order
    set16(b, ttSHORT(a + 8) / 4);
    assert(with(&f, 'A', a + 8, b, 2) == SHARP_GLYPH_ENLARGED);  // more outline than its box
    set16(b, stbtt_FindGlyphIndex(&f.info, 0xE9));
    assert(with(&f, 0xE9, e + 12, b, 2) == SHARP_GLYPH_ENLARGED);  // a part of itself
    set16(b, ttUSHORT(e + 10) & ~2);
    assert(with(&f, 0xE9, e + 10, b, 2) == SHARP_GLYPH_ENLARGED);  // placed by matching points
    assert(with(&f, 'A', map, "\0\2", 2) == SHARP_GLYPH_ENLARGED);  // a kind of map that isn't supported
    // every point starts a contour: more outline than there is memory for, if the list is read a second time
    for (int i = 0; i < 16; i++) set16(b + 2 * i, i);
    assert(ttSHORT(a) == 2 && ttUSHORT(a + 14) >= 26);
    changing(&f, &g[0], px[0], a + 10, b, 32);
    // a glyph of more parts than are copied, and one of more data
    for (int n = 1200; n <= 9000; n += 7800) {
        uint8_t *end = data + size - 10 - 16 * n;
        int to = (int)(end - data) - f.info.glyf;
        memset(end, 0, (size_t)(10 + 16 * n));
        set16(end, -1);
        for (int i = 0; i < n; i++) {  // ('A' at 0, 0, with a two by two scale of 1)
            uint8_t *one = end + 10 + 16 * i;
            set16(one, i < n - 1 ? 0xA3 : 0x83);
            set16(one + 2, stbtt_FindGlyphIndex(&f.info, 'A'));
            set16(one + 8, 0x4000);
            set16(one + 14, 0x4000);
        }
        int other = stbtt_FindGlyphIndex(&f.info, 'B');
        set16(data + f.info.loca + other * 4, to >> 16);
        set16(data + f.info.loca + other * 4 + 2, to);
        Outline *o = malloc(sizeof *o);
        assert(!copy_outline(o, &f, other));
        free(o);
        memcpy(data, file, size);
    }
    // a glyph at the end of the file that goes on past it, with the box of the real one
    static const struct { int n; uint8_t bytes[26]; } last[] = {
        {5, {0, 1}},                                                     // no box
        {10, {0, 1}}, {10, {0xFF, 0xFF}},                                // no contours, no parts
        {14, {0, 1, [11] = 9}},                                          // no points
        {15, {0, 1, [11] = 9, [14] = 9}},                                // not how often the flags are repeated
        {18, {0, 1, [11] = 3, [14] = 1, 1, 1, 1}},                       // no coordinates
        {15, {0, 1, [14] = 0x30}},                                       // one point off the curve: the next one is read
        {14, {0xFF, 0xFF, [11] = 3, 0, 40}},                             // a part without its place
        {18, {0xFF, 0xFF, [11] = 3, 0xFF, 0xFF}},                        // a part that isn't a glyph
        // placed by matching points: stb_truetype takes those for the next part
        {26, {0xFF, 0xFF, [11] = 0x21, 0, 40, 0, 0x23, 0, 40, 0, 3, 0, 40, 0, 0x23, 0, 40}},
    };
    for (size_t k = 0; k < sizeof last / sizeof *last; k++) {
        uint8_t *end = data + size - last[k].n;
        uint32_t to = (uint32_t)(end - data) - (uint32_t)f.info.glyf;
        uint8_t box[8];
        memcpy(box, a + 2, 8);
        memcpy(end, last[k].bytes, (size_t)last[k].n);
        if (last[k].n >= 10) memcpy(end + 2, box, 8);
        for (int i = 0; i < 4; i++) b[i] = (uint8_t)(to >> (24 - 8 * i));
        assert(with(&f, 'A', loca, b, 4) == SHARP_GLYPH_ENLARGED);
        memcpy(data, file, size);
    }
    // the same for the character map
    static const struct { int n; uint8_t bytes[40]; } maps[] = {
        {16, {0, 4, 0, 0, 0, 0, 0, 8, 0, 8, 0, 2}},                                                           // no segments
        {32, {0, 4, 0, 32, 0, 0, 0, 4, 0, 4, 0, 1, 0, 0, 0, 0x7F, 0xFF, 0xFF, [23] = 0xFF, [29] = 200}},      // a glyph list past it
        {16, {0, 6, 0, 0, 0, 0, 0, 0, 1, 0}}, {16, {0, 0, 1, 6}}, {16, {0, 12, [15] = 9}},                    // no list
        {28, {0, 12, [15] = 1, [23] = 0xFF, 0xFF, 0xFF, 0, 0}},                                               // no such glyph
    };
    for (size_t k = 0; k < sizeof maps / sizeof *maps; k++) {
        SharpFont m = f;
        m.info.index_map = (int)size - maps[k].n;
        memcpy(data + m.info.index_map, maps[k].bytes, (size_t)maps[k].n);
        assert(draw(&m, &g[0], px[0], rows) == SHARP_GLYPH_ENLARGED);
        memcpy(data, file, size);
    }
    uint8_t *collection = malloc(12);
    memcpy(collection, "ttcf\0\1\0\0\0\0\0\1", 12);
    assert(!open_font(&f, collection, 12));
    free(collection);
    assert(open_font(&f, data, size));

    // cut off anywhere
    for (size_t n = 0; n < size; n += n < 2000 ? 13 : size / 200) {
        uint8_t *part = malloc(n ? n : 1);
        memcpy(part, file, n);
        SharpFont cut;
        if (open_font(&cut, part, n))
            for (int i = 0; i < N; i++) assert(draw(&cut, &g[i], px[i], rows) != SHARP_GLYPH_NONE);
        free(part);
    }
    // any bytes changed: in the table directory, the tables the reader uses, or one of the glyphs
    struct { uint8_t *at; uint32_t size; } part[5 + N] = {{data, 12 + 16 * (uint32_t)ttUSHORT(data + 4)}, {data + f.info.head, 54}, {map - 40, 300},
                                                         {data + f.info.loca, 4000}, {data + stbtt__find_table(data, 0, "maxp"), 6}};
    for (int i = 0; i < N; i++) { part[5 + i].at = glyph_data(&f, some[i]); part[5 + i].size = 60; }
    uint32_t seed = 1;
    int outlines = 0;
    for (int k = 0; k < 5000; k++) {
        uint8_t *at[4], was[4];
        for (int i = 0; i < 4; i++) {
            seed = seed * 1664525 + 1013904223;
            int r = (int)(seed >> 8) % (5 + N);
            seed = seed * 1664525 + 1013904223;
            at[i] = part[r].at + (seed >> 8) % part[r].size;
            seed = seed * 1664525 + 1013904223;
            was[i] = *at[i];
            *at[i] = seed >> 30 ? (uint8_t)(seed >> 16) : 0xFF;
        }
        SharpFont bad;
        // (a font damaged after it was opened, too)
        bool ok = open_font(&bad, data, size);
        for (int i = 0; i < N; i++) {
            if (ok) outlines += draw(&bad, &g[i], px[i], rows) == SHARP_GLYPH_OUTLINE;
            assert(draw(&f, &g[i], px[i], rows) != SHARP_GLYPH_NONE);
        }
        for (int i = 3; i >= 0; i--) *at[i] = was[i];
    }
    assert(outlines > 5000 && !memcmp(data, file, size));
    free(data);
}

// ---- CFF outlines: a small font with one glyph, O, for everything the bundled one doesn't have
typedef struct { const uint8_t *p; int n; } Bytes;
#define BYTES(...) (Bytes){(const uint8_t[]){__VA_ARGS__}, (int)sizeof((const uint8_t[]){__VA_ARGS__})}
#define UP(v) 247, (v) - 108  // the number v, 108 to 363, and -v
#define DOWN(v) 251, (v) - 108
#define N1(v) (v) + 139       // -107 to 107
#define OUTER UP(166), UP(134), UP(134), UP(166), UP(166), DOWN(134), UP(134), DOWN(166), \
              DOWN(166), DOWN(134), DOWN(134), DOWN(166), DOWN(166), UP(134), DOWN(134), UP(166), 31
#define INNER N1(-83), N1(-67), N1(67), N1(83), N1(83), N1(67), N1(67), N1(83), \
              N1(83), N1(67), N1(-67), N1(-83), N1(-83), N1(-67), N1(-67), N1(-83), 31
#define SUBR 32, 10           // the first of the glyph's own subroutines, and of those for all
#define GSUBR 32, 29
enum { PLAIN, CID_LIST, CID_RANGES };
typedef struct { int kind; Bytes glyph; int nown; const Bytes *own; int nall; const Bytes *all; } Cff;
static uint8_t *add(uint8_t *to, Bytes b) { memcpy(to, b.p, (size_t)b.n); return to + b.n; }
static uint8_t *add_index(uint8_t *to, int count, const Bytes *b) {
    set16(to, count);
    to += 2;
    if (!count) return to;
    *to++ = 2;
    int at = 1;
    for (int i = 0; i <= count; i++, to += 2) { set16(to, at); if (i < count) at += b[i].n; }
    for (int i = 0; i < count; i++) to = add(to, b[i]);
    return to;
}
static void set_number(uint8_t *to, int64_t v) { *to = 29; set16(to + 1, (int)(v >> 16)); set16(to + 3, (int)v); }
// The font, in memory of just its size
static uint8_t *cff_font(Cff c, size_t *size) {
    static uint8_t d[4096];
    memset(d, 0, sizeof d);
    static const char *const tags[] = {"CFF ", "cmap", "head", "hhea", "hmtx", "maxp"};
    static const int at[] = {600, 108, 140, 200, 240, 250};
    memcpy(d, "OTTO\0\6", 6);
    for (int i = 0; i < 6; i++) { memcpy(d + 12 + 16 * i, tags[i], 4); set16(d + 12 + 16 * i + 10, at[i]); }
    memcpy(d + 108, (const uint8_t[]){0, 0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 12, 0, 6, 0, 12, 0, 0, 0, 'O', 0, 1, 0, 1}, 24);
    set16(d + 140 + 18, 1000);
    set16(d + 250 + 4, 2);
    uint8_t *cff = d + 600, top[24] = {0}, *p = add(cff, BYTES(1, 0, 4, 2));
    p = add_index(p, 1, &BYTES('T'));
    uint8_t *dict = p + 7;
    p = add_index(p, 1, &(Bytes){top, sizeof top});
    p = add_index(p, 0, NULL);
    p = add_index(p, c.nall, c.all);
    set_number(dict, p - cff);
    dict[5] = 17;
    p = add_index(p, 2, (Bytes[]){BYTES(14), c.glyph});
    // (with sets: the glyph has the second one, and the first one's subroutine draws nothing)
    uint8_t *own = p;
    p = add(p, BYTES(N1(2), 19));
    p = add_index(p, c.nown, c.own);
    uint8_t set[2][11];
    for (int i = 0; i < 2; i++) { set_number(set[i], 2); set_number(set[i] + 5, own - cff); set[i][10] = 18; }
    if (c.kind == PLAIN) memcpy(dict + 6, set[1], 11);
    else {
        set_number(set[0] + 5, p - cff);
        p = add(p, BYTES(N1(2), 19));
        p = add_index(p, 1, &BYTES(14));
        set_number(dict + 6, p - cff);
        dict[11] = 12; dict[12] = 36;
        p = add_index(p, 2, (Bytes[]){{set[0], 11}, {set[1], 11}});
        set_number(dict + 13, p - cff);
        dict[18] = 12; dict[19] = 37;
        p = add(p, c.kind == CID_LIST ? BYTES(0, 0, 1) : BYTES(3, 0, 2, 0, 0, 0, 0, 1, 1, 0, 2));
    }
    *size = (size_t)(p - d);
    uint8_t *font = malloc(*size);
    memcpy(font, d, *size);
    return font;
}
static int draw_cff(Cff c, const SharpGlyph *g, const uint8_t *px) {
    size_t size;
    uint32_t rows[2];
    uint8_t *data = cff_font(c, &size);
    SharpFont f;
    assert(open_font(&f, data, size));
    int how = draw(&f, g, px, rows);
    free(data);
    return how;
}
// A CFF font cut off anywhere, and with any bytes changed
static void damaged_cff(const uint8_t *file, size_t size, const uint32_t *some, int n, size_t step, int rounds) {
    static uint8_t px[4][128 * 128];
    SharpGlyph g[4];
    uint32_t rows[2], seed = 1;
    uint8_t *data = malloc(size);
    memcpy(data, file, size);
    SharpFont f, bad;
    assert(n <= 4 && open_font(&f, data, size));
    for (int i = 0; i < n; i++) g[i] = hinted_glyph(&f, some[i], 60, 70, px[i], 0);
    for (size_t cut = 0; cut < size; cut += step) {
        uint8_t *part = malloc(cut ? cut : 1);
        memcpy(part, file, cut);
        if (open_font(&bad, part, cut))
            for (int i = 0; i < n; i++) assert(draw(&bad, &g[i], px[i], rows) != SHARP_GLYPH_NONE);
        free(part);
    }
    // (half of them in the CFF table's first part: the dicts, and where the glyphs and subroutines are)
    size_t cff = stbtt__find_table(data, 0, "CFF "), first = size - cff < 2000 ? size - cff : 2000;
    int outlines = 0;
    for (int k = 0; k < rounds; k++) {
        uint8_t *at[3], was[3];
        for (int i = 0; i < 3; i++) {
            seed = seed * 1664525 + 1013904223;
            at[i] = seed >> 31 ? data + cff + (seed >> 8) % first : data + (seed >> 8) % size;
            seed = seed * 1664525 + 1013904223;
            was[i] = *at[i];
            *at[i] = seed >> 30 ? (uint8_t)(seed >> 16) : 0xFF;
        }
        bool ok = open_font(&bad, data, size);
        for (int i = 0; i < n; i++) {
            if (ok) outlines += draw(&bad, &g[i], px[i], rows) == SHARP_GLYPH_OUTLINE;
            assert(draw(&f, &g[i], px[i], rows) != SHARP_GLYPH_NONE);
        }
        for (int i = 2; i >= 0; i--) *at[i] = was[i];
    }
    assert(outlines > rounds / 10 && !memcmp(data, file, size));
    free(data);
}
static void cff(const uint8_t *file, size_t size) {
    SharpFont f;
    static const uint32_t latin[][2] = {{0x21, 0x7F}};
    assert(open_font(&f, file, size) && f.info.cff.size && characters(&f, latin, 1) > 60);
    damaged_cff(file, size, (const uint32_t[]){'A', 'g', 'O', 'S'}, 4, size / 300, 5000);

    // the same glyph with and without subroutines, and with the second of two sets of them
    Cff c = {PLAIN, BYTES(UP(300), 22, OUTER, UP(150), 4, INNER, 14)};
    static uint8_t px[128 * 128], first[sizeof copy];
    uint32_t rows[2];
    uint8_t *data = cff_font(c, &size);
    assert(open_font(&f, data, size));
    SharpGlyph g = hinted_glyph(&f, 'O', 60, 70, px, 0);
    memset(copy, 0, sizeof copy);
    assert(draw(&f, &g, px, rows) == SHARP_GLYPH_OUTLINE);
    whole(&f, &g, true);
    memcpy(first, copy, sizeof copy);
    free(data);
    // (hints: eight pairs, then one more before a mask of two bytes, which would be operators)
    c.glyph = BYTES(N1(0), N1(9), N1(1), N1(9), N1(1), N1(9), N1(1), N1(9), N1(1), N1(9), N1(1), N1(9), N1(1), N1(9), N1(1), N1(9), 18,
                    N1(0), N1(9), 19, 11, 11, UP(300), 22, SUBR, UP(150), 4, GSUBR, 14);
    c.nown = c.nall = 1;
    c.own = &BYTES(OUTER, 11);
    c.all = &BYTES(INNER, 11);
    for (int kind = PLAIN; kind <= CID_RANGES; kind++) {
        c.kind = kind;
        memset(copy, 0, sizeof copy);
        assert(draw_cff(c, &g, px) == SHARP_GLYPH_OUTLINE && !memcmp(copy, first, sizeof copy));
        data = cff_font(c, &size);
        damaged_cff(data, size, (const uint32_t[]){'O'}, 1, 1, 20000);
        // lines instead of curves, four times as many: more than was counted
        uint8_t *was = memcpy(malloc(size), data, size);
        for (size_t i = 640; i < size - 1; i++) if (data[i] == 31 && data[i + 1] == 11) data[i] = 6;
        assert(open_font(&f, was, size));
        changing(&f, &g, px, was, data, size);
        free(data);
        data = was;
        // the first font of a collection
        uint8_t *collection = malloc(16 + size);
        memcpy(collection, "ttcf\0\1\0\0\0\0\0\1\0\0\0\20", 16);
        memcpy(collection + 16, data, size);
        for (int i = 0; i < 6; i++) set16(collection + 16 + 12 + 16 * i + 10, ttUSHORT(data + 12 + 16 * i + 10) + 16);
        memset(copy, 0, sizeof copy);
        assert(open_font(&f, collection, 16 + size) && draw(&f, &g, px, rows) == SHARP_GLYPH_OUTLINE && !memcmp(copy, first, sizeof copy));
        free(collection);
        free(data);
    }

    // a list that ends past any table
    data = cff_font(c, &size);
    memcpy(data + stbtt__find_table(data, 0, "CFF ") + 4, "\0\1\4\0\0\0\1\x7F\xFF\xFF\xFF", 11);
    assert(!open_font(&f, data, size));
    free(data);
    // glyphs that can't be drawn: the font ends before they do, too many numbers, or a subroutine of itself
    uint8_t many[100], calls[9][61];
    memset(many, N1(1), sizeof many);
    const Bytes glyphs[] = {
        BYTES(UP(300), 22, OUTER), BYTES(UP(300), 22, OUTER, 11), BYTES(10), BYTES(29), BYTES(33, 10), BYTES(28), BYTES(255, 0),
        BYTES(247), BYTES(12), BYTES(12, 35), BYTES(19), BYTES(2), BYTES(31), BYTES(8), BYTES(24), BYTES(25), BYTES(26), BYTES(21),
        {many, sizeof many}, BYTES(SUBR, 14),
    };
    for (size_t k = 0; k < sizeof glyphs / sizeof *glyphs; k++)
        assert(draw_cff((Cff){PLAIN, glyphs[k], 1, &BYTES(SUBR, 11)}, &g, px) == SHARP_GLYPH_ENLARGED);
    // one that would take for good: nine subroutines, each with 30 calls of the next one
    Bytes levels[10];
    for (int l = 0; l < 9; l++) {
        for (int i = 0; i < 60; i += 2) { calls[l][i] = (uint8_t)(33 + l); calls[l][i + 1] = 10; }
        calls[l][60] = 11;
        levels[l] = (Bytes){calls[l], 61};
    }
    levels[9] = BYTES(11);
    c = (Cff){PLAIN, BYTES(UP(300), 22, OUTER, UP(150), 4, INNER, SUBR, 14), 10, levels};
    assert(draw_cff(c, &g, px) == SHARP_GLYPH_ENLARGED);
    // one that takes many seconds, with fewer steps than are allowed: 3072 lines up and down, further right than 16 bits
    // go, so all of them are outside of the glyph's box, and each row of each one goes through the whole width
    uint8_t lines[24 * 6 + 2], twice[2][33], large[] = {28, 0x7F, 0xFF, 22, 28, 10000 >> 8, 10000 & 0xFF, 6, SUBR, 14};
    for (int i = 0; i < 24; i++) {
        uint8_t *to = lines + 6 * i;
        to[0] = to[3] = 28;
        set16(to + 1, i % 2 ? -15000 : 15000);
        set16(to + 4, i % 2 ? -30000 : 30000);
    }
    lines[144] = 5; lines[145] = 11;
    for (int l = 0; l < 2; l++) {
        int n = l ? 32 : 16;
        for (int i = 0; i < n; i += 2) { twice[l][i] = (uint8_t)(33 + l); twice[l][i + 1] = 10; }
        twice[l][n] = 11;
    }
    c = (Cff){PLAIN, {large, sizeof large}, 3, (Bytes[]){{twice[0], 17}, {twice[1], 33}, {lines, sizeof lines}}};
    static uint8_t high[250 * 255];
    memset(high, 0x80, sizeof high);
    g = (SharpGlyph){.code = 'O', .size = 10, .left = 327, .top = 255, .ascent = 455, .w = 250, .h = 255};
    clock_t start = clock();
    assert(draw_cff(c, &g, high) == SHARP_GLYPH_ENLARGED && clock() - start < CLOCKS_PER_SEC);
}

struct Taken { int calls; uint32_t x, y, w, h; };
static void taken(void *ctx, const uint8_t *p, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    struct Taken *t = ctx;
    put(&(SharpPlace){x, y, w, h, (uint8_t *)p});
    *t = (struct Taken){t->calls + 1, x, y, w, h};
}

int main(int argc, char **argv) {
    assert(argc == 4);
    SharpFont font, japanese;
    size_t size, size2;
    uint8_t *file = read_file(argv[1], &size), *file2 = read_file(argv[2], &size2);
    assert(open_font(&font, file, size) && open_font(&japanese, file2, size2));
    static const uint32_t latin[][2] = {{0x21, 0x7F}, {0xA1, 0x180}, {0x391, 0x3CA}, {0x400, 0x460}};
    static const uint32_t kana[][2] = {{0x21, 0x7F}, {0x3041, 0x3097}, {0x30A1, 0x30FB}, {0x4E00, 0x4F00}, {0x9F00, 0x9FA0}};
    assert(characters(&font, latin, 4) > 450 && characters(&japanese, kana, 5) > 300);

    damaged(file, size);
    uint8_t *file3 = read_file(argv[3], &size2);
    cff(file3, size2);
    free(file3);

    static uint8_t px[128 * 128], px2[128 * 128];
    uint32_t rows[2];
    // a place is used again: nothing of the taller glyph before stays below the new one
    SharpGlyph tall = hinted_glyph(&font, 'j', 60, 70, px, 0);
    assert(draw(&font, &tall, px, rows) == SHARP_GLYPH_OUTLINE);
    SharpGlyph small = hinted_glyph(&font, 'i', 60, 70, px, 0);
    assert(draw(&font, &small, px, rows) == SHARP_GLYPH_OUTLINE);
    for (int y = (70 + ASCENT - small.top + small.h) * S; y < (70 + ASCENT - small.top + small.h + 2) * S; y++)
        for (int x = 60 * S; x < (60 + small.w + 2) * S; x++) assert(in_copy(x, y) == 0);
    // no higher than the line: a glyph that is, is made to fit, on its baseline or close to it
    SharpGlyph high = hinted_glyph(&font, 0xC5, 60, 70, px, 0);
    high.ascent = high.top - 1;
    memset(copy, 7, sizeof copy);
    assert(draw(&font, &high, px, rows) == SHARP_GLYPH_OUTLINE && rows[1] == (H - 70) * S);
    untouched(7, 60 * S, 70 * S, (60 + high.w + 2) * S, (70 + high.h + 1) * S);

    // another shape than the game's, no outline for the character, or no font: the game's bitmap, with as much ink
    SharpGlyph g = hinted_glyph(&font, 'A', 60, 70, px, 0);
    assert(!stbtt_FindGlyphIndex(&font.info, 0xE0FF));
    for (int k = 0; k < 3; k++) {
        SharpGlyph o = g;
        if (k < 2) o.code = k ? 0xE0FF : 'i';
        memset(copy, 0, sizeof copy);
        assert(draw(k < 2 ? &font : NULL, &o, px, rows) == SHARP_GLYPH_ENLARGED);
        long low = 0, ink = 0;
        for (int i = 0; i < g.w * g.h; i++) low += px[i];
        for (size_t i = 0; i < sizeof copy; i++) ink += copy[i];
        assert(labs(ink - low * 4) < low);
    }
    // at the sheet's edges, above the place's first row, and outside: nothing past the copy (run with a sanitizer)
    SharpGlyph e = g;
    e.x = (uint16_t)(W - g.w - 2); e.y = H - 5;
    SharpGlyph in = e;
    in.y = 70;
    e.ascent = in.ascent = g.top;  // (ink from the place's first row on)
    memset(copy, 0, sizeof copy);
    assert(draw(&font, &in, px, rows) != SHARP_GLYPH_NONE && draw(&font, &e, px, rows) != SHARP_GLYPH_NONE && rows[0] == 0 && rows[1] == 5 * S);
    for (int y = 0; y < 5 * S; y++)
        for (int x = e.x * S; x < W * S; x++) assert(in_copy(x, (H - 5) * S + y) == in_copy(x, 70 * S + y));
    e = g; e.ascent = (int16_t)(g.top - 9); e.y = 3;  // far above the line: the game's bitmap, from the line's top on
    memset(copy, 7, sizeof copy);
    assert(draw(&font, &e, px, rows) == SHARP_GLYPH_ENLARGED && rows[1] == (H - 3) * S);
    untouched(7, 60 * S, 3 * S, (60 + g.w + 2) * S, (3 - 9 + g.h + 2) * S);
    e = g; e.x = (uint16_t)(W - g.w - 1);
    assert(draw(&font, &e, px, rows) == SHARP_GLYPH_NONE);
    e = g; e.w = e.h = 0;
    assert(draw(&font, &e, px, rows) == SHARP_GLYPH_NONE);

    // The renderer gets every glyph once, and all of them together for a new image.
    struct Taken t = {0};
    assert(!sharp_text_is_sheet(0, 0, 0) && !t.calls);
    uint64_t seen = 0, other = 0;
    sheet_w = W; sheet_h = H;
    atomic_store(&sheet_addr, (uint64_t)(uintptr_t)sheet);
    assert(sharp_text_is_sheet((uintptr_t)sheet, W, H) && !sharp_text_is_sheet((uintptr_t)sheet, W, H / 2) &&
           !sharp_text_is_sheet((uintptr_t)sheet + 1, W, H));
    faces[0].font = font; faces[0].ok = true; nfaces = 1;
    in_sheet(&g, px);
    static uint8_t back[128 * 128];
    read_bitmap(back, sheet, &g);
    assert(!memcmp(back, px, (size_t)g.w * g.h));
    note_glyph(&g, 0);
    SharpGlyph b = hinted_glyph(&font, 'B', 120, 70, px2, 0);
    in_sheet(&b, px2);
    note_glyph(&b, 0);
    memset(copy, 0, sizeof copy);
    assert(sharp_text_update(&seen, taken, &t) && t.calls == 1 && !t.x && !t.y && t.w == W * S && t.h == H * S);
    whole(&font, &g, true);
    whole(&font, &b, true);
    assert(sharp_text_update(&seen, taken, &t) && t.calls == 1);
    note_glyph(&g, 0);
    note_glyph(&b, 0);
    memset(copy, 7, sizeof copy);
    assert(sharp_text_update(&seen, taken, &t) && t.calls == 3 && t.x == 120 * S && t.w == (uint32_t)(b.w + 2) * S);
    whole(&font, &g, true);
    whole(&font, &b, true);
    assert(sharp_text_update(&other, taken, &t) && t.calls == 4 && t.w == W * S);  // (a second image of the sheet)
    assert(sharp_text_update(&other, taken, &t) && sharp_text_update(&seen, taken, &t) && t.calls == 4);
    // one drawn over another's place replaces it, and only it
    SharpGlyph n = hinted_glyph(&font, 'n', 60, 70, px2, 0);
    for (int y = 0; y < H; y++) memset(sheet + y * W + 60, 0, 40);
    in_sheet(&n, px2);
    note_glyph(&n, 0);
    assert(nentries == 2 && entries[0].g.code == 'B' && entries[1].g.code == 'n');
    assert(sharp_text_update(&seen, taken, &t) && t.calls == 5 && t.x == 60 * S);
    assert(sharp_text_update(&other, taken, &t) && t.calls == 6 && t.x == 60 * S);
    whole(&font, &n, true);
    for (int i = 0; i < 2000; i++) {
        SharpGlyph m = {.code = 'x', .size = 4, .x = (uint16_t)(i % 50 * 5), .y = (uint16_t)(i / 50 * 5), .ascent = 3, .top = 3, .w = 3, .h = 3};
        note_glyph(&m, -1);
    }
    other = 0;
    assert(nentries <= 2002 && sharp_text_update(&other, taken, &t) && t.calls == 7);  // (no font: enlarged)
    // a bitmap larger than the renderer's buffer is left out, before it is read (run with a sanitizer)
    static uint8_t large_sheet[1024 * 1024];
    sheet_w = sheet_h = 1024;
    atomic_store(&sheet_addr, (uint64_t)(uintptr_t)large_sheet);
    memset(large_sheet, 0xFF, sizeof large_sheet);
    for (int k = 0; k < 3; k++) {
        SharpGlyph l = {.code = 'x', .size = 400, .x = 8, .y = 8, .ascent = 300, .top = 300, .w = k == 1 ? 40 : 800, .h = k == 2 ? 40 : 800};
        nentries = 0;
        note_glyph(&l, -1);
        assert(nentries == 1 && sharp_text_update(&other, taken, &t) && t.calls == 7);
    }

    // A pane's own texture: by the return addresses in the guest's frames (each: the next frame, then the return address).
    uint64_t at = GUEST_LO, capture = (uint64_t)(uintptr_t)&guest[40];
    for (int i = 0; i < 5; i++) { guest[i * 4 + 1] = at + (uint64_t)(i * 4 + 5) * 8; guest[i * 4 + 2] = 0x500; }
    uint64_t fp = at + 8;
    assert(!sharp_text_pane_texture(fp, 530, 150) && !sharp_text_pane_texture(0, 530, 150) && !sharp_text_pane_texture(at + 9, 530, 150));
    guest[14] = 0x1001;
    assert(sharp_text_pane_texture(fp, 530, 150) && sharp_text_pane_texture(fp, 648, 644) && !sharp_text_pane_texture(fp, 800, 720));
    for (uint64_t lr = 0x1002; lr <= 0x1003; lr++) {
        guest[14] = lr;
        guest[12] = capture;  // (the saved x19)
        guest[40 + 0x60 / 8] = 0;
        assert(sharp_text_pane_texture(fp, 640, 584));
        guest[40 + 0x60 / 8] = 1;  // the game's picture
        assert(!sharp_text_pane_texture(fp, 682, 154));
    }
    // a frame or a capture outside the guest's memory isn't read
    static const uint64_t outside[] = {0, 8, UINT64_MAX - 0x5F};
    for (int k = 0; k < 5; k++) {
        guest[12] = k < 3 ? outside[k] : k == 3 ? GUEST_LO - 0x60 : GUEST_HI - 0x60;
        assert(!sharp_text_pane_texture(fp, 640, 584));
    }
    guest[1] = 0x1002;
    guest[63] = GUEST_HI + 8;
    assert(!sharp_text_pane_texture(at, 640, 584) && !sharp_text_pane_texture(GUEST_HI - 8, 640, 584) &&
           !sharp_text_pane_texture(GUEST_HI, 640, 584) && !sharp_text_pane_texture(at - 8, 640, 584));
    guest[1] = at + 5 * 8;
    guest[14] = 0x500;
    guest[9] = fp;  // (a loop)
    assert(!sharp_text_pane_texture(fp, 530, 150));
    puts("sharp text ok");
    free(file);
    free(file2);
    free(entries);
    return 0;
}
