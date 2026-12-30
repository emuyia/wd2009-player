#ifndef WD_MENU_H
#define WD_MENU_H

#include "draw.h"

typedef enum {
    MENU_SAVE, MENU_LOAD, MENU_SPEED, MENU_POINTING, MENU_BUTTONS, MENU_FULLSCREEN, MENU_CONTROLS, MENU_OPEN,
    MENU_CLOSE, MENU_COUNT
} menu_item;

typedef enum { PAGE_MAIN, PAGE_SAVE, PAGE_LOAD, PAGE_CONTROLS } menu_page;

#define SLOTS 5     // then Back

typedef struct {
    char text[32];          // empty if unused
    SDL_Texture *picture;   // NULL if it can't be loaded
    SDL_Time time;
} menu_slot;

typedef struct {
    bool open;
    menu_page page;
    int chosen;
    int replace;            // slot to press again, or -1
    SDL_FRect row[MENU_COUNT];
    char text[MENU_COUNT][32];
    menu_slot slot[SLOTS];
} menu;

#define KEYS_WIDE 212
#define KEYS_HIGH 216

void menu_draw(menu *m, canvas *c, SDL_FRect area, float dp);
void menu_draw_keys(canvas *c, float cx, float y, float scale);
int menu_at(const menu *m, float x, float y);  // -1 if none
void menu_move(menu *m, int by);
void menu_open_slots(menu *m, menu_page page);

#endif
