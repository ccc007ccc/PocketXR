// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace pocketxr {
// The receiver advertises support in the unused app-list locale variant.
// Older builds share the same packet layout but display toast bytes verbatim.
inline constexpr char notification_variant[]="PocketXR-PXN1";
struct Notification {
    std::string_view title, body;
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
inline std::optional<Notification> parse_notification(std::string_view message) {
    if(message.size()>32768 || !message.starts_with("PXN1\t") ||
       message.find_first_of("\r\n\0",0,3)!=std::string_view::npos) return std::nullopt;
    message.remove_prefix(5);
    std::array<std::string_view,3> fields;
    for(auto &field:fields) {
        auto end=message.find('\t');
        if(end==std::string_view::npos) return std::nullopt;
        field=message.substr(0,end);
        message.remove_prefix(end+1);
    }
    if(fields[0].empty() || fields[1].empty() || message.contains('\t')) return std::nullopt;
    return Notification{fields[1],fields[2]};
}
}
