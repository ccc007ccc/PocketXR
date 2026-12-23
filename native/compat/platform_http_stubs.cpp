// SPDX-License-Identifier: GPL-3.0-or-later
// The emulated Platform handlers include Venture's guest HTTP entry points.
// PocketXR keeps those requests explicitly unavailable until a separate
// credential-free Android transport is reviewed. Supplying a typed result
// avoids an unregistered SDK symbol or a process-wide linker dependency.
#include "common/http/client.h"
#include "hle/ovrplatform/provider.h"

namespace venture::http {
Response get_guest(std::string, std::stop_token) {
    return {0, {}, {}};
}
Response post_guest(std::string, std::stop_token) {
    return {0, {}, {}};
}
}
