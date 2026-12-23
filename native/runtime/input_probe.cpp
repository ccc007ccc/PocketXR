// SPDX-License-Identifier: GPL-3.0-or-later
// Exercises the production wire conversion, Monado hand tracker and Touch flags
// on Android without acquiring the foreground, installing a game or using a Quest.
#include "controller.h"
#include "../compat/touch.h"
#include "../wivrn_input.h"
#include "b_hand_tracker.h"
#include "b_space_overseer.h"
#include "xrt/xrt_session.h"
#include "xrt/xrt_tracking.h"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool result,const char *message) { if(!result) throw std::runtime_error(message); }
bool near(float a,float b) { return std::abs(a-b)<0.0001f; }
void touches() {
    using enum wivrn::device_id;
    struct Touch { wivrn::device_id id; xrt_input_name name; int side; };
    constexpr Touch cases[]={
        {LEFT_X_TOUCH,XRT_INPUT_TOUCH_X_TOUCH,0},{LEFT_Y_TOUCH,XRT_INPUT_TOUCH_Y_TOUCH,0},
        {A_TOUCH,XRT_INPUT_TOUCH_A_TOUCH,1},{B_TOUCH,XRT_INPUT_TOUCH_B_TOUCH,1},
        {LEFT_TRIGGER_TOUCH,XRT_INPUT_TOUCH_TRIGGER_TOUCH,0},{RIGHT_TRIGGER_TOUCH,XRT_INPUT_TOUCH_TRIGGER_TOUCH,1},
        {LEFT_THUMBSTICK_TOUCH,XRT_INPUT_TOUCH_THUMBSTICK_TOUCH,0},{RIGHT_THUMBSTICK_TOUCH,XRT_INPUT_TOUCH_THUMBSTICK_TOUCH,1},
        {LEFT_THUMBREST_TOUCH,XRT_INPUT_TOUCH_THUMBREST_TOUCH,0},{RIGHT_THUMBREST_TOUCH,XRT_INPUT_TOUCH_THUMBREST_TOUCH,1},
        {LEFT_THUMB_PROXIMITY,XRT_INPUT_TOUCH_THUMB_PROXIMITY,0},{RIGHT_THUMB_PROXIMITY,XRT_INPUT_TOUCH_THUMB_PROXIMITY,1},
        {LEFT_TRIGGER_PROXIMITY,XRT_INPUT_TOUCH_TRIGGER_PROXIMITY,0},{RIGHT_TRIGGER_PROXIMITY,XRT_INPUT_TOUCH_TRIGGER_PROXIMITY,1}};
    pocketxr_tracking state{};
    for(auto test:cases) {
        const auto snapshot=pocketxr::decode_inputs({{{test.id,1,1100}}},100);
        pocketxr::apply_inputs(state,snapshot,.2f);
        int count=0;
        for(int h=0;h<2;++h) for(auto name:pocketxr::device_inputs(h)) {
            xrt_input input{}; input.name=name;
            pocketxr::set_input(input,state,h);
            if(XRT_GET_INPUT_TYPE(name)==XRT_INPUT_TYPE_BOOLEAN && input.value.boolean) {
                require(name==test.name && h==test.side,"Wrong touch, click or side");
                ++count;
            }
        }
        require(count==1 && state.input_timestamp_ns==1000,"Missing contact");
    }
    pocketxr::apply_inputs(state,pocketxr::decode_inputs({{{RIGHT_TRIGGER_VALUE,.84f,1100},
        {RIGHT_SQUEEZE_VALUE,.95f,1100},{A_CLICK,1,1100},{LEFT_THUMBSTICK_X,.1f,1100}}},0),.2f);
    require(state.a && near(state.trigger[1],.84f) && near(state.squeeze[1],.95f) && state.stick[0].x==0 &&
            !state.trigger_near[1],"Analog or click changed");
    pocketxr::apply_inputs(state,pocketxr::decode_inputs({},0),0);
    require(!state.a && !state.squeeze[1] && !state.trigger[1],"Lost release");
    using pocketxr::touch_poses;
    require(touch_poses(0,false,false,false,false,0)==0x300,"Open fingers");
    require(touch_poses(0,true,true,true,false,0)==0,"Near is not touch");
    require(touch_poses(0x20,false,false,false,false,0)==0x620,"Left stick, index out");
    require(touch_poses(0x20,true,false,false,false,0)==0xa20,"Right stick, index out");
    require(touch_poses(0x1040,false,false,false,false,1)==0x3040,"Left thumb rest with trigger");
    require(touch_poses(0x1040,true,false,false,false,1)==0x5040,"Right thumb rest with trigger");
    require(touch_poses(0x41,true,false,false,false,1)==0x41,"Fist with A and trigger");
}
void calibration() {
    xrt_space_relation grip{};
    grip.pose=XRT_POSE_IDENTITY;
    grip.relation_flags=XRT_SPACE_RELATION_BITMASK_ALL;
    grip.angular_velocity={0,2,0};
    pocketxr::adjust_grip(grip,40);
    require(near(grip.pose.position.z,.04f) && near(grip.linear_velocity.x,.08f),"Wrist shift or velocity");
    grip.pose.orientation={0,.70710678f,0,.70710678f};
    pocketxr::adjust_grip(grip,40);
    require(near(grip.pose.position.x,.04f) && near(grip.pose.position.z,.04f),"World-space offset");
}
constexpr int64_t now=2'000'000'000;
struct Tracker {
    xrt_device base{};
    pocketxr::HandSample sample;
};
void joints() {
    using Hand=wivrn::from_headset::hand_tracking;
    Hand h{}; h.hand=Hand::left; h.timestamp=now+100;
    auto &poses=h.joints.emplace();
    for(size_t i=0;i<poses.size();++i) {
        poses[i].orientation=pack({0,.6f,0,.8f});
        poses[i].position={-.2f,1.3f,-.35f-.01f*i};
        poses[i].radius=75; poses[i].flags=51;
    }
    auto sample=pocketxr::decode_hand(h,100);
    require(sample && !sample->side && !sample->controller && sample->timestamp_ns==now,"Incorrect hand source");
    Tracker tracker{}; tracker.sample.update(*sample);
    xrt_tracking_origin origin{}; origin.initial_offset=XRT_POSE_IDENTITY;
    xrt_device head{}; head.tracking_origin=&origin; head.id.val=1;
    xrt_input head_input{}; head_input.name=XRT_INPUT_GENERIC_HEAD_POSE; head.inputs=&head_input; head.input_count=1;
    auto &dev=tracker.base; dev.tracking_origin=&origin; dev.id.val=2;
    xrt_input inputs[2]{}; inputs[0].name=XRT_INPUT_HT_UNOBSTRUCTED_LEFT; inputs[1].name=XRT_INPUT_HT_CONFORMING_LEFT;
    dev.inputs=inputs; dev.input_count=2; dev.supported.hand_tracking=true;
    dev.get_hand_tracking=[](xrt_device *d,xrt_input_name name,int64_t t,xrt_hand_joint_set *out,int64_t *stamp) {
        return reinterpret_cast<Tracker *>(d)->sample.locate(0,name,true,t,*out,*stamp);
    };
    xrt_system_devices sys{}; sys.static_roles.hand_tracking.unobstructed.left=&dev;
    sys.static_roles.hand_tracking.conforming.left=&dev;
    xrt_device *devices[]={&head,&dev};
    xrt_session_event_sink sink{};
    auto *managed=b_space_overseer_create(&sink);
    xrt_pose identity=XRT_POSE_IDENTITY;
    b_space_overseer_legacy_setup(managed,devices,2,&head,&identity,false,false);
    auto *spaces=reinterpret_cast<xrt_space_overseer *>(managed);
    xrt_hand_tracker_create_info info{}; info.hand=XRT_HAND_LEFT;
    info.requested_sources[0]=XRT_INPUT_HT_UNOBSTRUCTED_LEFT; info.requested_source_count=1;
    xrt_hand_tracker *ht=nullptr;
    require(b_hand_tracker_create(&sys,&info,&ht)==XRT_SUCCESS,"Monado hand tracker");
    xrt_hand_tracker_location location{};
    auto active=[&](int64_t at) {
        require(xrt_hand_tracker_locate(ht,spaces,spaces->semantic.stage,&identity,at,&location)==XRT_SUCCESS,"Locate hand");
        return location.is_active;
    };
    require(active(now),"Inactive optical hand");
    for(size_t i=0;i<poses.size();++i) {
        auto &j=location.hand_joint_set.values.hand_joint_set_default[i];
        require(near(j.radius,.0075f) && near(j.relation.pose.position.z,poses[i].position.z) &&
                near(j.relation.pose.position.x,-.2f) && (j.relation.relation_flags&51)==51,"Joint conversion");
    }
    require(!active(now+200'000'000),"Stale hand");
    h.hand=Hand::left_controller; ++h.timestamp; tracker.sample.update(*pocketxr::decode_hand(h,100));
    tracker.sample.update(*sample);
    require(!active(now),"Controller skeleton or stale packet replaced free hand");
    h.hand=Hand::left; ++h.timestamp; tracker.sample.update(*pocketxr::decode_hand(h,100));
    require(active(now),"Did not return to bare hands");
    h.joints.reset(); ++h.timestamp; tracker.sample.update(*pocketxr::decode_hand(h,100));
    require(!active(now),"Missing hand was frozen");
    h.hand=Hand::right; require(pocketxr::decode_hand(h,100)->side==1,"Wrong right hand");
    xrt_hand_tracker_destroy(&ht);
    xrt_space_overseer_destroy(&spaces);
}
}
int main() {
    try { touches(); calibration(); joints(); }
    catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
    std::cout<<"Touch, proximity, VrApi gestures, grip calibration and 26 optical joints passed\n";
}
