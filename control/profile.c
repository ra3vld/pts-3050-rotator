#include "pd.h"
#include <string.h>
/* 12 append-only records, commit marker written last. The F764 as provisioned
 * has ONE erase sector. With no intact record both axes require retraining. */
static uint8_t rec[PROFILE_SIZE];
static uint16_t next_slot;
uint16_t crc16(const uint8_t *p,uint16_t size)
{
    static const uint16_t table[16]={0,0xcc01,0xd801,0x1400,0xf001,0x3c00,0x2800,0xe401,
        0xa001,0x6c00,0x7800,0xb401,0x5000,0x9c01,0x8801,0x4400};
    uint16_t v=0xffff;
    while(size--){
        v^=*p++;
        v=(v>>4)^table[v&15];
        v=(v>>4)^table[v&15];
    }
    return v;
}
static uint8_t valid_record(void)
{
    uint8_t i;
    if(rec[39]!=0x55||rec[0]!='P'||rec[1]!=1||rec[2]>3||crc16(rec,39))return 0;
    for(i=0;i<2;i++){
        int32_t lo,hi,n;
        uint8_t *p=rec+8+12*i;
        memcpy(&lo,p,4);memcpy(&hi,p+4,4);memcpy(&n,p+8,4);
        if(lo< -3600000L||lo>3600000L||hi<=lo||hi>7200000L||
          hi-lo<1000||hi-lo>3600000L||n<0||n==1||n>(int32_t)MAX_STEPS)return 0;
    }
    return 1;
}
uint8_t restore(void)
{
    uint16_t j;uint8_t i,found=0;
    next_slot=0;
    for(j=0;j+PROFILE_SIZE<=512;j+=PROFILE_SIZE){
        for(i=0;i<PROFILE_SIZE;i++)if((rec[i]=nv_read(j+i))!=255)next_slot=j+PROFILE_SIZE;
        if(!valid_record())continue;
        found=1;pd.reverse=rec[2];memcpy(&pd.revision,rec+4,4);
        for(i=0;i<2;i++){
            uint8_t *p=rec+8+12*i;
            memcpy(&pd.axis[i].lo,p,4);memcpy(&pd.axis[i].hi,p+4,4);memcpy(&pd.axis[i].steps,p+8,4);
        }
    }
    return found;
}
uint8_t persist(void)
{
    uint8_t i;uint16_t crc,base;
    if(!pd.dirty||pd.axis[0].dir||pd.axis[1].dir)return 0;
    memset(rec,0,sizeof rec);
    rec[0]='P';rec[1]=1;rec[2]=pd.reverse;memcpy(rec+4,&pd.revision,4);
    for(i=0;i<2;i++){
        uint8_t *p=rec+8+12*i;
        memcpy(p,&pd.axis[i].lo,4);memcpy(p+4,&pd.axis[i].hi,4);memcpy(p+8,&pd.axis[i].steps,4);
    }
    crc=crc16(rec,37); rec[37]=(uint8_t)crc;rec[38]=crc>>8;rec[39]=0x55;
    pd.dirty=0;pd.io_fault=1;
    if(next_slot+PROFILE_SIZE>512){
        if(!nv_erase())return 0;
        next_slot=0;
    }
    base=next_slot;next_slot+=PROFILE_SIZE;
    for(i=0;i<PROFILE_SIZE;i++)
        if(!nv_write(base+i,rec[i])||nv_read(base+i)!=rec[i])return 0;
    pd.io_fault=0;
    return 1;
}
