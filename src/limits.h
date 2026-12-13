#ifndef PD_LIMITS_H
#define PD_LIMITS_H

#include <stdint.h>
#include "config.h"

enum { TILT = 1, PAN = 2 };

typedef struct {
    uint8_t raw;       /* Connector levels in K1/K2 order, before inversion. */
    uint8_t valid;     /* Qualified channels in connector order. */
    uint8_t active;    /* Qualified active switches in connector order. */
    uint8_t ends;      /* Bits 0..3 = tilt -, tilt +, pan -, pan +. */
    uint8_t conflict;  /* Axis bits. Both ends are active. */
    uint8_t count[4];
} limits_t;

void limits_reset(PD_DATA limits_t *state);
void limits_sample(PD_DATA limits_t *state, uint8_t raw, uint8_t low_mask, uint8_t swap_axes);

#endif
