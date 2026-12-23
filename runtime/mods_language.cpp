// Language mods (mods.h): whether one can be used, and the one used at boot. Its text and font are checked as
// runtime/arabic_text.h says, the same checks 7akeem0's language packs ran (#1024): right-to-left text needs every
// letter form it's drawn with in the font, or the game would show boxes.
#include <stdio.h>
#include <string.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "arabic_text.h"
#include "game_addresses.h"
#include "mods.h"
#include "paths.h"
#include "rando/fmt/msbt.h"
#include "rt.h"
#include "rtl_layout.h"
#include "settings.h"

namespace {

std::string slurp(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// its message files' strings, in its language folder (UTF-8, control tags included). The files through mods.c's walk:
// mingw's readdir ends the process on a long UTF-8 name.
std::vector<std::string> messages(const Mod *m) {
    struct Ctx { std::string prefix; std::vector<std::string> names; } ctx{std::string(m->lang_dir) + "/message/", {}};
    mods_each_file(m, [](const char *rel, void *p) {
        Ctx *c = (Ctx *)p;
        size_t n = strlen(rel);
        if (!strncmp(rel, c->prefix.c_str(), c->prefix.size()) && !strchr(rel + c->prefix.size(), '/') && n > 5 &&
            !strcmp(rel + n - 5, ".msbt"))
            c->names.push_back(rel);
    }, &ctx);
    std::vector<std::string> out;
    for (const std::string &n : ctx.names) {
        try {
            rando::Msbt msbt = rando::Msbt::parse(slurp(std::string(m->romfs) + "/" + n));
            for (std::string &s : msbt.strings) out.push_back(std::move(s));
        } catch (...) {
            LOG("[mods] %s: %s isn't a message file the game reads, passed over\n", m->name, n.c_str());
        }
    }
    return out;
}

// Arabic letters (base forms or the joined ones console packs hold), Hebrew letters: right-to-left
bool has_script(const std::vector<std::string> &msgs, unsigned lo, unsigned hi, unsigned lo2 = 1, unsigned hi2 = 0) {
    for (const std::string &s : msgs)
        for (size_t i = 0; i + 1 < s.size(); i++) {
            unsigned char b = (unsigned char)s[i];
            unsigned c;
            if ((b & 0xE0) == 0xC0) c = (b & 0x1F) << 6 | ((unsigned char)s[i + 1] & 0x3F);
            else if ((b & 0xF0) == 0xE0 && i + 2 < s.size())
                c = (b & 0x0F) << 12 | ((unsigned char)s[i + 1] & 0x3F) << 6 | ((unsigned char)s[i + 2] & 0x3F);
            else continue;
            if ((c >= lo && c <= hi) || (c >= lo2 && c <= hi2)) return true;
        }
    return false;
}

// the fonts tried for right-to-left text the mod brings no font for, in order: Arial (macOS, Windows: it has the
// presentation forms), then the bundled DejaVu Sans (every system)
std::vector<std::string> fallback_fonts() {
    std::vector<std::string> out = {"/System/Library/Fonts/Supplemental/Arial.ttf", "C:/Windows/Fonts/arial.ttf"};
    char p[1100];
    if (rt_resource("DejaVuSans.ttf", "third_party/fonts/DejaVu/DejaVuSans.ttf", p, sizeof p)) out.push_back(p);
    return out;
}

bool check(const Mod *m, ModsLangCheck *c) {
    memset(c, 0, sizeof *c);
    std::vector<std::string> msgs = messages(m);
    if (msgs.empty()) {
        snprintf(c->why, sizeof c->why, "its message files couldn't be read");
        return false;
    }
    if (has_script(msgs, 0x0590, 0x05FF, 0xFB1D, 0xFB4F)) {
        snprintf(c->why, sizeof c->why, "right-to-left text other than Arabic isn't supported yet");
        return false;
    }
    c->rtl = has_script(msgs, 0x0600, 0x06FF, 0xFB50, 0xFEFC);
    if (!c->rtl) {  // (left to right: its own font if it has one, else the game's usual fonts)
        snprintf(c->font, sizeof c->font, "%s", m->font);
        return true;
    }
    rtl::WordOrder order = rtl::word_order(msgs);
    c->as_stored = order.as_stored();
    LOG("[mods] %s: right-to-left, %d words in reading order, %d stored reversed: %s\n", m->name, order.reading,
        order.reversed, c->as_stored ? "drawn as stored" : "laid out right to left");
    std::vector<std::string> fonts;
    if (m->font[0]) fonts.push_back(m->font);  // (its own font, or nothing: it's the one the author checked)
    else fonts = fallback_fonts();
    size_t fewest = (size_t)-1;
    for (const std::string &f : fonts) {
        std::string data = slurp(f);
        if (data.empty()) continue;
        std::vector<uint32_t> miss = rtl::missing_characters(msgs, c->as_stored, data);
        if (miss.empty()) {
            snprintf(c->font, sizeof c->font, "%s", f.c_str());
            return true;
        }
        if (miss.size() < fewest) {
            fewest = miss.size();
            std::string list;
            for (size_t k = 0; k < miss.size() && k < 12; k++) {
                char u[12];
                snprintf(u, sizeof u, "%sU+%04X", k ? " " : "", miss[k]);
                list += u;
            }
            LOG("[mods] %s: %s lacks %zu characters the text needs: %s%s\n", m->name, f.c_str(), miss.size(),
                list.c_str(), miss.size() > 12 ? " ..." : "");
            snprintf(c->why, sizeof c->why, "its font lacks %zu characters the text needs", miss.size());
        }
    }
    if (!c->why[0]) snprintf(c->why, sizeof c->why, "no font for its text");
    return false;
}

}  // namespace

extern "C" void mods_language_init(void) { mods_language_checker = check; }

extern "C" void mods_language_boot(const char *exefs) {
    mods_language_init();
    g_game_language[0] = g_game_font[0] = 0;
    g_rtl_layout = false;
    if (getenv("LARECOMP_NO_MODS") && *getenv("LARECOMP_NO_MODS")) return;
    char label[32];
    mods_set_game(exefs ? game_release_label(exefs, label, sizeof label) : NULL);
    mods_scan();
    for (int i = 0; i < mods_count(); i++) {
        const Mod *m = mods_at(i);
        if (!m->on || !m->lang[0] || !mods_game_ok(m)) continue;
        if (m->lang_why[0]) {
            LOG("[mods] %s: language mod not used: %s\n", m->name, m->lang_why);
            continue;
        }
        ModsLangCheck c;
        check(m, &c);  // (cached result had no reason: run again for the font and direction)
        snprintf(g_game_language, sizeof g_game_language, "%s", m->lang);
        snprintf(g_game_font, sizeof g_game_font, "%s", c.font);
        g_rtl_layout = c.rtl && !c.as_stored;
        LOG("[mods] language: %s (%s's text, %s)%s%s%s\n", m->name, m->lang, m->lang_dir,
            c.rtl ? (c.as_stored ? ", right-to-left as stored" : ", right-to-left") : "", c.font[0] ? ", font " : "",
            c.font);
        return;
    }
}
