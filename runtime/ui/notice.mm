// Small notices over the game and the start screen: the device pop-ups, and the Interface settings page that turns
// them off (notice.h). Drawn with ImGui into the overlay, so Metal and Vulkan both get them.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#include <string>
#include <vector>
#include "imgui.h"
#include "notice.h"
#include "i18n.h"
#include "option_rows.h"
#include "plastic.h"
#include "../platform.h"
extern "C" {
#include "../settings.h"
#include "../crashreport.h"
#include "../discord.h"
extern "C" const char *crash_report_text(void);  // menu.mm: what a report holds
}

// ---- shared pieces

float notice_fade(float t, float in, float hold, float out) {
    if (t <= 0 || t >= in + hold + out) return 0;
    float a = t < in ? t / in : t > in + hold ? 1 - (t - in - hold) / out : 1;
    return a * a * (3 - 2 * a);
}

float notice_pad_icon(ImDrawList *dl, ImVec2 p, float h, ImU32 col, ImU32 hole) {
    float w = h * 1.55f, r = h * 0.30f;
    ImVec2 a(p.x, p.y - h * 0.36f), b(p.x + w, p.y + h * 0.22f);
    dl->AddCircleFilled(ImVec2(a.x + r * 1.05f, p.y + h * 0.12f), r * 1.05f, col, 20);  // grips
    dl->AddCircleFilled(ImVec2(b.x - r * 1.05f, p.y + h * 0.12f), r * 1.05f, col, 20);
    dl->AddRectFilled(a, b, col, h * 0.28f);
    float cx = a.x + w * 0.27f, cy = p.y - h * 0.08f, k = h * 0.15f, t = h * 0.055f;  // d-pad
    dl->AddRectFilled(ImVec2(cx - k, cy - t), ImVec2(cx + k, cy + t), hole);
    dl->AddRectFilled(ImVec2(cx - t, cy - k), ImVec2(cx + t, cy + k), hole);
    float bx = b.x - w * 0.27f, br = h * 0.06f;  // face buttons
    dl->AddCircleFilled(ImVec2(bx, cy - k * 0.8f), br, hole, 10);
    dl->AddCircleFilled(ImVec2(bx, cy + k * 0.8f), br, hole, 10);
    dl->AddCircleFilled(ImVec2(bx - k * 0.8f, cy), br, hole, 10);
    dl->AddCircleFilled(ImVec2(bx + k * 0.8f, cy), br, hole, 10);
    return w;
}

void notice_panel(ImDrawList *dl, ImVec2 a, ImVec2 b, float alpha, float scale) {
    const PlasticTheme &t = plastic_theme();
    float fw = 6 * scale, in = 4 * scale;  // (plastic_panel's frame, slimmer: a small panel over the game)
    ImVec4 p = t.panel, p2 = t.panel2, f = t.frame, fi = t.frame_inner;
    // (the paper a little more solid than the menu's: over a busy scene the text has to read on its own)
    p.w = fminf(1.0f, p.w + 0.14f) * alpha, p2.w = fminf(1.0f, p2.w + 0.14f) * alpha, f.w *= alpha, fi.w *= alpha;
    dl->PushClipRectFullScreen();
    plastic_add(dl, a, b, 16 * scale, p, PK_SLAB, 8 * scale, 0.3f, p2, 0, t.mottle * scale);
    plastic_add(dl, ImVec2(a.x + in, a.y + in), ImVec2(b.x - in, b.y - in), 13 * scale, f, PK_RING, 4 * scale, 1.0f, fi, fw);
    dl->PopClipRect();
}

// a USB plug (wired), its left middle at p, h tall; returns its width
static float usb_icon(ImDrawList *dl, ImVec2 p, float h, ImU32 col) {
    float w = h * 0.62f, cx = p.x + w * 0.5f, top = p.y - h * 0.5f, lw = fmaxf(1.0f, h * 0.09f);
    dl->AddRectFilled(ImVec2(cx - w * 0.30f, top), ImVec2(cx + w * 0.30f, top + h * 0.30f), col, h * 0.04f);  // the plug
    dl->AddRectFilled(ImVec2(cx - w * 0.5f, top + h * 0.30f), ImVec2(cx + w * 0.5f, top + h * 0.62f), col, h * 0.08f);
    dl->AddLine(ImVec2(cx, top + h * 0.62f), ImVec2(cx, top + h), col, lw * 1.6f);  // the cable
    return w;
}

// radio waves (wireless): two arcs over a dot; returns its width
static float wireless_icon(ImDrawList *dl, ImVec2 p, float h, ImU32 col) {
    float w = h * 0.95f, cx = p.x + w * 0.5f, cy = p.y + h * 0.38f, lw = fmaxf(1.2f, h * 0.11f);
    dl->AddCircleFilled(ImVec2(cx, cy - h * 0.04f), h * 0.09f, col, 12);
    for (int i = 1; i <= 2; i++) {
        float r = h * (0.30f + 0.30f * i);
        dl->PathArcTo(ImVec2(cx, cy), r, -3.14159265f * 0.78f, -3.14159265f * 0.22f, 16);
        dl->PathStroke(col, 0, lw);
    }
    return w;
}

// ---- the device pop-ups

extern char g_window_shot_request[256];  // runtime/hle/hookshot.c (test shots)

namespace {
enum Conn { CONN_UNKNOWN, CONN_WIRED, CONN_WIRELESS };
struct Pop {
    bool message = false;  // a message (notice_message): head and line in English, shown translated; else a device's
    std::string head, line;
    bool added;
    std::string name;
    int conn;
    double since;   // (pending) when the change was seen
    float age = 0;  // (shown) seconds on screen, stopped while the menu is up
    float y = -1;   // its top now (eases toward its place in the stack; -1: not placed yet)
};
const float kIn = 0.30f, kHold = 3.4f, kOut = 0.30f;
const float kMsgHold = 8.0f;  // (a message is read, not glanced at)
float hold_of(const Pop &p) { return p.message ? kMsgHold : kHold; }
float life_of(const Pop &p) { return kIn + hold_of(p) + kOut; }
const double kSettle = 0.35;  // a change waits this long first: a pad gone and back (Steam Input swapping a physical
                              // pad for its virtual one, a loose cable) in that time shows nothing
const int kMaxShown = 3;
std::mutex g_lock;
std::vector<Pop> g_pending, g_shown;
struct Known { SDL_JoystickID id; std::string name; int conn; bool apple; bool twin; };
std::vector<Known> g_known;
bool g_first = true;
double g_last_poll = -1, g_last_draw = -1;
bool g_menu_open;
}

static int conn_of(SDL_JoystickID id) {
    SDL_Gamepad *g = SDL_GetGamepadFromID(id);  // (only one already open: input.c / the start screen open them)
    if (!g) return CONN_UNKNOWN;
    switch (SDL_GetGamepadConnectionState(g)) {
    case SDL_JOYSTICK_CONNECTION_WIRED: return CONN_WIRED;
    case SDL_JOYSTICK_CONNECTION_WIRELESS: return CONN_WIRELESS;
    default: return CONN_UNKNOWN;
    }
}

// a change seen (g_lock held): it settles first; the opposite change for the same pad still settling cancels both
static void change(bool added, const std::string &name, int conn, double now) {
    for (size_t i = 0; i < g_pending.size(); i++)
        if (g_pending[i].added != added && g_pending[i].name == name) {
            fprintf(stderr, "[notice] %s \"%s\" undone at once: not shown\n", added ? "removal of" : "connection of", name.c_str());
            g_pending.erase(g_pending.begin() + i);
            return;
        }
    Pop p;
    p.added = added, p.name = name, p.conn = conn, p.since = now;
    g_pending.push_back(p);
}

// test: LARECOMP_NOTICE_TEST="<secs>:+<name>,<secs>:-<name>,..." - pretend those pads came (+) and went (-) at those
// times after the first poll (no SDL device)
static void test_script(double now) {
    static const char *spec = getenv("LARECOMP_NOTICE_TEST");
    static double t0 = -1;
    static size_t next;
    static std::vector<std::pair<double, std::string>> steps;
    if (!spec) return;
    if (t0 < 0) {
        t0 = now;
        std::string s = spec;
        size_t at = 0;
        while (at < s.size()) {
            size_t e = s.find(',', at);
            if (e == std::string::npos) e = s.size();
            std::string item = s.substr(at, e - at);
            size_t c = item.find(':');
            if (c != std::string::npos) steps.push_back({atof(item.c_str()), item.substr(c + 1)});
            at = e + 1;
        }
    }
    while (next < steps.size() && now - t0 >= steps[next].first) {
        const std::string &st = steps[next++].second;
        if (st.size() > 1) change(st[0] == '+', st.substr(1), st[0] == '+' ? CONN_WIRED : CONN_UNKNOWN, now);
    }
}

void notice_poll(void) {
    double now = SDL_GetTicksNS() / 1e9;
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_last_poll >= 0 && now - g_last_poll < 0.1) return;
    g_last_poll = now;
    bool on = g_settings.notify_devices;
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    std::vector<Known> cur;
    for (int i = 0; ids && i < n; i++) {
        const char *nm = SDL_GetGamepadNameForID(ids[i]);
        const char *path = SDL_GetGamepadPathForID(ids[i]);
        // (macOS: Apple's GameController copy of a pad SDL also has through HID - vendor 05ac, no path)
        bool apple = SDL_GetGamepadVendorForID(ids[i]) == 0x05ac && !(path && path[0]);
        cur.push_back({ids[i], nm && nm[0] ? nm : "Controller", conn_of(ids[i]), apple, false});
    }
    SDL_free(ids);
    for (const Known &k : cur) {
        bool seen = false;
        for (Known &o : g_known)
            if (o.id == k.id) { seen = true; if (k.conn != CONN_UNKNOWN) o.conn = k.conn; }
        if (seen) continue;
        // One pad seen twice (the user's SNES controller, 2026-12-06: "Nintendo SNES Controller" through HID and
        // "SNES Controller" through Apple's GameController a moment later): the Apple copy of a pad already known, or
        // the other way round, under a name inside the other's, is the same pad - no pop-up for it, coming or going.
        Known nk = k;
        for (const Known &o : g_known)
            if (!o.twin && o.apple != k.apple &&
                (o.name.find(k.name) != std::string::npos || k.name.find(o.name) != std::string::npos))
                nk.twin = true;
        g_known.push_back(nk);
        if (nk.twin) {
            fprintf(stderr, "[notice] %s: the same pad again (Apple's copy), not shown\n", k.name.c_str());
            continue;
        }
        if (on) change(true, k.name, k.conn, now);  // (the first poll: pads already connected at launch, once)
        const char *path = SDL_GetGamepadPathForID(k.id);
        fprintf(stderr, "[notice] controller %s: %s (%04x:%04x %s)\n", g_first ? "at launch" : "connected", k.name.c_str(),
                SDL_GetGamepadVendorForID(k.id), SDL_GetGamepadProductForID(k.id), path ? path : "");
    }
    for (size_t i = 0; i < g_known.size();) {
        bool still = false;
        for (const Known &k : cur) still |= k.id == g_known[i].id;
        if (still) { i++; continue; }
        fprintf(stderr, "[notice] controller removed: %s\n", g_known[i].name.c_str());
        if (on && !g_known[i].twin) change(false, g_known[i].name, CONN_UNKNOWN, now);
        g_known.erase(g_known.begin() + i);
    }
    g_first = false;
    test_script(now);
    if (!on) {  // (device pop-ups off: theirs go, messages stay)
        for (std::vector<Pop> *v : {&g_pending, &g_shown})
            for (size_t i = 0; i < v->size();)
                if (!(*v)[i].message) v->erase(v->begin() + i);
                else i++;
    }
    // settled ones take a free place (waiting under the in-game menu; dropped if they waited long: old news)
    for (size_t i = 0; i < g_pending.size();) {
        Pop &p = g_pending[i];
        if (now - p.since > 30 && !p.message) { g_pending.erase(g_pending.begin() + i); continue; }
        if (now - p.since >= kSettle && !g_menu_open && (int)g_shown.size() < kMaxShown) {
            g_shown.push_back(p);
            g_pending.erase(g_pending.begin() + i);
            continue;
        }
        i++;
    }
}

void notice_message(const char *head, const char *line) {
    std::lock_guard<std::mutex> lk(g_lock);
    Pop p;
    p.message = true, p.head = head, p.line = line, p.added = true, p.conn = CONN_UNKNOWN;
    p.since = SDL_GetTicksNS() / 1e9 - kSettle;  // (nothing to settle: shown at the next poll)
    g_pending.push_back(p);
    fprintf(stderr, "[notice] message: %s - %s\n", head, line);
}

bool notice_wanted(bool menu_open) {
    std::lock_guard<std::mutex> lk(g_lock);
    g_menu_open = menu_open;
    if (menu_open) g_last_draw = -1;  // (their time stops under the menu)
    return !menu_open && !g_shown.empty();
}

void notice_draw(ImVec2 ds, float scale, ImFont *font) {
    std::lock_guard<std::mutex> lk(g_lock);
    double now = SDL_GetTicksNS() / 1e9;
    float dt = g_last_draw < 0 ? 0 : fminf((float)(now - g_last_draw), 0.1f);
    g_last_draw = now;
    for (Pop &p : g_shown) p.age += dt;
    for (size_t i = 0; i < g_shown.size();)  // (gone: the ones under it move up)
        if (g_shown[i].age >= life_of(g_shown[i])) g_shown.erase(g_shown.begin() + i);
        else i++;
    if (g_shown.empty()) return;
    {   // (test, in game: LARECOMP_NOTICE_SHOTS=<dir> - the window at these times after the first pop-up came)
        // (LARECOMP_NOTICE_SHOT_AT=<secs>,<secs>,...: other times, up to 8)
        static const char *dir = getenv("LARECOMP_NOTICE_SHOTS");
        static float at[8] = {0.12f, 1.0f, 2.2f, 3.95f, 4.7f, 6.0f};
        static int n_at = 6;
        static double t0 = -1;
        static int next;
        if (dir && t0 < 0) {
            t0 = now;
            if (const char *e = getenv("LARECOMP_NOTICE_SHOT_AT"))
                for (n_at = 0; *e && n_at < 8; n_at++) {
                    at[n_at] = (float)atof(e);
                    e = strchr(e, ',');
                    if (!e) { n_at++; break; }
                    e++;
                }
        }
        if (dir && next < n_at && now - t0 >= at[next] && !g_window_shot_request[0])
            snprintf(g_window_shot_request, sizeof g_window_shot_request, "%s/pop_%d_%.2fs.png", dir, next, now - t0), next++;
    }

    const PlasticTheme &th = plastic_theme();
    if (!font) font = ImGui::GetFont();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float hs = 24 * scale, ns = 32 * scale;  // the header (small capitals) and the name
    float padx = 30 * scale, pady = 20 * scale, gap = 8 * scale, bar = 5 * scale, ih = hs * 0.95f, ig = 10 * scale;
    float margin = 32 * scale, space = 12 * scale;
    float h = pady + hs + gap + ns + pady + bar;
    float maxw_dev = fminf(ds.x * 0.45f, 640 * scale);
    float y = margin;
    for (Pop &p : g_shown) {
        std::string head = i18n_upper(p.message ? L(p.head.c_str()) : p.added ? L("Controller connected") : L("Controller disconnected"));
        // the name as SDL has it (a message: its line), cut short with "..." when it doesn't fit
        std::string name = p.message ? L(p.line.c_str()) : p.name;
        float maxw = p.message ? fminf(ds.x * 0.7f, 1200 * scale) : maxw_dev;  // (a message: a sentence, not a name)
        float icons = p.message ? ih * 0.9f : ih * 1.55f + (p.added && p.conn != CONN_UNKNOWN ? ig + ih * 0.95f : 0);
        float hw = font->CalcTextSizeA(hs, FLT_MAX, 0, head.c_str()).x + ig * 2 + icons;
        float nw = font->CalcTextSizeA(ns, FLT_MAX, 0, name.c_str()).x;
        float inner = fminf(maxw - 2 * padx, fmaxf(fmaxf(hw, nw), 360 * scale - 2 * padx));
        while (nw > inner && name.size() > 1 && font->CalcTextSizeA(ns, FLT_MAX, 0, (name + "...").c_str()).x > inner) {  // (fits whole: kept)
            size_t cut = name.size() - 1;
            while (cut > 0 && ((unsigned char)name[cut] & 0xC0) == 0x80) cut--;  // (whole UTF-8 characters)
            name.resize(cut);
            if (font->CalcTextSizeA(ns, FLT_MAX, 0, (name + "...").c_str()).x <= inner) { name += "..."; break; }
        }
        float w = inner + 2 * padx;
        // in: slides in from the right and fades in; out: fades out and slides back a little
        float hold = hold_of(p), life = life_of(p);
        float alpha = notice_fade(p.age, kIn, hold, kOut);
        float slide = p.age < kIn ? 1 - p.age / kIn : p.age > kIn + hold ? (p.age - kIn - hold) / kOut * 0.35f : 0;
        slide = slide * slide * (w + margin);
        if (p.y < 0) p.y = y;
        p.y += (y - p.y) * fminf(1.0f, dt * 12);  // (one above it gone: up into its place)
        float x1 = ds.x - margin + slide, x0 = x1 - w, y0 = p.y;
        if (alpha <= 0.001f) { y += h + space; continue; }
        notice_panel(dl, ImVec2(x0, y0), ImVec2(x1, y0 + h), alpha, scale);
        int ai = (int)(alpha * 255);
        auto fade = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32)((c >> IM_COL32_A_SHIFT & 255) * ai / 255) << IM_COL32_A_SHIFT; };
        float tx = x0 + padx, ty = y0 + pady;
        dl->AddText(font, hs, ImVec2(tx, ty), fade(th.section), head.c_str());
        dl->AddText(font, ns, ImVec2(tx, ty + hs + gap), fade(th.text), name.c_str());
        // the icons at the header's right: the connection (wired / wireless), then the pad
        ImVec4 hv = th.panel;
        hv.w = alpha;
        ImU32 ic = fade(th.title), hole = ImGui::ColorConvertFloat4ToU32(ImVec4(0.20f, 0.15f, 0.06f, alpha));
        float ix = x1 - padx - ih * 1.55f, icy = ty + hs * 0.55f;
        if (p.message) {  // (a download arrow: the stem, its head, the tray under it)
            float aw = ih * 0.9f, cx = x1 - padx - aw * 0.5f, top = icy - ih * 0.5f, lw = fmaxf(1.5f, ih * 0.13f);
            dl->AddLine(ImVec2(cx, top), ImVec2(cx, top + ih * 0.62f), ic, lw);
            dl->AddTriangleFilled(ImVec2(cx - aw * 0.32f, top + ih * 0.42f), ImVec2(cx + aw * 0.32f, top + ih * 0.42f),
                                  ImVec2(cx, top + ih * 0.78f), ic);
            dl->AddLine(ImVec2(cx - aw * 0.5f, top + ih * 0.95f), ImVec2(cx + aw * 0.5f, top + ih * 0.95f), ic, lw);
        } else {
            notice_pad_icon(dl, ImVec2(ix, icy), ih, p.added ? ic : fade(th.text_dim), hole);
        }
        if (!p.added) {  // (gone: the pad crossed out)
            float lw = fmaxf(1.5f, 2.2f * scale);
            dl->AddLine(ImVec2(ix - 2 * scale, icy + ih * 0.42f), ImVec2(ix + ih * 1.55f + 2 * scale, icy - ih * 0.5f), fade(th.warn), lw);
        } else if (p.conn == CONN_WIRED) {
            usb_icon(dl, ImVec2(ix - ig - ih * 0.62f, icy), ih, ic);
        } else if (p.conn == CONN_WIRELESS) {
            wireless_icon(dl, ImVec2(ix - ig - ih * 0.95f, icy), ih, ic);
        }
        // the bar along the bottom, inside the frame: full when it comes, empty when it goes
        float frac = fmaxf(0.0f, 1 - p.age / life);
        float in = 12 * scale, by1 = y0 + h - in, by0 = by1 - bar;
        ImVec4 g = th.row_sel;
        g.w = 0.85f * alpha;
        float bx0 = x0 + in + 6 * scale, bx1 = x1 - in - 6 * scale;
        dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), fade(IM_COL32(0, 0, 0, 70)), bar * 0.5f);
        if (frac > 0)
            dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + (bx1 - bx0) * frac, by1), ImGui::ColorConvertFloat4ToU32(g), bar * 0.5f);
        y += h + space;
    }
}

// ---- Settings > Interface

static int g_iface_back_frame = -10;  // the frame B / Esc went back to the left column (the menu mustn't close on it)
bool interface_took_back(void) { return g_iface_back_frame == ImGui::GetFrameCount(); }

void interface_draw(float scale) {
    // Notifications on the left (its value: which kinds are on), its kinds on the right: All / None, then each kind
    // (user 2026-12-06): device pop-ups, and the achievement popups (from General, user 2026-12-06).
    static bool in_right;
    static int focus_right;  // (A / Right on Notifications: the cursor goes to the right column next frame)
    bool *kinds[] = {&g_settings.notify_devices, &g_settings.achievement_popups};
    const int nk = sizeof kinds / sizeof kinds[0];
    int on = 0;
    for (bool *k : kinds) on += *k;
    if (in_right && (opt_pressed_back() || (opt_pressed_left() && !opt_focused_lr()))) {
        focus_right = -1;
        if (opt_pressed_back()) g_iface_back_frame = ImGui::GetFrameCount();  // (B was the page's: not the menu's as well)
    }

    opt_begin("##interface", scale, true);
    opt_section("Interface");
    if (in_right) opt_mark_next();
    bool open = opt_link("Notifications", "Choose which notifications are shown.", on == nk ? L("All") : on ? L("Some") : L("None"));
    // the right column holds the Notifications rows only while Notifications is the row chosen on the left (or the
    // cursor is in them); another left row shows its description there instead (user 2026-12-06)
    static bool show_kinds;
    if (open || in_right || opt_item_nav_focused() || ImGui::IsItemHovered()) show_kinds = true;
    if (focus_right < 0) focus_right = 0, opt_focus_item();
    if (open && !(ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left))) focus_right = 1;
    bool other_rows = false;  // (rows besides Notifications: each shows its own description on the right)
    bool other_hov = false;  // (the mouse on one of them: its description alone, even with the cursor in the list)
    // (user 2026-12-06: the start screen skipped at launch, its shader step kept - launcher.mm g_prep_only)
    if (opt_toggle("Skip ReAwakening Menu", &g_settings.skip_menu, false,
                   "Goes straight into the game when you launch ReAwakening."))
        settings_save();
    if (opt_item_nav_focused() || ImGui::IsItemHovered()) show_kinds = false, other_hov |= ImGui::IsItemHovered();
    other_rows = true;
    // (off: no check at launch, as LARECOMP_NO_UPDATE_CHECK - launcher.mm)
    if (opt_toggle("Check for ReAwakening Updates", &g_settings.check_updates, true,
                   "Checks GitHub releases for a new ReAwakening version on startup."))
        settings_save();
    if (opt_item_nav_focused() || ImGui::IsItemHovered()) show_kinds = false, other_hov |= ImGui::IsItemHovered();
#if !defined(__ANDROID__) && !PLAT_IOS
    // Discord Rich Presence (runtime/discord.c; user 2026-12-06, like Dusklight's): off clears it at once
    if (opt_toggle("Enable Discord Rich Presence", &g_settings.discord_presence, true,
                   "Shows on Discord that you're playing ReAwakening."))
        settings_save(), discord_poke();
    if (opt_item_nav_focused() || ImGui::IsItemHovered()) show_kinds = false, other_hov |= ImGui::IsItemHovered();
    other_rows = true;
#endif
    if (crashreport_available()) {  // (builds with crash reports only: runtime/crashreport.h)
        bool on = g_settings.crash_reports > 0;
        if (opt_toggle("Crash reporting", &on, false, crash_report_text())) crashreport_set(on);
        if (opt_item_nav_focused() || ImGui::IsItemHovered()) show_kinds = false, other_hov |= ImGui::IsItemHovered();
        other_rows = true;
    }
    if (!other_rows) show_kinds = true;  // (Notifications the only row: as before)
    // (the mouse leaving, the list comes back with the cursor on the row it was on: hidden, its rows lost the cursor)
    static int right_row, back_row = -1;
    if ((!show_kinds && !in_right) || other_hov) {
        opt_split();
        opt_desc_text();
        opt_split_end();
        if (other_hov && in_right) back_row = right_row;
        else if (!other_hov) in_right = false;
        return;
    }
    opt_split();
    opt_section("Notifications");
    // (room under it for 2 lines of description, not Crash reporting's whole list: its four rows without a scroll bar,
    // user 2026-12-22)
    opt_list_begin(true);
    if (focus_right > 0) focus_right = 0, opt_focus_next_row();
    auto row_start = [&](int k) { if (back_row == k) back_row = -1, opt_focus_next_row(); };
    auto row_end = [&](int k) { if (opt_item_nav_focused()) right_row = k; };
    row_start(0);
    opt_button_next();
    if (opt_action("Select All", "", "Turns every notification on.")) {
        for (bool *k : kinds) *k = true;
        settings_save();
    }
    row_end(0), row_start(1);
    opt_button_next();
    if (opt_action("Select None", "", "Turns every notification off.")) {
        for (bool *k : kinds) *k = false;
        settings_save();
    }
    row_end(1);
    opt_section("Types");
    row_start(2);
    if (opt_toggle("Device Notifications", &g_settings.notify_devices, true,
                   "A pop-up in the top right corner when a controller connects or disconnects."))
        settings_save();
    row_end(2), row_start(3);
    if (opt_toggle("Achievement Notifications", &g_settings.achievement_popups, false,
                   "Shows a short popup when you earn an achievement."))
        settings_save();
    row_end(3);
    opt_list_end();
    in_right = opt_in_right();
    opt_desc_text();
    opt_split_end();
}
