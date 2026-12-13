/* AT24C16C, 8-bit word address with block bits in the I2C address.
 * Software I2C on the reconstructed U6 lines. T0 ticks at 2 MHz. */
#include "pd.h"
#include "board.h"

#define U6_SIZE 2048u
#define PAGE_SIZE 16u
#define HALF_TICKS 10u
#define SCL_TIMEOUT 200u
#define WRITE_TIMEOUT 12000u

static uint8_t interrupted(void)
{
    if(!position_power_latched()&&power_fail()){power_outputs_off();return 1;}
    return 0;
}

static void pause_bit(void)
{
    uint16_t start=board_ticks();
    while((uint16_t)(board_ticks()-start)<HALF_TICKS){}
}

static uint8_t clock_high(void)
{
    uint16_t start=board_ticks();
    board_u6_scl(1);
    while(!board_u6_read_scl())
        if((uint16_t)(board_ticks()-start)>=SCL_TIMEOUT)return 0;
    return 1;
}

static uint8_t start_bus(void)
{
    board_u6_sda(1);
    pause_bit();
    if(!clock_high())return 0;
    pause_bit();
    if(!board_u6_read_sda())return 0;
    board_u6_sda(0);
    pause_bit();
    board_u6_scl(0);
    return 1;
}

static uint8_t stop_bus(void)
{
    uint8_t ok;
    board_u6_sda(0);
    pause_bit();
    ok=clock_high();
    pause_bit();
    board_u6_sda(1);
    pause_bit();
    return ok;
}

static uint8_t send_byte(uint8_t data)
{
    uint8_t i,ack;
    for(i=0;i<8;i++){
        board_u6_sda((data&128)!=0);
        data<<=1;
        pause_bit();
        if(!clock_high())return 0;
        pause_bit();
        board_u6_scl(0);
    }
    board_u6_sda(1);
    pause_bit();
    if(!clock_high())return 0;
    pause_bit();
    ack=!board_u6_read_sda();
    board_u6_scl(0);
    return ack;
}

static uint8_t read_byte(uint8_t *data,uint8_t more)
{
    uint8_t i,value=0;
    board_u6_sda(1);
    for(i=0;i<8;i++){
        pause_bit();
        if(!clock_high())return 0;
        pause_bit();
        value=(value<<1)|board_u6_read_sda();
        board_u6_scl(0);
    }
    board_u6_sda(!more);
    pause_bit();
    if(!clock_high())return 0;
    pause_bit();
    board_u6_scl(0);
    board_u6_sda(1);
    *data=value;
    return 1;
}

static uint8_t address_byte(uint16_t addr)
{
    return (uint8_t)(0xa0u|((addr>>7)&14u));
}

static uint8_t recovery(void)
{
    uint8_t i;
    board_u6_sda(1);
    if(board_u6_read_sda())return 1;
    for(i=0;i<9&&!board_u6_read_sda();i++){
        board_u6_scl(0);
        pause_bit();
        if(!clock_high())return 0;
        pause_bit();
    }
    board_u6_scl(0);
    return stop_bus()&&board_u6_read_sda();
}
/* The device may still be completing an earlier page write, including
 * when a warning interrupted the normal save. Poll it with a time bound. */
static uint8_t wait_ready(uint8_t device)
{
    uint16_t started=board_ticks();
    do{
        uint8_t ready;
        if(interrupted())return 0;
        ready=start_bus()&&send_byte(device);
        if(!stop_bus())return 0;
        if(ready)return 1;
    }while((uint16_t)(board_ticks()-started)<WRITE_TIMEOUT);
    return 0;
}
uint8_t u6_read_page(uint16_t addr,uint8_t *data)
{
    uint8_t i,device=address_byte(addr);
    if(addr>=U6_SIZE||(addr&(PAGE_SIZE-1)))return 0;
    if(interrupted()||!recovery()||!wait_ready(device))return 0;
    if(!start_bus()||!send_byte(device)||!send_byte((uint8_t)addr)||
       !start_bus()||!send_byte(device|1u)){
        stop_bus();return 0;
    }
    for(i=0;i<PAGE_SIZE;i++)if(interrupted()||!read_byte(data+i,i+1<PAGE_SIZE)){
        stop_bus();return 0;
    }
    return stop_bus();
}

uint8_t u6_write_page(uint16_t addr,const uint8_t *data)
{
    uint8_t i,device=address_byte(addr);
    if(addr>=U6_SIZE||(addr&(PAGE_SIZE-1)))return 0;
    if(interrupted()||!recovery()||!wait_ready(device))return 0;
    if(!start_bus()||!send_byte(device)||!send_byte((uint8_t)addr)){
        stop_bus();return 0;
    }
    for(i=0;i<PAGE_SIZE;i++)if(interrupted()||!send_byte(data[i])){
        stop_bus();return 0;
    }
    return stop_bus()&&wait_ready(device);
}
