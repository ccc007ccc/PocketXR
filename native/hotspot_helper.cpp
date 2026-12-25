// SPDX-License-Identifier: GPL-3.0-or-later
#include "hotspot_device.h"
#include <sys/file.h>
#include <sys/system_properties.h>
#include <fcntl.h>

using namespace pocketxr::hotspot;

int main(int argc, char **argv) {
    if (argc != 2 || geteuid() != 0) return 1;
    char rom[PROP_VALUE_MAX]{};
    if (!__system_property_get("ro.build.version.oplusrom", rom) ||
        access("/system/bin/tc", X_OK) || !command("iw dev") ||
        !service_running(command("dumpsys --pid opluswifikitservice")) ||
        !service_running(command("dumpsys --pid oplusnetd"))) {
        puts("PX_UNSUPPORTED");
        return 1;
    }
    if (std::string_view(argv[1]) == "check") {
        puts("PX_READY");
        return 0;
    }
    auto uid = number(argv[1]);
    if (!uid || *uid < 10000 || *uid >= 100000) return 1;
    // Prevent overlapping sessions from saving each other's temporary rate.
    int lock = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) return 1;
    AndroidDevice device;
    return watch(device, *uid);
}
