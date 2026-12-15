// SPDX-License-Identifier: GPL-3.0-or-later
// Uses Monado's actual space graph and reference-space events, without a HMD.
#include "spaces.h"
#include "../compat/recenter.h"
#include "b_space_overseer.h"
#include "math/m_api.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_session.h"
#include "xrt/xrt_space.h"
#include "xrt/xrt_tracking.h"
#include <cmath>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
void close(float a, float b, const char *message) { require(std::abs(a-b) < 0.0001f, message); }
xrt_pose pose(float x, float y, float z, float yaw) {
    return {{0, std::sin(yaw/2), 0, std::cos(yaw/2)}, {x,y,z}};
}
struct Device {
    xrt_device base{};
    xrt_input input{};
    xrt_space_relation relation{};
    Device(xrt_tracking_origin *origin, xrt_input_name name) {
        base.tracking_origin=origin; base.inputs=&input; base.input_count=1;
        input.name=name; input.active=true;
        relation.relation_flags=static_cast<xrt_space_relation_flags>(XRT_SPACE_RELATION_ORIENTATION_VALID_BIT |
            XRT_SPACE_RELATION_POSITION_VALID_BIT | XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT |
            XRT_SPACE_RELATION_POSITION_TRACKED_BIT);
        base.get_tracked_pose=[](xrt_device *device,xrt_input_name,int64_t,xrt_space_relation *out) {
            *out=reinterpret_cast<Device *>(device)->relation; return XRT_SUCCESS;
        };
    }
};
struct Sink {
    xrt_session_event_sink base{};
    std::vector<xrt_session_event> events;
    Sink() {
        base.push_event=[](xrt_session_event_sink *sink,const xrt_session_event *event) {
            reinterpret_cast<Sink *>(sink)->events.push_back(*event); return XRT_SUCCESS;
        };
    }
};
xrt_space_relation locate(xrt_space_overseer *spaces,xrt_space *base,xrt_space *target) {
    const xrt_pose identity=XRT_POSE_IDENTITY;
    xrt_space_relation result{};
    const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    require(xrt_space_overseer_locate_space(spaces,base,&identity,now,
            target,&identity,&result)==XRT_SUCCESS, "Space locate failed");
    return result;
}
}

int main() {
    try {
        pocketxr_reset_spaces();
        require(!pocketxr_recenter_spaces(5000), "Request before system creation must remain pending");
        xrt_tracking_origin origin{}; origin.initial_offset=XRT_POSE_IDENTITY;
        Device head(&origin,XRT_INPUT_GENERIC_HEAD_POSE), hand(&origin,XRT_INPUT_TOUCH_GRIP_POSE);
        head.base.id.val=1; hand.base.id.val=2;
        head.relation.pose=pose(2,1.7f,-3,0);
        xrt_device *devices[]={&head.base,&hand.base};
        Sink sink;
        auto *managed=b_space_overseer_create(&sink.base);
        require(managed!=nullptr,"Space overseer allocation failed");
        auto initial=pocketxr_local_origin(head.relation);
        b_space_overseer_legacy_setup(managed,devices,2,&head.base,&initial,false,false);
        auto *spaces=reinterpret_cast<xrt_space_overseer *>(managed);
        pocketxr_register_spaces(spaces);
        auto view=locate(spaces,spaces->semantic.local,spaces->semantic.view);
        close(view.pose.position.y,0,"LOCAL must initially be at eye level");
        xrt_space *grip=nullptr;
        require(xrt_space_overseer_create_pose_space(spaces,&hand.base,XRT_INPUT_TOUCH_GRIP_POSE,&grip)==XRT_SUCCESS,
                "Controller space allocation failed");
        head.relation.pose=pose(4,1.7f,-1,1.5707963268f);
        const auto offset=pose(-0.25f,-0.3f,-0.4f,0);
        math_pose_transform(&head.relation.pose,&offset,&hand.relation.pose);
        require(pocketxr_recenter_spaces(5000), "Pending recenter did not apply after system creation");
        require(sink.events.size()==2 && sink.events[0].type==XRT_SESSION_EVENT_REFERENCE_SPACE_CHANGE_PENDING &&
                sink.events[0].ref_change.ref_type==XRT_SPACE_REFERENCE_TYPE_LOCAL &&
                sink.events[1].ref_change.ref_type==XRT_SPACE_REFERENCE_TYPE_LOCAL_FLOOR,
                "LOCAL and LOCAL_FLOOR change events were not delivered");
        view=locate(spaces,spaces->semantic.local,spaces->semantic.view);
        close(view.pose.position.x,0,"Head X did not recenter"); close(view.pose.position.z,0,"Head Z did not recenter");
        close(view.pose.orientation.y,0,"Head heading did not recenter");
        auto controller=locate(spaces,spaces->semantic.local,grip);
        close(controller.pose.position.x,-0.25f,"Controller X used a different origin");
        close(controller.pose.position.y,-0.3f,"Controller height used a different origin");
        close(controller.pose.position.z,-0.4f,"Controller Z used a different origin");
        auto floor=locate(spaces,spaces->semantic.local_floor,spaces->semantic.view);
        close(floor.pose.position.y,1.7f,"Recenter changed physical floor height");
        auto stage=locate(spaces,spaces->semantic.stage,spaces->semantic.view);
        close(stage.pose.position.x,4,"Recenter moved STAGE"); close(stage.pose.position.z,-1,"Recenter moved STAGE");
        require(pocketxr_recenter_spaces(5000) && pocketxr_recenter_spaces(4999) && sink.events.size()==2,
                "Duplicate or reordered request repeated a reset");
        auto flags=head.relation.relation_flags; head.relation.relation_flags=XRT_SPACE_RELATION_BITMASK_NONE;
        require(!pocketxr_recenter_spaces(5001) && sink.events.size()==2,"Invalid tracking should defer recenter");
        head.relation.relation_flags=flags;
        require(pocketxr_recenter_spaces(5001) && sink.events.size()==4,"Deferred recenter did not recover");

        const auto session=reinterpret_cast<XrSession>(std::uintptr_t{1});
        XrEventDataReferenceSpaceChangePending event{};
        event.type=XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING;
        event.session=session; event.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL; event.changeTime=100;
        std::uint32_t total=2,user=0; XrTime last=0;
        require(pocketxr_note_user_recenter(event,session,total,user,last),"VrApi did not count user recenter");
        require(!pocketxr_note_user_recenter(event,session,total,user,last),"VrApi counted a duplicate event");
        event.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR;
        require(!pocketxr_note_user_recenter(event,session,total,user,last),"VrApi counted the floor event twice");
        event.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL; event.changeTime=99;
        require(!pocketxr_note_user_recenter(event,session,total,user,last),"VrApi counted a reordered event");
        event.changeTime=101;
        require(!pocketxr_note_user_recenter(event,XR_NULL_HANDLE,total,user,last),"VrApi accepted another session");
        require(pocketxr_note_user_recenter(event,session,total,user,last) && user==2 && total==4,
                "VrApi total and user reset counts disagreed");
        xrt_space_reference(&grip,nullptr);
        xrt_space_overseer_destroy(&spaces);
        require(!pocketxr_recenter_spaces(5002),"Destroyed system was still registered");
        std::cout<<"{\"success\":true,\"real_headset_tested\":false,\"local_eye_level\":true,"
            "\"head_and_controller_origin_synced\":true,\"floor_and_stage_preserved\":true,"
            "\"reference_space_events\":"<<sink.events.size()<<",\"vrapi_user_recenter_count\":"<<user
            <<",\"pending_duplicate_and_invalid_tracking_verified\":true,\"space_teardown_verified\":true,"
            "\"spaces\":"<<pocketxr_space_statistics()<<"}\n";
        return 0;
    } catch(const std::exception &error) {
        std::cerr<<"Recenter probe: "<<error.what()<<'\n'; return 1;
    }
}
