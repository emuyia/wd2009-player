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
    const int across = FONT_IN_ROW * FONT_WIDTH;
    SDL_Surface *font = SDL_CreateSurface(across, SDL_arraysize(font_rows), SDL_PIXELFORMAT_RGBA32);
    for (int y = 0; font && y < (int)SDL_arraysize(font_rows); y++)
        for (int x = 0; x < across; x++) {
            bool on = font_rows[y][x] == '#';
            int g = y / FONT_HEIGHT * FONT_IN_ROW + x / FONT_WIDTH;
            SDL_WriteSurfacePixel(font, x, y, 255, 255, 255, on ? 255 : 0);
            if (on) c->advance[g] = SDL_max(c->advance[g], x % FONT_WIDTH + 2);
        }
    c->advance[0] = 4;
    c->font = upload(renderer, font, SDL_SCALEMODE_NEAREST);
    return c->disc && c->icons && c->font;
}

void canvas_close(canvas *c)
{
    SDL_DestroyTexture(c->disc);
    SDL_DestroyTexture(c->icons);
    SDL_DestroyTexture(c->font);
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

static int glyph(char letter)
{
    int i = (unsigned char)letter - ' ';
    return i >= 0 && i < FONT_COUNT ? i : '?' - ' ';
}

static float line_width(const canvas *c, const char *text, int length)
{
    int width = 0;
    for (int i = 0; i < length; i++) width += c->advance[glyph(text[i])];
    return (float)SDL_max(0, width - 1);
}

float text_width(const canvas *c, const char *text) { return line_width(c, text, (int)SDL_strlen(text)); }

static void draw_line(canvas *c, const char *text, int length, float cx, float y, float scale, SDL_Color colour)
{
    SDL_FRect from = {0, 0, FONT_WIDTH, FONT_HEIGHT};
    SDL_FRect to = {SDL_floorf(cx - line_width(c, text, length) / 2 * scale), SDL_floorf(y), FONT_WIDTH * scale, FONT_HEIGHT * scale};
    tint(c->font, colour);
    for (int i = 0; i < length; i++) {
        int g = glyph(text[i]);
        from.x = (float)(g % FONT_IN_ROW * FONT_WIDTH);
        from.y = (float)(g / FONT_IN_ROW * FONT_HEIGHT);
        SDL_RenderTexture(c->renderer, c->font, &from, &to);
        to.x += (float)c->advance[g] * scale;
    }
}

void draw_text(canvas *c, const char *text, float cx, float y, float scale, SDL_Color colour)
{
    draw_line(c, text, (int)SDL_strlen(text), cx, y, scale, colour);
}

float draw_paragraph(canvas *c, const char *text, float cx, float y, float scale, float width, SDL_Color colour)
{
    while (*text) {
        int end = 0, fits = 0;
        while (text[fits] && text[fits] != '\n' && line_width(c, text, fits + 1) * scale <= width) {
            fits++;
            if (text[fits] == ' ') end = fits;
        }
        if (!text[fits] || text[fits] == '\n') end = fits;
        if (!end && text[fits] != '\n') end = SDL_max(1, fits);
        draw_line(c, text, end, cx, y, scale, colour);
        text += text[end] == ' ' || text[end] == '\n' ? end + 1 : end;
        y += LINE_HIGH * scale;
    }
    return y;
}
