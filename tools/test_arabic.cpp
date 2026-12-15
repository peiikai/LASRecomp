// Host-only. The call stand-in records font requests and emits unit-width synthetic glyphs.
#include <cassert>
#include <cstring>
#include <vector>
#include "../runtime/arabic.cpp"

static GameAddrs sites;
const GameAddrs *g_ga = &sites;
static std::vector<u32> requests;
static int passes;

static u32 read(Cpu *c, const u16 *p, uintptr_t reader) {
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
        c->x[0] = c->x[1];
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
        return;
    }
    assert(target == GA(ARABIC_PRINT_IMPL));
    ++passes;
    const u16 *text = (const u16 *)c->x[1];
    assert(w->cursor_x == 0 && w->buf->count == 0);
    for (int i = 0; i < (int)c->x[2]; ++i) {
        u32 code = read(c, text + i, c->sp);
        if (code == '\n') {
            w->cursor_x = 0;
            w->cursor_y += 2;
            continue;
        }
        c->x[0] = (uintptr_t)w;
        c->x[26] = code;
        ST64(c->sp + 0xa0, text + i + 1);
        assert(rt_arabic(c, GA(ARABIC_GLYPH_SITE)) == 1);
    }
    c->x[1] = 0;
    c->v[0] = passes;
}

// A zero result leaves the original instruction in charge. Check its inputs and the existing layout
// byte for byte, including a colour tag, a button icon and an Arabic character in a player name.
static void check_passthrough(const char *language) {
    language_pack_select(language);
    assert(!language_pack_arabic());
    const u16 original[] = {'P', 'l', 'a', 'y', ' ', 14, 0, 3, 2, 1, 0xe001, 15, 0, 3,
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

int main(int argc, char **) {
    int id = 0;
#define GA_ADDR(name, value) sites.name = ++id;
#include "../runtime/game_addresses/patches_v1_0_0.h"
#include "../runtime/game_addresses/runtime_v1_0_0.h"
#undef GA_ADDR
    check_passthrough("en-US");
    check_passthrough("ja");
    language_pack_select("ar");
    if (argc > 1) {
        check_passthrough("ar");
        return 0;
    }
    assert(language_pack_arabic());
    Cpu c = {};
    u16 tagged[] = {0x628, 14, 1, 2, 2, 99, 0x644, 0x64e, 0x627, 0};
    assert(read(&c, tagged, 16) == 0xfe91);
    assert(read(&c, tagged + 1, 16) == 14);
    assert(read(&c, tagged + 6, 16) == 0xfefc);
    assert(read(&c, tagged + 7, 16) == 0x200b);
    assert(read(&c, tagged + 8, 16) == 0x200b);
    assert(read(&c, tagged + 8, 24) == 0xfe8d);

    for (auto site : {GA(ARABIC_REGISTER_SITE), GA(ARABIC_REGISTER_UTF8_SITE), GA(ARABIC_BULK_SITE)}) {
        requests.clear();
        c.x[1] = 0x644;
        c.x[2] = 42;
        c.x[5] = 15;
        assert(rt_arabic(&c, site) == 1);
        assert(c.x[0] == 0x644 && c.x[2] == 0);
        assert(requests.size() == 13 && requests[4] == 0xfee0 && requests.back() == 0xfefc);
        c.x[1] = 'a';
        assert(rt_arabic(&c, site) == 0);
    }

    u8 stack[256] = {};
    c.sp = (uintptr_t)stack;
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
        buf.count = passes = 0;
        box.text = text;
        box.text_len = n;
        c.x[0] = (uintptr_t)&writer;
        c.x[1] = (uintptr_t)text;
        c.x[2] = n;
        c.x[19] = (uintptr_t)&box;
        assert(!rt_arabic(&c, GA(ARABIC_BEGIN_SITE)));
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
}
