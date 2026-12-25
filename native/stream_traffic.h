// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <netinet/in.h>
#include <string_view>
#include <sys/socket.h>

namespace pocketxr {
// One connected UDP socket carries both eyes. Audio and control use TCP
// and retain their own traffic class.
class StreamTraffic {
    int level=0, option=0, original=0, current=-1;
    bool compare=false;

    bool read(int fd,int &value) const {
        socklen_t size=sizeof(value);
        return getsockopt(fd,level,option,&value,&size)==0 && size==sizeof(value);
    }
    bool apply(int fd,int target) {
        if(current==target) return true;
        if(setsockopt(fd,level,option,&target,sizeof(target))==0 && read(fd,current) && current==target)
            return true;
        // Marking is optional. Stop the experiment if the kernel refuses it.
        compare=false;
        setsockopt(fd,level,option,&original,sizeof(original));
        current=-1;
        return false;
    }
    int video() const { return (34<<2) | (original&3); } // AF41, preserve ECN.
public:
    int dscp() const { return current<0 ? -1 : current>>2; }
    bool configure(int fd,bool ipv4,std::string_view mode,bool capture) {
        compare=capture && mode=="compare";
        if(!compare && mode!="1") return true;
        level=ipv4 ? IPPROTO_IP : IPPROTO_IPV6;
        option=ipv4 ? IP_TOS : IPV6_TCLASS;
        if(!read(fd,original) || (original>>2)!=0) {
            compare=false; // Leave preconfigured sockets alone.
            return false;
        }
        current=original;
        return compare || apply(fd,video());
    }
    bool before_send(int fd,int frame) {
        if(!compare) return true;
        // ABBA by video ID, including both eyes even if outputs interleave.
        int block=(frame/64)%4;
        return apply(fd,block==1 || block==2 ? video() : original);
    }
};
}
