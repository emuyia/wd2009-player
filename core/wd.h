#ifndef WD_H
#define WD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WD_WIDTH 240
#define WD_HEIGHT 320

typedef struct wd_machine wd_machine;

typedef enum {
    WD_LOG_ERROR,
    WD_LOG_INFO,
    WD_LOG_GAME,    // CP949
    WD_LOG_CALLS
} wd_log_level;

typedef struct {
    void *user;
    void (*log)(void *user, wd_log_level level, const char *text);
    // load returns a malloc'd copy, or NULL
    uint8_t *(*load)(void *user, const char *name, size_t *size);
    bool (*save)(void *user, const char *name, const uint8_t *data, size_t size);
    void (*vibrate)(void *user, int level, int milliseconds);
} wd_host;

typedef struct {
    int sample_rate;        // 0 for 44100
    // percent, 0 for no limit
    int handset_speed;
    int64_t clock_ms;       // ms since 1970 UTC
    bool log_calls;
    char phone_number[16];
} wd_config;

typedef enum {
    WD_KEY_UP, WD_KEY_DOWN, WD_KEY_LEFT, WD_KEY_RIGHT, WD_KEY_OK,
    WD_KEY_SOFT1, WD_KEY_SOFT2, WD_KEY_CLEAR, WD_KEY_SEND, WD_KEY_END,
    WD_KEY_0, WD_KEY_1, WD_KEY_2, WD_KEY_3, WD_KEY_4,
    WD_KEY_5, WD_KEY_6, WD_KEY_7, WD_KEY_8, WD_KEY_9,
    WD_KEY_STAR, WD_KEY_POUND,
    WD_KEY_COUNT
} wd_key;

typedef enum {
    WD_RUNNING,
    WD_EXITED,
    WD_CRASHED
} wd_state;

wd_machine *wd_open(const uint8_t *dump, size_t len, const wd_config *config,
                    const wd_host *host, char *err, size_t err_len);
void wd_close(wd_machine *m);

const char *wd_carrier(const wd_machine *m);
// BMP, or NULL
const uint8_t *wd_icon(const wd_machine *m, size_t *size);

wd_state wd_run(wd_machine *m, uint64_t nanoseconds);
void wd_press(wd_machine *m, wd_key key, bool down);
// the pointer on the screen: a click uses what is there, a drag moves the view
void wd_point(wd_machine *m, int x, int y, bool down);
void wd_point_away(wd_machine *m);
// the game shows its own pointer
bool wd_has_hand(const wd_machine *m);
void wd_set_speed(wd_machine *m, int handset_speed);
// *keys gets a bit for each key with a use
typedef enum {
    WD_VIEW_MENU,
    WD_VIEW_ROOM,
    WD_VIEW_CORRIDOR,   // 0 turns round
    WD_VIEW_MAP,        // * zooms
    WD_VIEW_GEMS,       // 0 passes
    WD_VIEW_NUMBERS
} wd_view;
wd_view wd_current_view(const wd_machine *m, uint32_t *keys);
const char *wd_error(const wd_machine *m);
uint64_t wd_time(const wd_machine *m); // ns

// RGB565; *serial changes with each frame
const uint16_t *wd_screen(const wd_machine *m, uint32_t *serial);

void wd_audio(wd_machine *m, int16_t *out, int frames);

typedef struct {
    uint64_t instructions, calls, frames, stray_reads, stray_writes;
    uint32_t heap_used, heap_peak, heap_size;
} wd_stats;
void wd_get_stats(const wd_machine *m, wd_stats *out);

// malloc'd, or NULL
uint8_t *wd_save_state(wd_machine *m, size_t *size);
// false if damaged or from another version
bool wd_load_state(wd_machine *m, const uint8_t *data, size_t size);
// RGB565, or NULL; needs the first WD_STATE_START bytes
#define WD_STATE_START (12 + WD_WIDTH * WD_HEIGHT * 2)
const uint8_t *wd_state_picture(const wd_machine *m, const uint8_t *data, size_t size);

// NULL if out of range
uint8_t *wd_memory(wd_machine *m, uint32_t address, uint32_t size);

#endif
