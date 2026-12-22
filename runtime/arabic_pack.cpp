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
            out.push_back(c <= 0xFFFF ? (u16)c : 0xFFFD);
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

// The presentation forms the game gets to draw for a message, from the shaping it goes through (arabic.h).
void add_drawn_forms(const std::vector<u16> &text, std::set<u32> &forms) {
    rtl::ReaderState st = {};
    for (const u16 *p = text.data(); *p; p = st.next) {
        u32 c = rtl::read_shaped(st, p, *p);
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
        std::set<u32> forms;
        for (auto &text : read_messages()) add_drawn_forms(text, forms);
        check_font(forms);
        return true;
    } catch (const std::exception &e) {
        LOG("[language] languages/ar: %s\n", e.what());
        language_pack_select("en-US");
        return false;
    }
}
