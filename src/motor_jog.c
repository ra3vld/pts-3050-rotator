#include "motor_jog.h"

enum {
    WAIT_CLEAR, WAIT_PRESS, WAIT_RELEASE, START_DELAY, ALIGN, DRIVE,
#if MOTOR_JOG_MICROSTEP
    ALIGN_SETUP, ZERO_CROSS, ZERO_SETUP
#else
    DECAY, SETUP
#endif
};
#if MOTOR_JOG_MICROSTEPS == 1
static const uint8_t phases[] = {3, 2, 0, 1};
#endif

/* Finish and restart each step on the same timebase. */
#define JOG_TICKS(ms) ((T0_CLOCK_HZ / 1000UL) * (ms) + ((T0_CLOCK_HZ % 1000UL) * (ms)) / 1000UL)
#if MOTOR_JOG_MICROSTEP
#if MOTOR_PANEL
PD_IDATA jog_settings_t jog_settings;
static PD_XDATA uint32_t planned_steps[2];
static PD_XDATA jog_report_t last_report[2];
static PD_XDATA uint32_t stopped_position[2];
static PD_DATA uint32_t step_period, phase_at, discharge_ticks, setup_ticks, phase_deadline;
static PD_DATA uint8_t phase_increment;
#define STEP_PERIOD step_period
#define MICRO_MAX_LATE discharge_ticks
#define MICRO_BLANK setup_ticks
#define MICRO_PHASE_AT phase_at
#define MICRO_DISCHARGE discharge_ticks
#define MICRO_PHASE_DEADLINE phase_deadline
#define JOG_DIVISION jog_settings.division
#define JOG_CLICK_STEPS jog_settings.click_steps
#else
#define STEP_PERIOD MICRO_STEP_TICKS
#define MICRO_MAX_LATE (STEP_PERIOD / 2u)
#define MICRO_BLANK (STEP_PERIOD / 4u)
#if MOTOR_JOG_MICROSTEPS == 8
/* Reserve two thirds of the zero duty slot for VREF to fall. */
#define MICRO_PHASE_AT (2u * MICRO_STEP_TICKS / 3u)
#define MICRO_DISCHARGE (MICRO_STEP_TICKS / 2u)
#else
#define MICRO_PHASE_AT (MICRO_STEP_TICKS / 2u)
#define MICRO_DISCHARGE MICRO_BLANK
#endif
#define MICRO_PHASE_DEADLINE (STEP_PERIOD + MICRO_MAX_LATE - MICRO_BLANK)
#endif
#endif
#ifndef JOG_DIVISION
#define JOG_DIVISION MOTOR_JOG_MICROSTEPS
#endif
#ifndef JOG_CLICK_STEPS
#define JOG_CLICK_STEPS MOTOR_JOG_STEPS
#endif

static void stop_axis(PD_IDATA jog_axis_t *axis)
{
    axis->stage = WAIT_CLEAR;
    axis->elapsed = 0;
#if MOTOR_PANEL
    axis->release_limit = 0;
#endif
#if MOTOR_JOG_MICROSTEP
    axis->width[0] = axis->width[1] = 0;
#else
    axis->pwm = 0;
#endif
    axis->remaining = 0;
}

#if MOTOR_PANEL
static uint32_t position_after(uint32_t origin, uint32_t updates, const PD_IDATA jog_axis_t *axis)
{
    /* Apply the electrical direction mapping in reverse to make K2 positive. */
    uint8_t reversed = ((SWAP_ENDS_MASK ^ MOTOR_JOG_REVERSE_AXES) >> axis->index) & 1u;
    uint32_t distance = updates * phase_increment;
    return (axis->backwards ^ reversed) ? origin - distance : origin + distance;
}

static void finish_axis(PD_IDATA jog_axis_t *axis, uint8_t reason, uint8_t contacts)
{
    if (axis->stage >= START_DELAY) {
        uint8_t index = axis->index;
        uint32_t sent = planned_steps[index] - axis->remaining;
        last_report[index].total = planned_steps[index];
        last_report[index].sent = sent;
        last_report[index].reason = reason;
        last_report[index].contacts = contacts;
        stopped_position[index] = position_after(stopped_position[index], sent, axis);
    }
    stop_axis(axis);
}

const PD_XDATA jog_report_t *motor_jog_report(uint8_t index)
{
    return &last_report[index];
}

uint32_t motor_jog_position(const PD_IDATA motor_jog_t *jog, uint8_t index)
{
    const PD_IDATA jog_axis_t *axis = &jog->axes[index];
    uint32_t origin = stopped_position[index];
    if (axis->stage >= START_DELAY)
        return position_after(origin, planned_steps[index] - axis->remaining, axis);
    return origin;
}

uint8_t motor_jog_zero_position(const PD_IDATA motor_jog_t *jog, uint16_t index)
{
    if (index > 1u)
        return JOG_BAD_VALUE;
    if (jog->axes[index].stage >= START_DELAY)
        return JOG_BUSY;
    stopped_position[index] = 0;
    return JOG_OK;
}
#else
#define finish_axis(axis, reason, contacts) stop_axis(axis)
#endif

void motor_jog_reset(PD_IDATA motor_jog_t *jog, uint16_t now)
{
    uint8_t i;
    jog->last_tick = now;
    for (i = 0; i < 2; ++i) {
        PD_IDATA jog_axis_t *axis = &jog->axes[i];
        stop_axis(axis);
#if MOTOR_PANEL
        axis->index = i;
        stopped_position[i] = 0;
        last_report[i].total = last_report[i].sent = 0;
        last_report[i].reason = JOG_END_NONE;
        last_report[i].contacts = 0;
#endif
        axis->trigger = 0;
        axis->backwards = 0;
#if MOTOR_JOG_MICROSTEP
        axis->phase_bits = axis->phase_index = 0;
#else
        axis->phase_index = axis->next_index = 2; /* Match the board's low GPIO latches. */
#endif
    }
#if MOTOR_PANEL
    motor_jog_configure(jog, MOTOR_JOG_MICROSTEPS, MOTOR_JOG_STEPS_PER_SECOND,
                        MOTOR_JOG_DUTY_PERCENT, MOTOR_JOG_STEPS);
#endif
}

#if MOTOR_JOG_MICROSTEP
/* Absolute sine across one half-cycle, rounded to PWM ticks. */
#if MOTOR_PANEL
#define LEVEL(q10) (q10)
static const uint16_t sine_q10[] = {
#else
#define LEVEL(q10) ((MICRO_PWM_PEAK * (q10) + 512UL) / 1024UL)
static const uint8_t sine_width[] = {
#endif
    LEVEL(0), LEVEL(100), LEVEL(200), LEVEL(297), LEVEL(392), LEVEL(483),
    LEVEL(569), LEVEL(650), LEVEL(724), LEVEL(792), LEVEL(851), LEVEL(903),
    LEVEL(946), LEVEL(980), LEVEL(1004), LEVEL(1019), LEVEL(1024),
    LEVEL(1019), LEVEL(1004), LEVEL(980), LEVEL(946), LEVEL(903), LEVEL(851),
    LEVEL(792), LEVEL(724), LEVEL(650), LEVEL(569), LEVEL(483), LEVEL(392),
    LEVEL(297), LEVEL(200), LEVEL(100)
};

#if MOTOR_PANEL
static PD_IDATA uint8_t sine_width[32];

uint8_t motor_jog_configure(PD_IDATA motor_jog_t *jog, uint16_t division, uint16_t speed,
                            uint16_t duty, uint16_t click_steps)
{
    uint8_t i;
    uint16_t peak;
    if (!division || division > 16u || (division & (division - 1u)) ||
        !speed || speed > PANEL_MAX_SPEED || !duty || duty > MOTOR_JOG_DUTY_LIMIT ||
        click_steps > PANEL_MAX_TRAVEL)
        return JOG_BAD_VALUE;
    if (motor_jog_running(jog))
        return JOG_BUSY;

    step_period = T0_CLOCK_HZ / (speed * division);
    phase_at = step_period * 2u / 3u;
    discharge_ticks = step_period / 2u;
    setup_ticks = step_period / 4u;
    phase_deadline = step_period + discharge_ticks - setup_ticks;
    phase_increment = 16u / division;
    jog_settings.speed = speed;
    jog_settings.division = (uint8_t)division;
    jog_settings.duty = (uint8_t)duty;
    if (jog_settings.click_steps != click_steps) {
        /* Require a fresh press after changing the local travel. */
        stop_axis(&jog->axes[0]);
        stop_axis(&jog->axes[1]);
        jog_settings.click_steps = click_steps;
    }
    peak = (uint16_t)(MICRO_PWM_PERIOD * duty / 100u);
    for (i = 0; i < sizeof(sine_width); ++i)
        sine_width[i] = (uint8_t)(((uint32_t)peak * sine_q10[i] + 512u) / 1024u);
    /* Start the next alignment at an angle representable by the new division. */
    jog->axes[0].phase_index = jog->axes[1].phase_index = 0;
    return JOG_OK;
}
#endif

static uint8_t phase_signs(uint8_t angle, uint8_t signs)
{
    uint8_t cosine = angle + 16u;
    /* Keep the existing polarity of a winding at its zero setpoint. */
    if (cosine & 31u)
        signs = (signs & 2u) | ((cosine & 32u) ? 0u : 1u);
    if (angle & 31u)
        signs = (signs & 1u) | ((angle & 32u) ? 0u : 2u);
    return signs;
}

static inline uint8_t next_angle(const PD_IDATA jog_axis_t *axis)
{
    /* The sine table uses 16 indices per full step. */
#if MOTOR_PANEL
    const uint8_t increment = phase_increment;
#else
    const uint8_t increment = 16u / MOTOR_JOG_MICROSTEPS;
#endif
    return (axis->phase_index + (axis->backwards ? 64u - increment : increment)) & 63u;
}

static void set_widths(PD_IDATA jog_axis_t *axis)
{
    uint8_t angle = axis->phase_index;
    axis->width[0] = sine_width[(angle + 16u) & 31u];
    axis->width[1] = sine_width[angle & 31u];
}

static void begin_microstep(PD_IDATA jog_axis_t *axis, uint32_t deadline)
{
    uint8_t angle = next_angle(axis);
    axis->elapsed -= deadline;
    if (axis->elapsed > MICRO_MAX_LATE) {
        finish_axis(axis, JOG_END_TIMING, 0);
        return;
    }

    axis->phase_index = angle;
    --axis->remaining;
    set_widths(axis);
    axis->stage = DRIVE;

    if (axis->remaining && !(angle & 15u) &&
        phase_signs(next_angle(axis), axis->phase_bits) != axis->phase_bits) {
        /* Change the polarity during the zero-duty slot. */
        axis->blank_at = axis->elapsed;
        axis->stage = ZERO_CROSS;
    }
}
#else
static void begin_step(PD_IDATA jog_axis_t *axis, uint32_t deadline)
{
    if (axis->elapsed - deadline >= JOG_TICKS(JOG_LATE_MS)) {
        stop_axis(axis);
        return;
    }
    axis->next_index = (axis->phase_index + (axis->backwards ? 3u : 1u)) & 3u;
    axis->pwm = 3u ^ (phases[axis->phase_index] ^ phases[axis->next_index]);
    axis->elapsed -= deadline; /* Carry polling jitter without accumulating drift. */
    axis->stage = DECAY;
}
#endif

static void start_axis(PD_IDATA jog_axis_t *axis, uint16_t full_steps)
{
    axis->elapsed = 0;
    axis->remaining = (uint32_t)full_steps * JOG_DIVISION;
#if MOTOR_PANEL
    planned_steps[axis->index] = axis->remaining;
#endif
    axis->stage = START_DELAY;
}

#if MOTOR_PANEL
static inline uint8_t stop_contacts(PD_IDATA jog_axis_t *axis, const PD_DATA limits_t *limits,
                                    uint8_t index, uint8_t pressed)
{
    uint8_t held = axis->release_limit;
    /* Only the contact held at an explicit move's start may clear as we leave it. */
    if (held) {
        if (!((limits->active >> (index << 1)) & held))
            axis->release_limit = 0;
        else if (pressed == held)
            return 0;
    }
    return pressed;
}
#else
#define stop_contacts(axis, limits, index, pressed) (pressed)
#endif

static void poll_axis(PD_IDATA jog_axis_t *axis, uint16_t delta, const PD_DATA limits_t *limits,
                      uint8_t index, uint8_t raw)
{
#if MOTOR_JOG_MICROSTEP
    if (axis->stage == DRIVE || axis->stage >= ZERO_CROSS) {
        if (stop_contacts(axis, limits, index, raw)) {
            finish_axis(axis, JOG_END_LIMIT, raw);
            return;
        }
        axis->elapsed += delta;
        if (axis->stage == ZERO_CROSS) {
            /* Use the actual poll stamps for the holds and keep the next nominal step. */
            if (axis->elapsed > MICRO_PHASE_DEADLINE) {
                finish_axis(axis, JOG_END_TIMING, 0);
            } else if (axis->elapsed >= MICRO_PHASE_AT && axis->elapsed - axis->blank_at >= MICRO_DISCHARGE) {
                axis->phase_bits = phase_signs(next_angle(axis), axis->phase_bits);
                axis->blank_at = axis->elapsed;
                axis->stage = ZERO_SETUP;
            }
        } else if (axis->elapsed >= STEP_PERIOD &&
                   (axis->stage == DRIVE || axis->elapsed - axis->blank_at >= MICRO_BLANK)) {
            if (axis->remaining)
                begin_microstep(axis, STEP_PERIOD);
            else
                finish_axis(axis, JOG_END_DONE, 0);
        }
        return;
    }
#endif
    uint8_t shift = index << 1;
    uint8_t active = (limits->active >> shift) & 3u;
    uint8_t pressed = raw | active;
    uint8_t clear = !pressed && limits->count[shift] == STABLE_SAMPLES &&
                    limits->count[shift + 1u] == STABLE_SAMPLES;

    /* Never wait for debouncing to stop a running axis. */
    if (pressed == 3u || (axis->stage >= START_DELAY && stop_contacts(axis, limits, index, pressed))) {
        finish_axis(axis, JOG_END_LIMIT, pressed);
        return;
    }
    if (((limits->valid >> shift) & 3u) != 3u) {
        finish_axis(axis, JOG_END_INPUTS, 0);
        return;
    }
    if (axis->stage >= START_DELAY)
        axis->elapsed += delta;

    switch (axis->stage) {
    case WAIT_CLEAR:
        if (clear)
            axis->stage = WAIT_PRESS;
        break;
    case WAIT_PRESS:
        if (active && raw == active && JOG_CLICK_STEPS) {
            uint8_t end = (limits->ends >> shift) & 3u;
            uint8_t reversed = (MOTOR_JOG_REVERSE_AXES >> index) & 1u;
            axis->trigger = active;
            axis->backwards = (end == 1u) ^ reversed;
            axis->stage = WAIT_RELEASE;
        }
        break;
    case WAIT_RELEASE:
        if (pressed & (uint8_t)~axis->trigger) {
            stop_axis(axis);
        } else if (clear) {
            start_axis(axis, JOG_CLICK_STEPS);
        }
        break;
    case START_DELAY:
        if (axis->elapsed >= JOG_TICKS(JOG_START_DELAY_MS)) {
#if MOTOR_JOG_MICROSTEP
            /* Both outputs have been low throughout the startup delay. */
            axis->phase_bits = phase_signs(axis->phase_index, axis->phase_bits);
            axis->phase_bits = phase_signs(next_angle(axis), axis->phase_bits);
            axis->elapsed = 0;
            axis->stage = ALIGN_SETUP;
#else
            axis->pwm = 3;
            axis->elapsed = 0;
            axis->stage = ALIGN;
#endif
        }
        break;
#if MOTOR_JOG_MICROSTEP
    case ALIGN_SETUP:
        if (axis->elapsed >= JOG_TICKS(JOG_SETUP_MS)) {
            set_widths(axis);
            axis->elapsed = 0;
            axis->stage = ALIGN;
        }
        break;
#endif
    case ALIGN:
#if MOTOR_JOG_MICROSTEP
        if (axis->elapsed >= JOG_TICKS(JOG_ALIGN_MS))
            begin_microstep(axis, JOG_TICKS(JOG_ALIGN_MS));
#else
        if (axis->elapsed >= JOG_TICKS(JOG_ALIGN_MS))
            begin_step(axis, JOG_TICKS(JOG_ALIGN_MS));
#endif
        break;
#if MOTOR_JOG_MICROSTEPS == 1
    case DECAY:
        if (axis->elapsed >= JOG_TICKS(JOG_DECAY_MS + JOG_LATE_MS)) {
            stop_axis(axis);
        } else if (axis->elapsed >= JOG_TICKS(JOG_DECAY_MS)) {
            axis->phase_index = axis->next_index;
            --axis->remaining;
            axis->stage = SETUP;
        }
        break;
    case SETUP:
        if (axis->elapsed >= JOG_TICKS(JOG_RESTORE_MS + JOG_LATE_MS)) {
            stop_axis(axis);
        } else if (axis->elapsed >= JOG_TICKS(JOG_RESTORE_MS)) {
            axis->pwm = 3;
            axis->stage = DRIVE;
        }
        break;
    case DRIVE:
        if (axis->elapsed >= JOG_TICKS(JOG_STEP_MS)) {
            if (axis->remaining)
                begin_step(axis, JOG_TICKS(JOG_STEP_MS));
            else
                stop_axis(axis);
        }
        break;
#endif
    }
}

void motor_jog_poll(PD_IDATA motor_jog_t *jog, uint16_t now, const PD_DATA limits_t *limits, uint8_t raw)
{
    uint16_t delta = (uint16_t)(now - jog->last_tick);
    uint8_t pressed = raw ^ ACTIVE_LOW_MASK;
    jog->last_tick = now;
    poll_axis(&jog->axes[0], delta, limits, 0, pressed & 3u);
    poll_axis(&jog->axes[1], delta, limits, 1, (pressed >> 2) & 3u);
}

#if MOTOR_PANEL
uint8_t motor_jog_start(PD_IDATA motor_jog_t *jog, const PD_DATA limits_t *limits,
                        uint8_t raw, uint16_t index, uint16_t contact, uint16_t full_steps)
{
    PD_IDATA jog_axis_t *axis;
    uint8_t shift, pair, active, sampled;
    if (index > 1u || contact < 1u || contact > 2u || !full_steps || full_steps > PANEL_MAX_TRAVEL)
        return JOG_BAD_VALUE;
    axis = &jog->axes[index];
    if (axis->stage >= START_DELAY)
        return JOG_BUSY;
    shift = (uint8_t)(index * 2u);
    pair = (uint8_t)(3u << shift);
    active = (limits->active >> shift) & 3u;
    sampled = ((raw ^ ACTIVE_LOW_MASK) >> shift) & 3u;
    if ((limits->valid & pair) != pair || sampled != active || (active & contact) ||
        limits->count[shift] != STABLE_SAMPLES || limits->count[shift + 1u] != STABLE_SAMPLES)
        return JOG_LIMIT;
    axis->backwards = (contact == 1u) ^ (((SWAP_ENDS_MASK ^ MOTOR_JOG_REVERSE_AXES) >> index) & 1u);
    axis->release_limit = active;
    start_axis(axis, full_steps);
    return JOG_OK;
}

void motor_jog_stop(PD_IDATA motor_jog_t *jog, uint8_t mask, uint8_t reason)
{
    if (mask & 1u)
        finish_axis(&jog->axes[0], reason, 0);
    if (mask & 2u)
        finish_axis(&jog->axes[1], reason, 0);
}

uint8_t motor_jog_running_mask(const PD_IDATA motor_jog_t *jog)
{
    return (jog->axes[0].stage >= START_DELAY) | ((jog->axes[1].stage >= START_DELAY) << 1);
}
#endif

uint8_t motor_jog_phase(const PD_IDATA motor_jog_t *jog)
{
#if MOTOR_JOG_MICROSTEP
    return jog->axes[0].phase_bits | (jog->axes[1].phase_bits << 2);
#else
    return phases[jog->axes[0].phase_index] | (phases[jog->axes[1].phase_index] << 2);
#endif
}

#if MOTOR_JOG_MICROSTEP
void motor_jog_widths(const PD_IDATA motor_jog_t *jog, PD_IDATA uint8_t *widths)
{
    widths[0] = jog->axes[0].width[0];
    widths[1] = jog->axes[0].width[1];
    widths[2] = jog->axes[1].width[0];
    widths[3] = jog->axes[1].width[1];
}
#else
uint8_t motor_jog_pwm(const PD_IDATA motor_jog_t *jog)
{
    return jog->axes[0].pwm | (jog->axes[1].pwm << 2);
}
#endif

uint8_t motor_jog_running(const PD_IDATA motor_jog_t *jog)
{
    return jog->axes[0].stage >= START_DELAY || jog->axes[1].stage >= START_DELAY;
}
