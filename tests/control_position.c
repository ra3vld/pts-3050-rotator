#include "pd.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t internal[512], external[2048], pwm, failed, loads_off, raw;
static unsigned internal_writes, profile_bytes, erases, normal_writes, emergency_writes;
static unsigned wear[128];
static uint32_t last_normal;
static uint8_t normal_seen, formatting, u6_available;
static int cut_after, fail_iap;
static uint8_t torn_erase;
static uint32_t boot_id;

void motor(uint8_t phase,uint8_t outputs)
{
    assert(phase<16&&outputs<16);
    assert(!outputs||(!loads_off&&!failed));
    pwm=outputs;
}
void power_outputs_off(void){pwm=0;loads_off=1;}
uint8_t power_fail(void){return failed;}
uint8_t nv_read(uint16_t addr){assert(addr<sizeof internal);return internal[addr];}
uint8_t nv_write(uint16_t addr,uint8_t byte)
{
    assert(addr<sizeof internal);
    if(fail_iap)return 0;
    assert(internal[addr]==255); /* No programming the same byte twice per erase. */
    internal[addr]&=byte;
    internal_writes++;
    if(addr<480)profile_bytes++;
    return 1;
}
uint8_t nv_erase(void)
{
    erases++;
    if(torn_erase){
        /* An interrupted erase may remove spent bytes before old seals. */
        for(unsigned i=481;i<512;i+=2)internal[i]=255;
        return 0;
    }
    memset(internal,255,sizeof internal);
    return 1;
}
uint8_t u6_read_page(uint16_t addr,uint8_t *bytes)
{
    assert(!(addr&15)&&addr<sizeof external);
    if(!u6_available)return 0;
    memcpy(bytes,external+addr,16);
    return 1;
}
uint8_t u6_write_page(uint16_t addr,const uint8_t *bytes)
{
    assert(!(addr&15)&&addr<sizeof external);
    assert(u6_available&&!pwm);
    if(!formatting){
        if(failed){assert(loads_off);emergency_writes++;}
        else{
            assert(pd.now>=120000);
            assert(!normal_seen||pd.now-last_normal>=120000);
            last_normal=pd.now;
            normal_seen=1;
            normal_writes++;
            wear[addr/16]++;
        }
    }
    if(cut_after>=0){
        memcpy(external+addr,bytes,(size_t)cut_after);
        return 0;
    }
    memcpy(external+addr,bytes,16);
    return 1;
}

static void boot(uint8_t ends)
{
    failed=loads_off=normal_seen=0;
    init_drive(++boot_id);
    raw=ends;
    for(unsigned i=0;i<8;i++)tick_drive(raw,1);
    assert(!pwm);
}
static void elapsed(uint32_t time)
{
    while(time){
        uint16_t delta=time<=10?1:time>60000?60000:(uint16_t)time;
        tick_drive(raw,delta);
        position_service();
        time-=delta;
    }
}
static void go(int az,int el)
{
    assert(move_to(3,az*1000,el*1000,0)==OK);
    for(unsigned i=0; (pd.axis[0].dir||pd.axis[1].dir)&&i<16000;i++)
        elapsed(1);
    assert(!pwm&&!pd.axis[0].dir&&!pd.axis[1].dir);
    assert(pd.axis[0].angle==az*1000&&pd.axis[1].angle==el*1000);
}
static void setup(void)
{
    memset(internal,255,sizeof internal);
    memset(external,0x36,sizeof external);
    memset(wear,0,sizeof wear);
    normal_writes=emergency_writes=internal_writes=profile_bytes=erases=0;
    cut_after=-1;fail_iap=torn_erase=0;
    u6_available=formatting=1;
    boot(0);
    formatting=0;
    assert(!memcmp(external,"PD3050-U6-",10));
    for(unsigned i=16;i<sizeof external;i++)assert(external[i]==255);

    /* Supply an already measured span, then reference both negative ends. */
    pd.axis[0].steps=360;pd.axis[1].steps=180;pd.dirty=1;
    assert(persist());
    raw=5;
    elapsed(8);
    assert(pd.axis[0].valid&&pd.axis[1].valid);
    raw=0;
    elapsed(8);
}
static void cutoff(void)
{
    failed=1;
    position_service();
    assert(loads_off&&!pwm&&position_power_latched());
}
static void unknown(void)
{
    assert(!pd.axis[0].valid&&!pd.axis[1].valid);
    assert(move_to(3,123000,45000,0)==UNBOUND&&!pwm);
}
static void parked(unsigned az,unsigned el)
{
    assert(pd.axis[0].valid&&pd.axis[1].valid&&!pwm);
    assert(pd.axis[0].pos==(int32_t)az&&pd.axis[1].pos==(int32_t)el);
    assert(!pd.known&&!pd.waiting);
}
static void first_save(void)
{
    setup();
    go(20,30);
    elapsed(119999-pd.now);
    assert(!normal_writes);
    elapsed(1);
    assert(normal_writes==1);
}
static void recovery_cases(void)
{
    first_save();
    boot(0);
    parked(20,30);
    uint8_t saved_external[2048],saved_internal[512];
    memcpy(saved_external,external,sizeof external);
    memcpy(saved_internal,internal,sizeof internal);

    /* No early warning: firmware cannot restore the old parked point. */
    assert(move_to(3,200000,120000,0)==OK&&pwm);
    elapsed(300);
    boot(0);
    unknown();

    memcpy(external,saved_external,sizeof external);
    memcpy(internal,saved_internal,sizeof internal);
    boot(0);
    assert(move_to(1,200000,0,0)==OK&&pwm);
    cutoff();
    assert(emergency_writes==1);
    position_service();
    assert(emergency_writes==1);
    assert(move_to(1,250000,0,0)==UNAVAILABLE&&!pwm);
    boot(0);
    unknown();
    raw=5;
    elapsed(8);
    parked(0,0);

    memcpy(external,saved_external,sizeof external);
    memcpy(internal,saved_internal,sizeof internal);
    boot(0);
    go(22,31);
    unsigned logged=normal_writes;
    cutoff();
    assert(normal_writes==logged&&emergency_writes==2);
    boot(0);
    parked(22,31);

    /* A reboot with a bad sensor must not accept the stored counter. */
    boot(4);
    parked(0,31);

    /* Latest record corruption and interruption at every byte. */
    for(int n=0;n<16;n++){
        memcpy(external,saved_external,sizeof external);
        memcpy(internal,saved_internal,sizeof internal);
        boot(0);
        go(21,29);
        cut_after=n;
        cutoff();
        cut_after=-1;
        boot(0);
        unknown();
    }
    memcpy(external,saved_external,sizeof external);
    memcpy(internal,saved_internal,sizeof internal);
    external[23]^=0x40;
    boot(0);
    unknown();

    /* No movement before an existing seal can be durably invalidated. */
    memcpy(external,saved_external,sizeof external);
    memcpy(internal,saved_internal,sizeof internal);
    boot(0);
    fail_iap=1;
    assert(move_to(3,21000,29000,0)==UNAVAILABLE&&!pwm);
    fail_iap=0;
    boot(0);
    parked(20,30);

    /* An unavailable U6 at boot must not leave its old point authorized. */
    u6_available=0;
    boot(0);
    unknown();
    assert(manual(1,3,1000,1000,100)==OK&&pwm);
    elapsed(50);
    u6_available=1;
    boot(0);
    unknown();
}

static void interrupted_sector_recycle(void)
{
    first_save();
    while(profile_next_seal<PROFILE_SEALS-1u){
        uint32_t deadline=last_normal+120000;
        go(pd.axis[0].pos==25?26:25,30);
        elapsed(deadline-pd.now);
    }
    go(24,31);
    uint32_t before=profile_epoch;
    torn_erase=1;
    elapsed(last_normal+120000-pd.now);
    assert(pd.io_fault&&normal_writes==PROFILE_SEALS);
    torn_erase=0;
    boot(0);
    assert(profile_epoch==before&&profile_live_seal!=NO_SEAL);
    unknown();
}
static void rate_and_wear(void)
{
    first_save();
    unsigned written=internal_writes, erased=erases;
    for(unsigned i=0;i<20;i++)go(21+(i&1u),30);
    assert(normal_writes==1&&internal_writes==written+1&&erases==erased);
    assert(pd.now<240000);
    elapsed(239999-pd.now);
    assert(normal_writes==1);
    elapsed(1);
    assert(normal_writes==2);

    /* Cross the complete U6 ring and several internal sectors. */
    for(unsigned i=0;i<143;i++){
        uint32_t deadline=last_normal+120000;
        go(40+(i&1u),50+(i&1u));
        elapsed(deadline-pd.now);
        assert(normal_writes==i+3);
    }
    assert(wear[0]==0);
    for(unsigned i=1;i<128;i++)assert(wear[i]==1||wear[i]==2);
    assert(erases<14);
    boot(0);
    parked(40,50);
    printf("PASS wear: %u U6 page writes, 127 slots used, %u internal erases\n",normal_writes,erases);
}

static void profile_rate(void)
{
    setup();
    unsigned before=profile_bytes;
    for(int i=1;i<=25;i++){
        assert(set_range(1,0,-1000*i,360000)==OK);
        elapsed(100);
    }
    elapsed(119999-pd.now);
    assert(profile_bytes==before&&pd.dirty);
    elapsed(1);
    assert(profile_bytes==before+PROFILE_SIZE&&!pd.dirty);
    before=profile_bytes;
    for(int i=1;i<=25;i++){
        assert(set_range(1,0,-1000*i,450000)==OK);
        elapsed(100);
    }
    elapsed(239999-pd.now);
    assert(profile_bytes==before&&pd.dirty&&!erases);
    elapsed(1);
    assert(profile_bytes==before+PROFILE_SIZE&&!pd.dirty);
    puts("PASS internal profile rate: 50 changes coalesced into 2 writes");
}

int main(void)
{
    recovery_cases();
    interrupted_sector_recycle();
    rate_and_wear();
    profile_rate();
    puts("PASS U6: initialization, rate limit, stopped recovery, moving cutoff, corrupt/torn records, power output ordering");
}
