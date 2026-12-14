#include "panel.h"
#include "board.h"

enum { PANEL_NO_RELAY = 4, PANEL_BAD_COMMAND, PANEL_REPORT, PANEL_LIVE, PANEL_CLICK, PANEL_LEASE_MS = 1500, PANEL_LINE_MS = 250 };
enum { RELAY_DISABLED, RELAY_ACTIVE_HIGH, RELAY_ACTIVE_LOW };
enum { STATUS_VALUES = 9, STATUS_POSITIONS = 2, FIELDS_PER_REPORT = 4 };

static PD_XDATA char input[32], reply[64];
static PD_XDATA uint16_t status_values[STATUS_VALUES];
static PD_XDATA uint32_t status_positions[STATUS_POSITIONS];
static PD_XDATA jog_report_t report_values[2];
static uint8_t input_len, reply_len, reply_sent, receiving_error, transmitting;
static uint8_t reply_field, reply_kind;
static uint8_t remote_mask, relay_mode, relay_on, input_age;
static uint16_t lease;

static void relay_turn_off(void)
{
    if (relay_mode)
        board_relay_write(relay_mode, 0);
    relay_on = 0;
}

void panel_init(void)
{
    input_len = input_age = receiving_error = 0;
    reply_len = reply_sent = transmitting = 0;
    reply_field = 0;
    remote_mask = relay_on = 0;
    lease = 0;
    relay_mode = RELAY_ACTIVE_HIGH;
    board_relay_configure(relay_mode);
}

void panel_tick(PD_IDATA motor_jog_t *jog)
{
    if (input_len && ++input_age >= PANEL_LINE_MS) {
        input_len = 0;
        receiving_error = 1;
    }
    remote_mask &= motor_jog_running_mask(jog);
    if (lease && !--lease) {
        motor_jog_stop(jog, remote_mask, JOG_END_LINK);
        remote_mask = 0;
        relay_turn_off();
    }
}

static void append_text(const char *value)
{
    while (*value)
        reply[reply_len++] = *value++;
}

static void append_number(uint16_t value)
{
    static const uint16_t places[] = {10000, 1000, 100, 10};
    uint8_t i = value < 1000u ? 2 : 0, started = 0;
    reply[reply_len++] = ' ';
    if (value < 10u) {
        reply[reply_len++] = (char)('0' + value);
        return;
    }
    for (; i < sizeof(places) / sizeof(places[0]); ++i) {
        uint16_t place = places[i];
        uint8_t digit = 0;
        while (value >= place) {
            value -= place;
            ++digit;
        }
        if (digit || started) {
            reply[reply_len++] = (char)('0' + digit);
            started = 1;
        }
    }
    reply[reply_len++] = (char)('0' + value);
}

static void append_hex(uint32_t value, uint8_t bytes)
{
    static const char digits[] = "0123456789ABCDEF";
    if (bytes == 3u)
        value <<= 8;
    reply[reply_len++] = ' ';
    while (bytes--) {
        uint8_t high = (uint8_t)(value >> 24);
        reply[reply_len++] = digits[high >> 4];
        reply[reply_len++] = digits[high & 15u];
        value <<= 8;
    }
}

static void reply_status(uint8_t result, const PD_DATA limits_t *limits, const PD_IDATA motor_jog_t *jog)
{
    reply_len = reply_sent = 0;
    if (result && result != PANEL_LIVE) {
        append_text("PD1 ERR");
        append_number(result);
        reply[reply_len++] = '\n';
        return;
    }
    reply_kind = result;
    append_text(reply_kind == PANEL_LIVE ? "PD1 LIVE" : "PD1 OK");
    status_values[0] = jog_settings.division;
    status_values[1] = jog_settings.speed;
    status_values[2] = jog_settings.duty;
    status_values[3] = board_limits();
    status_values[4] = limits->valid;
    status_values[5] = limits->active;
    status_values[6] = motor_jog_running_mask(jog);
    status_values[7] = relay_mode;
    status_values[8] = relay_on;
    if (reply_kind == PANEL_LIVE) {
        status_positions[0] = motor_jog_position(jog, 0);
        status_positions[1] = motor_jog_position(jog, 1);
    }
    reply_field = 1;
}

static void append_report_field(uint8_t index)
{
    const PD_XDATA jog_report_t *report = &report_values[index / FIELDS_PER_REPORT];
    switch (index % FIELDS_PER_REPORT) {
    case 0:
        append_number(report->reason);
        break;
    case 1:
        append_number(report->contacts);
        break;
    case 2:
        append_hex(report->sent, 3);
        break;
    case 3:
        append_hex(report->total, 3);
        break;
    }
}

static void append_reply_field(void)
{
    uint8_t index = reply_field++ - 1u;
    if (reply_kind == PANEL_REPORT && index < 2u * FIELDS_PER_REPORT)
        append_report_field(index);
    else if (reply_kind == PANEL_CLICK && !index)
        append_number(status_values[0]);
    else if ((reply_kind == JOG_OK || reply_kind == PANEL_LIVE) && index < STATUS_VALUES)
        append_number(status_values[index]);
    else if (reply_kind == PANEL_LIVE && index < STATUS_VALUES + STATUS_POSITIONS)
        append_hex(status_positions[index - STATUS_VALUES], 4);
    else {
        reply[reply_len++] = '\n';
        reply_field = 0;
    }
}

static void reply_report(void)
{
    reply_len = reply_sent = 0;
    append_text("PD1 REPORT");
    for (uint8_t i = 0; i < 2; ++i) {
        report_values[i] = *motor_jog_report(i);
    }
    reply_kind = PANEL_REPORT;
    reply_field = 1;
}

static void reply_click(void)
{
    reply_len = reply_sent = 0;
    append_text("PD1 CLICK");
    status_values[0] = jog_settings.click_steps;
    reply_kind = PANEL_CLICK;
    reply_field = 1;
}

static uint8_t match(const PD_XDATA char **cursor, const char *word)
{
    const PD_XDATA char *p = *cursor;
    while (*word) {
        if (*p++ != *word++)
            return 0;
    }
    if (*p && *p != ' ')
        return 0;
    *cursor = p;
    return 1;
}

static uint8_t number(const PD_XDATA char **cursor, uint16_t *out)
{
    const PD_XDATA char *p = *cursor;
    uint16_t value = 0;
    if (*p++ != ' ' || *p < '0' || *p > '9')
        return 0;
    do {
        uint8_t digit = (uint8_t)(*p++ - '0');
        if (value > UINT16_MAX / 10u || (value == UINT16_MAX / 10u && digit > UINT16_MAX % 10u))
            return 0;
        value = value * 10u + digit;
    } while (*p >= '0' && *p <= '9');
    if (*p && *p != ' ')
        return 0;
    *cursor = p;
    *out = value;
    return 1;
}

static uint8_t execute(PD_IDATA motor_jog_t *jog, const PD_DATA limits_t *limits)
{
    const PD_XDATA char *p = input;
    uint16_t a, b, c;
    uint8_t result;
    if (!match(&p, "PD1") || *p++ != ' ')
        return PANEL_BAD_COMMAND;
    if (match(&p, "GET") && !*p)
        return JOG_OK;
    if (match(&p, "LIVE") && !*p)
        return PANEL_LIVE;
    if (match(&p, "ZERO")) {
        if (!number(&p, &a) || *p)
            return JOG_BAD_VALUE;
        result = motor_jog_zero_position(jog, a);
        return result ? result : PANEL_LIVE;
    }
    if (match(&p, "REPORT") && !*p)
        return PANEL_REPORT;
    if (match(&p, "CLICK") && !*p)
        return PANEL_CLICK;
    if (match(&p, "SET")) {
        uint16_t click_steps = jog_settings.click_steps;
        if (!number(&p, &a) || !number(&p, &b) || !number(&p, &c) ||
            (*p && !number(&p, &click_steps)) || *p)
            return JOG_BAD_VALUE;
        return motor_jog_configure(jog, a, b, c, click_steps);
    }
    if (match(&p, "MOVE")) {
        if (!number(&p, &a) || !number(&p, &b) || !number(&p, &c) || *p)
            return JOG_BAD_VALUE;
        result = motor_jog_start(jog, limits, board_limits(), a, b, c);
        if (!result)
            remote_mask |= (uint8_t)(1u << a);
        return result;
    }
    if (match(&p, "STOP")) {
        if (!number(&p, &a) || *p || a < 1u || a > 3u)
            return JOG_BAD_VALUE;
        motor_jog_stop(jog, (uint8_t)a, JOG_END_COMMAND);
        remote_mask &= (uint8_t)~a;
        return JOG_OK;
    }
    if (match(&p, "SAFE") && !*p) {
        motor_jog_stop(jog, 3, JOG_END_COMMAND);
        remote_mask = 0;
        relay_turn_off();
        return JOG_OK;
    }
    if (match(&p, "ARM")) {
        if (!number(&p, &a) || *p || a > RELAY_ACTIVE_LOW)
            return JOG_BAD_VALUE;
        if (a != relay_mode) {
            if (a != RELAY_DISABLED && relay_on)
                return JOG_BUSY;
            relay_turn_off();
            relay_mode = (uint8_t)a;
            board_relay_configure(relay_mode);
        }
        return JOG_OK;
    }
    if (match(&p, "RELAY")) {
        if (!number(&p, &a) || *p || a > 1u)
            return JOG_BAD_VALUE;
        if (!relay_mode)
            return PANEL_NO_RELAY;
        relay_on = (uint8_t)a;
        board_relay_write(relay_mode, relay_on);
        return JOG_OK;
    }
    return PANEL_BAD_COMMAND;
}

void panel_receive(PD_IDATA motor_jog_t *jog, const PD_DATA limits_t *limits, uint8_t byte)
{
    if (byte == '\r' || byte == '\n') {
        if (input_len && !receiving_error && !reply_field && reply_len == reply_sent) {
            uint8_t result;
            input[input_len] = 0;
            result = execute(jog, limits);
            if (!result || result == PANEL_REPORT || result == PANEL_LIVE || result == PANEL_CLICK)
                lease = PANEL_LEASE_MS;
            if (result == PANEL_REPORT)
                reply_report();
            else if (result == PANEL_CLICK)
                reply_click();
            else
                reply_status(result, limits, jog);
        }
        input_len = receiving_error = 0;
    } else if (!receiving_error) {
        if (byte < ' ' || byte > '~' || input_len >= sizeof(input) - 1u) {
            receiving_error = 1;
            input_len = 0;
        } else {
            input[input_len++] = (char)byte;
        }
    }
    input_age = 0;
}

void panel_send(void)
{
    /* Let the motor scheduler run between fields, even during UART traffic. */
    if (reply_field) {
        append_reply_field();
        return;
    }
    if (transmitting && board_take_ti())
        transmitting = 0;
    if (!transmitting && reply_sent < reply_len) {
        board_write((uint8_t)reply[reply_sent++]);
        transmitting = 1;
    }
}
