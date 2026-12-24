// The start screen's Mods page (runtime/ui/mods_ui.mm), drawn in the launcher's panel (runtime/ui/launcher.mm).
#pragma once

typedef struct SDL_Window SDL_Window;
struct ImFont;

void mods_page_open(void);  // the page is opened: the list read again
void mods_page_select(int i);  // (tests: mod i's own rows open)
// true once after Remove's question closed (Cancel, a remove, B / Esc): the page's first row takes the cursor again
bool mods_page_refocus(void);
void mods_page_ask_remove(void);  // (tests: its Remove question up)
// its rows, between opt_begin and opt_end; true when Open mods folder was pressed (the launcher shows the folder)
bool mods_page_rows(SDL_Window *win);
// the page's dialogs (Remove's question), after opt_end inside the page's window; title_font: the dialog's title,
// body_font: its text and buttons
void mods_page_popups(float s, ImFont *title_font, ImFont *body_font);
// a zip is being added (Add mod...): the page stays open until it's in the list - leaving it (Play, a data folder
// move, Quit) would start the game without it or copy a half-unpacked folder
bool mods_page_busy(void);
// B / Esc: true when the page used it (out of a mod's rows, or its Remove question) instead of closing
bool mods_page_took_back(void);
