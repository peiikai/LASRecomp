// Mouse buttons on the keyboard's inputs (#955): the capture in Controls > Configure Inputs, a held button through the
// real input.c, touch screens' mouse left alone, and the larecomp.ini lines (old files still load). Real SDL events,
// no window, no game files.
// Build: clang -std=gnu11 -O2 $(pkg-config --cflags sdl3) tools/test_mouse_bind.c $(pkg-config --libs sdl3) -o build/test-mouse-bind
#include <SDL3/SDL.h>
static void input_reset(void);
static void input_pad_poll(void);
static void input_load_user_mappings(void);
static bool input_user_blocked(const SDL_Event *e);
static int input_pad_family(void);
static void input_handle_event(const SDL_Event *e);
static void input_frame(uint64_t frame);
static uint64_t input_buttons_now(void);
#include "../runtime/hle.h"
#include "../runtime/ipc.h"
#undef HLE_FUNC
#define HLE_FUNC(sym, fn) static void fn(Cpu *c)
#undef RT_ON_RESET
#define RT_ON_RESET(fn) static void fn(void)
#undef SERVICE
#define SERVICE(name, fn) static void fn(Service *s, IpcReq *req, IpcResp *resp)
#include "../runtime/hle/input.c"
#include "../runtime/hle/bindings.c"
#include "../runtime/services/hid_set.c"
#undef NDEBUG
#include <assert.h>

static bool menu_up, in_play = true;
bool menu_is_open(void) { return menu_up; }
bool menu_input_captured(void) { return menu_up; }
int game_in_play(void) { return in_play; }
Settings g_settings;
KEvent *kernel_create_event_pair(uint32_t *w, uint32_t *r) { abort(); }
KSharedMem *kernel_create_shared_memory(uint64_t size, void (*on_map)(KSharedMem *), uint32_t *handle) { abort(); }
Service *service_new(const char *n, ServiceHandler h, void *state) { abort(); }
void ipc_return_object(IpcResp *r, Service *s) { abort(); }
int cheats_link_health(int *max) { abort(); }

static SDL_Event mouse(int button, bool down, SDL_MouseID which) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.which = which, e.button.button = (Uint8)button, e.button.down = down, e.button.clicks = 1;
    return e;
}
// the event loop's order (metal.m / vulkan device.c): the menu (with a capture) first, then the game's input
static void send(int button, bool down, SDL_MouseID which) {
    SDL_Event e = mouse(button, down, which);
    if (menu_up && bind_capture_event(&e)) return;
    if (menu_up) return;  // (the overlay menu takes every click: menu_handle_event)
    input_handle_event(&e);
}
static bool capture_takes(int button, bool down, SDL_MouseID which) {
    SDL_Event e = mouse(button, down, which);
    return bind_capture_event(&e);
}
static uint64_t bit(int slot) { return 1ull << slot; }

int main(void) {
    const char *off[] = {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_IOKIT, SDL_HINT_JOYSTICK_MFI, SDL_HINT_JOYSTICK_RAWINPUT,
                         SDL_HINT_JOYSTICK_WGI, SDL_HINT_JOYSTICK_GAMEINPUT, SDL_HINT_JOYSTICK_DIRECTINPUT,
                         SDL_HINT_XINPUT_ENABLED};
    for (size_t i = 0; i < sizeof off / sizeof *off; i++) SDL_SetHint(off[i], "0");  // (physical controllers: left alone)
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    SDL_Event none = {0};
    input_handle_event(&none);

    // Labels
    assert(!strcmp(bind_key_label(BIND_MOUSE + SDL_BUTTON_LEFT), "Left click"));
    assert(!strcmp(bind_key_label(BIND_MOUSE + SDL_BUTTON_RIGHT), "Right click"));
    assert(!strcmp(bind_key_label(BIND_MOUSE + SDL_BUTTON_X2), "Mouse button 5"));
    assert(!strcmp(bind_key_label(SDL_SCANCODE_K), "K"));

    // Capture (the overlay menu up): left click on B (the sword), its release taken too (not a click on the menu)
    menu_up = true;
    bind_capture_begin(BIND_DEV_KEY, BIND_B);
    assert(capture_takes(SDL_BUTTON_LEFT, true, 1));
    assert(g_bind_key[BIND_B] == BIND_MOUSE + SDL_BUTTON_LEFT && !bind_capture_active(NULL, NULL, NULL));
    assert(capture_takes(SDL_BUTTON_LEFT, false, 1));
    assert(!capture_takes(SDL_BUTTON_LEFT, true, 1) && !capture_takes(SDL_BUTTON_LEFT, false, 1));  // (menu clicks again)
    // right click on R (the shield)
    bind_capture_begin(BIND_DEV_KEY, BIND_R);
    assert(capture_takes(SDL_BUTTON_RIGHT, true, 1) && capture_takes(SDL_BUTTON_RIGHT, false, 1));
    assert(g_bind_key[BIND_R] == BIND_MOUSE + SDL_BUTTON_RIGHT);
    // a click already on another input swaps, as a key does: A takes left click, B gets A's K
    bind_capture_begin(BIND_DEV_KEY, BIND_A);
    assert(capture_takes(SDL_BUTTON_LEFT, true, 1) && capture_takes(SDL_BUTTON_LEFT, false, 1));
    assert(g_bind_key[BIND_A] == BIND_MOUSE + SDL_BUTTON_LEFT && g_bind_key[BIND_B] == SDL_SCANCODE_K);
    int kind = bind_last_result(NULL, NULL, NULL, NULL);
    assert(kind == 2);
    bind_capture_begin(BIND_DEV_KEY, BIND_B);  // (back: left on B, K on A)
    assert(capture_takes(SDL_BUTTON_LEFT, true, 1) && capture_takes(SDL_BUTTON_LEFT, false, 1));
    assert(g_bind_key[BIND_B] == BIND_MOUSE + SDL_BUTTON_LEFT && g_bind_key[BIND_A] == SDL_SCANCODE_K);
    // a controller capture leaves the mouse to the menu; a touch screen's finger (SDL's touch mouse) never binds
    bind_capture_begin(BIND_DEV_PAD, BIND_A);
    assert(!capture_takes(SDL_BUTTON_LEFT, true, 1) && bind_capture_active(NULL, NULL, NULL));
    bind_capture_cancel();
    bind_capture_begin(BIND_DEV_KEY, BIND_X);
    assert(!capture_takes(SDL_BUTTON_LEFT, true, SDL_TOUCH_MOUSEID) && bind_capture_active(NULL, NULL, NULL));
    assert(!capture_takes(SDL_BUTTON_LEFT, false, SDL_TOUCH_MOUSEID));
    bind_capture_cancel();
    // while the overlay menu is up, clicks are the menu's: nothing reaches the game
    send(SDL_BUTTON_LEFT, true, 1);
    assert(!key_buttons);
    send(SDL_BUTTON_LEFT, false, 1);
    menu_up = false;
    input_reset();  // (set_open: closing the menu)

    // In play: a held right click keeps R (the shield) held for the whole press; left click is B
    send(SDL_BUTTON_RIGHT, true, 1);
    assert(key_buttons == bit(BIND_R) && (press_unseen & bit(BIND_R)));
    for (int i = 0; i < 5; i++) {
        SDL_Event motion = {0};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        input_handle_event(&motion);
        assert(key_buttons == bit(BIND_R));
    }
    send(SDL_BUTTON_LEFT, true, 1);
    assert(key_buttons == (bit(BIND_R) | bit(BIND_B)));
    send(SDL_BUTTON_LEFT, false, 1);
    assert(key_buttons == bit(BIND_R) && (tap_buttons & bit(BIND_B)));  // (a quick click still reaches the game)
    send(SDL_BUTTON_RIGHT, false, 1);
    assert(!key_buttons);
    // a key and a click on two inputs together; an unbound button does nothing
    SDL_Event k = {0};
    k.type = SDL_EVENT_KEY_DOWN, k.key.scancode = SDL_SCANCODE_K, k.key.down = true;
    input_handle_event(&k);
    send(SDL_BUTTON_LEFT, true, 1);
    send(SDL_BUTTON_MIDDLE, true, 1);
    assert(key_buttons == (bit(BIND_A) | bit(BIND_B)));
    k.type = SDL_EVENT_KEY_UP, k.key.down = false;
    input_handle_event(&k);
    assert(key_buttons == bit(BIND_B));
    // the menu opening forgets the held click (input_reset)
    input_reset();
    assert(!key_buttons);
    send(SDL_BUTTON_LEFT, false, 1);
    send(SDL_BUTTON_MIDDLE, false, 1);
    // touch screens: a tap is SDL's touch mouse, never a bound click
    send(SDL_BUTTON_LEFT, true, SDL_TOUCH_MOUSEID);
    assert(!key_buttons);
    send(SDL_BUTTON_LEFT, false, SDL_TOUCH_MOUSEID);

    // larecomp.ini: written by name, read back; an older file's key names still load; an unknown name changes nothing
    FILE *f = fopen("build/test-mouse-bind.ini", "w+");  // (not tmpfile(): Windows wants the drive's root for it)
    assert(f);
    bind_settings_save(f);
    rewind(f);
    char line[256], all[4096] = "";
    while (fgets(line, sizeof line, f)) strncat(all, line, sizeof all - strlen(all) - 1);
    assert(strstr(all, "bind_key_b = mouse_left\n") && strstr(all, "bind_key_r = mouse_right\n"));
    int16_t saved[BIND_KEY_COUNT];
    memcpy(saved, g_bind_key, sizeof saved);
    bind_reset(BIND_DEV_KEY);
    assert(g_bind_key[BIND_B] == SDL_SCANCODE_J);
    rewind(f);
    while (fgets(line, sizeof line, f)) {
        char key[64], val[64];
        if (sscanf(line, "%63s = %63[^\n]", key, val) == 2) assert(bind_settings_load(key, val));
    }
    fclose(f);
    remove("build/test-mouse-bind.ini");
    assert(!memcmp(saved, g_bind_key, sizeof saved));
    bind_settings_load("bind_key_b", "J");
    bind_settings_load("bind_key_x", "mouse_x1");
    bind_settings_load("bind_key_y", "mouse_x9");
    assert(g_bind_key[BIND_B] == SDL_SCANCODE_J && g_bind_key[BIND_X] == BIND_MOUSE + SDL_BUTTON_X1 &&
           g_bind_key[BIND_Y] == SDL_SCANCODE_I);

    // the cursor: a click bound to the game is play (stays hidden); on the menu, the start screen or unbound, it shows
    SDL_Event kd = {0};
    kd.type = SDL_EVENT_KEY_DOWN, kd.key.scancode = SDL_SCANCODE_W;
    SDL_Event c = mouse(SDL_BUTTON_X1, true, 1);
    input_cursor_event(&kd);
    input_cursor_event(&c);
    assert(cursor_hidden);
    menu_up = true;
    input_cursor_event(&c);
    assert(!cursor_hidden);
    menu_up = false;
    input_cursor_event(&kd);
    c = mouse(SDL_BUTTON_MIDDLE, true, 1);
    input_cursor_event(&c);
    assert(!cursor_hidden);

    SDL_Quit();
    puts("PASS: mouse capture (left / right, swap, release taken, pad and touch left alone), held clicks, menu and "
         "touch kept out, ini round trip");
    return 0;
}
