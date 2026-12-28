// The checks on Arabic text and its font (arabic_text.h). They read the text itself, so a font only needs the letters
// that text uses: rare ones like the medial alef maksura are missing from many Arabic fonts.
#include "arabic_text.h"

#include <set>

#include "arabic.h"
#include "font_cmap.h"

namespace {

// A message as the game's text writer reads it: UTF-16, zero-terminated. The control tags keep their place, without
// their payload. The tags that start a new page (0.4) or a choice (0.4 1.9) become a line break: the game gives each
// page and choice to the text writer as a text of its own, so nothing joins across them.
std::vector<u16> reader_text(const std::string &raw) {
    std::vector<u16> out;
    auto at = [&](size_t i) -> u32 { return i < raw.size() ? (u8)raw[i] : 0; };
    for (size_t i = 0; u32 b = at(i);) {
        if (b == 0x0E) {
            u32 group = at(i + 1) | at(i + 2) << 8, type = at(i + 3) | at(i + 4) << 8;
            if ((group == 0 && type == 4) || (group == 1 && type == 9)) out.push_back('\n');
            else out.insert(out.end(), {0x0E, 0, 0, 0});
            i += 7 + (at(i + 5) | at(i + 6) << 8);
        } else if (b == 0x0F) {
            out.insert(out.end(), {0x0F, 0, 0});
            i += 5;
        } else {
            int n = b < 0xC0 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
            u32 c = n == 1 ? b : b & (0x7F >> n);
            for (int k = 1; k < n; k++) c = c << 6 | (at(i + k) & 0x3F);
            // (bad UTF-8 can't make a control code: a tag without its words would lead out of the text)
            out.push_back(n == 1 || (c >= 0x80 && c <= 0xFFFF) ? (u16)c : 0xFFFD);
            i += n;
        }
    }
    out.push_back(0);
    return out;
}

// Text made for the console holds each line as it looks on screen: the letters already in their contextual forms, in
// reverse. The forms themselves tell the order. Each says which side it joins on, so a word with any joined letters
// fits together in one direction only: read forwards, "beh initial, yeh medial, teh final" does, and read backwards it
// would start with a letter that joins to nothing. Plain letters (U+0620 on) next to each other that should join are
// always text in reading order: on the console nothing would join them.
class Word {
    struct Letter { bool to_prev, to_next; };
    std::vector<Letter> letters;
    u32 last_plain = 0;
    bool plain_join = false, unknown = false;

public:
    void add(u32 c) {
        Letter l = {false, false};
        if (c >= 0xFB50) {
            if (!rtl::form_joins(c, &l.to_prev, &l.to_next)) unknown = true;
            last_plain = 0;
        } else {
            if (c == rtl::kTatweel) l = {true, true};
            if (rtl::join_type(last_plain) >= 2 && rtl::joins_to_prev(c)) plain_join = true;
            last_plain = c;
        }
        letters.push_back(l);
    }

    void end(rtl::WordOrder &count) {
        size_t n = letters.size();
        bool forwards = !unknown, backwards = !unknown;
        for (size_t i = 0; i <= n; i++) {  // (the gaps between the letters, and both ends)
            Letter a = i ? letters[i - 1] : Letter{}, b = i < n ? letters[i] : Letter{};
            forwards &= a.to_next == b.to_prev;
            backwards &= b.to_next == a.to_prev;
        }
        if (plain_join || (forwards && !backwards)) count.reading++;
        else if (backwards && !forwards) count.reversed++;
        *this = Word();
    }
};

void count_words(const std::vector<u16> &text, rtl::WordOrder &count) {
    Word word;
    rtl::ReaderState st = {};
    for (const u16 *p = text.data(), *end = p + text.size() - 1; p < end; p = st.next) {
        rtl::read_shaped(st, p, end, *p);  // (only to step over the tags)
        u32 c = *p;
        if (c == 0x0E || c == 0x0F || rtl::is_mark(c) || (c >= 0xFE70 && c <= 0xFE7F)) continue;  // (inside words)
        if (rtl::row(c) || c == rtl::kTatweel || (c >= 0xFB50 && c <= 0xFEFC)) word.add(c);
        else word.end(count);
    }
    word.end(count);
}

// The presentation forms the game gets to draw for a message: those in it, or from the shaping it goes through
// (arabic.h).
void add_drawn_forms(const std::vector<u16> &text, bool stored, std::set<u32> &forms) {
    rtl::ReaderState st = {};
    for (const u16 *p = text.data(), *end = p + text.size() - 1; p < end; p = st.next) {
        u32 c = rtl::read_shaped(st, p, end, *p);
        if (stored) c = *p;
        if (c >= 0xFB50 && c <= 0xFEFC) forms.insert(c);
    }
}

}  // namespace

rtl::WordOrder rtl::word_order(const std::vector<std::string> &messages) {
    WordOrder count;
    for (auto &m : messages) count_words(reader_text(m), count);
    return count;
}

std::vector<uint32_t> rtl::missing_characters(const std::vector<std::string> &messages, bool as_stored,
                                              const std::string &font) {
    std::set<u32> needed = {0x20, 0x25A1};  // (font_usable)
    for (auto &m : messages) add_drawn_forms(reader_text(m), as_stored, needed);
    std::vector<uint32_t> missing;
    for (u32 c : needed)
        if (!font_has((const uint8_t *)font.data(), font.size(), c)) missing.push_back(c);
    return missing;
}
