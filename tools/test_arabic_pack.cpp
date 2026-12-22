// Host-only. Language packs made of synthetic fonts (a character map and nothing else) and message files.
#include <cassert>
#include <cstdio>
#include <set>
#include <string>
#include "../runtime/arabic.h"
#include "../runtime/rando/fmt/msbt.h"
extern "C" {
#include "arabic_pack.h"
#include "language_pack.h"
}

using Chars = std::set<u32>;

static void put(const std::string &name, const std::string &data) {
    FILE *f = fopen(("languages/ar/" + name).c_str(), "wb");
    assert(f && fwrite(data.data(), 1, data.size(), f) == data.size());
    fclose(f);
}

static std::string be(u64 v, int bytes) {
    std::string s;
    while (bytes--) s += (char)(v >> (8 * bytes));
    return s;
}

// One format 4 segment per character. collection: the same font as face 0 of a .ttc.
static std::string font(Chars chars, bool collection = false) {
    chars.insert(0xFFFF);
    std::string ends, starts, deltas, offsets;
    int glyph = 1;
    for (u32 c : chars) {
        ends += be(c, 2), starts += be(c, 2), offsets += be(0, 2);
        deltas += be((c == 0xFFFF ? 0 : glyph++) - c, 2);
    }
    std::string sub = be(2 * chars.size(), 2) + be(0, 6) + ends + be(0, 2) + starts + deltas + offsets;
    sub = be(4, 2) + be(sub.size() + 6, 2) + be(0, 2) + sub;
    std::string cmap = be(0, 2) + be(1, 2) + be(3, 2) + be(1, 2) + be(12, 4) + sub;
    std::string head = collection ? "ttcf" + be(0x10000, 4) + be(1, 4) + be(16, 4) : "";
    return head + be(0x10000, 4) + be(1, 2) + be(0, 6) + "cmap" + be(0, 4) + be(head.size() + 28, 4) + be(cmap.size(), 4) + cmap;
}

static std::string utf8(const std::u16string &text) {
    std::string s;
    for (u32 c : text) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += {(char)(0xC0 | c >> 6), (char)(0x80 | (c & 63))};
        else s += {(char)(0xE0 | c >> 12), (char)(0x80 | (c >> 6 & 63)), (char)(0x80 | (c & 63))};
    }
    return s;
}

static void messages(const std::string &file, const std::vector<std::string> &texts) {
    rando::Msbt m;
    m.bom = "\xFF\xFE", m.enc = 0, m.version = 3, m.slots = 1;
    m.sections = {{"LBL1", ""}, {"TXT2", ""}};
    for (auto &t : texts) m.set("m" + std::to_string(m.strings.size()), t);
    put("romfs/regionUS/USen/message/" + file + ".msbt", m.pack());
}

static bool usable() {
    language_pack_select("ar");
    assert(language_pack_arabic());
    bool layout = arabic_pack_check();
    char path[128];
    // English: nothing of the pack is served any more
    assert(language_pack_arabic() == language_pack_file("font.ttf", path, sizeof path));
    assert(language_pack_arabic() || !layout);
    return language_pack_arabic();
}

static bool usable_with(const Chars &chars) {
    put("font.ttf", font(chars));
    return usable();
}

static Chars with(Chars a, const Chars &b) { a.insert(b.begin(), b.end()); return a; }
static Chars without(Chars a, u32 c) { a.erase(c); return a; }

static void test_font() {
    const Chars basic = {0x20, 0x25A1};
    Chars letters = basic;
    for (u32 c = 0x600; c < 0x700; c++) letters.insert(c);

    // "بيت" with a tag inside the word (its payload looks like text), "لا" and a final "ى"
    messages("System", {"OK", utf8(u"\u0628") + std::string("\x0E\1\0\2\0\2\0\xD8\xA8", 9) + utf8(u"\u064A\u062A \u0644\u0627"),
                        utf8(u"\u0628\u0649")});
    const Chars forms = {0xFE91, 0xFEF4, 0xFE96, 0xFEFB, 0xFEF0};
    assert(usable_with(with(basic, forms)));
    assert(!usable_with(letters));
    for (u32 c : with(basic, forms)) assert(!usable_with(without(with(letters, forms), c)));
    put("font.ttf", font(with(basic, forms), true));
    assert(usable());
    put("font.ttf", "not a font");
    assert(!usable());

    // Text that is already shaped, in reading order: the same forms
    messages("System", {utf8(u"\uFE91\uFEF4\uFE96")});
    assert(usable_with(with(basic, {0xFE91, 0xFEF4, 0xFE96})) && !usable_with(with(basic, {0xFE91, 0xFEF4})));

    // Every message file counts, and has to be one
    messages("Npc", {utf8(u"\u062F")});
    assert(!usable_with(with(basic, forms)) && usable_with(with(with(basic, forms), {0xFEA9})));
    put("romfs/regionUS/USen/message/Npc.msbt", "MsgStdBn");
    assert(!usable());

    // Every letter of the shaping table in every position it has: exactly the table's forms, each one needed
    std::vector<std::string> all;
    Chars table = basic;
    for (u32 c = 0x620; c < 0x700; c++) {
        const rtl::ShapeRow *r = rtl::row(c);
        if (!r) continue;
        const char16_t x = (char16_t)c;
        all.push_back(utf8({x, u' ', u'\u0628', x, u' ', x, u'\u0628', u' ', u'\u0628', x, u'\u0628'}));
        for (u32 form : {r->iso, r->fin, r->ini, r->med})
            if (form) table.insert(form);
    }
    messages("Npc", all);
    messages("System", {"OK"});
    assert(table.size() > 200 && usable_with(table));
    for (u32 c : table) assert(!usable_with(without(table, c)));
}

// Which layout a pack with these messages gets
static bool laid_out(const std::vector<std::u16string> &texts) {
    std::vector<std::string> raw;
    for (auto &t : texts) raw.push_back(utf8(t));
    messages("System", raw);
    language_pack_select("ar");
    bool layout = arabic_pack_check();
    assert(language_pack_arabic());
    return layout;
}

static void test_stored_order() {
    Chars all = {0x20, 0x25A1};
    for (u32 c = 0x600; c < 0x700; c++) all.insert(c);
    for (u32 c = 0xFB50; c < 0xFEFD; c++) all.insert(c);
    put("font.ttf", font(all));
    messages("Npc", {"OK"});

    // Reading order: plain letters, the same words shaped, letters that never join, no Arabic at all
    const std::u16string plain = u"\u0628\u064A\u062A", shaped = u"\uFE91\uFEF4\uFE96", reversed = u"\uFE96\uFEF4\uFE91";
    assert(laid_out({plain}));
    assert(laid_out({u"\u062A\u064A\u0628"}));  // (the letters of a word can't tell its order: only the forms do)
    assert(laid_out({shaped}));
    assert(laid_out({u"\u062F\u0627\u0631", u"\uFEA9\uFE8D\uFEAD"}));
    assert(laid_out({u"OK"}));
    // "بابا" in reading order: a final alef before an initial beh looks like a reversed pair, the ends of the word don't
    assert(laid_out({u"\uFE91\uFE8E\uFE91\uFE8E"}));

    // Stored for the console: with a line break, a mark, a lam-alef, a tatweel, digits and plain punctuation
    assert(!laid_out({reversed}));
    assert(!laid_out({u"\uFE8E\uFE91\uFE8E\uFE91"}));
    assert(!laid_out({u"12 \uFEFC\uFE91\n\u061F\uFE96\u064E\uFEF4\uFE91", u"OK", u"\uFEAD\uFE8D\uFEA9"}));
    assert(!laid_out({u"\uFE96\u0640\uFE91"}));
    assert(!laid_out({u"\uFE96\uFEF4\uFE91\u0627"}));  // (an alef that joins to nothing left as a plain letter)
    messages("System", {utf8(u"\uFE96\uFEF4") + std::string("\x0E\1\0\2\0\2\0\xD8\xA8", 9) + utf8(u"\uFE91")});
    language_pack_select("ar");
    assert(!arabic_pack_check() && language_pack_arabic());

    // Both in one pack: what most of it is, the full layout when that doesn't settle it
    assert(laid_out({plain, plain, reversed}));
    assert(laid_out({plain, reversed}) && laid_out({shaped, reversed}));
    assert(!laid_out({plain, reversed, reversed}));
    messages("Npc", {utf8(reversed), utf8(reversed)});
    assert(!laid_out({plain}));  // (every file counts)
    messages("Npc", {"OK"});

    // Text drawn as stored needs the forms it holds
    laid_out({reversed});
    assert(usable_with({0x20, 0x25A1, 0xFE96, 0xFEF4, 0xFE91}) && !usable_with({0x20, 0x25A1, 0xFE96, 0xFEF4}));
}

int main() {
    test_font();
    test_stored_order();
    language_pack_select("en-US");
    assert(!arabic_pack_check());
}
