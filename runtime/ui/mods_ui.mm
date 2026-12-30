// The start screen's Mods page (runtime/mods.h): the mods in the list's order, each on or off; a mod's own rows (on,
// move up / down, remove) open from its row. Mods are set up here only, not in the in-game menu: they're read when the
// game starts.
#include "mods_ui.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

#include "../i18n_mark.h"
#include "../mods.h"
#include "../platform.h"
#include "../platform/android_storage.h"
#include "../platform/ios_sdl.h"  // (iOS: SDL's file dialogs as the Files app's)
#include "../settings.h"  // (the language names)
#include "i18n.h"
#include "option_rows.h"
#include "plastic.h"
#include "imgui_internal.h"  // (SetFocusID)

static int g_sel = -1;         // the mod whose rows are open (-1: the list)
static int g_shown = -1;       // (g_sel as last drawn: the cursor moves when the list and a mod's rows swap)
static bool g_refocus;         // the page's first row takes the controller's cursor again (after Remove's question)
static bool g_confirm_remove;  // its Remove asked: the question is up (mods_page_popups)
static bool g_ask;             // the zip's mod may be the one that's there, or another: the question is up
static std::string g_ask_name;  // (that mod, by its name)
static std::string g_note;     // the last add's result
static bool g_note_bad;
static int g_note_fresh;       // frames left to scroll to it (it's new)

void mods_page_open(void) {
    mods_language_init();  // (language mods checked: their font, right-to-left)
    g_sel = g_shown = -1, g_confirm_remove = false, g_note.clear();
    if (!mods_page_busy()) mods_clean_adding();  // (left by an import the window was closed during)
    mods_scan();
}

void mods_page_select(int i) { g_sel = i < mods_count() ? i : -1; }
void mods_page_ask_remove(void) { g_confirm_remove = g_sel >= 0; }

bool mods_page_refocus(void) {
    bool r = g_refocus;
    g_refocus = false;
    return r;
}

static void answer_ask(ModsAnswer a);
bool mods_page_took_back(void) {
    if (g_ask) { answer_ask(MODS_CANCEL); return true; }
    if (g_confirm_remove) { g_confirm_remove = false, g_refocus = true; return true; }
    if (g_sel >= 0) { g_sel = -1; return true; }
    return false;
}

// Add mod...: the zip chosen in the file window (its callback may come on another thread), unpacked on a thread of
// its own (a big texture pack takes a while; the start screen keeps drawing), then put first in the list here.
// Android and iOS pick through the system's picker, which gives a copy of the zip in the app's cache (Android:
// LASRecompActivity's PICK_MOD_ZIP; iOS: the Files picker's tmp copy): removed once it's unpacked.
static pthread_mutex_t g_pick_lock = PTHREAD_MUTEX_INITIALIZER;
static std::string g_picked;          // chosen, not started yet
static bool g_picked_copy;            // (that is the picker's copy: removed after)
static bool g_copying;                // Android: the picked zip being copied into the cache
static bool g_unpacking, g_unpacked;  // running / done (its result below)
static ModsImport g_unpack_result;
static char g_unpack_id[256], g_unpack_why[256];

#ifdef __ANDROID__
static void picked_copying(void) {
    pthread_mutex_lock(&g_pick_lock);
    g_copying = true;
    pthread_mutex_unlock(&g_pick_lock);
}
static void picked_android(const char *path) {  // (the copy; "" cancelled, NULL no picker or no copy)
    pthread_mutex_lock(&g_pick_lock);
    g_copying = false;
    if (!path) {
        g_unpack_result = MODS_FAILED, g_unpacked = true;
        snprintf(g_unpack_why, sizeof g_unpack_why, "%s", LN("Couldn't add the mod."));
    } else if (*path) g_picked = path, g_picked_copy = true;
    pthread_mutex_unlock(&g_pick_lock);
}
#else
static void SDLCALL picked_zip(void *, const char *const *files, int) {
    if (!files || !files[0]) return;
    pthread_mutex_lock(&g_pick_lock);
    g_picked = files[0];
    g_picked_copy = PLAT_IOS;
    pthread_mutex_unlock(&g_pick_lock);
}
#endif

struct Unpack { std::string zip; bool copy; ModsAnswer answer; };  // (zip "": the question's answer)
static void *unpack_thread(void *arg) {
    Unpack *u = (Unpack *)arg;
    char id[256] = "", why[256] = "";
    ModsImport r = u->zip.empty() ? mods_unpack_answer(u->answer, id, sizeof id, why, sizeof why)
                                  : mods_unpack_zip(u->zip.c_str(), id, sizeof id, why, sizeof why);
    if (u->copy) remove(u->zip.c_str());
    delete u;
    pthread_mutex_lock(&g_pick_lock);
    g_unpack_result = r;
    snprintf(g_unpack_id, sizeof g_unpack_id, "%s", id);
    snprintf(g_unpack_why, sizeof g_unpack_why, "%s", why);
    g_unpacking = false, g_unpacked = true;
    pthread_mutex_unlock(&g_pick_lock);
    return NULL;
}
// (g_unpacking is set already)
static void start_unpack(Unpack *u) {
    pthread_t t;
    if (pthread_create(&t, NULL, unpack_thread, u) == 0) { pthread_detach(t); return; }
    if (u->copy) remove(u->zip.c_str());
    delete u;
    pthread_mutex_lock(&g_pick_lock);
    g_unpack_result = MODS_FAILED, g_unpacking = false, g_unpacked = true;
    snprintf(g_unpack_why, sizeof g_unpack_why, "%s", LN("Couldn't add the mod."));
    pthread_mutex_unlock(&g_pick_lock);
}
static void answer_ask(ModsAnswer a) {
    pthread_mutex_lock(&g_pick_lock);
    g_unpacking = true;
    pthread_mutex_unlock(&g_pick_lock);
    g_ask = false;
    start_unpack(new Unpack{"", false, a});
}

// a pick starts its unpacking; a finished one goes into the list. True while one runs or waits.
static bool zip_step(void) {
    // LARECOMP_MODS_ADD=<zip> (test): taken as picked in Add mod... the first time the page draws, so a launcher shot
    // or a hand test can see "Working..." and the page held open without the file window (a big zip keeps it going)
    // LARECOMP_MODS_ADD2=<zip> (test): picked while that one's question is up, as from a second file window
    static const char *test_zip = getenv("LARECOMP_MODS_ADD"), *test_zip2 = getenv("LARECOMP_MODS_ADD2");
    pthread_mutex_lock(&g_pick_lock);
    if (test_zip && *test_zip) g_picked = test_zip, g_picked_copy = false;
    test_zip = NULL;
    if (g_ask && test_zip2 && *test_zip2) g_picked = test_zip2, g_picked_copy = false, test_zip2 = NULL;
    std::string zip;
    bool copy = g_picked_copy;
    // (another zip waits for the question's answer: unpacking it would clear the mod the question is about. g_unpacked:
    // the last one's result, handled below, may be the question)
    if (!g_picked.empty() && !g_unpacking && !g_unpacked && !g_ask) zip.swap(g_picked), g_unpacking = true;
    bool done = g_unpacked, busy = g_unpacking || g_copying || !g_picked.empty();
    ModsImport r = g_unpack_result;
    std::string id = g_unpack_id, why = g_unpack_why;
    g_unpacked = false;
    pthread_mutex_unlock(&g_pick_lock);
    if (!zip.empty()) start_unpack(new Unpack{zip, copy, MODS_CANCEL});
    if (done) {
        if (r == MODS_ADDED) mods_put_first(id.c_str());
        else mods_scan();  // (updated: its place in the list and on / off kept)
        g_ask = r == MODS_ASK;
        if (g_ask) {
            g_ask_name = id;
            for (int i = 0; i < mods_count(); i++) if (id == mods_at(i)->id) g_ask_name = mods_at(i)->name;
        }
        g_note_bad = r == MODS_FAILED;
        g_note = r == MODS_ADDED ? L("Mod added.") : r == MODS_UPDATED ? L("Mod updated.") : why.empty() ? "" : L(why.c_str());
        g_note_fresh = 3;
        g_sel = g_shown = -1, g_refocus = false;
        opt_focus_row(mods_count() ? mods_count() : 1);  // (Add mod..., below the message: in view however long the list)
    }
    return busy || g_ask;
}
bool mods_page_busy(void) {
    pthread_mutex_lock(&g_pick_lock);
    bool busy = g_copying || g_unpacking || g_unpacked || !g_picked.empty() || g_ask;
    pthread_mutex_unlock(&g_pick_lock);
    return busy;
}

// A question in the menus' look over the page (user 2026-12-23: a dialog, not rows swapped in place). The first button
// is Cancel, and the controller's cursor starts on it. B / Esc are the launcher's: mods_page_took_back answers Cancel,
// and the dialog closes on the next frame. Returns the button pressed, -1 while none is.
static int question(const char *id, bool want, const char *title, const char *text, const char *const *buttons, int n,
                    float s, ImFont *title_font, ImFont *body_font) {
    static int fresh;      // frames left to put the cursor on Cancel (the first, auto-sized frame of a popup isn't drawn)
    static bool keep_lit;  // the cursor shown until the mouse moves (ImGui hides it on any mouse event)
    if (want && !ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id), fresh = 2, keep_lit = true;
    if (!ImGui::IsPopupOpen(id)) return -1;
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float gap = 20 * s, pad = 36 * s;
    float bw = (n > 2 ? 220 : 300) * s;
    if (body_font) ImGui::PushFont(body_font);
    for (int i = 0; i < n; i++) bw = fmaxf(bw, ImGui::CalcTextSize(L(buttons[i])).x + 40 * s);
    if (body_font) ImGui::PopFont();
    float ww = fminf(ds.x * 0.9f, fmaxf(fminf(ds.x * 0.8f, 760 * s), n * bw + (n - 1) * gap + 2 * pad));
    bw = fminf(bw, (ww - 2 * pad - (n - 1) * gap) / n);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ww, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, 28 * s));
    bool open = ImGui::BeginPopupModal(id, NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (!open) return -1;
    if (!want) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return -1;
    }
    if (body_font) ImGui::PushFont(body_font);  // (the buttons' text fits them, as in the launcher's other questions)
    ImGui::PushTextWrapPos(0);
    if (title_font) ImGui::PushFont(title_font);
    ImGui::TextColored(plastic_col(plastic_theme().title), "%s", i18n_visual(title).c_str());  // (Arabic: joined)
    if (title_font) ImGui::PopFont();
    ImGui::Spacing();
    ImGui::TextColored(plastic_col(plastic_theme().text_dim), "%s", L(text));
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 14 * s));
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - n * bw - (n - 1) * gap) * 0.5f);
    // drawn lit while the cursor is on it and the mouse hasn't moved (the cursor isn't shown until a pad or key moves it)
    static ImGuiID cancel_id;
    int pressed = -1;
    bool lit = keep_lit && (fresh > 0 || !cancel_id || ImGui::GetFocusID() == cancel_id);
    if (lit) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
    if (ImGui::Button(L(buttons[0]), ImVec2(bw, 54 * s))) pressed = 0;
    if (lit) ImGui::PopStyleColor();
    cancel_id = ImGui::GetItemID();
    ImGui::SetItemDefaultFocus();  // (after the item: it names the last one, and a popup's first focus goes to it)
    // Cancel focused and shown lit from the start (a delete isn't the default; user 2026-12-23: a default highlighted
    // for controllers), as menu.mm's notice puts its cursor
    // (and again whenever the page behind takes the focus: its first row asks for it on the frames after it opens)
    if (fresh > 0 || GImGui->NavWindow != ImGui::GetCurrentWindow()) {
        ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
        if (fresh > 0) fresh--;
    }
    ImVec2 md = ImGui::GetIO().MouseDelta;
    if (md.x != 0 || md.y != 0 || ImGui::IsMouseClicked(0)) keep_lit = false;
    if (keep_lit) ImGui::SetNavCursorVisible(true);
    for (int i = 1; i < n; i++) {
        ImGui::SameLine(0, gap);
        if (ImGui::Button(L(buttons[i]), ImVec2(bw, 54 * s))) pressed = i;
    }
    if (pressed >= 0) ImGui::CloseCurrentPopup();
    if (body_font) ImGui::PopFont();
    ImGui::EndPopup();
    return pressed;
}

void mods_page_popups(float s, ImFont *title_font, ImFont *body_font) {
    // (Remove isn't offered while a zip is added: it may be that mod's update, which would then bring it back as new)
    if (g_sel < 0 || g_sel >= mods_count() || mods_page_busy()) g_confirm_remove = false;
    static const char *const rm[] = {"Cancel", LN("Yes, remove it")};
    int r = question("##modremove", g_confirm_remove, g_confirm_remove ? mods_at(g_sel)->name : "",
                     LN("Deletes this mod's folder now."), rm, 2, s, title_font, body_font);
    // (the cursor back on the page's first row: the popup's close gives the page no focus, and a controller then had
    // nothing to move from - Windows recheck. After the other question zip_step puts it on Add mod...)
    if (r >= 0) g_confirm_remove = false, g_refocus = true;
    if (r == 1) mods_remove(g_sel), g_sel = g_shown = -1;
    // the zip's folder name is a mod's that's there, and nothing says it's the same one
    static const char *const both[] = {"Cancel", LN("Keep both"), "Replace"};
    r = question("##modask", g_ask, g_ask_name.c_str(),
                 LN("You already have this mod, or another one whose folder has the same name. Replace deletes the one you "
                    "have and puts the zip's in its place. Keep both adds the zip's as another mod."),
                 both, 3, s, title_font, body_font);
    if (r >= 0) answer_ask(r == 2 ? MODS_REPLACE : r == 1 ? MODS_KEEP_BOTH : MODS_CANCEL);
}

// what the row of a mod says about it
static std::string mod_desc(const Mod *m) {
    std::string d;
    if (m->desc[0]) d += std::string(m->desc) + "\n\n";
    if (m->version[0]) d += std::string(L("Version")) + ": " + m->version + "\n";
    if (m->author[0]) d += std::string(L("By")) + ": " + m->author + "\n";
    char n[96];
    if (m->files == 1) snprintf(n, sizeof n, "%s", L("1 file"));
    else snprintf(n, sizeof n, L("%d files"), m->files);
    d += n;
    if (!m->romfs[0]) d += std::string("\n") + L("No romfs folder: this mod changes nothing.");
    if (!mods_game_ok(m)) d += std::string("\n") + L("Made for another game version:") + " " + m->games;
    if (m->exefs) d += std::string("\n") + L("Its exefs code patches aren't used yet.");
    if (m->bad_json) d += std::string("\n") + L("Its mod.json couldn't be read.");
    if (m->lang[0]) {  // a language mod (mods.h): the game plays in it while it's on
        const char *name = m->lang;
        for (int k = 0; k < N_LANGUAGES; k++)
            if (!strcmp(g_language_codes[k], m->lang)) name = g_language_endonyms[k];
        char t[400];
        snprintf(t, sizeof t, L("Language: it takes the place of the game's %s text. While it's on, the game is in this "
                                "language, whatever Settings says."), name);
        // (an Arabic name on a line of its own: first on the sentence's line it would turn the sentence right to left)
        const char *sep = i18n_has_rtl(m->lang_name) ? "\n" : ". ";
        d += std::string("\n") + (m->lang_name[0] ? std::string(m->lang_name) + sep : std::string()) + t;
    }
    if (m->lang_why[0]) {  // (mods_language.cpp's reasons, in English: shown in the menus' language)
        int n = 0;
        if (sscanf(m->lang_why, "its font lacks %d", &n) == 1) {
            char t[200];
            snprintf(t, sizeof t, L("Not used: its font lacks %d characters its text needs."), n);
            d += std::string("\n") + t;
        } else if (strstr(m->lang_why, "font can't be used"))  // (CFF / not TrueType / too big: mods_language.cpp)
            d += std::string("\n") + L("Not used: its font isn't one the game can draw. It needs a TrueType .ttf font.");
        else if (strstr(m->lang_why, "other than Arabic"))
            d += std::string("\n") + L("Not used: right-to-left text other than Arabic isn't supported yet.");
        else if (strstr(m->lang_why, "message files"))
            d += std::string("\n") + L("Not used: its message files couldn't be read.");
        else
            d += std::string("\n") + L("Not used: no font has the characters its text needs.");
    }
    if (m->on && m->over[0]) {
        d += std::string("\n") + L("Overlaps with:") + " " + m->over;
        if (m->shadowed) {
            snprintf(n, sizeof n, L("%d of its files are used from a mod higher up."), m->shadowed);
            d += std::string(". ") + n;  // (after the list of names: its own sentence)
        }
    }
    return d;
}

bool mods_page_rows(SDL_Window *win) {
    bool reveal = false;
    bool adding = zip_step();
    if (g_sel >= mods_count()) g_sel = -1;
    // a mod's rows opened: the controller's cursor on their first one; back on the list: on that mod's row. (It stayed
    // on the row that went away otherwise, and the first A / Enter did nothing.)
    if (g_sel >= 0 && g_shown < 0) opt_focus_row(0);
    else if (g_sel < 0 && g_shown >= 0) opt_focus_row(g_shown);
    g_shown = g_sel;
    if (g_sel >= 0) {
        const Mod *m = mods_at(g_sel);
        std::string d = mod_desc(m);
        i18n_glyph_text(m->name), i18n_glyph_text(d.c_str());  // (Japanese, Korean, Chinese names: not "?")
        i18n_glyph_text(i18n_upper(m->name).c_str());  // (the section title is drawn in capitals: Cyrillic's are others)
        opt_section(m->name);  // (a section's title is shown as it is when no table has it: the mod's own name)
        bool on = m->on;
        if (opt_toggle("Use this mod", &on, true, d.c_str())) mods_set_on(g_sel, on);
        if (g_sel == 0) opt_disable_next();
        if (opt_button("Move up", "Its files win over the mods below it.")) mods_move(g_sel, -1), g_sel--;
        if (g_sel == mods_count() - 1) opt_disable_next();
        if (opt_button("Move down", "The mods above it win where they change the same files.")) mods_move(g_sel, 1), g_sel++;
        if (adding) opt_disable_next();  // (mods_page_popups: why)
        if (opt_button("Remove", "Deletes this mod's folder.")) g_confirm_remove = true;  // (the question: mods_page_popups)
        if (opt_button("Back", "Back to the list of mods.")) g_sel = -1;
        return false;
    }

    opt_section("Mods");
    int n = mods_count();
    for (int i = 0; i < n; i++) {
        const Mod *m = mods_at(i);
        std::string d = mod_desc(m);
        i18n_glyph_text(m->name), i18n_glyph_text(d.c_str());
        i18n_glyph_text(i18n_upper(m->name).c_str());  // (the row draws it in capitals too)
        bool ok = mods_usable(m) && m->romfs[0] && !m->lang_why[0];
        const char *v = !m->on ? L("Off") : ok ? L("On") : L("Not used");
        if (m->on && !ok) opt_warn_next();
        opt_shown_next();
        if (opt_link(m->name, d.c_str(), v)) g_sel = i, g_confirm_remove = false;
    }
    if (!n)
        opt_action("No mods yet", "", "Add a mod as a .zip, or put its folder in the mods folder. Each mod needs a romfs "
                   "folder.", true);
    opt_section("Add");
    if (!g_note.empty()) {  // (above the row it's about: below the last one it was off a handheld's screen)
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(g_note_bad ? ImVec4(1, 0.72f, 0.4f, 1) : ImVec4(0.45f, 0.95f, 0.55f, 1), "%s", g_note.c_str());
        ImGui::PopTextWrapPos();
        if (g_note_fresh > 0) g_note_fresh--, ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
        ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.25f));
    }
    if (adding) opt_disable_next();
    if (opt_action("Add mod...", adding ? LN("Working...") : "", "Pick a mod's .zip. It's added at the top of the list, "
                   "turned on. A new version of a mod you have takes the old one's place.", true)) {
#ifdef __ANDROID__
        (void)win;
        if (!android_pick_mod_zip(picked_copying, picked_android)) g_note_bad = true, g_note = L("The file picker couldn't open.");
#else
        static const SDL_DialogFileFilter zip_f[] = {{"Zip", "zip"}};
        SDL_ShowOpenFileDialog(picked_zip, NULL, win, zip_f, 1, NULL, false);
#endif
    }
#if !defined(__ANDROID__)
    if (opt_action("Open mods folder", "", "Mods are folders in here. Changes take effect the next time the game starts.",
                   true))
        reveal = true;
#endif
    return reveal;
}
