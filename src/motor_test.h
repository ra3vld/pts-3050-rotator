#ifndef PD_MOTOR_TEST_H
#define PD_MOTOR_TEST_H

#include "config.h"
#include "limits.h"

enum {
    MOTOR_TEST_DISCHARGE_MS = 200,
    MOTOR_TEST_SETUP_MS = 20,
    MOTOR_TEST_DRIVE_MS = 500,
};

typedef enum {
    MOTOR_TEST_NO_CHANGE,
    MOTOR_TEST_SET_PHASE,
    MOTOR_TEST_START_PWM,
    MOTOR_TEST_STOP_PWM,
} motor_test_event_t;

typedef struct {
    uint32_t elapsed;
    uint16_t last_tick;
    uint8_t stage;
    uint8_t step;
    uint8_t phase_bits; /* Bits 0..3 are PHASE1..4. */
} motor_test_t;

void motor_test_reset(motor_test_t *test, uint16_t now);
motor_test_event_t motor_test_poll(motor_test_t *test, uint16_t now, const limits_t *limits);
uint8_t motor_test_running(const motor_test_t *test);

#endif
