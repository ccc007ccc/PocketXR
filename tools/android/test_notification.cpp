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
    for(auto s:{"PXN1","PXN1\tx\t\ttext\ticon","PXN1\torg\ttitle\ttext","PXN2\torg\ttitle\ttext\ticon",
                "PXN1\tx\ty\tz\ticon\textra","PXN1\tx\ty\nz\tfoo\t"}) assert(!parse_notification(s));
}
