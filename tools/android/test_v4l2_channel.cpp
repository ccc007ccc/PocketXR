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
    int pair[2];
    require(socketpair(AF_UNIX,SOCK_SEQPACKET,0,pair)==0,"socketpair");
    Fd a,b; a.value=pair[0]; b.value=pair[1];
    timeouts(a.value,500); timeouts(b.value,500);
    std::vector<uint8_t> source(chunk+123),dest(source.size());
    for(size_t i=0;i<source.size();++i) source[i]=uint8_t(i);
    post(a.value,{Encoded,1,2,77,1,uint32_t(source.size()),1234567890123});
    auto m=next(b.value);
    assert(m.kind==Encoded && m.eye==1 && m.slot==2 && m.frame==77 && m.pts==1234567890123);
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
