#ifndef WD_MENU_H
#define WD_MENU_H

#include "draw.h"

typedef enum { MENU_SPEED, MENU_BUTTONS, MENU_FULLSCREEN, MENU_OPEN, MENU_CLOSE, MENU_COUNT } menu_item;

typedef struct {
    bool open;
    int chosen;
    SDL_FRect row[MENU_COUNT];
    char text[MENU_COUNT][32];
} menu;

void menu_draw(menu *m, canvas *c, SDL_FRect area, float dp, const char *const *help);
int menu_at(const menu *m, float x, float y);  // -1 if none
void menu_move(menu *m, int by);

#endif
