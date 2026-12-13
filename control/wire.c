#include "wire.h"
#include <string.h>
uint8_t buf[256];
typedef struct {
    uint32_t session,id,stamp;
    uint16_t source,hash;
    uint8_t result;
} history_t;
static history_t history[8];
static uint32_t last_id;
static uint8_t result;
uint16_t be16(const uint8_t *p){return ((uint16_t)p[0]<<8)|p[1];}
uint32_t be32(const uint8_t *p){return ((uint32_t)be16(p)<<16)|be16(p+2);}
void put16(uint8_t *p,uint16_t n){p[0]=n>>8;p[1]=(uint8_t)n;}
void put32(uint8_t *p,uint32_t n){put16(p,n>>16);put16(p+2,(uint16_t)n);}
void wire_reset(void){memset(history,0,sizeof history);last_id=result=0;reset_hud();}
static uint32_t reg_pair(uint8_t i)
{
    axis_t *a=&pd.axis[0],*b=&pd.axis[1];
    switch(i){
    case 0:return 65536UL|a->valid|(b->valid<<1)|(a->dir?4:0)|(b->dir?8:0)|
        ((a->fault||b->fault||pd.io_fault)?16:0)|32;
    case 1:return (uint32_t)pd.mode<<16;
    case 2:return a->angle;
    case 3:return b->angle;
    case 4:return a->target;
    case 5:return b->target;
    case 6:return a->lo;
    case 7:return a->hi;
    case 8:return b->lo;
    case 9:return b->hi;
    case 10:return pd.stops;
    case 11:return last_id;
    case 12:return (uint32_t)result<<16;
    case 13:return pd.now;
    case 14:return pd.boot;
    case 15:return pd.revision;
    case 16:return ((uint32_t)DRIVE_ID<<16)|1;
    case 17:return pd.ends | ((uint32_t)pd.raw_ends<<4) |
        ((uint32_t)pd.known<<8) | ((uint32_t)pd.waiting<<10) |
        (a->anchor?1UL<<12:0) | (b->anchor?1UL<<13:0) |
        (a->fault?1UL<<16:0) | (b->fault?1UL<<17:0) | (pd.io_fault?1UL<<18:0);
    case 18:return a->steps;
    case 19:return b->steps;
    default:return 0;
    }
}
static uint8_t write_command(void)
{
    const uint8_t *p=buf+7;
    uint16_t source=be16(p),hash=crc16(p,32);
    uint32_t session=be32(p+2),id=be32(p+6),stamp=be32(p+14);
    uint8_t i,op=p[19],mask=p[21];
    history_t *h=0;
    if(!source||!session||!id||be32(p+10)!=pd.boot||pd.now-stamp>2000||
       p[18]||p[20]||mask>3||p[30]||op<1||op>6)return 3;
    for(i=0;i<8;i++){
        history_t *j=&history[i];
        if(j->source==source&&j->session==session){
            if(id==j->id){
                if(hash!=j->hash)return 3;
                result=j->result;last_id=id;return 0;
            }
            if((int32_t)(id-j->id)<0)return 3;
            h=j;break;
        }
        if(!j->source||pd.now-j->stamp>2000)h=j;
    }
    if(!h)return 6;
    if(op!=2&&pd.stops&&(int32_t)(stamp-pd.barrier)<=0)return 3;
    last_id=id;
    result=command_pd(4+(uint8_t)(h-history),op,op==2?3:mask,(int32_t)be32(p+22),(int32_t)be32(p+26),op==1?1:p[31]);
    h->session=session;h->source=source;h->id=id;h->stamp=pd.now;h->hash=hash;h->result=result;
    return 0;
}
static uint16_t rtu(uint16_t n)
{
    uint8_t fn=buf[1],err=0,i;
    uint16_t r=be16(buf+2),count=be16(buf+4);
    if(fn==0x41){
        if(n<25||buf[2]!=n-5||buf[3]!=0x10)return 0;
        return hud_exchange(n);
    }
    if(fn==3||fn==4){
        if(n!=8||count==0||count>125)err=3;
        else if(r>63||r+count>64)err=2;
        else {
            buf[2]=(uint8_t)count*2;
            for(i=0;i<count;i++,r++){
                uint32_t v=reg_pair(r>>1);
                put16(buf+3+2*i,(r&1)?(uint16_t)v:(uint16_t)(v>>16));
            }
            return 3+count*2;
        }
    }else if(fn==6&&n==8){
        if(r==0x110&&count==1){stop_drive(3);result=OK;return 6;}
        err=r==0x110?3:2;
    }else if(fn==16&&r==0x100&&count==16&&n==41&&buf[6]==32){
        err=write_command();
        if(!err)err=result==BUSY?6:result==INVALID?3:result==UNBOUND||result==UNAVAILABLE?4:0;
        if(!err)return 6;
    }else if(fn==16)err=count==0||count>123||buf[6]!=count*2?3:2;
    else err=1;
    buf[1]|=128;buf[2]=err;return 3;
}
static uint8_t idx;
static uint8_t number(int32_t *v)
{
    int8_t sign=1;
    uint8_t digits=0;
    uint16_t fraction=100;
    int32_t x=0;
    while(buf[idx]==' ')idx++;
    if(buf[idx]=='-'||buf[idx]=='+'){if(buf[idx]=='-')sign=-1;idx++;}
    while(buf[idx]>='0'&&buf[idx]<='9'){
        if(++digits>4)return 0;
        x=x*10+buf[idx++]-'0';
    }
    if(!digits)return 0;
    x*=1000;
    if(buf[idx]=='.'){
        idx++;
        if(buf[idx]<'0'||buf[idx]>'9')return 0;
        while(fraction&&buf[idx]>='0'&&buf[idx]<='9'){x+=(buf[idx++]-'0')*fraction;fraction/=10;}
    }
    *v=x*sign;return 1;
}
static void angle(uint8_t i)
{
    int32_t n=pd.axis[i].angle;
    uint16_t d=1000,value;
    buf[idx++]=i?'E':'A';buf[idx++]=i?'L':'Z';buf[idx++]='=';
    if(n<0){buf[idx++]='-';n=-n;}
    value=(n+500)/1000;
    if(value<1000)d=100;
    while(d){buf[idx++]='0'+value/d;value%=d;d/=10;}
}
static uint8_t error_line(void){memcpy(buf,"?>\r\n",4);return 4;}
static uint16_t ascii(uint16_t n)
{
    uint8_t c=buf[0],both=c=='C'&&n==2&&buf[1]=='2';
    int32_t az=0,el=0;
    if(!n||n>40)return 0;
    buf[n]=0;
    if(both||(n==1&&(c=='C'||c=='B'))){
        pd.protocol=GS232;
        if((c=='C'&&!pd.axis[0].valid)||((both||c=='B')&&!pd.axis[1].valid))return error_line();
        idx=0;if(c=='C')angle(0);if(both)buf[idx++]=' ';if(both||c=='B')angle(1);
        buf[idx++]='\r';buf[idx++]='\n';return idx;
    }
    if(pd.protocol!=GS232)return 0;
    if(n==1){
        if(c=='S'||c=='A'||c=='E'){stop_drive(c=='S'?3:c=='A'?1:2);return 0;}
        if(c=='L'||c=='R'||c=='U'||c=='D')
            return manual(OWNER_GS,(c=='L'||c=='R')?1:2,c=='R'?1000:-1000,c=='U'?1000:-1000,0)?error_line():0;
    }
    if(c=='X'&&n==2&&buf[1]>='1'&&buf[1]<='4'){pd.axis[0].rate=buf[1]-'0';return 0;}
    idx=1;
    if((c=='M'||c=='W')&&number(&az)&&(c=='M'||(buf[idx]==' '&&number(&el)))&&idx==n)
        return move_to(c=='M'?1:3,az,el,0)?error_line():0;
    return error_line();
}
uint16_t packet(uint16_t n,uint8_t fast)
{
    uint16_t crc;
    if(!fast)return pd.protocol==MODBUS?0:ascii(n);
    if(pd.protocol==GS232||n<5||n>256||crc16(buf,n)||!buf[0]||buf[0]>247)return 0;
    if(buf[1]==0x41?buf[2]!=n-5:buf[1]==16?(n<9||buf[6]!=n-9):n!=8)return 0;
    pd.protocol=MODBUS;
    if(buf[0]!=DRIVE_ADDRESS)return 0;
    n=rtu(n);if(!n)return 0;
    crc=crc16(buf,n);buf[n++]=(uint8_t)crc;buf[n++]=crc>>8;
    return n;
}
