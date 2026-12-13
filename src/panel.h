#ifndef PD_PANEL_H
#define PD_PANEL_H

#include "motor_jog.h"

void panel_init(void);
void panel_receive(PD_IDATA motor_jog_t *jog, const PD_DATA limits_t *limits, uint8_t byte);
void panel_send(void);
void panel_tick(PD_IDATA motor_jog_t *jog);

#endif
