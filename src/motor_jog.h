#ifndef PD_MOTOR_JOG_H
#define PD_MOTOR_JOG_H

#include "config.h"
#include "limits.h"

enum {
    JOG_START_DELAY_MS = 200,
    JOG_ALIGN_MS = 250,
    JOG_STEP_MS = 1000u / MOTOR_JOG_STEPS_PER_SECOND,
    JOG_DECAY_MS = 14,
    JOG_SETUP_MS = 3,
    JOG_RESTORE_MS = JOG_DECAY_MS + JOG_SETUP_MS,
    JOG_LATE_MS = 2
};

typedef struct {
    uint32_t elapsed;
#if MOTOR_PANEL
    uint32_t remaining;
    uint8_t index;
    uint8_t release_limit;
#else
    uint16_t remaining;
#endif
    uint8_t stage;
    uint8_t trigger;
    uint8_t backwards;
    uint8_t phase_index;
#if MOTOR_JOG_MICROSTEP
    uint32_t blank_at;
    uint8_t phase_bits;
    uint8_t width[2];
#else
    uint8_t next_index;
    uint8_t pwm;
#endif
} jog_axis_t;

typedef struct {
    jog_axis_t axes[2];
    uint16_t last_tick;
} motor_jog_t;

void motor_jog_reset(PD_IDATA motor_jog_t *jog, uint16_t now);
void motor_jog_poll(PD_IDATA motor_jog_t *jog, uint16_t now, const PD_DATA limits_t *limits, uint8_t raw);
uint8_t motor_jog_phase(const PD_IDATA motor_jog_t *jog);
#if MOTOR_JOG_MICROSTEP
void motor_jog_widths(const PD_IDATA motor_jog_t *jog, PD_IDATA uint8_t *widths);
#else
uint8_t motor_jog_pwm(const PD_IDATA motor_jog_t *jog);
#endif
uint8_t motor_jog_running(const PD_IDATA motor_jog_t *jog);

#if MOTOR_PANEL
enum { JOG_OK, JOG_BAD_VALUE, JOG_BUSY, JOG_LIMIT };
enum { JOG_END_NONE, JOG_END_DONE, JOG_END_LIMIT, JOG_END_TIMING, JOG_END_LINK, JOG_END_COMMAND, JOG_END_INPUTS };
typedef struct {
    uint32_t sent;
    uint32_t total;
    uint8_t reason;
    uint8_t contacts;
} jog_report_t;
typedef struct {
    uint16_t speed;
    uint16_t click_steps;
    uint8_t division;
    uint8_t duty;
} jog_settings_t;
extern PD_IDATA jog_settings_t jog_settings;
uint8_t motor_jog_configure(PD_IDATA motor_jog_t *jog, uint16_t division, uint16_t speed,
                            uint16_t duty, uint16_t click_steps);
uint8_t motor_jog_start(PD_IDATA motor_jog_t *jog, const PD_DATA limits_t *limits,
                        uint8_t raw, uint16_t axis, uint16_t contact, uint16_t full_steps);
void motor_jog_stop(PD_IDATA motor_jog_t *jog, uint8_t mask, uint8_t reason);
uint8_t motor_jog_running_mask(const PD_IDATA motor_jog_t *jog);
const PD_XDATA jog_report_t *motor_jog_report(uint8_t index);
/* Signed two's-complement displacement in sixteenths of a full step. */
uint32_t motor_jog_position(const PD_IDATA motor_jog_t *jog, uint8_t index);
uint8_t motor_jog_zero_position(const PD_IDATA motor_jog_t *jog, uint16_t index);
#endif

#endif
