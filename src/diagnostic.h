#ifndef PD_DIAGNOSTIC_H
#define PD_DIAGNOSTIC_H

#include "limits.h"

/* Single owner in the foreground loop. Kept in internal RAM for inspection. */
typedef struct {
    limits_t limits;
    uint8_t last_rx;
    uint16_t received;
    uint16_t errors;
} diagnostic_t;

extern diagnostic_t diagnostic;
void diagnostic_init(void);
void diagnostic_poll(void);

#endif
