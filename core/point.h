#ifndef WD_POINT_H
#define WD_POINT_H

#include "wd.h"

// SKT 1.0.5 addresses
#define GAME_DATA(address) ((address) - 0x01001000u + WD_DATA_BASE)
// the end of the function that centres the view on the hand
#define CENTRE_END (WD_TEXT_BASE + 0x9d3a)

typedef struct {
    int x, y, pan_x, pan_y;
    bool on, down, dragged, moved;
    int from_x, from_y;                 // where it was pressed
    bool clicked;
    int click_x, click_y;
    int key, times;                     // to press after the next frame
    bool waiting;
    int held;                           // key held by the pointer, or -1
    bool own_view, leaving;             // until the game moves the hand
    int place, hand_x, hand_y, view_x, view_y;
    bool latest, had_hand;              // used after the arrow keys
} pointer;

void point_reset(wd_machine *m, pointer *p);
void point_move(pointer *p, int x, int y, bool down);
void point_update(wd_machine *m, pointer *p);       // between events
void point_frame(wd_machine *m, pointer *p);        // before each timer
void point_centre(wd_machine *m, pointer *p);       // at CENTRE_END
bool point_has_hand(wd_machine *m);

#endif
