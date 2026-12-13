#include "pd.h"
#include <string.h>
drive_t pd;
static PD_DATA limits_t switches;
static const uint8_t phases[]={0,1,3,2};
static void halt(axis_t *a)
{
    a->dir=0; a->stage=0; a->manual=0; a->energized=0; a->owner=0;
}
static void outputs(void)
{
    motor((phases[pd.axis[0].phase]<<2)|phases[pd.axis[1].phase],
          (pd.axis[0].energized<<2)|pd.axis[1].energized);
}
void init_drive(uint32_t boot)
{
    memset(&pd,0,sizeof pd);
    limits_reset(&switches);
    pd.boot=boot?boot:1; pd.revision=1; pd.mode=1;
    pd.axis[0].hi=360000;pd.axis[1].hi=180000;
    pd.reverse=((MOTOR_JOG_REVERSE_AXES&1)<<1)|(MOTOR_JOG_REVERSE_AXES>>1);
    pd.axis[0].rate=pd.axis[1].rate=2;
    restore();
    pd.axis[0].angle=pd.axis[0].lo;pd.axis[1].angle=pd.axis[1].lo;
    wire_reset(); outputs();
    position_init();
}
void stop_drive(uint8_t mask)
{
    if(mask&1)halt(&pd.axis[0]);
    if(mask&2)halt(&pd.axis[1]);
    pd.waiting&=~mask;pd.stops++;pd.barrier=pd.now;
    outputs();
}
uint8_t set_range(uint8_t op,uint8_t i,int32_t lo,int32_t hi)
{
    axis_t *a;
    if(i>1||op<1||op>2)return INVALID;
    a=&pd.axis[i];
    if(op==1) {
        if(lo< -3600000L||lo>3600000L||hi<=lo||hi>7200000L||
           hi-lo<1000||hi-lo>3600000L||lo%100||hi%100)return INVALID;
        if(a->lo==lo&&a->hi==hi)return OK;
    }
    if(pd.axis[0].dir||pd.axis[1].dir)return BUSY;
    if(!position_changing())return UNAVAILABLE;
    if(op==1){a->lo=lo;a->hi=hi;}
    a->valid=a->anchor=a->fault=0; a->pos=a->steps=0;
    a->angle=a->lo;pd.waiting&=~(1u<<i);pd.known&=~(1u<<i);
    if(!++pd.revision)pd.revision=1;
    pd.dirty=1;
    return OK;
}
static void start(axis_t *a,int8_t dir)
{
    a->dir=dir; a->started=pd.now; a->travel=0;
    a->wait=40; a->stage=0; a->energized=3;
}
uint8_t move_to(uint8_t mask,int32_t az,int32_t el,uint8_t confirm)
{
    uint8_t i,moving=0;
    int32_t goal[2];
    if(!mask||mask>3)return INVALID;
    if(position_power_latched())return UNAVAILABLE;
    for(i=0;i<2;i++)if(mask&(1u<<i)){
        axis_t *a=&pd.axis[i];
        int32_t t=i?el:az;
        if(!a->valid||a->fault)return UNBOUND;
        if(t<a->lo||t>a->hi)return INVALID;
        if(a->manual)return BUSY;
        if(t!=a->angle&&(((pd.raw_ends|pd.ends)>>(2*i))&(t>a->angle?2:1)))return UNAVAILABLE;
        goal[i]=(int32_t)((float)(t-a->lo)*a->steps/(a->hi-a->lo)+0.5f);
        if(goal[i]!=a->pos)moving=1;
    }
    if(confirm&&pd.mode==0){
        if(mask&1)pd.pending[0]=az;
        if(mask&2)pd.pending[1]=el;
        pd.waiting|=mask;return PENDING;
    }
    if(moving&&!position_changing())return UNAVAILABLE;
    for(i=0;i<2;i++)if(mask&(1u<<i)){
        axis_t *a=&pd.axis[i];
        int8_t dir=goal[i]>a->pos?1:-1;
        a->target=i?el:az; a->goal=goal[i];
        if(goal[i]==a->pos)halt(a);
        else if(a->stage==3||a->dir!=dir)start(a,dir);
    }
    pd.known|=mask;pd.waiting&=~mask;outputs();return OK;
}
uint8_t manual(uint8_t owner,uint8_t mask,int16_t az,int16_t el,uint16_t ttl)
{
    uint8_t i,moving=0;
    if(!mask||mask>3||az< -1000||az>1000||el< -1000||el>1000)return INVALID;
    if(position_power_latched())return UNAVAILABLE;
    for(i=0;i<2;i++)if(mask&(1u<<i)){
        axis_t *a=&pd.axis[i];
        int16_t v=i?el:az;
        if(a->owner&&a->owner!=owner)return BUSY;
        if(v&&(a->fault||switches.valid!=15))return UNAVAILABLE;
        if(v&&!(((pd.ends|pd.raw_ends)>>(2*i))&(v>0?2:1)))moving=1;
    }
    if(moving&&!position_changing())return UNAVAILABLE;
    for(i=0;i<2;i++)if(mask&(1u<<i)){
        axis_t *a=&pd.axis[i];
        int16_t v=i?el:az;
        int8_t dir=v>0?1:-1;
        if(!v){if(a->manual)halt(a);continue;}
        pd.waiting&=~(1u<<i);pd.known&=~(1u<<i);
        if(((pd.ends|pd.raw_ends)>>(2*i))&(dir>0?2:1)){halt(a);continue;}
        if(!a->manual||a->dir!=dir)start(a,dir);
        a->manual=1;a->owner=owner;a->lease=pd.now+(ttl?ttl:MAX_MS);
    }
    outputs();return OK;
}
uint8_t command_pd(uint8_t owner,uint8_t op,uint8_t mask,int32_t az,int32_t el,uint8_t arg)
{
    switch(op){
    case 1:return move_to(mask,az,el,arg);
    case 2:stop_drive(mask?mask:3);return OK;
    case 3:return move_to(pd.waiting,pd.pending[0],pd.pending[1],0);
    case 4:if(arg>2)return INVALID;pd.mode=arg;pd.auto_at=pd.now;return OK;
    case 6:if(az< -1000||az>1000||el< -1000||el>1000||arg>1)return INVALID;
        return manual(owner,mask,arg?0:(int16_t)az,arg?0:(int16_t)el,100);
    default:return INVALID;
    }
}
static void fault(axis_t *a)
{
    position_changing();
    halt(a); a->fault=1; a->valid=a->anchor=0;
}
static void edge(axis_t *a,uint8_t end)
{
    if(a->anchor && a->anchor!=end){
        int32_t span=a->anchor==1?a->pos:a->steps-a->pos;
        if(span<2||span>(int32_t)MAX_STEPS){fault(a);return;}
        if(!a->steps){a->steps=span;pd.dirty=1;}
        else if(span>a->steps+a->steps/50+2||span<a->steps-a->steps/50-2){fault(a);return;}
    }
    if(a->pos!=(end==1?0:a->steps)||(!a->valid&&a->steps))position_changing();
    a->anchor=end;a->pos=end==1?0:a->steps;
    a->angle=end==1?a->lo:a->hi; a->valid=a->steps>0;
}
static void advance(axis_t *a,uint8_t i,uint8_t end,uint8_t raw,uint16_t elapsed)
{
    uint8_t next,blocked;
    if(a->fault)return;
    if(raw==3||end==3){fault(a);return;}
    blocked=a->dir>0?2:1;
    if(a->dir&&((raw|end)&blocked))halt(a);
    if(end && !a->dir && raw==end)edge(a,end);
    if(!a->dir)return;
    if((a->manual&&(int32_t)(pd.now-a->lease)>=0)){halt(a);return;}
    if(pd.now-a->started>=MAX_MS||a->travel>=MAX_STEPS){fault(a);return;}
    if(a->wait>elapsed){a->wait-=elapsed;return;}
    next=(a->phase+(((pd.reverse>>i)&1)^(a->dir<0)?3:1))&3;
    if(!a->stage){
        a->energized=3^(phases[next]^phases[a->phase]);
        a->stage=1;a->wait=4;return;
    }
    if(a->stage==1){a->phase=next;a->stage=2;a->wait=1;return;}
    a->stage=0;a->energized=3;a->travel++;
    if(end){if(++a->stuck>32){fault(a);return;}}else a->stuck=0;
    a->pos+=a->dir;
    if(a->valid){
        int32_t n=a->pos<0?0:a->pos>a->steps?a->steps:a->pos;
        a->angle=a->lo+(int32_t)((float)n*(a->hi-a->lo)/a->steps+0.5f);
        if(a->pos< -4||a->pos>a->steps+4){fault(a);return;}
        if(!a->manual && a->pos==a->goal){a->wait=30;a->stage=3;return;}
    }
    a->wait=a->valid?55-10*a->rate:50;
    if(a->travel<10)a->wait+=30;
}
void tick_drive(uint8_t raw,uint16_t elapsed)
{
    uint8_t i,active;
    if(!elapsed||position_power_latched())return;
    pd.now+=elapsed;
    if(pd.mode==2&&pd.now-pd.auto_at>=3600000UL)pd.mode=0;
    limits_sample(&switches,raw,ACTIVE_LOW_MASK,SWAP_ENDS_MASK);
    pd.ends=((switches.ends&3)<<2)|(switches.ends>>2);
    active=raw^ACTIVE_LOW_MASK;pd.raw_ends=0;
    for(i=0;i<2;i++){
        uint8_t pair=(active>>(i?0:2))&3;
#if SWAP_ENDS_MASK
        if(SWAP_ENDS_MASK&(i?1:2))pair=((pair&1)<<1)|(pair>>1);
#endif
        pd.raw_ends|=pair<<(2*i);
    }
    if(switches.valid==15)position_check_limits();
    for(i=0;i<2;i++){
        axis_t *a=&pd.axis[i];
        uint8_t pair=(pd.raw_ends>>(2*i))&3u;
        if(a->stage==3&&a->wait<=elapsed)halt(a);
        advance(a,i,(pd.ends>>(2*i))&3,pair,elapsed);
        if(a->fault){pd.waiting&=~(1u<<i);pd.known&=~(1u<<i);}
    }
    outputs();
}

void drive_power_loss(uint8_t was_moving)
{
    uint8_t i;
    for(i=0;i<2;i++){
        axis_t *axis=&pd.axis[i];
        halt(axis);
        if(was_moving)axis->valid=axis->anchor=0;
    }
    pd.known=pd.waiting=0;
}
