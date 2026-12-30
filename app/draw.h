#ifndef WD_DRAW_H
#define WD_DRAW_H

#include <SDL3/SDL.h>

#include "font.h"
#include "icons.h"

#define TEXT_HIGH 9
#define LINE_HIGH 13

typedef struct {
    SDL_Renderer *renderer;
    SDL_Texture *disc, *icons, *font;
    int advance[FONT_COUNT];
} canvas;

bool canvas_open(canvas *c, SDL_Renderer *renderer);
void canvas_close(canvas *c);

void draw_round(canvas *c, SDL_FRect at, float radius, SDL_Color colour);
void draw_icon(canvas *c, icon which, float cx, float cy, float scale, double angle, SDL_Color colour);
float text_width(const canvas *c, const char *text);
// centred on cx
void draw_text(canvas *c, const char *text, float cx, float y, float scale, SDL_Color colour);
// returns the end y
float draw_paragraph(canvas *c, const char *text, float cx, float y, float scale, float width, SDL_Color colour);

#endif
