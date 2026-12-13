#ifndef PD_HEARTBEAT_H
#define PD_HEARTBEAT_H

#include <stdint.h>
#include "config.h"

typedef struct {
    uint32_t phase_ticks;
    uint16_t last_tick;
    uint8_t mode;
} heartbeat_t;

void heartbeat_reset(PD_DATA heartbeat_t *state, uint16_t now);
/* Pass a free-running Timer 0 reading at least once per timer wrap.
 * Fault takes priority over motion. Return the logical LED state. */
uint8_t heartbeat_update(PD_DATA heartbeat_t *state, uint16_t now, uint8_t fault, uint8_t moving);

#endif
