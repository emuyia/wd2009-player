#include "draw.h"

#define DISC 128

static SDL_Texture *upload(SDL_Renderer *renderer, SDL_Surface *s, SDL_ScaleMode mode)
{
    SDL_Texture *t = s ? SDL_CreateTextureFromSurface(renderer, s) : NULL;
    if (t) SDL_SetTextureScaleMode(t, mode);
    SDL_DestroySurface(s);
    return t;
}

bool canvas_open(canvas *c, SDL_Renderer *renderer)
{
    canvas_close(c);
    c->renderer = renderer;
    SDL_Surface *disc = SDL_CreateSurface(DISC, DISC, SDL_PIXELFORMAT_RGBA32);
    for (int y = 0; disc && y < DISC; y++)
        for (int x = 0; x < DISC; x++) {
            float dx = (float)x + 0.5f - DISC / 2, dy = (float)y + 0.5f - DISC / 2;
            float cover = DISC / 2 - SDL_sqrtf(dx * dx + dy * dy);
            SDL_WriteSurfacePixel(disc, x, y, 255, 255, 255, (Uint8)(SDL_clamp(cover, 0, 1) * 255));
        }
    c->disc = upload(renderer, disc, SDL_SCALEMODE_LINEAR);
    SDL_Surface *icons = SDL_CreateSurface(ICON_COUNT * ICON_SIZE, ICON_SIZE, SDL_PIXELFORMAT_RGBA32);
    for (int i = 0; icons && i < ICON_COUNT; i++)
        for (int y = 0; y < ICON_SIZE; y++)
            for (int x = 0; x < ICON_SIZE; x++)
                SDL_WriteSurfacePixel(icons, i * ICON_SIZE + x, y, 255, 255, 255, icon_rows[i][y][x] == '#' ? 255 : 0);
    c->icons = upload(renderer, icons, SDL_SCALEMODE_NEAREST);
    return c->disc && c->icons;
}

void canvas_close(canvas *c)
{
    SDL_DestroyTexture(c->disc);
    SDL_DestroyTexture(c->icons);
    SDL_zerop(c);
}

static void tint(SDL_Texture *t, SDL_Color colour)
{
    SDL_SetTextureColorMod(t, colour.r, colour.g, colour.b);
    SDL_SetTextureAlphaMod(t, colour.a);
}

void draw_round(canvas *c, SDL_FRect at, float radius, SDL_Color colour)
{
    const float corner = DISC / 2 - 1;
    radius = SDL_floorf(SDL_min(radius, SDL_min(at.w, at.h) / 2));
    tint(c->disc, colour);
    SDL_RenderTexture9Grid(c->renderer, c->disc, NULL, corner, corner, corner, corner, radius / corner, &at);
}

void draw_icon(canvas *c, icon which, float cx, float cy, float scale, double angle, SDL_Color colour)
{
    float size = ICON_SIZE * scale;
    SDL_FRect from = {(float)which * ICON_SIZE, 0, ICON_SIZE, ICON_SIZE};
    SDL_FRect to = {SDL_floorf(cx - size / 2), SDL_floorf(cy - size / 2), size, size};
    tint(c->icons, colour);
    SDL_RenderTextureRotated(c->renderer, c->icons, &from, &to, angle, NULL, SDL_FLIP_NONE);
}

static void draw_line(canvas *c, const char *text, int length, float cx, float y, float scale, SDL_Color colour)
{
    float x = SDL_floorf(cx - (float)length * 4 * scale);
    SDL_SetRenderDrawColor(c->renderer, colour.r, colour.g, colour.b, colour.a);
    SDL_SetRenderScale(c->renderer, scale, scale);
    SDL_RenderDebugTextFormat(c->renderer, x / scale, SDL_floorf(y) / scale, "%.*s", length, text);
    SDL_SetRenderScale(c->renderer, 1, 1);
}

void draw_text(canvas *c, const char *text, float cx, float y, float scale, SDL_Color colour)
{
    draw_line(c, text, (int)SDL_strlen(text), cx, y, scale, colour);
}

float draw_paragraph(canvas *c, const char *text, float cx, float y, float scale, float width, SDL_Color colour)
{
    int per_line = SDL_max(8, (int)(width / (8 * scale)));
    while (*text) {
        int length = (int)SDL_strlen(text), end = 0;
        for (int i = 0; i <= length && i <= per_line; i++)
            if (text[i] == ' ' || text[i] == '\n' || !text[i]) {
                end = i;
                if (text[i] == '\n') break;
            }
        if (!end && *text != '\n') end = SDL_min(length, per_line);
        draw_line(c, text, end, cx, y, scale, colour);
        text += text[end] == ' ' || text[end] == '\n' ? end + 1 : end;
        y += 12 * scale;
    }
    return y;
}
