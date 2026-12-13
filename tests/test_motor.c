#include <assert.h>
#include <stdio.h>
#include "config.h"
#include "motor_test.h"

static limits_t limits;
static motor_test_t motor;
static uint16_t now;
static uint8_t pwm;

static motor_test_event_t sample(uint16_t delta, uint8_t pressed)
{
    motor_test_event_t event;
    now = (uint16_t)(now + delta);
    limits_sample(&limits, pressed ^ ACTIVE_LOW_MASK, ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
    event = motor_test_poll(&motor, now, &limits);
    if (event == MOTOR_TEST_SET_PHASE)
        assert(!pwm);
    if (event == MOTOR_TEST_START_PWM) {
        assert(!pwm && !pressed && motor_test_running(&motor));
        pwm = 15;
    }
    if (event == MOTOR_TEST_STOP_PWM)
        pwm = 0;
    return event;
}

static void tick(uint8_t pressed, motor_test_event_t expected)
{
    assert(sample(SAMPLE_TICKS, pressed) == expected);
}

static void wait_ms(uint16_t ms, uint8_t pressed)
{
    while (ms--)
        tick(pressed, MOTOR_TEST_NO_CHANGE);
}

static void reset(void)
{
    now = 65530;
    pwm = 0;
    limits_reset(&limits);
    motor_test_reset(&motor, now);
    assert(!motor_test_running(&motor));
}

static void arm(uint8_t trigger)
{
    wait_ms(STABLE_SAMPLES, trigger);
    assert(!motor_test_running(&motor) && !pwm);
    wait_ms(STABLE_SAMPLES, 0);
    assert(motor_test_running(&motor) && !pwm);
}

static void expect_start(uint8_t phases)
{
    wait_ms(MOTOR_TEST_DISCHARGE_MS - 1, 0);
    tick(0, MOTOR_TEST_SET_PHASE);
    assert(motor.phase_bits == phases && !pwm);
    wait_ms(MOTOR_TEST_SETUP_MS - 1, 0);
    tick(0, MOTOR_TEST_START_PWM);
}

static void check_cycle(void)
{
    static const uint8_t phases[] = {15, 6, 0, 9, 15};
    unsigned i;
    reset();
    wait_ms(2000, 0);
    assert(!motor_test_running(&motor) && !pwm);
    arm(1);
    for (i = 0; i < sizeof(phases); ++i) {
        expect_start(phases[i]);
        wait_ms(MOTOR_TEST_DRIVE_MS - 1, 0);
        assert(pwm && motor.phase_bits == phases[i]);
        tick(0, MOTOR_TEST_STOP_PWM);
        assert(!pwm && motor_test_running(&motor));
    }
}

static void check_inhibit(void)
{
    unsigned input;
    reset();
    wait_ms(1000, 1); /* Held at boot is not a start request. */
    wait_ms(1000, 0);
    wait_ms(STABLE_SAMPLES - 1, 1); /* Debounce rejects a short press. */
    wait_ms(1000, 0);
    wait_ms(STABLE_SAMPLES, 3); /* Conflicting ends cannot arm. */
    wait_ms(1000, 0);
    assert(!motor_test_running(&motor));

    arm(1);
    tick(4, MOTOR_TEST_STOP_PWM); /* Abort during discharge. */
    wait_ms(1000, 0);
    assert(!pwm && !motor_test_running(&motor));

    arm(1);
    wait_ms(MOTOR_TEST_DISCHARGE_MS - 1, 0);
    tick(0, MOTOR_TEST_SET_PHASE);
    tick(8, MOTOR_TEST_STOP_PWM); /* Abort after PHASE, before re-enable. */
    wait_ms(1000, 0);
    assert(!pwm && !motor_test_running(&motor));

    for (input = 1; input < 16; input <<= 1) {
        arm(1);
        expect_start(15);
        tick((uint8_t)input, MOTOR_TEST_STOP_PWM);
        /* The raw input stops PWM before the filter accepts the press. */
        assert(!limits.active && !pwm && !motor_test_running(&motor));
        wait_ms(1000, (uint8_t)input);
        wait_ms(1000, 0);
        assert(!motor_test_running(&motor));
    }
}

int main(void)
{
    check_cycle();
    check_inhibit();
    puts("OK motor test: explicit start, phase order, blanking, stop and re-arm across T0 wraps");
    return 0;
}
