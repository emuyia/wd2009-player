#ifndef WD_PROGRAM_H
#define WD_PROGRAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *name;          // CP949
    uint8_t *data;
    size_t size;
} wd_file;

typedef struct {
    const char *name;
    const uint8_t *data;
    uint32_t size;
} wd_resource;

typedef enum {
    WD_ENTRY_START,
    WD_ENTRY_PAUSE,
    WD_ENTRY_RESUME,
    WD_ENTRY_DESTROY,
    WD_ENTRY_PAINT,
    WD_ENTRY_EVENT,
    WD_ENTRY_COUNT
} wd_entry;

typedef struct {
    const char *carrier;
    uint8_t *text, *data;
    uint32_t text_size, data_size, bss_size;
    uint32_t crc;        // of text and data
    uint32_t entry[WD_ENTRY_COUNT];
    uint32_t import_slot;

    wd_resource *resources;
    uint32_t resource_count;

    wd_file *files;
    size_t file_count;
    uint8_t *pack;
} wd_program;

#define WD_TEXT_BASE 0x10100000u
#define WD_DATA_BASE 0x10200000u

bool wd_program_load(wd_program *p, const uint8_t *dump, size_t len, char *err, size_t err_len);
void wd_program_free(wd_program *p);

const wd_file *wd_program_file(const wd_program *p, const char *name);

// 1 loaded, 0 not this format, -1 damaged
bool wd_is_daf(const uint8_t *data, size_t size);
int wd_load_skt(wd_program *p, char *err, size_t err_len);

#endif
