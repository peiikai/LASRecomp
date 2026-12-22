// Right-to-left text layout (arabic.cpp): shaping, visual order and wrapping in the game's font hooks.
#pragma once
#include <stdbool.h>

// Set before the game starts, by whatever supplies the game's text, and left alone until the next boot. Off (the
// default): every hook runs the game's own instruction.
extern bool g_rtl_layout;
