// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace pocketxr {
// The receiver advertises card support in the unused app-list locale variant.
// Older builds share the same packet layout but display toast bytes verbatim.
inline constexpr char notification_variant_v1[]="PocketXR-PXN1";
inline constexpr char notification_variant[]="PocketXR-PXN2";

struct NotificationStyle {
    int scale=80, opacity=50, blur=2, seconds=3, show_icon=1;
};

struct Notification {
    std::string_view title, body, card_fields;
    NotificationStyle style;
    std::string preview() const {
        auto shorten=[](std::string_view s,size_t count) {
            size_t i=0;
            while(i<s.size() && count) {
                ++i; --count;
                while(i<s.size() && (static_cast<unsigned char>(s[i])&0xc0)==0x80) ++i;
            }
            return std::string(s.substr(0,i))+(i<s.size()?"…":"");
        };
        return shorten(title,20)+(body.empty()?"":"\n"+shorten(body,28));
    }
};

// PXN1: package, title, body, 64 px PNG. PXN2 appends scale, opacity, blur,
// duration and icon visibility. A hidden body or icon is omitted at the source.
inline std::optional<Notification> parse_notification(std::string_view message) {
    const bool styled=message.starts_with("PXN2\t");
    if(message.size()>32768 || (!styled && !message.starts_with("PXN1\t")) ||
       message.find_first_of("\r\n\0",0,3)!=std::string_view::npos) return std::nullopt;
    message.remove_prefix(5);
    std::array<std::string_view,9> fields;
    const size_t count=styled?9:4;
    size_t start=0, common_end=message.size();
    for(size_t i=0;i+1<count;++i) {
        const auto end=message.find('\t',start);
        if(end==std::string_view::npos) return std::nullopt;
        if(i==3) common_end=end;
        fields[i]=message.substr(start,end-start);
        start=end+1;
    }
    fields[count-1]=message.substr(start);
    if(fields[count-1].contains('\t')) return std::nullopt;
    if(fields[0].empty() || fields[0].size()>256 || fields[1].empty() ||
       fields[1].size()>384 || fields[2].size()>1024 || fields[3].size()>24576) return std::nullopt;
    NotificationStyle style;
    if(styled) {
        auto read=[](std::string_view value,int &number,int low,int high) {
            if(value.empty() || value.size()>3 || value.front()=='-') return false;
            const auto end=value.data()+value.size();
            auto [p,ec]=std::from_chars(value.data(),end,number);
            return ec==std::errc{} && p==end && number>=low && number<=high;
        };
        if(!read(fields[4],style.scale,60,120) || !read(fields[5],style.opacity,10,100) ||
           !read(fields[6],style.blur,0,3) || !read(fields[7],style.seconds,1,10) ||
           !read(fields[8],style.show_icon,0,1) || (!style.show_icon && !fields[3].empty())) return std::nullopt;
    }
    return Notification{fields[1],fields[2],message.substr(0,common_end),style};
}

inline std::optional<std::string> notification_for_receiver(std::string message,std::string_view variant) {
    auto card=parse_notification(message);
    if(!card) return std::nullopt;
    if(variant==notification_variant) return message;
    if(variant==notification_variant_v1) return std::string("PXN1\t").append(card->card_fields);
    return card->preview();
}
}
