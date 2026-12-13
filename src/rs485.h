#ifndef PD_RS485_H
#define PD_RS485_H

#include <stdint.h>
#include "config.h"

enum { RX_NONE = -1, RX_PARITY = -2, TX_TIMEOUT = -3 };

void rs485_reset(void);
/* Returns a byte or a negative event. Call often, never block on UART. */
int16_t rs485_poll(void);

#if BENCH_QUERY
/* Buffer must live and remain constant until rs485_busy() returns zero. */
uint8_t rs485_reply(const uint8_t *bytes, uint8_t length);
uint8_t rs485_busy(void);
#endif
#endif
