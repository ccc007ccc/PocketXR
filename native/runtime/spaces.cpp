// SPDX-License-Identifier: GPL-3.0-or-later
#include "spaces.h"
#include "xrt/xrt_space.h"
#include <android/log.h>
#include <cmath>
#include <map>
#include <mutex>

namespace {
struct Entry {
    void (*destroy)(xrt_space_overseer *);
    std::int64_t applied = 0;
};
std::mutex mutex;
std::map<xrt_space_overseer *, Entry> spaces;
std::int64_t newest_request = 0;
std::uint64_t requests = 0, applied = 0, failures = 0;

void destroy_spaces(xrt_space_overseer *space) {
    void (*destroy)(xrt_space_overseer *) = nullptr;
    {
        // Wait for any recenter using this space before unregistering it.
        std::lock_guard lock(mutex);
        auto found = spaces.find(space);
        if (found == spaces.end()) return;
        destroy = found->second.destroy;
        spaces.erase(found);
    }
    destroy(space);
}
}

xrt_pose pocketxr_local_origin(const xrt_space_relation &head) {
    xrt_pose result = XRT_POSE_IDENTITY;
    constexpr auto required = XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_POSITION_VALID_BIT;
    if ((head.relation_flags & required) != required) return result;
    auto q = head.pose.orientation;
    for (float value : {q.x, q.y, q.z, q.w, head.pose.position.x, head.pose.position.y, head.pose.position.z})
        if (!std::isfinite(value)) return result;
    float norm = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (norm < 0.001f) return result;
    q.x /= norm; q.y /= norm; q.z /= norm; q.w /= norm;
    // Project the forward direction onto the floor; do not tilt the world.
    float x = 2*(q.w*q.y + q.x*q.z), z = 1-2*(q.x*q.x + q.y*q.y);
    float yaw = std::hypot(x, z) > 0.00001f ? std::atan2(x, z) : 0.f;
    result.orientation = {0, std::sin(yaw/2), 0, std::cos(yaw/2)};
    result.position = head.pose.position;
    return result;
}

void pocketxr_register_spaces(xrt_space_overseer *space) {
    std::lock_guard lock(mutex);
    if (spaces.contains(space)) return;
    spaces.emplace(space, Entry{space->destroy});
    space->destroy = destroy_spaces;
}

void pocketxr_reset_spaces() {
    std::lock_guard lock(mutex);
    if (!spaces.empty()) return;
    newest_request = 0; requests = applied = failures = 0;
}

bool pocketxr_recenter_spaces(std::int64_t request_id) {
    if (request_id <= 0) return false;
    std::lock_guard lock(mutex);
    if (request_id > newest_request) {
        newest_request = request_id; ++requests;
        __android_log_print(ANDROID_LOG_INFO, "PocketXRSpace", "Quest recenter request %lld",
                            static_cast<long long>(request_id));
    }
    if (spaces.empty()) return false;
    bool complete = true;
    for (auto &[space, entry] : spaces) {
        if (request_id <= entry.applied) continue;
        if (xrt_space_overseer_recenter_local_spaces(space) == XRT_SUCCESS) {
            entry.applied = request_id; ++applied;
        } else {
            ++failures; complete = false;
        }
    }
    return complete;
}

std::string pocketxr_space_statistics() {
    std::lock_guard lock(mutex);
    return "{\"quest_recenter_requests\":" + std::to_string(requests) +
           ",\"applied_systems\":" + std::to_string(applied) +
           ",\"failed_attempts\":" + std::to_string(failures) +
           ",\"active_systems\":" + std::to_string(spaces.size()) + "}";
}
