// See sharp_text.h.
#include "sharp_text.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STBTT_assert(x) ((void)0)  // (they would end the game from the render thread: damaged fonts are found below)
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/imgui/imstb_truetype.h"

#ifndef SHARP_TEXT_TEST  // (tools/test_sharp_text.c has its own)
#include "game_addresses.h"
#include "hle.h"
#endif

enum { S = SHARP_TEXT_SCALE };
enum { MAX_GLYPH = 255 };  // a bitmap's largest width and height

static bool size_ok(const SharpGlyph *g) { return g->w >= 1 && g->h >= 1 && g->w <= MAX_GLYPH && g->h <= MAX_GLYPH; }

// ---- damaged fonts
// stb_truetype reads wherever a font's own numbers point. The fonts come from the game, the system or a language mod, so
// what it is about to read is checked first: a damaged font or glyph has no outline, and the game's bitmap is shown.
struct SharpFont {
    stbtt_fontinfo info;
    uint64_t size;  // what can be read from info.data on
};
enum {
    MAX_POINTS = 20000,  // in a glyph, with those of its parts
    MAX_STEPS = 15000,   // numbers and operators in a CFF glyph, with those of its subroutines
    MAX_EDGES = 20000,   // lines in a glyph, with those that its curves are drawn with
    MAX_WORK = 4000000,  // pixels that they go through
    MAX_DICT = 0xFFFF,   // bytes in a CFF dict
};

static bool has(const SharpFont *f, int64_t at, int64_t n) { return at >= 0 && (uint64_t)at + (uint64_t)n <= f->size; }
static int u16(const SharpFont *f, int64_t at) { return ttUSHORT(f->info.data + at); }

// CFF outlines. stb_truetype's buffers stop at their end, but it takes the table to have 512 MB and adds up offsets
// that may be too large for that. So these read what it will read, in a table that ends with the memory it is in.
static bool read_index(stbtt__buf *b, stbtt__buf *index) {  // stbtt__cff_get_index
    int start = b->cursor, count = (int)stbtt__buf_get16(b);
    if (count) {
        int width = stbtt__buf_get8(b);
        stbtt__buf_skip(b, width * count);
        uint32_t end = stbtt__buf_get(b, width);
        if (!end || end - 1 > (uint32_t)(b->size - b->cursor)) return false;
        stbtt__buf_skip(b, (int)end - 1);
    }
    *index = stbtt__buf_range(b, start, b->cursor - start);
    return true;
}
static stbtt__buf index_item(stbtt__buf index, int i) {  // stbtt__cff_index_get; empty: there is none
    int count = stbtt__cff_index_count(&index), width = stbtt__buf_get8(&index);
    if (i < 0 || i >= count) return stbtt__new_buf(NULL, 0);
    stbtt__buf_skip(&index, i * width);
    uint32_t from = stbtt__buf_get(&index, width), to = stbtt__buf_get(&index, width);
    return stbtt__buf_range(&index, (int)(2 + (uint32_t)((count + 1) * width) + from), (int)(to - from));
}
static bool own_subrs(stbtt__buf cff, stbtt__buf dict, stbtt__buf *subrs) {  // stbtt__get_subrs
    uint32_t at = 0, private[2] = {0, 0};  // size, offset
    *subrs = stbtt__new_buf(NULL, 0);
    if (!dict.size || dict.size > MAX_DICT) return false;
    stbtt__dict_get_ints(&dict, 18, 2, private);
    if (!private[0] || !private[1]) return true;
    if (private[0] > MAX_DICT || private[1] > (uint32_t)cff.size || private[0] > (uint32_t)cff.size - private[1]) return false;
    stbtt__buf b = stbtt__buf_range(&cff, (int)private[1], (int)private[0]);
    stbtt__dict_get_ints(&b, 19, 1, &at);
    if (!at) return true;
    stbtt__buf_seek(&cff, (int)(private[1] + at));
    return read_index(&cff, subrs);
}
static bool open_cff(SharpFont *f, int64_t cff, int64_t cmap) {  // stbtt_InitFont
    stbtt_fontinfo *o = &f->info;
    if (!has(f, cff, 4)) return false;
    uint64_t left = f->size - (uint64_t)cff;
    stbtt__buf b = stbtt__new_buf(o->data + cff, left < 0x3FFFFFFF ? left : 0x3FFFFFFF), names, dicts, strings;
    uint32_t kind = 2, charstrings = 0, fdarray = 0, fdselect = 0;
    o->cff = b;
    stbtt__buf_seek(&b, b.data[2]);  // (the header's size)
    if (!read_index(&b, &names) || !read_index(&b, &dicts) || !read_index(&b, &strings) || !read_index(&b, &o->gsubrs)) return false;
    stbtt__buf dict = index_item(dicts, 0);
    if (!own_subrs(b, dict, &o->subrs)) return false;
    stbtt__dict_get_ints(&dict, 17, 1, &charstrings);
    stbtt__dict_get_ints(&dict, 0x100 | 6, 1, &kind);
    stbtt__dict_get_ints(&dict, 0x100 | 36, 1, &fdarray);
    stbtt__dict_get_ints(&dict, 0x100 | 37, 1, &fdselect);
    if (kind != 2 || !charstrings) return false;
    if (fdarray) {  // (CID: each glyph has one of several sets of subroutines)
        if (!fdselect || fdselect >= (uint32_t)b.size) return false;
        stbtt__buf_seek(&b, (int)fdarray);
        if (!read_index(&b, &o->fontdicts)) return false;
        o->fdselect = stbtt__buf_range(&b, (int)fdselect, b.size - (int)fdselect);
    }
    stbtt__buf_seek(&b, (int)charstrings);
    if (!read_index(&b, &o->charstrings)) return false;
    for (int i = 0; i < u16(f, cmap + 2); i++) {  // the last Unicode map
        int64_t map = cmap + 4 + 8 * i;
        int platform = u16(f, map), encoding = u16(f, map + 2);
        if (platform == STBTT_PLATFORM_ID_UNICODE || (platform == STBTT_PLATFORM_ID_MICROSOFT &&
                                                      (encoding == STBTT_MS_EID_UNICODE_BMP || encoding == STBTT_MS_EID_UNICODE_FULL)))
            o->index_map = (int)((uint32_t)cmap + ttULONG(o->data + map + 4));
    }
    return o->index_map != 0;
}

// Everything stbtt_InitFont reads.
static bool open_font(SharpFont *f, const uint8_t *data, uint64_t size) {
    memset(f, 0, sizeof *f);
    f->info.data = (uint8_t *)data;
    f->size = size < INT32_MAX ? size : INT32_MAX;  // (stb_truetype's offsets are ints)
    if (!has(f, 0, 16)) return false;
    int64_t start = stbtt_GetFontOffsetForIndex(data, 0);  // (the first font of a collection)
    if (!has(f, start, 12) || !has(f, start + 12, 16 * u16(f, start + 4))) return false;
    static const char *const tags[] = {"glyf", "cmap", "head", "maxp", "CFF "};
    int64_t at[5];
    for (int i = 0; i < 5; i++) at[i] = stbtt__find_table(f->info.data, (uint32_t)start, tags[i]);
    int64_t cmap = at[1], head = at[2], maxp = at[3];
    if (!cmap || !head || !has(f, cmap, 4) || !has(f, cmap + 4, 8 * u16(f, cmap + 2)) || !has(f, head, 54) || !has(f, maxp, 6)) return false;
    if (u16(f, head + 18) < 16) return false;  // (units per em: 16 at least, by the format)
    f->info.head = (int)head;
    return at[0] ? stbtt_InitFont(&f->info, data, (int)start) : at[4] && open_cff(f, at[4], cmap);
}

// The character's glyph, 0: none
static int find_glyph(const SharpFont *f, uint32_t code) {
    int64_t map = f->info.index_map, size = 0;
    if (code > 0x10FFFF || !has(f, map, 16)) return 0;
    int format = u16(f, map);
    if (format == 0) size = u16(f, map + 2);
    else if (format == 6) size = 10 + 2 * u16(f, map + 8);
    else if (format == 12 || format == 13) size = 16 + 12 * (int64_t)ttULONG(f->info.data + map + 12);
    else if (format == 4) {
        // stb_truetype searches as many segments as the table's search fields say, and takes one that has the character
        int n = u16(f, map + 6) / 2, range = u16(f, map + 8) / 2, shift = u16(f, map + 12) / 2, searched = shift + (range ? range : 1);
        size = 16 + 6 * n + 2 * searched;
        if (!has(f, map, size)) return 0;
        for (int i = 0; i < searched; i++) {
            int64_t last = map + 14 + 2 * i, first = last + 2 * n + 2, offset = first + 4 * n;
            if (code < (uint32_t)u16(f, first) || code > (uint32_t)u16(f, last) || !u16(f, offset)) continue;
            if (!has(f, offset + u16(f, offset) + 2 * (int64_t)(code - (uint32_t)u16(f, first)), 2)) return 0;
        }
    } else return 0;
    return has(f, map, size) ? stbtt_FindGlyphIndex(&f->info, (int)code) : 0;
}

static bool cid_subrs(const SharpFont *f, int index, stbtt__buf *subrs) {  // stbtt__cid_get_glyph_subrs
    stbtt__buf b = f->info.fdselect;
    int format = stbtt__buf_get8(&b), set = -1;
    if (format == 0) {
        stbtt__buf_skip(&b, index);
        set = stbtt__buf_get8(&b);
    } else if (format == 3) {
        int n = (int)stbtt__buf_get16(&b), first = (int)stbtt__buf_get16(&b);
        for (int i = 0; i < n && set < 0; i++) {
            int s = stbtt__buf_get8(&b), next = (int)stbtt__buf_get16(&b);
            if (index >= first && index < next) set = s;
            first = next;
        }
    }
    return own_subrs(f->info.cff, index_item(f->info.fontdicts, set), subrs);
}

// The glyph that stb_truetype draws, in memory of its own: it reads one several times, and counts on finding the same.
// What it gets is a font of this glyph and its parts only: units per em, the list of the glyphs, and their data. (Each
// has two entries in the list, its start and where the next one would be.)
enum { LIST = 20, MAX_PARTS = 1000, MAX_COPY = 6 * MAX_POINTS };
_Static_assert(MAX_COPY > 5 * MAX_STEPS + 16, "a CFF glyph's program fits");
typedef struct {
    stbtt_fontinfo info;
    int size, points, parts;
    uint8_t data[LIST + 8 * MAX_PARTS + MAX_COPY];
} Outline;
static void put16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, int v) { put16(p, v >> 16); put16(p + 2, v); }
static uint8_t *take(Outline *o, const SharpFont *f, int64_t from, int64_t n) {
    if (!has(f, from, n) || n > (int64_t)sizeof o->data - o->size) return NULL;
    uint8_t *to = memcpy(o->data + o->size, f->info.data + from, (size_t)n);
    o->size += (int)n;
    return to;
}

// A CFF glyph's program without subroutines (what they hold is there instead) and hints. This goes the way of
// stb_truetype's own reader, stbtt__run_charstring, up to a number of steps: subroutines that call others many times
// could keep it busy for good.
static bool copy_program(Outline *o, const SharpFont *f, int index) {
    stbtt__buf b = index_item(f->info.charstrings, index), own = f->info.subrs, back[10];
    bool header = true, found = !f->info.fdselect.size;
    int sp = 0, depth = 0, hints = 0, n = 0, at[48];
    float stack[48];
    uint8_t *list = o->data + LIST, *to = list + 11;
    for (int steps = 0; b.cursor < b.size && steps < MAX_STEPS; steps++) {
        int op = stbtt__buf_get8(&b);
        if (op >= 32 || op == 28) {  // a number
            if (sp == 48) return false;
            at[sp] = n;
            to[n++] = (uint8_t)op;
            for (int i = op == 255 ? 4 : op == 28 ? 2 : op >= 247; i; i--) to[n++] = stbtt__buf_get8(&b);
            stbtt__buf number = stbtt__new_buf(to + at[sp], 5);
            stack[sp++] = op == 255 ? (float)ttLONG(number.data + 1) / 0x10000 : (float)(int16_t)stbtt__cff_int(&number);
        } else if (op == 10 || op == 29) {  // a subroutine: the glyph's own, or one for all
            if (op == 10 && !found && !cid_subrs(f, index, &own)) return false;
            if (op == 10) found = true;
            if (!sp || depth == 10) return false;
            stbtt__buf from = op == 10 ? own : f->info.gsubrs;
            int count = stbtt__cff_index_count(&from);
            back[depth++] = b;
            b = index_item(from, (int)stack[--sp] + (count >= 33900 ? 32768 : count >= 1240 ? 1131 : 107));
            n = at[sp];
        } else if (op == 11) {  // return
            if (!depth) return false;
            b = back[--depth];
        } else if (op == 1 || op == 3 || op == 18 || op == 23 || op == 19 || op == 20) {  // hints, or which of them count
            bool mask = op == 19 || op == 20;
            if (!mask || header) hints += sp / 2;
            if (mask) stbtt__buf_skip(&b, (hints + 7) / 8);
            if (mask) header = false;
            if (sp) n = at[0];
            sp = 0;
        } else {
            to[n++] = (uint8_t)op;
            if (op == 12) to[n++] = stbtt__buf_get8(&b);
            if (op == 14) {  // the end
                memcpy(list, "\0\1\4\0\0\0\1", 7);
                put32(list + 7, n + 1);
                o->info.cff = o->info.charstrings = stbtt__new_buf(list, 11 + (size_t)n);
                return true;
            }
            if (op == 4 || op == 21 || op == 22) header = false;
            sp = 0;
        }
    }
    return false;
}

static int part_size(int flags) { return 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0); }

// A TrueType glyph with its parts. false: there is less of it than it says, or more than stb_truetype can load
static bool copy_glyph(Outline *o, const SharpFont *f, int index, int depth) {
    int entry = f->info.indexToLocFormat ? 4 : 2;
    if (o->parts == MAX_PARTS || index >= f->info.numGlyphs || !has(f, f->info.loca + (int64_t)index * entry, 2 * entry)) return false;
    uint8_t *list = memset(o->data + LIST + 8 * o->parts++, 0, 8);
    int64_t p = stbtt__GetGlyfOffset(&f->info, index);
    if (p < 0) return true;  // (empty)
    uint8_t *glyph = take(o, f, p, 10);
    if (!glyph) return false;
    put32(list, (int)(glyph - o->data));
    put32(list + 4, (int)(glyph - o->data) + 1);
    int contours = ttSHORT(glyph);
    p += 10;
    if (contours < 0) {  // made of other glyphs
        uint8_t *part;
        int flags;
        do {
            if (depth == 8 || !(part = take(o, f, p, 4))) return false;
            flags = ttUSHORT(part);
            // (without 2: placed by matching points, which stb_truetype can't)
            if (!(flags & 2) || !take(o, f, p + 4, part_size(flags) - 4)) return false;
            p += part_size(flags);
        } while (flags & 0x20);
        part = glyph + 10;
        do {
            int child = o->parts;
            flags = ttUSHORT(part);
            if (!copy_glyph(o, f, ttUSHORT(part + 2), depth + 1)) return false;
            put16(part + 2, 2 * child);
            part += part_size(flags);
        } while (flags & 0x20);
        return true;
    }
    if (!contours) return true;
    uint8_t *ends = take(o, f, p, 2 * contours + 2);
    if (!ends) return false;
    int n = 0, start = 0;
    for (int i = 0; i < contours; i++) {
        int end = ttUSHORT(ends + 2 * i) + 1;
        if (end <= n) return false;
        start = n;
        n = end;
    }
    if ((o->points += n) > MAX_POINTS) return false;
    p += 2 * contours + 2 + ttUSHORT(ends + 2 * contours);  // (the instructions: left out)
    put16(ends + 2 * contours, 0);
    int64_t coords = 0;
    int flags = 0;
    for (int i = 0; i < n;) {
        uint8_t *flag = take(o, f, p, 1), *times = NULL;
        if (!flag || (*flag & 8 && !(times = take(o, f, p + 1, 1)))) return false;
        flags = *flag;
        int run = times ? *times + 1 : 1;
        p += times ? 2 : 1;
        if (run > n - i) run = n - i;
        i += run;
        coords += run * ((flags & 2 ? 1 : flags & 16 ? 0 : 2) + (flags & 4 ? 1 : flags & 32 ? 0 : 2));
    }
    // (stb_truetype looks at the point after a contour's first one if that is off the curve)
    return take(o, f, p, coords) && (start < n - 1 || flags & 1);
}

// The glyph's outline, as glyph 0 of o->info. false: it's damaged
static bool copy_outline(Outline *o, const SharpFont *f, int index) {
    int em = u16(f, f->info.head + 18);
    if (em < 16) return false;
    memset(&o->info, 0, sizeof o->info);
    o->info.data = o->data;  // (the em is 18 bytes from there, as in a font's head table)
    put16(o->data + 18, em);
    if (f->info.cff.size) return copy_program(o, f, index);
    o->info.loca = LIST;
    o->info.indexToLocFormat = 1;
    o->info.numGlyphs = 2 * MAX_PARTS;
    o->size = LIST + 8 * MAX_PARTS;
    o->points = o->parts = 0;
    return copy_glyph(o, f, index, 0);
}

static uint8_t low_at(const SharpGlyph *g, const uint8_t *px, int x, int y) {
    return x < 0 || y < 0 || x >= g->w || y >= g->h ? 0 : px[(size_t)y * g->w + x];
}

// The game's bitmap at twice the size, as linear filtering shows it (one more pixel on each side).
static uint8_t enlarged(const SharpGlyph *g, const uint8_t *px, int x, int y) {
    int fx = x >> 1, fy = y >> 1, nx = x & 1 ? fx + 1 : fx - 1, ny = y & 1 ? fy + 1 : fy - 1;
    return (uint8_t)((9 * low_at(g, px, fx, fy) + 3 * low_at(g, px, nx, fy) + 3 * low_at(g, px, fx, ny) + low_at(g, px, nx, ny) + 8) >> 4);
}
_Static_assert(SHARP_TEXT_SCALE == 2, "enlarged() is for twice the size");

// A glyph's place in the sheet is its own from the line's top to two rows below the bitmap, with an empty column on
// each side of it. The game's quads show all of that but half a pixel at the sides and half a row at the end.
typedef struct {
    int w, h;    // the place
    int x, y;    // the game's bitmap in it (y can be negative: a glyph that is higher than the line)
} Cell;
static Cell cell_of(const SharpGlyph *g) {
    int above = g->ascent - g->top;
    return (Cell){(g->w + 2) * S, (above + g->h + 2) * S, S, above * S};
}

// The outline's extent on one axis, in pixels: what doesn't fit between lo and hi is made to, by the least scaling.
// false: it's further out than hinting explains.
static bool fit(float *scale, float *shift, float from, float to, float lo, float hi) {
    *shift = 0;
    if (from >= lo && to <= hi) return true;
    if (from < lo - S || to > hi + S || to - from < 1) return false;
    float a = from < lo ? lo : from, b = to > hi ? hi : to, k = (b - a) / (to - from);
    *scale *= k;
    *shift = a - from * k;
    return k > 0.5f;
}

// Can the outline be drawn in a short time? stb_truetype sorts its lines, at worst in a number of steps that grows with
// their square. Then it goes along each one, or through a whole row of pixels where a line isn't between x0 and x1: a
// damaged glyph can be all outside of the box it has, or have numbers that don't fit into 16 bits there.
static bool quick(const stbtt_fontinfo *font, float sx, float sy, float dx, int x0, int x1) {
    stbtt_vertex *v = NULL;
    int n = stbtt_GetGlyphShape(font, 0, &v), edges = 0;
    float flat = 0.35f / (sx < sy ? sx : sy), work = 0, X[4] = {0}, Y[4] = {0};
    bool ok = n > 0 && v[0].type == STBTT_vmove;
    for (int i = 0; ok && i < n; i++) {
        const stbtt_vertex *to = &v[i];
        int before = edges, last = 0;
        if (to->type == STBTT_vcurve || to->type == STBTT_vcubic) { X[++last] = to->cx; Y[last] = to->cy; }
        if (to->type == STBTT_vcubic) { X[++last] = to->cx1; Y[last] = to->cy1; }
        X[++last] = to->x; Y[last] = to->y;
        if (last == 1) edges++;
        else if (last == 2) stbtt__tesselate_curve(NULL, &edges, X[0], Y[0], X[1], Y[1], X[2], Y[2], flat * flat, 0);
        else stbtt__tesselate_cubic(NULL, &edges, X[0], Y[0], X[1], Y[1], X[2], Y[2], X[3], Y[3], flat * flat, 0);
        if (to->type != STBTT_vmove) {
            float rows = (float)(edges - before), low = X[0], high = X[0];
            for (int k = 1; k <= last; k++) {
                rows += fabsf(Y[k] - Y[k - 1]) * sy;
                work += fabsf(X[k] - X[k - 1]) * sx;
                low = X[k] < low ? X[k] : low;
                high = X[k] > high ? X[k] : high;
            }
            // (a line at the very edge counts as outside: it can be there by a rounding error)
            work += low * sx + dx > x0 + 0.06f && high * sx + dx < x1 - 0.06f ? rows : rows * (float)(x1 - x0);
        }
        X[0] = X[last]; Y[0] = Y[last];
        ok = edges <= MAX_EDGES && work <= MAX_WORK;
    }
    stbtt_FreeShape(font, v);
    return ok;
}

// The outline, drawn into the place with the pen and the baseline where the game's bitmap has them. The game's
// hinting makes that bitmap up to a pixel or two lower than the outline (round tops): its size is no limit here.
static bool draw_outline(uint8_t *out, Cell p, const Outline *o, const SharpGlyph *g) {
    const stbtt_fontinfo *font = &o->info;
    int bx0, by0, bx1, by1;
    if (!stbtt_GetGlyphBox(font, 0, &bx0, &by0, &bx1, &by1)) return false;
    float sx = stbtt_ScaleForMappingEmToPixels(font, (float)(g->size * S)), sy = sx, dx, dy;
    int pen = p.x - g->left * S, base = p.y + g->top * S;
    if (!fit(&sx, &dx, (float)bx0 * sx, (float)bx1 * sx, (float)(1 - pen), (float)(p.w - 1 - pen)) ||
        !fit(&sy, &dy, (float)-by1 * sy, (float)-by0 * sy, (float)-base, (float)(p.h - 1 - base)))
        return false;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(font, 0, sx, sy, dx, dy, &x0, &y0, &x1, &y1);
    if (!quick(font, sx, sy, dx, x0, x1)) return false;
    x0 += pen; x1 += pen; y0 += base; y1 += base;
    // (a rounding error of fit() can touch one pixel more)
    if (x0 < 0 || y0 < -1 || x1 > p.w || y1 > p.h || x1 <= x0 || y1 <= y0) return false;
    uint8_t *ink = calloc((size_t)(x1 - x0) * (y1 - y0), 1);
    if (!ink) return false;
    stbtt_MakeGlyphBitmapSubpixel(font, ink, x1 - x0, y1 - y0, x1 - x0, sx, sy, dx, dy, 0);
    for (int y = y0 < 0 ? 0 : y0; y < y1; y++)
        memcpy(out + (size_t)y * p.w + x0, ink + (size_t)(y - y0) * (x1 - x0), (size_t)(x1 - x0));
    free(ink);
    return true;
}

// Is the drawing the game's bitmap, only finer? Hinting moves edges by about a pixel, so ink counts as different only
// when the other one has none like it within a pixel (off: up to an eighth of all).
static int out_at(const uint8_t *out, Cell p, int x, int y) {
    if (x < 0 || y < 0 || x >= p.w / S || y >= p.h / S) return 0;
    int sum = 0;
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) sum += out[(size_t)(y * S + j) * p.w + x * S + i];
    return sum / (S * S);
}
static bool same_glyph(const SharpGlyph *g, const uint8_t *px, const uint8_t *out, Cell p) {
    int64_t ink = 0, off = 0;
    for (int y = 0; y < p.h / S; y++)
        for (int x = 0; x < p.w / S; x++) {
            int lx = x - p.x / S, ly = y - p.y / S, low = low_at(g, px, lx, ly), fine = out_at(out, p, x, y), a = 0, b = 0;
            if (!low && !fine) continue;
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) {
                    int l = low_at(g, px, lx + i, ly + j), f = out_at(out, p, x + i, y + j);
                    if (l > a) a = l;
                    if (f > b) b = f;
                }
            ink += low;
            off += (low > b ? low - b : 0) + (fine > a ? fine - a : 0);
        }
    return off * 8 <= ink;
}

int sharp_text_draw(SharpPlace *r, int sheet_w, int sheet_h, const SharpFont *font, const SharpGlyph *g, const uint8_t *px) {
    memset(r, 0, sizeof *r);
    int above = g->ascent - g->top;
    if (!size_ok(g) || above < -255 || above > 255 || above + g->h < 0 || g->x + g->w + 2 > sheet_w || g->y >= sheet_h)
        return SHARP_GLYPH_NONE;
    Cell p = cell_of(g);
    int how = SHARP_GLYPH_ENLARGED;
    uint8_t *out = calloc((size_t)p.w * p.h, 1);
    if (!out) return SHARP_GLYPH_NONE;
    int index = font ? find_glyph(font, g->code) : 0;
    Outline *o = index ? malloc(sizeof *o) : NULL;
    if (o && copy_outline(o, font, index) && draw_outline(out, p, o, g) && same_glyph(g, px, out, p)) {
        how = SHARP_GLYPH_OUTLINE;
    } else {
        memset(out, 0, (size_t)p.w * p.h);
        for (int y = p.y > 0 ? -1 : -p.y; y <= g->h * S; y++)
            for (int x = -1; x <= g->w * S; x++) out[(size_t)(y + p.y) * p.w + x + p.x] = enlarged(g, px, x, y);
    }
    free(o);
    // the sheet's first row is its last one in memory
    for (int a = 0, b = p.h - 1; a < b; a++, b--)
        for (int x = 0; x < p.w; x++) {
            uint8_t t = out[(size_t)a * p.w + x];
            out[(size_t)a * p.w + x] = out[(size_t)b * p.w + x];
            out[(size_t)b * p.w + x] = t;
        }
    int first = sheet_h * S - g->y * S - p.h, cut = first < 0 ? -first : 0;  // (a place that goes on past the sheet's end)
    if (cut) memmove(out, out + (size_t)cut * p.w, (size_t)(p.h - cut) * p.w);
    *r = (SharpPlace){(uint32_t)(g->x * S), (uint32_t)(first + cut), (uint32_t)p.w, (uint32_t)(p.h - cut), out};
    return how;
}

// ---- the glyphs in the game's sheet
typedef struct {
    SharpGlyph g;
    int16_t face;   // its font (faces), -1: unknown
    uint64_t no;    // its number, counted as they are drawn
} Entry;
enum { MAX_FACES = 16 };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct { uint64_t name, data; bool ok; SharpFont font; } Face;
static Face faces[MAX_FACES];
static Entry *entries;
static int nfaces, nentries, cap_entries;
static uint32_t sheet_w, sheet_h;
static _Atomic uint64_t sheet_addr;  // 0: no glyph drawn yet
static _Atomic uint64_t last_no;     // the newest glyph's number

bool sharp_text_is_sheet(uint64_t addr, uint32_t width, uint32_t height) {
    uint64_t a = atomic_load_explicit(&sheet_addr, memory_order_acquire);
    return a && a == addr && width == sheet_w && height == sheet_h;
}

// (under the lock) A glyph drawn over another's bitmap takes its place. Kept in the order they were drawn.
static void note_glyph(const SharpGlyph *g, int face) {
    int n = 0, top = g->y + g->ascent - g->top;
    for (int i = 0; i < nentries; i++) {
        const SharpGlyph *o = &entries[i].g;
        int otop = o->y + o->ascent - o->top;
        bool over = g->x < o->x + o->w && o->x < g->x + g->w && top < otop + o->h && otop < top + g->h;
        if (!over) entries[n++] = entries[i];
    }
    nentries = n;
    if (nentries == cap_entries) {
        int cap = cap_entries ? cap_entries * 2 : 256;
        Entry *e = realloc(entries, (size_t)cap * sizeof *e);
        if (!e) return;
        entries = e;
        cap_entries = cap;
    }
    uint64_t no = atomic_load(&last_no) + 1;
    entries[nentries++] = (Entry){*g, (int16_t)face, no};
    atomic_store_explicit(&last_no, no, memory_order_release);
}

// The game's bitmap of a glyph, from its sheet
static void read_bitmap(uint8_t *px, const uint8_t *sheet, const SharpGlyph *g) {
    for (int y = 0; y < g->h; y++) {
        int64_t row = (int64_t)sheet_h - 1 - (g->y + g->ascent - g->top + y);
        if (row < 0 || row >= sheet_h || g->x + 1 + g->w > (int)sheet_w) memset(px + y * g->w, 0, (size_t)g->w);
        else memcpy(px + y * g->w, sheet + (size_t)row * sheet_w + g->x + 1, (size_t)g->w);
    }
}

bool sharp_text_update(uint64_t *seen, SharpTextCopy copy, void *ctx) {
    if (*seen && *seen == atomic_load_explicit(&last_no, memory_order_acquire)) return true;
    bool all = !*seen;
    pthread_mutex_lock(&lock);
    const uint8_t *sheet = (const uint8_t *)(uintptr_t)atomic_load(&sheet_addr);
    // The game's threads wait only while the list is copied, not for the drawing. A glyph whose place the game writes
    // meanwhile is noted again after that.
    int n = 0;
    Entry *todo = malloc((size_t)(nentries ? nentries : 1) * sizeof *todo);
    if (todo) {
        for (int i = 0; i < nentries; i++)
            if (entries[i].no > *seen) todo[n++] = entries[i];
    }
    uint64_t newest = atomic_load(&last_no);
    Face fonts[MAX_FACES];
    memcpy(fonts, faces, sizeof fonts);
    pthread_mutex_unlock(&lock);
    size_t pitch = (size_t)sheet_w * S, rows = (size_t)sheet_h * S;
    uint8_t *whole = all && todo ? calloc(pitch * rows, 1) : NULL, bitmap[MAX_GLYPH * MAX_GLYPH];
    if (!todo || (all && !whole)) { free(todo); return false; }
    for (int i = 0; i < n; i++) {
        const Entry *e = &todo[i];
        SharpPlace r;
        int how = SHARP_GLYPH_NONE;
        if (size_ok(&e->g)) {
            read_bitmap(bitmap, sheet, &e->g);
            how = sharp_text_draw(&r, (int)sheet_w, (int)sheet_h, e->face >= 0 && fonts[e->face].ok ? &fonts[e->face].font : NULL,
                                  &e->g, bitmap);
        }
        static int nlog;
        if (how != SHARP_GLYPH_OUTLINE && nlog++ < 20)
            LOG("[text] U+%04X (font %d, %dx%d): %s\n", e->g.code, e->face, e->g.w, e->g.h,
                how == SHARP_GLYPH_ENLARGED ? "the game's bitmap, enlarged" : "not drawn");
        if (how == SHARP_GLYPH_NONE) continue;
        if (whole)
            for (uint32_t y = 0; y < r.h; y++) memcpy(whole + (r.y + y) * pitch + r.x, r.pixels + (size_t)y * r.w, r.w);
        else copy(ctx, r.pixels, r.x, r.y, r.w, r.h);
        free(r.pixels);
    }
    if (whole) copy(ctx, whole, 0, 0, (uint32_t)pitch, (uint32_t)rows);
    free(whole);
    free(todo);
    *seen = newest;
    return true;
}

static bool text_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("LARECOMP_SHARP_TEXT"); on = !(e && *e == '0'); }
    return on;
}

// n bytes from a are guest memory: all of the window can be read (platform.h).
static bool in_guest(uint64_t a, uint64_t n) { return a >= GUEST_LO && a < GUEST_HI && n <= GUEST_HI - a; }

// nn::ui2d makes these textures itself, so its functions are in the guest's call chain: a pane with a shadow, or a
// captured pane. A capture of the game's picture (behind menus) isn't one, nor are the shadows: both are blurred.
// Up to 512K texels: the largest pane with text has 420K, and the dungeon map's picture (800x720) would take 20 MB.
bool sharp_text_pane_texture(uint64_t fp, uint32_t width, uint32_t height) {
    if (!text_on() || (uint64_t)width * height > 512 * 1024) return false;
    for (int i = 0; i < 12 && in_guest(fp, 16) && !(fp & 7); i++) {
        uint64_t next = LD64(fp), lr = LD64(fp + 8);
        if (lr == GA(PANE_SHADOW_TEXTURE_LR)) return true;
        if (lr == GA(PANE_CAPTURE_TEXTURE_LR) || lr == GA(PANE_CAPTURE_RESULT_LR)) {
            // (the caller's x19, which nn::ui2d's texture function saves there)
            uint64_t capture = in_guest(fp - 8, 8) ? LD64(fp - 8) : 0;
            return in_guest(capture, 0x61) && !(LD8(capture + 0x60) & 1);
        }
        if (next <= fp) break;
        fp = next;
    }
    return false;
}

#ifndef SHARP_TEXT_TEST
RT_ON_RESET(sharp_text_reset) {  // (the sheet and the fonts are guest memory)
    pthread_mutex_lock(&lock);
    atomic_store(&sheet_addr, 0);
    free(entries);
    entries = NULL;
    nfaces = nentries = cap_entries = 0;
    pthread_mutex_unlock(&lock);
}

// The game loads its fonts under names of its own. Which font has which name depends on the language, so they are noted
// here. (It loads each once per font engine: the same name and data.)
HLE_FUNC("_ZN2nn6fontll18ScalableFontEngine8LoadFontEPcPKvjj", font_load) {
    uint64_t name = c->x[1], data = c->x[2];
    guest_call(c, guest_sym("_ZN2nn6fontll18ScalableFontEngine8LoadFontEPcPKvjj"));
    if (!text_on() || !in_guest(data, 1)) return;
    pthread_mutex_lock(&lock);
    int i = 0;
    while (i < nfaces && faces[i].name != name) i++;
    if (i < MAX_FACES && (i == nfaces || faces[i].data != data)) {
        faces[i].name = name;
        faces[i].data = data;
        // (the function isn't told the font's size: up to the end of guest memory)
        faces[i].ok = open_font(&faces[i].font, (const uint8_t *)(uintptr_t)data, GUEST_HI - data);
        if (i == nfaces) nfaces++;
    }
    pthread_mutex_unlock(&lock);
}

// The game has drawn a glyph into its sheet (nn::font::ScalableFont's glyph update, just before it frees the bitmap).
static void glyph_drawn(uint64_t cache, uint64_t glyph, uint64_t bitmap, uint64_t sheet) {
    if (!in_guest(cache, 0x1BF8) || !in_guest(glyph, 0x44) || !in_guest(bitmap, 0x20)) return;
    uint32_t w = LD32(cache + 0x28), h = LD32(cache + 0x2C), face = LD16(glyph + 0x34);
    if (!w || !h || w > 2048 || h > 2048 || !in_guest(sheet, (uint64_t)w * h)) return;
    SharpGlyph g = {.code = LD32(glyph + 0x30), .size = LD16(glyph + 0x36), .x = LD16(glyph + 0x40), .y = LD16(glyph + 0x42),
                    .left = (int16_t)LD16(bitmap + 0xC), .top = (int16_t)LD16(bitmap + 0xE),
                    .w = (int16_t)LD16(bitmap + 0x1C), .h = (int16_t)LD16(bitmap + 0x1E)};
    if (g.w < 1 || g.h < 1) return;
    uint64_t metrics = LD64(cache + 0x1BF0) + 0x1C * (uint64_t)face;
    if (!in_guest(metrics, 0xC)) return;
    float ascent;
    memcpy(&ascent, (const void *)(uintptr_t)(metrics + 8), 4);
    ascent = ascent * g.size + 0.5f;
    if (!(ascent > -32768 && ascent < 32768)) return;
    g.ascent = (int16_t)ascent;
    pthread_mutex_lock(&lock);
    if (!atomic_load(&sheet_addr)) {
        sheet_w = w;
        sheet_h = h;
        atomic_store_explicit(&sheet_addr, sheet, memory_order_release);
    }
    if (sheet == atomic_load(&sheet_addr) && w == sheet_w && h == sheet_h) {
        uint64_t name = LD64(cache + 0x18) + 0x32 * (uint64_t)face;
        int i = nfaces - 1;
        while (i >= 0 && faces[i].name != name) i--;
        note_glyph(&g, i);
    }
    pthread_mutex_unlock(&lock);
}

HLE_FUNC("_ZN2nn6fontll18ScalableFontEngine13ReleasesGlyphEPv", font_releases_glyph) {
    if (c->x[30] == GA(FONT_GLYPH_DRAWN_LR) && text_on()) glyph_drawn(c->x[19], c->x[25], c->x[20], c->x[23]);
    guest_call(c, guest_sym("_ZN2nn6fontll18ScalableFontEngine13ReleasesGlyphEPv"));
}
#endif
