// Checks on Arabic text and the font it comes with, for whatever supplies them to the game. The caller reads the files
// and decides what to do with the answers. Messages are as rando::Msbt holds them: UTF-8, control tags included.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rtl {

// How many words can only be in reading order, and how many only in reverse. Text made for the console holds each line
// as it looks on screen: letters already in their joined forms (U+FB50 to U+FEFC), last one first.
struct WordOrder {
    int reading = 0, reversed = 0;

    // Has to be drawn as it is, with g_rtl_layout (rtl_layout.h) off. One answer for all the text, which comes from one
    // tool. (A tie, or no joined words: the full layout.)
    bool as_stored() const { return reversed > reading; }
};
WordOrder word_order(const std::vector<std::string> &messages);

// The characters the game needs from the font for this text that the font (.ttf, or face 0 of a .ttc) doesn't have: a
// space, "□" and the presentation forms the text gets drawn with. All of them if it isn't a font. Looks at the
// character map only: the game also needs TrueType outlines.
std::vector<uint32_t> missing_characters(const std::vector<std::string> &messages, bool as_stored, const std::string &font);

}  // namespace rtl
