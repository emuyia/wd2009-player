#include "point.h"

#include <stdlib.h>
#include <string.h>

#include "program.h"

#define PLACE 0x010780c0
#define PART 0x010780d8
#define MODE 0x0100a6fc
#define NO_KEYS 0x010780b8      // during an event
#define HAND_X 0x0100a728
#define HAND_Y 0x0100a72c
#define DIRECTION 0x0100a724
#define STOPPED 5
#define ROOM_WIDTH 0x0100a758
#define ROOM_HEIGHT 0x0100a75c
#define VIEW_X 0x0100a760
#define VIEW_Y 0x0100a764
#define SHAKE 0x0100a768
#define CHOICE 0x0100a70c       // in a conversation
#define TALK_STEP 0x0100e3b4
#define SWITCH 0x0100a79c       // and flask, row of marbles
#define PUZZLE_STEP 0x0100e890
#define FLASK 0x0100e840
#define SHOP_X 0x0100e840
#define SHOP_Y 0x0100e844
#define SHOP_DIRECTION 0x0100e848
#define MAP_ZOOMED 0x01078294
#define MAP_X 0x0107829c
#define MAP_Y 0x010782a0
#define MAP_PAN_X 0x010782a8
#define MAP_PAN_Y 0x010782ac
#define HAS_MAP 0x0100e9bc
#define HAS_WHOLE_MAP 0x0100e9c0
#define HAS_TORCH 0x0100e9b8

#define PAGE 0x010780e4
#define CONFIRM 0x01078124
#define ROW 0x0100e89c          // and the tab of the game menu
#define STEP 0x0100e8a0
#define MENU_READY 0x0100e898
#define LIST_PAGE 0x0100e8a4
#define GAME_PAGE 0x0100e8ac
#define ITEM 0x0100e8b0
#define ACTION 0x0100e8b4
#define OTHER_ITEM 0x0100e8b8
#define MESSAGE_ROW 0x0100e8c0
#define MEMO_ROW 0x0100e8c4
#define GAME_ROW 0x0100e8c8
#define OPTION_ROW 0x0100e8cc
#define OPTIONS 0x0100e980
#define MEMOS 0x0100da88
#define MESSAGES 0x0100db58

#define NONE -1
#define SLOP 6                  // a shorter drag is a click
#define EDGE 24
#define EDGE_SPEED 20

static int get(wd_machine *m, uint32_t address)
{
    int32_t v = 0;
    const uint8_t *at = wd_memory(m, GAME_DATA(address), 4);
    if (at) memcpy(&v, at, 4);
    return v;
}

static void set(wd_machine *m, uint32_t address, int value)
{
    int32_t v = value;
    uint8_t *at = wd_memory(m, GAME_DATA(address), 4);
    if (at) memcpy(at, &v, 4);
}

static int clamp(int v, int low, int high) { return v > high ? (high < low ? low : high) : v < low ? low : v; }

static bool is_corridor(int place)
{
    static const uint8_t corridors[] = {0x0f, 0x10, 0x1e, 0x2f, 0x30, 0x3e, 0x4e, 0x4f, 0x5d};
    return place > 0 && place < 0x64 && memchr(corridors, place, sizeof corridors);
}

static bool has_hand(int place, int mode)
{
    if (is_corridor(place) || place == 0x46 || (place >= 0x62 && place != 0x68)) return false;
    return mode == 5 || (mode == 8 && (place == 0x1b || place == 0x52));
}

bool point_has_hand(wd_machine *m)
{
    int place = get(m, PLACE), mode = get(m, MODE);
    if (get(m, PART) != 0x3c || !has_hand(place, 5) || mode == 7) return false;
    return mode != 8 || has_hand(place, 8) || place == 0x22 || place == 0x53;
}

static void move_hand(wd_machine *m, pointer *p, int x, int y)
{
    int place = get(m, PLACE);
    x = clamp(x, 0, WD_WIDTH - 1);
    y = clamp(y, 0, WD_HEIGHT - 1);
    if (!p->own_view) {
        p->view_x = get(m, VIEW_X);
        p->view_y = get(m, VIEW_Y) + get(m, SHAKE);
    }
    int width = get(m, ROOM_WIDTH), height = get(m, ROOM_HEIGHT);
    p->view_x = clamp(p->view_x + p->pan_x, 0, width - WD_WIDTH);
    p->view_y = clamp(p->view_y + p->pan_y, 0, height - WD_HEIGHT);
    if (get(m, MODE) == 8) {
        x = clamp(x, WD_WIDTH / 2 - 70, WD_WIDTH / 2 + 70);
        y = clamp(y, WD_HEIGHT / 2 - 90, WD_HEIGHT / 2 + 90);
    }
    p->hand_x = clamp(p->view_x + x, 0, width - 12);
    p->hand_y = clamp(p->view_y + y, 0, height - 17);
    p->place = place;
    p->own_view = true;
    p->leaving = false;
    set(m, HAND_X, p->hand_x);
    set(m, HAND_Y, p->hand_y);
    set(m, DIRECTION, STOPPED);
}

// row under y, or NONE
static int row_at(int y, int top, int step, int count)
{
    return y >= top && y < top + step * count ? (y - top) / step : NONE;
}

// the point_ functions choose what is under the pointer and return the key that uses it

static int point_option(wd_machine *m, int row, int x, bool click)
{
    if (row == 3) return WD_KEY_OK;
    if (row == 2) return WD_KEY_RIGHT;
    if (x < 105 || !click) return NONE;
    // the key adds the last step, so the game plays its sound
    int level = clamp((x - 114) / 8, 0, 5);
    set(m, OPTIONS + (uint32_t)row * 4, level ? level - 1 : 1);
    return level ? WD_KEY_RIGHT : WD_KEY_LEFT;
}

static int point_title(wd_machine *m, int x, int y, bool click)
{
    static const struct { uint8_t page, count, top; } lists[] = {
        {0x01, 6, 77}, {0x0a, 4, 105}, {0x0b, 2, 172}, {0x0c, 5, 105}, {0x14, 4, 105}, {0x15, 1, 105}, {0x1e, 4, 105},
        {0x28, 4, 105}, {0x29, 5, 105}, {0x2a, 2, 145}, {0x2b, 2, 172}, {0x2c, 5, 105}, {0x2d, 5, 105}, {0x2e, 2, 172},
        {0x2f, 2, 172}, {0x32, 3, 105}, {0x33, 2, 172}, {0x34, 2, 172}, {0x35, 2, 172},
    };
    int page = get(m, PAGE);
    if ((page >= 0x1f && page <= 0x22) || page == 0x3c) {
        if (y >= 262 && x > 95 && x < 170) return WD_KEY_CLEAR;
        return x < 145 ? WD_KEY_LEFT : WD_KEY_RIGHT;
    }
    if (page == 0x16 || page == 0x17) return y >= 260 && x >= 150 ? WD_KEY_CLEAR : WD_KEY_OK;
    for (size_t i = 0; i < sizeof lists / sizeof *lists; i++) {
        if (lists[i].page != page) continue;
        if (get(m, STEP) != 1) return NONE;
        int row = x >= 76 && x < 230 ? row_at(y, lists[i].top, 28, lists[i].count) : NONE;
        if (row != NONE) {
            if (page != 0x15) set(m, page == 0x2a || page == 0x2e || page == 0x2f ? CONFIRM : ROW, row);
            return page == 0x14 ? point_option(m, row, x, click) : WD_KEY_OK;
        }
        if (y < 260 || y > 285) return NONE;
        return page != 1 && (x >= 150 || (page == 0x14 && get(m, ROW) != 3)) ? WD_KEY_CLEAR : WD_KEY_OK;
    }
    return WD_KEY_OK;
}

// 5 rows and a scroll bar
static int point_list(wd_machine *m, int x, int y, uint32_t row, uint32_t list, int last_page, bool click)
{
    int page = get(m, LIST_PAGE), at = row_at(y, 116, 20, 5);
    if (at == NONE) return NONE;
    if (x < 210) {
        if (!get(m, list + (uint32_t)(page * 5 + at) * 4)) return NONE;
        set(m, row, at);
        return WD_KEY_OK;
    }
    bool up = y < 166;
    if (!click || (up ? !page : page == last_page || !get(m, list + (uint32_t)(page + 1) * 20))) return NONE;
    set(m, row, up ? 0 : 4);
    return up ? WD_KEY_UP : WD_KEY_DOWN;
}

static int point_diary(wd_machine *m, int x, int y, bool click)
{
    int step = get(m, STEP);
    if (step == 2) {
        if (y >= 246 || x < 35 || x > 200) return WD_KEY_CLEAR;
        return x < WD_WIDTH / 2 ? WD_KEY_LEFT : WD_KEY_RIGHT;
    }
    if (step == 3) return NONE;
    if (y >= 90 && y < 112 && x < 112) return (x >= 67) == step ? NONE : WD_KEY_RIGHT;
    if (!step) return point_list(m, x, y, MEMO_ROW, MEMOS, 4, click);
    int row = row_at(y, 120, 33, 3), page = get(m, GAME_PAGE);
    if (row == NONE) return NONE;
    if (x < 210) {
        set(m, GAME_ROW, row);
        return WD_KEY_OK;
    }
    bool up = y < 170;
    if (!click || page == (up ? 0 : 2)) return NONE;
    set(m, GAME_ROW, up ? 0 : 2);
    return up ? WD_KEY_UP : WD_KEY_DOWN;
}

static int point_items(wd_machine *m, int x, int y, bool click)
{
    int step = get(m, STEP);
    if (step != 0 && step != 1 && step != 4) return WD_KEY_OK;
    int action = x < 58 ? row_at(y, 178, 15, 3) : NONE, row = row_at(y, 163, 33, 2);
    if (step == 1 && action != NONE) {
        set(m, ACTION, action);
        return WD_KEY_OK;
    }
    if (row == NONE || x < 60 || (step == 1 && !click)) return NONE;
    uint32_t chosen = step == 4 ? OTHER_ITEM : ITEM;
    int item = get(m, ITEM), page = get(m, chosen) / 10 * 10, at = page + row * 5 + clamp((x - 60) / 32, 0, 4);
    if (x >= 222) {
        if (click && step != 1 && page != row * 10) set(m, chosen, row * 10);
        return NONE;
    }
    if (step == 1) {
        if (at == item) return WD_KEY_CLEAR;
        set(m, STEP, 0);
        set(m, ACTION, 0);
    } else if (step == 4 && at == item) return NONE;
    set(m, chosen, at);
    return WD_KEY_OK;
}

static int point_menu(wd_machine *m, pointer *p, int x, int y, bool click)
{
    static const uint8_t tabs[] = {22, 70, 114, 167, 216};
    int ready = get(m, MENU_READY), tab = get(m, ROW), step = get(m, STEP), to = -1;
    if (ready != 1) return WD_KEY_OK;
    bool reading = tab == 2 && step == 2;
    if (y >= 55 && y < 80 && !reading) {
        while (to < 4 && x >= tabs[to + 1]) to++;
        if (to < 0) return WD_KEY_1;
        if (to > 3) return WD_KEY_3;
        if (to == tab) return NONE;
        p->times = abs(to - tab);
        return to < tab ? WD_KEY_1 : WD_KEY_3;
    }
    if (y >= 244 && y < 268 && !reading) {
        bool both = tab == 0 || (tab == 3 ? get(m, OPTION_ROW) == 3 : step == 0 || (tab == 2 && step == 1));
        bool message = tab == 0 && step != 0 && step != 1 && step != 4;
        return message || (both && x < WD_WIDTH / 2) ? WD_KEY_OK : WD_KEY_CLEAR;
    }
    if (tab == 0) return point_items(m, x, y, click);
    if (tab == 1) return step ? NONE : point_list(m, x, y, MESSAGE_ROW, MESSAGES, 3, click);
    if (tab == 2) return point_diary(m, x, y, click);
    int row = x >= 45 && x < 196 ? row_at(y, 105, 28, 4) : NONE;
    if (row == NONE) return NONE;
    set(m, OPTION_ROW, row);
    return point_option(m, row, x, click);
}

static int point_flask(wd_machine *m, int x)
{
    int step = get(m, PUZZLE_STEP), missing = get(m, FLASK), first = 79, apart = 41, count = 3;
    if (step == 2) {
        count = 2;
        if (missing == 0x14) first = 120;
        else if (missing == 0x32) apart = 82;
    } else if (step == 4) {
        first = 66;
        apart = 36;
        count = 4;
    } else if (step == 6) {
        apart = 36;
    } else if (step) return WD_KEY_OK;
    set(m, SWITCH, clamp((x - first + apart / 2) / apart, 0, count - 1));
    return WD_KEY_OK;
}

static int point_puzzle(wd_machine *m, int place, int x, int y)
{
    bool inside = x >= 48 && x < 192 && y >= 68 && y < 252;
    switch (place) {
    case 0x08:
        if (!inside || y < 175) return NONE;
        set(m, SWITCH, clamp((x - 83) / 18, 0, 3));
        return WD_KEY_OK;
    case 0x3c: return inside && y >= 160 ? point_flask(m, x) : NONE;
    case 0x22: case 0x53:
        set(m, SHOP_X, clamp(x, WD_WIDTH / 2 - 69, WD_WIDTH / 2 + 57));
        set(m, SHOP_Y, clamp(y, WD_HEIGHT / 2 - 89, WD_HEIGHT / 2 + 34));
        set(m, SHOP_DIRECTION, STOPPED);
        return WD_KEY_OK;
    case 0x27:
        if (!inside) return NONE;
        return y < 152 || x < 118 ? WD_KEY_OK : x < 150 ? WD_KEY_LEFT : WD_KEY_RIGHT;
    case 0x4d:
        if (y >= 285 && y < 306 && x >= 120) return WD_KEY_0;
        if (!inside) return NONE;
        set(m, SWITCH, y >= 155);
        return WD_KEY_OK;
    default: return NONE;
    }
}

static int point_label(wd_machine *m, int x, int y, bool corridor)
{
    if (x >= 198 && y >= 284) return x < 219 ? WD_KEY_1 : WD_KEY_3;
    if (y < 303) return NONE;
    if (x >= 43 && x < 95) return WD_KEY_CLEAR;
    if (x >= 98 && x < 150) return corridor || get(m, HAS_TORCH) ? WD_KEY_0 : NONE;
    return x >= 153 && x < 198 && (get(m, HAS_MAP) || get(m, HAS_WHOLE_MAP)) ? WD_KEY_POUND : NONE;
}

static int point_at(wd_machine *m, pointer *p, int x, int y, bool click)
{
    int part = get(m, PART), place = get(m, PLACE), mode = get(m, MODE);
    p->times = 1;
    if (part == 0x1e) return point_title(m, x, y, click);
    if (part != 0x3c) return WD_KEY_OK;
    if (get(m, NO_KEYS)) return NONE;
    if (place == 0x1f4) return point_menu(m, p, x, y, click);
    if (place == 0x46) {
        if (y >= 304) return x < 100 ? WD_KEY_STAR : x >= 150 ? WD_KEY_POUND : NONE;
        if (y >= 285) return x < 100 ? WD_KEY_1 : x >= 145 ? WD_KEY_3 : NONE;
        return WD_KEY_STAR;
    }
    if (mode == 7) {
        int step = get(m, TALK_STEP);
        bool three = place == 0x6a ? step == 2 || step == 4 : (place == 0x64 || place == 0x79) && step == 1;
        int row = row_at(y, 262, 15, three ? 3 : 2);
        if (row == NONE) return NONE;
        set(m, CHOICE, row);
        return WD_KEY_OK;
    }
    if (is_corridor(place) && mode == 5) {
        if (y >= 284 && (y >= 303 || x >= 198)) return point_label(m, x, y, true);
        if (x < 70 || x >= 170) return WD_KEY_OK;
        return y < 250 ? WD_KEY_UP : WD_KEY_DOWN;
    }
    if (has_hand(place, mode)) {
        int label = mode == 5 ? point_label(m, x, y, false) : NONE;
        move_hand(m, p, x, y);
        return label == NONE ? WD_KEY_OK : label;
    }
    return mode == 8 ? point_puzzle(m, place, x, y) : WD_KEY_OK;
}

void point_reset(wd_machine *m, pointer *p)
{
    *p = (pointer){.key = NONE, .held = NONE};
    // a loaded state keeps its view
    p->own_view = true;
    p->place = get(m, PLACE);
    p->hand_x = get(m, HAND_X);
    p->hand_y = get(m, HAND_Y);
    p->view_x = get(m, VIEW_X);
    p->view_y = get(m, VIEW_Y) + get(m, SHAKE);
}

void point_move(pointer *p, int x, int y, bool down)
{
    if (down && !p->down) {
        p->from_x = x;
        p->from_y = y;
        p->dragged = false;
    } else if (down) {
        if (!p->dragged && abs(x - p->from_x) < SLOP && abs(y - p->from_y) < SLOP) return;
        if (!p->dragged) { p->x = p->from_x; p->y = p->from_y; }
        p->dragged = true;
        p->pan_x += p->x - x;
        p->pan_y += p->y - y;
    } else if (p->down && !p->dragged) {
        p->clicked = true;
        p->click_x = p->from_x;
        p->click_y = p->from_y;
    }
    p->x = x;
    p->y = y;
    p->down = down;
    p->on = p->moved = p->latest = true;
}

static bool can_point(wd_machine *m)
{
    int place = get(m, PLACE), mode = get(m, MODE);
    if (get(m, PART) == 0x1e) return get(m, STEP) == 1 || get(m, PAGE) != 1;
    if (get(m, PART) != 0x3c || get(m, NO_KEYS)) return false;
    if (place == 0x1f4) return get(m, MENU_READY) == 1;
    return place == 0x46 || mode == 5 || mode == 7 || mode == 8;
}

static void pan_map(wd_machine *m, pointer *p)
{
    if (!get(m, MAP_ZOOMED)) return;
    int x = get(m, MAP_X), y = get(m, MAP_Y), width = get(m, HAS_WHOLE_MAP) == 1 ? 0x1c7 : 0xe4;
    set(m, MAP_PAN_X, clamp(get(m, MAP_PAN_X) - p->pan_x, -width - x, -x));
    set(m, MAP_PAN_Y, clamp(get(m, MAP_PAN_Y) - p->pan_y, -0x1b5 - y, -y));
}

// the beam needs a key held down
static int balance_key(wd_machine *m, const pointer *p)
{
    if (!p->down || get(m, PLACE) != 0x5b || get(m, MODE) != 8 || get(m, PART) != 0x3c) return NONE;
    int x = p->x - WD_WIDTH / 2, y = p->y - WD_HEIGHT / 2;
    if (abs(x) > abs(y)) return x < 0 ? WD_KEY_LEFT : WD_KEY_RIGHT;
    return y < 0 ? WD_KEY_UP : WD_KEY_DOWN;
}

void point_update(wd_machine *m, pointer *p)
{
    int held = balance_key(m, p);
    if (held != p->held) {
        if (p->held != NONE) wd_press(m, (wd_key)p->held, false);
        if (held != NONE) wd_press(m, (wd_key)held, true);
        p->held = held;
    }
    if (p->key != NONE) {
        if (p->waiting) return;
        for (; p->times > 0; p->times--) {
            wd_press(m, (wd_key)p->key, true);
            wd_press(m, (wd_key)p->key, false);
        }
        p->key = NONE;
    } else if (p->clicked) {
        p->clicked = false;
        p->key = point_at(m, p, p->click_x, p->click_y, true);
        p->waiting = true; // the game looks under its hand once a frame
        p->pan_x = p->pan_y = 0;
    } else if (p->moved && can_point(m)) {
        p->moved = false;
        if (get(m, PLACE) == 0x46) pan_map(m, p);
        else if (p->on) point_at(m, p, p->x, p->y, false);
        p->pan_x = p->pan_y = 0;
    }
}

static int edge(int at, int size)
{
    int by = at < EDGE ? at - EDGE : at >= size - EDGE ? at - size + EDGE + 1 : 0;
    return clamp(by, -EDGE_SPEED, EDGE_SPEED);
}

void point_frame(wd_machine *m, pointer *p)
{
    p->waiting = false;
    bool hand = can_point(m) && point_has_hand(m);
    if (hand && get(m, DIRECTION) != STOPPED) p->latest = false;
    // the pointer may have moved while there was no hand
    if (hand && !p->had_hand && p->on && p->latest) p->moved = true;
    p->had_hand = hand;
    if (!p->on || p->down || p->clicked || p->key != NONE || !p->own_view || p->leaving) return;
    if (!hand || get(m, MODE) != 5 || p->place != get(m, PLACE)) return;
    p->pan_x = edge(p->x, WD_WIDTH);
    p->pan_y = edge(p->y, WD_HEIGHT);
    if (p->pan_x || p->pan_y) move_hand(m, p, p->x, p->y);
    p->pan_x = p->pan_y = 0;
}

void point_centre(wd_machine *m, pointer *p)
{
    int x = get(m, HAND_X), y = get(m, HAND_Y);
    if (p->place != get(m, PLACE)) p->own_view = false;
    if (!p->own_view) return;
    if (p->hand_x != x || p->hand_y != y) p->leaving = true;
    p->hand_x = x;
    p->hand_y = y;
    if (p->leaving) { // go back to the game's view without a jump
        x = get(m, VIEW_X) - p->view_x;
        y = get(m, VIEW_Y) + get(m, SHAKE) - p->view_y;
        p->view_x += clamp(x, -EDGE_SPEED, EDGE_SPEED);
        p->view_y += clamp(y, -EDGE_SPEED, EDGE_SPEED);
        p->own_view = x || y;
    }
    set(m, VIEW_X, p->view_x);
    set(m, VIEW_Y, p->view_y - get(m, SHAKE));
}
