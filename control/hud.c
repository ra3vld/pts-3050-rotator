/* HUD/5 responder. Requests supported on this board fit in one mailbox
 * fragment. Each master keeps a frozen response until its final ACK. */
#include "wire.h"
#include <string.h>
typedef struct {
    uint8_t data_out[320],identity[16];
    uint32_t session,rx,tx,serial,gesture;
    uint16_t length,received;
    uint8_t result;
} box_t;
static box_t boxes[2];
static uint8_t *out;
static const uint8_t node[8]={0x50,0x30,0,0,0,2,0,0};
static const uint32_t table[16]={0,0x1db71064UL,0x3b6e20c8UL,0x26d930acUL,
    0x76dc4190UL,0x6b6b51f4UL,0x4db26158UL,0x5005713cUL,
    0xedb88320UL,0xf00f9344UL,0xd6d6a3e8UL,0xcb61b38cUL,
    0x9b64c2b0UL,0x86d3d2d4UL,0xa00ae278UL,0xbdbdf21cUL};
static uint32_t crc32(const uint8_t *p,uint16_t n)
{
    uint32_t v=0xffffffffUL;
    while(n--){
        v^=*p++;v=(v>>4)^table[v&15];v=(v>>4)^table[v&15];
    }
    return ~v;
}
static uint32_t le(const uint8_t *p){uint32_t v;memcpy(&v,p,4);return v;}
static float real(const uint8_t *p){float v;memcpy(&v,p,4);return v;}
static void byte(uint8_t v){*out++=v;}
static void word(uint32_t v){memcpy(out,&v,4);out+=4;}
static void degree(int32_t v){float f=(float)v/1000.f;memcpy(out,&f,4);out+=4;}
static void target(int32_t x,int32_t y,uint8_t mask){degree(x);degree(y);byte(mask);}
static void state(uint8_t kind)
{
    uint8_t i,compact=kind==10;
    uint8_t fault=pd.io_fault||pd.axis[0].fault||pd.axis[1].fault;
    byte(0);byte(pd.mode);degree(pd.axis[0].hi);
    byte((pd.waiting?1:0)|(pd.known?4:0)|8|(fault?16:0));byte(0);
    word(pd.stops);word(pd.mode==2?3600000UL-(pd.now-pd.auto_at):0);
    word(0);
    target(pd.pending[0],pd.pending[1],pd.waiting);
    target(pd.axis[0].target,pd.axis[1].target,pd.known);
    if(!compact){byte(7);memcpy(out,"PD-3050",7);out+=7;}
    if(fault){byte(5);memcpy(out,"drive",5);out+=5;}else byte(0);
    for(i=0;i<2;i++){
        axis_t *a=&pd.axis[i];
        degree(a->angle);degree(a->target);degree(a->dir?25000L*a->rate:0);degree(100);
        byte(a->valid|((a->dir&&!a->manual)?2:0)|8);byte(a->dir+1);byte(a->dir+1);
        if(!compact){word(25*a->rate);word(25);word(25);word(100);word(100);word(1);}
    }
    if(!compact){memset(out,0,40);out+=40;}
    for(i=0;i<2;i++){byte(1);degree(25000L*pd.axis[i].rate);degree(100000);}
    if(kind==12)byte(pd.known);
    degree(pd.axis[0].lo);byte(0);word(pd.revision);
    degree(pd.axis[1].lo);degree(pd.axis[1].hi);byte(0);
    for(i=0;i<2;i++){byte(0);byte(1);byte(0);byte(0);memset(out,0,16);out+=16;degree(1000);}
}
static int32_t md(float f){return (int32_t)(f*1000.f+(f<0?-.5f:.5f));}
static uint8_t execute(uint8_t owner,const uint8_t *p,uint8_t n,uint32_t serial)
{
    uint8_t i,op=p[0];
    if(n<2||p[1]>3)return INVALID;
    if(op==0&&n==11){
        float x=real(p+2),y=real(p+6);
        if(!(x>=-3600&&x<=7200&&y>=-3600&&y<=7200))return INVALID;
        return move_to(p[10],md(x),md(y),p[1]==1);
    }
    if((op==2||op==8)&&n==3&&p[2]<=2){
        stop_drive(p[2]?p[2]:3);return OK;
    }
    if(op==1&&n==4&&p[2]>=1&&p[2]<=2&&p[3]<=2){
        int16_t v=((int16_t)p[3]-1)*1000;
        i=p[2]-1;
        if(manual(owner,p[2],v,v,1000))return BUSY;
        pd.axis[i].jog_id=serial;return OK;
    }
    if((op==3||op==10)&&n==2)return command_pd(owner,3,0,0,0,0);
    if(op==4&&n==3)return command_pd(owner,4,0,0,0,p[2]);
    if(op==9&&n==2)return command_pd(owner,4,0,0,0,!pd.mode);
    if(op==13&&n==7&&p[2]<2){
        float speed=real(p+3);
        if(!(speed>0&&speed<=100))return INVALID;
        pd.axis[p[2]].rate=(uint8_t)((speed+24.99f)/25);return OK;
    }
    return INVALID;
}
static void response(box_t *b,uint8_t owner,uint8_t n)
{
    uint8_t *h=buf+23,*p=h+49;
    uint8_t kind=h[4],reply=0,r=INVALID;
    uint32_t serial=le(h+37),stamp=le(h+41);
    if(n<53||memcmp(h,"HUD5",4)||le(h+n-4)!=crc32(h,n-4)||!serial||
       (!le(h+5)&&!le(h+9))||(!le(h+21)&&!le(h+25)))return;
    if(memcmp(h+13,node,8)&&(kind!=1||le(h+13)||le(h+17)))return;
    if(kind!=1&&kind!=2&&(le(h+29)!=pd.boot||le(h+33)))return;
    n-=53;
    if((kind==1||kind==2||kind==11)&&!n){
        reply=kind==11?12:3;
        if(memcmp(b->identity,h+5,8)||memcmp(b->identity+8,h+21,8)){
            memcpy(b->identity,h+5,8);memcpy(b->identity+8,h+21,8);b->serial=0;b->gesture=0;
        }
    }else {
        uint8_t stop=(kind==4||kind==9)&&n==3&&(p[0]==2||p[0]==8);
        if(memcmp(b->identity,h+5,8)||memcmp(b->identity+8,h+21,8))return;
        if(kind==6&&n==1&&*p<2){
            axis_t *a=&pd.axis[*p];
            if(a->owner==owner&&a->jog_id==serial&&a->manual&&pd.now-stamp<2000)a->lease=pd.now+1000;
            return;
        }
        if(kind==15&&n==14)reply=16;
        else if(kind==4||kind==9)reply=kind+1;
        else if(kind==17&&n==10)reply=18;
        else return;
        /* A background status poll must not supersede a queued target. */
        if(reply==18&&!p[0])r=OK;
        else if(b->serial==serial)r=b->result;
        else if(!stop&&((b->serial&&(int32_t)(serial-b->serial)<0)||le(h+45)!=pd.revision||
                pd.now-stamp>=2000||(pd.stops&&(int32_t)(stamp-pd.barrier)<=0)))r=CANCELLED;
        else {
            if(reply==16){
                float x=real(p+6),y=real(p+10);
                uint32_t gesture=le(p);
                if(gesture&&p[5]<4&&x>=-1&&x<=1&&y>=-1&&y<=1){
                    if(p[5]&1){b->gesture=gesture;r=manual(owner,p[4]?p[4]:3,0,0,100);}
                    else if(gesture!=b->gesture)r=manual(owner,p[4],(int16_t)md(x),(int16_t)md(y),100);
                }
            }else if(reply==18)r=p[0]?set_range(p[0],p[1],(int32_t)le(p+2),(int32_t)le(p+6)):OK;
            else r=execute(owner,p,n,serial);
            if(!b->serial||(int32_t)(serial-b->serial)>0){b->serial=serial;b->result=r;}
        }
    }
    out=b->data_out;
    memcpy(out,"HUD5",4);out+=4;byte(reply);memcpy(out,node,8);out+=8;
    memcpy(out,h+5,8);out+=8;word(pd.boot);word(0);memcpy(out,h+21,8);out+=8;
    word(serial);word(pd.now);word(pd.revision);
    if(reply==16){word(le(p));byte(r);}
    else if(reply==18){
        byte(r);byte(pd.ends);byte((pd.axis[0].anchor?1:0)|(pd.axis[1].anchor?2:0));
        byte(pd.axis[0].fault|(pd.axis[1].fault<<1)|((pd.io_fault!=0)<<2));
        word(pd.axis[0].steps);word(pd.axis[1].steps);
    }else {if(reply==5||reply==10)byte(r);state(reply);}
    word(crc32(b->data_out,out-b->data_out));
    b->length=out-b->data_out;
    if(!++b->tx)++b->tx;
}
void reset_hud(void){memset(boxes,0,sizeof boxes);}
uint16_t hud_exchange(uint16_t n)
{
    uint8_t owner=buf[4]-200;
    uint32_t session=be32(buf+5),id=be32(buf+9),ack=be32(buf+17);
    uint16_t count=be16(buf+13),offset=be16(buf+21);
    box_t *b;
    if(!owner||owner>2||!session||be16(buf+15)||count!=n-25||count>192||(!id!=!count))return 0;
    b=&boxes[owner-1];
    if(b->session!=session){b->session=session;b->rx=b->length=b->received=0;b->tx=session;}
    if(ack!=b->tx)offset=0;
    if(offset>=b->length)offset=b->length=0;
    if(id&&id!=b->rx){
        b->rx=id;b->received=count;
        response(b,owner,(uint8_t)count);offset=0;
    }
    count=b->length-offset;if(count>192)count=192;
    buf[2]=20+count;buf[3]=0x90;
    put32(buf+9,b->rx);put16(buf+13,b->received);put32(buf+15,b->length?b->tx:0);
    put16(buf+19,b->length);put16(buf+21,offset);
    memcpy(buf+23,b->data_out+offset,count);
    return 23+count;
}
