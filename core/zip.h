#ifndef WD_ZIP_H
#define WD_ZIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char name[256];
    uint32_t size;
    uint32_t packed_size;
    uint32_t crc;
    uint32_t offset;
    uint16_t method;
} wd_zip_entry;

bool wd_zip_list(const uint8_t *zip, size_t len,
                 bool (*fn)(void *user, const wd_zip_entry *entry), void *user);
uint8_t *wd_zip_read(const uint8_t *zip, size_t len, const wd_zip_entry *entry);

#endif
