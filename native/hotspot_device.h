// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "hotspot_limit.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>

namespace pocketxr::hotspot {

// All commands are local to the installed helper. The only variable arguments
// are validated wlan names from the kernel and parsed integer rates.
inline std::optional<std::string> command(const std::string &args) {
    auto cmd = "/system/bin/timeout -k 1 2 /system/bin/" + args + " </dev/null 2>/dev/null";
    auto *pipe = popen(cmd.c_str(), "r");
    if (!pipe) return {};
    std::string text;
    char buf[1024];
    while (auto n = fread(buf, 1, sizeof(buf), pipe)) {
        if (text.size() <= 65536) text.append(buf, n);
    }
    if (pclose(pipe) != 0 || text.size() > 65536) return {};
    return text;
}

inline bool carries_stream(const Link &link, unsigned uid) {
    ifaddrs *head = nullptr;
    if (getifaddrs(&head) != 0) return false;
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> list(head, freeifaddrs);
    for (auto *it = head; it; it = it->ifa_next) {
        if (!it->ifa_addr || link.name != it->ifa_name || !(it->ifa_flags & IFF_UP)) continue;
        auto words = [](const void *address, size_t n) {
            std::string result;
            for (size_t i = 0; i < n; i += 4) {
                unsigned word;
                memcpy(&word, static_cast<const char *>(address) + i, 4);
                char hex[9];
                snprintf(hex, sizeof(hex), "%08X", word);
                result += hex;
            }
            return result;
        };
        std::string address;
        if (it->ifa_addr->sa_family == AF_INET) {
            auto *v4 = reinterpret_cast<sockaddr_in *>(it->ifa_addr);
            address = words(&v4->sin_addr, 4);
            std::ifstream table("/proc/net/tcp");
            if (stream_socket(table, uid, address)) return true;
            address.insert(0, "0000000000000000FFFF0000"); // IPv4-mapped listener
        } else if (it->ifa_addr->sa_family == AF_INET6) {
            auto *v6 = reinterpret_cast<sockaddr_in6 *>(it->ifa_addr);
            address = words(&v6->sin6_addr, 16);
        } else continue;
        std::ifstream table("/proc/net/tcp6");
        if (stream_socket(table, uid, address)) return true;
    }
    return false;
}

struct AndroidDevice {
    static bool same_link(const Link &link) {
        return wifi_name(link.name) && link.index && if_nametoindex(link.name.c_str()) == link.index;
    }

    static std::optional<Link> route(unsigned uid) {
        auto interfaces = command("iw dev");
        if (!interfaces) return {};
        return access_point(*interfaces, uid);
    }

    static std::optional<Link> access_point(const std::string &interfaces, unsigned uid) {
        std::istringstream input(interfaces);
        Link link{};
        std::string line;
        while (std::getline(input, line)) {
            std::istringstream row(line);
            std::string key, value;
            if (!(row >> key >> value)) continue;
            if (key == "Interface") link = {value, 0};
            if (key == "ifindex") link.index = number(value).value_or(0);
            if (key == "type" && value == "AP" && same_link(link) && carries_stream(link, uid)) return link;
        }
        return {};
    }

    static Policy heat() {
        auto info = command("dumpsys -t 1 activity service com.oplus.battery/.OplusBatteryService getCurThermalPolicy");
        return info ? policy(*info) : Policy::Unavailable;
    }

    static std::optional<unsigned> rate(const Link &link) {
        if (!same_link(link)) return {};
        auto text = command("tc class show dev " + link.name);
        return text ? root_rate(*text) : std::nullopt;
    }

    static bool change(const Link &link, unsigned from, unsigned to) {
        // Recheck after consulting the thermal service. Never recreate a class
        // removed by netd, replace a qdisc, or switch off the thermal service.
        if (rate(link) != from || !same_link(link)) return false;
        auto value = std::to_string(to) + "Kbit";
        return command("tc class change dev " + link.name +
            " parent 1: classid 1:1 htb rate " + value + " ceil " + value) && rate(link) == to;
    }
};

inline volatile sig_atomic_t stopping = 0;
inline void stop(int) { stopping = 1; }

// Each connected sample grants one pass. EOF covers the app being killed.
// The timeout also covers a frozen broker or a game that died mid-stream.
template<class Device>
int watch(Device &device, unsigned uid) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, stop);
    signal(SIGHUP, stop);
    signal(SIGINT, stop);
    Session<Device> session(device);
    std::optional<State> last;
    pollfd input{STDIN_FILENO, POLLIN, 0};
    while (!stopping && poll(&input, 1, 4000) > 0 && input.revents == POLLIN) {
        char pulse[64];
        auto count = read(STDIN_FILENO, pulse, sizeof(pulse));
        if (count <= 0 || stopping || std::string_view(pulse, count).find_first_not_of('+') != std::string_view::npos) break;
        auto state = session.sample(device.route(uid));
        if (state == last) continue;
        last = state;
        switch (state) {
            case State::NoHotspot: puts("PX_NO_AP"); break;
            case State::Watching: puts("PX_WATCHING"); break;
            case State::Lifted: puts("PX_LIFTED"); break;
            case State::Protected: puts("PX_PROTECTED"); break;
            case State::Unavailable: puts("PX_UNAVAILABLE"); break;
            case State::RestoreFailed: puts("PX_RESTORE_FAILED"); break;
        }
        if (fflush(stdout) != 0) break;
    }
    for (int i = 0; i < 3; ++i) {
        if (session.restore()) {
            puts("PX_DONE");
            return 0;
        }
        usleep(100000);
    }
    puts("PX_RESTORE_FAILED");
    return 2;
}

} // namespace pocketxr::hotspot
