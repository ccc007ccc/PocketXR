// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_bridge.h"
#include "transport.h"
#include "audio.h"
#include "profile.h"
#include "spaces.h"
#include <android/log.h>
#include "xrt/xrt_instance.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_system.h"
#include "xrt/xrt_space.h"
#include "android/android_instance_base.h"
#include "os/os_time.h"
#include "util/u_device.h"
#include "util/u_distortion_mesh.h"
#include "util/u_system_devices.h"
#include "b_system.h"
#include "b_app_policy.h"
#include "b_space_overseer.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <cmath>
#include <string_view>
#include <mutex>
#include <new>
#include <vector>
#include <map>

namespace {
std::mutex state_mutex;
pocketxr_tracking state{};
std::map<int64_t,uint64_t> tracking_samples;
bool offline = false;
std::string capture;
std::mutex systems_mutex;
std::vector<b_system *> systems;

void offline_inputs(pocketxr_tracking &value) {
    const char *enabled=std::getenv("POCKETXR_INPUT_TEST");
    if(!offline || !enabled || std::string_view(enabled)!="1" || capture.empty()) return;
    std::ifstream input(capture+"/offline-input.txt");
    auto candidate=value;
    for(int record=0;record<2;++record) {
        int hand; xrt_pose pose{}; float trigger,squeeze,stick_x,stick_y; unsigned buttons;
        if(!(input>>hand>>pose.position.x>>pose.position.y>>pose.position.z
              >>pose.orientation.x>>pose.orientation.y>>pose.orientation.z>>pose.orientation.w
              >>trigger>>squeeze>>stick_x>>stick_y>>buttons) || hand<0 || hand>1) return;
        bool valid=true;
        for(auto coordinate:{pose.position.x,pose.position.y,pose.position.z}) valid&=std::isfinite(coordinate) && std::abs(coordinate)<=10;
        float norm=0;
        for(auto coordinate:{pose.orientation.x,pose.orientation.y,pose.orientation.z,pose.orientation.w}) { valid&=std::isfinite(coordinate); norm+=coordinate*coordinate; }
        for(auto analog:{trigger,squeeze,stick_x,stick_y}) valid&=std::isfinite(analog);
        if(!valid || std::abs(norm-1)>0.01f || trigger<0 || trigger>1 || squeeze<0 || squeeze>1 || std::abs(stick_x)>1 || std::abs(stick_y)>1) return;
        candidate.grip[hand].pose=pose; candidate.aim[hand].pose=pose;
        candidate.trigger[hand]=trigger; candidate.squeeze[hand]=squeeze; candidate.stick[hand]={stick_x,stick_y};
        candidate.stick_click[hand]=(buttons&16)!=0;
        if(hand) { candidate.a=(buttons&1)!=0; candidate.b=(buttons&2)!=0; }
        else { candidate.x=(buttons&1)!=0; candidate.y=(buttons&2)!=0; candidate.menu=(buttons&4)!=0; }
    }
    candidate.input_timestamp_ns=os_monotonic_get_ns(); value=candidate;
}

struct Device { xrt_device base; int hand; };
void destroy_device(xrt_device *dev) { u_device_free(dev); }
xrt_result_t get_pose(xrt_device *dev, xrt_input_name name, int64_t time, xrt_space_relation *out) {
    pocketxr_tracking snapshot{};
    pocketxr_get_tracking(&snapshot);
    auto *self = reinterpret_cast<Device *>(dev);
    *out = {};
    if (!snapshot.connected) {
        // Return a well-formed pose with all tracking and validity flags clear.
        out->pose = XRT_POSE_IDENTITY;
        return XRT_SUCCESS;
    }
    if (self->hand < 0 && name == XRT_INPUT_GENERIC_HEAD_POSE) {
        *out = snapshot.head; pocketxr_note_tracking_sample(time,snapshot.source_timestamp_ns);
    }
    else if (self->hand >= 0 && name == XRT_INPUT_TOUCH_GRIP_POSE) *out = snapshot.grip[self->hand];
    else if (self->hand >= 0 && name == XRT_INPUT_TOUCH_AIM_POSE) *out = snapshot.aim[self->hand];
    else return XRT_ERROR_INPUT_UNSUPPORTED;
    return XRT_SUCCESS;
}
xrt_result_t get_views(xrt_device *dev, const xrt_vec3 *, int64_t time, xrt_view_type type,
                      uint32_t count, xrt_space_relation *head, xrt_fov *fovs, xrt_pose *poses) {
    if (type != XRT_VIEW_TYPE_STEREO || count != 2) return XRT_ERROR_UNSUPPORTED_VIEW_TYPE;
    auto result = get_pose(dev, XRT_INPUT_GENERIC_HEAD_POSE, time, head);
    pocketxr_tracking snapshot{};
    pocketxr_get_tracking(&snapshot);
    for (unsigned i = 0; i < 2; ++i) {
        if (snapshot.connected) {
            fovs[i] = snapshot.fov[i]; poses[i] = snapshot.eyes[i];
        } else {
            // Match the provisional stereo geometry in make_device.
            fovs[i] = {-0.85f, 0.85f, 0.85f, -0.85f};
            poses[i] = XRT_POSE_IDENTITY;
            poses[i].position.x = i == 0 ? -0.0315f : 0.0315f;
        }
    }
    return result;
}
xrt_result_t update_inputs(xrt_device *dev) {
    auto *self = reinterpret_cast<Device *>(dev);
    pocketxr_tracking s{}; pocketxr_get_tracking(&s);
    for (uint32_t i = 0; i < dev->input_count; ++i) {
        auto &input = dev->inputs[i]; input.active = s.connected;
        input.timestamp = s.input_timestamp_ns ? s.input_timestamp_ns : s.timestamp_ns;
        if (self->hand < 0) continue;
        int h = self->hand;
        switch (input.name) {
        case XRT_INPUT_TOUCH_TRIGGER_VALUE: input.value.vec1.x = s.trigger[h]; break;
        case XRT_INPUT_TOUCH_SQUEEZE_VALUE: input.value.vec1.x = s.squeeze[h]; break;
        case XRT_INPUT_TOUCH_THUMBSTICK: input.value.vec2 = s.stick[h]; break;
        case XRT_INPUT_TOUCH_THUMBSTICK_CLICK: input.value.boolean = s.stick_click[h]; break;
        case XRT_INPUT_TOUCH_A_CLICK: input.value.boolean = s.a; break;
        case XRT_INPUT_TOUCH_B_CLICK: input.value.boolean = s.b; break;
        case XRT_INPUT_TOUCH_X_CLICK: input.value.boolean = s.x; break;
        case XRT_INPUT_TOUCH_Y_CLICK: input.value.boolean = s.y; break;
        case XRT_INPUT_TOUCH_MENU_CLICK: input.value.boolean = s.menu; break;
        default: break;
        }
    }
    return XRT_SUCCESS;
}
Device *make_device(int hand) {
    auto flags = hand < 0 ? static_cast<u_device_alloc_flags>(U_DEVICE_ALLOC_HMD | U_DEVICE_ALLOC_TRACKING_NONE)
                          : U_DEVICE_ALLOC_TRACKING_NONE;
    auto *device = U_DEVICE_ALLOCATE(Device, flags, hand < 0 ? 1 : 11, hand < 0 ? 0 : 1);
    if (!device) return nullptr;
    auto &dev = device->base;
    device->hand = hand;
    u_device_populate_function_pointers(&dev, get_pose, destroy_device);
    dev.update_inputs = update_inputs;
    dev.supported.orientation_tracking = true;
    dev.supported.position_tracking = true;
    dev.tracking_origin->type = XRT_TRACKING_TYPE_OTHER;
    std::snprintf(dev.tracking_origin->name, sizeof(dev.tracking_origin->name), "PocketXR remote stage");
    std::snprintf(dev.str, sizeof(dev.str), "%s", hand < 0 ? "PocketXR remote HMD" : hand == 0 ? "PocketXR left controller" : "PocketXR right controller");
    std::snprintf(dev.serial, sizeof(dev.serial), "PocketXR-%d", hand);
    if (hand < 0) {
        dev.name = XRT_DEVICE_GENERIC_HMD; dev.device_type = XRT_DEVICE_TYPE_HMD;
        dev.inputs[0].name = XRT_INPUT_GENERIC_HEAD_POSE;
        dev.get_view_poses = get_views; dev.get_visibility_mask = u_device_get_visibility_mask;
        dev.hmd->view_count = 2;
        u_device_simple_info info{};
        auto profile=pocketxr_display_profile();
        info.display = {static_cast<uint32_t>(profile.render_width*2),static_cast<uint32_t>(profile.render_height),0.13f,0.065f};
        info.lens_horizontal_separation_meters = 0.063f;
        info.lens_vertical_position_meters = 0.0325f;
        info.fov[0] = info.fov[1] = 1.7f;
        if (!u_device_setup_split_side_by_side(&dev, &info)) { destroy_device(&dev); return nullptr; }
        u_distortion_mesh_set_none(&dev);
    } else {
        dev.name = XRT_DEVICE_TOUCH_CONTROLLER;
        dev.device_type = hand == 0 ? XRT_DEVICE_TYPE_LEFT_HAND_CONTROLLER : XRT_DEVICE_TYPE_RIGHT_HAND_CONTROLLER;
        const xrt_input_name names[] = {XRT_INPUT_TOUCH_GRIP_POSE, XRT_INPUT_TOUCH_AIM_POSE,
            XRT_INPUT_TOUCH_TRIGGER_VALUE, XRT_INPUT_TOUCH_SQUEEZE_VALUE, XRT_INPUT_TOUCH_THUMBSTICK,
            XRT_INPUT_TOUCH_THUMBSTICK_CLICK, XRT_INPUT_TOUCH_A_CLICK, XRT_INPUT_TOUCH_B_CLICK,
            XRT_INPUT_TOUCH_X_CLICK, XRT_INPUT_TOUCH_Y_CLICK, XRT_INPUT_TOUCH_MENU_CLICK};
        for (unsigned i = 0; i < 11; ++i) dev.inputs[i].name = names[i];
        dev.outputs[0].name = XRT_OUTPUT_NAME_TOUCH_HAPTIC;
        dev.set_output = [](xrt_device *device, xrt_output_name name, const xrt_output_value *value) {
            if (name != XRT_OUTPUT_NAME_TOUCH_HAPTIC) return XRT_ERROR_INPUT_UNSUPPORTED;
            auto &v=value->vibration;
            return pocketxr_stream_haptic(reinterpret_cast<Device *>(device)->hand,v.duration_ns,v.frequency,v.amplitude);
        };
    }
    return device;
}
struct Devices : xrt_system_devices {
    Devices() : xrt_system_devices{} {
        u_system_devices_populate_function_pointers(this, [](xrt_system_devices *, xrt_system_roles *roles) {
            *roles = {}; roles->generation_id = 1; roles->left = 1; roles->right = 2; roles->gamepad = -1;
            roles->left_profile = roles->right_profile = XRT_DEVICE_TOUCH_CONTROLLER; return XRT_SUCCESS;
        }, [](xrt_system_devices *ptr) {
            for (uint32_t i = 0; i < ptr->static_xdev_count; ++i) xrt_device_destroy(&ptr->static_xdevs[i]);
            delete static_cast<Devices *>(ptr);
        });
    }
};
struct Instance : xrt_instance {
    android_instance_base android{};
    Instance() : xrt_instance{} {
        startup_timestamp = os_monotonic_get_ns();
        is_system_available = [](xrt_instance *, bool *available) {
            *available = pocketxr_runtime_available() || pocketxr_use_cached_display();
            return XRT_SUCCESS;
        };
        get_prober = [](xrt_instance *, xrt_prober **prober) { *prober = nullptr; return XRT_ERROR_PROBER_NOT_SUPPORTED; };
        create_app_instance = [](xrt_instance *, xrt_app_instance **out) {
            auto *app = b_app_instance_create(); if (!app) return XRT_ERROR_ALLOCATION;
            *out = &app->base; return XRT_SUCCESS;
        };
        create_system = [](xrt_instance *, xrt_system **out_system, xrt_system_devices **out_devices,
                           xrt_space_overseer **out_spaces, xrt_system_compositor **out_compositor) {
            auto *system = b_system_create(); auto *devices = new (std::nothrow) Devices;
            if (!system || !devices) { if (system) b_system_destroy(&system); delete devices; return XRT_ERROR_ALLOCATION; }
            for (int i = 0; i < 3; ++i) {
                auto *dev = make_device(i - 1);
                if (!dev) { xrt_system_devices *base = devices; xrt_system_devices_destroy(&base); b_system_destroy(&system); return XRT_ERROR_ALLOCATION; }
                devices->static_xdevs[devices->static_xdev_count++] = &dev->base;
            }
            devices->static_roles.head = devices->static_xdevs[0];
            auto *spaces = b_space_overseer_create(&system->broadcast);
            if (!spaces) { xrt_system_devices *base = devices; xrt_system_devices_destroy(&base); b_system_destroy(&system); return XRT_ERROR_ALLOCATION; }
            pocketxr_tracking tracking{};
            pocketxr_get_tracking(&tracking);
            xrt_pose offset = pocketxr_local_origin(tracking.head);
            b_space_overseer_legacy_setup(spaces, devices->static_xdevs, devices->static_xdev_count,
                                         devices->static_roles.head, &offset, false, false);
            xrt_system_compositor *compositor = nullptr;
            xrt_result_t result = XRT_SUCCESS;
            if (out_compositor) result = pocketxr_compositor_create_system(devices->static_roles.head, &compositor);
            if (result != XRT_SUCCESS) {
                xrt_space_overseer *base_spaces = reinterpret_cast<xrt_space_overseer *>(spaces);
                xrt_space_overseer_destroy(&base_spaces); xrt_system_devices *base_devices = devices;
                xrt_system_devices_destroy(&base_devices); b_system_destroy(&system); return result;
            }
            b_system_fill_properties(system, "PocketXR");
            if (compositor) b_system_set_system_compositor(system, compositor);
            system->base.destroy=[](xrt_system *base) {
                auto *system=reinterpret_cast<b_system *>(base);
                { std::lock_guard lock(systems_mutex); systems.erase(std::remove(systems.begin(),systems.end(),system),systems.end()); }
                b_system_fini(system); std::free(system);
            };
            { std::lock_guard lock(systems_mutex); systems.push_back(system); }
            pocketxr_register_spaces(reinterpret_cast<xrt_space_overseer *>(spaces));
            *out_system = &system->base; *out_devices = devices;
            *out_spaces = reinterpret_cast<xrt_space_overseer *>(spaces);
            if (out_compositor) *out_compositor = compositor;
            return XRT_SUCCESS;
        };
        destroy = [](xrt_instance *instance) {
            auto *self = static_cast<Instance *>(instance);
            pocketxr_stop_stream(std::string_view(self->instance_info.app_info.application_name)=="com.vrchat.oculus.quest");
            pocketxr_clear_profile();
            android_instance_base_cleanup(&self->android, self); delete self;
        };
    }
};
}

extern "C" void pocketxr_configure_runtime(int test, const char *directory) {
    std::lock_guard lock(state_mutex); offline = test != 0; capture = directory ? directory : "";
    tracking_samples.clear();
    if (offline) {
        state = {}; state.connected = true;
        state.head.pose = XRT_POSE_IDENTITY; state.head.pose.position.y = 1.6f;
        state.head.relation_flags = static_cast<xrt_space_relation_flags>(XRT_SPACE_RELATION_ORIENTATION_VALID_BIT |
            XRT_SPACE_RELATION_POSITION_VALID_BIT | XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT | XRT_SPACE_RELATION_POSITION_TRACKED_BIT);
        for (int i = 0; i < 2; ++i) {
            state.eyes[i] = XRT_POSE_IDENTITY; state.eyes[i].position.x = i == 0 ? -0.0315f : 0.0315f;
            state.fov[i] = {-0.85f, 0.85f, 0.85f, -0.85f};
            state.grip[i] = state.head; state.grip[i].pose.position = {i == 0 ? -0.25f : 0.25f, 1.25f, -0.4f};
            state.aim[i] = state.grip[i];
        }
    } else state = {};
}
extern "C" bool pocketxr_runtime_available() { std::lock_guard lock(state_mutex); return state.connected; }
extern "C" bool pocketxr_offline_test() { std::lock_guard lock(state_mutex); return offline; }
extern "C" void pocketxr_update_tracking(const pocketxr_tracking *value) { std::lock_guard lock(state_mutex); if (!offline) {
    state = *value; if(!state.connected) tracking_samples.clear();
} }
extern "C" void pocketxr_note_tracking_sample(int64_t time,uint64_t source) {
    if(time<=0 || !source) return;
    std::lock_guard lock(state_mutex);tracking_samples[time]=source;
    while(tracking_samples.size()>512) tracking_samples.erase(tracking_samples.begin());
}
extern "C" uint64_t pocketxr_tracking_source_for_time(int64_t time) {
    std::lock_guard lock(state_mutex);
    auto found=tracking_samples.upper_bound(time);
    return found==tracking_samples.begin()?state.source_timestamp_ns:std::prev(found)->second;
}
extern "C" void pocketxr_get_tracking(pocketxr_tracking *value) {
    std::lock_guard lock(state_mutex); *value = state;
    if (offline) { value->timestamp_ns = os_monotonic_get_ns(); offline_inputs(*value); }
}
extern "C" void pocketxr_notify_connection(bool connected) {
    union xrt_session_event event{};
    event.type=XRT_SESSION_EVENT_STATE_CHANGE;
    event.state.visible=connected; event.state.focused=connected;
    event.state.timestamp_ns=os_monotonic_get_ns();
    std::lock_guard lock(systems_mutex);
    for(auto *system:systems) b_system_broadcast_event(system,&event);
}
std::string pocketxr_capture_directory() { std::lock_guard lock(state_mutex); return capture; }
extern "C" xrt_result_t xrt_instance_create(xrt_instance_info *info, xrt_instance **out) {
    const auto *test=std::getenv("POCKETXR_OFFLINE_TEST");
    const bool local=test && std::string_view(test)=="1";
    pocketxr_finish_probe(!local && info && std::string_view(info->app_info.application_name)=="com.vrchat.oculus.quest");
    pocketxr_reset_spaces();
    pocketxr_configure_runtime(local, std::getenv("POCKETXR_CODEC_OUTPUT_DIR"));
    pocketxr_load_profile(info);
    auto *instance = new (std::nothrow) Instance;
    if (!instance) { pocketxr_finish_probe(false); pocketxr_clear_profile(); return XRT_ERROR_ALLOCATION; }
    if (info) instance->instance_info = *info;
    auto result = android_instance_base_init(&instance->android, instance, info);
    if (result != XRT_SUCCESS) { pocketxr_finish_probe(false); pocketxr_clear_profile(); delete instance; return result; }
    if (!pocketxr_offline_test()) {
        try { pocketxr_start_stream(info); }
        catch (const std::exception &error) {
            __android_log_print(ANDROID_LOG_ERROR,"PocketXRRuntime","Stream startup: %s",error.what());
            pocketxr_finish_probe(false); pocketxr_stop_stream(); pocketxr_clear_profile();
            android_instance_base_cleanup(&instance->android,instance); delete instance; return XRT_ERROR_ANDROID;
        }
    } else if(const char *audio=std::getenv("POCKETXR_AUDIO_TEST"); audio && std::string_view(audio)=="1") {
        pocketxr_start_audio(info,{});
    }
    *out = instance; return XRT_SUCCESS;
}
