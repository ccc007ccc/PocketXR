// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/stream_traffic.h"
#include <cassert>
#include <iostream>
#include <unistd.h>

static void check_socket(bool ipv4) {
    const int fd=socket(AF_INET6,SOCK_DGRAM,0);
    assert(fd>=0);
    const int level=ipv4 ? IPPROTO_IP : IPPROTO_IPV6;
    const int option=ipv4 ? IP_TOS : IPV6_TCLASS;
    auto value=[&] {
        int result=-1;
        socklen_t size=sizeof(result);
        assert(getsockopt(fd,level,option,&result,&size)==0);
        return result;
    };
    const int ecn=2;
    assert(setsockopt(fd,level,option,&ecn,sizeof(ecn))==0);
    for(auto mode:{"", "0", "compare", "unknown"}) {
        pocketxr::StreamTraffic traffic;
        assert(traffic.configure(fd,ipv4,mode,false));
        assert(traffic.before_send(fd,64));
        assert(traffic.dscp()==-1 && value()==ecn);
    }
    pocketxr::StreamTraffic compare;
    assert(compare.configure(fd,ipv4,"compare",true));
    // One eye may finish a frame later than the other at a block boundary.
    for(int frame:{0,63,64,63,64,127,128,191,192,255,256,320,448}) {
        assert(compare.before_send(fd,frame));
        int expected=frame%256>=64 && frame%256<192 ? 34 : 0;
        assert(compare.dscp()==expected && value()==(expected<<2|ecn));
    }
    pocketxr::StreamTraffic enabled;
    assert(enabled.configure(fd,ipv4,"1",false));
    assert(enabled.before_send(fd,0) && enabled.dscp()==34 && value()==(34<<2|ecn));
    pocketxr::StreamTraffic preset;
    assert(!preset.configure(fd,ipv4,"compare",true));
    assert(preset.before_send(fd,0) && value()==(34<<2|ecn));
    close(fd);
    assert(!compare.before_send(-1,64));
    assert(compare.dscp()==-1 && compare.before_send(-1,65));
}

int main() {
    check_socket(true);
    check_socket(false);
    std::cout << "UDP stream marking and fallback passed\n";
}
