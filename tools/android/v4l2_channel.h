// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <stdexcept>
#include <system_error>
#include <sys/socket.h>
#include <unistd.h>

namespace pocketxr::v4l2 {
// One private SOCK_SEQPACKET channel per session. Only the initial buffer
// registration transfers descriptors. No raw video travels over the channel.
constexpr uint32_t slots=4, max_bytes=64*1024*1024, chunk=65536;
struct Config {
    uint32_t version=0x50585201, width, height, hz, mbps, seconds, hevc;
    bool valid() const {
        return version==0x50585201 && width>=128 && width<=4096 && !(width&1) &&
            height>=128 && height<=4096 && !(height&1) && hz>=1 && hz<=120 &&
            mbps>=10 && mbps<=200 && seconds>=1 && seconds<=5 && hevc<=1;
    }
};
enum Kind : uint32_t { Layout, Ready, Frame, Release, Encoded, Rate, Applied, Rejected, Stop, Done, Error };
struct Message {
    Kind kind;
    uint32_t eye=0, slot=0, frame=0, flags=0, bytes=0;
    int64_t pts=0;
};
struct Fd {
    int value=-1;
    Fd()=default;
    Fd(const Fd &)=delete;
    Fd &operator=(const Fd &)=delete;
    ~Fd() { if(value>=0) close(value); }
};
inline void require(bool ok,const char *text) { if(!ok) throw std::runtime_error(text); }
inline void timeouts(int fd,int ms) {
    timeval t{ms/1000,(ms%1000)*1000};
    require(!setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t)) &&
            !setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t)),"V4L2 socket timeout setup");
}
inline void transfer(int fd,const void *data,uint32_t size) {
    auto *p=static_cast<const uint8_t *>(data);
    while(size) {
        auto n=std::min(chunk,size);
        auto sent=TEMP_FAILURE_RETRY(send(fd,p,n,MSG_NOSIGNAL));
        if(sent<0) throw std::system_error(errno,std::generic_category(),"V4L2 send");
        require(sent==n,"Short V4L2 socket write");
        size-=n; p+=n;
    }
}
inline void receive(int fd,void *data,uint32_t size) {
    auto *p=static_cast<uint8_t *>(data);
    while(size) {
        auto n=std::min(chunk,size);
        auto received=TEMP_FAILURE_RETRY(recv(fd,p,n,MSG_TRUNC));
        if(received<0) throw std::system_error(errno,std::generic_category(),"V4L2 receive");
        require(received!=0,"V4L2 helper disconnected");
        require(received==n,"Invalid V4L2 packet size");
        size-=n; p+=n;
    }
}
inline void post(int fd,const Message &m) { transfer(fd,&m,sizeof(m)); }
inline Message next(int fd) {
    Message m{};
    receive(fd,&m,sizeof(m));
    if(m.kind==Error) {
        char reason[512]{};
        require(m.bytes && m.bytes<sizeof(reason),"Invalid V4L2 failure report");
        receive(fd,reason,m.bytes);
        throw std::runtime_error(reason);
    }
    return m;
}
}
