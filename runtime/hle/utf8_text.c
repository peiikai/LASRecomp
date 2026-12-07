// The game turns its UTF-8 message text into UTF-16 / UTF-32 with libc++'s wstring_convert, which throws
// std::range_error on bytes that aren't valid UTF-8. On the Switch the event flow catches it (main+0x108e3d0 in
// v1.1.0 has a catch (std::exception&) around the step) and skips that step; recompiled code can't unwind to a catch
// (warp.c rt_cxa_throw), so here the game stopped. Translation mods whose tool wrote curly quotes as overlong bytes
// (C0 9C for U+201C) froze at the first arrow and a phone call (issue #919). The converters below decode as libc++'s
// do (same checks, BOM, maximum code point), but skip a byte that isn't part of a valid character instead of
// failing, and log where it was so a translator can find it. Valid text converts exactly as before.
// A character cut off at the end of the text is skipped too, where libc++ answers partial: the game only converts
// through wstring_convert::from_bytes, which passes the whole text at once and throws when no more comes (a
// translation saved as Latin-1 ends a line with a lone E9 for an é).
#include <stdint.h>
#include <stdio.h>

#include "../hle.h"

// codecvt layout (libc++): vtable, facet refcount, then unsigned long __maxcode_ and codecvt_mode __mode_.
#define CVT_MAXCODE(c) LD64((c)->x[0] + 0x10)
#define CVT_MODE(c) (*(const uint32_t *)(uintptr_t)((c)->x[0] + 0x18))
enum { CVT_OK, CVT_PARTIAL };
enum { CONSUME_HEADER = 4 };

// One character at p: its length, or -1 if it isn't valid or is cut off at end. libc++'s utf8_to_utf16 /
// utf8_to_ucs4 checks: no overlong forms, no surrogates, nothing above maxcode.
static int utf8_char(const uint8_t *p, const uint8_t *end, uint64_t maxcode, uint32_t *cp) {
    uint8_t c1 = p[0];
    if (c1 < 0x80) {
        if (c1 > maxcode) return -1;
        *cp = c1;
        return 1;
    }
    if (c1 < 0xC2) return -1;
    int n = c1 < 0xE0 ? 2 : c1 < 0xF0 ? 3 : c1 < 0xF5 ? 4 : 0;
    if (!n) return -1;
    for (int i = 1; i < n; i++) {
        if (p + i >= end) return -1;
        uint8_t ci = p[i], lo = 0x80, hi = 0xBF;
        if (i == 1) {
            if (c1 == 0xE0) lo = 0xA0;
            else if (c1 == 0xED) hi = 0x9F;
            else if (c1 == 0xF0) lo = 0x90;
            else if (c1 == 0xF4) hi = 0x8F;
        }
        if (ci < lo || ci > hi) return -1;
    }
    uint32_t v = n == 2 ? ((c1 & 0x1Fu) << 6) | (p[1] & 0x3Fu)
               : n == 3 ? ((c1 & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu)
                        : ((c1 & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
    if (v > maxcode) return -1;
    *cp = v;
    return n;
}

static void log_skip(const uint8_t *start, const uint8_t *p, const uint8_t *end) {
    static int logged;
    if (logged >= 32) return;
    logged++;
    char ctx[160];
    int k = 0;
    for (const uint8_t *q = p - start > 24 ? p - 24 : start; q < end && q < p + 8 && k < (int)sizeof ctx - 8; q++) {
        if (q == p) k += snprintf(ctx + k, sizeof ctx - k, "[%02X]", *q);
        else if (*q >= 0x20 && *q < 0x7F) ctx[k++] = (char)*q;
        else k += snprintf(ctx + k, sizeof ctx - k, "\\x%02X", *q);
    }
    ctx[k] = 0;
    LOG("[text] skipped a byte that isn't valid UTF-8 (byte %d of the text): %s\n", (int)(p - start), ctx);
}

// do_in(state, frm, frm_end, frm_nxt&, to, to_end, to_nxt&); wide is 2 (UTF-16) or 4 (UCS-4).
static void utf8_do_in(Cpu *c, int wide) {
    const uint8_t *frm = (const uint8_t *)(uintptr_t)c->x[2], *end = (const uint8_t *)(uintptr_t)c->x[3];
    uint8_t *to = (uint8_t *)(uintptr_t)c->x[5], *to_end = (uint8_t *)(uintptr_t)c->x[6];
    uint64_t maxcode = CVT_MAXCODE(c);
    const uint8_t *p = frm;
    if ((CVT_MODE(c) & CONSUME_HEADER) && end - p >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) p += 3;
    int r = CVT_OK;
    while (p < end) {
        uint32_t cp;
        int n = utf8_char(p, end, maxcode, &cp);
        if (n < 0) {  // (the Switch would have dropped the whole step: drop just this byte)
            log_skip(frm, p, end);
            p++;
            continue;
        }
        int units = wide == 2 && cp >= 0x10000 ? 2 : 1;
        if (to_end - to < units * wide) { r = CVT_PARTIAL; break; }  // (the caller grows its buffer, calls again)
        if (wide == 4) {
            ST32((uintptr_t)to, cp);
        } else if (units == 2) {
            ST16((uintptr_t)to, 0xD800 + ((cp - 0x10000) >> 10));
            ST16((uintptr_t)to + 2, 0xDC00 + ((cp - 0x10000) & 0x3FF));
        } else {
            ST16((uintptr_t)to, cp);
        }
        to += units * wide;
        p += n;
    }
    *(uint64_t *)(uintptr_t)c->x[4] = (uint64_t)(uintptr_t)p;
    *(uint64_t *)(uintptr_t)c->x[7] = (uint64_t)(uintptr_t)to;
    c->x[0] = (uint64_t)r;
}

HLE_FUNC("_ZNKSt3__120__codecvt_utf8_utf16IDsE5do_inER11__mbstate_tPKcS5_RS5_PDsS7_RS7_", rt_utf8_utf16_in) {
    utf8_do_in(c, 2);
}
HLE_FUNC("_ZNKSt3__114__codecvt_utf8IDiE5do_inER11__mbstate_tPKcS5_RS5_PDiS7_RS7_", rt_utf8_ucs4_in) {
    utf8_do_in(c, 4);
}
