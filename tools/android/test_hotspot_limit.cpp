// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/hotspot_device.h"
#include <cassert>
#include <iostream>
#include <vector>

using namespace pocketxr::hotspot;

namespace {
const Link ap{"wlan2", 28};
constexpr unsigned normal = 10000000, capped = 88586;

struct Fake {
    unsigned current = capped;
    Policy status = Policy::Throttling;
    unsigned index = ap.index;
    bool writable = true;
    std::vector<unsigned> changes;

    bool same_link(const Link &link) const { return index == link.index; }
    std::optional<unsigned> rate(const Link &) const { return current; }
    Policy heat() const { return status; }
    bool change(const Link &link, unsigned from, unsigned to) {
        if (!writable || !same_link(link) || current != from) return false;
        changes.push_back(to);
        current = to;
        return true;
    }
};

void parsing() {
    assert(service_running(" 3821\n") && !service_running("0\n") && !service_running({}));
    assert(!service_running("") && !service_running("Can't find service: oplusnetd"));
    assert(wifi_name("wlan2") && wifi_name("wlan10"));
    assert(!wifi_name("wlan") && !wifi_name("wlan0;") && !wifi_name("p2p0"));
    const std::string root = "class htb 1:1 root leaf 2: prio 0 rate ";
    const std::string bands = " burst 1594b cburst 1594b \nclass ppq 2:1 parent 2: \n"
                              "class ppq 2:2 parent 2: leaf 12: \nclass ppq 2:3 parent 2: leaf 3: \n"
                              "class ppq 2:4 parent 2: leaf 4: \n"
                              "class htb 4:1 root leaf 14: prio 0 rate 10Gbit ceil 10Gbit\n";
    assert(root_rate(root + "88586Kbit ceil 88586Kbit" + bands) == capped);
    assert(root_rate(root + "9999Mbit ceil 9999Mbit" + bands) == override_kbit);
    assert(root_rate(root + "10Gbit ceil 10Gbit" + bands) == normal);
    assert(!root_rate(root + "88586Kbit ceil 10Gbit" + bands));
    assert(!root_rate(root + "88586Kbit ceil 88586Kbit"));
    assert(!root_rate(root + "88586Kbit ceil 88586Kbit\nclass ppq 2:1 parent 2: \n"));
    assert(!kbit("2.5Mbit") && !kbit("10Mbit;") && !kbit("100000Gbit"));
    assert(policy("gearVal:10, cpuVal:0, disWifiHotSpotVal:2, fpsVal:0") == Policy::Throttling);
    assert(policy("gearVal: 13, disWifiHotSpotVal: 4,") == Policy::Throttling);
    assert(policy("gearVal:12, disWifiHotSpotVal:1,") == Policy::Protected);
    assert(policy("gearVal:14, disWifiHotSpotVal:2,") == Policy::Protected);
    assert(policy("gearVal:10, disWifiHotSpotVal:0,") == Policy::Normal);
    assert(policy("Thermal policy = null") == Policy::Unavailable);
    assert(policy("gearVal:10, disWifiHotSpotVal:-2,") == Policy::Unavailable);
    const std::string addr = "010200C0";
    auto socket = [&](unsigned uid, const std::string &fields) {
        std::istringstream table("  sl local_address rem_address st tx_queue rx_queue\n"
            "  0: " + fields + " 0000:0000 00:0000 00000000 10234 0 12345\n");
        return stream_socket(table, uid, addr);
    };
    assert(socket(10234, "010200C0:261D 020200C0:BB23 01"));
    assert(socket(10234, "010200C0:DCBA 020200C0:26D7 01"));
    assert(!socket(10234, "010200C0:261D 020200C0:BB23 0A"));
    assert(!socket(10234, "010200C0:1234 020200C0:BB23 01"));
    assert(!socket(10234, "0100007F:261D 020200C0:BB23 01"));
    assert(!socket(10456, "010200C0:261D 020200C0:BB23 01"));
}

void transitions() {
    Fake device;
    Session session(device);
    assert(session.sample({}) == State::NoHotspot);
    device.current = normal;
    assert(session.sample(ap) == State::Watching);
    device.current = capped;
    device.status = Policy::Normal;
    assert(session.sample(ap) == State::Watching);
    device.status = Policy::Unavailable;
    assert(session.sample(ap) == State::Unavailable);
    assert(device.changes.empty());
    device.status = Policy::Throttling;
    assert(session.sample(ap) == State::Lifted && device.current == override_kbit);
    assert(session.sample(ap) == State::Lifted && device.changes.size() == 1);
    assert(session.sample({}) == State::NoHotspot && device.current == capped);
    assert(session.sample(ap) == State::Lifted);
    device.current = 42000; // ColorOS changed level.
    assert(session.sample(ap) == State::Lifted);
    assert(session.restore() && device.current == 42000);
    assert(session.sample(ap) == State::Lifted);
    device.status = Policy::Protected;
    assert(session.sample(ap) == State::Protected && device.current == 42000);
    device.status = Policy::Throttling;
    assert(session.sample(ap) == State::Lifted);
    device.current = normal; // System cleared the cap before disconnection.
    assert(session.restore() && device.current == normal);
    device.current = capped;
    assert(session.sample(ap) == State::Lifted);
    device.status = Policy::Unavailable;
    assert(session.sample(ap) == State::Unavailable && device.current == capped);
    device.status = Policy::Throttling;
    assert(session.sample(ap) == State::Lifted);
    device.index++; // Name reused. Never restore a stale cap on the new link.
    assert(session.restore() && device.current == override_kbit);
    device.index = ap.index;
    assert(session.sample(ap) == State::RestoreFailed);
    device.current = capped;
    device.writable = false;
    assert(session.sample(ap) == State::Unavailable && device.current == capped);
    device.writable = true;
    assert(session.sample(ap) == State::Lifted);
    device.writable = false;
    assert(!session.restore());
    device.writable = true;
    assert(session.restore() && device.current == capped);
}
} // namespace

int main() {
    parsing();
    transitions();
    std::cout << "ColorOS hotspot policy, routing and restore checks passed\n";
}
