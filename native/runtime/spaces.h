// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "xrt/xrt_defines.h"
#include <cstdint>
#include <string>

struct xrt_space_overseer;

// LOCAL starts at eye level; STAGE and LOCAL_FLOOR keep the physical floor.
xrt_pose pocketxr_local_origin(const xrt_space_relation &head);
void pocketxr_register_spaces(xrt_space_overseer *spaces);
void pocketxr_reset_spaces();
// The headset timestamp identifies a request; Monado timestamps its own event.
// false keeps the request pending until spaces and a valid head pose exist.
bool pocketxr_recenter_spaces(std::int64_t request_id);
std::string pocketxr_space_statistics();
