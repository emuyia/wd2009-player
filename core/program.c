#include "program.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zip.h"

typedef struct {
    wd_program *p;
    const uint8_t *zip;
    size_t len;
    bool bad;
} listing;

static bool add_file(void *user, const wd_zip_entry *e)
{
    listing *l = user;
    wd_program *p = l->p;
    wd_file *files = realloc(p->files, (p->file_count + 1) * sizeof *files);
    if (!files) { l->bad = true; return false; }
    p->files = files;
    const char *slash = strrchr(e->name, '/'), *base = slash ? slash + 1 : e->name;
    wd_file f = {.data = wd_zip_read(l->zip, l->len, e), .size = e->size};
    f.name = malloc(strlen(base) + 1);
    if (f.name) strcpy(f.name, base);
    files[p->file_count++] = f;
    if (!f.name || !f.data) l->bad = true;
    return !l->bad;
}

static bool add_daf(wd_program *p, const uint8_t *data, size_t size)
{
    static const char name[] = "game.daf";
    p->files = calloc(1, sizeof *p->files);
    if (!p->files) return false;
    p->file_count = 1;
    p->files->name = malloc(sizeof name);
    p->files->data = malloc(size);
    if (!p->files->name || !p->files->data) return false;
    memcpy(p->files->name, name, sizeof name);
    memcpy(p->files->data, data, size);
    p->files->size = size;
    return true;
}

bool wd_program_load(wd_program *p, const uint8_t *dump, size_t len, char *err, size_t err_len)
{
    static int (*const loaders[])(wd_program *, char *, size_t) = {wd_load_skt};
    memset(p, 0, sizeof *p);
    err[0] = 0;
    listing l = {p, dump, len, false};
    if (wd_is_daf(dump, len)) {
        l.bad = !add_daf(p, dump, len);
    } else if (!wd_zip_list(dump, len, add_file, &l)) {
        snprintf(err, err_len, "This is not a zip or .daf file, or it is damaged.");
        return false;
    }
    if (l.bad) {
        snprintf(err, err_len, "A file inside the zip is damaged.");
        return false;
    }
    for (size_t i = 0; i < sizeof loaders / sizeof *loaders; i++) {
        int r = loaders[i](p, err, err_len);
        if (r) return r > 0;
    }
    snprintf(err, err_len, "No supported game was found in this zip. "
                           "It should contain the SKT files (a .daf file).");
    return false;
}

void wd_program_free(wd_program *p)
{
    for (size_t i = 0; i < p->file_count; i++) {
        free(p->files[i].name);
        free(p->files[i].data);
    }
    free(p->files);
    free(p->text);
    free(p->data);
    free(p->resources);
    free(p->pack);
    memset(p, 0, sizeof *p);
}

const wd_file *wd_program_file(const wd_program *p, const char *name)
{
    for (size_t i = 0; i < p->file_count; i++)
        if (!strcmp(p->files[i].name, name)) return &p->files[i];
    return NULL;
}
