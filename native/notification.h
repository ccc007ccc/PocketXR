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
inline constexpr char notification_variant_v2[]="PocketXR-PXN2";
inline constexpr char notification_variant[]="PocketXR-PXN3";

// PXN3 material, ordered like GlassParam on Android. One row per shader vec4.
struct GlassMaterial {
    using Values=std::array<int,32>;
    struct Limit { int low,high; };
    static constexpr std::array<Limit,32> limits{{
        {0,40},{3,32},{1000,2000},{0,20}, // Sigma, Thickness, Index, Dispersion
        {5,50},{20,60},{0,1},{0,1}, // Radius, Exponent, BlurEdge, CastShadow
        {0,255},{0,255},{0,255},{0,120}, // Red, Green, Blue, Opposite
        {1,80},{0,100},{-80,100},{10,80}, // ReflectWidth, Reflect, ReflectEdge, GlowWidth
        {0,100},{-20,20},{-180,180},{0,100}, // Glow, GlowEdge, Direction, Convergence
        {1,80},{0,100},{-24,24},{-24,24}, // Inset, InsetAlpha, InsetX, InsetY
        {1,20},{0,16},{-24,24},{-24,24}, // ShadowBlur, Spread, OffsetX, OffsetY
        {0,255},{0,255},{0,255},{0,100}, // ShadowRed, ShadowGreen, ShadowBlue, ShadowAlpha
    }};
    Values values{24,14,1517,5, 34,40,1,1, 15,30,55,75, 38,24,18,38, 46,4,-45,35, 22,12,0,-6, 7,1,0,5, 0,5,18,24};

    bool parse(std::string_view data) {
        for(size_t i=0;i<values.size();++i) {
            auto comma=data.find(',');
            if((comma==data.npos)!=(i+1==values.size())) return false;
            auto field=data.substr(0,comma);
            if(field.empty() || field.size()>4) return false;
            auto end=field.data()+field.size();
            auto [p,ec]=std::from_chars(field.data(),end,values[i]);
            if(ec!=std::errc{} || p!=end || values[i]<limits[i].low || values[i]>limits[i].high) return false;
            if(comma!=data.npos) data.remove_prefix(comma+1);
        }
        return true;
    }

    std::string encode() const {
        std::string result;
        for(auto value:values) {
            if(!result.empty()) result+=',';
            result+=std::to_string(value);
        }
        return result;
    }
};

struct NotificationStyle {
    int scale=80, opacity=50, blur=2, seconds=3, show_icon=1;
    GlassMaterial glass;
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
// duration and icon visibility. PXN3 adds one comma-delimited material.
// A hidden body or icon is omitted at the source.
inline std::optional<Notification> parse_notification(std::string_view message) {
    const bool glass=message.starts_with("PXN3\t");
    const bool styled=glass || message.starts_with("PXN2\t");
    if(message.size()>32768 || (!styled && !message.starts_with("PXN1\t")) ||
       message.find_first_of("\r\n\0",0,3)!=std::string_view::npos) return std::nullopt;
    message.remove_prefix(5);
    std::array<std::string_view,10> fields;
    const size_t count=glass?10:styled?9:4;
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
        if(glass) {
            if(!style.glass.parse(fields[9])) return std::nullopt;
        } else {
            constexpr int sigma[]={0,10,24,38};
            style.glass.values[0]=sigma[style.blur];
        }
    }
    return Notification{fields[1],fields[2],message.substr(0,common_end),style};
}

inline std::optional<std::string> notification_for_receiver(std::string message,std::string_view variant) {
    auto card=parse_notification(message);
    if(!card) return std::nullopt;
    if(variant==notification_variant) return message;
    if(variant==notification_variant_v2) {
        if(message.starts_with("PXN3\t")) {
            message.resize(message.rfind('\t'));
            message[3]='2';
        }
        return message;
    }
    if(variant==notification_variant_v1) return std::string("PXN1\t").append(card->card_fields);
    return card->preview();
}
}
