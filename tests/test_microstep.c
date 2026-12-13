#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "motor_jog.h"

static motor_jog_t jog;
static limits_t limits;
static uint32_t now, filtered_at, zero_at[4], sign_at[4];
static uint8_t widths[4];

static void sample(uint16_t delta, uint8_t pressed)
{
    uint8_t next[4], changes, i;
    uint8_t before = motor_jog_phase(&jog);
    uint8_t raw = pressed ^ ACTIVE_LOW_MASK;
    now += delta;
    if (now - filtered_at >= SAMPLE_TICKS) {
        limits_sample(&limits, raw, ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
        filtered_at = now;
    }
    motor_jog_poll(&jog, (uint16_t)now, &limits, raw);
    changes = before ^ motor_jog_phase(&jog);
    motor_jog_widths(&jog, next);
    for (i = 0; i < 4; ++i) {
        assert(next[i] <= MICRO_PWM_PEAK);
        if (widths[i] && !next[i])
            zero_at[i] = now;
        if (changes & (1u << i)) {
            assert(!widths[i] && !next[i]);
            assert(now - zero_at[i] >= MICRO_STEP_TICKS / 2u);
            sign_at[i] = now;
        }
        if (!widths[i] && next[i])
            assert(now - sign_at[i] >= MICRO_STEP_TICKS / 4u);
        widths[i] = next[i];
    }
}

static void wait_ms(unsigned ms, uint8_t pressed)
{
    const uint32_t end = now + ms * SAMPLE_TICKS;
    while (now < end) {
        uint32_t left = end - now;
        sample((uint16_t)(left < MICRO_POLL_TICKS ? left : MICRO_POLL_TICKS), pressed);
    }
}

static void reset(void)
{
    now = filtered_at = 65530;
    limits_reset(&limits);
    motor_jog_reset(&jog, (uint16_t)now);
    for (unsigned i = 0; i < 4; ++i) {
        widths[i] = 0;
        zero_at[i] = sign_at[i] = now;
    }
}

static unsigned pair(unsigned axis)
{
    return widths[2 * axis] || widths[2 * axis + 1];
}

static void start_gesture(uint8_t pressed)
{
    wait_ms(STABLE_SAMPLES, pressed);
    wait_ms(STABLE_SAMPLES, 0);
    assert(motor_jog_running(&jog) && !pair(0) && !pair(1));
}

static void check_sine(unsigned axis, uint8_t angle)
{
    const double radians = angle * 6.2831853071795864769 / 64.0;
    const double target[2] = {cos(radians), sin(radians)};
    uint8_t sign = motor_jog_phase(&jog);
    for (unsigned coil = 0; coil < 2; ++coil) {
        unsigned i = 2 * axis + coil;
        assert(fabs(widths[i] - fabs(target[coil]) * (MICRO_PWM_PERIOD * MOTOR_JOG_DUTY_PERCENT / 100u)) <= 1.0);
        if (widths[i])
            assert(!!(sign & (1u << i)) == (target[coil] > 0.0));
    }
}

static void check_travel(unsigned axis, unsigned contact)
{
    const uint32_t count = MOTOR_JOG_STEPS * (uint32_t)MOTOR_JOG_MICROSTEPS;
    const uint16_t intervals[] = {140, 228, 254, 176};
    unsigned axis_bit = 1u << axis;
    int angle_step = 16 / MOTOR_JOG_MICROSTEPS;
    if ((contact == 0) ^ !!(SWAP_ENDS_MASK & axis_bit) ^ !!(MOTOR_JOG_REVERSE_AXES & axis_bit))
        angle_step = -angle_step;
    uint8_t angle_before = 0;
    uint32_t first, end, steps = 0, i = 0;

    reset();
    wait_ms(STABLE_SAMPLES, 0);
    start_gesture((uint8_t)(1u << (axis * 2u + contact)));
    while (!pair(axis)) {
        assert(motor_jog_running(&jog));
        assert(i++ < (JOG_START_DELAY_MS + JOG_SETUP_MS + 1) * SAMPLE_TICKS / MICRO_POLL_TICKS);
        sample(MICRO_POLL_TICKS, 0);
    }
    assert(!pair(axis ^ 1u));
    check_sine(axis, 0);
    first = now + JOG_ALIGN_MS * SAMPLE_TICKS;
    end = first + count * MICRO_STEP_TICKS;

    do {
        sample(intervals[i++ & 3u], 0);
        assert(now <= end + MICRO_STEP_TICKS / 4u);
        assert(!pair(axis ^ 1u));
        uint8_t angle = jog.axes[axis].phase_index;
        if (angle != angle_before) {
            uint32_t deadline = first + steps * MICRO_STEP_TICKS;
            assert(now >= deadline && now - deadline <= MICRO_STEP_TICKS / 4u);
            assert(angle == ((angle_before + angle_step) & 63));
            check_sine(axis, angle);
            angle_before = angle;
            ++steps;
        }
    } while (motor_jog_running(&jog));
    assert(now >= end && steps == count && !pair(0) && !pair(1));
}

static void check_stop(unsigned input)
{
    unsigned axis = input / 2u;
    reset();
    wait_ms(STABLE_SAMPLES, 0);
    start_gesture(5u);
    wait_ms(JOG_START_DELAY_MS + JOG_SETUP_MS + JOG_ALIGN_MS + 2, 0);
    assert(pair(0) && pair(1) && !limits.active);
    sample(MICRO_POLL_TICKS, (uint8_t)(1u << input));
    assert(!pair(axis) && pair(axis ^ 1u) && !limits.active);
    wait_ms(100, (uint8_t)(1u << input));
    wait_ms(100, 0);
    assert(!pair(axis) && pair(axis ^ 1u));
}

static void check_late(void)
{
    reset();
    wait_ms(STABLE_SAMPLES, 0);
    start_gesture(1);
    wait_ms(JOG_START_DELAY_MS + JOG_SETUP_MS + JOG_ALIGN_MS, 0);
    assert(pair(0) && motor_jog_running(&jog));
    sample(2 * MICRO_STEP_TICKS, 0);
    assert(!pair(0) && !motor_jog_running(&jog));
}

static void check_late_crossing(void)
{
    reset();
    wait_ms(STABLE_SAMPLES, 0);
    start_gesture(1);
    wait_ms(JOG_START_DELAY_MS + JOG_SETUP_MS + JOG_ALIGN_MS, 0);
    while (jog.axes[0].phase_index != 16) {
        assert(motor_jog_running(&jog));
        sample(MICRO_POLL_TICKS, 0);
    }
    uint8_t phase = motor_jog_phase(&jog);
    assert(!widths[0]);
    sample(7u * MICRO_STEP_TICKS / 8u, 0);
    assert(motor_jog_phase(&jog) == (phase ^ 1u) && !widths[0]);
    sample(MICRO_STEP_TICKS / 4u - 1u, 0);
    assert(!widths[0]);
    sample(1, 0);
    assert(jog.axes[0].phase_index == 16 + 16 / MOTOR_JOG_MICROSTEPS && widths[0]);
}

int main(void)
{
    assert(MOTOR_JOG_MICROSTEPS == 16 && MOTOR_JOG_STEPS_PER_SECOND == 150 && MICRO_STEP_TICKS == 10000);
    assert(MOTOR_JOG_DUTY_PERCENT == 40 && MICRO_PWM_PERIOD == 300 && MICRO_PWM_PEAK == 210);
    for (unsigned input = 0; input < 4; ++input) {
        check_travel(input / 2u, input & 1u);
        check_stop(input);
    }
    check_late();
    check_late_crossing();
    printf("OK 1/%u microstep: %lu updates at %u Hz, sine/cosine, zero crossings, independent stops\n",
           (unsigned)MOTOR_JOG_MICROSTEPS, MOTOR_JOG_STEPS * (unsigned long)MOTOR_JOG_MICROSTEPS,
           (unsigned)MICRO_STEP_RATE);
    return 0;
}
