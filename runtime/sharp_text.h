// Sharp text above 1080p. The game draws all its body text, in every language, from one sheet of 42 pixel glyphs, and
// text in panes with a shadow or a mask from a texture of the pane's own size in layout units (1280x720), at any output
// size. For a larger output the renderer (nvn/vulkan/textures.c) shows the sheet from a second one, drawn from the
// fonts' outlines at twice the size, and gives those panes' textures a texel per pixel of the window. The game's own
// sheet, metrics and layout stay as they are. On by default, on Vulkan only; LARECOMP_SHARP_TEXT=0 turns it off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The second sheet is this many times the game's size: the same glyphs in the same places.
#define SHARP_TEXT_SCALE 2

// Is this texture the game's glyph sheet?
bool sharp_text_is_sheet(uint64_t addr, uint32_t width, uint32_t height);
// Draws the glyphs of the second sheet that an image of it doesn't have yet and hands them over, a rectangle at a time.
// seen: how far the image is (0: new, it gets the whole sheet). Called by the renderer, so an output that doesn't need
// the sheet costs nothing but a short note per glyph. false: out of memory.
typedef void (*SharpTextCopy)(void *ctx, const uint8_t *pixels, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool sharp_text_update(uint64_t *seen, SharpTextCopy copy, void *ctx);

// Is the texture that the game is creating now a pane's own (a pane with a shadow, or one captured for a mask)?
// fp: the guest's frame pointer.
bool sharp_text_pane_texture(uint64_t fp, uint32_t width, uint32_t height);

// One glyph of the sheet, in the game's pixels. y counts from the last row up, as the game's own code does.
typedef struct {
    uint32_t code;                 // the character
    uint16_t size;                 // pixels per em
    uint16_t x, y;                 // its place in the sheet
    int16_t left, top;             // from the pen to the bitmap's left edge, and from the baseline to its top
    int16_t ascent;                // from the place's first row to the baseline
    int16_t w, h;                  // the game's bitmap
} SharpGlyph;
enum { SHARP_GLYPH_NONE, SHARP_GLYPH_OUTLINE, SHARP_GLYPH_ENLARGED };
// A glyph's place in the second sheet: x, y in its rows as they are in memory (the first is the picture's last).
typedef struct {
    uint32_t x, y, w, h;
    uint8_t *pixels;               // malloc
} SharpPlace;
// OUTLINE: drawn from the font's whole outline. ENLARGED: the font has no outline for the character, a damaged one, or
// one that differs from the glyph the game drew, so that is the game's own bitmap at twice the size. NONE: outside the
// sheet.
typedef struct SharpFont SharpFont;
int sharp_text_draw(SharpPlace *out, int sheet_w, int sheet_h, const SharpFont *font, const SharpGlyph *g, const uint8_t *bitmap);

#ifdef __cplusplus
}
#endif
