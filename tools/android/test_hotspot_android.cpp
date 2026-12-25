// SPDX-License-Identifier: GPL-3.0-or-later
// Android only. Exercise the phone kernel's real HTB and PPQ in a fresh netns.
// Only the radio role and ColorOS temperature reading are simulated.
#include "../../native/hotspot_device.h"
#include <sched.h>
#include <sys/wait.h>
#include <cassert>

using namespace pocketxr::hotspot;

namespace {
const Link dummy{"wlan77", 0};
constexpr unsigned cap = 88586;

struct Fixture : AndroidDevice {
    Link ap;
    std::optional<Link> route(unsigned uid) const {
        return access_point("Interface wlan77\n ifindex " + std::to_string(ap.index) + "\n type AP\n", uid);
    }
    static Policy heat() { return policy("gearVal:10, disWifiHotSpotVal:2,"); }
};

int connect_control_socket() {
    const int server = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int v6only = 0;
    assert(server >= 0 && setsockopt(server, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) == 0);
    sockaddr_in6 local{};
    local.sin6_family = AF_INET6;
    local.sin6_port = htons(9757);
    assert(bind(server, reinterpret_cast<sockaddr *>(&local), sizeof(local)) == 0);
    assert(listen(server, 1) == 0);
    int client = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = local.sin6_port;
    assert(inet_pton(AF_INET, "192.0.2.1", &remote.sin_addr) == 1);
    assert(connect(client, reinterpret_cast<sockaddr *>(&remote), sizeof(remote)) == 0);
    assert(accept4(server, nullptr, nullptr, SOCK_CLOEXEC) >= 0);
    return client;
}

enum class Stop { Eof, Timeout, Terminate, Cooldown, Disconnect };

void run(Fixture &device, int client, Stop stop) {
    int input[2], output[2];
    assert(pipe(input) == 0 && pipe(output) == 0);
    auto child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(input[1]); close(output[0]);
        assert(dup2(input[0], STDIN_FILENO) >= 0 && dup2(output[1], STDOUT_FILENO) >= 0);
        close(input[0]); close(output[1]);
        auto result = watch(device, getuid());
        fflush(stdout);
        _exit(result);
    }
    close(input[0]); close(output[1]);
    FILE *events = fdopen(output[0], "r");
    char line[64];
    assert(events && write(input[1], "+", 1) == 1);
    assert(fgets(line, sizeof(line), events) && std::string_view(line) == "PX_LIFTED\n");
    assert(device.rate(device.ap) == override_kbit);
    if (stop == Stop::Cooldown) assert(device.change(device.ap, override_kbit, 10000000));
    if (stop == Stop::Disconnect) {
        // Losing the established control connection restores the cap even with a live app.
        assert(shutdown(client, SHUT_RDWR) == 0 && write(input[1], "+", 1) == 1);
        assert(fgets(line, sizeof(line), events) && std::string_view(line) == "PX_NO_AP\n");
        assert(device.rate(device.ap) == cap);
    }
    if (stop == Stop::Terminate) assert(kill(child, SIGTERM) == 0);
    bool keep_open = stop == Stop::Timeout || stop == Stop::Terminate;
    if (!keep_open) close(input[1]);
    assert(fgets(line, sizeof(line), events) && std::string_view(line) == "PX_DONE\n");
    if (keep_open) close(input[1]);
    fclose(events);
    int result;
    assert(waitpid(child, &result, 0) == child && WIFEXITED(result) && WEXITSTATUS(result) == 0);
    assert(device.rate(device.ap) == (stop == Stop::Cooldown ? 10000000 : cap));
}
} // namespace

int main() {
    // This guard must stay active even if built with assertions disabled.
    if (getuid() != 0 || unshare(CLONE_NEWNET) != 0 || if_nametoindex(dummy.name.c_str())) return 1;
    assert(command("ip link set dev lo up"));
    assert(command("ip link add wlan77 type dummy"));
    assert(command("ip link set dev wlan77 up"));
    assert(command("ip address add 192.0.2.1/24 dev wlan77"));
    assert(command("tc qdisc add dev wlan77 root handle 1: htb default 1"));
    assert(command("tc class add dev wlan77 parent 1: classid 1:1 htb rate 88586kbit"));
    assert(command("tc qdisc add dev wlan77 parent 1:1 handle 2: ppq bands 4 rate 10000000kbit"));
    Fixture device{{}, {"wlan77", if_nametoindex("wlan77")}};
    assert(device.rate(device.ap) == cap);
    assert(!device.route(getuid()));
    int client = connect_control_socket();
    assert(device.route(getuid()) == device.ap);
    assert(!device.route(99999));
    assert(!device.access_point("Interface wlan77\n ifindex " + std::to_string(device.ap.index) +
        "\n type managed\n", getuid()));
    for (auto stop : {Stop::Eof, Stop::Timeout, Stop::Terminate, Stop::Cooldown, Stop::Disconnect}) {
        if (device.rate(device.ap) == 10000000) assert(device.change(device.ap, 10000000, cap));
        run(device, client, stop);
    }
    puts("Isolated Android HTB/PPQ: route, lift, EOF, timeout, SIGTERM, OEM cooldown and TCP loss passed");
}
