#include "pd.h"
#include <string.h>

/* AT24C16C: one format page and 127 rotating position pages.
 * Each entry is one page write. The MCU's one-time seal authorizes recovery. */
#define PAGE_SIZE 16u
#define PAGE_COUNT 128u
#define SAVE_MS 120000UL
#define U6_FAULT 2u
#define RECORD_TAG 0x52u
#define RECORD_VER 1u

static const uint8_t header[PAGE_SIZE] = {
    'P','D','3','0','5','0','-','U','6','-',1,0xd3,0xa7,0x6e,0x31,0xc9
};
static uint8_t page[PAGE_SIZE], check[PAGE_SIZE];
static uint8_t online, changed, power_latched, next_page;
static uint16_t sequence;
static uint32_t journal_epoch, last_save, last_profile;
static uint8_t pending_mask;
static uint16_t pending_pos[2];

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1]<<8);
}
static uint32_t get32(const uint8_t *p)
{
    return get16(p) | ((uint32_t)get16(p+2)<<16);
}
static void put16(uint8_t *p,uint16_t v)
{
    p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);
}
static void put32(uint8_t *p,uint32_t v)
{
    put16(p,(uint16_t)v);put16(p+2,(uint16_t)(v>>16));
}
static uint8_t page_read(uint8_t index,uint8_t *data)
{
    return u6_read_page((uint16_t)index*PAGE_SIZE,data);
}
static uint8_t page_write(uint8_t index)
{
    return u6_write_page((uint16_t)index*PAGE_SIZE,page) &&
           page_read(index,check) && !memcmp(page,check,PAGE_SIZE);
}
static uint8_t valid_record(void)
{
    return page[0]==RECORD_TAG && page[1]==RECORD_VER &&
           page[8]<=3 && (page[9]<PROFILE_SEALS || (!page[8]&&page[9]==NO_SEAL)) &&
           get16(page+10)<=MAX_STEPS && get16(page+12)<=MAX_STEPS && !crc16(page,PAGE_SIZE);
}
static uint8_t initialize_u6(void)
{
    uint8_t index;
    /* Verify all addressed blocks before touching a foreign format. */
    for(index=0;index<PAGE_COUNT;index+=16)
        if(power_fail()||!page_read(index,check))return 0;
    memset(page,255,PAGE_SIZE);
    for(index=1;index<PAGE_COUNT;index++){
        if(power_fail()||!page_read(index,check))return 0;
        if(memcmp(page,check,PAGE_SIZE) && !page_write(index))return 0;
    }
    if(power_fail())return 0;
    memcpy(page,header,PAGE_SIZE);
    return page_write(0);
}
void position_check_limits(void)
{
    uint8_t i;
    if(!pending_mask)return;
    for(i=0;i<2;i++){
        axis_t *axis=&pd.axis[i];
        uint8_t end=(pd.raw_ends>>(2*i))&3u;
        uint16_t pos=pending_pos[i];
        if(!(pending_mask&(1u<<i)) || axis->steps<2 || pos>axis->steps || end==3 ||
           (end==1&&pos!=0) || (end==2&&pos!=axis->steps))continue;
        axis->pos=pos;
        axis->angle=axis->lo+(int32_t)((float)pos*(axis->hi-axis->lo)/axis->steps+0.5f);
        axis->valid=1;
    }
    pending_mask=0;
}

/* A failed write, stale entry, or partially programmed seal cannot recover
 * an old checkpoint. Unformatted EEPROM receives its format page last. */
void position_init(void)
{
    uint8_t i,latest=0,mask=0,seal=NO_SEAL;
    pending_mask=0;
    sequence=0;journal_epoch=0;next_page=1;
    online=changed=power_latched=0;
    last_save=last_profile=0;
    if(power_fail()||!page_read(0,page))return;
    if(memcmp(page,header,PAGE_SIZE)){
        online=initialize_u6();
        if(!online)pd.io_fault|=U6_FAULT;
        return;
    }
    for(i=1;i<PAGE_COUNT;i++){
        if(power_fail()||!page_read(i,page)){pd.io_fault|=U6_FAULT;return;}
        if(valid_record() && (!latest || (int16_t)(get16(page+2)-sequence)>0)){
            latest=i;sequence=get16(page+2);journal_epoch=get32(page+4);
            mask=page[8];seal=page[9];pending_pos[0]=get16(page+10);pending_pos[1]=get16(page+12);
        }
    }
    online=1;
    if(!latest)return;
    next_page=latest==PAGE_COUNT-1?1:latest+1;
    if(mask&&journal_epoch&&journal_epoch==profile_epoch&&seal==profile_live_seal)
        pending_mask=mask;
}

uint8_t position_power_latched(void){return power_latched;}

uint8_t position_changing(void)
{
    if(power_fail())position_power_loss();
    if(power_latched||!profile_spend())return 0;
    if(power_fail()){position_power_loss();return 0;}
    pending_mask=0;changed=1;
    return 1;
}

static uint8_t recovered_mask(void)
{
    uint8_t i,mask=0;
    for(i=0;i<2;i++){
        const axis_t *a=&pd.axis[i];
        if(a->valid&&!a->fault&&a->steps>=2&&a->pos>=0&&a->pos<=a->steps)mask|=1u<<i;
    }
    return mask;
}
static uint8_t checkpoint(uint32_t epoch,uint8_t mask,uint8_t seal)
{
    uint16_t crc;
    uint8_t i,slot=next_page;
    next_page=slot==PAGE_COUNT-1?1:slot+1;
    memset(page,0,PAGE_SIZE);
    page[0]=RECORD_TAG;page[1]=RECORD_VER;
    put16(page+2,++sequence);put32(page+4,epoch);
    page[8]=mask;page[9]=seal;
    for(i=0;i<2;i++)if(mask&(1u<<i))put16(page+10+2*i,(uint16_t)pd.axis[i].pos);
    crc=crc16(page,14);put16(page+14,crc);
    if(!page_write(slot)){pd.io_fault|=U6_FAULT;return 0;}
    journal_epoch=epoch;
    pd.io_fault&=(uint8_t)~U6_FAULT;
    return 1;
}
static uint32_t next_epoch(void)
{
    uint32_t previous=profile_epoch;
    if(journal_epoch>previous)previous=journal_epoch;
    return previous==UINT32_MAX?1:previous+1;
}

void position_service(void)
{
    uint8_t mask,recycle,profile_due;
    uint32_t epoch;
    if(power_fail()){position_power_loss();return;}
    if(power_latched||pd.axis[0].dir||pd.axis[1].dir)return;
    profile_due=pd.now-last_profile>=SAVE_MS;
    if(profile_due){
        if(!profile_epoch&&online&&!profile_full()&&(pd.dirty||pd.axis[0].steps||pd.axis[1].steps)){
            last_profile=pd.now;profile_due=0;
            profile_begin_epoch(next_epoch());
        }else if(pd.dirty&&!profile_full()){
            last_profile=pd.now;profile_due=0;persist();
        }else if(pd.dirty&&!online&&!profile_epoch){
            last_profile=pd.now;profile_due=0;profile_recycle(0);
        }
    }
    if(!online||(!changed&&!pd.dirty)||pd.now-last_save<SAVE_MS)return;
    if(pd.dirty&&(!profile_full()||!profile_due))return;
    mask=recovered_mask();
    recycle=!profile_epoch || profile_next_seal>=PROFILE_SEALS-1u || pd.dirty;
    if(recycle&&!profile_due)return;
    if(!mask&&!pd.dirty)return;
    if(!profile_spend())return;
    last_save=pd.now;
    epoch=recycle?next_epoch():profile_epoch;
    /* Protect against interrupted sector erase: publish the new epoch to
     * U6 first. Old internal seals cannot authorize that checkpoint. */
    if(!checkpoint(epoch,mask,mask?(recycle?0:profile_next_seal):NO_SEAL))return;
    if(power_fail()){position_power_loss();return;}
    if(recycle){
        last_profile=pd.now;
        if(!profile_recycle(epoch))return;
    }
    if(mask&&!profile_arm())return;
    changed=0;
}

void position_power_loss(void)
{
    uint8_t moving,mask=0,seal=NO_SEAL,arm=0;
    if(power_latched)return;
    moving=pd.axis[0].dir||pd.axis[1].dir;
    power_latched=1;
    power_outputs_off();
    drive_power_loss(moving);
    if(!online)return;
    if(!moving&&!pd.dirty&&profile_epoch){
        mask=recovered_mask();
        if(mask){
            if(profile_next_seal<PROFILE_SEALS&&profile_spend()){
                seal=profile_next_seal;arm=1;
            }else mask=0;
        }
    }
    if(!mask && !profile_spend())return;
    if(checkpoint(profile_epoch,mask,seal)&&arm)profile_arm();
}
