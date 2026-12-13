/* STC8G2K64S4, LQFP48. The only translation unit with GPIO/SFR access.
 * STC8G manual 2023-02-16, chapters 3, 9, 12, 13. See docs/hardware-review.md. */
#include "board.h"

__sfr __at (0x80) P0;
__sfr __at (0x93) P0M1;
__sfr __at (0x94) P0M0;
__sfr __at (0xb1) P3M1;
__sfr __at (0xb2) P3M0;
__sfr __at (0xa2) P_SW1;
__sfr __at (0x89) TMOD;
__sfr __at (0x8a) TL0;
__sfr __at (0x8c) TH0;
__sfr __at (0x8e) AUXR;
__sfr __at (0x8f) INTCLKO;
__sfr __at (0xd6) T2H;
__sfr __at (0xd7) T2L;
__sfr __at (0x98) SCON;
__sfr __at (0x99) SBUF;
__sfr __at (0xc9) P5M1;
__sfr __at (0xca) P5M0;

__sbit __at (0x8c) TR0;   /* TCON.4, bit addresses differ from byte SFRs */
__sbit __at (0x98) RI;
__sbit __at (0x99) TI;
__sbit __at (0x9a) RB8;
__sbit __at (0x9b) TB8;
__sbit __at (0x9c) REN;
__sbit __at (0xb1) TXD1;
__sbit __at (0xb2) DIR485; /* U13.21 P3.2 -> U5 DE + /RE, assumed active high */
__sbit __at (0xcc) LED1;   /* P5.4, U13.14. ISP config on this board uses GPIO. */

#define LIMIT_PINS  0x1eu /* U13.44..47, P0.1..4 */
#define RX_PIN      0x01u /* U13.19 */
#define TX_PIN      0x02u /* U13.20 */
#define DIR_PIN     0x04u
#define LED_PIN     0x10u
#define T2_RUN      0x10u
#define T2_COUNTER  0x08u
#define T2_1T       0x04u
#define S1_T2       0x01u
#define T0_1T       0x80u

void board_init(void)
{
    /* Preload the low latch before enabling output. Never write a port byte.
     * Motor pins, AUX, SCL/SDA and P3.5/6 remain untouched. */
    DIR485 = 0;
    P3M0 |= DIR_PIN;
    P3M1 &= (uint8_t)~DIR_PIN;

    board_led_set(0);
    P5M0 |= LED_PIN;
    P5M1 &= (uint8_t)~LED_PIN;

    P0M1 |= LIMIT_PINS;
    P0M0 &= (uint8_t)~LIMIT_PINS;
    P_SW1 &= 0x3fu; /* UART1 route 00, not the one sharing PWM37 */
    TXD1 = 1;       /* Idle, quasi-bidirectional as on ISP reset. */
    P3M0 &= (uint8_t)~(RX_PIN | TX_PIN);
    P3M1 = (P3M1 | RX_PIN) & (uint8_t)~TX_PIN;

    TR0 = 0;
    INTCLKO &= (uint8_t)~0x05u; /* No T0/T2 clock outputs on P3.5/P1.3. */
    AUXR &= (uint8_t)~(T0_1T | T2_RUN | T2_COUNTER);
#if T0_DIVISOR == 1
    AUXR |= T0_1T;
#endif
    TMOD = (TMOD & 0xf0u) | 0x01u;
    TL0 = 0;
    TH0 = 0;
    TR0 = 1;

    AUXR |= T2_1T | S1_T2;
    T2L = (uint8_t)T2_RELOAD;
    T2H = (uint8_t)(T2_RELOAD >> 8);
    AUXR |= T2_RUN;
#if UART_FRAME == FRAME_8N1
    SCON = 0x50u; /* Mode 1, REN */
#else
    SCON = 0xd0u; /* Mode 3, REN, bit 9 carries parity */
#endif
#if PANEL_J6_ISOLATED
    /* U5 RO shares RXD with J6. With /RE and DE tied, freeing RXD also
     * enables the A/B driver. Use this image with the A/B pair unplugged. */
    DIR485 = 1;
#endif
}

uint16_t board_ticks(void)
{
    uint8_t hi, lo;
    do {
        hi = TH0;
        lo = TL0;
    } while (TH0 != hi);
    return ((uint16_t)hi << 8) | lo;
}

uint8_t board_limits(void)
{
    return (P0 & LIMIT_PINS) >> 1;
}

#if MOTOR_OUTPUTS
/* STC8G Enhanced PWM, manual chapter 18. XFR are accessed through MOVX. */
__sfr __at (0x95) P2M1;
__sfr __at (0x96) P2M0;
__sfr __at (0xb3) P4M1;
__sfr __at (0xb4) P4M0;
__sfr __at (0xba) P_SW2;
__sfr __at (0xf1) PWMSET;
__sfr __at (0xf7) PWMCFG23;
__sbit __at (0xa1) PWM_B_PIN;
__sbit __at (0xa2) PWM_C_PIN;
__sbit __at (0xa3) PWM_D_PIN;
#if MOTOR_PANEL || defined(PD_CONTROL)
__sbit __at (0xa4) RELAY_PIN; /* U13.37 via R12 and Q1 to JA1, to verify. */
#endif
__sbit __at (0xb7) PWM_A_PIN;
__sbit __at (0xc1) PHASE1;
__sbit __at (0xc2) PHASE2;
__sbit __at (0xc3) PHASE3;
__sbit __at (0xc4) PHASE4;

#define EAXFR 0x80u
#define PWM_GROUPS_23 0x0cu
#define PWM_COUNT_23 0x11u
#define PWM_ENO 0x80u
#define PWM_P2_PINS 0x0eu
#define PWM_P3_PIN 0x80u
#define PHASE_P4_PINS 0x1eu
#if MOTOR_JOG_MICROSTEP
#define PWM_PERIOD_TICKS MICRO_PWM_PERIOD
#define PWM_PRESCALE (MICRO_PWM_DIVISOR - 1u)
#else
#define PWM_PERIOD_TICKS (SYSCLK_HZ / 20000UL)
#define PWM_PRESCALE 0u
#endif
#define PWM_A_T1H 0xfc48u
#define PWM_B_T1H 0xffb8u
#define PWM_C_T1H 0xffc0u
#define PWM_D_T1H 0xffc8u
#if MOTOR_JOG_MICROSTEP
static uint8_t applied_phase;
static PD_IDATA uint8_t applied_widths[4];
#endif
#if (!(MOTOR_JOG_MICROSTEP)) && SYSCLK_HZ % (20000UL * 20UL) != 0
#error Motor test needs an exact 20 kHz period and exact duty steps
#endif

#define XFR(addr) (*((volatile __xdata uint8_t *)(addr)))

static void pwm_counter_init(uint16_t base)
{
    XFR(base) = (uint8_t)((PWM_PERIOD_TICKS - 1u) >> 8);
    XFR(base + 1u) = (uint8_t)(PWM_PERIOD_TICKS - 1u);
    XFR(base + 2u) = PWM_PRESCALE;
    XFR(base + 6u) = 0; /* FDCR: external fault logic disabled on this bench. */
}

static void pwm_channel_init(uint16_t t1, uint16_t high_ticks)
{
    /* T2 raises the output at count 1, T1 lowers it after high_ticks. */
    XFR(t1 + 4u) = 0; /* ENO=0: retain the low GPIO output. */
    XFR(t1 + 5u) = 0; /* HLD: neither level held. */
    XFR(t1) = (uint8_t)((1u + high_ticks) >> 8);
    XFR(t1 + 1u) = (uint8_t)(1u + high_ticks);
    XFR(t1 + 2u) = 0;
    XFR(t1 + 3u) = 1;
}

void board_motor_set_phase(uint8_t bits)
{
    PHASE1 = (bits & 1u) != 0;
    PHASE2 = (bits & 2u) != 0;
    PHASE3 = (bits & 4u) != 0;
    PHASE4 = (bits & 8u) != 0;
}

void board_motor_init(void)
{
    uint8_t previous_page = P_SW2;
    /* The low latches are kept even while the peripheral owns the pins. */
    PWM_A_PIN = PWM_B_PIN = PWM_C_PIN = PWM_D_PIN = 0;
    board_motor_set_phase(0);
    PWMCFG23 = 0;
    PWMSET = PWM_GROUPS_23;

    P_SW2 |= EAXFR;
    pwm_counter_init(0xffa0u);
    pwm_counter_init(0xfc00u);
#if MOTOR_JOG
#if MOTOR_JOG_MICROSTEP
    applied_phase = 0;
    applied_widths[0] = applied_widths[1] = applied_widths[2] = applied_widths[3] = 0;
    pwm_channel_init(PWM_A_T1H, MICRO_PWM_PEAK);
    pwm_channel_init(PWM_B_T1H, MICRO_PWM_PEAK);
    pwm_channel_init(PWM_C_T1H, MICRO_PWM_PEAK);
    pwm_channel_init(PWM_D_T1H, MICRO_PWM_PEAK);
#else
    pwm_channel_init(PWM_A_T1H, PWM_PERIOD_TICKS * MOTOR_JOG_DUTY_PERCENT / 100u);
    pwm_channel_init(PWM_B_T1H, PWM_PERIOD_TICKS * MOTOR_JOG_DUTY_PERCENT / 100u);
    pwm_channel_init(PWM_C_T1H, PWM_PERIOD_TICKS * MOTOR_JOG_DUTY_PERCENT / 100u);
    pwm_channel_init(PWM_D_T1H, PWM_PERIOD_TICKS * MOTOR_JOG_DUTY_PERCENT / 100u);
#endif
#else
    pwm_channel_init(PWM_A_T1H, PWM_PERIOD_TICKS / 20u);
    pwm_channel_init(PWM_B_T1H, PWM_PERIOD_TICKS / 10u);
    pwm_channel_init(PWM_C_T1H, PWM_PERIOD_TICKS * 3u / 20u);
    pwm_channel_init(PWM_D_T1H, PWM_PERIOD_TICKS / 5u);
#endif
    P_SW2 = previous_page;

    P2M0 |= PWM_P2_PINS;
    P2M1 &= (uint8_t)~PWM_P2_PINS;
    P3M0 |= PWM_P3_PIN;
    P3M1 &= (uint8_t)~PWM_P3_PIN;
    P4M0 |= PHASE_P4_PINS;
    P4M1 &= (uint8_t)~PHASE_P4_PINS;
#if MOTOR_JOG
    /* Both axes share the PWM counters. Their output enables are independent. */
    PWMCFG23 = PWM_COUNT_23;
#endif
}

#if MOTOR_TEST
void board_motor_start_pwm(void)
{
    uint8_t previous_page = P_SW2;
    P_SW2 |= EAXFR;
    XFR(PWM_A_T1H + 4u) = PWM_ENO;
    XFR(PWM_B_T1H + 4u) = PWM_ENO;
    XFR(PWM_C_T1H + 4u) = PWM_ENO;
    XFR(PWM_D_T1H + 4u) = PWM_ENO;
    P_SW2 = previous_page;
    PWMCFG23 = PWM_COUNT_23;
}

void board_motor_stop_pwm(void)
{
    uint8_t previous_page = P_SW2;
    P_SW2 |= EAXFR;
    /* Switch to low GPIO before stopping the counters. */
    XFR(PWM_A_T1H + 4u) = 0;
    XFR(PWM_B_T1H + 4u) = 0;
    XFR(PWM_C_T1H + 4u) = 0;
    XFR(PWM_D_T1H + 4u) = 0;
    P_SW2 = previous_page;
    PWMCFG23 = 0;
}
#endif

#if MOTOR_JOG_MICROSTEP
static inline void micro_pwm_update(uint16_t base, uint8_t width, PD_IDATA uint8_t *applied)
{
    uint8_t previous = *applied;
    if (previous == width)
        return;
    if (width) {
        /* T1 is fixed and T2H stays zero. A live T2L update that misses a
         * compare can shorten a pulse. Its falling edge remains fixed. */
        XFR(base + 3u) = (uint8_t)(1u + MICRO_PWM_PEAK - width);
        if (!previous)
            XFR(base + 4u) = PWM_ENO;
    } else {
        XFR(base + 4u) = 0;
    }
    *applied = width;
}

uint8_t board_motor_apply_microstep(uint8_t phase, const PD_IDATA uint8_t *widths)
{
    uint8_t previous_page;
    if (phase == applied_phase && widths[0] == applied_widths[0] && widths[1] == applied_widths[1] &&
        widths[2] == applied_widths[2] && widths[3] == applied_widths[3])
        return 0;

    previous_page = P_SW2;
    P_SW2 |= EAXFR;
    micro_pwm_update(PWM_A_T1H, widths[0], &applied_widths[0]);
    micro_pwm_update(PWM_B_T1H, widths[1], &applied_widths[1]);
    micro_pwm_update(PWM_C_T1H, widths[2], &applied_widths[2]);
    micro_pwm_update(PWM_D_T1H, widths[3], &applied_widths[3]);
    P_SW2 = previous_page;
    /* The scheduler leaves any winding that changes sign at width zero. */
    if (phase != applied_phase) {
        board_motor_set_phase(phase);
        applied_phase = phase;
    }
    return 1;
}
#elif MOTOR_JOG
static void pwm_channel_enable(uint16_t t1, uint8_t enable)
{
    uint8_t wanted = enable ? PWM_ENO : 0;
    /* Preserve the waveform of the coil that stays energized. */
    if ((XFR(t1 + 4u) & PWM_ENO) != wanted)
        XFR(t1 + 4u) = wanted;
}

void board_motor_set_pwm_mask(uint8_t mask)
{
    uint8_t previous_page = P_SW2;
    P_SW2 |= EAXFR;
    pwm_channel_enable(PWM_A_T1H, mask & 1u);
    pwm_channel_enable(PWM_B_T1H, mask & 2u);
    pwm_channel_enable(PWM_C_T1H, mask & 4u);
    pwm_channel_enable(PWM_D_T1H, mask & 8u);
    P_SW2 = previous_page;
}
#endif
#endif

#if MOTOR_PANEL || defined(PD_CONTROL)
void board_relay_write(uint8_t mode, uint8_t on)
{
    RELAY_PIN = (on != 0) ^ (mode == 2u);
}

void board_relay_configure(uint8_t mode)
{
    const uint8_t relay_mask = 0x10u;
    if (mode) {
        board_relay_write(mode, 0);
        P2M0 |= relay_mask;
        P2M1 &= (uint8_t)~relay_mask;
    } else {
        P2M1 |= relay_mask;
        P2M0 &= (uint8_t)~relay_mask;
    }
}
#endif

#ifdef PD_CONTROL
/* STC8G manual: RSTCFG.6 keeps ISP's LVR policy. LVDF (PCON.5) is
 * available as a warning only when LVR is disabled. */
__sfr __at (0x87) PCON;
__sfr __at (0xff) RSTCFG;
__sbit __at (0x85) U6_SCL; /* U6.6, reconstructed */
__sbit __at (0x86) U6_SDA; /* U6.5, reconstructed */
#if CONTROL_PFAIL_J12
__sfr __at (0x91) P1M1;
__sfr __at (0x92) P1M0;
__sbit __at (0x90) PFAIL_J12; /* J12 line 1 via R25, optional active-low input */
#endif

void board_power_init(void)
{
    uint8_t mask=0x60u;
    U6_SCL=U6_SDA=1;
    P0M0|=mask;
    P0M1|=mask; /* open drain, external pull-ups */
    if(!(RSTCFG&0x40u))RSTCFG|=3u; /* 3.0 V LVD, preserve reset policy */
    PCON&=(uint8_t)~0x20u;
#if CONTROL_PFAIL_J12
    P1M0&=(uint8_t)~1u;
    P1M1|=1u; /* input only, external pull-up */
#endif
    board_relay_configure(1); /* AUX off, same assumed polarity as Panel J6 */
}
uint8_t board_power_fail(void)
{
#if CONTROL_PFAIL_J12
    if(!PFAIL_J12)return 1;
#endif
    return (PCON&0x20u)!=0;
}
void board_power_loads_off(void)
{
    board_motor_set_pwm_mask(0);
    board_relay_write(1,0);
    board_led_set(0);
    board_direction(0);
}
void board_u6_scl(uint8_t release){U6_SCL=release;}
void board_u6_sda(uint8_t release){U6_SDA=release;}
uint8_t board_u6_read_scl(void){return U6_SCL;}
uint8_t board_u6_read_sda(void){return U6_SDA;}
#endif

void board_led_set(uint8_t on)
{
    LED1 = (on != 0) ^ LED_ACTIVE_LOW;
}

int16_t board_read(void)
{
    uint16_t word;
    if (!RI)
        return -1;
    word = SBUF;
#if UART_FRAME != FRAME_8N1
    if (RB8)
        word |= 0x100u;
#endif
    RI = 0;
    return (int16_t)word;
}

#if BENCH_QUERY
void board_transmit(void)
{
    REN = 0;
    TI = 0;
    DIR485 = 1;
}

void board_listen(void)
{
    DIR485 = 0;
    TI = 0;
    RI = 0;
    REN = 1;
}
#endif

#if BENCH_QUERY || MOTOR_PANEL
void board_write(uint16_t word)
{
#if UART_FRAME != FRAME_8N1
    TB8 = (word & 0x100u) != 0;
#endif
    SBUF = (uint8_t)word;
}

uint8_t board_take_ti(void)
{
    if (!TI)
        return 0;
    TI = 0;
    return 1;
}
#endif

#ifdef PD_CONTROL
void board_direction(uint8_t tx){DIR485=tx!=0;}
#endif
