#include "diagnostic.h"
#include "board.h"
#include "heartbeat.h"
#include "rs485.h"
#if MOTOR_TEST
#include "motor_test.h"
#elif MOTOR_JOG
#include "motor_jog.h"
#endif
#if MOTOR_PANEL
#include "panel.h"
#endif

diagnostic_t diagnostic;
static uint16_t sampled_at;
static heartbeat_t heartbeat;

#if MOTOR_TEST
static motor_test_t motor_test;

static void poll_motor_test(uint16_t now)
{
    switch (motor_test_poll(&motor_test, now, &diagnostic.limits)) {
    case MOTOR_TEST_SET_PHASE:
        board_motor_set_phase(motor_test.phase_bits);
        break;
    case MOTOR_TEST_START_PWM:
        board_motor_start_pwm();
        break;
    case MOTOR_TEST_STOP_PWM:
        board_motor_stop_pwm();
        break;
    case MOTOR_TEST_NO_CHANGE:
        break;
    }
}
#elif MOTOR_JOG
/* Keep the two axis states in indirect RAM so SDCC has direct RAM for calls. */
static PD_IDATA motor_jog_t motor_jog;
#if MOTOR_JOG_MICROSTEP
static uint16_t micro_polled_at;
static uint8_t led_pending;
static PD_IDATA uint8_t micro_widths[4];

static uint8_t poll_microstep(uint16_t now)
{
    motor_jog_poll(&motor_jog, now, &diagnostic.limits, board_limits());
    motor_jog_widths(&motor_jog, micro_widths);
    return board_motor_apply_microstep(motor_jog_phase(&motor_jog), micro_widths);
}
#else
static uint8_t applied_phase, applied_pwm;

static void poll_motor_jog(uint16_t now)
{
    uint8_t next_phase, next_pwm;
    motor_jog_poll(&motor_jog, now, &diagnostic.limits, diagnostic.limits.raw);
    next_pwm = motor_jog_pwm(&motor_jog);
    next_phase = motor_jog_phase(&motor_jog);
    if (next_pwm != applied_pwm) {
        board_motor_set_pwm_mask(next_pwm);
        applied_pwm = next_pwm;
    }
    if (next_phase != applied_phase) {
        board_motor_set_phase(next_phase);
        applied_phase = next_phase;
    }
}
#endif
#endif

#if BENCH_QUERY
/* Isolated bench only. A small read-only query, not the camera protocol. */
static const char request[] = "PD3050?\n";
static const char hex[] = "0123456789ABCDEF";
static uint8_t reply[7];
static uint8_t matched;
static uint16_t last_byte_at;

static void query_byte(uint8_t byte)
{
    uint16_t now = board_ticks();
    if ((uint16_t)(now - last_byte_at) >= QUERY_IDLE_TICKS)
        matched = 0;
    last_byte_at = now;
    /* Ignore a malformed line until LF or an idle gap. A matching suffix
     * of a longer frame is not a request. */
    if (matched >= sizeof(request) - 1u || byte != (uint8_t)request[matched]) {
        matched = (byte == '\n') ? 0 : sizeof(request);
        return;
    }
    if (++matched == sizeof(request) - 1u) {
        matched = 0;
        reply[0] = 'L';
        reply[1] = hex[diagnostic.limits.raw];
        reply[2] = hex[diagnostic.limits.valid];
        reply[3] = hex[diagnostic.limits.active];
        reply[4] = hex[diagnostic.limits.ends];
        reply[5] = hex[diagnostic.limits.conflict];
        reply[6] = '\n';
        rs485_reply(reply, sizeof(reply));
    }
}
#endif

void diagnostic_init(void)
{
    board_init();
#if MOTOR_OUTPUTS
    board_motor_init();
#endif
#if MOTOR_PANEL
    panel_init();
#endif
    rs485_reset();
    limits_reset(&diagnostic.limits);
    diagnostic.received = 0;
    diagnostic.errors = 0;
    diagnostic.last_rx = 0;
    sampled_at = board_ticks();
    heartbeat_reset(&heartbeat, sampled_at);
#if MOTOR_TEST
    motor_test_reset(&motor_test, sampled_at);
#elif MOTOR_JOG
    motor_jog_reset(&motor_jog, sampled_at);
#if MOTOR_JOG_MICROSTEP
    micro_polled_at = sampled_at;
    led_pending = 0;
#else
    applied_phase = applied_pwm = 0;
#endif
#endif
#if BENCH_QUERY
    matched = 0;
    last_byte_at = sampled_at;
#endif
}

void diagnostic_poll(void)
{
#if MOTOR_JOG_MICROSTEP
    uint16_t now = board_ticks();
    if ((uint16_t)(now - micro_polled_at) >= MICRO_POLL_TICKS) {
        micro_polled_at = now;
        /* Run background work on subsequent passes after changing outputs. */
        if (poll_microstep(now))
            return;
    }
#endif
    int16_t event = rs485_poll();
#if !(MOTOR_JOG_MICROSTEP)
    uint16_t now = board_ticks();
#endif
    if (event >= 0) {
        diagnostic.last_rx = (uint8_t)event;
        ++diagnostic.received;
#if BENCH_QUERY
        query_byte((uint8_t)event);
#endif
#if MOTOR_PANEL
        panel_receive(&motor_jog, &diagnostic.limits, (uint8_t)event);
#endif
    } else if (event != RX_NONE) {
        ++diagnostic.errors;
#if BENCH_QUERY
        matched = sizeof(request);
        last_byte_at = now;
#endif
    }
#if BENCH_QUERY
    else if (matched && (uint16_t)(now - last_byte_at) >= QUERY_IDLE_TICKS) {
        matched = 0;
    }
#endif
    /* Never turn a late poll into multiple copies of the same sample. */
    if ((uint16_t)(now - sampled_at) >= SAMPLE_TICKS) {
        sampled_at = now;
        limits_sample(&diagnostic.limits, board_limits(), ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
#if MOTOR_PANEL
        panel_tick(&motor_jog);
#endif
#if MOTOR_TEST
        poll_motor_test(now);
        board_led_set(heartbeat_update(&heartbeat, now,
            diagnostic.limits.valid != 0x0fu || diagnostic.limits.conflict,
            motor_test_running(&motor_test)));
#elif MOTOR_JOG
#if MOTOR_JOG_MICROSTEPS == 1
        poll_motor_jog(now);
        board_led_set(heartbeat_update(&heartbeat, now,
            diagnostic.limits.valid != 0x0fu || diagnostic.limits.conflict,
            motor_jog_running(&motor_jog)));
#else
        led_pending = 1;
#endif
#else
        /* The diagnostic image has no motion controller. */
        board_led_set(heartbeat_update(&heartbeat, now,
            diagnostic.limits.valid != 0x0fu || diagnostic.limits.conflict, 0));
#endif
    }
#if MOTOR_JOG_MICROSTEP
    else if (led_pending) {
        led_pending = 0;
        board_led_set(heartbeat_update(&heartbeat, now,
            diagnostic.limits.valid != 0x0fu || diagnostic.limits.conflict,
            motor_jog_running(&motor_jog)));
    }
#endif
#if MOTOR_PANEL
    panel_send();
#endif
}
