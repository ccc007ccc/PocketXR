// SPDX-License-Identifier: GPL-3.0-or-later
#include "v4l2_channel.h"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace pocketxr::v4l2;

int main() {
    Config cfg{.width=1548,.height=1656,.hz=72,.mbps=30,.seconds=1,.hevc=1};
    assert(cfg.valid());
    auto invalid=cfg; invalid.width=1549; assert(!invalid.valid());
    invalid=cfg; invalid.mbps=201; assert(!invalid.valid());
    invalid=cfg; invalid.hevc=2; assert(!invalid.valid());
    invalid=cfg; invalid.version=0; assert(!invalid.valid());
    invalid=cfg; invalid.version=0x50585201; assert(!invalid.valid());
    invalid=cfg; invalid.version=0x50585202; assert(!invalid.valid());
    assert(!operating_request("compare",72,false,true));
    assert(operating_request("compare",72,true,false)==72);
    assert(operating_request("compare",72,true,true)==120);
    assert(operating_request("90",72,false,false)==90);
    assert(!operating_request("90",120,true,true) && !operating_request("",72,true,false));
    OperatingRate rate;
    unsigned rates[]={72,72}, writes=0;
    auto set=[&](unsigned i,unsigned hz){ ++writes; rates[i]=hz; return true; };
    auto check=[&](unsigned i,unsigned hz){ return rates[i]==hz; };
    assert(!rate.apply(0,72,set,check) && !writes);
    assert(rate.apply(72,72,set,check)==72 && !writes);
    assert(rate.apply(120,72,set,check)==120 && writes==2);
    assert(rate.apply(120,72,set,check)==120 && writes==2);
    assert(rate.apply(72,72,set,check)==72 && writes==4);
    auto clamp=[&](unsigned i,unsigned hz){ return set(i,i && hz==120 ? 90 : hz); };
    assert(!rate.apply(120,72,clamp,check) && rates[0]==72 && rates[1]==72);
    assert(!rate.apply(120,72,set,check) && writes==8);
    OperatingRate unsupported;
    rates[1]=90;
    assert(!unsupported.apply(120,72,set,check) && writes==8);
    rates[1]=72;
    OperatingRate rejected;
    auto reject=[&](unsigned i,unsigned hz){return !i && set(i,hz);};
    assert(!rejected.apply(120,72,reject,check) && rates[0]==72);
    OperatingRate stuck;
    assert(stuck.apply(120,72,set,check)==120);
    try { stuck.apply(72,72,reject,check); return 1; } catch(const std::runtime_error &) {}
    assert(!ControlResult{}.verified(0));
    ControlReport report{{0,0,0},{0,0,1}};
    assert(report.priority.verified(0) && report.low_latency.verified(1));
    assert(!report.low_latency.verified(0));
    report.low_latency.get_error=EIO;
    assert(!report.low_latency.verified(1));
    Backlog backlog;
    for(int i=0;i<3;++i) backlog.observe(21,10,3);
    assert(backlog.capacity()==3);
    backlog.observe(21,10,3);
    assert(backlog.capacity()==2);
    for(int i=0;i<32;++i) backlog.observe(14,10,2);
    assert(backlog.capacity()==2);
    for(int i=0;i<15;++i) backlog.observe(14,10,1);
    backlog.observe(14,10,2);
    for(int i=0;i<15;++i) backlog.observe(14,10,1);
    assert(backlog.capacity()==2);
    backlog.observe(14,10,1);
    assert(backlog.capacity()==3);
    int pair[2];
    require(socketpair(AF_UNIX,SOCK_SEQPACKET,0,pair)==0,"socketpair");
    Fd a,b; a.value=pair[0]; b.value=pair[1];
    timeouts(a.value,500); timeouts(b.value,500);
    std::vector<uint8_t> source(chunk+123),dest(source.size());
    for(size_t i=0;i<source.size();++i) source[i]=uint8_t(i);
    post(a.value,{Encoded,1,2,77,1,uint32_t(source.size()),1234567890123,1234567890123456,1234567891123456,120});
    auto m=next(b.value);
    assert(m.kind==Encoded && m.eye==1 && m.slot==2 && m.frame==77 && m.pts==1234567890123);
    assert(m.dqbuf_ns-m.qbuf_ns==1000000 && m.operating_hz==120);
    transfer(a.value,source.data(),m.bytes);
    receive(b.value,dest.data(),m.bytes);
    assert(source==dest);
    post(b.value,{Error,0,0,0,0,5}); transfer(b.value,"QBUF!",5);
    try { next(a.value); return 1; }
    catch(const std::runtime_error &e) { assert(std::string(e.what())=="QBUF!"); }
    transfer(b.value,"x",1);
    try { next(a.value); return 1; } catch(const std::runtime_error &) {}
    shutdown(b.value,SHUT_RDWR);
    try { post(a.value,{Stop}); return 1; } catch(const std::runtime_error &) {}
    try { next(a.value); return 1; } catch(const std::runtime_error &) {}
    std::cout<<"V4L2 settings, packet boundaries, errors and disconnects passed\n";
}
