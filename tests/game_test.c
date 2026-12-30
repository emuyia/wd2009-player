// wd-game-test [--print] game.zip...
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "wd.h"

typedef struct { uint8_t *data; size_t size; int saves; } save_file;

static uint8_t *on_load(void *user, const char *name, size_t *size)
{
    save_file *s = user;
    (void)name;
    uint8_t *copy = s->data ? malloc(s->size) : NULL;
    if (copy) memcpy(copy, s->data, *size = s->size);
    return copy;
}

static bool on_save(void *user, const char *name, const uint8_t *data, size_t size)
{
    save_file *s = user;
    (void)name;
    free(s->data);
    s->data = malloc(size);
    if (s->data) memcpy(s->data, data, s->size = size);
    s->saves++;
    return s->data != NULL;
}

static int failures;
static bool print_only;

static void check(bool ok, const char *what)
{
    if (!ok) { printf("  FAILED: %s\n", what); failures++; }
}

static void run(wd_machine *m, int ms)
{
    for (int i = 0; i < ms / 10; i++) wd_run(m, 10000000);
}

static void tap(wd_machine *m, wd_key key, int then_ms)
{
    wd_press(m, key, true);
    run(m, 150);
    wd_press(m, key, false);
    run(m, then_ms);
}

static void click(wd_machine *m, int x, int y, int then_ms)
{
    wd_point(m, x, y, true);
    run(m, 100);
    wd_point(m, x, y, false);
    run(m, then_ms);
}

static void check_frame(wd_machine *m, const char *name, uint32_t korean, uint32_t english)
{
    uint8_t bytes[WD_WIDTH * WD_HEIGHT * 2];
    const uint16_t *px = wd_screen(m, NULL);
    for (int i = 0; i < WD_WIDTH * WD_HEIGHT; i++) {
        bytes[i * 2] = (uint8_t)px[i];
        bytes[i * 2 + 1] = (uint8_t)(px[i] >> 8);
    }
    uint32_t got = wd_crc32(0, bytes, sizeof bytes);
    printf("  %-10s %08x\n", name, got);
    if (!print_only) check(got == korean || got == english, name);
}

static void check_view(wd_machine *m, wd_view expected, const char *what)
{
    uint32_t keys;
    check(wd_current_view(m, &keys) == expected && keys >> WD_KEY_OK & 1, what);
}

static wd_machine *start(const uint8_t *zip, size_t size, save_file *save)
{
    char error[200];
    wd_config config = {.handset_speed = 100, .clock_ms = 1236988800000};
    wd_host host = {.user = save, .load = on_load, .save = on_save};
    wd_machine *m = wd_open(zip, size, &config, &host, error, sizeof error);
    if (!m) { printf("  FAILED: %s\n", error); failures++; }
    return m;
}

static void check_health(wd_machine *m)
{
    wd_stats s;
    wd_get_stats(m, &s);
    check(wd_run(m, 0) == WD_RUNNING, "still running");
    check(!s.stray_reads && !s.stray_writes, "no access outside the game's memory");
}

static uint32_t play_on(wd_machine *m)
{
    int16_t pcm[2048];
    for (int i = 0; i < 6; i++) tap(m, WD_KEY_LEFT + i % 2, 500);
    tap(m, WD_KEY_STAR, 3000);
    wd_audio(m, pcm, 1024);
    return wd_crc32(0, (const uint8_t *)wd_screen(m, NULL), WD_WIDTH * WD_HEIGHT * 2);
}

static void test_state(wd_machine *m, const uint8_t *zip, size_t size, save_file *save)
{
    size_t length = 0;
    int saves = save->saves;
    uint8_t *state = wd_save_state(m, &length);
    check(state != NULL, "a state can be saved");
    if (!state) return;
    const uint8_t *picture = wd_state_picture(m, state, WD_STATE_START);
    check(picture && !memcmp(picture, wd_screen(m, NULL), WD_WIDTH * WD_HEIGHT * 2), "a state has its picture");
    uint32_t first = play_on(m);
    check(wd_load_state(m, state, length) && !memcmp(picture, wd_screen(m, NULL), WD_WIDTH * WD_HEIGHT * 2),
          "a state brings back the screen");
    check(play_on(m) == first, "a loaded state plays on the same");
    wd_machine *other = start(zip, size, save);
    if (other) {
        run(other, 3000);
        check(wd_load_state(other, state, length) && play_on(other) == first, "a state loads after a restart");
        check_health(other);
    }
    wd_close(other);
    uint64_t now = wd_time(m);
    check(!wd_load_state(m, state, length - 1), "refuses a state cut short");
    state[length / 2] ^= 1;
    check(!wd_load_state(m, state, length), "refuses a damaged state");
    state[4] ^= 1;
    check(!wd_state_picture(m, state, length), "refuses a state from another version");
    check(wd_time(m) == now && save->saves == saves, "a refused state changes nothing");
    free(state);
}

static void test_dump(const uint8_t *zip, size_t size)
{
    save_file save = {0};
    wd_machine *m = start(zip, size, &save);
    if (!m) return;
    run(m, 12000);
    check_frame(m, "title", 0xdfd77b01, 0x467e9736);
    int16_t pcm[2048];
    int loudest = 0;
    for (int i = 0; i < 40; i++) {
        wd_audio(m, pcm, 1024);
        for (int k = 0; k < 2048; k++) if (abs(pcm[k]) > loudest) loudest = abs(pcm[k]);
    }
    if (!print_only) check(loudest > 500, "music plays");
    tap(m, WD_KEY_OK, 4000);
    check_frame(m, "main menu", 0x94cd54e6, 0x3e5e22a9);
    check_view(m, WD_VIEW_MENU, "the main menu is a menu");
    tap(m, WD_KEY_OK, 3000);
    tap(m, WD_KEY_UP, 1500);
    tap(m, WD_KEY_OK, 3000);  // new game
    tap(m, WD_KEY_UP, 1500);
    tap(m, WD_KEY_OK, 3000);
    for (int i = 0; i < 25; i++) tap(m, WD_KEY_OK, 3000);
    check_frame(m, "lobby", 0xa578fbc0, 0xe95a0618);
    check_view(m, WD_VIEW_ROOM, "the lobby is a room");
    check(save.saves > 0, "starting a new game saves");
    test_state(m, zip, size, &save);
    check_health(m);
    wd_close(m);

    m = start(zip, size, &save);
    if (!m) return;
    run(m, 12000);
    tap(m, WD_KEY_OK, 4000);
    tap(m, WD_KEY_OK, 3000);
    tap(m, WD_KEY_OK, 10000);
    check_frame(m, "continued", 0x9cd89925, 0x9cd89925);
    check_health(m);

    wd_stats before, normal, fast;
    wd_get_stats(m, &before);
    run(m, 2000);
    wd_get_stats(m, &normal);
    wd_set_speed(m, 300);
    run(m, 2000);
    wd_get_stats(m, &fast);
    check((fast.frames - normal.frames) * 2 > (normal.frames - before.frames) * 3, "speed can be raised");
    wd_set_speed(m, 0);
    run(m, 500);
    wd_set_speed(m, 100);
    run(m, 500);

    click(m, 65, 312, 4000);
    check_view(m, WD_VIEW_MENU, "a click opens the game menu");
    click(m, 150, 251, 3000);
    check_view(m, WD_VIEW_ROOM, "a click closes it");
    check_health(m);
    wd_close(m);
    free(save.data);
}

static void test_bad_input(const uint8_t *zip, size_t size)
{
    char error[200] = "";
    wd_config config = {0};
    wd_host host = {0};
    check(!wd_open((const uint8_t *)"PK", 2, &config, &host, error, sizeof error) && *error, "rejects a tiny file");
    check(!wd_open(zip, size / 2, &config, &host, error, sizeof error) && *error, "rejects half a zip");
}

static void test_kinds_of_file(const uint8_t *dump, size_t size)
{
    // v1.0.0 of the English patch has one bad byte
    if (size == 2327028 && wd_crc32(0, dump, size) == 0x907d1a11) {
        uint8_t *copy = malloc(size);
        char error[200];
        wd_config config = {.handset_speed = 0};
        wd_host host = {0};
        if (!copy) return;
        memcpy(copy, dump, size);
        copy[0x3f2f4] = 0xc0;
        wd_machine *m = wd_open(copy, size, &config, &host, error, sizeof error);
        check(m != NULL, "opens the first English version");
        if (m) {
            run(m, 12000);
            check(wd_run(m, 0) == WD_RUNNING, "the first English version runs");
        }
        wd_close(m);
        free(copy);
    }
}

int main(int argc, char **argv)
{
    int tested = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--print")) { print_only = true; continue; }
        FILE *f = fopen(argv[i], "rb");
        if (!f) { printf("cannot open %s\n", argv[i]); failures++; continue; }
        uint8_t *zip = malloc(32 << 20);
        size_t size = zip ? fread(zip, 1, 32 << 20, f) : 0;
        fclose(f);
        printf("dump %d, %u bytes\n", ++tested, (unsigned)size);
        test_dump(zip, size);
        test_bad_input(zip, size);
        test_kinds_of_file(zip, size);
        free(zip);
    }
    if (!tested && !failures) { printf("no dump given, nothing tested\n"); return 77; }
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
