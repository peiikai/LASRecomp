// Arabic text layout. Keep the game's logical order (including tags and typewriter reveal).
// Shape on read, then move the emitted glyphs within each line without changing the string.
#include <memory>
#include <mutex>
#include <string.h>
#include "arabic.h"
#include "game_addresses.h"
extern "C" {
#include "cpu.h"
#include "rtl_layout.h"
void guest_call(Cpu *, uint64_t);
bool g_rtl_layout;
}

namespace {
using namespace rtl;

struct Writer {
    u8 pad0[0x0C];
    float scale_x, scale_y;   // 0x0C
    float cursor_x, cursor_y; // 0x14
    u8 pad1[0x0C];
    void* font;               // 0x28
    struct DispBuf* buf;      // 0x30
    u8 pad2[0x04];
    float width_limit;        // 0x3C  FLT_MAX: the engine never breaks lines itself
    float char_space;         // 0x40
    u8 tail[0x68 - 0x44];
};
static_assert(__builtin_offsetof(Writer, cursor_x) == 0x14, "Writer::cursor_x");
static_assert(__builtin_offsetof(Writer, font) == 0x28, "Writer::font");
static_assert(__builtin_offsetof(Writer, buf) == 0x30, "Writer::buf");
static_assert(__builtin_offsetof(Writer, width_limit) == 0x3C, "Writer::width_limit");
static_assert(__builtin_offsetof(Writer, char_space) == 0x40, "Writer::char_space");
static_assert(sizeof(Writer) == 0x68);          // TextWriter::Print hands PrintImpl a copy this size
static const float kNoLimit = 1.0e30f;

struct CharAttr {             // 0x38 bytes
    float w, h, x, y;         // 0x00
    u32 color0, color1;       // 0x10
    float u0, v0, u1, v1;     // 0x18
    u8 rest[0x08];
    int16_t italic;           // 0x30 how far the top of the glyph leans to the right
    u8 rest2[0x06];
};
static_assert(sizeof(CharAttr) == 0x38, "CharAttribute size");

struct DispBuf {
    u8 pad[0x98];
    s32 max_chars;            // 0x98
    s32 count;                // 0x9C
    CharAttr* attrs;          // 0xA0
    u8 pad2[0xBC - 0xA8];
    float line_height;        // 0xBC height that leans by a glyph's whole italic
};
static_assert(__builtin_offsetof(DispBuf, count) == 0x9C, "DispBuf::count");
static_assert(__builtin_offsetof(DispBuf, attrs) == 0xA0, "DispBuf::attrs");
static_assert(__builtin_offsetof(DispBuf, line_height) == 0xBC, "DispBuf::line_height");

struct ListNode { ListNode *prev, *next; };

struct TextBox {              // up to the name: any pane (nn::ui2d::Pane)
    void* vtable;
    ListNode link;            // 0x08 in the parent's list
    const TextBox* parent;    // 0x18
    ListNode kids;            // 0x20 the list's root
    float x;                  // 0x30 centre, in the parent's units
    u8 pad0[0x50 - 0x34];
    float width, height;      // 0x50 pane size
    u8 pad0b[0x62 - 0x58];
    u8 pane_flags;            // 0x62 bit 1: the pane has an effect (shadow, mask) and is drawn into a texture first
    u8 pad1[0xB0 - 0x63];
    char name[0x19];          // 0xB0 the pane's name in its layout
    u8 pad1b[0xD8 - 0xC9];
    const u16* text;          // 0xD8
    u8 pad2[0x112 - 0xE0];
    u16 text_len;             // 0x112
    u16 flags;                // 0x114
    u8 flags2;                // 0x116 text position (bits 0-1: 0 centre, 1 left, 2 right)
    u8 pad3[0x148 - 0x117];
    DispBuf* disp;            // 0x148 string buffer the TextBox prints into
};
static_assert(__builtin_offsetof(TextBox, link) == 0x08, "TextBox::link");
static_assert(__builtin_offsetof(TextBox, parent) == 0x18, "TextBox::parent");
static_assert(__builtin_offsetof(TextBox, kids) == 0x20, "TextBox::kids");
static_assert(__builtin_offsetof(TextBox, x) == 0x30, "TextBox::x");
static_assert(__builtin_offsetof(TextBox, width) == 0x50, "TextBox::width");
static_assert(__builtin_offsetof(TextBox, height) == 0x54, "TextBox::height");
static_assert(__builtin_offsetof(TextBox, pane_flags) == 0x62, "TextBox::pane_flags");
static_assert(__builtin_offsetof(TextBox, name) == 0xB0, "TextBox::name");
static_assert(__builtin_offsetof(TextBox, text) == 0xD8, "TextBox::text");
static_assert(__builtin_offsetof(TextBox, text_len) == 0x112, "TextBox::text_len");
static_assert(__builtin_offsetof(TextBox, flags2) == 0x116, "TextBox::flags2");
static_assert(__builtin_offsetof(TextBox, disp) == 0x148, "TextBox::disp");
static_assert(__builtin_offsetof(CharAttr, x) == 0x08 && __builtin_offsetof(CharAttr, u0) == 0x18 &&
              __builtin_offsetof(CharAttr, u1) == 0x20 && __builtin_offsetof(CharAttr, italic) == 0x30, "CharAttribute fields");

struct Glyph { u32 rec; u16 code; float x0, x1, y; const u16* at; };
struct Line { u32 first, count; float left, right; };
static_assert(sizeof(Glyph) == 32, "Glyph");

static const int kMaxGlyphs = 2048;
static const int kMaxLines = 128;
static const int kMaxBreaks = 256;

struct ThreadLog {
    s32 depth;
    s32 n;
    s32 nlines;
    u8 has_rtl;
    u8 pad[3];
    const TextBox* tb;        // the TextBox printing between StartPrint and EndPrint
    const u16* plan_str;      // word wrap of the second layout pass:
    u32 plan_n;               //   ascending offsets of the spaces
    u32 plan_at[kMaxBreaks];  //   the reader returns as line breaks
    Glyph g[kMaxGlyphs];
    Line lines[kMaxLines];
    // scratch for reorder() / plan_wrap(), per thread
    u16 codes[kMaxGlyphs];
    u16 order[kMaxGlyphs];
    u8 types[kMaxGlyphs];
    u8 levels[kMaxGlyphs];
    float width[kMaxGlyphs];
    float gap[kMaxGlyphs];
    float x0[kMaxGlyphs];
    float x1[kMaxGlyphs];
    float nx0[kMaxGlyphs];
    float run[kMaxGlyphs];    // pen position along the unwrapped line
    u8 flip[kMaxGlyphs];
};

// Nested prints (names, button tags) belong to the outer line. Each guest thread has its own host thread.
static ThreadLog& current_layout() {
    static thread_local auto log = std::make_unique<ThreadLog>();
    return *log;
}
static thread_local ReaderState readers[256];

static bool planned_break(const u16* p) {
    const auto& layout = current_layout();
    if (!layout.plan_str) return false;
    for (u32 i = 0; i < layout.plan_n; ++i)
        if (layout.plan_str + layout.plan_at[i] == p) return true;
    return false;
}

// The end of the text the reader is in. Only two functions of the game create readers, both on their stack at a fixed
// distance from their print context, which holds it: PrintImpl (sp + 0xa0, context sp + 0xb8) and CalcRect (sp + 0xf8,
// context sp + 0x118). For any other reader nothing after p is looked at.
static const u16* text_end(const Cpu* c, const u16* p) {
    u64 reader = c->x[0] - c->sp;
    if (reader == 0xa0) return (const u16*)LD64(c->sp + 0xb8 + 0x10);
    if (reader == 0xf8) return (const u16*)LD64(c->sp + 0x118 + 0x10);
    return p + 1;
}

static u32 read_char(const void* reader, const u16* p, const u16* end, u32 c) {
    u64 key = (u64)reader;
    ReaderState& st = readers[((key >> 3) ^ (key >> 13)) & 255];
    if (st.key != reader || st.next != p) st = {reader, p, 0, 0, {}};
    u32 shaped = read_shaped(st, p, end, c);
    return c == ' ' && planned_break(p) ? '\n' : shaped;
}

static void print_glyph(Cpu* c, Writer* w) {
    ThreadLog* L = &current_layout();
    u32 code = (u32)c->x[26];
    const u16* next = (const u16*)LD64(c->sp + 0xa0);
    DispBuf* b = w->buf;
    s32 before = b ? b->count : -1;
    float x0 = w->cursor_x;
    guest_call(c, GA(ARABIC_CHAR_PRINT));
    if (L->n < kMaxGlyphs) {
        s32 after = b ? b->count : -1;
        Glyph& g = L->g[L->n++];
        g.rec = (b && after > before) ? (u32)before : 0xFFFFFFFFu;
        g.code = (u16)code;
        g.x0 = x0;
        g.x1 = w->cursor_x;
        g.y = w->cursor_y;
        g.at = next ? next - 1 : 0;
    }
}

// ------------------------------------------------------------- word wrap

static const float kMargin = 1.0f;  // keeps wrapped lines clear of the engine's own width limit

static inline bool in_string(const u16* p, const u16* s, s32 len) { return p && p >= s && p < s + len; }

// Text between two glyphs of the string: the last space after any newline,
// and whether a newline or tag lies there.
static const u16* gap_scan(const u16* a, const u16* b, bool* marked) {
    const u16* space = 0;
    for (const u16* p = a + 1; p < b; ++p) {
        u32 c = *p;
        if (c == ' ') space = p;
        else if (c == '\n') { *marked = true; space = 0; }
        else if (c == 0x0E) { *marked = true; if (p + 3 >= b) break; p += 3 + (p[3] >> 1); }
        else if (c == 0x0F) { *marked = true; p += 2; }
    }
    return space;
}

static float glyph_height(const ThreadLog* L, const DispBuf* b) {
    float h = 0.0f;
    if (!b) return h;
    for (int i = 0; i < L->n; ++i) {
        u32 rec = L->g[i].rec;
        if (rec != 0xFFFFFFFFu && b->attrs && (s32)rec < b->count && b->attrs[rec].h > h) h = b->attrs[rec].h;
    }
    return h;
}

// Glyphs of one text line share the pen's baseline, but button icons and other glyphs printed by the tag
// processor sit a little higher or lower. A new line starts when the pen moves by about a line height.
static float line_tol(const ThreadLog* L, const DispBuf* b) {
    float h = glyph_height(L, b);
    return h > 0.0f ? 0.6f * h : 8.0f;
}

static inline bool same_line(float a, float b, float tol) {
    float d = a - b;
    return (d < 0.0f ? -d : d) <= tol;
}

static bool is_dialogue(const TextBox* tb);
static bool is_sticky(const TextBox* tb);
static bool looks_like_prose(const u16* s, u32 len);

// Width to wrap at: Arabic prose in a TextBox wraps at the pane width, other
// Arabic text at the writer's own width limit. Latin text, labels, boxes with
// room for a single line and anchor panes narrower than a few glyphs keep the
// engine layout. *rows: how many lines the TextBox can hold (0: unknown).
static float wrap_limit(const ThreadLog* L, const Writer* w, int* rows) {
    *rows = 0;
    int n = L->n;
    if (n < 2 || n >= kMaxGlyphs) return 0.0f;
    bool rtl = false;
    for (int i = 0; i < n && !rtl; ++i) rtl = is_rtl_char(L->g[i].code);
    if (!rtl) return 0.0f;
    float limit = w->width_limit;
    const TextBox* tb = L->tb;
    if (tb && tb->disp == w->buf) {
        float h = glyph_height(L, w->buf);
        bool one_line = true;
        float tol = line_tol(L, w->buf);
        for (int i = 1; i < n && one_line; ++i) one_line = same_line(L->g[i].y, L->g[0].y, tol);
        if (one_line) {
            if (!looks_like_prose(tb->text, tb->text_len) && !is_sticky(tb)) return 0.0f;
            if (h > 0.0f && tb->height < 1.8f * h) return 0.0f;
        }
        if (h > 0.0f) {
            if (tb->width < 4.0f * h) return 0.0f;
            *rows = (int)(tb->height / h);
            if (*rows < 1) *rows = 1;
        }
        if (tb->width > 0.0f && tb->width < limit) limit = tb->width;
    }
    return limit < kNoLimit ? limit : 0.0f;
}

// Greedy word wrap over the logged first pass: a glyph that ends past the
// width breaks the line at the last space before it. Lines the engine broke
// itself (width limit, no newline in the text) are joined again first.
static bool plan_wrap(ThreadLog* L, const Writer* w, const u16* str, s32 len, s32 nwidths, const float* widths, float limit,
                      int* lines_out) {
    int n = L->n;
    const float tol = line_tol(L, w->buf);
    bool engine_breaks = w->width_limit < kNoLimit;
    float* run = L->run;
    u32 nb = 0;
    int line = 0;               // output line, for per-line width offsets
    float start = 0.0f;         // run position where the output line starts
    s32 cand = -1;              // offset of the last space that can end the line
    int resume = 0;             // first glyph after that space
    const u16* prev_at = 0;     // previous glyph of this string (not of an inserted value)
    for (int k = 0; k < n; ++k) {
        const Glyph& g = L->g[k];
        bool own = in_string(g.at, str, len);
        bool marked = false;
        const u16* space = (own && prev_at && g.at > prev_at) ? gap_scan(prev_at, g.at, &marked) : 0;
        if (k == 0) {
            run[k] = 0.0f;
        } else {
            const Glyph& p = L->g[k - 1];
            if (same_line(g.y, p.y, tol)) {
                run[k] = run[k - 1] + (g.x0 - p.x0);
            } else if (engine_breaks && own && prev_at && !marked) {
                run[k] = run[k - 1] + (p.x1 - p.x0) + w->char_space;
            } else {                    // the text's own line break
                run[k] = 0.0f;
                start = 0.0f;
                cand = -1;
                space = 0;
                ++line;
            }
        }
        if (space && run[k] > start) { cand = (s32)(space - str); resume = k; }
        if (own && g.code == ' ') {
            if (run[k] > start) { cand = (s32)(g.at - str); resume = k + 1; }
        } else {
            float lim = limit - kMargin + ((widths && line < nwidths) ? widths[line] : 0.0f);
            if (run[k] + (g.x1 - g.x0) - start > lim && cand >= 0 && resume <= k) {
                if (nb < (u32)kMaxBreaks && (nb == 0 || L->plan_at[nb - 1] < (u32)cand)) L->plan_at[nb++] = (u32)cand;
                start = run[resume];
                cand = -1;
                ++line;
            }
        }
        if (own) prev_at = g.at;
    }
    L->plan_n = nb;
    *lines_out = line + 1;
    return nb > 0;
}

// ------------------------------------------------------------- reordering

static void move_record(DispBuf* b, u32 rec, float dx, bool flip) {
    if (!b || !b->attrs || rec == 0xFFFFFFFFu || (s32)rec >= b->count) return;
    CharAttr& a = b->attrs[rec];
    a.x += dx;
    if (flip) { float t = a.u0; a.u0 = a.u1; a.u1 = t; }
}

// Only dots, digits, icons and the like: no left-to-right letter, not in an inserted name either.
static bool no_ltr_letter(const ThreadLog* L) {
    for (int i = 0; i < L->n; ++i) {
        u32 c = L->g[i].code;
        if (bidi_class(c) == rtl::L && (c < 0xE000 || c > 0xF8FF)) return false;
    }
    return true;
}

static void reorder(ThreadLog* L, DispBuf* buf, const u16* str, s32 len) {
    L->nlines = 0;
    L->has_rtl = 0;
    int n = L->n;
    if (n <= 0 || n >= kMaxGlyphs || !buf) return;

    const float tol = line_tol(L, buf);
    u16* codes = L->codes;
    for (int i = 0; i < n; ++i) codes[i] = L->g[i].code;
    // Glyphs that do not come from this string (button icons drawn by the tag processor, inserted names) are
    // left-to-right islands: their class would otherwise depend on the icon's glyph code and a neutral icon
    // sequence would be reversed inside Arabic text.
    if (str) for (int i = 0; i < n; ++i) if (!in_string(L->g[i].at, str, len)) codes[i] = 'A';
    for (int i = 0; i < n; ++i) if (is_rtl_char(codes[i])) { L->has_rtl = 1; break; }
    // A silent "..." or a "1, 2, 3!" in a dialogue goes with the text around it
    if (L->tb && L->tb->disp == buf && is_dialogue(L->tb) && no_ltr_letter(L)) L->has_rtl = 1;
    if (!L->has_rtl) return;
    // Paragraph direction: first strong character of the string's own glyphs (button icons and inserted
    // names printed through nested calls come from other strings and must not decide it).
    int para = -1;
    for (int i = 0; i < n && para < 0; ++i) {
        if (str && !in_string(L->g[i].at, str, len)) continue;
        Bidi b = bidi_class(codes[i]);
        if (b == rtl::L) para = 0;
        else if (b == rtl::R || b == rtl::AL) para = 1;
    }
    if (para < 0) para = first_strong(codes, n) == 0 ? 0 : 1;

    u8* types = L->types;
    u8* levels = L->levels;
    u16* order = L->order;
    int i = 0;
    while (i < n && L->nlines < kMaxLines) {
        int j = i + 1;
        while (j < n && same_line(L->g[j].y, L->g[i].y, tol)) ++j;
        Line& ln = L->lines[L->nlines++];
        ln.first = (u32)i;
        ln.count = (u32)(j - i);
        ln.left = L->g[i].x0;
        ln.right = L->g[j - 1].x1;
        for (int k = i; k < j; ++k) {
            if (L->g[k].x0 < ln.left) ln.left = L->g[k].x0;
            if (L->g[k].x1 > ln.right) ln.right = L->g[k].x1;
        }

        int m = j - i;
        for (int k = 0; k < m; ++k) { L->x0[k] = L->g[i + k].x0; L->x1[k] = L->g[i + k].x1; }
        // The tag of a button icon moves the pen forward, draws the icon and moves the pen back as far. An icon in a line
        // has both steps as the gaps around it. For one that starts the line, take the first step from the second: without
        // it the icon comes that much closer to the text at its left and covers the first letter.
        float lead = 0.0f, lean = 0.0f;
        for (int k = 1; str && k < m; ++k) {
            L->x0[k] += lean;
            L->x1[k] += lean;
            float back = L->x1[k - 1] - L->x0[k];
            if (back <= 0.0f || in_string(L->g[i + k - 1].at, str, len) || !in_string(L->g[i + k].at, str, len)) continue;
            if (k == 1) lead = back;
            // Italic letters lean away from an icon at their left, but towards one at their right
            u32 rec = L->g[i + k].rec;
            if (!is_rtl_char(codes[i + k]) || !buf->attrs || rec == 0xFFFFFFFFu || (s32)rec >= buf->count) continue;
            float slant = buf->attrs[rec].italic;
            if (slant <= 0.0f) continue;
            lean += slant;
            L->x0[k] += slant;
            L->x1[k] += slant;
        }
        LineScratch s = {types, levels, order, L->width, L->gap};
        if (reorder_line(codes + i, L->x0, L->x1, m, para, s, L->nx0, L->flip, lead)) {
            ln.left -= lead;
            ln.right += lean;
            for (int k = 0; k < m; ++k) {
                Glyph& g = L->g[i + k];
                move_record(buf, g.rec, L->nx0[k] - g.x0, L->flip[k]);
                g.x1 = L->nx0[k] + (g.x1 - g.x0);
                g.x0 = L->nx0[k];
            }
        }
        i = j;
    }
}

static void print(Cpu* c, Writer* w) {
    ThreadLog* L = &current_layout();
    if (L->depth) {
        guest_call(c, GA(ARABIC_PRINT_IMPL));
        return;
    }
    const u16* str = (const u16*)c->x[1];
    s32 len = (s32)c->x[2], nwidths = (s32)c->x[3];
    const float* widths = (const float*)c->x[5];
    Cpu initial = *c;
    L->n = 0; L->nlines = 0; L->has_rtl = 0;
    u8 saved[sizeof(Writer)];
    memcpy(saved, w, sizeof(Writer));
    s32 count0 = w->buf ? w->buf->count : 0;

    L->depth++;
    guest_call(c, GA(ARABIC_PRINT_IMPL));
    L->depth--;

    // Too wide: print again from the same state with the planned breaks; the
    // engine measures, aligns and places the new lines itself.
    // A box far too small for the wrapped text is not a text box for it (an
    // anchor the text overflows on purpose): leave that layout alone.
    int rows = 0, lines = 0;
    float limit = wrap_limit(L, w, &rows);
    if (limit > 0.0f && str && len > 0 && plan_wrap(L, w, str, len, nwidths, widths, limit, &lines) &&
        (rows == 0 || lines <= 2 * rows + 1)) {
        memcpy(w, saved, sizeof(Writer));
        if (w->buf) w->buf->count = count0;
        L->n = 0;
        L->plan_str = str;
        *c = initial;
        L->depth++;
        guest_call(c, GA(ARABIC_PRINT_IMPL));
        L->depth--;
        L->plan_str = nullptr;
        L->plan_n = 0;
    }
    reorder(L, w->buf, str, len);
}

// The cache is populated from base letters before the reader selects a contextual form.
// Replay the same registration with only w1 changed. Bit 0 of the result is set for a glyph that is new to the cache:
// the callers count these, one per character, and only draw the cache again if there are any. So the letter is new if
// any of its forms is.
static void register_forms(Cpu* c, uint64_t target) {
    u32 code = (u32)c->x[1];
    Cpu initial = *c;
    guest_call(c, target);
    Cpu result = *c;
    auto add = [&](u32 form) {
        if (!form) return;
        *c = initial;
        c->x[1] = form;
        guest_call(c, target);
        result.x[0] |= c->x[0] & 1;
    };
    if (const ShapeRow* sr = row(code)) {
        add(sr->iso);
        add(sr->fin);
        add(sr->ini);
        add(sr->med);
        if (code == kLam)
            for (u32 f = 0xFEF5; f <= 0xFEFC; ++f) add(f);
    }
    *c = result;
}

// Once a pane has shown prose, keep short follow-up lines aligned to the same edge, whichever thread prints them.
static const int kStickySlots = 512;
static const TextBox* g_sticky[kStickySlots];
static std::mutex sticky_mutex;

static u32 sticky_hash(const TextBox* tb) {
    return (u32)(((u64)tb >> 4) ^ ((u64)tb >> 14)) & (kStickySlots - 1);
}

// The slot of tb that holds v (null: a free one).
static const TextBox** sticky_slot(const TextBox* tb, const TextBox* v) {
    for (u32 i = 0; i < 8; ++i) {
        const TextBox** slot = &g_sticky[(sticky_hash(tb) + i) & (kStickySlots - 1)];
        if (*slot == v) return slot;
    }
    return nullptr;
}

// A message box whose text the game starts at the left (T_Mes_00). In a right-to-left language everything in it starts at
// the right: a first line like "But..." is no prose by itself, just as "Saving..." isn't, which is a label and stays.
static bool is_dialogue(const TextBox* tb) {
    return (tb->flags2 & 3) == 1 && !strncmp(tb->name, "T_Mes_", 6);
}

// The title of a dungeon or a hint in Dampé's lists. All of them stay where the game puts them: only some read like prose,
// which would mix the sides in one list, and at the other side they'd come close to the "Cleared" stamp.
static bool is_list_title(const TextBox* tb) { return !strcmp(tb->name, "T_TaskName_00"); }

static bool is_sticky(const TextBox* tb) {
    if (is_dialogue(tb)) return true;
    std::lock_guard<std::mutex> lock(sticky_mutex);
    return sticky_slot(tb, tb);
}

static void make_sticky(const TextBox* tb) {
    std::lock_guard<std::mutex> lock(sticky_mutex);
    if (sticky_slot(tb, tb)) return;
    const TextBox** slot = sticky_slot(tb, nullptr);
    *(slot ? slot : &g_sticky[sticky_hash(tb)]) = tb;
}

static void forget_sticky(const TextBox* tb) {
    std::lock_guard<std::mutex> lock(sticky_mutex);
    if (const TextBox** slot = sticky_slot(tb, tb)) *slot = nullptr;
}

// Sentence-like text: ends with . ! ? ؟ (not an ellipsis) or has five words.
static bool looks_like_prose(const u16* s, u32 len) {
    if (!s) return false;
    u32 words = 0;
    bool in_word = false;
    u32 last = 0, before_last = 0, third = 0;
    for (u32 i = 0; i < len && s[i]; ++i) {
        u32 c = s[i];
        if (c == 0x0E) { if (i + 3 >= len) break; i += 3 + (s[i + 3] >> 1); continue; }
        if (c == 0x0F) { i += 2; continue; }
        bool space = c == ' ' || c == '\n' || c == 0x3000;
        if (!space && c >= 0x20) {
            if (!in_word) ++words;
            third = before_last; before_last = last; last = c;
        }
        in_word = !space;
    }
    if (words >= 5) return true;
    while (last == 0x00BB || last == 0x00AB || last == '"' || last == ')') { last = before_last; before_last = third; third = 0; }
    if (last == '.') return !(before_last == '.');
    return last == '!' || last == '?' || last == 0x061F;
}

// How far to move a line to the left so that its ink stays inside the pane [left, right] when it is placed at dx.
// The pen ends at the pane's right edge, but italic glyphs reach past it: the text shader moves the top of a glyph by
// its italic, and the bottom by the part of it that its height leaves over.
static float ink_overflow(const ThreadLog* L, const DispBuf* b, const Line& ln, float dx, float left, float right) {
    float over = 0.0f, room = right - left;
    if (!b->attrs || !(b->line_height > 0.0f)) return 0.0f;
    for (u32 k = ln.first; k < ln.first + ln.count; ++k) {
        u32 rec = L->g[k].rec;
        if (rec == 0xFFFFFFFFu || (s32)rec >= b->count) continue;
        const CharAttr& a = b->attrs[rec];
        float top = a.italic, bottom = top - top * a.h / b->line_height;
        float ink_left = a.x + dx + (top < bottom ? top : bottom);
        float ink_right = a.x + a.w + dx + (top < bottom ? bottom : top);
        if (ink_right - right > over) over = ink_right - right;
        if (ink_left - left < room) room = ink_left - left;
    }
    return room <= 0.0f ? 0.0f : over < room ? over : room;
}

// An answer to a question. It isn't moved as prose is, "No" or "No way!": the pane reaches past its button, so text at
// the pane's other edge comes out beside it, and the next question's answer there with it.
static bool is_answer(const TextBox* tb) { return !strncmp(tb->name, "T_Choice", 8); }

// The button an answer is drawn on, beside it in the layout.
static const TextBox* answer_button(const TextBox* tb) {
    if (!tb->parent) return nullptr;
    const ListNode* root = &tb->parent->kids;
    for (const ListNode* n = root->next; n && n != root; n = n->next) {
        const TextBox* p = (const TextBox*)((const u8*)n - __builtin_offsetof(TextBox, link));
        if (!strncmp(p->name, "W_Choice", 8)) return p;
    }
    return nullptr;
}

static void textbox_end(Writer* w, const TextBox* tb) {
    ThreadLog* L = &current_layout();
    L->tb = 0;
    if (is_list_title(tb)) return;
    if (L->depth != 0 || !L->has_rtl || L->nlines <= 0 || !w->buf) return;

    bool answer = is_answer(tb);
    bool prose = !answer && (L->nlines > 1 || looks_like_prose(tb->text, tb->text_len) || is_sticky(tb));
    // An answer the game starts at the left of its button starts at the right, as far from the button's edge
    const TextBox* button = answer && (tb->flags2 & 3) == 1 ? answer_button(tb) : nullptr;
    // An effect draws the pane from a texture of its own size, which cuts off what lies outside.
    bool cut_off = tb->pane_flags & 2;
    if (!prose && !button && !cut_off) return;
    if (prose) make_sticky(tb);

    float width = tb->width;
    float sum;  // pane left + pane right in writer coordinates
    switch (tb->flags2 & 3) {
    case 1: sum = width; break;    // text position left: pane spans [0, W]
    case 2: sum = -width; break;   // right: [-W, 0]
    default: sum = 0.0f; break;    // centre: [-W/2, W/2]
    }
    float mirror = button ? sum + 2.0f * (button->x - tb->x) : sum;  // twice the middle of the button or pane
    for (int li = 0; li < L->nlines; ++li) {
        Line& ln = L->lines[li];
        float dx = prose || button ? mirror - (ln.left + ln.right) : 0.0f;
        if (button && dx < 0.0f) dx = 0.0f;  // (as long as the button: where the game puts it)
        if (cut_off) dx -= ink_overflow(L, w->buf, ln, dx, (sum - width) * 0.5f, (sum + width) * 0.5f);
        for (u32 k = ln.first; k < ln.first + ln.count; ++k)
            move_record(w->buf, L->g[k].rec, dx, false);
    }
    L->nlines = 0;
}

} // namespace

extern "C" int rt_arabic(Cpu* c, uint64_t site) {
    // Zero runs the original instruction. Check before reading guest memory or creating thread-local state.
    if (!g_rtl_layout) return 0;
    if (site == GA(ARABIC_READ_SITE)) {
        // mov w0,w8 after the reader advanced x9 by one UTF-16 unit. Leave the store and return intact.
        const u16* p = (const u16*)c->x[9] - 1;
        c->x[8] = read_char((void*)c->x[0], p, text_end(c, p), (u32)c->x[8]);
        return 0;
    }
    Writer* w = (Writer*)c->x[0];
    if (site == GA(ARABIC_BEGIN_SITE)) {
        auto& layout = current_layout();
        layout.tb = (const TextBox*)c->x[19];
        layout.has_rtl = 0;
        // The buffer still counts the glyphs of the box's previous text here. None: the box or its buffer is new, so
        // what is known about this address may be about another box.
        if (!layout.tb->disp || !layout.tb->disp->count) forget_sticky(layout.tb);
        return 0;
    }
    if (site == GA(ARABIC_END_SITE) || site == GA(ARABIC_END_LINES_SITE)) {
        textbox_end(w, (const TextBox*)c->x[19]);
        return 0;
    }
    if (site == GA(ARABIC_GLYPH_SITE)) {
        if (!current_layout().depth) return 0;
        print_glyph(c, w);
    } else if (site == GA(ARABIC_PRINT_SITE) || site == GA(ARABIC_PRINT_LINES_SITE)) {
        print(c, w);
    } else if (site == GA(ARABIC_REGISTER_SITE) || site == GA(ARABIC_REGISTER_UTF8_SITE) || site == GA(ARABIC_BULK_SITE)) {
        if (!row((u32)c->x[1])) return 0;
        register_forms(c, site == GA(ARABIC_BULK_SITE) ? GA(ARABIC_REGISTER_BULK) : GA(ARABIC_REGISTER_CHAR));
    } else {
        return 0;
    }
    return 1;
}
