// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/notification.h"
#include <cassert>

int main() {
    using pocketxr::parse_notification;
    auto sample=parse_notification("PXN1\torg.test\t周末骑行 🚲\t明天见！\tiVBORw0KGgo");
    assert(sample && sample->preview()=="周末骑行 🚲\n明天见！");
    assert(parse_notification("PXN1\torg.test\t音乐\t\t")->preview()=="音乐");
    auto text=parse_notification("PXN1\torg.test\t1234567890123456789🎵标题\t123456789012345678901234567八九十\t");
    assert(text && text->preview()=="1234567890123456789🎵…\n123456789012345678901234567八…");
    assert(sample->style.scale==80 && sample->style.opacity==50 && sample->style.blur==2 &&
           sample->style.seconds==3 && sample->style.show_icon);
    const std::string styled="PXN2\torg.test\t标题 🏠\t\t\t60\t10\t0\t1\t0";
    auto card=parse_notification(styled);
    assert(card && card->style.scale==60 && card->style.opacity==10 && !card->style.blur &&
           card->style.seconds==1 && !card->style.show_icon);
    const std::string largest="PXN2\torg.test\t标题 🏠\t内容\tiVBORw0KGgo\t120\t100\t3\t10\t1";
    card=parse_notification(largest);
    assert(card && card->style.scale==120 && card->style.opacity==100 && card->style.blur==3 &&
           card->style.seconds==10 && card->style.show_icon);
    using pocketxr::notification_for_receiver;
    assert(notification_for_receiver(styled,pocketxr::notification_variant)==styled);
    assert(notification_for_receiver(styled,pocketxr::notification_variant_v1)=="PXN1\torg.test\t标题 🏠\t\t");
    assert(notification_for_receiver(largest,pocketxr::notification_variant_v1)=="PXN1\torg.test\t标题 🏠\t内容\tiVBORw0KGgo");
    assert(notification_for_receiver(largest,"")=="标题 🏠\n内容");
    assert(notification_for_receiver(styled,"other")=="标题 🏠");
    assert(!notification_for_receiver("PXN2\tbad",""));
    for(auto s:{"PXN1","PXN1\tx\t\ttext\ticon","PXN1\torg\ttitle\ttext","PXN2\torg\ttitle\ttext\ticon",
                "PXN1\tx\ty\tz\ticon\textra","PXN1\tx\ty\nz\tfoo\t"}) assert(!parse_notification(s));
    for(auto s:{"59\t50\t2\t3\t1","121\t50\t2\t3\t1","80\t9\t2\t3\t1","80\t101\t2\t3\t1",
                "80\t50\t4\t3\t1","80\t50\t2\t0\t1","80\t50\t2\t11\t1","80\t50\t2\t3\t2",
                "80\t50\t2\t3\t-0","80\t50\t2\t3\t","80\t50\t2x\t3\t0","80\t50\t2\t3\t1\t0"})
        assert(!parse_notification(std::string("PXN2\torg\ttitle\t\t\t")+s));
    assert(!parse_notification("PXN2\torg\ttitle\t\ticon\t80\t50\t2\t3\t0"));
    assert(!parse_notification(styled+std::string(1,'\0')));
    assert(!parse_notification("PXN1\torg\ttitle\ttext\t"+std::string(24577,'x')));
}
