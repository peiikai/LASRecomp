// Host-only. The call stand-in records font requests and emits unit-width synthetic glyphs.
#include <cassert>
#include <cstring>
#include <thread>
#include <vector>
#include "../runtime/arabic.cpp"

static GameAddrs sites;
const GameAddrs *g_ga = &sites;
static std::vector<u32> requests;
static u32 new_glyph;  // the one the font cache doesn't have yet
static int passes;
static int16_t italic;
static const float icon_step = 0.25f;  // how far the tag of a button icon moves the pen before it draws, and back after

// PrintImpl's and CalcRect's readers and the end of the text in their stack frames.
enum { PRINT_READER = 0xa0, PRINT_END = 0xc8, RECT_READER = 0xf8, RECT_END = 0x128 };

static u32 read(Cpu *c, const u16 *p, uintptr_t reader = PRINT_READER) {
    reader += c->sp;
    c->x[0] = reader;
    c->x[8] = *p;
    c->x[9] = (uintptr_t)(p + 1);
    assert(rt_arabic(c, GA(ARABIC_READ_SITE)) == 0);
    assert(c->x[9] == (uintptr_t)(p + 1) && c->x[0] == reader);
    return c->x[8];
}

extern "C" void guest_call(Cpu *c, uint64_t target) {
    if (target == GA(ARABIC_REGISTER_CHAR) || target == GA(ARABIC_REGISTER_BULK)) {
        assert(c->x[2] == 42 && c->x[5] == 15);
        requests.push_back(c->x[1]);
        c->x[0] = c->x[1] == new_glyph;
        c->x[2] = 0;
        return;
    }
    Writer *w = (Writer *)c->x[0];
    if (target == GA(ARABIC_CHAR_PRINT)) {
        CharAttr &a = w->buf->attrs[w->buf->count++];
        a.x = w->cursor_x++;
        a.y = w->cursor_y;
        a.w = a.h = 1;
        a.u0 = 0;
        a.u1 = 1;
        a.italic = italic;
        return;
    }
    assert(target == GA(ARABIC_PRINT_IMPL));
    ++passes;
    const u16 *text = (const u16 *)c->x[1];
    assert(w->cursor_x == 0 && w->buf->count == 0);
    ST64(c->sp + PRINT_END, text + c->x[2]);
    for (int i = 0; i < (int)c->x[2]; ++i) {
        u32 code = read(c, text + i);
        if (code == '\n') {
            w->cursor_x = 0;
            w->cursor_y += 2;
            continue;
        }
        if (code == 14 && text[i + 1] == 1 && text[i + 2] == 1) {  // a button icon
            static const u16 icon[] = {'B', 0};
            w->cursor_x += icon_step;
            c->x[0] = (uintptr_t)w;
            c->x[26] = *icon;
            ST64(c->sp + PRINT_READER, icon + 1);
            assert(rt_arabic(c, GA(ARABIC_GLYPH_SITE)) == 1);
            w->cursor_x -= icon_step;
            i += 3 + text[i + 3] / 2;
            continue;
        }
        c->x[0] = (uintptr_t)w;
        c->x[26] = code;
        ST64(c->sp + PRINT_READER, text + i + 1);
        assert(rt_arabic(c, GA(ARABIC_GLYPH_SITE)) == 1);
    }
    c->x[1] = 0;
    c->v[0] = passes;
}

// A zero result leaves the original instruction in charge. Check its inputs and the existing layout
// byte for byte, including a colour tag, a button icon, a word stored shaped and
// reversed and an Arabic character in a player name.
static void check_passthrough() {
    assert(!g_rtl_layout);
    const u16 original[] = {0xfe96, 0xfef4, 0xfe91, 'P', 'l', 'a', 'y', ' ', 14, 0, 3, 2, 1, 0xe001, 15, 0, 3,
                            0x00e9, 0x65e5, 0x672c, '1', '2', 0x628, 0};
    u16 text[sizeof original / sizeof *original];
    memcpy(text, original, sizeof text);
    CharAttr glyphs[32] = {};
    glyphs[0].x = 12;
    glyphs[0].color0 = 0xff00ff00;
    DispBuf buf = {};
    buf.attrs = glyphs;
    buf.count = 1;
    Writer writer = {};
    writer.buf = &buf;
    writer.cursor_x = 23;
    TextBox box = {};
    box.text = text;
    box.disp = &buf;
    box.text_len = sizeof text / sizeof *text - 1;
    box.flags2 = 1;
    strcpy(box.name, "T_Mes_00");
    unsigned char layout[sizeof glyphs];
    memcpy(layout, glyphs, sizeof glyphs);
    Cpu c = {};
    c.x[0] = (uintptr_t)&writer;
    c.x[1] = (uintptr_t)text;
    c.x[2] = box.text_len;
    c.x[19] = (uintptr_t)&box;
    auto untouched = [&](uint64_t site) {
        Cpu before;
        memcpy(&before, &c, sizeof c);
        assert(rt_arabic(&c, site) == 0);
        assert(!memcmp(&c, &before, sizeof c));
    };
    for (auto site : {GA(ARABIC_BEGIN_SITE), GA(ARABIC_PRINT_SITE), GA(ARABIC_PRINT_LINES_SITE),
                      GA(ARABIC_END_SITE), GA(ARABIC_END_LINES_SITE)})
        untouched(site);
    for (unsigned i = 0; i < box.text_len; ++i) {
        c.x[1] = c.x[8] = c.x[26] = text[i];
        c.x[9] = (uintptr_t)(text + i + 1);
        for (auto site : {GA(ARABIC_READ_SITE), GA(ARABIC_GLYPH_SITE), GA(ARABIC_REGISTER_SITE),
                          GA(ARABIC_REGISTER_UTF8_SITE), GA(ARABIC_BULK_SITE)})
            untouched(site);
    }
    assert(!memcmp(text, original, sizeof text) && !memcmp(glyphs, layout, sizeof glyphs));
    assert(buf.count == 1 && writer.cursor_x == 23 && !passes && requests.empty());
}

// The text ends where the game says, whatever lies there or a tag claims. Each text has its own allocation, without a
// terminator, for the address sanitizer.
static void check_text_end(Cpu *c) {
    for (auto frame : {std::pair{PRINT_READER, PRINT_END}, std::pair{RECT_READER, RECT_END}}) {
        auto first = [&](const std::vector<u16> &text, size_t len) {
            std::vector<u16> heap(text);
            heap.shrink_to_fit();
            ST64(c->sp + frame.second, heap.data() + len);
            u32 shape = read(c, heap.data(), frame.first);
            for (size_t i = 1; i < heap.size(); i++) read(c, heap.data() + i, frame.first);
            return shape;
        };
        assert(first({0x628, 0x628}, 2) == 0xfe91);
        assert(first({0x628, 0x628}, 1) == 0xfe8f);
        assert(first({0x628}, 1) == 0xfe8f);
        assert(first({0x628}, 0) == 0xfe8f);
        assert(first({0x644}, 1) == 0xfedd);
        assert(first({0x628, 0x64e}, 2) == 0xfe8f);
        // Tags cut off at every length, and payload sizes past the end of the text
        assert(first({0x628, 14}, 2) == 0xfe8f);
        assert(first({0x628, 14, 1}, 3) == 0xfe8f);
        assert(first({0x628, 14, 1, 2}, 4) == 0xfe8f);
        assert(first({0x628, 14, 1, 2, 0}, 5) == 0xfe8f);
        assert(first({0x628, 14, 1, 2, 2, 0x628}, 6) == 0xfe8f);
        assert(first({0x628, 14, 1, 2, 4, 0x628}, 6) == 0xfe8f);
        assert(first({0x628, 14, 1, 2, 0xffff, 0x628}, 6) == 0xfe8f);
        assert(first({0x628, 15}, 2) == 0xfe8f);
        assert(first({0x628, 15, 1, 2}, 4) == 0xfe8f);
        assert(first({0x628, 15, 1, 2, 0x628}, 5) == 0xfe91);
    }
    const u16 pair[] = {0x628, 0x628};
    assert(read(c, pair, 16) == 0xfe8f);  // a reader without a known end: nothing after the letter counts
}

int main() {
    int id = 0;
#define GA_ADDR(name, value) sites.name = ++id;
#include "../runtime/game_addresses/patches_v1_0_0.h"
#include "../runtime/game_addresses/runtime_v1_0_0.h"
#undef GA_ADDR
    check_passthrough();
    g_rtl_layout = true;  // (the flag alone turns the hooks on: this test has no language pack)
    alignas(8) u8 stack[512] = {};
    Cpu c = {};
    c.sp = (uintptr_t)stack;
    check_text_end(&c);
    u16 tagged[] = {0x628, 14, 1, 2, 2, 99, 0x644, 0x64e, 0x627, 0};
    ST64(c.sp + PRINT_END, tagged + 9);
    ST64(c.sp + RECT_END, tagged + 9);
    assert(read(&c, tagged) == 0xfe91);
    assert(read(&c, tagged + 1) == 14);
    assert(read(&c, tagged + 6) == 0xfefc);
    assert(read(&c, tagged + 7) == 0x200b);
    assert(read(&c, tagged + 8) == 0x200b);
    assert(read(&c, tagged + 9) == 0);
    assert(read(&c, tagged + 8, RECT_READER) == 0xfe8d);

    for (auto site : {GA(ARABIC_REGISTER_SITE), GA(ARABIC_REGISTER_UTF8_SITE), GA(ARABIC_BULK_SITE)}) {
        // The result says "new" for the letter or any of its forms (first, middle and last request here)
        for (u32 fresh : {0, 0x644, 0xfee0, 0xfefc}) {
            new_glyph = fresh;
            requests.clear();
            c.x[1] = 0x644;
            c.x[2] = 42;
            c.x[5] = 15;
            assert(rt_arabic(&c, site) == 1);
            assert(c.x[0] == (fresh != 0) && c.x[2] == 0);
            assert(requests.size() == 13 && requests[4] == 0xfee0 && requests.back() == 0xfefc);
        }
        requests.clear();
        for (u32 other : {(u32)'a', 0x64eu}) {  // (a vowel mark is read as U+200B, which needs no glyph)
            c.x[1] = other;
            assert(rt_arabic(&c, site) == 0 && c.x[1] == other && requests.empty());
        }
    }

    CharAttr attrs[64] = {};
    DispBuf buf = {};
    buf.attrs = attrs;
    TextBox box = {};
    box.disp = &buf;
    box.width = 5;
    box.height = 4;
    box.flags2 = 1;
    auto draw = [&](const u16 *text, int n, float limit) {
        Writer writer = {};
        writer.buf = &buf;
        writer.width_limit = limit;
        passes = 0;
        box.text = text;
        box.text_len = n;
        c.x[0] = (uintptr_t)&writer;
        c.x[1] = (uintptr_t)text;
        c.x[2] = n;
        c.x[19] = (uintptr_t)&box;
        assert(!rt_arabic(&c, GA(ARABIC_BEGIN_SITE)));
        buf.count = 0;  // (the call at this site)
        assert(rt_arabic(&c, GA(ARABIC_PRINT_SITE)) == 1);
        assert(c.v[0] == (unsigned)passes);
        c.x[0] = (uintptr_t)&writer;
        assert(!rt_arabic(&c, GA(ARABIC_END_SITE)));
    };
    const u16 mixed[] = {0x628, ' ', '1', '2', '\n', 'L', '+', 'R', 0};
    draw(mixed, 8, kNoLimit);
    assert(passes == 1 && buf.count == 7);
    assert(attrs[0].x > attrs[2].x && attrs[2].x < attrs[3].x);
    assert(attrs[4].x < attrs[5].x && attrs[5].x < attrs[6].x);
    const u16 wrap[] = {0x628, 0x628, ' ', 0x628, 0x628, '!', 0};
    draw(wrap, 6, 5);
    assert(passes == 2 && buf.count == 5);
    assert(attrs[0].x == 4 && attrs[1].x == 3 && attrs[2].y > attrs[1].y);
    assert(wrap[2] == ' ');
    const u16 plain[] = {'a','b','c',0};
    draw(plain, 3, kNoLimit);
    assert(passes == 1 && attrs[0].x == 0 && attrs[2].x == 2);

    // A short line after prose stays at the right edge of its box, but not in a new box at the same address
    const u16 name[] = {0x628, 0x628, 0};
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 4 && attrs[1].x == 3);
    buf.count = 0;
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 1 && attrs[1].x == 0);
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 1 && attrs[1].x == 0);
    draw(wrap, 6, 5);
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 4 && attrs[1].x == 3);

    // Whichever thread prints it
    std::thread([&] { draw(name, 2, kNoLimit); }).join();
    assert(attrs[0].x == 4 && attrs[1].x == 3);
    std::thread([&] { buf.count = 0; draw(name, 2, kNoLimit); }).join();
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 1 && attrs[1].x == 0);
    draw(wrap, 6, 5);

    // The answer to a question isn't moved as prose is, whether it reads like a sentence or follows one that does
    buf.count = 0;
    strcpy(box.name, "T_Choice_00");
    const u16 shout[] = {0x628, 0x628, '!', 0};
    draw(shout, 3, kNoLimit);
    assert(attrs[0].x == 2 && attrs[1].x == 1 && attrs[2].x == 0);
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 1 && attrs[1].x == 0);

    // On a button, it starts as far from the right edge as the game starts it from the left one. The button's middle is
    // half a unit left of the pane's here, so the text ends at 4 in a pane that ends at 5.
    TextBox group = {}, other = {}, button = {};
    strcpy(group.name, "N_Choice_00");
    strcpy(other.name, "C_GameMain_00");
    strcpy(button.name, "W_Choice_00");
    box.parent = other.parent = button.parent = &group;
    group.kids.next = &other.link;
    other.link.next = &box.link;
    box.link.next = &button.link;
    button.link.next = &group.kids;
    box.x = -3;
    button.x = -3.5f;
    const u16 number[] = {0x628, ' ', '1', '2', 0};
    const u16 full[] = {0x628, 0x628, 0x628, 0x628, 0x628, 0};
    for (int count : {0, 1}) {  // in a new box and after another question
        buf.count = count;
        draw(shout, 3, kNoLimit);
        assert(attrs[0].x == 3 && attrs[1].x == 2 && attrs[2].x == 1);
        buf.count = count;
        draw(name, 2, kNoLimit);
        assert(attrs[0].x == 3 && attrs[1].x == 2);
        draw(number, 4, kNoLimit);
        assert(attrs[0].x == 3 && attrs[2].x == 0 && attrs[3].x == 1);
        draw(full, 5, kNoLimit);  // too long: where the game puts it
        assert(attrs[0].x == 4 && attrs[4].x == 0);
        draw(plain, 3, kNoLimit);
        assert(attrs[0].x == 0 && attrs[2].x == 2);
    }
    std::thread([&] { draw(name, 2, kNoLimit); }).join();
    assert(attrs[0].x == 3 && attrs[1].x == 2);
    box.flags2 = 0;  // an answer the game centres stays centred
    draw(shout, 3, kNoLimit);
    assert(attrs[0].x == 2 && attrs[2].x == 0);
    box.flags2 = 1;
    italic = 1;  // with an effect: the ink still ends inside the pane
    buf.line_height = 2;
    box.pane_flags = 2;
    button.x = -3;
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 3 && attrs[1].x == 2);
    button.x = -3.5f;
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 3 && attrs[1].x == 2);
    italic = 0;
    buf.line_height = 0;
    box.pane_flags = 0;
    strcpy(box.name, "T_Mes_00");
    draw(shout, 3, kNoLimit);
    assert(attrs[0].x == 4 && attrs[2].x == 2);

    // The first line in a new dialogue box starts at the right, whatever it ends with. Labels, text the game centres and
    // left-to-right text stay.
    auto first = [&](const char *pane, std::vector<u16> text) {
        strcpy(box.name, pane);
        buf.count = 0;
        draw(text.data(), text.size(), kNoLimit);
        return attrs[0].x;
    };
    box.width = 10;
    for (std::vector<u16> end : {std::vector<u16>{'.', '.', '.'}, {0x2026}, {'.', '.', '.', 0xbb}, {'.', '.', '.', '"'},
                                 {'.', '.', '.', ')'}, {0x266a}, {0x60c}, {'-'}, {0x628}}) {
        std::vector<u16> line = {0x628, 0x628};
        line.insert(line.end(), end.begin(), end.end());
        float left = line.size() - 1;
        assert(first("T_Mes_00", line) == 9 && attrs[1].x == 8);
        assert(first("T_Info_00", line) == left);
        box.flags2 = 0;
        assert(first("T_Mes_01", line) == left);
        box.flags2 = 1;
    }
    assert(first("T_Mes_00", {'.', '.', '.'}) == 9 && attrs[2].x == 7);  // silence has no direction of its own
    assert(first("T_Mes_00", {'.', '.', '!'}) == 9 && attrs[2].x == 7);
    assert(first("T_Info_00", {'.', '.', '.'}) == 0);
    // Nor have digits: "1، 2, 12:30!" is read from the right, each number and time as it is
    std::vector<u16> count = {'1', 0x60c, ' ', '2', ',', ' ', '1', '2', ':', '3', '0', '!'};
    assert(first("T_Mes_00", count) == 9 && attrs[1].x == 8 && attrs[3].x == 6 && attrs[4].x == 5);
    assert(attrs[6].x == -1 && attrs[7].x == 0 && attrs[8].x == 1 && attrs[10].x == 3 && attrs[11].x == -2);
    assert(first("T_Info_00", count) == 0 && attrs[11].x == 11);
    // Icons move, but keep their order
    assert(first("T_Mes_00", {0xe0e0, 0xe0e1, '.'}) == 7 && attrs[1].x == 8 && attrs[2].x == 9);
    // A drawing of digits and icons that the game centres stays
    box.flags2 = 0;
    assert(first("T_Mes_01", {'3', 0xe0e0, ' ', '4', 0xe0e1, '\n', '2', 0xe0e2}) == 0 && attrs[4].x == 4 && attrs[6].x == 1);
    box.flags2 = 1;
    for (std::vector<u16> line : {std::vector<u16>{'a', 'b', '.', '.', '.'}, {'.', '.', 'a'}, {'1', '2', ' ', 'a'}, {0xe0e0, 'a'}})
        assert(first("T_Mes_00", line) == 0 && attrs[line.size() - 1].x == line.size() - 1);
    // and a line that is too long is wrapped there, as later ones are
    box.width = 4;
    first("T_Info_00", {0x628, 0x628, ' ', 0x628, '.', '.', '.'});
    assert(passes == 1);
    assert(first("T_Mes_00", {0x628, 0x628, ' ', 0x628, '.', '.', '.'}) == 3 && passes == 2);
    // The titles in a list stay at one side, those that read like prose too
    box.width = 10;
    for (int end : {0x628, int('!'), 0x61f}) assert(first("T_TaskName_00", {0x628, 0x628, ' ', (u16)end}) == 3 && attrs[3].x == 0);
    assert(first("T_Info_00", {0x628, 0x628, ' ', '!'}) == 9);
    box.width = 5;
    strcpy(box.name, "T_Info_00");

    // A pane with an effect cuts off what lies outside. Slanted glyphs, whose tops lean out by 1 and bottoms by 0.5
    // here, stay inside; the line breaks and any other pane are as before.
    italic = 1;
    buf.line_height = 2;
    for (int effect : {0, 2}) {
        box.pane_flags = effect;
        float edge = effect ? 4 : 5;
        draw(wrap, 6, 5);
        assert(passes == 2 && buf.count == 5 && attrs[2].y > attrs[1].y);
        assert(attrs[0].x == edge - 1 && attrs[1].x == edge - 2);
        assert(attrs[2].x == edge - 1 && attrs[3].x == edge - 2 && attrs[4].x == edge - 3);
        box.flags2 = 0;  // centred, with room at both ends (the pen of these glyphs ends at the centre)
        draw(wrap, 6, 5);
        assert(attrs[0].x == -1 && attrs[1].x == -2 && attrs[4].x == -3);
        box.flags2 = 1;
    }
    draw(plain, 3, kNoLimit);
    assert(attrs[0].x == 0 && attrs[2].x == 2);
    // A label in a new box stays where the game puts it, unless its ink is outside
    for (float width : {4.0f, 2.5f}) {
        buf.count = 0;
        box.width = width;
        draw(name, 2, kNoLimit);
        assert(attrs[0].x == (width == 4 ? 1 : 0.5) && attrs[1].x == attrs[0].x - 1);
    }
    box.width = 5;
    draw(wrap, 6, 5);
    // A button icon doesn't come closer to the text at its left when it starts the line than when it is inside one, in
    // the first line or a later one, alone or after another icon. The line starts where it did.
    {
        box.width = 20;
        const u16 lead[] = {14, 1, 1, 2, 0x12, 0x631, 0x62c, '\n', 14, 1, 1, 2, 0x12, 0x631, 0x62c};
        const float gap = 1.0f;  // from a letter to the icon at its right
        const int16_t slanted = italic;
        italic = 0;
        auto fresh = [&](const u16 *text, int n) { buf.count = 0; draw(text, n, kNoLimit); };
        fresh(lead, 7);
        assert(buf.count == 3 && attrs[2].x == 0 && attrs[1].x == 1 && attrs[0].x - attrs[1].x == gap);
        fresh(lead, 15);
        for (int k : {0, 3}) assert(attrs[k].x - attrs[k + 1].x == gap && attrs[k + 1].x - attrs[k + 2].x == 1);
        const u16 two[] = {14, 1, 1, 2, 4, '/', 14, 1, 1, 2, 5, 0x631, 0x62c};
        fresh(two, 13);
        assert(attrs[4].x == 0 && attrs[3].x == 1 && attrs[0].x - attrs[3].x == gap);
        // Inside a line it has the same distance
        const u16 inside[] = {0x631, 14, 1, 1, 2, 0x12, 0x62c};
        fresh(inside, 7);
        assert(attrs[2].x == 0 && attrs[1].x - attrs[2].x == gap && attrs[0].x - attrs[1].x == gap);
        // Slanted letters lean towards an icon at their right, so it is as much further away. A space is enough.
        italic = 1;
        fresh(lead, 7);
        assert(attrs[2].x == 0 && attrs[1].x == 1 && attrs[0].x - attrs[1].x == gap + 1);
        fresh(two, 13);
        assert(attrs[4].x == 0 && attrs[0].x - attrs[3].x == gap + 1 && attrs[2].x - attrs[0].x == 2);
        fresh(inside, 7);
        assert(attrs[1].x - attrs[2].x == gap + 1 && attrs[0].x - attrs[1].x == gap);
        const u16 spaced[] = {14, 1, 1, 2, 0x12, ' ', 0x631};
        fresh(spaced, 7);
        assert(attrs[2].x == 0 && attrs[0].x == 2);
        // Text without Arabic letters stays as the game laid it out
        const u16 back[] = {14, 1, 1, 2, 0x12, 'B', 'a'};
        fresh(back, 7);
        assert(attrs[0].x == icon_step && attrs[1].x == 1 && attrs[2].x == 2);
        italic = slanted;
        box.width = 5;
        draw(wrap, 6, 5);
    }
    // No further than the left edge
    box.width = 2;
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 0.5 && attrs[1].x == -0.5);
    box.width = 1;
    draw(name, 2, kNoLimit);
    assert(attrs[0].x == 0 && attrs[1].x == -1);
}
