// Host-only. Synthetic text and fonts (a character map and nothing else).
#include <cassert>
#include "../runtime/arabic_text.cpp"

using Chars = std::set<u32>;
using Texts = std::vector<std::u16string>;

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

static std::vector<std::string> messages(const Texts &texts) {
    std::vector<std::string> raw;
    for (auto &t : texts) raw.push_back(utf8(t));
    return raw;
}

static Chars with(Chars a, const Chars &b) { a.insert(b.begin(), b.end()); return a; }
static Chars without(Chars a, u32 c) { a.erase(c); return a; }

// A letter as a tag's payload: neither check may take it for text
static const std::string kTag("\x0E\1\0\2\0\2\0\xD8\xA8", 9);

static void test_font() {
    const Chars basic = {0x20, 0x25A1};
    Chars letters = basic;
    for (u32 c = 0x600; c < 0x700; c++) letters.insert(c);
    auto missing = [](const std::vector<std::string> &text, const std::string &font) {
        auto m = rtl::missing_characters(text, false, font);
        return Chars(m.begin(), m.end());
    };

    // "بيت" with a tag inside the word, "لا" and a final "ى"
    std::vector<std::string> text = {"OK", utf8(u"\u0628") + kTag + utf8(u"\u064A\u062A \u0644\u0627"), utf8(u"\u0628\u0649")};
    const Chars forms = {0xFE91, 0xFEF4, 0xFE96, 0xFEFB, 0xFEF0};
    assert(missing(text, font(with(basic, forms))).empty());
    assert(missing(text, font(with(basic, forms), true)).empty());
    assert(missing(text, font(letters)) == forms);
    for (u32 c : with(basic, forms)) assert(missing(text, font(without(with(letters, forms), c))) == Chars{c});
    assert(missing(text, "not a font") == with(basic, forms) && missing(text, "") == with(basic, forms));
    assert(missing({}, font({})) == basic);

    // A new page and a choice end the word: "ى" before one is final, not joined to the letter after it
    for (const std::string &tag : {std::string("\x0E\0\0\4\0\0\0", 7), std::string("\x0E\1\0\x09\0\2\0\xD8\xA8", 9)})
        assert(missing({utf8(u"\u0628\u0649") + tag + utf8(u"\u0628\u062A")}, font(basic)) == (Chars{0xFE91, 0xFEF0, 0xFE96}));

    // Text that is already shaped, in reading order: the same forms
    assert(missing(messages({u"\uFE91\uFEF4\uFE96"}), font(basic)) == (Chars{0xFE91, 0xFEF4, 0xFE96}));

    // Drawn as stored: the forms it holds, not what the shaping would make of them
    text = messages({u"\uFE96\uFEF4\uFE91"});
    assert(rtl::missing_characters(text, true, font(basic)) == (std::vector<uint32_t>{0xFE91, 0xFE96, 0xFEF4}));
    assert(missing(text, font(basic)) != (Chars{0xFE91, 0xFE96, 0xFEF4}));

    // Every letter of the shaping table in every position it has: exactly the table's forms, each one needed
    Texts all;
    Chars table = basic;
    for (u32 c = 0x620; c < 0x700; c++) {
        const rtl::ShapeRow *r = rtl::row(c);
        if (!r) continue;
        const char16_t x = (char16_t)c;
        all.push_back({x, u' ', u'\u0628', x, u' ', x, u'\u0628', u' ', u'\u0628', x, u'\u0628'});
        for (u32 form : {r->iso, r->fin, r->ini, r->med})
            if (form) table.insert(form);
    }
    text = messages(all);
    assert(table.size() > 200 && missing(text, font(table)).empty());
    for (u32 c : table) assert(missing(text, font(without(table, c))) == Chars{c});
}

static bool as_stored(const Texts &texts) { return rtl::word_order(messages(texts)).as_stored(); }

static void test_stored_order() {
    // Reading order: plain letters, the same words shaped, letters that never join, no Arabic at all
    const std::u16string plain = u"\u0628\u064A\u062A", shaped = u"\uFE91\uFEF4\uFE96", reversed = u"\uFE96\uFEF4\uFE91";
    assert(!as_stored({plain}));
    assert(!as_stored({u"\u062A\u064A\u0628"}));  // (the letters of a word can't tell its order: only the forms do)
    assert(!as_stored({shaped}));
    assert(!as_stored({u"\u062F\u0627\u0631", u"\uFEA9\uFE8D\uFEAD"}));
    assert(!as_stored({u"OK"}) && !as_stored({}));
    // "بابا" in reading order: a final alef before an initial beh looks like a reversed pair, the ends of the word don't
    assert(!as_stored({u"\uFE91\uFE8E\uFE91\uFE8E"}));

    // Stored for the console: with a line break, a mark, a lam-alef, a tatweel, digits and plain punctuation
    assert(as_stored({reversed}));
    assert(as_stored({u"\uFE8E\uFE91\uFE8E\uFE91"}));
    assert(as_stored({u"12 \uFEFC\uFE91\n\u061F\uFE96\u064E\uFEF4\uFE91", u"OK", u"\uFEAD\uFE8D\uFEA9"}));
    assert(as_stored({u"\uFE96\u0640\uFE91"}));
    assert(as_stored({u"\uFE96\uFEF4\uFE91\u0627"}));  // (an alef that joins to nothing left as a plain letter)
    assert(rtl::word_order({utf8(u"\uFE96\uFEF4") + kTag + utf8(u"\uFE91")}).as_stored());

    // Both: what most of it is, the full layout when that doesn't settle it
    assert(!as_stored({plain, plain, reversed}));
    assert(!as_stored({plain, reversed}) && !as_stored({shaped, reversed}));
    assert(as_stored({plain, reversed, reversed}));
    const auto count = rtl::word_order(messages({plain + u" " + shaped, reversed}));
    assert(count.reading == 2 && count.reversed == 1);

    // A new page ends the word here too
    assert(rtl::word_order({utf8(plain) + std::string("\x0E\0\0\4\0\0\0", 7) + utf8(plain)}).reading == 2);

    // Bad UTF-8 that decodes to the start of a tag or the end of the text is neither
    assert(rtl::word_order({utf8(plain) + " \xC0\x8E \xE0\x80\x8F \xC0\x80 " + utf8(shaped)}).reading == 2);
}

int main() {
    test_font();
    test_stored_order();
}
