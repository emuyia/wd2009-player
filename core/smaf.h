#ifndef WD_SMAF_H
#define WD_SMAF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct smaf_player smaf_player;

smaf_player *smaf_open(const uint8_t *data, size_t len, int sample_rate);
void smaf_close(smaf_player *p);
uint64_t smaf_position(const smaf_player *p);
void smaf_seek(smaf_player *p, uint64_t position);  // from the start
bool smaf_render(smaf_player *p, float *out, int frames, float gain, bool repeat);

#endif
