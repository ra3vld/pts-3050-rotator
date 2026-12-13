#ifndef PD_BOARD_H
#define PD_BOARD_H

#include <stdint.h>
#include "config.h"

void board_init(void);
#ifdef PD_CONTROL
void board_direction(uint8_t tx);
void board_power_init(void);
uint8_t board_power_fail(void);
void board_power_loads_off(void);
void board_u6_scl(uint8_t release);
void board_u6_sda(uint8_t release);
uint8_t board_u6_read_scl(void);
uint8_t board_u6_read_sda(void);
#endif
uint16_t board_ticks(void);
uint8_t board_limits(void);
void board_led_set(uint8_t on);
/* Low 8 data bits plus optional ninth bit. -1 when RI is clear. */
int16_t board_read(void);

#if MOTOR_OUTPUTS
void board_motor_init(void);
void board_motor_set_phase(uint8_t bits);
#endif
#if MOTOR_TEST
void board_motor_start_pwm(void);
void board_motor_stop_pwm(void);
#endif
#if MOTOR_JOG
#if MOTOR_JOG_MICROSTEP
uint8_t board_motor_apply_microstep(uint8_t phase, const PD_IDATA uint8_t *widths);
#else
void board_motor_set_pwm_mask(uint8_t mask);
#endif
#endif

#if BENCH_QUERY
void board_transmit(void);
void board_listen(void);
#endif
#if BENCH_QUERY || MOTOR_PANEL
void board_write(uint16_t word);
uint8_t board_take_ti(void);
#endif
#if MOTOR_PANEL || defined(PD_CONTROL)
/* Mode 0 leaves the tentative relay pin high impedance. */
void board_relay_configure(uint8_t mode);
void board_relay_write(uint8_t mode, uint8_t on);
#endif
#endif
