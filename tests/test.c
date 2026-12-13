#include <assert.h>
#include <stdio.h>
#include "diagnostic.h"
#include "board.h"
#include "heartbeat.h"
#include "rs485.h"

/* Simulate only the interfaces available to the foreground code. */
static uint16_t ticks;
static int16_t rx_word;
static uint8_t pins, de, led;
static unsigned tx_count;
#if BENCH_QUERY
static uint8_t ti;
static char sent[32];
#endif

static uint16_t encode(uint8_t byte)
{
    uint16_t result = byte;
#if UART_FRAME != FRAME_8N1
    unsigned odd = UART_FRAME == FRAME_8O1;
    while (byte) {
        odd ^= byte & 1u;
        byte >>= 1;
    }
    result |= (uint16_t)(odd << 8);
#endif
    return result;
}

void board_init(void)
{
    de = 0;
    led = 0;
    rx_word = -1;
}

uint8_t board_limits(void) { return pins; }
uint16_t board_ticks(void) { return ticks; }
void board_led_set(uint8_t on) { led = on; }

int16_t board_read(void)
{
    int16_t value = rx_word;
    assert(!de);
    rx_word = -1;
    return value;
}

#if BENCH_QUERY
void board_transmit(void)
{
    assert(!de);
    de = 1;
    ti = 0;
}

void board_listen(void)
{
    de = ti = 0;
}

void board_write(uint16_t word)
{
    assert(de && tx_count < sizeof(sent));
    assert(word == encode((uint8_t)word));
    sent[tx_count++] = (char)word;
}

uint8_t board_take_ti(void)
{
    uint8_t flag = ti;
    ti = 0;
    return flag;
}
#endif

static void advance(uint16_t delta)
{
    ticks += delta;
    diagnostic_poll();
}

static void receive(const char *text)
{
    while (*text) {
        rx_word = (int16_t)encode((uint8_t)*text++);
        advance((UART_FRAME == FRAME_8N1 ? 10u : 11u) * BIT_GUARD_TICKS);
    }
}

static uint8_t heartbeat_after(heartbeat_t *state, uint16_t *stamp,
                               uint32_t elapsed, uint8_t fault, uint8_t moving)
{
    uint8_t on = 0;
    do {
        uint16_t delta = elapsed > 49157u ? 49157u : (uint16_t)elapsed;
        *stamp = (uint16_t)(*stamp + delta);
        on = heartbeat_update(state, *stamp, fault, moving);
        elapsed -= delta;
    } while (elapsed);
    return on;
}

static void check_heartbeat(void)
{
    static const struct {
        uint8_t fault, moving;
        uint32_t off, on;
    } cases[] = {
        {0, 0, 1000000, 1000000},
        {0, 1, 400000, 2000000},
        {1, 1, 250000, 250000},
        {1, 0, 250000, 250000}
    };
    heartbeat_t state;
    uint16_t stamp = 65530;
    unsigned i, cycle;
    heartbeat_reset(&state, stamp);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t fault = cases[i].fault;
        uint8_t moving = cases[i].moving;
        assert(!heartbeat_after(&state, &stamp, 0, fault, moving));
        for (cycle = 0; cycle < 3; ++cycle) {
            assert(!heartbeat_after(&state, &stamp, cases[i].off - 1, fault, moving));
            assert(heartbeat_after(&state, &stamp, 1, fault, moving));
            assert(heartbeat_after(&state, &stamp, cases[i].on - 1, fault, moving));
            assert(!heartbeat_after(&state, &stamp, 1, fault, moving));
        }
    }
    /* Switching while lit starts the new pattern at the beginning. */
    assert(heartbeat_after(&state, &stamp, 250000, 1, 0));
    assert(!heartbeat_after(&state, &stamp, 0, 0, 1));
    assert(heartbeat_after(&state, &stamp, 400000, 0, 1));
    heartbeat_reset(&state, stamp);
    assert(!heartbeat_after(&state, &stamp, 0, 1, 0));
}

static void advance_ms(unsigned count)
{
    while (count--)
        advance(SAMPLE_TICKS);
}

static void check_diagnostic_heartbeat(void)
{
    pins = ACTIVE_LOW_MASK;
    ticks = 65500;
    diagnostic_init();
    assert(!led);
    advance_ms(STABLE_SAMPLES);
    assert(diagnostic.limits.valid == 15 && !diagnostic.limits.conflict);
    advance_ms(499);
    assert(!led);
    advance_ms(1);
    assert(led);

    pins ^= 1u;
    advance_ms(STABLE_SAMPLES);
    assert(led && !diagnostic.limits.conflict);
    pins ^= 2u;
    advance_ms(STABLE_SAMPLES - 1u);
    assert(led && !diagnostic.limits.conflict);
    advance_ms(1);
    assert(!led && diagnostic.limits.conflict == TILT);
    advance_ms(124);
    assert(!led);
    advance_ms(1);
    assert(led);

    pins ^= 2u;
    advance_ms(STABLE_SAMPLES);
    assert(!led && !diagnostic.limits.conflict);
    advance_ms(500);
    assert(led);
}

static void check_all_mappings(void)
{
    uint8_t raw, low, swap, i;
    limits_t s;
    for (raw = 0; raw < 16; ++raw) {
        for (low = 0; low < 16; ++low) {
            for (swap = 0; swap < 4; ++swap) {
                uint8_t pressed = raw ^ low;
                uint8_t ends = 0;
                limits_reset(&s);
                for (i = 0; i < STABLE_SAMPLES; ++i) {
                    assert(!s.valid && !s.active && !s.ends && !s.conflict);
                    limits_sample(&s, raw, low, swap);
                    assert(s.raw == raw);
                }
                assert(s.valid == 15 && s.active == pressed);
                for (i = 0; i < 4; ++i) {
                    unsigned side = i ^ ((swap >> (i / 2)) & 1u);
                    if (pressed & (1u << i))
                        ends |= 1u << side;
                }
                assert(s.ends == ends);
                assert(!!(s.conflict & TILT) == ((pressed & 3) == 3));
                assert(!!(s.conflict & PAN) == ((pressed & 12) == 12));
            }
        }
    }
}

static void check_bounce(void)
{
    unsigned i;
    limits_t s;
    limits_reset(&s);
    /* A bouncing switch must not reset the debounce of the others. */
    for (i = 0; i < 300; ++i)
        limits_sample(&s, i & 1u, 15, 0);
    assert(s.valid == 14 && s.active == 14 && s.conflict == PAN);
    for (i = 1; i < STABLE_SAMPLES; ++i) {
        limits_sample(&s, 0, 15, 0);
        assert(s.raw == 0 && s.active == 14);
    }
    limits_sample(&s, 0, 15, 0);
    assert(s.active == 15 && s.conflict == (TILT | PAN));
    for (i = 0; i < 30; ++i)
        limits_sample(&s, (i & 1u) ? 0 : 15, 15, 0);
    for (i = 1; i < STABLE_SAMPLES; ++i) {
        limits_sample(&s, 15, 15, 0);
        assert(s.active == 15 && s.conflict == (TILT | PAN));
    }
    limits_sample(&s, 15, 15, 0);
    assert(s.valid == 15 && !s.active && !s.conflict);
}

static void check_passive(void)
{
    unsigned i;
    for (pins = 0; pins < 16; ++pins) {
        de = 1;
        ticks = 65500;
        diagnostic_init();
        assert(!de && !diagnostic.limits.valid);
        advance(SAMPLE_TICKS - 1u);
        assert(diagnostic.limits.count[0] == 0);
        advance(SAMPLE_TICKS * 7u);
        assert(diagnostic.limits.count[0] == 1);
        for (i = 1; i < STABLE_SAMPLES; ++i)
            advance(SAMPLE_TICKS);
        assert(diagnostic.limits.valid == 15);
        assert(diagnostic.limits.raw == pins);
        assert(diagnostic.limits.active == (pins ^ ACTIVE_LOW_MASK));
        assert(!de && !tx_count);
    }
    pins = 15;
    diagnostic_init();
    for (i = 0; i < 256; ++i) {
        rx_word = (int16_t)encode((uint8_t)i);
        advance(SAMPLE_TICKS);
        assert(!de && !tx_count && diagnostic.last_rx == i);
    }
    assert(diagnostic.received == 256 && !diagnostic.errors);
#if UART_FRAME != FRAME_8N1
    rx_word = (int16_t)(encode('P') ^ 256u);
    advance(SAMPLE_TICKS);
    assert(diagnostic.errors == 1 && diagnostic.received == 256);
#endif
    receive("\nnoisePD3050?\n");
    advance(3u * BIT_GUARD_TICKS);
    assert(!de && !tx_count);
    receive("PD3050!\nPD30");
    advance(QUERY_IDLE_TICKS);
    receive("50?\n");
#if !BENCH_QUERY
    receive("PD3050?\n");
#endif
    for (i = 0; i < 100; ++i) {
        advance(SAMPLE_TICKS);
        assert(!de && !tx_count);
    }
}

#if BENCH_QUERY
static void check_turnaround(void)
{
    const uint8_t byte = 0x2a;
    unsigned i;
    pins = 12;
    diagnostic_init();
    assert(!rs485_reply(&byte, 0) && !rs485_reply(NULL, 1));
    receive("PD3050?\n");
    rx_word = (int16_t)encode('X'); /* A byte pending before DE cancels reply. */
    advance(BIT_GUARD_TICKS);
    advance(3u * BIT_GUARD_TICKS);
    assert(!rs485_busy() && !de && !tx_count);
    advance(QUERY_IDLE_TICKS);
    receive("PD3050?\n");
    assert(rs485_busy() && !de && !rs485_reply(&byte, 1));
    advance(2u * BIT_GUARD_TICKS - 1u);
    assert(!de);
    advance(1);
    assert(de && !tx_count);
    advance(BIT_GUARD_TICKS - 1u);
    assert(!tx_count);
    advance(1);
    assert(tx_count == 1 && de);
    for (i = 1; i < 7; ++i) {
        ti = 1;
        advance(10u * BIT_GUARD_TICKS);
        assert(de && tx_count == i + 1);
    }
    assert(sent[0] == 'L' && sent[1] == 'C' && sent[2] == 'F' && sent[6] == '\n');
    assert(sent[3] == "0123456789ABCDEF"[pins ^ ACTIVE_LOW_MASK]);
    assert(sent[4] == "0123456789ABCDEF"[diagnostic.limits.ends]);
    assert(sent[5] == "0123"[diagnostic.limits.conflict]);
    /* Force rollover between last TI and the end of the stop bit. */
    ticks = 65530u;
    ti = 1;
    advance(0);
    assert(de && rs485_busy());
    advance(BIT_GUARD_TICKS - 1u);
    assert(de && tx_count == 7);
    advance(1);
    assert(!de && !rs485_busy());
    receive("z");
    assert(diagnostic.last_rx == 'z');

    assert(rs485_reply(&byte, 1));
    advance(2u * BIT_GUARD_TICKS);
    advance(BIT_GUARD_TICKS);
    assert(tx_count == 8 && de);
    advance(TX_TIMEOUT_TICKS - 1u);
    assert(de);
    advance(1);
    assert(!de && !rs485_busy() && diagnostic.errors == 1);

    assert(rs485_reply(&byte, 1));
    advance(2u * BIT_GUARD_TICKS);
    assert(de);
    diagnostic_init(); /* Restart while DE is high must not resume the reply. */
    advance(4u * SAMPLE_TICKS);
    assert(!de && !rs485_busy() && tx_count == 8);
}
#endif

int main(void)
{
    check_all_mappings();
    check_bounce();
    check_heartbeat();
    check_diagnostic_heartbeat();
    check_passive();
#if BENCH_QUERY
    check_turnaround();
#endif
    printf("OK bench=%d frame=%d baud=%lu, 1024 limit combinations, debounce, heartbeat, restart, UART\n",
           BENCH_QUERY, UART_FRAME, (unsigned long)UART_BAUD);
    return 0;
}
