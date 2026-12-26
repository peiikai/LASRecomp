// Arabic in the menus (a mod's name or description, a file name): ImGui draws code points left to right as they come,
// so text with Arabic in it is handed over as it looks: letters in their joined forms (U+FB50 to U+FEFC) and each line
// in visual order. The shaping and the bidi rules are the game text's own (runtime/arabic.h: UAX #9 without explicit
// embeddings). Lam-alef becomes its ligature and vowel marks are left out, as in the game's text.
#include <stdint.h>
#include <float.h>
#include <string.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "i18n.h"
#include "imgui.h"
#include "imgui_internal.h"  // (ImTextCharFromUtf8, ImTextCharToUtf8)
#include "../arabic.h"

namespace {
std::vector<uint16_t> decode(const char *s) {
    std::vector<uint16_t> out;
    for (const char *p = s; *p;) {
        unsigned c = 0;
        int n = ImTextCharFromUtf8(&c, p, NULL);
        if (!n) break;
        p += n;
        out.push_back(c < 0x10000 ? (uint16_t)c : 0xFFFD);  // (the atlas is BMP-only)
    }
    return out;
}

void encode(const uint16_t *c, int n, std::string &out) {
    char b[5];
    for (int i = 0; i < n; i++) {
        out += ImTextCharToUtf8(b, c[i]);  // (NUL-terminated)
    }
}

bool arabic_in(const std::vector<uint16_t> &t) {
    for (uint16_t c : t)
        if (rtl::is_rtl_char(c)) return true;
    return false;
}

// the letters in their joined forms, logical order (the ligature's dropped alef and the marks left out)
std::vector<uint16_t> shaped(const std::vector<uint16_t> &t) {
    std::vector<uint16_t> out;
    rtl::ReaderState st = {};
    const u16 *b = t.data(), *end = b + t.size();
    for (const u16 *p = b; p < end; p++) {
        u32 c = *p;
        if (c == '\n') { st.prev_joins = st.skip_alef = 0; out.push_back('\n'); continue; }
        u32 s = rtl::read_shaped(st, p, end, c);
        if (s != rtl::kZwsp) out.push_back((uint16_t)s);
    }
    return out;
}

uint16_t mirrored(uint16_t c) {
    switch (c) {
    case '(': return ')'; case ')': return '(';
    case '[': return ']'; case ']': return '[';
    case '{': return '}'; case '}': return '{';
    case '<': return '>'; case '>': return '<';
    case 0x00AB: return 0x00BB; case 0x00BB: return 0x00AB;
    case 0x2039: return 0x203A; case 0x203A: return 0x2039;
    case 0xFF08: return 0xFF09; case 0xFF09: return 0xFF08;
    case 0xFF3B: return 0xFF3D; case 0xFF3D: return 0xFF3B;
    }
    return c;
}

// one line, in the order it's seen (para: the paragraph's direction, from its first strong letter)
void visual_line(const uint16_t *c, int n, int para, std::string &out) {
    while (n > 0 && c[n - 1] == ' ') n--;  // (a wrapped line's trailing space would move to its start)
    if (n <= 0) return;
    std::vector<u8> types((size_t)n), levels((size_t)n);
    std::vector<u16> order((size_t)n), line((size_t)n);
    int maxl = rtl::resolve_levels(c, n, para, types.data(), levels.data());
    rtl::visual_order(levels.data(), n, maxl, order.data());
    for (int v = 0; v < n; v++) {
        int i = order[(size_t)v];
        line[(size_t)v] = (levels[(size_t)i] & 1) && rtl::is_mirrored(c[i]) ? mirrored(c[i]) : c[i];
    }
    encode(line.data(), n, out);
}
}  // namespace

bool i18n_has_rtl(const char *s) { return s && *s && arabic_in(decode(s)); }

std::string i18n_rtl_glyphs(const char *s) {
    std::vector<uint16_t> t = decode(s ? s : "");
    if (!arabic_in(t)) return std::string();
    std::vector<uint16_t> f = shaped(t);
    std::string out;
    encode(f.data(), (int)f.size(), out);
    return out;
}

// the lines as drawn, each with its direction: a paragraph (a line of the text's own) is right to left when its first
// strong letter is Arabic, and so are the lines it wraps into
const std::vector<VisualLine> &i18n_visual_lines(const char *s, float size, float wrap_w) {
    // (every frame for every row: the answers kept; a few hundred entries at most - names, descriptions, widths)
    static std::unordered_map<std::string, std::vector<VisualLine>> done;
    static const std::vector<VisualLine> none;
    if (!s || !*s) return none;
    // (wraps measured before the fonts were rebuilt used "?" widths for glyphs that weren't loaded yet: drop them)
    static int gen = -1;
    if (gen != i18n_fonts_gen()) done.clear(), gen = i18n_fonts_gen();
    std::string key = std::string(s) + '\x01' + std::to_string((int)(size * 4)) + '\x01' + std::to_string((int)wrap_w);
    auto it = done.find(key);
    if (it != done.end()) return it->second;
    if (done.size() > 4096) done.clear();
    std::vector<VisualLine> &lines = done[key];
    std::vector<uint16_t> t = decode(s);
    if (!arabic_in(t)) {
        const char *p = s;
        for (;;) {  // (as it is: its own lines, left to right)
            const char *nl = strchr(p, '\n');
            lines.push_back({nl ? std::string(p, nl) : std::string(p), false});
            if (!nl) break;
            p = nl + 1;
        }
        return lines;
    }
    std::vector<uint16_t> f = shaped(t);
    // each paragraph broken where it no longer fits (ImGui's word wrap on the joined letters, which keep their widths
    // in any order)
    std::string logical;
    encode(f.data(), (int)f.size(), logical);
    ImFont *font = wrap_w > 0 ? ImGui::GetFont() : NULL;
    float scale = font && font->FontSize > 0 ? size / font->FontSize : 1;
    const char *p = logical.c_str(), *end = p + logical.size();
    for (;;) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        std::vector<uint16_t> para_text = decode(std::string(p, le).c_str());
        int para = rtl::first_strong(para_text.data(), (int)para_text.size()) == 1 ? 1 : 0;
        if (p == le) lines.push_back({std::string(), false});  // (an empty line kept)
        for (const char *q = p; q < le;) {
            const char *brk = font ? font->CalcWordWrapPositionA(scale, q, le, wrap_w) : le;
            if (brk <= q) brk = q + 1;  // (one glyph wider than the room: on a line of its own)
            while (brk < le && (*brk & 0xC0) == 0x80) brk++;  // (a whole UTF-8 character)
            if (brk > le) brk = le;
            std::vector<uint16_t> seg = decode(std::string(q, brk).c_str());
            lines.push_back({std::string(), para == 1});
            visual_line(seg.data(), (int)seg.size(), para, lines.back().text);
            q = brk;
            while (q < le && *q == ' ') q++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return lines;
}

std::string i18n_visual(const char *s, float size, float wrap_w) {
    if (!s || !*s) return std::string();
    if (!i18n_has_rtl(s)) return s;
    const std::vector<VisualLine> &lines = i18n_visual_lines(s, size, wrap_w);
    std::string out;
    for (size_t i = 0; i < lines.size(); i++) out += (i ? "\n" : "") + lines[i].text;
    return out;
}

void i18n_text_rtl(ImDrawList *dl, ImFont *font, float size, ImVec2 pos, ImU32 col, const char *s, float wrap_w) {
    for (const VisualLine &l : i18n_visual_lines(s, size, wrap_w)) {
        float x = pos.x;
        if (l.rtl && wrap_w > 0) x += wrap_w - font->CalcTextSizeA(size, FLT_MAX, 0, l.text.c_str()).x;
        dl->AddText(font, size, ImVec2(x, pos.y), col, l.text.c_str());
        pos.y += size;  // (ImGui's own line height for a font at this size)
    }
}
