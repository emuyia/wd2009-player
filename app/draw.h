#ifndef WD_DRAW_H
#define WD_DRAW_H

#include <SDL3/SDL.h>

#include "icons.h"

typedef struct {
    SDL_Renderer *renderer;
    SDL_Texture *disc, *icons;
} canvas;

bool canvas_open(canvas *c, SDL_Renderer *renderer);
void canvas_close(canvas *c);

void draw_round(canvas *c, SDL_FRect at, float radius, SDL_Color colour);
void draw_icon(canvas *c, icon which, float cx, float cy, float scale, double angle, SDL_Color colour);
// centred on cx
void draw_text(canvas *c, const char *text, float cx, float y, float scale, SDL_Color colour);
// returns the end y
float draw_paragraph(canvas *c, const char *text, float cx, float y, float scale, float width, SDL_Color colour);

#endif
