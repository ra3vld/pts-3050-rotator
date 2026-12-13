/* STC8G2K64S4. Board GPIO, clock routing and PWM bindings stay in board.c.
 * UART1 mode 3 with software even parity, or mode 1. T2 clock = SYSCLK.
 * T0 free-runs at 2 MHz. No programming primitive addresses user code. */
#include "pd.h"
#include "board.h"
#if SYSCLK_HZ != 24000000UL || T0_DIVISOR != 12
#error Control uses a calibrated 24 MHz system clock
#endif
__sfr __at(0xc1) WDT_CONTR;
__sfr __at(0xc2) IAP_DATA;
__sfr __at(0xc3) IAP_ADDRH;
__sfr __at(0xc4) IAP_ADDRL;
__sfr __at(0xc5) IAP_CMD;
__sfr __at(0xc6) IAP_TRIG;
__sfr __at(0xc7) IAP_CONTR;
__sfr __at(0xf5) IAP_TPS;
__sfr __at(0x8e) AUXR;
__sfr __at(0xd6) T2H;
__sfr __at(0xd7) T2L;
__sfr __at(0x98) SCON;
__sfr __at(0x99) SBUF;
__sbit __at(0x98) RI;
__sbit __at(0x99) TI;
__sbit __at(0x9a) RB8;
__sbit __at(0x9b) TB8;
__sbit __at(0x9c) REN;
__sbit __at(0xaf) EA;
__sbit __at(0xac) ES;
static PD_DATA volatile uint8_t fast,bad,ready;
static PD_DATA volatile uint16_t count,last;
static PD_DATA volatile uint8_t tx_active;
static PD_DATA volatile uint16_t tx_next,tx_length,tx_progress;
static PD_DATA uint16_t prev;
static uint32_t probe;
static uint8_t iap(uint8_t op,uint16_t a,uint8_t value)
{
    uint8_t ok,enabled=EA;
    if(a>=512)return 0;
    EA=0;
    IAP_CONTR=0x80;IAP_TPS=24;IAP_CMD=op;
    IAP_ADDRH=a>>8;IAP_ADDRL=(uint8_t)a;IAP_DATA=value;
    IAP_TRIG=0x5a;IAP_TRIG=0xa5;
    __asm nop __endasm;
    ok=!(IAP_CONTR&16);
    IAP_CONTR=0;IAP_CMD=0;IAP_TRIG=0;IAP_ADDRH=0x80;IAP_ADDRL=0;
    EA=enabled;return ok;
}
uint8_t nv_read(uint16_t addr){return iap(1,addr,255)?IAP_DATA:255;}
uint8_t nv_write(uint16_t addr,uint8_t value){return iap(2,addr,value);}
uint8_t nv_erase(void){return iap(3,0,0);}
void motor(uint8_t phase,uint8_t pwm)
{
    static uint8_t old_pwm,old_phase;
    if(old_pwm!=pwm)board_motor_set_pwm_mask(pwm&old_pwm);
    if(phase!=old_phase)board_motor_set_phase(phase);
    if(old_pwm!=pwm)board_motor_set_pwm_mask(pwm);
    old_pwm=pwm;old_phase=phase;
}
static uint8_t parity(uint8_t v)
{
    v^=v>>4;v^=v>>2;return (v^(v>>1))&1;
}
void uart_rx(void) __interrupt(4) __using(1)
{
    if(TI){
        TI=0;
        if(tx_active){
            tx_progress=board_ticks();
            if(tx_next<tx_length){
                uint8_t byte=buf[tx_next++];
                TB8=parity(byte);SBUF=byte;
            }else tx_active=2;
        }
    }
    if(RI){
        uint8_t b=SBUF,bit9=RB8;
        uint16_t t;
        RI=0;t=board_ticks();
        if(!ready){
            if(fast){
                if(count&&(uint16_t)(t-last)>1700)bad=1;
                if(parity(b)!=bit9)bad=1;
            }else if(b=='\r'||b=='\n'){
                if(count)ready=1;
                last=t;return;
            }
            if(count<256)buf[count++]=b;else bad=1;
            last=t;
        }
    }
}
static void listen(uint8_t speed)
{
    ES=0;fast=speed;SCON=0;AUXR&=~0x10;
    T2L=fast?0xcc:0x8f;T2H=fast?0xff:0xfd;
    AUXR|=0x10;SCON=fast?0xd0:0x50;
    bad=ready=0;count=0;last=board_ticks();probe=pd.now;ES=1;
}
uint8_t power_fail(void){return board_power_fail();}
void power_outputs_off(void)
{
    ES=0;REN=0;tx_active=0;
    board_power_loads_off();
}
static void service_motion(void)
{
    uint16_t t=board_ticks(),ms=(uint16_t)(t-prev)/2000;
    if(power_fail())position_power_loss();
    if(ms&&!position_power_latched()){prev+=ms*2000;tick_drive(board_limits(),ms);}
}
static void send_bytes(uint16_t n)
{
    REN=0;board_direction(1);TI=0;RI=0;
    tx_next=1;tx_length=n;tx_progress=board_ticks();tx_active=1;
    TB8=parity(buf[0]);SBUF=buf[0];
    ES=1;
    for(;;){
        uint16_t gap;
        service_motion();
        if(position_power_latched())return;
        ES=0;
        gap=board_ticks()-tx_progress;
        if(gap>=(tx_active==2?(fast?20:211):4000))break;
        ES=1;
    }
    tx_active=0;board_direction(CONTROL_J6);TI=0;RI=0;REN=1;
}
void control_poll(void)
{
    uint16_t gap,n;
    service_motion();
    WDT_CONTR=0x33;
    if(position_power_latched())return;
    ES=0;
    gap=board_ticks()-last;
    if(count&&(ready||gap>=(fast?3500:24000))){
        n=count;
        if(!bad&&(fast||ready)){
            if(!pd.protocol)pd.boot=((uint32_t)last<<16)^pd.now^0x30501234UL;
            if(!pd.boot)pd.boot=1;
            n=packet(n,fast);
            service_motion();
            if(position_power_latched())return;
            if(n)send_bytes(n);
            if(position_power_latched())return;
        }
        count=0;bad=ready=0;
    }else if(!pd.protocol&&!count&&pd.now-probe>=(fast?613:431))listen(!fast);
    ES=1;
    if(!count)position_service();
}
void main(void)
{
    EA=0;board_init();
    /* On the J6-only build /RE is high to release RXD. DE is tied
     * to /RE, so this variant requires physically disconnected A/B. */
    board_direction(CONTROL_J6);
    board_motor_init();board_power_init();init_drive(1);
    prev=board_ticks();listen(1);WDT_CONTR=0x23;EA=1;
    for(;;)control_poll();
}
