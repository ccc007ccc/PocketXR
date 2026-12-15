// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <openxr/openxr.h>
#include <cstdint>

// LOCAL_FLOOR is the second notification for the same user action. Application
// calls to vrapi_RecenterPose change the total count separately.
inline bool pocketxr_note_user_recenter(const XrEventDataReferenceSpaceChangePending &event, XrSession session,
        std::uint32_t &total, std::uint32_t &user, XrTime &last_time) noexcept {
    if (event.session != session || event.referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL ||
            event.changeTime <= last_time) return false;
    last_time = event.changeTime; ++total; ++user;
    return true;
}
