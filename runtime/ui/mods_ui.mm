// The start screen's Mods page (runtime/mods.h): the mods in the list's order, each on or off; a mod's own rows (on,
// move up / down, remove) open from its row. Mods are set up here only, not in the in-game menu: they're read when the
// game starts.
#include "mods_ui.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <string>

#include "../mods.h"
#include "i18n.h"
#include "option_rows.h"

static int g_sel = -1;         // the mod whose rows are open (-1: the list)
static bool g_confirm_remove;  // its Remove asked
static std::string g_note;     // the last add's result
static bool g_note_bad;
#if LARECOMP_IOSEXPORT  // (zips are read with miniz: the desktops for now)
static pthread_mutex_t g_pick_lock = PTHREAD_MUTEX_INITIALIZER;
static std::string g_picked;   // a zip chosen in the file window (its callback may come on another thread)

void mods_page_open(void) {
    g_sel = -1, g_confirm_remove = false, g_note.clear();
    mods_scan();
}

void mods_page_select(int i) { g_sel = i < mods_count() ? i : -1; }

bool mods_page_took_back(void) {
    if (g_confirm_remove) { g_confirm_remove = false; return true; }
    if (g_sel >= 0) { g_sel = -1; return true; }
    return false;
}

static void SDLCALL picked_zip(void *, const char *const *files, int) {
    if (!files || !files[0]) return;
    pthread_mutex_lock(&g_pick_lock);
    g_picked = files[0];
    pthread_mutex_unlock(&g_pick_lock);
}
#endif

// what the row of a mod says about it
static std::string mod_desc(const Mod *m) {
    std::string d;
    if (m->desc[0]) d += std::string(m->desc) + "\n\n";
    if (m->version[0]) d += std::string(L("Version")) + ": " + m->version + "\n";
    if (m->author[0]) d += std::string(L("By")) + ": " + m->author + "\n";
    char n[96];
    snprintf(n, sizeof n, L("%d files"), m->files);
    d += n;
    if (!m->romfs[0]) d += std::string("\n") + L("No romfs folder: this mod changes nothing.");
    if (!mods_game_ok(m)) d += std::string("\n") + L("Made for another game version:") + " " + m->games;
    if (m->exefs) d += std::string("\n") + L("Its exefs code patches aren't used yet.");
    if (m->bad_json) d += std::string("\n") + L("Its mod.json couldn't be read.");
    if (m->on && m->over[0]) {
        d += std::string("\n") + L("Overlaps with:") + " " + m->over;
        if (m->shadowed) {
            snprintf(n, sizeof n, L("%d of its files are used from a mod higher up."), m->shadowed);
            d += std::string(" ") + n;
        }
    }
    return d;
}

bool mods_page_rows(SDL_Window *win) {
    bool reveal = false;
#if LARECOMP_IOSEXPORT
    {
        pthread_mutex_lock(&g_pick_lock);
        std::string zip = g_picked;
        g_picked.clear();
        pthread_mutex_unlock(&g_pick_lock);
        if (!zip.empty()) {
            char why[256] = "";
            g_note_bad = !mods_add_zip(zip.c_str(), why, sizeof why);
            g_note = g_note_bad ? L(why) : L("Mod added.");
            g_sel = -1;
        }
    }
#endif
    if (g_sel >= mods_count()) g_sel = -1;
    if (g_sel >= 0) {
        const Mod *m = mods_at(g_sel);
        std::string d = mod_desc(m);
        opt_section(m->name);  // (a section's title is shown as it is when no table has it: the mod's own name)
        bool on = m->on;
        if (opt_toggle("Use this mod", &on, true, d.c_str())) mods_set_on(g_sel, on);
        if (g_sel == 0) opt_disable_next();
        if (opt_button("Move up", "Its files win over the mods below it.")) mods_move(g_sel, -1), g_sel--;
        if (g_sel == mods_count() - 1) opt_disable_next();
        if (opt_button("Move down", "The mods above it win where they change the same files.")) mods_move(g_sel, 1), g_sel++;
        if (!g_confirm_remove) {
            if (opt_button("Remove", "Deletes this mod's folder.")) g_confirm_remove = true;
        } else {
            if (opt_button("Yes, remove it", "Deletes this mod's folder now.")) {
                mods_remove(g_sel);
                g_sel = -1, g_confirm_remove = false;
            }
            if (opt_button("Cancel", "Keeps the mod.")) g_confirm_remove = false;
        }
        if (g_sel >= 0 && opt_button("Back", "Back to the list of mods.")) g_sel = -1;
        return false;
    }

    opt_section("Mods");
    int n = mods_count();
    for (int i = 0; i < n; i++) {
        const Mod *m = mods_at(i);
        std::string d = mod_desc(m);
        bool ok = mods_game_ok(m) && m->romfs[0];
        const char *v = !m->on ? L("Off") : ok ? L("On") : L("Not used");
        if (m->on && !ok) opt_warn_next();
        opt_shown_next();
        if (opt_link(m->name, d.c_str(), v)) g_sel = i, g_confirm_remove = false;
    }
    if (!n)
        opt_action("No mods yet", "", "Add a mod as a .zip, or put its folder in the mods folder. Each mod needs a romfs "
                   "folder.", true);
    opt_section("Add");
#if LARECOMP_IOSEXPORT
    if (opt_action("Add mod...", "", "Pick a mod's .zip. It's added at the top of the list, turned on.", true)) {
        static const SDL_DialogFileFilter zip_f[] = {{"Zip", "zip"}};
        SDL_ShowOpenFileDialog(picked_zip, NULL, win, zip_f, 1, NULL, false);
    }
#else
    (void)win;
#endif
#if !defined(__ANDROID__)
    if (opt_action("Open mods folder", "", "Mods are folders in here. Changes take effect the next time the game starts.",
                   true))
        reveal = true;
#endif
    if (!g_note.empty()) {
        ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.5f));
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(g_note_bad ? ImVec4(1, 0.72f, 0.4f, 1) : ImVec4(0.45f, 0.95f, 0.55f, 1), "%s", g_note.c_str());
        ImGui::PopTextWrapPos();
    }
    return reveal;
}
