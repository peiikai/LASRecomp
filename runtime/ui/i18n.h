// Menu text in the player's language (runtime/ui/i18n.mm): the menus follow the Language setting, Auto the system's
// (settings_language). Text is looked up by its English, in runtime/ui/lang/<code>.inc; English shows for anything not
// translated yet (LARECOMP_I18N_MISSING=1 logs each once).
//
//   ImGui::TextUnformatted(L("No seeds yet"));
//   snprintf(buf, sizeof buf, L("%d seeds"), n);
//
// The option rows (option_rows.h) translate their own labels, descriptions and values: their call sites stay English.
#pragma once
#include <string>
#include <vector>

#include "imgui.h"
#include "../i18n_mark.h"

// the menus' language: an index into g_language_codes (never LANG_AUTO)
int i18n_lang(void);
bool i18n_english(void);
// English text -> the menu language's (the same pointer when there is none)
const char *L(const char *en);
// a line put together from pieces (the spoiler log, warp spots, the tracker's places): the whole line if it has a
// translation, else its parts - "a  ->  b", "%s" patterns ("Outside %s"), a bracketed end "x (y)", "a: b", "a, b"
const std::string &L_line(const std::string &en);
// UTF-8 capitals (Latin and Cyrillic: the option rows' labels)
std::string i18n_upper(const char *s);

// Fonts: the glyphs every menu font needs (Latin, the marks the menus draw, every character of this language's text
// and the language names), and the fonts of the other scripts merged after a Latin one so those glyphs exist.
// rel: the merged glyphs' size to the font's (Baloo 2 runs small: its CJK would stand out at the same size).
const ImWchar *i18n_glyph_ranges(void);
// other_scripts_small: the scripts other than the menus' (mod and language names) drawn about the size of Latin
// capitals (the start screen, whose rows are capitals)
void i18n_merge_fonts(ImFontAtlas *atlas, float size, float rel = 1.0f, bool other_scripts_small = false);
// text drawn as it is, in no table (a mod's name, author, description): its characters join every language's glyphs.
// New ones make i18n_fonts_stale say rebuild (the next frame draws them; this one shows "?").
void i18n_glyph_text(const char *s);
// Text with Arabic in it as ImGui has to draw it (runtime/ui/i18n_rtl.mm): letters joined, each line in visual order;
// wrap_w > 0 breaks it into lines that fit at that font size (the current font). Other text comes back unchanged.
std::string i18n_visual(const char *s, float size = 0, float wrap_w = 0);
bool i18n_has_rtl(const char *s);
struct VisualLine { std::string text; bool rtl; };  // (a line of a right-to-left paragraph is drawn right-aligned)
const std::vector<VisualLine> &i18n_visual_lines(const char *s, float size, float wrap_w);
// draws s (with Arabic in it) as i18n_visual's lines, a right-to-left one against the right edge of wrap_w
void i18n_text_rtl(ImDrawList *dl, ImFont *font, float size, ImVec2 pos, ImU32 col, const char *s, float wrap_w);
// the joined forms text with Arabic gets drawn with ("" for other text): what the atlas needs (i18n_glyph_text)
std::string i18n_rtl_glyphs(const char *s);
// the atlas's fonts were built for another language than the menus' (or never), or before new i18n_glyph_text: clear and add them again before the
// next frame. Marks them built for the current one.
bool i18n_fonts_stale(ImFontAtlas *atlas);
// counts the rebuilds i18n_fonts_stale has asked for: widths measured under an older count are stale
int i18n_fonts_gen();
