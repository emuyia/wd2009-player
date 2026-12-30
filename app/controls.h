#ifndef WD_CONTROLS_H
#define WD_CONTROLS_H

#include "draw.h"
#include "wd.h"

#define FINGERS 10

enum { CONTROL_MORE = WD_KEY_COUNT, CONTROL_COUNT };

typedef struct {
    float unit;
    SDL_FRect pad;
    SDL_FRect button[CONTROL_COUNT];   // w is 0 if hidden
    struct { SDL_FingerID id; int key; bool used, on_pad; } finger[FINGERS];
} controls;

// dp is the number of pixels in 1/160 inch
void controls_layout(controls *k, SDL_FRect area, float dp, wd_view view, SDL_FRect *screen);
void controls_draw(const controls *k, canvas *c, wd_view view, uint32_t keys, const int *held);

// *up and *down are keys, or -1
void controls_touch(controls *k, SDL_FingerID id, float x, float y, bool is_new, int *up, int *down);
void controls_lift(controls *k, SDL_FingerID id, int *up);
void controls_release(controls *k);

#endif
