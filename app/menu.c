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
    draw_text(c, "The phone's keys: 0 to 9, * or -, # or =", cx, y + 8 * scale, scale, soft);
}

static void draw_row(menu *m, canvas *c, int i, const char *text, float cx, float y, float w, float scale)
{
    const SDL_Color row_colour = {38, 44, 50, 255}, chosen_colour = {48, 92, 77, 255};
    m->row[i] = (SDL_FRect){SDL_floorf(cx - w / 2), SDL_floorf(y), SDL_floorf(w), 32 * scale};
    draw_round(c, m->row[i], 6 * scale, i == m->chosen ? chosen_colour : row_colour);
    draw_text(c, text, cx, y + (32 - TEXT_HIGH) / 2.0f * scale, scale, ink);
}

void menu_draw(menu *m, canvas *c, SDL_FRect area, float dp)
{
    float high = m->controls ? KEYS_HIGH + 48 : 0, wide = m->controls ? KEYS_WIDE : 200;
    for (int i = 0; !m->controls && i < MENU_COUNT; i++) high += *m->text[i] ? 36 : 0;
    float scale = SDL_floorf(SDL_min(2 * dp, SDL_min(area.w / (wide + 8), area.h / (high + 8))));
    scale = SDL_max(1.0f, scale);
    float w = SDL_min(area.w * 0.96f, 200 * scale), cx = area.x + area.w / 2, y = area.y + (area.h - high * scale) / 2;

    SDL_SetRenderDrawBlendMode(c->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(c->renderer, 0, 0, 0, 225);
    SDL_RenderFillRect(c->renderer, NULL);
    SDL_zeroa(m->row);
    if (m->controls) {
        menu_draw_keys(c, cx, y, scale);
        draw_row(m, c, MENU_CONTROLS, "Back", cx, y + (KEYS_HIGH + 16) * scale, w, scale);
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
    while (!*m->text[m->chosen]);
}
