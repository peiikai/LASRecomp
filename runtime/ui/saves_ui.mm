// The start screen's saves rows and windows (runtime/ui/saves_ui.h).
#include "saves_ui.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <algorithm>
#include <string>
#include <vector>

#include "imgui.h"
#include "i18n.h"
#include "option_rows.h"
#include "plastic.h"
#include "../i18n_mark.h"
#include "../platform.h"
#include "../platform/ios_sdl.h"  // (iOS: SDL's file dialogs as the Files app's)
#include "../paths.h"
#include "../saves.h"
#ifdef __ANDROID__
#include "../platform/android_storage.h"
#endif

static SavesUiHost g_h;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;  // (pickers and threads call back on any thread)

enum { S_NONE, S_WORKING, S_IMPORT_ASK, S_LOOSE_ASK, S_EXPORT_ASK, S_MESSAGE };
static int g_state;                      // (main thread)
static bool g_open;                      // the popup is open (main thread)
static SavesInfo g_info;                 // the import's bundle
static std::vector<char> g_take;         // the import's ticks, one per game of g_info
static std::string g_import_path;        // the bundle being imported
static SavesLooseList g_loose;           // loose saves being imported (S_LOOSE_ASK)
static SavesInfo g_dest;                 // where they can go: vanilla and every seed here
static int g_dest_game;                  // the game of g_dest they all go into (the player's pick; vanilla first)
static std::vector<int> g_moved;         // per loose save: the slot it wanted and found taken (it went to the next free one); -1 not
static std::vector<char> g_full;         // per loose save: no slot was free for it (left unticked)
static SavesInfo g_here;                 // Export's games with a save (S_EXPORT_ASK)
static std::vector<char> g_export_take;  // Export's ticks, one per game of g_here (all on to start)
static std::vector<std::string> g_export_seeds;  // the ticked games' seeds as Export started ("" vanilla); empty: all
static std::string g_msg;                // S_MESSAGE's text (English, for L_line)
static bool g_msg_bad;

// filled by callbacks / threads (g_mu), taken by saves_popups
static std::vector<std::string> g_picked_import;
static std::string g_picked_export, g_done_msg;
static bool g_has_import, g_has_export, g_has_done, g_done_bad;
static bool g_bg;                        // a thread is working (g_mu): rows wait

static void finish(const char *msg, bool bad) {  // (any thread) the work's end: a message, or none
    pthread_mutex_lock(&g_mu);
    g_bg = false;
    if (msg) g_done_msg = msg, g_done_bad = bad, g_has_done = true;
    else g_has_done = true, g_done_msg.clear();
    pthread_mutex_unlock(&g_mu);
}
static bool run(void *(*fn)(void *)) {
    pthread_mutex_lock(&g_mu);
    g_bg = true;
    pthread_mutex_unlock(&g_mu);
    pthread_t th;
    if (pthread_create(&th, NULL, fn, NULL) != 0) { finish(LN("Couldn't start."), true); return false; }
    pthread_detach(th);
    return true;
}

static void got_import_one(const char *path);

void saves_ui_init(const SavesUiHost &host) {
    static bool done;
    g_h = host;
    saves_app_version(host.app_version);
    if (done) return;
    done = true;
    saves_recover();
    const char *t = getenv("LARECOMP_SAVES_IMPORT");  // (test: a file as if picked for Import saves)
    if (t && *t) got_import_one(t);
}

// ---- export
static std::string export_name(void) {
    time_t now = time(NULL);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char b[300];
    if (g_export_seeds.size() == 1)  // (one game: named after it)
        snprintf(b, sizeof b, "ReAwakening %s %04d-%02d-%02d.zip", g_export_seeds[0].empty() ? L("Vanilla") : g_export_seeds[0].c_str(),
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    else snprintf(b, sizeof b, "ReAwakening saves %04d-%02d-%02d.zip", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    return b;
}
static bool export_now(const char *to, char *err, size_t n) {
    if (g_export_seeds.empty()) return saves_export(to, NULL, err, n);
    std::vector<const char *> seeds;
    for (const std::string &x : g_export_seeds) seeds.push_back(x.c_str());
    return saves_export_games(to, seeds.data(), (int)seeds.size(), err, n);
}
#if defined(__ANDROID__) || PLAT_IOS
// Mobile: written in the cache first, then the system's own picker puts a copy where the player chooses
static std::string g_export_tmp;
static void exported(int r) {  // (any thread)
    remove(g_export_tmp.c_str());
    finish(r > 0 ? LN("Saves exported.") : r < 0 ? LN("Couldn't save the file there.") : NULL, r < 0);
}
static void *export_thread(void *) {
    char err[200];
    mkdir("cache", 0755);
    g_export_tmp = std::string(rt_data_root()) + "/cache/" + export_name();
    if (!export_now(g_export_tmp.c_str(), err, sizeof err)) { finish(err, true); return NULL; }
#ifdef __ANDROID__
    if (!android_export_saves(g_export_tmp.c_str(), export_name().c_str(), exported)) exported(-1);
#else
    std::string *p = new std::string(g_export_tmp);  // (the picker shows on the main thread)
    SDL_RunOnMainThread([](void *u) {
        std::string *s = (std::string *)u;
        ios_export_file(*g_h.win, s->c_str(), exported);
        delete s;
    }, p, false);
#endif
    return NULL;
}
static void start_export(void) { run(export_thread); }
#else
static void SDLCALL picked_export(void *, const char *const *files, int) {
    pthread_mutex_lock(&g_mu);
    if (files && files[0]) g_picked_export = files[0], g_has_export = true;
    pthread_mutex_unlock(&g_mu);
}
static void *export_thread(void *) {
    pthread_mutex_lock(&g_mu);
    std::string to = g_picked_export;
    pthread_mutex_unlock(&g_mu);
    size_t k = to.size();
    struct stat st;  // (".zip" added only where it replaces nothing: the dialog asked about the name without it)
    if ((k < 4 || SDL_strcasecmp(to.c_str() + k - 4, ".zip")) && stat((to + ".zip").c_str(), &st) != 0) to += ".zip";
    char err[200];
    bool ok = export_now(to.c_str(), err, sizeof err);
    finish(ok ? LN("Saves exported.") : err, !ok);
    return NULL;
}
static void start_export(void) {
    static SDL_DialogFileFilter f[] = {{"Zip", "zip"}};
    std::string def = export_name();
    SDL_ShowSaveFileDialog(picked_export, NULL, *g_h.win, f, 1, def.c_str());
}
#endif

// ---- import
static void got_import(const char *const *files) {  // (any thread) NULL / empty: nothing picked
    pthread_mutex_lock(&g_mu);
    g_picked_import.clear();
    for (int i = 0; files && files[i]; i++)
        if (*files[i]) g_picked_import.push_back(files[i]);
    g_has_import = !g_picked_import.empty();
    pthread_mutex_unlock(&g_mu);
}
static void got_import_one(const char *path) {  // (the test hook)
    const char *f[2] = {path, NULL};
    got_import(f);
}
#ifdef __ANDROID__
static void picked_import_android(const char *const *files) {
    if (!files) finish(LN("The file picker couldn't open."), true);
    got_import(files);
}
#else
static void SDLCALL picked_import(void *, const char *const *files, int) { got_import(files); }
#endif
static void start_import(void) {
#ifdef __ANDROID__
    if (!android_pick_saves(picked_import_android)) finish(LN("The file picker couldn't open."), true);
#else
    // (a saves file, or save files from elsewhere: savedataN.bin, and .zip files of them; several at once)
    static SDL_DialogFileFilter f[] = {{"Saves", "zip;bin"}, {"All files", "*"}};
    SDL_ShowOpenFileDialog(picked_import, NULL, *g_h.win, f, 2, NULL, true);
#endif
}
// Android: the picked files are copies in the app's cache (LASRecompActivity's PICK_SAVES: .../picked-saves/<n>/<name>),
// removed once they're used
static std::vector<std::string> g_import_files;
static void drop_picked(void) {
#ifdef __ANDROID__
    for (const std::string &p : g_import_files) {
        size_t k = p.rfind("/picked-saves/");
        if (k != std::string::npos) { plat_remove_tree(p.substr(0, k + 13).c_str()); break; }
    }
#endif
    g_import_files.clear();
}
static void *import_thread(void *) {
    std::vector<unsigned> take(g_info.n ? g_info.n : 1, 0);
    for (int i = 0; i < g_info.n; i++)
        if (g_take[i]) take[i] = g_info.g[i].slots;
    char err[200];
    bool ok = saves_import(g_import_path.c_str(), &g_info, take.data(), err, sizeof err);
    drop_picked();
    finish(ok ? LN("Saves imported.") : err, !ok);
    return NULL;
}
static void *loose_thread(void *) {
    char err[200];
    bool ok = saves_loose_import(&g_loose, err, sizeof err);
    drop_picked();
    finish(ok ? LN("Saves imported.") : err, !ok);
    return NULL;
}
// Loose saves in a steady order: files picked on their own first, then each zip's, by name (a zip lists them in any order)
static const char *base_of(const char *p) {
    const char *a = strrchr(p, '/'), *b = strrchr(p, '\\');
    if (b && (!a || b > a)) a = b;
    return a ? a + 1 : p;
}
static std::vector<char> g_same;  // per loose save: another has the same file name (shown with its path in the zip)
static std::vector<int> g_want;   // per loose save: its own slot (savedataN.bin: N, else File 1)
static std::vector<char> g_manual;  // per loose save: the player picked its slot (kept when the game changes)
static std::vector<std::string> g_from;  // per loose save: the dim column: its zip's name; for a file picked on its own
                                         // whose name another one has too, when it was saved (and #N where that's the same)
static std::string saved_when(long long t) {
    if (t < 315619200 || t > 4102358400LL) return "";  // (1980-2099, as runtime/saves.c set_mtime keeps)
    time_t tt = (time_t)t;
    struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &tt)) return "";
#else
    if (!localtime_r(&tt, &tm)) return "";
#endif
    char b[40];
    snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return b;
}
static const char *loose_label(int i) {
    const SavesLoose &f = g_loose.f[i];
    return !*f.entry ? f.name : g_same[i] ? f.entry : base_of(f.entry);
}
// Each save into its own slot (savedataN.bin: N), the first of the list where two want the same one; then the others
// into the slots left free, an empty one of the game first (a moved save never replaces one without saying so), and
// with none free they are left unticked. Again whenever the game changes (its saves are elsewhere); a slot the player
// picked stays, and goes first.
static void loose_place(void) {
    unsigned have = g_dest.n ? g_dest.g[g_dest_game].slots : 0, used = 0;
    g_moved.assign(g_loose.n, -1);
    std::vector<char> placed(g_loose.n, 0);
    for (int i = 0; i < g_loose.n; i++) {
        SavesLoose &f = g_loose.f[i];
        snprintf(f.to_seed, sizeof f.to_seed, "%s", g_dest.n ? g_dest.g[g_dest_game].seed : "");
        if (g_full[i]) f.take = true, g_full[i] = 0;  // (left out for want of a slot: tried again)
        if (!g_manual[i]) f.to_slot = g_want[i];
        else if (!f.problem && f.take) used |= 1u << f.to_slot, placed[i] = 1;  // (the player's pick, even a clash)
    }
    for (int i = 0; i < g_loose.n; i++) {
        SavesLoose &f = g_loose.f[i];
        if (g_manual[i] || f.problem || !f.take || used >> f.to_slot & 1) continue;
        used |= 1u << f.to_slot, placed[i] = 1;
    }
    for (int i = 0; i < g_loose.n; i++) {
        SavesLoose &f = g_loose.f[i];
        if (f.problem || !f.take || placed[i]) continue;
        int s = 0;
        while (s < SAVES_SLOTS && (used >> s & 1 || have >> s & 1)) s++;  // an empty slot
        if (s == SAVES_SLOTS)
            for (s = 0; s < SAVES_SLOTS && used >> s & 1; s++) {}  // else one with a save (the note says so)
        if (s == SAVES_SLOTS) { f.take = false, g_full[i] = 1; continue; }
        g_moved[i] = g_want[i], f.to_slot = s, used |= 1u << s;
    }
}
static void loose_sort_and_place(void) {
    std::stable_sort(g_loose.f, g_loose.f + g_loose.n, [](const SavesLoose &a, const SavesLoose &b) {
        if (!*a.entry != !*b.entry) return !*a.entry;
        if (*a.entry) {
            int c = SDL_strcasecmp(a.path, b.path);
            if (c) return c < 0;
            c = SDL_strcasecmp(base_of(a.entry), base_of(b.entry));
            if (c) return c < 0;
            return SDL_strcasecmp(a.entry, b.entry) < 0;
        }
        return SDL_strcasecmp(a.name, b.name) < 0;
    });
    g_same.assign(g_loose.n, 0), g_want.assign(g_loose.n, 0), g_full.assign(g_loose.n, 0), g_manual.assign(g_loose.n, 0);
    for (int i = 0; i < g_loose.n; i++) {
        g_want[i] = g_loose.f[i].to_slot;
        for (int j = 0; j < g_loose.n; j++)
            if (j != i && *g_loose.f[i].entry && *g_loose.f[j].entry && !strcmp(g_loose.f[i].path, g_loose.f[j].path) &&
                !SDL_strcasecmp(base_of(g_loose.f[i].entry), base_of(g_loose.f[j].entry)))
                g_same[i] = 1;
    }
    g_from.assign(g_loose.n, "");
    std::vector<std::string> when(g_loose.n);
    for (int i = 0; i < g_loose.n; i++) when[i] = saved_when(g_loose.f[i].mtime);
    for (int i = 0; i < g_loose.n; i++) {
        const SavesLoose &f = g_loose.f[i];
        if (f.problem) continue;  // (not shown)
        if (*f.entry) { g_from[i] = base_of(f.path); continue; }
        int same = 0, k = 0, same_time = 0;  // (among the shown files picked on their own of its name; k: its place
                                             // among those with its time too)
        for (int j = 0; j < g_loose.n; j++) {
            const SavesLoose &o = g_loose.f[j];
            if (j == i || o.problem || *o.entry || SDL_strcasecmp(f.name, o.name)) continue;
            same++;
            if (when[j] == when[i]) same_time++, k += j < i;
        }
        if (!same) continue;
        g_from[i] = same_time ? when[i] + (when[i].empty() ? "#" : " #") + std::to_string(k + 1) : when[i];
    }
    g_dest_game = 0;
    loose_place();
}

// What was picked: a saves file from Export saves (alone), else loose saves
static void open_picked(const std::vector<std::string> &picked) {
    char err[200];
    g_import_files = picked;
    if (picked.size() == 1 && saves_is_bundle(picked[0].c_str())) {
        g_import_path = picked[0];
        if (saves_inspect(g_import_path.c_str(), &g_info, err, sizeof err)) {
            g_take.assign(g_info.n, 0);
            for (int i = 0; i < g_info.n; i++) g_take[i] = !g_info.g[i].problem;
            g_state = S_IMPORT_ASK;
        } else g_msg = err, g_msg_bad = true, g_state = S_MESSAGE, drop_picked();
        return;
    }
    std::vector<const char *> paths;
    for (const std::string &p : picked) paths.push_back(p.c_str());
    if (!saves_loose_inspect(paths.data(), (int)paths.size(), &g_loose) || !saves_here(&g_dest, true)) {
        g_msg = LN("Couldn't start."), g_msg_bad = true, g_state = S_MESSAGE, drop_picked();
        return;
    }
    bool any = false;
    for (int i = 0; i < g_loose.n; i++) any |= !g_loose.f[i].problem;
    if (!any) {  // (no save in any of them: just why)  // (one file, no save in it: just why)
        g_msg = g_loose.n == 1 ? g_loose.f[0].problem : LN("There are no saves of this game in those files."), g_msg_bad = true;
        g_state = S_MESSAGE, drop_picked();
        return;
    }
    loose_sort_and_place();
    g_state = S_LOOSE_ASK;
}
static void start_export_ask(void) {
    if (!saves_here(&g_here, false) || !g_here.n) { g_msg = LN("There are no saves to export."), g_msg_bad = true, g_state = S_MESSAGE; return; }
    g_export_take.assign(g_here.n, 1);
    g_state = S_EXPORT_ASK;
}

void saves_rows(bool busy) {
    pthread_mutex_lock(&g_mu);
    bool bg = g_bg;
    pthread_mutex_unlock(&g_mu);
    bool off = busy || bg || g_state != S_NONE;
    opt_section("Saves");
    static bool any;  // (looked up once a second, not every frame: it reads the save folders)
    static Uint64 any_at;
    if (!any_at || SDL_GetTicks() - any_at > 1000) any = saves_any(), any_at = SDL_GetTicks();
    if (off || !any) opt_disable_next();
    if (opt_action("Export saves", "Export...", "Your saves, with the seeds they use, in one file."))
        start_export_ask();
    if (off) opt_disable_next();
    if (opt_action("Import saves", "Import...", "A file from Export saves, or save files from elsewhere. The saves it "
                   "replaces are backed up first."))
        start_import();
#ifndef __ANDROID__  // (Android: other apps can't open the app's own folder)
#if PLAT_IOS
    const char *show = LN("Open in Files");
#elif defined(_WIN32)
    const char *show = LN("Show in Explorer");
#elif defined(__linux__)
    const char *show = LN("Open folder");
#else
    const char *show = LN("Show in Finder");
#endif
    if (opt_action("Saves folder", L(show), "Opens the folder with your saves.") && g_h.reveal) g_h.reveal(rt_data_root());
#endif
}

static const char *game_name(const SavesGame &g) { return g.seed[0] ? g.seed : L("Vanilla"); }
static std::string slot_list(unsigned slots) {
    std::string s;
    for (int i = 0; i < SAVES_SLOTS; i++)
        if (slots >> i & 1) s += (s.empty() ? "" : ", ") + std::string(L(saves_slot_name(i)));
    return s;
}

// A value picked with arrows, as the start screen's own selectors (gamepad, touch and mouse alike); w: the value's width
template <class F> static bool arrows(const char *id, int *v, int n, F label, float w) {
    bool changed = false;
    const ImGuiStyle &st = ImGui::GetStyle();
    w += st.ItemInnerSpacing.x * 2;
    ImGui::PushID(id);
    ImGui::BeginDisabled(n < 2);
    if (ImGui::ArrowButton("##l", ImGuiDir_Left) && n > 1) *v = (*v + n - 1) % n, changed = true;
    ImGui::SameLine(0, st.ItemInnerSpacing.x);
    std::string t = label(*v);
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, ImGui::GetFrameHeight()));
    float tw = ImGui::CalcTextSize(t.c_str()).x;
    ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + SDL_max(0.0f, (w - tw) * 0.5f), at.y + st.FramePadding.y),
                                        ImGui::GetColorU32(ImGuiCol_Text), t.c_str());
    ImGui::SameLine(0, st.ItemInnerSpacing.x);
    if (ImGui::ArrowButton("##r", ImGuiDir_Right) && n > 1) *v = (*v + 1) % n, changed = true;
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}
static float widest_slot(void) {
    float w = 0;
    for (int i = 0; i < SAVES_SLOTS; i++) w = SDL_max(w, ImGui::CalcTextSize(L(saves_slot_name(i))).x);
    return w;
}
// A recessed panel (the settings panes' well) around what is drawn next; inside: its content's size
static float well_pad(float sc) { return 18 * sc; }
static ImVec2 well_begin(ImVec2 inside, float sc) {
    float m = well_pad(sc);
    ImVec2 p = ImGui::GetCursorScreenPos();
    plastic_well(ImGui::GetWindowDrawList(), p, ImVec2(p.x + inside.x + 2 * m, p.y + inside.y + 2 * m), sc);
    ImGui::SetCursorScreenPos(ImVec2(p.x + m, p.y + m));
    return p;
}
static float well_end(ImVec2 p, ImVec2 inside, float sc) {  // the well's width
    float m = well_pad(sc);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(inside.x + 2 * m, inside.y + 2 * m));
    return inside.x + 2 * m;
}
// A ticked list of games with their slots (Export, and Import's saves file), in a well: the names in one column, the
// slots in the next; it scrolls past the screen's room, so the buttons stay on it. A game with a problem shows why and
// can't be ticked. *w: the well's width. true: one is ticked
static bool game_list(const SavesInfo &info, std::vector<char> &take, float sc, float *w) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImVec4 red = plastic_col(plastic_theme().warn), dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    bool any = false;
    float name_w = 0, what_w = 0;
    for (int i = 0; i < info.n; i++) {
        const SavesGame &g = info.g[i];
        name_w = SDL_max(name_w, ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(game_name(g)).x);
        what_w = SDL_max(what_w, ImGui::CalcTextSize(g.problem ? L(g.problem) : slot_list(g.slots).c_str()).x);
    }
    float row_h = ImGui::GetFrameHeight() + st.CellPadding.y * 2;
    bool scroll = info.n * row_h > 420 * sc;
    ImVec2 in(name_w + what_w + st.CellPadding.x * 4 + 24 * sc + (scroll ? st.ScrollbarSize : 0), SDL_min(info.n * row_h, 420 * sc));
    ImVec2 at = well_begin(in, sc);
    ImGui::PushTextWrapPos(-1.0f);  // (one line a row: the columns are sized to their text)
    if (ImGui::BeginTable("##games", 2, ImGuiTableFlags_SizingFixedFit | (scroll ? ImGuiTableFlags_ScrollY : 0), in)) {
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed, name_w + 24 * sc);
        ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthFixed, what_w);
        for (int i = 0; i < info.n; i++) {
            const SavesGame &g = info.g[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(g.problem != NULL);
            bool on = take[i];
            if (ImGui::Checkbox(game_name(g), &on)) take[i] = on;
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (g.problem) ImGui::TextColored(red, "%s", L(g.problem));
            else ImGui::TextColored(dim, "%s", slot_list(g.slots).c_str());
            ImGui::PopID();
            any |= take[i] && !g.problem;
        }
        ImGui::EndTable();
    }
    ImGui::PopTextWrapPos();
    *w = well_end(at, in, sc);
    return any;
}
// Two buttons sharing width w (the list's): the first (ok) only when on. 1 first, 2 second (or Esc / B), 0 none
static int two_buttons(const char *ok, const char *cancel, bool on, float w, bool esc) {
    float bw = (w - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    int r = 0;
    ImGui::BeginDisabled(!on);
    if (ImGui::Button(L(ok), ImVec2(bw, 0)) && on) r = 1;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetItemDefaultFocus();
    if (ImGui::Button(L(cancel), ImVec2(bw, 0)) || esc) r = 2;
    return r;
}

void saves_popups(float s) {
    // what the callbacks and threads left
    pthread_mutex_lock(&g_mu);
    if (g_has_done) {
        g_has_done = false;
        if (!g_done_msg.empty()) g_msg = g_done_msg, g_msg_bad = g_done_bad, g_state = S_MESSAGE;
        else if (g_state == S_WORKING) g_state = S_NONE;
    }
    if (g_has_export && g_state == S_NONE) { g_has_export = false; pthread_mutex_unlock(&g_mu); run(export_thread); pthread_mutex_lock(&g_mu); g_state = S_WORKING; }
    if (g_has_import && g_state == S_NONE) {
        g_has_import = false;
        std::vector<std::string> picked = g_picked_import;
        pthread_mutex_unlock(&g_mu);
        open_picked(picked);
        pthread_mutex_lock(&g_mu);
    }
    pthread_mutex_unlock(&g_mu);
    if (g_state == S_NONE || g_state == S_WORKING) {
        if (g_open && g_state == S_NONE) g_open = false;
        if (g_state == S_NONE) return;
    }

    float sc = s * 720.0f / 1080.0f;
    if (!g_open) ImGui::OpenPopup("##saves"), g_open = true;
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##saves", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        g_open = false;
        return;
    }
    const ImVec4 red = plastic_col(plastic_theme().warn), gold(0.93f, 0.76f, 0.33f, 1);
    ImVec2 bw(240 * sc, 0);
    ImGui::PushFont(*g_h.font_small);
    ImGui::PushTextWrapPos(900 * sc);
    bool esc = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    int next = g_state;
    auto title = [&](const char *t) {
        ImGui::PushFont(*g_h.font_menu);
        ImGui::TextColored(gold, "%s", t);
        ImGui::PopFont();
    };
    if (g_state == S_WORKING) {
        title(L("Saves"));
        ImGui::TextUnformatted(L("Working..."));
    } else if (g_state == S_MESSAGE) {
        title(L("Saves"));
        if (g_msg_bad) ImGui::TextColored(red, "%s", L_line(g_msg.c_str()).c_str());
        else ImGui::TextUnformatted(L_line(g_msg.c_str()).c_str());
        ImGui::Spacing();
        ImGui::SetItemDefaultFocus();
        if (ImGui::Button(L("OK"), bw) || esc) next = S_NONE;
    } else if (g_state == S_IMPORT_ASK) {
        title(L("Import saves"));
        float w;
        bool any = game_list(g_info, g_take, sc, &w);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
        ImGui::TextDisabled("%s", L("These saves replace the ones you have. A backup goes to the backups folder."));
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        int r = two_buttons("Import", "Cancel", any, w, esc);
        if (r == 1) next = S_WORKING, run(import_thread);
        if (r == 2) next = S_NONE, drop_picked();
    } else if (g_state == S_LOOSE_ASK) {
        title(L("Import saves"));
        const ImGuiStyle &st = ImGui::GetStyle();
        const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        float arrow = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x, slot_w = widest_slot();
        // one game for them all: vanilla, or a seed here (shown only when there are seeds)
        if (g_dest.n > 1) {
            float game_w = 0;
            for (int i = 0; i < g_dest.n; i++) game_w = SDL_max(game_w, ImGui::CalcTextSize(game_name(g_dest.g[i])).x);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "%s", L("Seed"));
            ImGui::SameLine(0, 16 * sc);
            if (arrows("game", &g_dest_game, g_dest.n, [](int k) { return std::string(game_name(g_dest.g[k])); },
                       SDL_min(game_w, 360 * sc)))
                loose_place();
            ImGui::Spacing();
        }
        unsigned have = g_dest.n ? g_dest.g[g_dest_game].slots : 0;  // (the slots that game has a save in)
        // columns: the tick and the save's name, the zip it is in (dim; for a file picked on its own, when it was saved if
        // another has its name, else none: g_from), where it goes, and a note
        float name_w = 0, from_w = 0, note_w = 0;
        char moved[200];
        int rows = 0;
        for (int i = 0; i < g_loose.n; i++) {
            const SavesLoose &f = g_loose.f[i];
            if (f.problem) continue;
            rows++;
            name_w = SDL_max(name_w, ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(loose_label(i)).x);
            if (!g_from[i].empty()) from_w = SDL_max(from_w, ImGui::CalcTextSize(g_from[i].c_str()).x);
        }
        for (const char *t : {L("Replaces a save"), L("Empty slot"), L("No free slot")}) note_w = SDL_max(note_w, ImGui::CalcTextSize(t).x);
        for (int i = 0; i < g_loose.n; i++)
            if (g_moved[i] >= 0) {
                snprintf(moved, sizeof moved, L("%s was taken"), L(saves_slot_name(g_moved[i])));
                note_w = SDL_max(note_w, ImGui::CalcTextSize(moved).x);
            }
        name_w = SDL_min(name_w, 360 * sc), from_w = SDL_min(from_w, 300 * sc);
        float slot_col = slot_w + 2 * arrow + st.ItemInnerSpacing.x * 2, gap = 20 * sc;
        int ncol = from_w > 0 ? 4 : 3;
        float row_h = ImGui::GetFrameHeight() + st.CellPadding.y * 2;
        bool scroll = rows * row_h > 420 * sc;
        ImVec2 in(name_w + (from_w > 0 ? from_w + gap : 0) + gap + slot_col + gap + note_w + st.CellPadding.x * 2 * ncol +
                      (scroll ? st.ScrollbarSize : 0),
                  SDL_min(rows * row_h, 420 * sc));
        bool any = false;
        int clash = -1;
        unsigned took = 0;
        ImVec2 at = well_begin(in, sc);
        ImGui::PushTextWrapPos(-1.0f);  // (one line a row: the columns are sized to their text)
        if (ImGui::BeginTable("##loose", ncol, ImGuiTableFlags_SizingFixedFit | (scroll ? ImGuiTableFlags_ScrollY : 0), in)) {
            ImGui::TableSetupColumn("##file", ImGuiTableColumnFlags_WidthFixed, name_w + gap);
            if (from_w > 0) ImGui::TableSetupColumn("##from", ImGuiTableColumnFlags_WidthFixed, from_w + gap);
            ImGui::TableSetupColumn("##slot", ImGuiTableColumnFlags_WidthFixed, slot_col + gap);
            ImGui::TableSetupColumn("##note", ImGuiTableColumnFlags_WidthFixed, note_w);
            for (int i = 0; i < g_loose.n; i++) {
                SavesLoose &f = g_loose.f[i];
                if (f.problem) continue;
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Checkbox(loose_label(i), &f.take)) g_full[i] = 0;
                if (from_w > 0) {
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(dim, "%s", g_from[i].c_str());
                }
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!f.take);
                if (arrows("slot", &f.to_slot, SAVES_SLOTS, [](int k) { return std::string(L(saves_slot_name(k))); }, slot_w))
                    g_moved[i] = -1, g_manual[i] = 1;
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                // (a save it replaces always says so; gold where it was moved there)
                if (g_full[i]) ImGui::TextColored(red, "%s", L("No free slot"));
                else if (!f.take) ImGui::TextUnformatted("");
                else if (have >> f.to_slot & 1) ImGui::TextColored(g_moved[i] >= 0 ? gold : dim, "%s", L("Replaces a save"));
                else if (g_moved[i] >= 0) {
                    snprintf(moved, sizeof moved, L("%s was taken"), L(saves_slot_name(g_moved[i])));
                    ImGui::TextColored(gold, "%s", moved);
                } else ImGui::TextColored(dim, "%s", L("Empty slot"));
                ImGui::PopID();
                if (f.take) {
                    any = true;
                    if (took >> f.to_slot & 1 && clash < 0) clash = f.to_slot;
                    took |= 1u << f.to_slot;
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopTextWrapPos();
        float w = well_end(at, in, sc);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, 4 * sc));  // (the notes: one block)
        // the files with no save of this game: one line for each reason, naming them
        for (const char *why : {LN("Not a save of this game."), LN("This save is damaged."), LN("There are no saves in that file.")}) {
            std::string names;
            for (int i = 0; i < g_loose.n; i++)
                if (g_loose.f[i].problem && !strcmp(g_loose.f[i].problem, why))
                    names += (names.empty() ? "" : ", ") + std::string(loose_label(i));
            if (names.empty()) continue;
            std::string line = L("Skipped %s: %s");  // (built whole: a long list is never cut mid-character)
            size_t at = line.find("%s");
            if (at != std::string::npos) line.replace(at, 2, names);
            at = line.find("%s", at == std::string::npos ? 0 : at + names.size());
            if (at != std::string::npos) line.replace(at, 2, L(why));
            ImGui::TextColored(dim, "%s", line.c_str());
        }
        if (clash >= 0) {
            char line[200];
            snprintf(line, sizeof line, L("Two saves go to %s."), L(saves_slot_name(clash)));
            ImGui::TextColored(red, "%s", line);
        }
        ImGui::TextColored(dim, "%s", L("Any save it replaces is backed up first."));
        ImGui::PopStyleVar();
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        int r = two_buttons("Import", "Cancel", any && clash < 0, w, esc);
        if (r == 1) next = S_WORKING, run(loose_thread);
        if (r == 2) next = S_NONE, drop_picked();
    } else if (g_state == S_EXPORT_ASK) {
        title(L("Export saves"));
        float w;
        bool any = game_list(g_here, g_export_take, sc, &w);
        ImGui::Spacing();
        bool seeds = false;  // (only Vanilla listed: no seed to go in)
        for (int i = 0; i < g_here.n; i++) seeds |= *g_here.g[i].seed != 0;
        if (seeds) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
            ImGui::TextDisabled("%s", L("The seeds go in too, so they play anywhere."));
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
        }
        int r = two_buttons("Export", "Cancel", any, w, esc);
        if (r == 1) {
            bool all = true;
            g_export_seeds.clear();
            for (int i = 0; i < g_here.n; i++)
                if (g_export_take[i]) g_export_seeds.push_back(g_here.g[i].seed);
                else all = false;
            if (all && g_here.n > 1) g_export_seeds.clear();  // (every game: Export all. One game alone keeps its name)
            next = S_NONE;
            start_export();
        }
        if (r == 2) next = S_NONE;
    }
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    if (next == S_NONE) ImGui::CloseCurrentPopup(), g_open = false;
    g_state = next;
    ImGui::EndPopup();
}
