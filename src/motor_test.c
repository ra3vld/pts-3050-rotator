#include "motor_test.h"

enum { WAIT_CLEAR, WAIT_PRESS, WAIT_RELEASE, DISCHARGE, PHASE_SETUP, DRIVE };
#define START_SWITCH 0x01u /* XV1 K1, in connector order. */

/* Full-step sign patterns. Pan follows the reverse electrical sequence. */
static const uint8_t phase_sequence[] = {0x0fu, 0x06u, 0x00u, 0x09u};

static void set_stage(motor_test_t *test, uint8_t stage)
{
    test->elapsed = 0;
    test->stage = stage;
}

void motor_test_reset(motor_test_t *test, uint16_t now)
{
    set_stage(test, WAIT_CLEAR);
    test->last_tick = now;
    test->step = 0;
    test->phase_bits = 0;
}

uint8_t motor_test_running(const motor_test_t *test)
{
    return test->stage >= DISCHARGE;
}


motor_test_event_t motor_test_poll(motor_test_t *test, uint16_t now, const limits_t *limits)
{
    uint8_t raw_active = limits->raw ^ ACTIVE_LOW_MASK;
    uint8_t active = limits->active;
    uint8_t running = motor_test_running(test);
    test->elapsed += (uint16_t)(now - test->last_tick);
    test->last_tick = now;

    if (limits->valid != 15u || limits->conflict || (running && (raw_active | active))) {
        set_stage(test, WAIT_CLEAR);
        return running ? MOTOR_TEST_STOP_PWM : MOTOR_TEST_NO_CHANGE;
    }

    switch (test->stage) {
    case WAIT_CLEAR:
        if (!(raw_active | active))
            set_stage(test, WAIT_PRESS);
        break;
    case WAIT_PRESS:
    case WAIT_RELEASE:
        if ((raw_active | active) & (uint8_t)~START_SWITCH) {
            set_stage(test, WAIT_CLEAR);
        } else if (test->stage == WAIT_PRESS && raw_active == START_SWITCH && active == START_SWITCH) {
            set_stage(test, WAIT_RELEASE);
        } else if (test->stage == WAIT_RELEASE && !(raw_active | active)) {
            test->step = 0;
            set_stage(test, DISCHARGE);
        }
        break;
    case DISCHARGE:
        if (test->elapsed >= MOTOR_TEST_DISCHARGE_MS * SAMPLE_TICKS) {
            test->phase_bits = phase_sequence[test->step];
            set_stage(test, PHASE_SETUP);
            return MOTOR_TEST_SET_PHASE;
        }
        break;
    case PHASE_SETUP:
        if (test->elapsed >= MOTOR_TEST_SETUP_MS * SAMPLE_TICKS) {
            set_stage(test, DRIVE);
            return MOTOR_TEST_START_PWM;
        }
        break;
    case DRIVE:
        if (test->elapsed >= MOTOR_TEST_DRIVE_MS * SAMPLE_TICKS) {
            test->step = (test->step + 1u) & 3u;
            set_stage(test, DISCHARGE);
            return MOTOR_TEST_STOP_PWM;
        }
        break;
    }
    return MOTOR_TEST_NO_CHANGE;
}
