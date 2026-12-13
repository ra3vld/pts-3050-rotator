#include "limits.h"

void limits_reset(PD_DATA limits_t *s)
{
    uint8_t i;
    s->raw = s->valid = s->active = s->ends = s->conflict = 0;
    for (i = 0; i < 4; ++i)
        s->count[i] = 0;
}

static uint8_t map_pair(uint8_t pair, uint8_t swap)
{
    pair &= 3u;
    return swap ? (uint8_t)(((pair & 1u) << 1) | (pair >> 1)) : pair;
}

void limits_sample(PD_DATA limits_t *s, uint8_t raw, uint8_t low_mask, uint8_t swap_axes)
{
    uint8_t i, mask = 1;
    uint8_t changed = s->raw ^ raw;
    s->raw = raw & 15u;
    for (i = 0; i < 4; ++i, mask <<= 1) {
        if (changed & mask)
            s->count[i] = 0;
        if (s->count[i] < STABLE_SAMPLES)
            ++s->count[i];
        if (s->count[i] == STABLE_SAMPLES) {
            s->valid |= mask;
            if ((raw ^ low_mask) & mask)
                s->active |= mask;
            else
                s->active &= (uint8_t)~mask;
        }
    }
    s->ends = map_pair(s->active, swap_axes & TILT)
            | (uint8_t)(map_pair(s->active >> 2, swap_axes & PAN) << 2);
    s->conflict = 0;
    if ((s->ends & 3u) == 3u)
        s->conflict |= TILT;
    if ((s->ends & 12u) == 12u)
        s->conflict |= PAN;
}
