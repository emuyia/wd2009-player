#include "menu.h"

static int widest(const char *const *lines)
{
    int most = 1;
    for (; lines && *lines; lines++) most = SDL_max(most, (int)SDL_strlen(*lines));
    return most;
}

void menu_draw(menu *m, canvas *c, SDL_FRect area, float dp, const char *const *help)
{
    const SDL_Color row_colour = {38, 44, 50, 255}, chosen_colour = {48, 92, 77, 255}, ink = {226, 234, 231, 255},
                    soft = {165, 178, 174, 255};
    int rows = 0, lines = 0;
    for (int i = 0; i < MENU_COUNT; i++) rows += *m->text[i] != 0;
    while (help && help[lines]) lines++;

    const float rows_high = (float)rows * 4.5f, wide = (float)widest(help);
    float small = SDL_floorf(SDL_min(2 * dp, SDL_min(area.w / ((wide + 1) * 8), area.h / ((rows_high + (float)lines * 1.5f + 2) * 8))));
    if (small < 1) lines = 0;
    float help_high = lines ? ((float)lines * 1.5f + 1) * 8 * small : 0;
    float scale = SDL_floorf(SDL_min(2 * dp, SDL_min(area.w / (26 * 8), (area.h - help_high) / ((rows_high + 1) * 8))));
    scale = SDL_max(1.0f, scale);
    float letter = 8 * scale, w = SDL_min(area.w * 0.96f, 25 * letter), cx = area.x + area.w / 2;
    float y = area.y + (area.h - rows_high * letter - help_high) / 2;

    SDL_SetRenderDrawBlendMode(c->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(c->renderer, 0, 0, 0, 225);
    SDL_RenderFillRect(c->renderer, NULL);
    for (int i = 0; i < MENU_COUNT; i++) {
        m->row[i] = (SDL_FRect){0};
        if (!*m->text[i]) continue;
        m->row[i] = (SDL_FRect){SDL_floorf(cx - w / 2), SDL_floorf(y), SDL_floorf(w), SDL_floorf(letter * 4)};
        draw_round(c, m->row[i], letter * 0.8f, i == m->chosen ? chosen_colour : row_colour);
        draw_text(c, m->text[i], cx, y + letter * 1.5f, scale, ink);
        y += letter * 4.5f;
    }
    y += 8 * small;
    for (int i = 0; i < lines; i++, y += 12 * small)
        draw_text(c, help[i], cx + ((float)SDL_strlen(help[i]) - wide) * 4 * small, y, small, soft);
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
