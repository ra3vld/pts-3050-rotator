#include "heartbeat.h"

enum { NORMAL, FAULT, MOVING };

/* Each cycle starts with LED1 off. */
static const struct {
    uint32_t off;
    uint32_t period;
} pattern[] = {
    [NORMAL] = {T0_CLOCK_HZ / 2UL, T0_CLOCK_HZ},                      /* 500 + 500 ms */
    [FAULT]  = {T0_CLOCK_HZ / 8UL, T0_CLOCK_HZ / 4UL},                 /* 125 + 125 ms */
    [MOVING] = {T0_CLOCK_HZ / 5UL, T0_CLOCK_HZ / 5UL + T0_CLOCK_HZ}  /* 200 + 1000 ms */
};

void heartbeat_reset(PD_DATA heartbeat_t *s, uint16_t now)
{
    s->phase_ticks = 0;
    s->last_tick = now;
    s->mode = FAULT;
}

uint8_t heartbeat_update(PD_DATA heartbeat_t *s, uint16_t now, uint8_t fault, uint8_t moving)
{
    uint8_t mode = fault ? FAULT : moving ? MOVING : NORMAL;
    if (mode != s->mode) {
        s->mode = mode;
        s->phase_ticks = 0;
    } else {
        s->phase_ticks += (uint16_t)(now - s->last_tick);
        /* Even the shortest pattern lasts longer than one Timer 0 wrap. */
        if (s->phase_ticks >= pattern[mode].period)
            s->phase_ticks -= pattern[mode].period;
    }
    s->last_tick = now;
    return s->phase_ticks >= pattern[mode].off;
}
