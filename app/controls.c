#include "controls.h"

// two blocks of 3 x 4.25 units, one per thumb
#define BLOCK_W 3.0f
#define BLOCK_H 4.25f
#define MARGIN 0.2f

static const SDL_Color key_colour = {38, 44, 50, 255}, ok_colour = {38, 74, 62, 255}, held_colour = {70, 140, 112, 255},
                       ink = {216, 226, 222, 255};

static void place(controls *k, int key, SDL_FPoint block, float x, float y, float w, float h)
{
    float u = k->unit, gap = u * 0.05f;
    k->button[key] = (SDL_FRect){SDL_floorf(block.x + x * u + gap), SDL_floorf(block.y + y * u + gap),
                                 SDL_floorf(w * u - gap * 2), SDL_floorf(h * u - gap * 2)};
}

void controls_layout(controls *k, SDL_FRect area, float dp, wd_view view, SDL_FRect *screen)
{
    const float shape = (float)WD_WIDTH / WD_HEIGHT;
    SDL_FPoint left, right;
    SDL_zeroa(k->button);
    *screen = area;
    if (area.h > area.w) {
        const float height = BLOCK_H + MARGIN * 2;
        float largest = SDL_min(area.w / (BLOCK_W * 2 + MARGIN * 3), 64 * dp), smallest = SDL_min(largest, 46 * dp);
        k->unit = SDL_clamp((area.h - area.w / shape) / height, smallest, largest);
        screen->h = SDL_min(area.w / shape, area.h - k->unit * height);
        left.y = area.y + screen->h + (area.h - screen->h - k->unit * BLOCK_H) * 0.55f;
    } else {
        const float width = BLOCK_W + MARGIN * 2;
        float side = (area.w - area.h * shape) / 2, smallest = SDL_min(46 * dp, area.w / 12);
        k->unit = SDL_clamp(side / width, smallest, 64 * dp);
        k->unit = SDL_min(k->unit, area.h / (BLOCK_H + MARGIN * 2));
        side = SDL_max(side, k->unit * width);
        screen->x += side;
        screen->w -= side * 2;
        left.y = area.y + (area.h - k->unit * BLOCK_H) * 0.7f;
    }
    k->unit = SDL_floorf(k->unit); // whole pixels, or the joins show
    left.x = area.x + k->unit * MARGIN;
    right.x = area.x + area.w - k->unit * (BLOCK_W + MARGIN);
    right.y = left.y;

    k->pad = (SDL_FRect){SDL_floorf(left.x), SDL_floorf(left.y + 1.25f * k->unit), BLOCK_W * k->unit, BLOCK_W * k->unit};
    place(k, CONTROL_MORE, left, 0, 0, 1, 0.95f);
    if (view == WD_VIEW_NUMBERS) {
        static const int pad[4][3] = {{WD_KEY_1, WD_KEY_2, WD_KEY_3}, {WD_KEY_4, WD_KEY_5, WD_KEY_6},
                                      {WD_KEY_7, WD_KEY_8, WD_KEY_9}, {WD_KEY_CLEAR, WD_KEY_0, WD_KEY_OK}};
        for (int i = 0; i < 12; i++)
            place(k, pad[i / 3][i % 3], right, (float)(i % 3), (float)(i / 3) * BLOCK_H / 4, 1, BLOCK_H / 4);
        return;
    }
    place(k, WD_KEY_STAR, left, 1, 0, 1, 0.95f);
    place(k, WD_KEY_POUND, left, 2, 0, 1, 0.95f);
    place(k, WD_KEY_7, right, 0, 0, 1, 0.95f);
    place(k, WD_KEY_9, right, 1, 0, 1, 0.95f);
    place(k, WD_KEY_SEND, right, 2, 0, 1, 0.95f);
    place(k, WD_KEY_1, right, 0, 1.25f, 1, 0.95f);
    place(k, WD_KEY_0, right, 1, 1.25f, 1, 0.95f);
    place(k, WD_KEY_3, right, 2, 1.25f, 1, 0.95f);
    place(k, WD_KEY_CLEAR, right, 0, 2.75f, 1.15f, 1.15f);
    place(k, WD_KEY_OK, right, 1.2f, 2.42f, 1.8f, 1.8f);
}

static const char *label_of(int key, wd_view view, icon *picture, double *angle)
{
    static const char *const digits[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    *picture = ICON_NONE;
    *angle = 0;
    if (view == WD_VIEW_NUMBERS && key >= WD_KEY_0 && key <= WD_KEY_9) return digits[key - WD_KEY_0];
    switch (key) {
    case WD_KEY_OK: return "OK";
    case WD_KEY_CLEAR: *picture = ICON_BACK; return "Back";
    case WD_KEY_1: *picture = ICON_PREVIOUS; return "";
    case WD_KEY_3: *picture = ICON_PREVIOUS; *angle = 180; return "";
    case WD_KEY_7: *picture = ICON_DIARY; return "Diary";
    case WD_KEY_9: *picture = ICON_PHONE; return "Phone";
    case WD_KEY_POUND: *picture = ICON_MAP; return "Map";
    case WD_KEY_SEND: *picture = ICON_SAVE; return "Save";
    case WD_KEY_STAR:
        *picture = view == WD_VIEW_MAP ? ICON_ZOOM : ICON_ITEMS;
        return view == WD_VIEW_MAP ? "Zoom" : "Items";
    case WD_KEY_0:
        *picture = view == WD_VIEW_CORRIDOR ? ICON_TURN : view == WD_VIEW_GEMS ? ICON_PASS : ICON_TORCH;
        return view == WD_VIEW_CORRIDOR ? "Turn" : view == WD_VIEW_GEMS ? "Pass" : "Torch";
    default: *picture = ICON_MORE; return "More";
    }
}

static const char *hint_of(int key)
{
    switch (key) {
    case WD_KEY_0: return "0";
    case WD_KEY_1: return "1";
    case WD_KEY_3: return "3";
    case WD_KEY_7: return "7";
    case WD_KEY_9: return "9";
    case WD_KEY_STAR: return "*";
    case WD_KEY_POUND: return "#";
    default: return "";
    }
}

static SDL_Color faint(SDL_Color c, bool yes)
{
    if (yes) c.a = 80;
    return c;
}

static void draw_pad(const controls *k, canvas *c, uint32_t keys, const int *held)
{
    static const struct { int key; float x, y; double angle; } arm[] = {
        {WD_KEY_UP, 1, 0, 0}, {WD_KEY_RIGHT, 2, 1, 90}, {WD_KEY_DOWN, 1, 2, 180}, {WD_KEY_LEFT, 0, 1, 270},
    };
    const float u = k->unit, radius = u * 0.2f, scale = SDL_max(1.0f, SDL_floorf(u * 0.4f / ICON_SIZE));
    const SDL_FRect at = k->pad;
    // the bars overlap, so no transparency
    bool off = !(keys & 1u << WD_KEY_UP);
    SDL_Color body = key_colour;
    if (off) body = (SDL_Color){12, 14, 16, 255};
    draw_round(c, (SDL_FRect){at.x, at.y + u, u * 3, u}, radius, body);
    draw_round(c, (SDL_FRect){at.x + u, at.y, u, u * 3}, radius, body);
    for (int i = 0; i < 4; i++) {
        SDL_FRect r = {at.x + arm[i].x * u, at.y + arm[i].y * u, u, u};
        if (held[arm[i].key]) draw_round(c, r, radius, held_colour);
        draw_icon(c, ICON_ARROW, r.x + u / 2, r.y + u / 2, scale, arm[i].angle, faint(ink, !(keys & 1u << arm[i].key)));
    }
}

void controls_draw(const controls *k, canvas *c, wd_view view, uint32_t keys, const int *held)
{
    const float small = SDL_max(1.0f, SDL_floorf(k->unit * 0.88f / 32));
    const float tiny = SDL_max(1.0f, SDL_floorf(small * 0.75f));
    const SDL_Color soft = {130, 144, 140, 255};
    draw_pad(k, c, keys, held);
    for (int i = 0; i < CONTROL_COUNT; i++) {
        SDL_FRect b = k->button[i];
        if (b.w <= 0) continue;
        bool off = i < WD_KEY_COUNT && !(keys & 1u << i), down = i < WD_KEY_COUNT && held[i];
        bool circle = (i == WD_KEY_OK || i == WD_KEY_CLEAR) && view != WD_VIEW_NUMBERS;
        draw_round(c, b, circle ? b.h / 2 : k->unit * 0.2f,
                   down ? held_colour : faint(i == WD_KEY_OK ? ok_colour : key_colour, off));
        icon picture;
        double angle;
        const char *text = label_of(i, view, &picture, &angle);
        SDL_Color colour = faint(ink, off);
        float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        if (picture == ICON_NONE) {
            float scale = SDL_max(1.0f, SDL_floorf(SDL_min(b.h * 0.4f / TEXT_HIGH, b.w * 0.6f / text_width(c, text))));
            draw_text(c, text, cx, cy - TEXT_HIGH / 2.0f * scale, scale, colour);
            continue;
        }
        bool labelled = *text;
        float scale = SDL_max(1.0f, SDL_floorf(k->unit * (labelled ? 0.42f : 0.5f) / ICON_SIZE));
        float height = ICON_SIZE * scale + (labelled ? (2 + TEXT_HIGH) * small : 0), top = cy - height / 2;
        draw_icon(c, picture, cx, top + ICON_SIZE * scale / 2, scale, angle, colour);
        if (labelled) draw_text(c, text, cx, top + ICON_SIZE * scale + 2 * small, small, colour);
        draw_text(c, hint_of(i), b.x + b.w - 7 * tiny, b.y + 4 * tiny, tiny, faint(soft, off));
    }
}

static int arrow_at(const controls *k, float x, float y)
{
    float dx = x - (k->pad.x + k->pad.w / 2), dy = y - (k->pad.y + k->pad.h / 2);
    if (dx * dx + dy * dy < k->unit * k->unit * 0.08f) return -1;
    if (SDL_fabsf(dx) > SDL_fabsf(dy)) return dx < 0 ? WD_KEY_LEFT : WD_KEY_RIGHT;
    return dy < 0 ? WD_KEY_UP : WD_KEY_DOWN;
}

static bool within(SDL_FRect r, float margin, float x, float y)
{
    return r.w > 0 && x >= r.x - margin && y >= r.y - margin && x < r.x + r.w + margin && y < r.y + r.h + margin;
}

void controls_touch(controls *k, SDL_FingerID id, float x, float y, bool is_new, int *up, int *down)
{
    int slot = -1;
    for (int i = 0; i < FINGERS; i++) {
        if (k->finger[i].used && k->finger[i].id == id) { slot = i; break; }
        if (is_new && slot < 0 && !k->finger[i].used) slot = i;
    }
    if (slot < 0) return;
    int old = is_new ? -1 : k->finger[slot].key, key = -1;
    if (is_new) {
        k->finger[slot].used = true;
        k->finger[slot].id = id;
        k->finger[slot].key = -1;
        k->finger[slot].on_pad = within(k->pad, k->unit * 0.1f, x, y);
        for (int i = 0; !k->finger[slot].on_pad && i < CONTROL_COUNT; i++)
            if (within(k->button[i], k->unit * 0.05f, x, y)) key = i;
    }
    if (k->finger[slot].on_pad) key = arrow_at(k, x, y);
    if (key == old || key < 0) return;
    k->finger[slot].key = key;
    *up = old;
    *down = key;
}

void controls_lift(controls *k, SDL_FingerID id, int *up)
{
    for (int i = 0; i < FINGERS; i++)
        if (k->finger[i].used && k->finger[i].id == id) {
            k->finger[i].used = false;
            *up = k->finger[i].key;
        }
}

void controls_release(controls *k)
{
    for (int i = 0; i < FINGERS; i++) k->finger[i].used = false;
}
