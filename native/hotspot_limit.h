// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace pocketxr::hotspot {

struct Link {
    std::string name;
    unsigned index;
    bool operator==(const Link &) const = default;
};

inline bool wifi_name(std::string_view name) {
    return name.starts_with("wlan") && name.size() > 4 && name.size() <= 7 &&
           name.find_first_not_of("0123456789", 4) == std::string_view::npos;
}

inline std::optional<unsigned> number(std::string_view value, int base = 10) {
    if (value.empty()) return {};
    unsigned result{};
    auto end = value.data() + value.size();
    auto [ptr, ec] = std::from_chars(value.data(), end, result, base);
    if (ec != std::errc{} || ptr != end) return {};
    return result;
}

// dumpsys --pid also exits successfully when a service doesn't exist.
inline bool service_running(const std::optional<std::string> &reply) {
    if (!reply) return false;
    std::istringstream input(*reply);
    std::string pid, extra;
    return (input >> pid) && !(input >> extra) && number(pid).value_or(0) > 0;
}

// /proc/net/tcp{,6} stores addresses as native-endian 32-bit words. Match only
// the game's established PocketXR/WiVRn listener or ALVR/ALXR control client.
inline bool stream_socket(std::istream &table, unsigned uid, std::string_view address) {
    std::string line;
    while (std::getline(table, line)) {
        std::istringstream row(line);
        std::string skip, local, remote, state;
        unsigned owner;
        if (!(row >> skip >> local >> remote >> state >> skip >> skip >> skip >> owner) ||
            owner != uid || state != "01" || local.size() != address.size() + 5 ||
            !local.starts_with(address) || local[address.size()] != ':') continue;
        if (local.ends_with(":261D") || remote.ends_with(":26D7")) return true; // 9757, 9943
    }
    return false;
}

inline std::optional<unsigned> kbit(std::string_view rate) {
    unsigned scale = 1;
    if (rate.ends_with("Mbit")) scale = 1000;
    else if (rate.ends_with("Gbit")) scale = 1000000;
    else if (!rate.ends_with("Kbit")) return {};
    auto n = number(rate.substr(0, rate.size() - 4));
    if (!n || !*n || *n > 10000000 / scale) return {};
    return *n * scale;
}

// Only the ColorOS HTB parent above the four priority bands is eligible.
// Leave per-app children, ordinary qdiscs and asymmetric ceilings alone.
inline std::optional<unsigned> root_rate(const std::string &classes) {
    std::istringstream input(classes);
    std::string line;
    std::optional<unsigned> result;
    unsigned bands = 0;
    while (std::getline(input, line)) {
        if (line.starts_with("class ppq 2:")) {
            std::istringstream row(line);
            std::string skip, band, parent, handle;
            if (row >> skip >> skip >> band >> parent >> handle && parent == "parent" && handle == "2:" &&
                band.size() == 3 && band[2] >= '1' && band[2] <= '4') bands |= 1u << (band[2] - '1');
        }
        if (!line.starts_with("class htb 1:1 root leaf 2: prio 0 ")) continue;
        std::istringstream row(line);
        std::string word, rate, ceil;
        while (row >> word) {
            if (word == "rate") row >> rate;
            if (word == "ceil") row >> ceil;
        }
        if (rate != ceil || result) return {};
        result = kbit(rate);
    }
    return bands == 15 ? result : std::nullopt;
}

enum class Policy { Unavailable, Normal, Throttling, Protected };

inline Policy policy(std::string_view info) {
    auto field = [info](std::string_view key) -> std::optional<unsigned> {
        auto start = info.find(key);
        if (start == std::string_view::npos) return {};
        auto rest = info.substr(start + key.size());
        while (rest.starts_with(' ') || rest.starts_with('\t')) rest.remove_prefix(1);
        return number(rest.substr(0, rest.find_first_of(", \t\r\n")));
    };
    auto level = field("disWifiHotSpotVal:");
    auto gear = field("gearVal:");
    if (!level || !gear || *level > 4) return Policy::Unavailable;
    // Level 1 can turn off the AP. Never compete with emergency protection.
    if (*level == 1 || *gear >= 14) return Policy::Protected;
    return *level >= 2 ? Policy::Throttling : Policy::Normal;
}

// The OEM clears a cap by writing 10 Gbit/s. Use a distinct rate above the
// radio's capacity so an OEM reset is distinguishable from our own write.
inline constexpr unsigned override_kbit = 9999000;

enum class State { NoHotspot, Watching, Lifted, Protected, Unavailable, RestoreFailed };

template<class Device>
class Session {
    Device &device;
    struct Saved {
        Link link;
        unsigned rate;
    };
    std::optional<Saved> saved;

public:
    explicit Session(Device &device) : device(device) {}

    bool restore() {
        if (!saved) return true;
        const auto &[link, rate] = *saved;
        if (device.same_link(link)) {
            auto current = device.rate(link);
            if (!current) return false;
            if (*current == override_kbit && !device.change(link, override_kbit, rate)) return false;
        }
        saved.reset();
        return true;
    }

    State sample(const std::optional<Link> &route) {
        if (saved && route != saved->link && !restore()) return State::RestoreFailed;
        if (!route) return State::NoHotspot;
        const auto &link = *route;
        auto current = device.rate(link);
        if (!current) return saved ? State::RestoreFailed : State::Unavailable;
        if (*current != override_kbit) saved.reset(); // New policy or cooldown.
        if (*current == 10000000) return State::Watching;
        if (!saved && *current == override_kbit) return State::RestoreFailed;
        if (!saved && (*current < 10000 || *current > override_kbit)) return State::Unavailable;
        const auto heat = device.heat();
        if (heat != Policy::Throttling) {
            if (!restore()) return State::RestoreFailed;
            if (heat == Policy::Protected) return State::Protected;
            return heat == Policy::Normal ? State::Watching : State::Unavailable;
        }
        if (!saved) {
            saved = Saved{link, *current};
            if (!device.change(link, *current, override_kbit)) {
                return restore() ? State::Unavailable : State::RestoreFailed;
            }
        }
        return State::Lifted;
    }
};

} // namespace pocketxr::hotspot
