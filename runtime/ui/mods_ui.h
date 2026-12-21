// The start screen's Mods page (runtime/ui/mods_ui.mm), drawn in the launcher's panel (runtime/ui/launcher.mm).
#pragma once

typedef struct SDL_Window SDL_Window;

void mods_page_open(void);  // the page is opened: the list read again
void mods_page_select(int i);  // (tests: mod i's own rows open)
// its rows, between opt_begin and opt_end; true when Open mods folder was pressed (the launcher shows the folder)
bool mods_page_rows(SDL_Window *win);
// B / Esc: true when the page used it (out of a mod's rows, or its Remove question) instead of closing
bool mods_page_took_back(void);
