// The start screen's saves rows and windows (runtime/ui/saves_ui.h).
#include "saves_ui.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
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
static SavesInfo g_here;                 // Export's games with a save (S_EXPORT_ASK)
static bool g_export_one;                // Export: one save (g_export_seed's g_export_slot), else all
static std::string g_export_seed;
static int g_export_slot, g_export_game;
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
    if (g_export_one)
        snprintf(b, sizeof b, "ReAwakening %s %s %04d-%02d-%02d.zip", g_export_seed.empty() ? L("Vanilla") : g_export_seed.c_str(),
                 L(saves_slot_name(g_export_slot)), tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    else snprintf(b, sizeof b, "ReAwakening saves %04d-%02d-%02d.zip", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    return b;
}
static bool export_now(const char *to, char *err, size_t n) {
    return g_export_one ? saves_export_one(to, g_export_seed.c_str(), g_export_slot, err, n) : saves_export(to, NULL, err, n);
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
    if (!any && g_loose.n == 1) {  // (one file, no save in it: just why)
        g_msg = g_loose.f[0].problem, g_msg_bad = true, g_state = S_MESSAGE, drop_picked();
        return;
    }
    g_state = S_LOOSE_ASK;
}
static void start_export_ask(void) {
    if (!saves_here(&g_here, false) || !g_here.n) { g_msg = LN("There are no saves to export."), g_msg_bad = true, g_state = S_MESSAGE; return; }
    g_export_one = false, g_export_game = 0, g_export_slot = 0;
    for (int s = 0; s < SAVES_SLOTS; s++)
        if (g_here.g[0].slots >> s & 1) { g_export_slot = s; break; }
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
    if (opt_action("Export saves", "Export...", "All your saves or just one, with the seeds they use, in one file."))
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
        bool any = false;
        // (many seeds: the list scrolls, so the buttons stay on screen)
        const ImGuiStyle &st = ImGui::GetStyle();
        float list_w = 0, list_h = SDL_min(g_info.n * ImGui::GetFrameHeightWithSpacing(), 420 * sc);
        for (int i = 0; i < g_info.n; i++) {
            const SavesGame &g = g_info.g[i];
            const char *what = g.problem ? L(g.problem) : NULL;
            std::string slots = what ? "" : slot_list(g.slots);
            list_w = SDL_max(list_w, ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(game_name(g)).x +
                                         st.ItemSpacing.x + ImGui::CalcTextSize(what ? what : slots.c_str()).x);
        }
        ImGui::BeginChild("##games", ImVec2(list_w + st.ScrollbarSize + st.ItemSpacing.x, list_h));
        for (int i = 0; i < g_info.n; i++) {
            const SavesGame &g = g_info.g[i];
            ImGui::PushID(i);
            ImGui::BeginDisabled(g.problem != NULL);
            bool on = g_take[i];
            if (ImGui::Checkbox(game_name(g), &on)) g_take[i] = on;
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (g.problem) ImGui::TextColored(red, "%s", L(g.problem));
            else ImGui::TextDisabled("%s", slot_list(g.slots).c_str());
            ImGui::PopID();
            any |= g_take[i] && !g.problem;
        }
        ImGui::EndChild();
        ImGui::Spacing();
        ImGui::TextUnformatted(L("These saves replace the ones you have. A backup goes to the backups folder."));
        ImGui::Spacing();
        ImGui::BeginDisabled(!any);
        if (ImGui::Button(L("Import"), bw) && any) next = S_WORKING, run(import_thread);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetItemDefaultFocus();
        if (ImGui::Button(L("Cancel"), bw) || esc) next = S_NONE, drop_picked();
    } else if (g_state == S_LOOSE_ASK) {
        title(L("Import saves"));
        const ImGuiStyle &st = ImGui::GetStyle();
        float name_w = 0, game_w = 0, slot_w = widest_slot(), arrow = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x;
        for (int i = 0; i < g_loose.n; i++)
            name_w = SDL_max(name_w, ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(g_loose.f[i].name).x);
        for (int i = 0; i < g_dest.n; i++) game_w = SDL_max(game_w, ImGui::CalcTextSize(game_name(g_dest.g[i])).x);
        // (a long path in a zip: as much of it as the screen has room for)
        name_w = SDL_min(name_w, SDL_max(560 * sc, ds.x * 0.42f)), game_w = SDL_min(game_w, 360 * sc);
        float game_col = game_w + 2 * arrow + st.ItemInnerSpacing.x * 2, slot_col = slot_w + 2 * arrow + st.ItemInnerSpacing.x * 2;
        for (int i = 0; i < g_loose.n; i++)  // (a problem is shown in the game column: a cell clips to its own column)
            if (g_loose.f[i].problem) game_col = SDL_max(game_col, ImGui::CalcTextSize(L(g_loose.f[i].problem)).x);
        float row_h = ImGui::GetFrameHeight() + st.CellPadding.y * 2;
        float list_h = SDL_min(g_loose.n * row_h, 420 * sc) + 1;
        float list_w = name_w + game_col + slot_col + st.CellPadding.x * 6 + st.ScrollbarSize;
        bool any = false, clash = false;
        if (ImGui::BeginTable("##loose", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY, ImVec2(list_w, list_h))) {
            ImGui::TableSetupColumn("##file", ImGuiTableColumnFlags_WidthFixed, name_w);
            ImGui::TableSetupColumn("##game", ImGuiTableColumnFlags_WidthFixed, game_col);
            ImGui::TableSetupColumn("##slot", ImGuiTableColumnFlags_WidthFixed, slot_col);
            for (int i = 0; i < g_loose.n; i++) {
                SavesLoose &f = g_loose.f[i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(f.problem != NULL);
                ImGui::Checkbox(f.name, &f.take);
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                if (f.problem) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(red, "%s", L(f.problem));
                } else {
                    int g = 0;
                    while (g < g_dest.n && strcmp(g_dest.g[g].seed, f.to_seed)) g++;
                    if (g == g_dest.n) g = 0;
                    if (arrows("game", &g, g_dest.n, [](int k) { return std::string(game_name(g_dest.g[k])); }, game_w))
                        snprintf(f.to_seed, sizeof f.to_seed, "%s", g_dest.g[g].seed);
                    ImGui::TableNextColumn();
                    arrows("slot", &f.to_slot, SAVES_SLOTS, [](int k) { return std::string(L(saves_slot_name(k))); }, slot_w);
                }
                ImGui::PopID();
                any |= f.take && !f.problem;
                for (int j = 0; j < i; j++)
                    clash |= f.take && g_loose.f[j].take && f.to_slot == g_loose.f[j].to_slot &&
                             !strcmp(f.to_seed, g_loose.f[j].to_seed);
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        if (clash) ImGui::TextColored(red, "%s", L("Two saves go to the same slot."));
        ImGui::TextUnformatted(L("Pick where each save goes. The saves it replaces are backed up first."));
        ImGui::Spacing();
        ImGui::BeginDisabled(!any || clash);
        if (ImGui::Button(L("Import"), bw) && any && !clash) next = S_WORKING, run(loose_thread);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetItemDefaultFocus();
        if (ImGui::Button(L("Cancel"), bw) || esc) next = S_NONE, drop_picked();
    } else if (g_state == S_EXPORT_ASK) {
        title(L("Export saves"));
        static const char *const what[2] = {LN("All saves"), LN("One save")};
        int one = g_export_one;
        float what_w = SDL_max(ImGui::CalcTextSize(L(what[0])).x, ImGui::CalcTextSize(L(what[1])).x);
        if (arrows("what", &one, 2, [](int k) { return std::string(L(what[k])); }, what_w)) g_export_one = one;
        if (g_export_one) {
            float game_w = 0;
            for (int i = 0; i < g_here.n; i++) game_w = SDL_max(game_w, ImGui::CalcTextSize(game_name(g_here.g[i])).x);
            game_w = SDL_min(game_w, 360 * sc);
            ImGui::Spacing();
            if (arrows("game", &g_export_game, g_here.n, [](int k) { return std::string(game_name(g_here.g[k])); }, game_w))
                for (int t = 0; t < SAVES_SLOTS; t++)
                    if (g_here.g[g_export_game].slots >> t & 1) { g_export_slot = t; break; }
            ImGui::SameLine(0, 20 * sc);
            std::vector<int> have;  // (only the slots this game has)
            for (int t = 0; t < SAVES_SLOTS; t++)
                if (g_here.g[g_export_game].slots >> t & 1) have.push_back(t);
            int k = 0;
            while (k < (int)have.size() && have[k] != g_export_slot) k++;
            if (k == (int)have.size()) k = 0;
            arrows("slot", &k, (int)have.size(), [&](int j) { return std::string(L(saves_slot_name(have[j]))); }, widest_slot());
            g_export_slot = have.empty() ? 0 : have[k];
        }
        ImGui::Spacing();
        if (ImGui::Button(L("Export"), bw)) {
            g_export_seed = g_export_one ? g_here.g[g_export_game].seed : "";
            next = S_NONE;
            start_export();
        }
        ImGui::SameLine();
        ImGui::SetItemDefaultFocus();
        if (ImGui::Button(L("Cancel"), bw) || esc) next = S_NONE;
    }
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    if (next == S_NONE) ImGui::CloseCurrentPopup(), g_open = false;
    g_state = next;
    ImGui::EndPopup();
}
