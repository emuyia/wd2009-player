#include <stdlib.h>

#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "controls.h"
#include "menu.h"
#include "wd.h"

#define NAME "White Day 2009"
#define RATE 44100
#define AUDIO_MS 60
#define AUDIO_MOST_MS 160

#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_ANDROID)
#define MOBILE 1
#else
#define MOBILE 0
#endif

#if defined(SDL_PLATFORM_IOS) // no file picker
#define START_HINT "Copy the game's zip or .daf file to this app's folder in Files."
#elif MOBILE
#define START_HINT "Tap to choose the game's zip or .daf file."
#else
#define START_HINT "Drop the game's zip or .daf file here,\nor click to choose it."
#endif

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *screen;
    canvas canvas;
    SDL_AudioStream *audio;
    SDL_Gamepad *gamepad;
    SDL_Haptic *haptic;
    wd_machine *game;
    wd_state state;
    char *pref;
    char message[400];
    char note[32];          // over the game
    uint64_t note_end;
    controls controls;
    menu menu;
    wd_view view;
    uint32_t keys;
    bool buttons, by_gamepad;
    bool pointer_on, pointing;
    SDL_FingerID pointer;   // while pointing
    SDL_FRect picture;
    SDL_FPoint mouse;
    bool mouse_moved;
    bool background, redraw;
    int speed;
    float volume;
    int audio_ms;
    uint32_t shown;
    uint64_t last;
    uint64_t next_look;
    uint64_t drawn;
    int held[CONTROL_COUNT];
} app;

// the dialog may answer on another thread
static Uint32 opened_event;

static char *pref_path(app *a, const char *dir, const char *name)
{
    char *path = NULL;
    SDL_asprintf(&path, "%s%s%s%s", a->pref ? a->pref : "", dir ? dir : "", dir ? "/" : "", name);
    return path;
}

static uint8_t *load_save(void *user, const char *name, size_t *size)
{
    app *a = user;
    char *path = pref_path(a, wd_carrier(a->game), name);
    size_t n = 0;
    void *loaded = path ? SDL_LoadFile(path, &n) : NULL;
    // the core uses free(), not SDL_free()
    uint8_t *copy = loaded ? malloc(n + 1) : NULL;
    if (copy) { SDL_memcpy(copy, loaded, n); *size = n; }
    SDL_free(loaded);
    SDL_free(path);
    return copy;
}

// swaps the files, so a save is never half written
static bool write_file(const char *path, const void *data, size_t size)
{
    char *temp = NULL;
    if (SDL_asprintf(&temp, "%s.new", path) < 0) return false;
    bool ok = SDL_SaveFile(temp, data, size) && SDL_RenamePath(temp, path);
    if (!ok) SDL_Log("cannot write %s: %s", path, SDL_GetError());
    SDL_free(temp);
    return ok;
}

static bool store_save(void *user, const char *name, const uint8_t *data, size_t size)
{
    app *a = user;
    char *dir = pref_path(a, NULL, wd_carrier(a->game)), *path = pref_path(a, wd_carrier(a->game), name);
    bool ok = dir && path && SDL_CreateDirectory(dir) && write_file(path, data, size);
    SDL_free(dir);
    SDL_free(path);
    return ok;
}

static void vibrate(void *user, int level, int ms)
{
    app *a = user;
    (void)level;
    if (ms <= 0) return;
    if (ms > 2000) ms = 2000;
    if (a->gamepad) SDL_RumbleGamepad(a->gamepad, 0x8000, 0x8000, (Uint32)ms);
    if (a->haptic) SDL_PlayHapticRumble(a->haptic, 0.7f, (Uint32)ms);
}

static void log_line(void *user, wd_log_level level, const char *text)
{
    (void)user;
    if (level == WD_LOG_ERROR) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", text);
    else if (level == WD_LOG_INFO) SDL_Log("%s", text);
}

static void close_game(app *a)
{
    wd_close(a->game);
    a->game = NULL;
    SDL_memset(a->held, 0, sizeof a->held);
    if (a->audio) SDL_ClearAudioStream(a->audio);
}

static bool start_game(app *a, const uint8_t *dump, size_t size, char *err, size_t err_size)
{
    SDL_Time now = 0;
    SDL_GetCurrentTime(&now);
    wd_config config = {.sample_rate = RATE, .handset_speed = a->speed, .clock_ms = now / 1000000};
    wd_host host = {a, log_line, load_save, store_save, vibrate};
    wd_machine *game = wd_open(dump, size, &config, &host, err, err_size);
    if (!game) return false;
    close_game(a);
    a->game = game;
    a->state = WD_RUNNING;
    a->shown = ~0u;
    a->last = SDL_GetTicksNS();
    a->message[0] = 0;
    a->menu.open = false;
#ifdef SDL_PLATFORM_LINUX // elsewhere it's part of the app
    size_t icon_size;
    const uint8_t *icon = wd_icon(game, &icon_size);
    SDL_Surface *s = icon ? SDL_LoadBMP_IO(SDL_IOFromConstMem(icon, icon_size), true) : NULL;
    SDL_Surface *big = s ? SDL_ScaleSurface(s, s->w * 12, s->h * 12, SDL_SCALEMODE_NEAREST) : NULL;
    if (big) SDL_SetWindowIcon(a->window, big);
    SDL_DestroySurface(big);
    SDL_DestroySurface(s);
#endif
    return true;
}

static bool open_dump(app *a, const char *path, bool keep, bool complain)
{
    size_t size = 0;
    char err[200] = "The file could not be read.";
    uint8_t *data = SDL_LoadFile(path, &size);
    bool ok = data && start_game(a, data, size, err, sizeof err);
    if (ok && keep) {
        char *copy = pref_path(a, NULL, "game");
        if (copy) write_file(copy, data, size);
        SDL_free(copy);
    }
    if (!ok && complain) {
        if (a->game) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, NAME, err, a->window);
        else SDL_strlcpy(a->message, err, sizeof a->message);
    }
    SDL_free(data);
    a->redraw = true;
    return ok;
}

typedef struct { char **names; int count; } listing;

static SDL_EnumerationResult SDLCALL add_name(void *user, const char *folder, const char *name)
{
    listing *found = user;
    const char *dot = SDL_strrchr(name, '.');
    (void)folder;
    if (!dot || (SDL_strcasecmp(dot, ".zip") && SDL_strcasecmp(dot, ".daf"))) return SDL_ENUM_CONTINUE;
    char **names = SDL_realloc(found->names, (size_t)(found->count + 1) * sizeof *names);
    if (!names) return SDL_ENUM_FAILURE;
    found->names = names;
    if ((names[found->count] = SDL_strdup(name))) found->count++;
    return SDL_ENUM_CONTINUE;
}

// the game after the current one, so repeated tries go through them all
static bool search_folder(app *a, const char *folder)
{
    listing games = {0};
    int start = 0;
    bool found = false;
    size_t size = 0, kept_size = 0;
    char *copy = pref_path(a, NULL, "game");
    void *kept = copy ? SDL_LoadFile(copy, &kept_size) : NULL;
    if (folder) SDL_EnumerateDirectory(folder, add_name, &games);
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (int i = 0; i < games.count && !found; i++) {
            char *path = NULL;
            const char *name = games.names[pass ? (start + i) % games.count : i];
            SDL_PathInfo info;
            if (SDL_asprintf(&path, "%s/%s", folder, name) < 0) continue;
            if (SDL_GetPathInfo(path, &info) && info.size < 32 << 20) {
                if (pass) {
                    found = open_dump(a, path, true, false);
                } else if (kept && info.size == kept_size) {
                    void *data = SDL_LoadFile(path, &size);
                    if (data && size == kept_size && !SDL_memcmp(data, kept, size)) start = i + 1;
                    SDL_free(data);
                }
            }
            SDL_free(path);
        }
    }
    SDL_free(kept);
    SDL_free(copy);
    for (int i = 0; i < games.count; i++) SDL_free(games.names[i]);
    SDL_free(games.names);
    return found;
}

static bool find_game(app *a)
{
    char *copy = pref_path(a, NULL, "game");
    bool ok = copy && SDL_GetPathInfo(copy, NULL) && open_dump(a, copy, false, false);
    SDL_free(copy);
    if (ok) return true;
#if MOBILE
    return search_folder(a, SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS));
#else
    return search_folder(a, SDL_GetBasePath());
#endif
}

static void SDLCALL dialog_done(void *user, const char *const *files, int filter)
{
    (void)user; (void)filter;
    if (!files || !files[0]) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = opened_event;
    e.user.data1 = SDL_strdup(files[0]);
    SDL_PushEvent(&e);
}

static void ask_for_game(app *a)
{
#if defined(SDL_PLATFORM_IOS)
    search_folder(a, SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS));
#elif MOBILE // Android has no type for .daf
    SDL_ShowOpenFileDialog(dialog_done, NULL, a->window, NULL, 0, NULL, false);
#else
    static const SDL_DialogFileFilter filters[] = {{"White Day 2009 (.zip, .daf)", "zip;daf"}};
    SDL_ShowOpenFileDialog(dialog_done, NULL, a->window, filters, 1, NULL, false);
#endif
}

static void load_settings(app *a)
{
    char *path = pref_path(a, NULL, "settings.txt");
    char *text = path ? SDL_LoadFile(path, NULL) : NULL;
    int speed, pointing, found = text ? SDL_sscanf(text, "speed %d pointing %d", &speed, &pointing) : 0;
    if (found > 0 && a->speed < 0 && speed >= 25 && speed <= 1000) a->speed = speed;
    if (found > 1) a->pointer_on = pointing;
    if (a->speed < 0) a->speed = 100;
    SDL_free(text);
    SDL_free(path);
}

static void save_settings(app *a)
{
    char text[64], *path = pref_path(a, NULL, "settings.txt");
    int length = SDL_snprintf(text, sizeof text, "speed %d\npointing %d\n", a->speed, a->pointer_on);
    if (path) write_file(path, text, (size_t)length);
    SDL_free(path);
}

static bool full_screen(app *a) { return SDL_GetWindowFlags(a->window) & SDL_WINDOW_FULLSCREEN; }

static void toggle_full_screen(app *a)
{
    SDL_SetWindowFullscreen(a->window, !full_screen(a));
    SDL_SyncWindow(a->window);
}

static void write_menu(app *a)
{
    char (*text)[32] = a->menu.text;
    SDL_zeroa(a->menu.text);
    int whole = a->speed / 100, part = a->speed % 100;
    if (!a->speed) SDL_strlcpy(text[MENU_SPEED], "Speed: no limit", 32);
    else if (!part) SDL_snprintf(text[MENU_SPEED], 32, "Speed: %dx", whole);
    else SDL_snprintf(text[MENU_SPEED], 32, part % 10 ? "Speed: %d.%02dx" : "Speed: %d.%dx", whole, part % 10 ? part : part / 10);
    SDL_snprintf(text[MENU_POINTING], 32, MOBILE ? "Touch input: %s" : "Mouse input: %s", a->pointer_on ? "on" : "off");
    if (MOBILE) SDL_snprintf(text[MENU_BUTTONS], 32, "Buttons: %s", a->buttons ? "on" : "off");
    else {
        SDL_snprintf(text[MENU_FULLSCREEN], 32, "Full screen: %s", full_screen(a) ? "on" : "off");
        SDL_strlcpy(text[MENU_CONTROLS], "Controls", 32);
    }
    SDL_strlcpy(text[MENU_SAVE], "Save state", 32);
    SDL_strlcpy(text[MENU_LOAD], "Load state", 32);
    SDL_strlcpy(text[MENU_OPEN], "Open another file", 32);
    SDL_strlcpy(text[MENU_CLOSE], "Back to the game", 32);
    a->redraw = true;
}

static void next_speed(app *a, int by)
{
    static const int steps[] = {100, 150, 200, 300};
    const int count = SDL_arraysize(steps);
    int now = 0;
    for (int i = 0; i < count; i++) if (steps[i] <= a->speed) now = i;
    a->speed = steps[(now + by + count) % count];
    if (a->game) wd_set_speed(a->game, a->speed);
    save_settings(a);
}

static void hold(app *a, int key, bool down)
{
    if (key < 0 || key >= WD_KEY_COUNT || (!down && a->held[key] == 0)) return;
    a->held[key] += down ? 1 : -1;
    if (a->game && a->held[key] == (down ? 1 : 0)) wd_press(a->game, (wd_key)key, down);
    a->redraw = true;
}

static void release_all(app *a)
{
    controls_release(&a->controls);
    a->pointing = false;
    if (a->game) wd_point_away(a->game);
    for (int k = 0; k < WD_KEY_COUNT; k++) {
        if (a->held[k] && a->game) wd_press(a->game, (wd_key)k, false);
        a->held[k] = 0;
    }
    a->redraw = true;
}

static void open_menu(app *a, bool open)
{
    if (open && (!a->game || a->state != WD_RUNNING)) return;
    release_all(a);
    a->menu.open = open;
    a->menu.page = PAGE_MAIN;
    a->menu.chosen = MENU_CLOSE;
    write_menu(a);
}

static void show_buttons(app *a, bool on)
{
    release_all(a);
    a->buttons = on;
}

static void slot_name(char name[8], int slot) { SDL_snprintf(name, 8, "state%d", slot + 1); }

static void read_slots(app *a)
{
    static const char months[][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    uint8_t *start = SDL_malloc(WD_STATE_START);
    for (int i = 0; start && i < SLOTS; i++) {
        menu_slot *s = &a->menu.slot[i];
        char name[8];
        slot_name(name, i);
        char *path = pref_path(a, wd_carrier(a->game), name);
        SDL_DestroyTexture(s->picture);
        SDL_zerop(s);
        SDL_PathInfo info;
        SDL_DateTime t;
        SDL_IOStream *f = path ? SDL_IOFromFile(path, "rb") : NULL;
        if (f && SDL_GetPathInfo(path, &info) && SDL_TimeToDateTime(info.modify_time, &t, true)) {
            const uint8_t *px = wd_state_picture(a->game, start, SDL_ReadIO(f, start, WD_STATE_START));
            if (px) s->picture = SDL_CreateTexture(a->renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STATIC, WD_WIDTH, WD_HEIGHT);
            if (s->picture) SDL_UpdateTexture(s->picture, NULL, px, WD_WIDTH * 2);
            if (s->picture) SDL_snprintf(s->text, sizeof s->text, "%d %s %d, %02d:%02d", t.day, months[t.month - 1], t.year, t.hour, t.minute);
            else SDL_strlcpy(s->text, "Another version", sizeof s->text);
            s->time = info.modify_time;
        }
        if (f) SDL_CloseIO(f);
        SDL_free(path);
    }
    SDL_free(start);
}

static void choose_slot(app *a, int slot)
{
    menu *m = &a->menu;
    bool saving = m->page == PAGE_SAVE, ok;
    size_t size = 0;
    char name[8];
    a->redraw = true;
    if (saving && *m->slot[slot].text && m->replace != slot) { m->replace = slot; return; }
    slot_name(name, slot);
    uint8_t *state = saving ? wd_save_state(a->game, &size) : load_save(a, name, &size);
    ok = state && (saving ? store_save(a, name, state, size) : wd_load_state(a->game, state, size));
    free(state);
    if (ok) {
        open_menu(a, false);
        SDL_snprintf(a->note, sizeof a->note, saving ? "Saved in slot %d" : "Loaded slot %d", slot + 1);
        a->note_end = SDL_GetTicksNS() + 1500000000;
    } else {
        m->replace = -1;
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, NAME, saving ? "The state could not be saved." : "This state is damaged.", a->window);
    }
}

static void choose(app *a, int item, int by)
{
    if (a->menu.page == PAGE_SAVE || a->menu.page == PAGE_LOAD) {
        if (item < SLOTS) { choose_slot(a, item); return; }
        a->menu.chosen = a->menu.page == PAGE_SAVE ? MENU_SAVE : MENU_LOAD;
        a->menu.page = PAGE_MAIN;
        a->redraw = true;
        return;
    }
    switch (item) {
    case MENU_SAVE: case MENU_LOAD:
        read_slots(a);
        menu_open_slots(&a->menu, item == MENU_SAVE ? PAGE_SAVE : PAGE_LOAD);
        break;
    case MENU_SPEED: next_speed(a, by); break;
    case MENU_POINTING:
        a->pointer_on = !a->pointer_on;
        save_settings(a);
        break;
    case MENU_BUTTONS: show_buttons(a, !a->buttons); break;
    case MENU_FULLSCREEN: toggle_full_screen(a); break;
    case MENU_CONTROLS: a->menu.page = a->menu.page == PAGE_MAIN ? PAGE_CONTROLS : PAGE_MAIN; break;
    case MENU_OPEN: ask_for_game(a); break;
    case MENU_CLOSE: open_menu(a, false); return;
    default: return;
    }
    write_menu(a);
}

static void menu_key(app *a, int key)
{
    int back = a->menu.page == PAGE_MAIN ? MENU_CLOSE : a->menu.page == PAGE_CONTROLS ? MENU_CONTROLS : SLOTS;
    bool setting = a->menu.page == PAGE_MAIN && a->menu.chosen >= MENU_SPEED && a->menu.chosen < MENU_CONTROLS;
    if (a->menu.page == PAGE_CONTROLS && key != WD_KEY_OK && key != WD_KEY_CLEAR) return;
    switch (key) {
    case WD_KEY_UP: menu_move(&a->menu, -1); break;
    case WD_KEY_DOWN: menu_move(&a->menu, 1); break;
    case WD_KEY_LEFT: if (setting) choose(a, a->menu.chosen, -1); break;
    case WD_KEY_RIGHT: if (setting) choose(a, a->menu.chosen, 1); break;
    case WD_KEY_OK: choose(a, a->menu.chosen, 1); break;
    case WD_KEY_CLEAR: choose(a, back, 1); break;
    default: break;
    }
    a->redraw = true;
}

static void menu_button(app *a)
{
    if (a->menu.open && a->menu.page != PAGE_MAIN) menu_key(a, WD_KEY_CLEAR);
    else open_menu(a, !a->menu.open);
}

static void press(app *a, int key, bool down)
{
    if (a->menu.open) { if (down) menu_key(a, key); }
    else hold(a, key, down);
}

static int key_for(SDL_Keycode k)
{
    if (k >= SDLK_0 && k <= SDLK_9) return WD_KEY_0 + (int)(k - SDLK_0);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) return WD_KEY_1 + (int)(k - SDLK_KP_1);
    switch (k) {
    case SDLK_UP: return WD_KEY_UP;
    case SDLK_DOWN: return WD_KEY_DOWN;
    case SDLK_LEFT: return WD_KEY_LEFT;
    case SDLK_RIGHT: return WD_KEY_RIGHT;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: return WD_KEY_OK;
    case SDLK_BACKSPACE: case SDLK_AC_BACK: return WD_KEY_CLEAR;
    case SDLK_T: case SDLK_KP_0: return WD_KEY_0;
    case SDLK_Q: return WD_KEY_1;
    case SDLK_E: return WD_KEY_3;
    case SDLK_D: return WD_KEY_7;
    case SDLK_P: return WD_KEY_9;
    case SDLK_I: case SDLK_MINUS: case SDLK_KP_MULTIPLY: case SDLK_ASTERISK: return WD_KEY_STAR;
    case SDLK_M: case SDLK_EQUALS: case SDLK_KP_DIVIDE: case SDLK_HASH: return WD_KEY_POUND;
    case SDLK_F5: case SDLK_CALL: return WD_KEY_SEND;
    default: return -1;
    }
}

static int button_for(Uint8 b)
{
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return WD_KEY_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return WD_KEY_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return WD_KEY_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return WD_KEY_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH: return WD_KEY_OK;
    case SDL_GAMEPAD_BUTTON_EAST: return WD_KEY_CLEAR;
    case SDL_GAMEPAD_BUTTON_WEST: return WD_KEY_0;
    case SDL_GAMEPAD_BUTTON_NORTH: return WD_KEY_STAR;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return WD_KEY_1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return WD_KEY_3;
    case SDL_GAMEPAD_BUTTON_BACK: return WD_KEY_POUND;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return WD_KEY_SEND;
    case SDL_GAMEPAD_BUTTON_START: return CONTROL_MORE;
    default: return -1;
    }
}

// gamepads have no digits
static bool buttons_shown(const app *a)
{
    return a->buttons || (a->by_gamepad && a->view == WD_VIEW_NUMBERS);
}

static void point(app *a, SDL_FPoint p, bool down)
{
    SDL_FRect at = a->picture;
    wd_point(a->game, (int)SDL_floorf((p.x - at.x) * WD_WIDTH / at.w), (int)SDL_floorf((p.y - at.y) * WD_HEIGHT / at.h), down);
}

// false if it isn't on the game's picture
static bool on_picture(app *a, const SDL_TouchFingerEvent *t, SDL_FPoint p)
{
    bool is_new = t->type == SDL_EVENT_FINGER_DOWN, up = t->type == SDL_EVENT_FINGER_UP;
    if (is_new && a->pointer_on && !a->pointing && SDL_PointInRectFloat(&p, &a->picture)) {
        a->pointing = true;
        a->pointer = t->fingerID;
    } else if (is_new || !a->pointing || a->pointer != t->fingerID) return false;
    if (t->type != SDL_EVENT_FINGER_CANCELED) point(a, p, !up);
    if (is_new || t->type == SDL_EVENT_FINGER_MOTION) return true;
    a->pointing = false;
    if (!up || t->touchID != SDL_MOUSE_TOUCHID) wd_point_away(a->game);
    return true;
}

static void on_touch(app *a, const SDL_TouchFingerEvent *t)
{
    int w, h, up = -1, down = -1;
    bool is_new = t->type == SDL_EVENT_FINGER_DOWN, mouse = t->touchID == SDL_MOUSE_TOUCHID;
    SDL_GetRenderOutputSize(a->renderer, &w, &h);
    SDL_FPoint p = {t->x * (float)w, t->y * (float)h};
    if (!a->game || a->state != WD_RUNNING) {
        if (is_new && !(a->state == WD_CRASHED && find_game(a))) ask_for_game(a);
        return;
    }
    if (a->menu.open) {
        int item = is_new ? menu_at(&a->menu, p.x, p.y) : -1;
        if (item >= 0) choose(a, a->menu.chosen = item, 1);
        return;
    }
    if (on_picture(a, t, p)) return;
    if (!buttons_shown(a)) {
        if (MOBILE && is_new && !mouse) show_buttons(a, true);
        return;
    }
    if (is_new || t->type == SDL_EVENT_FINGER_MOTION)
        controls_touch(&a->controls, t->fingerID, p.x, p.y, is_new, &up, &down);
    else
        controls_lift(&a->controls, t->fingerID, &up);
    hold(a, up, false);
    if (down == CONTROL_MORE) open_menu(a, true);
    else hold(a, down, true);
}

// SDL_HINT_MOUSE_TOUCH_EVENTS loses the finger on X11. type is 0 with no button down
static void on_mouse(app *a, Uint32 type, SDL_MouseID which, float x, float y)
{
    int w, h;
    if (which == SDL_TOUCH_MOUSEID || !SDL_GetWindowSize(a->window, &w, &h) || w <= 0 || h <= 0) return;
    SDL_TouchFingerEvent t = {.touchID = SDL_MOUSE_TOUCHID, .fingerID = 1, .x = x / (float)w, .y = y / (float)h};
    SDL_GetRenderOutputSize(a->renderer, &w, &h);
    a->mouse = (SDL_FPoint){t.x * (float)w, t.y * (float)h};
    if (type) {
        t.type = type;
        on_touch(a, &t);
    } else {
        a->mouse_moved = true;
    }
}

// waits while the settings are open
static void follow_mouse(app *a)
{
    if (!a->mouse_moved || a->pointing || !a->pointer_on || a->menu.open || a->picture.w <= 0) return;
    a->mouse_moved = false;
    point(a, a->mouse, false);
}

// one pointer is enough
static void update_cursor(app *a)
{
    bool show = MOBILE || !a->pointer_on || !a->game || a->state != WD_RUNNING || a->menu.open || !wd_has_hand(a->game) ||
                !SDL_PointInRectFloat(&a->mouse, &a->picture);
    if (show == SDL_CursorVisible()) return;
    if (show) SDL_ShowCursor();
    else SDL_HideCursor();
}

static bool make_textures(app *a)
{
    SDL_DestroyTexture(a->screen);
    a->screen = SDL_CreateTexture(a->renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, WD_WIDTH, WD_HEIGHT);
    a->shown = ~0u;
    a->redraw = true;
    if (!a->screen || !canvas_open(&a->canvas, a->renderer)) return false;
#if SDL_VERSION_ATLEAST(3, 4, 0)
    if (SDL_SetTextureScaleMode(a->screen, SDL_SCALEMODE_PIXELART)) return true;
#endif
    return SDL_SetTextureScaleMode(a->screen, SDL_SCALEMODE_NEAREST);
}

SDL_AppResult SDL_AppEvent(void *state, SDL_Event *e)
{
    app *a = state;
    if (e->type == opened_event) {
        open_dump(a, e->user.data1, true, true);
        SDL_free(e->user.data1);
        return SDL_APP_CONTINUE;
    }
    switch (e->type) {
    case SDL_EVENT_QUIT: return SDL_APP_SUCCESS;
    case SDL_EVENT_DROP_FILE: open_dump(a, e->drop.data, true, true); break;
    case SDL_EVENT_KEY_DOWN:
        if (e->key.repeat) break;
        a->by_gamepad = false;
        if (e->key.key == SDLK_F11 || (e->key.key == SDLK_RETURN && e->key.mod & SDL_KMOD_ALT)) {
            toggle_full_screen(a);
            write_menu(a);
            break;
        }
        if (e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_CTRL | SDL_KMOD_GUI)) break;
        if (e->key.key == SDLK_ESCAPE || e->key.key == SDLK_MENU) { menu_button(a); break; }
        if (e->key.key == SDLK_F2) { ask_for_game(a); break; }
        if (!a->game && key_for(e->key.key) == WD_KEY_OK) { ask_for_game(a); break; }
        press(a, key_for(e->key.key), true);
        break;
    case SDL_EVENT_KEY_UP: press(a, key_for(e->key.key), false); break;
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!a->gamepad) a->gamepad = SDL_OpenGamepad(e->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (a->gamepad && SDL_GetGamepadID(a->gamepad) == e->gdevice.which) {
            SDL_CloseGamepad(a->gamepad);
            a->gamepad = NULL;
            release_all(a);
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        on_mouse(a, e->motion.state & SDL_BUTTON_LMASK ? SDL_EVENT_FINGER_MOTION : 0, e->motion.which, e->motion.x, e->motion.y);
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        a->mouse_moved = false;
        if (a->game && !a->pointing) wd_point_away(a->game);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button == SDL_BUTTON_LEFT)
            on_mouse(a, e->button.down ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_FINGER_UP, e->button.which, e->button.x, e->button.y);
        else if (e->button.button == SDL_BUTTON_RIGHT && a->pointer_on) press(a, WD_KEY_CLEAR, e->button.down);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
        a->by_gamepad = true;
        if (MOBILE && a->buttons && !a->menu.open && a->game) show_buttons(a, false);
        if (button_for(e->gbutton.button) != CONTROL_MORE) press(a, button_for(e->gbutton.button), e->gbutton.down);
        else if (e->gbutton.down) menu_button(a);
        break;
    case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED:
        on_touch(a, &e->tfinger);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: release_all(a); break;
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        release_all(a);
        a->background = true;
        if (a->audio) SDL_PauseAudioStreamDevice(a->audio);
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        a->background = false;
        a->last = SDL_GetTicksNS();
        if (a->audio) SDL_ResumeAudioStreamDevice(a->audio);
        a->redraw = true;
        break;
    case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_RENDER_TARGETS_RESET:
        a->redraw = true;
        break;
    case SDL_EVENT_RENDER_DEVICE_RESET:
        make_textures(a);
        if (a->menu.open) read_slots(a);
        break;
    default: break;
    }
    return SDL_APP_CONTINUE;
}

static void poll_axes(app *a)
{
    static const struct { SDL_GamepadAxis axis; int sign, key; } ways[] = {
        {SDL_GAMEPAD_AXIS_LEFTX, -1, WD_KEY_LEFT}, {SDL_GAMEPAD_AXIS_LEFTX, 1, WD_KEY_RIGHT},
        {SDL_GAMEPAD_AXIS_LEFTY, -1, WD_KEY_UP}, {SDL_GAMEPAD_AXIS_LEFTY, 1, WD_KEY_DOWN},
        {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1, WD_KEY_7}, {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1, WD_KEY_9},
    };
    static bool pushed[SDL_arraysize(ways)];
    for (size_t i = 0; i < SDL_arraysize(ways); i++) {
        bool now = a->gamepad && SDL_GetGamepadAxis(a->gamepad, ways[i].axis) * ways[i].sign > 16000;
        if (now == pushed[i]) continue;
        pushed[i] = now;
        a->by_gamepad = true;
        press(a, ways[i].key, now);
    }
}

// fades on pause to avoid a click
static void feed_audio(app *a, bool playing)
{
    int16_t pcm[512 * 2];
    const float to = playing ? 1 : 0;
    if (!a->audio || (!playing && a->volume == 0)) return;
    int ready = SDL_GetAudioStreamQueued(a->audio);
    if (!ready && a->volume == 1 && a->audio_ms < AUDIO_MOST_MS) {
        a->audio_ms += 20;
        SDL_Log("sound ran out, keeping %d ms from now on", a->audio_ms);
    }
    while (ready < RATE * a->audio_ms / 1000 * 4) {
        wd_audio(a->game, pcm, 512);
        for (int i = 0; a->volume != to && i < 1024; i++)
            pcm[i] = (int16_t)((float)pcm[i] * (a->volume + (to - a->volume) * (float)(i / 2) / 512));
        a->volume = to;
        if (!SDL_PutAudioStreamData(a->audio, pcm, sizeof pcm) || !playing) break;
        ready += (int)sizeof pcm;
    }
}

static void draw(app *a)
{
    const SDL_Color ink = {230, 230, 230, 255}, bad = {255, 150, 130, 255};
    SDL_Renderer *r = a->renderer;
    int w, h;
    SDL_Rect safe;
    float dp = SDL_GetWindowDisplayScale(a->window);
    if (dp <= 0) dp = 1;
    SDL_GetRenderOutputSize(r, &w, &h);
    if (!SDL_GetRenderSafeArea(r, &safe)) safe = (SDL_Rect){0, 0, w, h};
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderClear(r);

    SDL_FRect area = {(float)safe.x, (float)safe.y, (float)safe.w, (float)safe.h}, screen = area;
    bool buttons = a->game && buttons_shown(a);
    if (buttons) controls_layout(&a->controls, area, dp, a->view, &screen);
    if (!MOBILE) a->controls.button[CONTROL_MORE].w = 0;
    float scale = SDL_min(screen.w / WD_WIDTH, screen.h / WD_HEIGHT);
    SDL_FRect to = {0, 0, SDL_floorf(WD_WIDTH * scale), SDL_floorf(WD_HEIGHT * scale)};
    to.x = SDL_floorf(screen.x + (screen.w - to.w) / 2);
    to.y = SDL_floorf(screen.y + (screen.h - to.h) / 2);
    a->picture = to;
    float text = SDL_max(1.0f, SDL_floorf(SDL_min(2 * dp, area.w / (KEYS_WIDE + 8))));

    if (!a->game) {
        float cx = area.x + area.w / 2, y = area.y + area.h * (MOBILE ? 0.3f : 0.06f), width = area.w * 0.9f;
        draw_text(&a->canvas, NAME, cx, y, text + 1, ink);
        y = draw_paragraph(&a->canvas, START_HINT, cx, y + 32 * text, text, width, ink);
        y = draw_paragraph(&a->canvas, a->message, cx, y + 12 * text, text, width, bad);
        y += 12 * text;
        if (!MOBILE && y + KEYS_HIGH * text < area.y + area.h) menu_draw_keys(&a->canvas, cx, y, text);
    } else {
        uint32_t serial;
        const uint16_t *px = wd_screen(a->game, &serial);
        if (serial != a->shown) {
            SDL_UpdateTexture(a->screen, NULL, px, WD_WIDTH * 2);
            a->shown = serial;
        }
        Uint8 light = a->state == WD_CRASHED ? 70 : 255;
        SDL_SetTextureColorMod(a->screen, light, light, light);
        SDL_RenderTexture(r, a->screen, NULL, &to);
        if (buttons) controls_draw(&a->controls, &a->canvas, a->view, a->keys, a->held);
        if (a->state == WD_CRASHED) {
            float cx = to.x + to.w / 2, y = draw_paragraph(&a->canvas, wd_error(a->game), cx, to.y + to.h * 0.4f, text, to.w * 0.9f, ink);
            draw_paragraph(&a->canvas, MOBILE ? "Tap to start again." : "Click to start again.", cx, y + 12 * text, text, to.w * 0.9f, ink);
        }
        if (a->menu.open) menu_draw(&a->menu, &a->canvas, area, dp);
        else if (SDL_GetTicksNS() < a->note_end) {
            float wide = (text_width(&a->canvas, a->note) + 20) * text, high = 21 * text;
            SDL_FRect box = {SDL_floorf(to.x + (to.w - wide) / 2), to.y + 8 * text, wide, high};
            draw_round(&a->canvas, box, 6 * text, (SDL_Color){38, 44, 50, 235});
            draw_text(&a->canvas, a->note, to.x + to.w / 2, box.y + 6 * text, text, ink);
        }
    }
    SDL_RenderPresent(r);
}

SDL_AppResult SDL_AppIterate(void *state)
{
    app *a = state;
    if (a->background) { SDL_Delay(50); return SDL_APP_CONTINUE; }
    uint64_t now = SDL_GetTicksNS(), passed = now - a->last;
    a->last = now;
    if (a->game && a->state == WD_RUNNING) {
        poll_axes(a);
        follow_mouse(a);
        // don't rush after a stall
        if (!a->menu.open) a->state = wd_run(a->game, SDL_min(passed, 100000000));
        uint32_t serial, keys;
        wd_screen(a->game, &serial);
        wd_view view = wd_current_view(a->game, &keys);
        a->redraw |= serial != a->shown || a->state != WD_RUNNING || view != a->view || keys != a->keys;
        a->view = view;
        a->keys = keys;
        feed_audio(a, !a->menu.open && a->state == WD_RUNNING);
        if (a->state == WD_EXITED) {
            if (!MOBILE || !find_game(a)) return SDL_APP_SUCCESS;
        }
    } else if (!a->game && MOBILE && now > a->next_look) {
        a->next_look = now + 2000000000;
        find_game(a);
    }
    update_cursor(a);
    // a turned phone shows the old frame until it gets another
    if (a->redraw || now - a->drawn > 100000000) {
        a->redraw = false;
        a->drawn = now;
        draw(a);
    } else {
        SDL_Delay(8);
    }
    return SDL_APP_CONTINUE;
}

static float window_scale(void)
{
    SDL_Rect r;
    if (!SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &r)) return 2;
    float s = SDL_floorf(SDL_min((float)r.w / WD_WIDTH, (float)r.h / WD_HEIGHT) * 0.85f);
    return SDL_clamp(s, 1, 6);
}

SDL_AppResult SDL_AppInit(void **state, int argc, char **argv)
{
    app *a = SDL_calloc(1, sizeof *a);
    if (!a) return SDL_APP_FAILURE;
    *state = a;
    a->speed = -1;
    a->buttons = MOBILE;
    a->audio_ms = AUDIO_MS;
    a->redraw = true;
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!SDL_strcmp(argv[i], "--speed") && i + 1 < argc) {
            int speed = SDL_atoi(argv[++i]);
            a->speed = SDL_max(0, speed);
        } else if (argv[i][0] != '-') file = argv[i];
        else {
            SDL_Log("usage: %s [--speed PERCENT] [game.zip or game.daf]", argv[0]);
            return SDL_strcmp(argv[i], "--help") ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
        }
    }
    SDL_SetAppMetadata(NAME, VERSION, "io.github.emuyia.wd2009player");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, NAME, SDL_GetError(), NULL);
        return SDL_APP_FAILURE;
    }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
#if MOBILE
    if (SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
        int count = 0;
        SDL_HapticID *ids = SDL_GetHaptics(&count);
        if (count) a->haptic = SDL_OpenHaptic(ids[0]);
        if (a->haptic) SDL_InitHapticRumble(a->haptic);
        SDL_free(ids);
    }
#endif
    opened_event = SDL_RegisterEvents(1);
    a->pref = SDL_GetPrefPath(NULL, "wd2009-player");
    load_settings(a);

    float s = window_scale();
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (MOBILE ? SDL_WINDOW_FULLSCREEN : 0);
    a->window = SDL_CreateWindow(NAME, (int)(WD_WIDTH * s), (int)(WD_HEIGHT * s), flags);
    a->renderer = a->window ? SDL_CreateRenderer(a->window, NULL) : NULL;
    if (!a->renderer || !make_textures(a)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, NAME, SDL_GetError(), a->window);
        return SDL_APP_FAILURE;
    }
    SDL_SetRenderVSync(a->renderer, 1);
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, RATE};
    a->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (a->audio) SDL_ResumeAudioStreamDevice(a->audio);
    else SDL_Log("no sound: %s", SDL_GetError());

    if (file) open_dump(a, file, true, true);
    else find_game(a);
    a->last = SDL_GetTicksNS();
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *state, SDL_AppResult result)
{
    app *a = state;
    (void)result;
    if (!a) return;
    wd_close(a->game);
    SDL_CloseHaptic(a->haptic);
    SDL_CloseGamepad(a->gamepad);
    SDL_DestroyAudioStream(a->audio);
    canvas_close(&a->canvas);
    SDL_DestroyTexture(a->screen);
    SDL_DestroyRenderer(a->renderer);
    SDL_DestroyWindow(a->window);
    SDL_free(a->pref);
    SDL_free(a);
}
