// CPU integration with real HUD, RTU scheduling, token and drive packet code.
#include "modbus_bus.hpp"
#include <cassert>
#include <cstring>
#include <deque>
#include <iostream>
extern "C" {
#include "pd.h"
uint8_t u6_read_page(uint16_t addr,uint8_t *data){(void)addr;(void)data;return 0;}
uint8_t u6_write_page(uint16_t addr,const uint8_t *data){(void)addr;(void)data;return 0;}
uint8_t power_fail(void){return 0;}
void power_outputs_off(void){}

void motor(uint8_t,uint8_t){}
uint8_t nv_read(uint16_t){return 255;}
uint8_t nv_write(uint16_t,uint8_t){return 0;}
uint8_t nv_erase(void){return 0;}
}
using namespace forkrot;
struct Pipe : HudTransport {
    mb::Bus *bus;
    uint32_t now=0;
    bool sendHud(const HudEndpoint &e,const uint8_t *p,size_t n) override {
        return e.uart && bus->enqueue(uint8_t(e.address),p,n,now);
    }
};
static void check_coordinates(){
    Controller c;Protocol p(c);
    auto &o=p.orientation;
    o.azOffset=20;o.elOffset=5;o.externalWorld=true;o.mobile=true;
    assert(o.update(60,10)&&!o.update(360,11));
    c.feedback(350,20,true,true);
    assert(p.line("C2",11).reply=="AZ=070 EL=025\r\n");
    assert(p.line("p",11,true).reply=="70.000000\n25.000000\n");
    assert(p.report(11)==p.rotorName+"@700");
    assert(p.datagram("<PST><AZ>?</AZ></PST>",12).reply=="AZ:70.0\r");
    for(auto x:{"<PST><AZIMUTH>90</AZIMUTH></PST>",
                "<N1MMRotor><rotor>*</rotor><goazi>90</goazi></N1MMRotor>"}){
        assert(p.datagram(x,13).result==Result::Pending&&c.pending.az==370);
    }
    assert(p.line("P 90 25",14,true).result==Result::Pending&&c.pending.az==370&&c.pending.el==20);
    assert(p.line("W100 091",15).result==Result::Invalid&&c.pending.az==370);
    assert(p.line("W100 025",2010).result==Result::Invalid&&c.pending.az==370);
    assert(p.report(2010).empty()&&p.line("C",2010).reply=="?>\r\n");
    assert(o.update(60,2011));c.feedback(350,105,true,true);
    auto w=o.position(c,2012);assert(w.az==250&&w.el==70);
    assert(o.resolve(c,w,Frame::World,2012)&&w.az==350&&w.el==105);
    Target zenith{0,90,true,true};
    assert(o.resolve(c,zenith,Frame::World,2012)&&zenith.az==350&&zenith.el==85);
    Target az{260,0,true,false};
    assert(o.resolve(c,az,Frame::World,2012)&&az.az==360&&!az.hasEl);
    Target el{0,60,false,true};
    assert(o.resolve(c,el,Frame::World,2012)&&!el.hasAz&&el.el==115);
    assert(Orientation::turn(0,180,{0,450})==0);
    assert(Orientation::turn(350,0,{-180,180})==-10);
    assert(Orientation::turn(0,358,{0,450})==360);
    assert(std::isnan(Orientation::turn(10,100,{40,270})));
    assert(c.setRange({40,270},AZ_CUSTOM));c.feedback(100,20,true,true);
    Target inaccessible{90,0,true,false};
    assert(!o.resolve(c,inaccessible,Frame::World,2012)&&inaccessible.az==90);
    c.feedback(100,0,true,false);
    assert(p.report(2012).empty());
    o.externalWorld=false;
    assert(!p.report(2012).empty()&&p.line("C2",2012).reply=="?>\r\n");
    std::cout<<"PASS frames, overlap, tie, zenith, TTL, GS-232, Hamlib, N1MM, PstRotator\n";
}
int main(){
    check_coordinates();
    init_drive(111);
    Controller a,b;
    Protocol pa(a),pb(b);
    Hud ha(a,pa),hb(b,pb);
    ha.config.role=hb.config.role=DeviceRole::Hud;
    ha.config.uart=hb.config.uart=true;
    ha.begin(21,222);hb.begin(31,333);
    mb::Bus ba(a,ha),bb(b,hb);
    ModbusConfig cfg;cfg.bus=1;cfg.count=2;
    assert(ba.begin(cfg,true,222,0));cfg.node=202;assert(bb.begin(cfg,true,333,0));
    mb::Bus *bus[]={&ba,&bb};Hud *hud[]={&ha,&hb};Pipe pipes[2];
    for(int i=0;i<2;i++){pipes[i].bus=bus[i];hud[i]->setTransport(&pipes[i]);}
    struct Exchange {mb::Frame f;int source;uint32_t due;};
    std::deque<Exchange> queue;
    uint32_t us=0,freeAt=0;bool lost=false;
    auto run=[&](unsigned ms,uint8_t limits=0){
        while(ms--){
            const uint32_t now=us/1000;
            tick_drive(limits,1);
            for(auto &p:pipes)p.now=now;
            auto send=[&](const mb::Frame &f,int source){
                if(us<freeAt)return false;
                freeAt=us+f.size*96+2000;
                if(!lost&&source==2){lost=true;return true;}
                queue.push_back({f,source,freeAt});return true;
            };
            if(!queue.empty()&&us>=queue.front().due){
                auto p=queue.front();queue.pop_front();p.f.at=us-2000;
                if(p.source!=2){
                    std::memcpy(buf,p.f.data,p.f.size);
                    mb::Frame answer;
                    answer.size=packet(p.f.size,1);
                    if(answer.size){
                        std::memcpy(answer.data,buf,answer.size);
                        assert(answer.valid()&&send(answer,2));
                    }
                }
                for(int i=0;i<2;++i)if(i!=p.source)
                    bus[i]->receive(p.f,us,now,[&](const mb::Frame &f){return send(f,i);},
                        [&](uint8_t address,const uint8_t *data,size_t n,uint32_t at){
                            hud[i]->receive({address,4534,true},data,n,at);
                        });
            }
            for(int i=0;i<2;i++){
                bus[i]->service(us,now,us>=freeAt,[&](const mb::Frame &f){return send(f,i);});
                hud[i]->service(now);
            }
            us+=1000;
        }
    };
    constexpr uint64_t node=0x020000003050ULL;
    run(1200);
    for(auto h:hud)assert(h->discover({1,4534,true}));
    run(2100);
    assert(lost&&pd.protocol==MODBUS&&ba.passes()&&bb.passes());
    for(auto h:hud){
        assert(h->peer(node));
        assert(h->add(node,{1,4534,true},"PD-3050")&&h->select(node));
    }
    run(2100);
    assert(pa.drive.fresh(pd.now)&&pb.drive.fresh(pd.now));
    assert(!a.axes[0].calibrated&&!b.axes[1].calibrated);
    assert(a.target({45,0,true,false},false,pd.now)==Result::NotCalibrated);
    for(unsigned retry=0;!ha.profile(1,0,-60,390,pa.drive.revision,pd.now);++retry){assert(retry<200);run(1);}
    run(1800);
    assert(pd.axis[0].lo==-60000&&pd.revision==2&&pb.drive.revision==2);
    assert(!hb.profile(1,0,0,450,1,pd.now));
    assert(pa.line("C2",pd.now).reply=="?>\r\n"&&pa.report(pd.now).empty());
    assert(pa.line("p",pd.now,true).reply=="RPRT -1\n");
    auto hold=[&](uint32_t gesture,float speed,int ms){
        for(int j=0;j<ms;j+=40){
            const auto result=a.manualDrive(2,22,gesture,j+1,1,speed,0,false,pd.now,250);
            assert(result==Result::Deferred||result==Result::Ok);
            run(40);
        }
        assert(a.manualDrive(2,22,gesture,ms+1,1,0,0,true,pd.now,250)!=Result::Invalid);
        run(180);assert(!pd.axis[0].dir);
    };
    hold(1,-1,640);
    assert(pd.axis[0].pos<0);
    run(12,4);
    hold(2,1,1000);
    assert(pd.axis[0].pos>0);
    run(12,8);run(800);
    assert(pd.axis[0].steps>0&&a.axes[0].calibrated&&!b.axes[1].calibrated);
    for(unsigned n=0;!hb.profile(2,0,0,0,2,pd.now);++n){assert(n<300);run(1);}
    run(800);
    assert(pd.axis[0].steps==0&&pd.revision==3);
    init_drive(112);assert(set_range(1,0,-60000,390000)==OK);
    pd.now=us/1000;
    pd.axis[0].steps=450;pd.axis[1].steps=180;
    run(20,5);run(4200);
    assert(a.axes[0].calibrated&&b.axes[1].calibrated);
    pa.orientation.externalWorld=true;
    pa.orientation.azOffset=20;pa.orientation.elOffset=5;
    pa.orientation.mobile=true;assert(pa.orientation.update(60,pd.now));
    assert(pa.line("W070 025",pd.now).result==Result::Deferred);
    run(550);
    assert(pd.axis[0].target==-10000&&pd.axis[1].target==20000);
    b.stopNow(-1,pd.now);
    run(800);
    assert(!pd.axis[0].dir&&!pd.axis[1].dir&&pd.stops);
    run(1200);
    assert(pa.line("W030 045",pd.now).result!=Result::Deferred);
    assert(pb.line("W030 045",pd.now).result==Result::Deferred);
    run(600);
    assert(pd.axis[0].target==30000&&pd.axis[1].target==45000);
    std::cout<<"PASS MTR/1: 201+202, loss, discovery, range, stop, world and mechanical\n";
}
