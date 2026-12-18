// Small notices over the game and the start screen (runtime/ui/notice.mm), in the menus' look.
//
// The device pop-ups (user 2026-12-06): a controller connecting or going away shows a small panel in the top right
// corner - "CONTROLLER CONNECTED" with its connection and a pad icon, the name SDL gives it under that, and a gold bar
// along the bottom running down until it goes. Several at once stack (three at most, the rest wait their turn). Pads
// already connected at launch get one each, once. Interface > Notifications > Device Notifications turns them off.
// Idea from Dusklight's controller toasts (TwilitRealm/dusklight, CC0); our own code.
#pragma once
#include "imgui.h"

// Once a frame on the thread that draws the UI (menu_render, the start screen): looks for controllers that came or
// went. Cheap: it checks SDL's list a few times a second.
void notice_poll(void);
// a pop-up to draw this frame (menu_open: the in-game menu is up - they wait under it, their time stopped)
bool notice_wanted(bool menu_open);
// draws them (into the foreground draw list; their panels are plastic pieces: the caller's frame must have the pieces
// on). ds: the display size, scale: design pixels (1080p) to pixels, font: the menus' font
void notice_draw(ImVec2 ds, float scale, ImFont *font);

// a message pop-up in the same corner and look (any thread): head and line in English, translated as drawn (LN them).
// Shown whether or not the device pop-ups are on. The update found with the start screen skipped (launcher.mm).
void notice_message(const char *head, const char *line);

// Shared pieces for other notices
// an eased fade for a notice t seconds in: in, hold, out (0..1; 0 before and after)
float notice_fade(float t, float in, float hold, float out);
// a small controller (body, grips, d-pad, face buttons) h tall, its left middle at p; returns its width
float notice_pad_icon(ImDrawList *dl, ImVec2 p, float h, ImU32 col, ImU32 hole);
// the menus' panel, small: the paper slab in a slim frame, at this opacity
void notice_panel(ImDrawList *dl, ImVec2 a, ImVec2 b, float alpha, float scale);

// The Settings' Interface page (menu.mm tabs_body)
void interface_draw(float scale);
// B / Esc took the cursor from its right column back to Notifications this frame (the menu mustn't close on it)
bool interface_took_back(void);
