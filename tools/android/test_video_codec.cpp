// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/video_codec.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace pocketxr;
    for(int phone=0;phone<8;++phone) for(int peer=0;peer<8;++peer) {
        const int common=phone & peer;
        for(int preference=-1;preference<=8;++preference) {
            const auto codec=choose_codec(preference,phone,peer);
            assert((codec==Codec::Auto)==!common);
            if(common) assert(common & bit(codec));
            if((preference==1 || preference==2 || preference==4) && (common & preference))
                assert(bit(codec)==preference);
            else assert(codec==choose_codec(0,phone,peer));
        }
    }
    assert(choose_codec(0,7,7)==Codec::HEVC);
    assert(choose_codec(4,3,7)==Codec::HEVC);
    assert(choose_codec(1,7,2)==Codec::AVC);
    assert(choose_codec(4,7,5)==Codec::AV1);
    assert(choose_codec(0,6,6)==Codec::AV1);
    std::cout<<"Video codec negotiation passed\n";
}
