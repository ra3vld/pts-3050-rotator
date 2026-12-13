#include "pd.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint8_t page[512],power;
static int budget=1000;
void motor(uint8_t phase,uint8_t pwm){assert(phase<16&&pwm<16);power=pwm;}
uint8_t nv_read(uint16_t a){assert(a<512);return page[a];}
uint8_t nv_write(uint16_t a,uint8_t v){assert(a<512);if(!budget--)return 0;page[a]&=v;return 1;}
uint8_t nv_erase(void){memset(page,255,512);return 1;}
uint8_t u6_read_page(uint16_t a,uint8_t *b){(void)a;(void)b;return 0;}
uint8_t u6_write_page(uint16_t a,const uint8_t *b){(void)a;(void)b;return 0;}
uint8_t power_fail(void){return 0;}
void power_outputs_off(void){power=0;}
static void run(uint8_t raw,int n){while(n-->0)tick_drive(raw,1);}
static void gs(const char *in,const char *out){
    uint16_t n;
    memcpy(buf,in,strlen(in));n=packet(strlen(in),0);
    assert(n==strlen(out)&&!memcmp(buf,out,n));
}
int main(void){
    int i;
    uint8_t copy[512];
    nv_erase();init_drive(42);run(0,10);assert(!power);
    gs("R","");assert(!power);
    gs("C2","?>\r\n");gs("W010 023","?>\r\n");
    gs("L","");assert(power);run(4,6);assert(!power);
    gs("R","");run(0,330);gs("A","");assert(!power);
    gs("R","");run(0,400);run(8,7);
    assert(pd.axis[0].valid&&pd.axis[0].steps>5&&!power);gs("C","AZ=360\r\n");gs("B","?>\r\n");
    gs("U","");run(2,10);gs("D","");run(0,600);run(1,10);
    assert(pd.axis[1].valid&&!power);gs("C2","AZ=360 EL=000\r\n");
    assert(persist());memcpy(copy,page,512);
    for(i=0;i<40;i++){
        memcpy(page,copy,512);init_drive(43);
        assert(!pd.axis[0].valid&&pd.axis[0].steps>0);
        assert(set_range(1,0,-60000,390000)==OK);budget=i;assert(!persist());
        init_drive(44);assert(pd.axis[0].lo==0&&pd.axis[0].steps>0);
    }
    budget=1000;run(0,10);gs("B","?>\r\n");gs("L","");run(4,6);gs("C","AZ=000\r\n");
    gs("W100 030","?>\r\n");assert(!power);gs("M180","");run(0,1500);
    assert(!power&&pd.axis[0].pos==(pd.axis[0].steps+1)/2);
    gs("X4","");gs("U","");gs("E","");assert(!power);
    gs("D","");gs("S","");assert(!power);run(3,6);assert(pd.axis[1].fault);
    init_drive(45);run(0,10);assert(manual(1,1,1000,0,100)==OK);
    assert(manual(2,1,-1000,0,100)==BUSY);run(0,100);assert(!power);
    assert(set_range(1,0,-60000,390000)==OK&&persist());init_drive(46);
    assert(!pd.axis[0].steps&&pd.axis[0].lo==-60000&&pd.axis[1].steps);
    {uint8_t q[]={1,3,0,0,0,32,0,0};uint16_t v=crc16(q,6);
     memcpy(buf,q,8);assert(!packet(8,1)&&!pd.protocol);
     buf[6]=v;buf[7]=v>>8;assert(packet(8,1)==69&&pd.protocol==MODBUS&&!crc16(buf,69));
     gs("R","");assert(!power);}
    /* A noisy first sample blocks motion before the debouncer commits. */
    nv_erase();init_drive(47);run(0,6);run(4,1);
    assert(manual(1,1,-1000,0,0)==OK&&!power&&!pd.axis[0].anchor);
    run(0,6);assert(manual(1,1,1000,0,0)==OK);
    pd.axis[0].travel=MAX_STEPS;run(0,1);assert(!power&&pd.axis[0].fault);
    assert(manual(2,2,0,-1000,0)==OK&&power);
    pd.now+=MAX_MS;run(0,1);assert(!power);
    /* Full sector: failed first commit after erase must not invent a span. */
    init_drive(48);budget=1000;
    for(i=0;i<12;i++){
        assert(set_range(1,0,-1000*(i+1),450000)==OK&&persist());
    }
    memcpy(copy,page,512);page[440+10]^=1;
    init_drive(49);assert(pd.axis[0].lo==-11000);
    memcpy(page,copy,512);init_drive(50);assert(pd.axis[0].lo==-12000);
    assert(set_range(1,0,-13000,450000)==OK);
    budget=24;assert(!profile_recycle(0)&&pd.io_fault);
    init_drive(51);assert(!pd.axis[0].steps&&!pd.axis[0].valid);
    assert(move_to(1,0,0,0)==UNBOUND);
    /* Retarget while the last full step is settling. */
    pd.axis[0].steps=360;run(4,7);run(0,7);
    assert(move_to(1,1000,0,0)==OK);run(0,46);
    assert(pd.axis[0].stage==3&&pd.axis[0].pos==1);
    assert(move_to(1,2000,0,0)==OK);run(0,150);
    assert(pd.axis[0].pos==2&&!power);
    gs("C","AZ=002\r\n");gs("W110 020","?>\r\n");
    assert(pd.axis[0].target==2000&&!power);
    gs("M-010","?>\r\n");gs("M010.125","");assert(pd.axis[0].target==10125);gs("A","");
    gs("X1","");gs("X2","");gs("X3","");gs("X4","");assert(pd.axis[0].rate==4);
    puts("PASS control: boot, protocol lock, jog, both homing orders, power cuts, restore, targets, leases, STOP");
}
