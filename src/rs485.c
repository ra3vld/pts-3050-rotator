#include "rs485.h"
#include "board.h"

#if UART_FRAME != FRAME_8N1
static uint8_t parity(uint8_t value)
{
    value ^= value >> 4;
    value ^= value >> 2;
    value ^= value >> 1;
    return (value & 1u) ^ (UART_FRAME == FRAME_8O1);
}
#endif

#if BENCH_QUERY
enum { LISTEN, WAIT_IDLE, ENABLE, SENDING, STOP_BIT };
static uint8_t phase;
static uint16_t stamp;
static const uint8_t *next_byte;
static uint8_t remaining;

static uint8_t elapsed(uint16_t ticks)
{
    return (uint16_t)(board_ticks() - stamp) >= ticks;
}

uint8_t rs485_busy(void)
{
    return phase != LISTEN;
}

uint8_t rs485_reply(const uint8_t *bytes, uint8_t length)
{
    if (!length || !bytes || rs485_busy())
        return 0;
    next_byte = bytes;
    remaining = length;
    /* RI can precede the end of the request. Keep listening first. */
    stamp = board_ticks();
    phase = WAIT_IDLE;
    return 1;
}

static void send_next(void)
{
    uint16_t word = *next_byte++;
    --remaining;
#if UART_FRAME != FRAME_8N1
    word |= (uint16_t)parity((uint8_t)word) << 8;
#endif
    board_write(word);
    stamp = board_ticks();
    phase = SENDING;
}
#endif

void rs485_reset(void)
{
#if BENCH_QUERY
    board_listen();
    phase = LISTEN;
#endif
}

int16_t rs485_poll(void)
{
    int16_t word;
#if BENCH_QUERY
    switch (phase) {
    case ENABLE:
        if (elapsed(BIT_GUARD_TICKS))
            send_next();
        return RX_NONE;
    case SENDING:
        if (board_take_ti()) {
            if (remaining) {
                send_next();
            } else {
                /* STC8G section 13.2.1: TI signals START of the stop bit. */
                stamp = board_ticks();
                phase = STOP_BIT;
            }
        } else if (elapsed(TX_TIMEOUT_TICKS)) {
            rs485_reset();
            return TX_TIMEOUT;
        }
        return RX_NONE;
    case STOP_BIT:
        if (elapsed(BIT_GUARD_TICKS))
            rs485_reset();
        return RX_NONE;
    default:
        break;
    }
#endif

    word = board_read();
#if BENCH_QUERY
    if (phase == WAIT_IDLE) {
        if (word >= 0) {
            phase = LISTEN; /* Further traffic cancels the pending reply. */
        } else if (elapsed(2u * BIT_GUARD_TICKS)) {
            board_transmit();
            stamp = board_ticks();
            phase = ENABLE;
        }
    }
#endif
#if UART_FRAME != FRAME_8N1
    if (word >= 0) {
        if ((word >> 8) != parity((uint8_t)word))
            return RX_PARITY;
        return (uint8_t)word;
    }
#endif
    return word;
}
