// The checks an Arabic language pack gets at boot (arabic_pack.h). They read the pack's own messages, so a font only
// needs the letters that pack uses: rare ones like the medial alef maksura are missing from many Arabic fonts.
#include <dirent.h>
#include <stdio.h>

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "arabic.h"
#include "font_cmap.h"
#include "rando/fmt/msbt.h"
extern "C" {
#include "arabic_pack.h"
#include "language_pack.h"
#include "rt.h"
}

namespace {

// (a pack replaces the US English messages: settings_language)
const std::string kMessages = "romfs/regionUS/USen/message/";

std::string pack_path(const std::string &relative) {
    char path[1200];
    if (!language_pack_file(relative.c_str(), path, sizeof path)) throw std::runtime_error("no " + relative);
    return path;
}

std::string read_pack_file(const std::string &relative) {
    FILE *f = fopen(pack_path(relative).c_str(), "rb");
    if (!f) throw std::runtime_error("can't open " + relative);
    std::string data;
    char buf[16384];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) data.append(buf, n);
    fclose(f);
    return data;
}

// A message as the game's text writer reads it: UTF-16, zero-terminated. The control tags keep their place, without
// their payload.
std::vector<u16> reader_text(const std::string &raw) {
    std::vector<u16> out;
    auto at = [&](size_t i) -> u32 { return i < raw.size() ? (u8)raw[i] : 0; };
    for (size_t i = 0; u32 b = at(i);) {
        if (b == 0x0E) {
            out.insert(out.end(), {0x0E, 0, 0, 0});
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

std::vector<std::vector<u16>> read_messages() {
    std::string dir = pack_path(kMessages + "System.msbt");
    dir.resize(dir.rfind('/'));
    std::set<std::string> names;
    DIR *d = opendir(dir.c_str());
    if (!d) throw std::runtime_error("can't open " + kMessages);
    while (dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() > 5 && !name.compare(name.size() - 5, 5, ".msbt")) names.insert(name);
    }
    closedir(d);
    std::vector<std::vector<u16>> messages;
    for (auto &name : names) {
        rando::Msbt m;
        try {
            m = rando::Msbt::parse(read_pack_file(kMessages + name));
        } catch (const std::exception &e) {
            throw std::runtime_error(name + ": " + e.what());
        }
        if (m.enc) throw std::runtime_error(name + ": not UTF-8");  // (the game's own are)
        for (auto &s : m.strings) messages.push_back(reader_text(s));
    }
    return messages;
}

// Packs made for the console hold each line as it looks on screen: the letters already in their contextual forms, in
// reverse. The forms themselves tell the order. Each says which side it joins on, so a word with any joined letters
// fits together in one direction only: read forwards, "beh initial, yeh medial, teh final" does, and read backwards it
// would start with a letter that joins to nothing. Plain letters (U+0620 on) next to each other that should join are
// always text in reading order: on the console nothing would join them.
struct WordCount { int reading = 0, reversed = 0; };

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

    void end(WordCount &count) {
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

void count_words(const std::vector<u16> &text, WordCount &count) {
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

void check_font(const std::set<u32> &forms) {
    const std::string font = read_pack_file("font.ttf");
    const uint8_t *f = (const uint8_t *)font.data();
    if (!font_usable(f, font.size()))
        throw std::runtime_error("font.ttf: not a font with a space and \"\u25A1\" (U+25A1)");
    std::string missing;
    int n = 0;
    for (u32 c : forms) {
        if (font_has(f, font.size(), c)) continue;
        char code[16];
        snprintf(code, sizeof code, " U+%04X", c);
        if (++n <= 16) missing += code;
    }
    if (n)
        throw std::runtime_error("font.ttf: " + std::to_string(n) + " of the " + std::to_string(forms.size()) +
                                 " Arabic presentation forms its text needs are missing:" + missing + (n > 16 ? " ..." : ""));
}

}  // namespace

bool arabic_pack_check(void) {
    if (!language_pack_arabic()) return false;
    try {
        auto messages = read_messages();
        // One answer for the whole pack: its messages come from one tool. (A tie, or no joined words: the full layout.)
        WordCount words;
        for (auto &text : messages) count_words(text, words);
        bool stored = words.reversed > words.reading;
        std::set<u32> forms;
        for (auto &text : messages) add_drawn_forms(text, stored, forms);
        check_font(forms);
        if (words.reversed)
            LOG("[language] languages/ar: %d words stored shaped and reversed, %d in reading order: %s\n", words.reversed,
                words.reading, stored ? "drawn as stored" : "laid out right to left");
        return !stored;
    } catch (const std::exception &e) {
        LOG("[language] languages/ar: %s\n", e.what());
        language_pack_select("en-US");
        return false;
    }
}
