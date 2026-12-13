#ifndef PD_CONFIG_H
#define PD_CONFIG_H

/* Qualify the fast foreground paths on 8051. Host tests use plain pointers. */
#ifdef __SDCC_mcs51
#define PD_IDATA __idata
#define PD_DATA __data
#define PD_XDATA __xdata
#else
#define PD_IDATA
#define PD_DATA
#define PD_XDATA
#endif

/* Bench assumptions. SYSCLK is the effective clock AFTER the ISP/CLKDIV settings.
 * No oscillator programming, no automatic detection of the original protocol. */
#ifndef SYSCLK_HZ
#define SYSCLK_HZ 24000000UL
#endif
#ifndef UART_BAUD
#define UART_BAUD 9600UL
#endif
#define FRAME_8N1 0
#define FRAME_8E1 1
#define FRAME_8O1 2
#ifndef UART_FRAME
#define UART_FRAME FRAME_8N1
#endif

/* Only the separate, isolated bench build contains code to drive the bus. */
#ifndef BENCH_QUERY
#define BENCH_QUERY 0
#endif
/* Scope test with J9/J10 physically disconnected. */
#ifndef MOTOR_TEST
#define MOTOR_TEST 0
#endif
/* Independently jog either axis towards a selected limit. */
#ifndef MOTOR_JOG
#define MOTOR_JOG 0
#endif
#if (MOTOR_TEST != 0 && MOTOR_TEST != 1) || (MOTOR_JOG != 0 && MOTOR_JOG != 1)
#error Invalid motor profile
#endif
#define MOTOR_OUTPUTS (MOTOR_TEST || MOTOR_JOG)
#if (MOTOR_TEST + MOTOR_JOG + BENCH_QUERY) > 1
#error Select only one bench profile
#endif
#ifndef MOTOR_JOG_MICROSTEPS
#define MOTOR_JOG_MICROSTEPS 1u
#endif
#define MOTOR_JOG_MICROSTEP (MOTOR_JOG && MOTOR_JOG_MICROSTEPS > 1u)
#ifndef MOTOR_PANEL
#define MOTOR_PANEL 0
#endif
#ifndef PANEL_J6_ISOLATED
#define PANEL_J6_ISOLATED 0
#endif
#if (PANEL_J6_ISOLATED != 0 && PANEL_J6_ISOLATED != 1) || (PANEL_J6_ISOLATED && !MOTOR_PANEL)
#error Isolated J6 is an option of the motor panel only
#endif
#if MOTOR_PANEL && (!MOTOR_JOG_MICROSTEP || UART_FRAME != FRAME_8N1 || UART_BAUD != 9600UL)
#error The panel requires the microstep profile and UART1 at 9600 8N1
#endif
#if MOTOR_JOG
#if MOTOR_JOG_MICROSTEP
#if MOTOR_PANEL
#define MOTOR_JOG_STEPS_PER_SECOND 150u
#elif MOTOR_JOG_MICROSTEPS == 8
#define MOTOR_JOG_STEPS_PER_SECOND 300u
#else
#define MOTOR_JOG_STEPS_PER_SECOND 600u
#endif
#ifndef MOTOR_JOG_STEPS
#define MOTOR_JOG_STEPS 3200u
#endif
#else
#define MOTOR_JOG_STEPS_PER_SECOND 50u
#ifndef MOTOR_JOG_STEPS
#define MOTOR_JOG_STEPS 800u
#endif
#endif
#if MOTOR_PANEL
#define MOTOR_JOG_DUTY_LIMIT 70u
#elif MOTOR_JOG_MICROSTEPS == 8
#define MOTOR_JOG_DUTY_LIMIT 40u
#else
#define MOTOR_JOG_DUTY_LIMIT 30u
#endif
#ifndef MOTOR_JOG_DUTY_PERCENT
#if MOTOR_PANEL
#define MOTOR_JOG_DUTY_PERCENT 40u
#else
#define MOTOR_JOG_DUTY_PERCENT MOTOR_JOG_DUTY_LIMIT
#endif
#endif
/* Bits 0 and 1 invert the electrical direction of tilt and pan. */
#ifndef MOTOR_JOG_REVERSE_AXES
#define MOTOR_JOG_REVERSE_AXES 0x01u
#endif
#if MOTOR_JOG_MICROSTEPS != 1 && MOTOR_JOG_MICROSTEPS != 8 && MOTOR_JOG_MICROSTEPS != 16
#error Select full step, 1/8 or 1/16 microsteps
#endif
#if MOTOR_JOG_STEPS < 1 || MOTOR_JOG_STEPS > 65535UL / MOTOR_JOG_MICROSTEPS
#error Motor jog step count must fit in 16 bits
#endif
#if MOTOR_JOG_REVERSE_AXES > 3u
#error Invalid jog direction mask
#endif
/* This profile is used for measurements with the motors disconnected. */
#if MOTOR_JOG_DUTY_PERCENT < 1 || MOTOR_JOG_DUTY_PERCENT > MOTOR_JOG_DUTY_LIMIT
#error Motor jog duty exceeds the allowed range for this profile
#endif
#if MOTOR_JOG_MICROSTEP
/* A fixed falling edge and a one-byte rising compare bound the live PWM updates. */
#if MOTOR_PANEL
#define MICRO_PWM_DIVISOR 4UL
#else
#define MICRO_PWM_DIVISOR 2UL
#endif
#define MICRO_PWM_PERIOD (SYSCLK_HZ / (20000UL * MICRO_PWM_DIVISOR))
#if MOTOR_PANEL
#define MICRO_PWM_PEAK (MICRO_PWM_PERIOD * MOTOR_JOG_DUTY_LIMIT / 100UL)
#else
#define MICRO_PWM_PEAK (MICRO_PWM_PERIOD * MOTOR_JOG_DUTY_PERCENT / 100UL)
#endif
#define MICRO_STEP_RATE (MOTOR_JOG_STEPS_PER_SECOND * MOTOR_JOG_MICROSTEPS)
#define MICRO_STEP_TICKS (T0_CLOCK_HZ / MICRO_STEP_RATE)
#define MICRO_POLL_TICKS ((T0_CLOCK_HZ + 199999UL) / 200000UL)
#if MOTOR_PANEL
#define PANEL_MAX_SPEED 300u
#define PANEL_MAX_TRAVEL 65000u /* Full-step equivalents received over UART. */
#endif
#if SYSCLK_HZ % (20000UL * MICRO_PWM_DIVISOR) || MICRO_PWM_PEAK < 1 || MICRO_PWM_PEAK >= 255
#error Select a clock and duty with an exact 20 kHz period and one-byte compares
#endif
#endif
#endif

/* Bits 0..3 = tilt K1, tilt K2, pan K1, pan K2. No internal pull-ups. */
#ifndef ACTIVE_LOW_MASK
#if MOTOR_JOG
#define ACTIVE_LOW_MASK 0x00u
#else
#define ACTIVE_LOW_MASK 0x0fu
#endif
#endif
/* Bits 0..1 = tilt, pan. Set to assign K2 instead of K1 to the negative end. */
#ifndef SWAP_ENDS_MASK
#define SWAP_ENDS_MASK  0x00u
#endif
#define STABLE_SAMPLES  5u

/* LED1 polarity is a board assumption pending a measurement. */
#ifndef LED_ACTIVE_LOW
#define LED_ACTIVE_LOW 1
#endif

#if (ACTIVE_LOW_MASK > 15) || (SWAP_ENDS_MASK > 3) || (STABLE_SAMPLES < 1) || (STABLE_SAMPLES > 255)
#error Invalid limit settings
#endif
#if (BENCH_QUERY != 0 && BENCH_QUERY != 1) || (UART_FRAME < 0 || UART_FRAME > 2)
#error Invalid bench or UART configuration
#endif
#if LED_ACTIVE_LOW != 0 && LED_ACTIVE_LOW != 1
#error Invalid LED1 polarity
#endif
#if SYSCLK_HZ < 4000000UL || SYSCLK_HZ > 35000000UL || UART_BAUD < 1200 || UART_BAUD > 19200
#error Outside the polling profile
#endif

/* UART1 from T2, 1T. Keep only exact dividers in this diagnostic. */
#define T2_DIVISOR (SYSCLK_HZ / (4UL * UART_BAUD))
#define T2_RELOAD (65536UL - T2_DIVISOR)
#if SYSCLK_HZ % (4UL * UART_BAUD) != 0 || T2_DIVISOR < 1 || T2_DIVISOR > 65535UL
#error Choose an exact Timer 2 baud rate
#endif

/* Use the 1T clock for an exact microstep period. The other profiles use 12T. */
#if MOTOR_JOG_MICROSTEP
#define T0_DIVISOR 1UL
#else
#define T0_DIVISOR 12UL
#endif
#define T0_CLOCK_HZ (SYSCLK_HZ / T0_DIVISOR)
#if MOTOR_JOG_MICROSTEP && (T0_CLOCK_HZ % MICRO_STEP_RATE || MICRO_STEP_TICKS > 32767UL)
#error Select a clock with an exact microstep period that fits Timer 0
#endif

/* Round up. A line guard also allows one tick against start quantization. */
#define SAMPLE_TICKS ((SYSCLK_HZ + 1000UL * T0_DIVISOR - 1UL) / (1000UL * T0_DIVISOR))
#define BIT_GUARD_TICKS ((4UL * T2_DIVISOR + T0_DIVISOR - 1UL) / T0_DIVISOR + 1UL)
#define TX_TIMEOUT_TICKS (14UL * BIT_GUARD_TICKS)
/* A continuous 8E1 stream at 1200 baud needs over 9 ms per byte. */
#if 5UL * SAMPLE_TICKS > TX_TIMEOUT_TICKS
#define QUERY_IDLE_TICKS (5UL * SAMPLE_TICKS)
#else
#define QUERY_IDLE_TICKS TX_TIMEOUT_TICKS
#endif
#if BENCH_QUERY && TX_TIMEOUT_TICKS > 65535UL
#error Timer 0 interval too long
#endif
#endif
