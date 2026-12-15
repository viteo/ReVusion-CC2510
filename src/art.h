#ifndef ART_H
#define ART_H

#include <stdint.h>

#define ART_KALEIDO 0
#define ART_JULIA   1
#define ART_TRUCHET 2
#define ART_CONTOUR 3
#define ART_MOIRE   4
#define ART_COUNT   5
#define ART_RANDOM  0x7F

// Initialise pattern state for `mode` and `seed`.
// If mode >= ART_COUNT, a mode is chosen from `seed`.
void art_init(uint8_t mode, uint32_t seed);

// Row source for epd_update().
void art_render_row(void);

#endif
