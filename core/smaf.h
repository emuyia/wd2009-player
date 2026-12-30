#ifndef WD_SMAF_H
#define WD_SMAF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct smaf_player smaf_player;

smaf_player *smaf_open(const uint8_t *data, size_t len, int sample_rate);
void smaf_close(smaf_player *p);
bool smaf_render(smaf_player *p, float *out, int frames, float gain, bool repeat);

#endif
