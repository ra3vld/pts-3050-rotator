/* Web Serial endpoint backed by the production motion and packet code. */
#include "pd.h"
#include "wire.h"
#include "panel.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t raw, pwm, panel_mode, relay_mode, ti;
static uint16_t clock_ticks;
static limits_t switches;
static motor_jog_t jog;
static uint8_t reply[256];
static unsigned reply_size;

uint8_t nv_read(uint16_t addr) { (void)addr; return 255; }
uint8_t nv_write(uint16_t addr, uint8_t value) { (void)addr; (void)value; return 0; }
uint8_t nv_erase(void) { return 0; }
uint8_t u6_read_page(uint16_t addr,uint8_t *data){(void)addr;(void)data;return 0;}
uint8_t u6_write_page(uint16_t addr,const uint8_t *data){(void)addr;(void)data;return 0;}
uint8_t power_fail(void){return 0;}
void power_outputs_off(void){}

void motor(uint8_t phase, uint8_t enable) { (void)phase; pwm = enable; }
uint8_t board_limits(void) { return raw; }
void board_relay_configure(uint8_t mode) { relay_mode = mode; }
void board_relay_write(uint8_t mode, uint8_t enabled) { (void)enabled; assert(mode == relay_mode); }
uint8_t board_take_ti(void) { uint8_t sent = ti; ti = 0; return sent; }
void board_write(uint16_t byte) { assert(reply_size < sizeof(reply)); reply[reply_size++] = byte; ti = 1; }

static void tick(unsigned duration) {
    while (duration--) {
        if (!panel_mode) {
            tick_drive(raw, 1);
            continue;
        }
        limits_sample(&switches, raw, ACTIVE_LOW_MASK, SWAP_ENDS_MASK);
        panel_tick(&jog);
        for (unsigned i = 0; i < 20; ++i) {
            clock_ticks += SAMPLE_TICKS / 20u;
            motor_jog_poll(&jog, clock_ticks, &switches, raw);
            panel_send();
        }
    }
}

static void frame(unsigned length, int fast) {
    if (panel_mode) {
        for (unsigned i = 0; i < length; ++i) panel_receive(&jog, &switches, buf[i]);
        tick(4);
        memcpy(buf, reply, reply_size);
    } else reply_size = packet(length, fast);
}

int main(int argc, char **argv) {
    char line[540];
    if (argc != 2) return 1;
    panel_mode = !strcmp(argv[1], "panel");
    if (panel_mode) {
        motor_jog_reset(&jog, 0);
        panel_init();
    } else {
        init_drive(1234);
        assert(set_range(1, 0, -60000, 390000) == OK);
        pd.axis[0].steps = 450;
        pd.axis[1].steps = 180;
        /* Restore reference at both negative switches. */
        raw = 5;
        tick(8);
        raw = 0;
    }
    tick(8);
    while (fgets(line, sizeof line, stdin)) {
        if (line[0] == 's') {
            if (panel_mode) {
                printf("%lu %lu %u\n", (unsigned long)motor_jog_report(0)->sent,
                       (unsigned long)motor_jog_report(1)->sent, motor_jog_running_mask(&jog));
            } else {
                printf("%ld %ld %u %lu %lu %lu\n", (long)pd.axis[0].pos,
                       (long)pd.axis[1].pos, pwm, (unsigned long)pd.axis[0].travel,
                       (unsigned long)pd.axis[1].travel, (unsigned long)pd.now);
            }
        } else if (line[0] == 't') {
            unsigned ms, inputs = raw;
            assert(sscanf(line + 1, "%u %u", &ms, &inputs) >= 1 && ms < 100000);
            raw = inputs;
            tick(ms);
            puts("ok");
        } else {
            unsigned length = 0, byte;
            reply_size = 0;
            for (const char *c = line + 1; sscanf(c, "%2x", &byte) == 1; c += 2) {
                assert(length < sizeof(buf));
                buf[length++] = byte;
            }
            frame(length, line[0] == 'r');
            for (unsigned i = 0; i < reply_size; ++i) printf("%02x", buf[i]);
            puts("");
        }
        fflush(stdout);
    }
    return 0;
}
