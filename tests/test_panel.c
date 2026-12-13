#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "panel.h"

static motor_jog_t jog;
static limits_t limits;
static uint8_t raw, relay_mode, relay_on, ti;
static uint16_t tick;
static uint32_t tilt_updates;
static char output[64];
static size_t sent;

uint8_t board_limits(void) { return raw; }
void board_relay_configure(uint8_t mode) { relay_mode = mode; relay_on = 0; }
void board_relay_write(uint8_t mode, uint8_t on) { assert(mode == relay_mode); relay_on = on; }
uint8_t board_take_ti(void) { uint8_t ready = ti; ti = 0; return ready; }
void board_write(uint16_t byte) { assert(sent < sizeof(output) - 1); output[sent++] = (char)byte; ti = 1; }

static void advance(unsigned milliseconds)
{
    while (milliseconds--) {
        limits_sample(&limits, raw, ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
        panel_tick(&jog);
        for (unsigned i = 0; i < 20; ++i) {
            uint8_t tilt_before = jog.axes[0].phase_index;
            tick += SAMPLE_TICKS / 20u;
            motor_jog_poll(&jog, tick, &limits, raw);
            if (jog.axes[0].phase_index != tilt_before)
                ++tilt_updates;
        }
    }
}

static void request(const char *line, const char *expected)
{
    sent = 0;
    while (*line)
        panel_receive(&jog, &limits, (uint8_t)*line++);
    for (unsigned i = 0; i < sizeof(output); ++i)
        panel_send();
    output[sent] = 0;
    if (strcmp(output, expected)) {
        fprintf(stderr, "expected %s, received %s", expected, output);
        assert(0);
    }
}

static void check_long_travel(void)
{
    uint8_t widths[4];
    request("PD1 SET 16 150 40\n", "PD1 OK 16 150 40 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 1 65001\n", "PD1 ERR 1\n");
    request("PD1 MOVE 0 1 65537\n", "PD1 ERR 1\n");
    request("PD1 MOVE 0 1 65000\n", "PD1 OK 16 150 40 0 15 0 1 1 0\n");
    assert(jog.axes[0].remaining == 1040000UL);
    tilt_updates = 0;

    for (uint32_t ms = 0; motor_jog_running_mask(&jog); ms += 400) {
        assert(ms < 435000UL);
        advance(400);
        if (motor_jog_running_mask(&jog))
            request("PD1 GET\n", "PD1 OK 16 150 40 0 15 0 1 1 0\n");
    }
    assert(tilt_updates == 1040000UL && jog.axes[0].remaining == 0);
    char report_line[64];
    snprintf(report_line, sizeof(report_line), "PD1 REPORT 1 0 0FDE80 0FDE80 4 0 %06lX 006400\n",
             (unsigned long)motor_jog_report(1)->sent);
    request("PD1 REPORT\n", report_line);
    motor_jog_widths(&jog, widths);
    assert(!widths[0] && !widths[1] && !widths[2] && !widths[3]);
}

static void check_reported_travel(void)
{
    request("PD1 SET 16 180 40\n", "PD1 OK 16 180 40 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 1 20000\n", "PD1 OK 16 180 40 0 15 0 1 1 0\n");
    tilt_updates = 0;
    for (uint32_t ms = 0; motor_jog_running_mask(&jog); ms += 400) {
        assert(ms < 113000UL);
        advance(400);
        if (ms < 111000UL)
            request("PD1 GET\n", "PD1 OK 16 180 40 0 15 0 1 1 0\n");
    }
    assert(tilt_updates == 320000UL);
    const jog_report_t *tilt = motor_jog_report(0);
    assert(tilt->reason == JOG_END_DONE && tilt->sent == 320000UL && tilt->total == 320000UL);
}

static void check_live_position(void)
{
    motor_jog_reset(&jog, tick);
    panel_init();
    limits_reset(&limits);
    advance(6);
    request("PD1 LIVE\n", "PD1 LIVE 16 150 40 0 15 0 0 1 0 00000000 00000000\n");
    request("PD1 SET 16 100 40\n", "PD1 OK 16 100 40 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 1 10\n", "PD1 OK 16 100 40 0 15 0 1 1 0\n");
    request("PD1 MOVE 1 2 10\n", "PD1 OK 16 100 40 0 15 0 3 1 0\n");
    advance(454);
    uint32_t tilt = 160 - jog.axes[0].remaining;
    uint32_t pan = 160 - jog.axes[1].remaining;
    assert(tilt > 0 && tilt < 16 && pan > 0 && pan < 16);
    char moving_line[64];
    snprintf(moving_line, sizeof(moving_line), "PD1 LIVE 16 100 40 0 15 0 3 1 0 %08lX %08lX\n",
             (unsigned long)(uint32_t)(0 - tilt), (unsigned long)pan);
    request("PD1 LIVE\n", moving_line);
    advance(110);
    request("PD1 LIVE\n", "PD1 LIVE 16 100 40 0 15 0 0 1 0 FFFFFF60 000000A0\n");

    request("PD1 SET 4 5 40\n", "PD1 OK 4 5 40 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 2 10\n", "PD1 OK 4 5 40 0 15 0 1 1 0\n");
    request("PD1 MOVE 1 1 10\n", "PD1 OK 4 5 40 0 15 0 3 1 0\n");
    for (unsigned ms = 500; ms <= 2500; ms += 500) {
        advance(500);
        unsigned running = ms < 2500 ? 3 : 0;
        uint32_t tilt_position = running ? (uint32_t)(0 - 4 * jog.axes[0].remaining) : 0;
        uint32_t pan_position = running ? 4 * jog.axes[1].remaining : 0;
        snprintf(moving_line, sizeof(moving_line), "PD1 LIVE 4 5 40 0 15 0 %u 1 0 %08lX %08lX\n",
                 running, (unsigned long)tilt_position, (unsigned long)pan_position);
        request("PD1 LIVE\n", moving_line);
    }
    request("PD1 SET 16 150 70\n", "PD1 OK 16 150 70 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 1 1\n", "PD1 OK 16 150 70 0 15 0 1 1 0\n");
    request("PD1 MOVE 1 2 1\n", "PD1 OK 16 150 70 0 15 0 3 1 0\n");
    advance(225);
    uint8_t widths[4];
    motor_jog_widths(&jog, widths);
    assert(widths[0] == 210 && widths[1] == 0 && widths[2] == 210 && widths[3] == 0);
    request("PD1 SAFE\n", "PD1 OK 16 150 70 0 15 0 0 1 0\n");
}

int main(void)
{
    uint8_t widths[4];
    motor_jog_reset(&jog, 0);
    panel_init();
    limits_reset(&limits);
    advance(6);
    request("PD1 GET\n", "PD1 OK 16 150 40 0 15 0 0 1 0\n");
    request("PD1 REPORT\n", "PD1 REPORT 0 0 000000 000000 0 0 000000 000000\n");
    assert(relay_mode == 1 && !relay_on);
    request("PD1 RELAY 1\n", "PD1 OK 16 150 40 0 15 0 0 1 1\n");
    assert(relay_mode == 1 && relay_on);
    request("PD1 ARM 2\n", "PD1 ERR 2\n");
    request("PD1 SET 16 150 70\n", "PD1 OK 16 150 70 0 15 0 0 1 1\n");
    request("PD1 SET 8 275 32\n", "PD1 OK 8 275 32 0 15 0 0 1 1\n");
    request("PD1 SET 3 150 30\n", "PD1 ERR 1\n");
    request("PD1 SET 16 301 30\n", "PD1 ERR 1\n");
    request("PD1 SET 16 150 71\n", "PD1 ERR 1\n");
    request("PD1 MOVE 0 1 3200\n", "PD1 OK 8 275 32 0 15 0 1 1 1\n");
    request("PD1 MOVE 1 2 3200\n", "PD1 OK 8 275 32 0 15 0 3 1 1\n");
    request("PD1 SET 16 150 30\n", "PD1 ERR 2\n");
    advance(460);
    motor_jog_widths(&jog, widths);
    assert((widths[0] || widths[1]) && (widths[2] || widths[3]));
    for (unsigned i = 0; i < 4; ++i) assert(widths[i] <= 96);
    /* A raw limit pulse can be gone before the serial client reads status. */
    uint32_t before_limit = jog.axes[0].remaining;
    tick += SAMPLE_TICKS / 20u;
    motor_jog_poll(&jog, tick, &limits, 1);
    assert(motor_jog_running_mask(&jog) == 2);
    const jog_report_t *tilt = motor_jog_report(0);
    assert(tilt->reason == JOG_END_LIMIT && tilt->contacts == 1);
    assert(tilt->total == 25600 && tilt->sent == 25600 - before_limit);
    assert(limits.active == 0);
    raw = 1;
    request("PD1 MOVE 0 2 10\n", "PD1 ERR 3\n");
    advance(1040);
    assert(!motor_jog_running_mask(&jog) && relay_mode == 1 && !relay_on);
    const jog_report_t *pan = motor_jog_report(1);
    assert(pan->reason == JOG_END_LINK && pan->sent > 0 && pan->sent < pan->total);

    raw = 0;
    advance(6);
    request("PD1 SET 1 1 40\n", "PD1 OK 1 1 40 0 15 0 0 1 0\n");
    request("PD1 MOVE 0 1 1\n", "PD1 OK 1 1 40 0 15 0 1 1 0\n");
    advance(400);
    assert(jog.axes[0].phase_index == 0);
    advance(60);
    assert(jog.axes[0].phase_index == 16);
    request("PD1 GET\r\n", "PD1 OK 1 1 40 0 15 0 1 1 0\n");
    advance(200);
    assert(motor_jog_running_mask(&jog) == 1);
    request("PD1 ARM 2\n", "PD1 OK 1 1 40 0 15 0 1 2 0\n");
    request("PD1 RELAY 1\n", "PD1 OK 1 1 40 0 15 0 1 2 1\n");
    request("PD1 SAFE\n", "PD1 OK 1 1 40 0 15 0 0 2 0\n");
    assert(relay_mode == 2 && !relay_on);
    request("PD1 RELAY 1\n", "PD1 OK 1 1 40 0 15 0 0 2 1\n");
    request("PD1 ARM 0\n", "PD1 OK 1 1 40 0 15 0 0 0 0\n");
    request("PD1 RELAY 1\n", "PD1 ERR 4\n");
    request("PD1 ARM 1\n", "PD1 OK 1 1 40 0 15 0 0 1 0\n");
    assert(tilt->reason == JOG_END_COMMAND && tilt->sent == 1 && tilt->total == 1);

    request("PD1 GET extra\n", "PD1 ERR 5\n");
    request("PD1 SET 16 150 40 too-long-for-the-command-buffer\n", "");
    request("PD1 AR", "");
    advance(251);
    request("M 1\n", "");
    request("PD1 GET\n", "PD1 OK 1 1 40 0 15 0 0 1 0\n");
    request("PD1 SET 16 180 40\n", "PD1 OK 16 180 40 0 15 0 0 1 0\n");
    raw = 2;
    advance(6);
    raw = 0;
    advance(465);
    assert(motor_jog_running_mask(&jog) == 1);
    tick += 24000; /* More than a microstep period plus its jitter allowance. */
    motor_jog_poll(&jog, tick, &limits, raw);
    assert(!motor_jog_running_mask(&jog) && tilt->reason == JOG_END_TIMING);
    assert(tilt->total == 51200 && tilt->sent > 0 && tilt->sent < tilt->total);
    advance(6);
    check_long_travel();
    check_reported_travel();
    check_live_position();
    puts("OK panel: UART, independent stop reports and live positions, reversible travel with different divisions");
}
