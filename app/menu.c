#include "menu.h"

static const SDL_Color ink = {226, 234, 231, 255}, soft = {165, 178, 174, 255};

static const char *const keys[][3] = {
    {"", "Keyboard", "Gamepad"},
    {"Move", "Arrows", "D-pad, stick"},
    {"Select", "Enter, Space", "A"},
    {"Back, game menu", "Backspace", "B"},
    {"Torch, turn round", "T", "X"},
    {"Previous, next item", "Q, E", "LB, RB"},
    {"Items, zoom on map", "I", "Y"},
    {"Map", "M", "Back"},
    {"Diary", "D", "LT"},
    {"Phone", "P", "RT"},
    {"Save with memo pad", "F5", "Right stick"},
    {"Settings", "Esc", "Start"},
    {"Open another file", "F2", ""},
    {"Full screen", "F11", ""},
};

void menu_draw_keys(canvas *c, float cx, float y, float scale)
{
    static const float column[] = {0, 98, 160};
    for (size_t i = 0; i < SDL_arraysize(keys); i++, y += LINE_HIGH * scale)
        for (int k = 0; k < 3; k++) {
            float x = column[k] - KEYS_WIDE / 2 + text_width(c, keys[i][k]) / 2;
            draw_text(c, keys[i][k], cx + x * scale, y, scale, i && k ? ink : soft);
        }
    draw_text(c, "Mouse input: click, drag, right click for back", cx, y + 8 * scale, scale, soft);
    draw_text(c, "The phone's keys: 0 to 9, * or -, # or =", cx, y + (8 + LINE_HIGH) * scale, scale, soft);
}

static const SDL_Color row_colour = {38, 44, 50, 255}, chosen_colour = {48, 92, 77, 255};

static void draw_row(menu *m, canvas *c, int i, const char *text, float cx, float y, float w, float scale)
{
    m->row[i] = (SDL_FRect){SDL_floorf(cx - w / 2), SDL_floorf(y), SDL_floorf(w), 32 * scale};
    draw_round(c, m->row[i], 6 * scale, i == m->chosen ? chosen_colour : row_colour);
    draw_text(c, text, cx, y + (32 - TEXT_HIGH) / 2.0f * scale, scale, ink);
}

#define PICTURE_WIDE 56
#define PICTURE_HIGH 42
#define SLOT_HIGH (PICTURE_HIGH + 4)
#define SLOTS_HIGH (20 + SLOTS * (SLOT_HIGH + 4) + 32)

static bool can_choose(const menu *m, int i)
{
    if (m->page == PAGE_MAIN) return *m->text[i];
    return i == SLOTS || (i < SLOTS && (m->page == PAGE_SAVE || m->slot[i].picture));
}

static void draw_left(canvas *c, const char *text, float x, float y, float scale, SDL_Color colour)
{
    draw_text(c, text, x + text_width(c, text) / 2 * scale, y, scale, colour);
}

static void draw_slot(menu *m, canvas *c, int i, float x, float y, float w, float scale)
{
    const SDL_FRect middle = {0, 70, 240, 180};
    const menu_slot *s = &m->slot[i];
    SDL_FRect row = {SDL_floorf(x), SDL_floorf(y), SDL_floorf(w), SLOT_HIGH * scale};
    SDL_FRect picture = {row.x + 2 * scale, row.y + 2 * scale, PICTURE_WIDE * scale, PICTURE_HIGH * scale};
    bool usable = can_choose(m, i);
    if (usable) m->row[i] = row;
    draw_round(c, row, 6 * scale, i == m->chosen ? chosen_colour : usable ? row_colour : (SDL_Color){23, 27, 31, 255});
    draw_round(c, picture, 5 * scale, (SDL_Color){16, 19, 22, 255});
    SDL_RenderTexture(c->renderer, s->picture, &middle, &picture);
    char name[16];
    SDL_snprintf(name, sizeof name, "Slot %d", i + 1);
    const char *text = m->replace == i ? "Press again to replace" : *s->text ? s->text : "Empty";
    x = picture.x + picture.w + 10 * scale;
    draw_left(c, name, x, row.y + 11 * scale, scale, soft);
    draw_left(c, text, x, row.y + (11 + LINE_HIGH + 2) * scale, scale, usable && *s->text ? ink : soft);
}

void menu_draw(menu *m, canvas *c, SDL_FRect area, float dp)
{
    float high = m->page == PAGE_CONTROLS ? KEYS_HIGH + 48 : m->page == PAGE_MAIN ? 0 : SLOTS_HIGH;
    float wide = m->page == PAGE_CONTROLS ? KEYS_WIDE : 200;
    for (int i = 0; m->page == PAGE_MAIN && i < MENU_COUNT; i++) high += *m->text[i] ? 36 : 0;
    float scale = SDL_floorf(SDL_min(2 * dp, SDL_min(area.w / (wide + 8), area.h / (high + 8))));
    scale = SDL_max(1.0f, scale);
    float w = SDL_min(area.w * 0.96f, 200 * scale), cx = area.x + area.w / 2, y = area.y + (area.h - high * scale) / 2;

    SDL_SetRenderDrawBlendMode(c->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(c->renderer, 0, 0, 0, 225);
    SDL_RenderFillRect(c->renderer, NULL);
    SDL_zeroa(m->row);
    if (m->page == PAGE_CONTROLS) {
        menu_draw_keys(c, cx, y, scale);
        draw_row(m, c, MENU_CONTROLS, "Back", cx, y + (KEYS_HIGH + 16) * scale, w, scale);
        return;
    }
    if (m->page != PAGE_MAIN) {
        draw_text(c, m->page == PAGE_SAVE ? "Save state" : "Load state", cx, y, scale, ink);
        y += 20 * scale;
        for (int i = 0; i < SLOTS; i++, y += (SLOT_HIGH + 4) * scale) draw_slot(m, c, i, cx - w / 2, y, w, scale);
        draw_row(m, c, SLOTS, "Back", cx, y, w, scale);
        return;
    }
    for (int i = 0; i < MENU_COUNT; i++) {
        if (!*m->text[i]) continue;
        draw_row(m, c, i, m->text[i], cx, y, w, scale);
        y += 36 * scale;
    }
}

int menu_at(const menu *m, float x, float y)
{
    SDL_FPoint p = {x, y};
    for (int i = 0; i < MENU_COUNT; i++)
        if (m->row[i].w > 0 && SDL_PointInRectFloat(&p, &m->row[i])) return i;
    return -1;
}

void menu_move(menu *m, int by)
{
    do m->chosen = (m->chosen + by + MENU_COUNT) % MENU_COUNT;
    while (!can_choose(m, m->chosen));
    m->replace = -1;
}

// chooses the first free slot, or the latest state
void menu_open_slots(menu *m, menu_page page)
{
    m->page = page;
    m->replace = -1;
    m->chosen = SLOTS;
    for (int i = 0; i < SLOTS; i++) {
        if (page == PAGE_SAVE && !*m->slot[i].text) { m->chosen = i; return; }
        if (can_choose(m, i) && (m->chosen == SLOTS || m->slot[i].time > m->slot[m->chosen].time)) m->chosen = i;
    }
}
