#include <assert.h>
#include <stdio.h>
#include "motor_jog.h"

static motor_jog_t jog;
static limits_t limits;
static uint32_t now;

static void sample(uint16_t delta, uint8_t pressed)
{
    uint8_t old_phase = motor_jog_phase(&jog);
    uint8_t old_pwm = motor_jog_pwm(&jog);
    uint8_t changed;
    now += delta;
    limits_sample(&limits, pressed ^ ACTIVE_LOW_MASK, ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
    motor_jog_poll(&jog, (uint16_t)now, &limits, limits.raw);
    changed = old_phase ^ motor_jog_phase(&jog);
    assert(!(changed & (old_pwm | motor_jog_pwm(&jog))));
}

static void wait_ms(unsigned ms, uint8_t pressed)
{
    while (ms--)
        sample(SAMPLE_TICKS, pressed);
}

static void reset(void)
{
    now = 65530;
    limits_reset(&limits);
    motor_jog_reset(&jog, (uint16_t)now);
    assert(!motor_jog_running(&jog) && !motor_jog_phase(&jog) && !motor_jog_pwm(&jog));
}

static void gesture(uint8_t pressed)
{
    wait_ms(STABLE_SAMPLES, pressed);
    wait_ms(STABLE_SAMPLES, 0);
}

static void check_direction(unsigned axis, unsigned contact)
{
    const uint16_t intervals[] = {SAMPLE_TICKS * 3u / 4u, SAMPLE_TICKS * 3u / 2u,
                                   SAMPLE_TICKS, SAMPLE_TICKS / 2u};
    static const uint8_t phases[2][4] = {{1, 3, 2, 0}, {2, 3, 1, 0}};
    unsigned axis_bit = 1u << axis;
    unsigned backwards = (contact == 0) ^ !!(SWAP_ENDS_MASK & axis_bit) ^
                         !!(MOTOR_JOG_REVERSE_AXES & axis_bit);
    unsigned shift = 2u * axis;
    uint8_t other = axis ? 3u : 12u;
    uint32_t start, end;
    unsigned steps = 0, i = 0;

    reset();
    wait_ms(STABLE_SAMPLES, 0);
    gesture((uint8_t)(1u << (shift + contact)));
    assert(motor_jog_running(&jog) && !motor_jog_pwm(&jog));
    wait_ms(JOG_START_DELAY_MS - 1u, 0);
    assert(!motor_jog_pwm(&jog));
    wait_ms(1, 0);
    assert(motor_jog_pwm(&jog) == 3u << shift);
    start = now + JOG_ALIGN_MS * SAMPLE_TICKS;
    end = start + MOTOR_JOG_STEPS * 1UL * JOG_STEP_MS * SAMPLE_TICKS;

    while (motor_jog_running(&jog)) {
        uint8_t before = motor_jog_phase(&jog);
        sample(intervals[i++ & 3u], 0);
        assert(now < end + JOG_LATE_MS * SAMPLE_TICKS);
        assert(!(motor_jog_pwm(&jog) & other));
        if (motor_jog_phase(&jog) != before) {
            uint32_t expect = start + (steps * 1UL * JOG_STEP_MS + JOG_DECAY_MS) * SAMPLE_TICKS;
            assert(now >= expect && now - expect < JOG_LATE_MS * SAMPLE_TICKS);
            assert(motor_jog_phase(&jog) == phases[backwards][steps & 3u] << shift);
            assert(motor_jog_pwm(&jog) == 1u << shift || motor_jog_pwm(&jog) == 2u << shift);
            ++steps;
        }
    }
    assert(steps == MOTOR_JOG_STEPS && now >= end && !motor_jog_pwm(&jog));
    wait_ms(1000, 0);
    assert(!motor_jog_running(&jog) && !motor_jog_pwm(&jog));
}

static void check_independence(unsigned stop_input)
{
    uint8_t stop_pair = stop_input < 2 ? 3 : 12;
    uint8_t continue_pair = 15 ^ stop_pair;
    uint8_t previous_phase;
    unsigned ms;
    reset();
    wait_ms(STABLE_SAMPLES, 0);
    gesture(1);
    wait_ms(11, 0);
    gesture(4);
    wait_ms(JOG_START_DELAY_MS + JOG_ALIGN_MS + JOG_STEP_MS, 0);
    assert((motor_jog_pwm(&jog) & stop_pair) && (motor_jog_pwm(&jog) & continue_pair));

    sample(SAMPLE_TICKS, (uint8_t)(1u << stop_input));
    assert(!limits.active); /* The stop preceded debounce. */
    assert(!(motor_jog_pwm(&jog) & stop_pair) && (motor_jog_pwm(&jog) & continue_pair));
    previous_phase = motor_jog_phase(&jog);
    for (ms = 0; ms < JOG_STEP_MS * 2u; ++ms) {
        sample(SAMPLE_TICKS, (uint8_t)(1u << stop_input));
        assert(!(motor_jog_pwm(&jog) & stop_pair) && (motor_jog_pwm(&jog) & continue_pair));
        assert(!((previous_phase ^ motor_jog_phase(&jog)) & stop_pair));
    }
    assert((previous_phase ^ motor_jog_phase(&jog)) & continue_pair);
    wait_ms(STABLE_SAMPLES, 0);
    assert(!(motor_jog_pwm(&jog) & stop_pair));
}

static void check_inhibit(void)
{
    reset();
    wait_ms(500, 1);
    wait_ms(500, 0);
    assert(!motor_jog_running(&jog)); /* No startup on releasing a held switch. */
    gesture(3);
    assert(!motor_jog_running(&jog)); /* Both pressed on one axis. */
    wait_ms(1, 0);
    gesture(5); /* One pressed on each axis is valid. */
    wait_ms(JOG_START_DELAY_MS, 0);
    assert(motor_jog_pwm(&jog) == 15);
    wait_ms(JOG_ALIGN_MS + JOG_DECAY_MS - 1, 0);
    sample(3u * SAMPLE_TICKS, 0);
    assert(!motor_jog_running(&jog) && !motor_jog_pwm(&jog)); /* Late phase change. */
}

int main(void)
{
    unsigned i;
    for (i = 0; i < 4; ++i) {
        check_direction(i / 2u, i & 1u);
        check_independence(i);
    }
    check_inhibit();
    printf("OK independent jog: %u steps at %u steps/s, directions and raw stops on both axes\n",
           (unsigned)MOTOR_JOG_STEPS, (unsigned)MOTOR_JOG_STEPS_PER_SECOND);
    return 0;
}
