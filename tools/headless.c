//   wd-headless [options] game.zip [script]
//
//   --speed N     percent, 0 for no limit
//   --saves DIR   folder for the save
//   --calls       log every platform call
//   --wav FILE    record the sound
//   --quiet       no log
//
//   run MS
//   tap KEY [MS]
//   down KEY, up KEY
//   point X Y           moves the pointer, or lets go after a press
//   press X Y
//   click X Y
//   shot FILE           PPM
//   save FILE, load FILE
//   peek ADDR [COUNT]   linked addresses
//   poke ADDR VALUE
//   view                current keys
//   stats
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wd.h"

#ifdef _WIN32
// main() gets the names in the old code page
#include <windows.h>
#include <shellapi.h>
static FILE *open_file(const char *path, const char *mode)
{
    wchar_t wide[1024], wide_mode[8];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 1024)) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, wide_mode, 8);
    return _wfopen(wide, wide_mode);
}

static char **utf8_arguments(int *argc)
{
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), argc);
    char **argv = calloc((size_t)*argc + 1, sizeof *argv);
    for (int i = 0; i < *argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        argv[i] = malloc((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, argv[i], n, NULL, NULL);
    }
    return argv;
}
#else
#define open_file fopen
#endif

static const char *const key_names[WD_KEY_COUNT] = {
    "up", "down", "left", "right", "ok", "soft1", "soft2", "clear", "send", "end",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "#",
};

typedef struct {
    const char *saves;
    FILE *wav;
    uint32_t wav_bytes;
    uint64_t audio_ns;
    bool quiet;
} options;

static void on_log(void *user, wd_log_level level, const char *text)
{
    static const char *const tag[] = {"error", "info", "game", "call"};
    if (((options *)user)->quiet) return;
    size_t n = strlen(text);
    fprintf(stderr, "[%s] %s%s", tag[level], text, n && text[n - 1] == '\n' ? "" : "\n");
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = open_file(path, "rb");
    if (!f) return NULL;
    uint8_t *data = NULL;
    size_t n = 0, got;
    do {
        uint8_t *more = realloc(data, n + 65536);
        if (!more) break;
        data = more;
        got = fread(data + n, 1, 65536, f);
        n += got;
    } while (got == 65536);
    fclose(f);
    *size = n;
    return data;
}

static uint8_t *on_load(void *user, const char *name, size_t *size)
{
    options *o = user;
    char path[1024];
    if (!o->saves) return NULL;
    snprintf(path, sizeof path, "%s/%s", o->saves, name);
    return read_file(path, size);
}

static bool on_save(void *user, const char *name, const uint8_t *data, size_t size)
{
    options *o = user;
    char path[1024];
    if (!o->saves) return true;
    snprintf(path, sizeof path, "%s/%s", o->saves, name);
    FILE *f = open_file(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

static void wav_header(FILE *f, uint32_t bytes)
{
    const uint32_t rate = 44100;
    uint32_t v[] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00020001, rate, rate * 4,
                    0x00100004, 0x61746164, bytes};
    rewind(f);
    fwrite(v, 4, 11, f);
}

static wd_state advance(wd_machine *m, options *o, double ms)
{
    wd_state s = WD_RUNNING;
    for (; ms > 0 && s == WD_RUNNING; ms -= 5) {
        s = wd_run(m, 5000000);
        o->audio_ns += 5000000;
        int16_t pcm[2048];
        int frames = (int)(o->audio_ns * 44100 / 1000000000);
        o->audio_ns -= (uint64_t)frames * 1000000000 / 44100;
        wd_audio(m, pcm, frames);
        if (o->wav) { fwrite(pcm, 4, (size_t)frames, o->wav); o->wav_bytes += (uint32_t)frames * 4; }
    }
    return s;
}

static bool shot(wd_machine *m, const char *path)
{
    const uint16_t *px = wd_screen(m, NULL);
    FILE *f = open_file(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", WD_WIDTH, WD_HEIGHT);
    for (int i = 0; i < WD_WIDTH * WD_HEIGHT; i++) {
        int r = px[i] >> 11, g = px[i] >> 5 & 63, b = px[i] & 31;
        putc(r << 3 | r >> 2, f); putc(g << 2 | g >> 4, f); putc(b << 3 | b >> 2, f);
    }
    return fclose(f) == 0;
}

static int find_key(const char *name)
{
    for (int i = 0; i < WD_KEY_COUNT; i++)
        if (!strcmp(name, key_names[i])) return i;
    return -1;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    argv = utf8_arguments(&argc);
#endif
    options o = {0};
    wd_config config = {.handset_speed = 100, .clock_ms = 1236988800000}; // 14 March 2009
    const char *zip = NULL, *script = NULL, *wav = NULL;
    for (int i = 1; i < argc; i++) {
        bool more = i + 1 < argc;
        if (!strcmp(argv[i], "--speed") && more) config.handset_speed = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--saves") && more) o.saves = argv[++i];
        else if (!strcmp(argv[i], "--wav") && more) wav = argv[++i];
        else if (!strcmp(argv[i], "--calls")) config.log_calls = true;
        else if (!strcmp(argv[i], "--quiet")) o.quiet = true;
        else if (!zip) zip = argv[i];
        else script = argv[i];
    }
    size_t size = 0;
    uint8_t *data = zip ? read_file(zip, &size) : NULL;
    FILE *in = script ? open_file(script, "r") : stdin;
    if (!data || !in) {
        fprintf(stderr, "usage: wd-headless [--speed N] [--saves DIR] [--calls] [--wav FILE] [--quiet] "
                        "game.zip [script]\n");
        return 2;
    }
    if (wav && (o.wav = open_file(wav, "wb")) != NULL) wav_header(o.wav, 0);

    char error[256], line[256];
    wd_host host = {.user = &o, .log = on_log, .load = on_load, .save = on_save};
    wd_machine *m = wd_open(data, size, &config, &host, error, sizeof error);
    free(data);
    if (!m) { fprintf(stderr, "%s\n", error); return 1; }

    wd_state state = WD_RUNNING;
    int bad = 0;
    for (int n = 1; state == WD_RUNNING && !bad && fgets(line, sizeof line, in); n++) {
        char cmd[16] = "", a[200] = "", b[32] = "";
        line[strcspn(line, "#\r\n") + (strstr(line, " #") && line[strcspn(line, "#") + 1] <= ' ' ? 1 : 0)] = 0;
        if (sscanf(line, "%15s %199s %31s", cmd, a, b) < 1) continue;
        int key = find_key(a);
        if (!strcmp(cmd, "run")) state = advance(m, &o, atof(a));
        else if (!strcmp(cmd, "tap") && key >= 0) {
            wd_press(m, (wd_key)key, true);
            state = advance(m, &o, *b ? atof(b) : 80);
            wd_press(m, (wd_key)key, false);
        } else if ((!strcmp(cmd, "down") || !strcmp(cmd, "up")) && key >= 0) {
            wd_press(m, (wd_key)key, *cmd == 'd');
        } else if (!strcmp(cmd, "point") || !strcmp(cmd, "press") || !strcmp(cmd, "click")) {
            if (cmd[1] != 'o') wd_point(m, atoi(a), atoi(b), true);
            if (cmd[1] != 'r') wd_point(m, atoi(a), atoi(b), false);
        } else if (!strcmp(cmd, "shot")) {
            bad = !shot(m, a);
        } else if (!strcmp(cmd, "save")) {
            size_t length;
            uint8_t *kept = wd_save_state(m, &length);
            FILE *f = kept ? open_file(a, "wb") : NULL;
            bad = !f || fwrite(kept, 1, length, f) != length;
            if (f) fclose(f);
            free(kept);
        } else if (!strcmp(cmd, "load")) {
            size_t length = 0;
            uint8_t *kept = read_file(a, &length);
            bad = !kept || !wd_load_state(m, kept, length);
            free(kept);
        } else if (!strcmp(cmd, "peek") || !strcmp(cmd, "poke")) {
            uint32_t at = (uint32_t)strtoul(a, NULL, 0) - 0x01001000u + 0x10200000u;
            int count = *b && *cmd == 'p' && cmd[1] == 'e' ? atoi(b) : 1;
            uint32_t *p = (uint32_t *)wd_memory(m, at, (uint32_t)count * 4);
            if (!p) bad = 1;
            else if (!strcmp(cmd, "poke")) *p = (uint32_t)strtoul(b, NULL, 0);
            else {
                printf("%s:", a);
                for (int i = 0; i < count; i++) printf(" %x", p[i]);
                printf("\n");
            }
        } else if (!strcmp(cmd, "view")) {
            static const char *const names[] = {"menu", "room", "corridor", "map", "gems", "numbers"};
            uint32_t keys;
            printf("%s:", names[wd_current_view(m, &keys)]);
            for (int i = 0; i < WD_KEY_COUNT; i++) if (keys >> i & 1) printf(" %s", key_names[i]);
            printf("\n");
        } else if (!strcmp(cmd, "stats")) {
            wd_stats s;
            wd_get_stats(m, &s);
            printf("time %.3f s, %llu instructions, %llu calls, %llu frames, heap %u (peak %u) of %u, "
                   "stray reads %llu, writes %llu\n", (double)wd_time(m) / 1e9, (unsigned long long)s.instructions,
                   (unsigned long long)s.calls, (unsigned long long)s.frames, s.heap_used, s.heap_peak, s.heap_size,
                   (unsigned long long)s.stray_reads, (unsigned long long)s.stray_writes);
        } else {
            bad = 1;
        }
        if (bad) fprintf(stderr, "line %d: cannot do \"%s\"\n", n, line);
    }
    if (o.wav) { wav_header(o.wav, o.wav_bytes); fclose(o.wav); }
    if (state == WD_CRASHED) fprintf(stderr, "%s\n", wd_error(m));
    wd_close(m);
    return bad ? 2 : state == WD_CRASHED ? 1 : 0;
}
