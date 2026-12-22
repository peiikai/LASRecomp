// The glyph sheet at twice the size (runtime/sharp_text.c): places, limits, the check against the game's bitmap, what
// the renderer gets, and which textures are a pane's own.
#include <stdint.h>
#include <stdio.h>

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
#include "../runtime/sharp_text.c"

#undef NDEBUG
#include <assert.h>

enum { W = 256, H = 256, SIZE = 42, ASCENT = 45 };
static uint8_t copy[W * S * H * S], sheet[W * H];

static uint8_t *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *d = malloc((size_t)n);
    assert(d && fread(d, 1, (size_t)n, f) == (size_t)n);
    fclose(f);
    return d;
}

// The bitmap the game would have for a character, and where it is from the pen. lower: how many pixels its hinting takes
// off the height (about 1.1 for round letters, whose tops are then as high as straight ones, or lower).
static SharpGlyph hinted_glyph(const stbtt_fontinfo *f, uint32_t code, int x, int y, uint8_t *px, float lower) {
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
static int draw(const stbtt_fontinfo *f, const SharpGlyph *g, const uint8_t *px, uint32_t rows[2]) {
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
static void whole(const stbtt_fontinfo *f, const SharpGlyph *g, bool exact) {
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
static int characters(const stbtt_fontinfo *font, const uint32_t (*ranges)[2], int n) {
    static uint8_t px[128 * 128], low[128 * 128], part[128 * 128];
    uint32_t rows[2];
    int tried = 0;
    for (int r = 0; r < n; r++)
        for (uint32_t code = ranges[r][0]; code < ranges[r][1]; code++) {
            if (!stbtt_FindGlyphIndex(font, (int)code)) continue;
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

struct Taken { int calls; uint32_t x, y, w, h; };
static void taken(void *ctx, const uint8_t *p, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    struct Taken *t = ctx;
    put(&(SharpPlace){x, y, w, h, (uint8_t *)p});
    *t = (struct Taken){t->calls + 1, x, y, w, h};
}

int main(int argc, char **argv) {
    assert(argc == 3);
    stbtt_fontinfo font, japanese;
    uint8_t *file = read_file(argv[1]), *file2 = read_file(argv[2]);
    assert(stbtt_InitFont(&font, file, 0) && stbtt_InitFont(&japanese, file2, 0));
    static const uint32_t latin[][2] = {{0x21, 0x7F}, {0xA1, 0x180}, {0x391, 0x3CA}, {0x400, 0x460}};
    static const uint32_t kana[][2] = {{0x21, 0x7F}, {0x3041, 0x3097}, {0x30A1, 0x30FB}, {0x4E00, 0x4F00}, {0x9F00, 0x9FA0}};
    assert(characters(&font, latin, 4) > 450 && characters(&japanese, kana, 5) > 300);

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
    assert(!stbtt_FindGlyphIndex(&font, 0xE0FF));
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
    faces[0].info = font; faces[0].ok = true; nfaces = 1;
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
