#ifndef PD_WIRE_H
#define PD_WIRE_H
#include "pd.h"
uint16_t be16(const uint8_t *p);
uint32_t be32(const uint8_t *p);
void put16(uint8_t *p,uint16_t n);
void put32(uint8_t *p,uint32_t n);
void reset_hud(void);
#endif
