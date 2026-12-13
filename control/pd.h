#ifndef PD_CONTROL_H
#define PD_CONTROL_H
#include <stdint.h>
#include "limits.h"
#include "config.h"
#define DRIVE_ID 0x3050u
#define DRIVE_ADDRESS 1
#define MAX_STEPS 60000UL
#define MAX_MS 1200000UL
#define PROFILE_SIZE 40
#define OWNER_GS 3
enum { AUTO_DETECT, MODBUS, GS232 };
enum { OK, PENDING, IGNORED, INVALID, UNBOUND, DEFERRED, UNAVAILABLE, BUSY, TIMEOUT, CANCELLED };
typedef struct {
    int32_t lo,hi,steps,pos,goal,angle,target;
    uint32_t started,lease,travel,jog_id;
    int8_t dir;
    uint8_t anchor,valid,manual,owner,phase,stage,energized,stuck,rate,fault;
    uint16_t wait;
} axis_t;
typedef struct {
    axis_t axis[2];

    uint32_t now,boot,revision,stops,auto_at,barrier;
    int32_t pending[2];
    uint8_t mode,protocol,dirty,known,waiting,reverse,ends,raw_ends,io_fault;
} drive_t;
extern drive_t pd;
extern uint8_t buf[256];
void init_drive(uint32_t boot);
void tick_drive(uint8_t raw,uint16_t elapsed);
void stop_drive(uint8_t mask);
uint8_t set_range(uint8_t op,uint8_t i,int32_t lo,int32_t hi);
uint8_t move_to(uint8_t mask,int32_t az,int32_t el,uint8_t confirm);
uint8_t manual(uint8_t owner,uint8_t mask,int16_t az,int16_t el,uint16_t ttl);
uint8_t command_pd(uint8_t owner,uint8_t op,uint8_t mask,int32_t az,int32_t el,uint8_t arg);
uint8_t restore(void);
uint8_t persist(void);
uint8_t nv_read(uint16_t addr);
uint8_t nv_write(uint16_t addr,uint8_t value);
uint8_t nv_erase(void);
void motor(uint8_t phase,uint8_t pwm);
uint16_t crc16(const uint8_t *p,uint16_t size);
void wire_reset(void);
uint16_t packet(uint16_t size,uint8_t fast);
uint16_t hud_exchange(uint16_t size);
#endif
