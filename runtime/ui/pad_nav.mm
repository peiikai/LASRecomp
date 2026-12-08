// Controller buttons into our ImGui menus: see pad_nav.h.
#include "pad_nav.h"
#include "i18n.h"
#include "imgui_internal.h"  // (ImGuiKey_Gamepad_BEGIN / END)
#include <atomic>
#include <math.h>
#include "input_bind.h"
#include "../settings.h"
#include "plastic.h"
#include <float.h>

static std::atomic<SDL_JoystickID> g_last_pad{0};

// Menu action -> the ImGui key the menus read (BIND_UI_* order)
static const ImGuiKey k_act_key[BIND_UI_COUNT] = {ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight,
                                                   ImGuiKey_GamepadFaceUp, ImGuiKey_GamepadStart};

ImGuiKey ui_pad_key(SDL_JoystickID which, int button, bool down) {
    static ImGuiKey held[PADB_HOST_COUNT];  // (the layout can change while a button is held: its release)
    if (button < 0 || button >= PADB_HOST_COUNT) return ImGuiKey_None;
    if (!down) { ImGuiKey k = held[button]; held[button] = ImGuiKey_None; if (k != ImGuiKey_None) return k; }
    if (down) g_last_pad = which;
    ImGuiKey k = ImGuiKey_None;
    int a = bind_ui_action(button);  // (LAS Menu, or the Confirm button setting)
    if (a >= 0) k = k_act_key[a - BIND_UI_CONFIRM];
    else switch (button) {  // tabs and moving: always these (custom LAS Menu: nothing else)
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: k = ImGuiKey_GamepadL1; break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: k = ImGuiKey_GamepadR1; break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: k = ImGuiKey_GamepadDpadUp; break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: k = ImGuiKey_GamepadDpadDown; break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: k = ImGuiKey_GamepadDpadLeft; break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: k = ImGuiKey_GamepadDpadRight; break;
    case SDL_GAMEPAD_BUTTON_WEST: if (!g_bind_ui_custom) k = ImGuiKey_GamepadFaceLeft; break;
    case SDL_GAMEPAD_BUTTON_BACK: if (!g_bind_ui_custom) k = ImGuiKey_GamepadBack; break;
    default: break;
    }
    if (down) held[button] = k;
    return k;
}

bool ui_pad_trigger(SDL_JoystickID which, int axis, int value, ImGuiKey *key, bool *down) {
    static bool on[2];
    if (axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return false;
    int t = axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    bool now = on[t] ? value > 8000 : value > 16000;  // (as the game's: runtime/hle/input.c)
    if (now == on[t]) return false;
    on[t] = now;
    *key = ui_pad_key(which, t ? PADB_RTRIGGER : PADB_LTRIGGER, now);
    *down = now;
    return *key != ImGuiKey_None;
}

static int g_stick_held = -1;
static float g_stick_x, g_stick_y;
int ui_stick_dir(int axis, float v) {
    if (axis == SDL_GAMEPAD_AXIS_LEFTX) g_stick_x = v;
    else if (axis == SDL_GAMEPAD_AXIS_LEFTY) g_stick_y = v;
    else return g_stick_held;
    float ax = fabsf(g_stick_x), ay = fabsf(g_stick_y);
    int major = ax > ay ? (g_stick_x < 0 ? 0 : 1) : (g_stick_y < 0 ? 2 : 3);
    float mag = ax > ay ? ax : ay;
    int h = g_stick_held;
    if (h >= 0) {
        float hm = h == 0 ? -g_stick_x : h == 1 ? g_stick_x : h == 2 ? -g_stick_y : g_stick_y;
        float other = h < 2 ? ay : ax;
        if (hm < 0.3f) h = -1;                                // (let go)
        else if (other > hm && other >= 0.5f) h = major;      // (the other way pushed further: it takes over)
    }
    if (h < 0) h = mag >= 0.5f && ax != ay ? major : -1;      // (a new press: clearly one way)
    return g_stick_held = h;
}

void ui_nav_repeat(ImGuiIO &io, bool typing) {
    io.KeyRepeatDelay = typing ? 0.275f : 0.4f;
    io.KeyRepeatRate = typing ? 0.05f : 0.125f;
}

void ui_pad_release_all(ImGuiIO &io) {
    g_stick_held = -1;  // (pressed again by its next motion)
    io.ClearEventsQueue();  // (presses / releases not applied yet: from before)
    io.ClearInputKeys();
    for (int k = ImGuiKey_Gamepad_BEGIN; k < ImGuiKey_Gamepad_END; k++) io.KeysData[k - ImGuiKey_NamedKey_BEGIN].AnalogValue = 0;
}

int ui_pad_family(void) { return input_menu_family(g_last_pad.load()) % 3; }
const char *ui_pad_action_label(int act) {
    int f = ui_pad_family();
    return L(bind_pad_label(bind_ui_host(act), f));
}
const char *ui_pad_confirm_label(void) { return ui_pad_action_label(BIND_UI_CONFIRM); }
const char *ui_pad_back_label(void) { return ui_pad_action_label(BIND_UI_BACK); }
const char *ui_pad_start_label(void) { return ui_pad_action_label(BIND_UI_OK); }

bool ui_pad_face_symbol(ImDrawList *dl, ImFont *font, ImVec2 c, float r, int host, int fam, ImU32 fg) {
    if (host < 0 || host > 3) return false;  // (south, east, west, north)
    if (fam == 2) {  // PlayStation: cross / circle / square / triangle
        float k = r * 0.45f, t = r * 0.16f;
        if (host == 0) {
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), fg, t);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), fg, t);
        } else if (host == 1) {
            dl->AddCircle(c, k, fg, 20, t);
        } else if (host == 2) {
            dl->AddRect(ImVec2(c.x - k * 0.85f, c.y - k * 0.85f), ImVec2(c.x + k * 0.85f, c.y + k * 0.85f), fg, 0, 0, t);
        } else {
            dl->AddTriangle(ImVec2(c.x, c.y - k), ImVec2(c.x + k, c.y + k * 0.7f), ImVec2(c.x - k, c.y + k * 0.7f), fg, t);
        }
        return true;
    }
    static const char *const nin[4] = {"B", "A", "Y", "X"}, *const xb[4] = {"A", "B", "X", "Y"};
    const char *l = fam == 1 ? xb[host] : nin[host];
    float fs = r * 1.45f;
    ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, l);
    dl->AddText(font, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), fg, l);
    return true;
}

float ui_pad_glyph(ImDrawList *dl, ImFont *font, ImVec2 p, float h, int host, int fam, ImU32 bg, ImU32 fg) {
    float r = h * 0.5f;
    if (host >= 0 && host <= 3) {
        if (dl) {
            ImVec2 c(p.x + r, p.y + r);
            dl->AddCircleFilled(c, r, bg, 24);
            ui_pad_face_symbol(dl, font, c, r, host, fam, fg);
        }
        return h;
    }
    const char *l = fam == 0 && host == SDL_GAMEPAD_BUTTON_START ? "+" : fam == 0 && host == SDL_GAMEPAD_BUTTON_BACK ? "-"
                                                                                                                  : L(bind_pad_label(host, fam));
    bool sign = l[0] && !l[1];  // (+ / -: a bigger sign in a disc-wide pill)
    float fs = sign ? h * 1.0f : h * 0.68f;
    ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, l);
    float w = fmaxf(h * 1.3f, ts.x + h * 0.7f);
    if (dl) {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, r);
        dl->AddText(font, fs, ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), fg, l);
    }
    return w;
}

float ui_pad_hint(int act, const char *word, bool draw) {
    ImFont *font = ImGui::GetFont();
    float h = ImGui::GetFontSize(), gap = h * 0.35f;
    int host = bind_ui_host(act), fam = ui_pad_family();
    float gw = ui_pad_glyph(nullptr, font, ImVec2(0, 0), h, host, fam, 0, 0);
    float ww = ImGui::CalcTextSize(word).x, w = gw + gap + ww;
    if (!draw) return w;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const PlasticTheme &t = plastic_theme();
    ImVec4 ink = t.panel;
    ink.w = 1;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ui_pad_glyph(dl, font, p, h, host, fam, t.text_dim, ImGui::ColorConvertFloat4ToU32(ink));
    dl->AddText(ImVec2(p.x + gw + gap, p.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), word);
    ImGui::Dummy(ImVec2(w, h));
    return w;
}
