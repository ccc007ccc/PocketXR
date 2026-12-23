// SPDX-License-Identifier: GPL-3.0-or-later
#include <jni.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <android/log.h>
#include <dlfcn.h>
#include "hle/vrapi/abi.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> scene_stop{false};
// SceneActivity serializes runs. Only explicit capture runs need readbacks or frame journals.
thread_local bool capture_enabled=false;
thread_local bool frame_ids=false;
std::string quote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '\\' || c == '"') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 32) out += ' ';
        else out += static_cast<char>(c);
    }
    return out + '"';
}
void check(XrResult result, const char *call) {
    if (XR_FAILED(result)) throw std::runtime_error(std::string(call) + ": " + std::to_string(result));
}
void egl_check(bool success, const char *call) {
    if (!success) throw std::runtime_error(std::string(call) + ": EGL " + std::to_string(eglGetError()));
}
struct Resources {
    int capture_period=48,capture_last=336;
    struct Readback { int frame=-1, eye=0; GLuint texture=0; };
    size_t captured=0;
    int width=0, height=0;
    std::vector<Readback> captures;
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    XrActionSet action_set = XR_NULL_HANDLE;
    XrAction aim_action = XR_NULL_HANDLE, trigger_action = XR_NULL_HANDLE;
    XrAction stick_action = XR_NULL_HANDLE, select_action = XR_NULL_HANDLE, haptic_action = XR_NULL_HANDLE;
    XrPath hands[2]{};
    XrSpace hand_spaces[2]{};
    float previous_trigger[2]{};
    XrSwapchain swapchains[2]{};
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config{};
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    GLuint fbo = 0, capture_fbo = 0, depth = 0, program = 0, vao = 0, buffer = 0;
    bool focus_chart=false,color_chart=false;
    GLuint chart_fbo=0, chart_depth=0;
    PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC attach_msaa=nullptr;
    PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC attach_views=nullptr;
    void destroy_xr() {
        for (auto &hand : hand_spaces) if (hand) { xrDestroySpace(hand); hand = XR_NULL_HANDLE; }
        if (space) { xrDestroySpace(space); space = XR_NULL_HANDLE; }
        for (auto &sc : swapchains) if (sc) { xrDestroySwapchain(sc); sc = XR_NULL_HANDLE; }
        if (session) { xrDestroySession(session); session = XR_NULL_HANDLE; }
        if (action_set) { xrDestroyActionSet(action_set); action_set = XR_NULL_HANDLE; }
        if (instance) { check(xrDestroyInstance(instance), "xrDestroyInstance"); instance = XR_NULL_HANDLE; }
    }
    ~Resources() {
        try { destroy_xr(); } catch (...) {}
        if (context != EGL_NO_CONTEXT) {
            eglMakeCurrent(display, surface, surface, context);
            glDeleteFramebuffers(1,&chart_fbo);
            glDeleteTextures(1,&chart_depth);
            for(auto &capture:captures) glDeleteTextures(1,&capture.texture);
            glDeleteFramebuffers(1,&capture_fbo);
            glDeleteFramebuffers(1, &fbo); glDeleteRenderbuffers(1, &depth); glDeleteProgram(program);
            glDeleteVertexArrays(1, &vao); glDeleteBuffers(1, &buffer);
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
        }
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        if (display != EGL_NO_DISPLAY) eglTerminate(display);
    }
    void graphics(int width, int height, bool array=false) {
        if(width<1 || height<1 || width>8192 || height>8192)
            throw std::runtime_error("Unsupported recommended eye dimensions");
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY); egl_check(display != EGL_NO_DISPLAY, "eglGetDisplay");
        egl_check(eglInitialize(display, nullptr, nullptr), "eglInitialize");
        const EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
        EGLint count = 0; egl_check(eglChooseConfig(display,attributes,&config,1,&count) && count == 1,"eglChooseConfig");
        const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        context = eglCreateContext(display,config,EGL_NO_CONTEXT,context_attributes); egl_check(context != EGL_NO_CONTEXT,"eglCreateContext");
        const EGLint surface_attributes[] = {EGL_WIDTH,16,EGL_HEIGHT,16,EGL_NONE};
        surface = eglCreatePbufferSurface(display,config,surface_attributes); egl_check(surface != EGL_NO_SURFACE,"eglCreatePbufferSurface");
        egl_check(eglMakeCurrent(display,surface,surface,context),"eglMakeCurrent");
        glGenFramebuffers(1,&fbo); glGenRenderbuffers(1,&depth); glBindRenderbuffer(GL_RENDERBUFFER,depth);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,width,height);
        if(capture_enabled) {
            glGenFramebuffers(1,&capture_fbo);
            // Allocate before the timed loop. A Quest 3 eye at 250% takes 109 MiB.
            this->width=width; this->height=height;
            const size_t budget=(512u*1024*1024)/(size_t(width)*height*4);
            captures.resize(std::min(budget,size_t(1+capture_last/(capture_period/2))));
            for(auto &sample:captures) {
                glGenTextures(1,&sample.texture);
                glBindTexture(GL_TEXTURE_2D,sample.texture);
                glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,width,height);
            }
            glBindTexture(GL_TEXTURE_2D,0);
            if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("Source capture allocation failed");
        }
        const char *vs = R"(#version 300 es
            layout(location=0) in vec3 position; layout(location=1) in vec3 vertex_color;
            uniform mat4 transform; out vec3 color;
            void main() { gl_Position=transform*vec4(position,1.0); color=vertex_color; })";
        const char *fs = R"(#version 300 es
            precision highp float; in vec3 color; out vec4 result;
            void main() { result=vec4(color,1.0); })";
        focus_chart=capture_enabled && std::getenv("POCKETXR_FOCUS_CHART");
        color_chart=capture_enabled && std::getenv("POCKETXR_COLOR_CHART");
        if(focus_chart) {
            // Exercise the common Quest 4x MSAA path only in this test.
            // Some Adreno drivers skip scaled bins for small 1x render targets.
            glGenFramebuffers(1,&chart_fbo);
            if(array) {
                attach_views=reinterpret_cast<PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC>(
                    eglGetProcAddress("glFramebufferTextureMultisampleMultiviewOVR"));
                if(!attach_views) throw std::runtime_error("Missing OVR multiview MSAA");
                glGenTextures(1,&chart_depth);
                glBindTexture(GL_TEXTURE_2D_ARRAY,chart_depth);
                glTexStorage3D(GL_TEXTURE_2D_ARRAY,1,GL_DEPTH_COMPONENT24,width,height,2);
            } else {
                attach_msaa=reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC>(
                    eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
                if(!attach_msaa) throw std::runtime_error("Missing EXT render-to-texture MSAA");
                glRenderbufferStorageMultisample(GL_RENDERBUFFER,4,GL_DEPTH_COMPONENT24,width,height);
            }
            vs=R"(#version 300 es
                void main() { gl_Position=vec4(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.,0.,1.); })";
            if(array) vs=R"(#version 300 es
                #extension GL_OVR_multiview2 : require
                layout(num_views=2) in;
                void main() { gl_Position=vec4(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.,0.,1.); })";
            fs=R"(#version 300 es
                precision highp float;
                out vec4 result;
                void main() {
                    vec2 p=floor(gl_FragCoord.xy);
                    vec2 stripe=mod(p,2.);
                    result=vec4(vec3(.1+.4*(stripe.x+stripe.y)),1.);
                })";
        }
        GLuint shaders[2]{};
        for (int i=0;i<2;++i) {
            shaders[i]=glCreateShader(i==0?GL_VERTEX_SHADER:GL_FRAGMENT_SHADER);
            const char *source=i==0?vs:fs; glShaderSource(shaders[i],1,&source,nullptr); glCompileShader(shaders[i]);
            GLint good=0; glGetShaderiv(shaders[i],GL_COMPILE_STATUS,&good);
            if (!good) throw std::runtime_error("Scene shader compile failed");
        }
        program=glCreateProgram(); for(auto s:shaders) glAttachShader(program,s); glLinkProgram(program);
        for(auto s:shaders) glDeleteShader(s); GLint good=0; glGetProgramiv(program,GL_LINK_STATUS,&good);
        if (!good) throw std::runtime_error("Scene shader link failed");
        const float corners[8][3]={{-1,-1,-1},{1,-1,-1},{-1,1,-1},{1,1,-1},{-1,-1,1},{1,-1,1},{-1,1,1},{1,1,1}};
        const int indices[36]={0,2,1,1,2,3,4,5,6,5,7,6,0,4,2,4,6,2,1,3,5,5,3,7,2,6,3,6,7,3,0,1,4,1,5,4};
        std::vector<float> vertices;
        for(int i:indices) { for(float f:corners[i]) vertices.push_back(f); for(float f:corners[i]) vertices.push_back(0.5f+0.45f*f); }
        glGenVertexArrays(1,&vao); glBindVertexArray(vao); glGenBuffers(1,&buffer); glBindBuffer(GL_ARRAY_BUFFER,buffer);
        glBufferData(GL_ARRAY_BUFFER,vertices.size()*sizeof(float),vertices.data(),GL_STATIC_DRAW);
        for(int i=0;i<2;++i) { glEnableVertexAttribArray(i); glVertexAttribPointer(i,3,GL_FLOAT,GL_FALSE,6*sizeof(float),reinterpret_cast<void*>(static_cast<uintptr_t>(i*3*sizeof(float)))); }
    }
};
using Matrix = std::array<float,16>;
struct Controls {
    XrPosef aim[2]{};
    bool pose_valid[2]{}, select[2]{};
    float trigger[2]{};
    XrVector2f stick[2]{};
    uint64_t changes = 0, haptics = 0;
};
void setup_controls(Resources &r) {
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(set.actionSetName,sizeof(set.actionSetName),"pocketxr_controls");
    std::snprintf(set.localizedActionSetName,sizeof(set.localizedActionSetName),"PocketXR controls");
    check(xrCreateActionSet(r.instance,&set,&r.action_set),"xrCreateActionSet");
    for(int hand=0;hand<2;++hand)
        check(xrStringToPath(r.instance,hand?"/user/hand/right":"/user/hand/left",&r.hands[hand]),"hand path");
    auto action=[&](const char *name,XrActionType type,XrAction &out) {
        XrActionCreateInfo create{XR_TYPE_ACTION_CREATE_INFO}; create.actionType=type;
        std::snprintf(create.actionName,sizeof(create.actionName),"%s",name);
        std::snprintf(create.localizedActionName,sizeof(create.localizedActionName),"%s",name);
        create.countSubactionPaths=2; create.subactionPaths=r.hands;
        check(xrCreateAction(r.action_set,&create,&out),"xrCreateAction");
    };
    action("aim",XR_ACTION_TYPE_POSE_INPUT,r.aim_action);
    action("trigger",XR_ACTION_TYPE_FLOAT_INPUT,r.trigger_action);
    action("stick",XR_ACTION_TYPE_VECTOR2F_INPUT,r.stick_action);
    action("select",XR_ACTION_TYPE_BOOLEAN_INPUT,r.select_action);
    action("vibration",XR_ACTION_TYPE_VIBRATION_OUTPUT,r.haptic_action);
    std::vector<XrActionSuggestedBinding> bindings;
    for(int hand=0;hand<2;++hand) {
        std::string prefix=hand?"/user/hand/right":"/user/hand/left";
        auto bind=[&](XrAction a,const char *suffix) {
            XrPath path{}; check(xrStringToPath(r.instance,(prefix+suffix).c_str(),&path),"binding path");
            bindings.push_back({a,path});
        };
        bind(r.aim_action,"/input/aim/pose"); bind(r.trigger_action,"/input/trigger/value");
        bind(r.stick_action,"/input/thumbstick"); bind(r.select_action,hand?"/input/a/click":"/input/x/click");
        bind(r.haptic_action,"/output/haptic");
    }
    XrPath profile{}; check(xrStringToPath(r.instance,"/interaction_profiles/oculus/touch_controller",&profile),"Touch profile");
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile=profile; suggested.countSuggestedBindings=static_cast<uint32_t>(bindings.size()); suggested.suggestedBindings=bindings.data();
    check(xrSuggestInteractionProfileBindings(r.instance,&suggested),"xrSuggestInteractionProfileBindings");
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO}; attach.countActionSets=1; attach.actionSets=&r.action_set;
    check(xrAttachSessionActionSets(r.session,&attach),"xrAttachSessionActionSets");
    for(int hand=0;hand<2;++hand) {
        XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO}; space.action=r.aim_action;
        space.subactionPath=r.hands[hand]; space.poseInActionSpace.orientation.w=1;
        check(xrCreateActionSpace(r.session,&space,&r.hand_spaces[hand]),"xrCreateActionSpace");
    }
}
Controls read_controls(Resources &r,XrTime time) {
    Controls controls;
    XrActiveActionSet active{r.action_set,XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO}; sync.countActiveActionSets=1; sync.activeActionSets=&active;
    check(xrSyncActions(r.session,&sync),"xrSyncActions");
    for(int hand=0;hand<2;++hand) {
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO}; get.subactionPath=r.hands[hand];
        get.action=r.aim_action; XrActionStatePose pose{XR_TYPE_ACTION_STATE_POSE};
        check(xrGetActionStatePose(r.session,&get,&pose),"xrGetActionStatePose");
        if(pose.isActive) {
            XrSpaceLocation location{XR_TYPE_SPACE_LOCATION}; check(xrLocateSpace(r.hand_spaces[hand],r.space,time,&location),"locate controller");
            controls.pose_valid[hand]=(location.locationFlags&(XR_SPACE_LOCATION_ORIENTATION_VALID_BIT|XR_SPACE_LOCATION_POSITION_VALID_BIT))
                ==(XR_SPACE_LOCATION_ORIENTATION_VALID_BIT|XR_SPACE_LOCATION_POSITION_VALID_BIT);
            controls.aim[hand]=location.pose;
        }
        get.action=r.trigger_action; XrActionStateFloat trigger{XR_TYPE_ACTION_STATE_FLOAT};
        check(xrGetActionStateFloat(r.session,&get,&trigger),"xrGetActionStateFloat");
        controls.trigger[hand]=trigger.isActive?trigger.currentState:0.f;
        get.action=r.stick_action; XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
        check(xrGetActionStateVector2f(r.session,&get,&stick),"xrGetActionStateVector2f");
        controls.stick[hand]=stick.isActive?stick.currentState:XrVector2f{};
        get.action=r.select_action; XrActionStateBoolean select{XR_TYPE_ACTION_STATE_BOOLEAN};
        check(xrGetActionStateBoolean(r.session,&get,&select),"xrGetActionStateBoolean");
        controls.select[hand]=select.isActive && select.currentState;
        controls.changes+=trigger.changedSinceLastSync+stick.changedSinceLastSync+select.changedSinceLastSync;
        if((select.isActive && select.currentState && select.changedSinceLastSync)
                || (trigger.isActive && trigger.currentState>0.75f && r.previous_trigger[hand]<=0.75f)) {
            XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO}; info.action=r.haptic_action; info.subactionPath=r.hands[hand];
            XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION}; vibration.duration=50'000'000;
            vibration.frequency=XR_FREQUENCY_UNSPECIFIED; vibration.amplitude=0.4f;
            check(xrApplyHapticFeedback(r.session,&info,reinterpret_cast<const XrHapticBaseHeader*>(&vibration)),"xrApplyHapticFeedback");
            ++controls.haptics;
        }
        r.previous_trigger[hand]=controls.trigger[hand];
    }
    return controls;
}
void write_controls(std::ostream &journal,const Controls &controls) {
    journal<<",\"controls\":[";
    for(int hand=0;hand<2;++hand) {
        if(hand) journal<<',';
        const auto &p=controls.aim[hand];
        journal<<"{\"pose_valid\":"<<(controls.pose_valid[hand]?"true":"false")
            <<",\"pose\":["<<p.position.x<<','<<p.position.y<<','<<p.position.z<<','<<p.orientation.x<<','<<p.orientation.y<<','<<p.orientation.z<<','<<p.orientation.w
            <<"],\"trigger\":"<<controls.trigger[hand]<<",\"stick\":["<<controls.stick[hand].x<<','<<controls.stick[hand].y
            <<"],\"select\":"<<(controls.select[hand]?"true":"false")<<'}';
    }
    journal<<"],\"input_changes\":"<<controls.changes<<",\"haptic_requests\":"<<controls.haptics;
}
Matrix multiply(const Matrix &a,const Matrix &b) {
    Matrix c{}; for(int col=0;col<4;++col) for(int row=0;row<4;++row) for(int k=0;k<4;++k) c[col*4+row]+=a[k*4+row]*b[col*4+k]; return c;
}
Matrix inverse_pose(const XrPosef &pose) {
    auto q=pose.orientation; float x=-q.x,y=-q.y,z=-q.z,w=q.w;
    Matrix m{1-2*y*y-2*z*z,2*x*y+2*w*z,2*x*z-2*w*y,0, 2*x*y-2*w*z,1-2*x*x-2*z*z,2*y*z+2*w*x,0,
             2*x*z+2*w*y,2*y*z-2*w*x,1-2*x*x-2*y*y,0, 0,0,0,1};
    for(int row=0;row<3;++row) m[12+row]=-m[row]*pose.position.x-m[4+row]*pose.position.y-m[8+row]*pose.position.z;
    return m;
}
Matrix projection(const XrFovf &fov) {
    float l=std::tan(fov.angleLeft),r=std::tan(fov.angleRight),d=std::tan(fov.angleDown),u=std::tan(fov.angleUp);
    Matrix m{}; m[0]=2/(r-l); m[5]=2/(u-d); m[8]=(r+l)/(r-l); m[9]=(u+d)/(u-d); m[10]=-1.002f; m[11]=-1; m[14]=-0.2002f; return m;
}
void draw_view(Resources &r,const Matrix &view_projection,int frame,int eye,int width,int height,const Controls &controls) {
    glViewport(0,0,width,height); glDisable(GL_SCISSOR_TEST);
    if(r.color_chart) {
        // Linear RGBA8 reference patches. Keep both eyes identical and the
        // chart fixed in view space so that reprojection cannot change the test.
        static constexpr unsigned char patches[][3]={
            {0,0,0},{4,4,4},{18,18,18},{64,64,64},{145,145,145},{255,255,255},
            {255,0,0},{0,255,0},{0,0,255},{0,255,255},{255,0,255},{255,255,0},
            {160,24,24},{24,160,24},{24,24,160},{24,160,160},{160,24,160},{160,160,24},
            {72,32,18},{205,100,63},{213,148,28},{18,100,185},{16,64,35},{54,32,108}
        };
        glEnable(GL_SCISSOR_TEST);
        for(int y=0;y<4;++y) for(int x=0;x<6;++x) {
            const auto &rgb=patches[y*6+x];
            glScissor(x*width/6,y*height/4,(x+1)*width/6-x*width/6,(y+1)*height/4-y*height/4);
            glClearColor(rgb[0]/255.f,rgb[1]/255.f,rgb[2]/255.f,1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
        if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("Color chart rendering failed");
        return;
    }
    glClearColor(eye?0.08f:0.22f,0.12f,eye?0.22f:0.08f,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST); int cell=width/8; glScissor((frame*17)%(width-cell+1),height/3,cell,height/3);
    glClearColor(0.8f,(frame%72)/72.f,0.3f,1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST);
    float scale=0.28f+0.12f*controls.trigger[0];
    float angle=frame/72.f; float c=std::cos(angle)*scale,s=std::sin(angle)*scale;
    Matrix model{c,0,-s,0, 0,scale,0,0, s,0,c,0, 0.5f*controls.stick[0].x,1.6f,-1.5f,1};
    auto transform=multiply(view_projection,model);
    glEnable(GL_DEPTH_TEST); glUseProgram(r.program); glUniformMatrix4fv(glGetUniformLocation(r.program,"transform"),1,GL_FALSE,transform.data());
    glBindVertexArray(r.vao); glDrawArrays(GL_TRIANGLES,0,36); glDisable(GL_DEPTH_TEST);
    // Only the instrumented loopback requests a tag. Its position is asymmetric
    // so the verifier also detects flips. White, black, eye, 12 frame bits, parity.
    if(frame_ids) {
        unsigned tag=1u | (unsigned(eye)<<2) | ((unsigned(frame)&4095u)<<3);
        tag|=unsigned(__builtin_parity(tag))<<15;
        glEnable(GL_SCISSOR_TEST);
        for(int i=0;i<16;++i) {
            float c=float((tag>>i)&1u);
            glScissor((i+1)*width/40,height-2*height/40,width/40,height/40);
            glClearColor(c,c,c,1); glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
    }
    if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("Scene rendering failed");
}
void draw(Resources &r,const XrView &view,int frame,int eye,int width,int height,const Controls &controls) {
    draw_view(r,multiply(projection(view.fov),inverse_pose(view.pose)),frame,eye,width,height,controls);
}
void draw_chart(Resources &r,GLuint texture,int eye) {
    if(!r.attach_views || eye==0) {
        glBindFramebuffer(GL_FRAMEBUFFER,r.chart_fbo);
        if(r.attach_views) {
            r.attach_views(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,texture,0,4,0,2);
            r.attach_views(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,r.chart_depth,0,4,0,2);
        } else {
            r.attach_msaa(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0,4);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,r.depth);
        }
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("FFR chart framebuffer incomplete");
        glViewport(0,0,r.width,r.height);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glUseProgram(r.program);
        glDrawArrays(GL_TRIANGLES,0,3);
        const GLenum discard=GL_DEPTH_ATTACHMENT;
        glInvalidateFramebuffer(GL_FRAMEBUFFER,1,&discard);
    }
    // Read each resolved layer separately, never from a multiview framebuffer.
    glBindFramebuffer(GL_FRAMEBUFFER,r.fbo);
    if(r.attach_views) glFramebufferTextureLayer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,texture,0,eye);
    else glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("FFR chart rendering failed");
}
void capture(Resources &r,int frame,int eye) {
    // Stagger full-size readbacks across the two eyes: resolving both render
    // targets in one display slot can cause that application frame to be missed.
    // The journal still identifies which sampled frames were actually latched.
    // Avoid the initial frame, which can precede the first visible projection.
    if(!capture_enabled || frame%r.capture_period != (eye ? 3 : 1)*r.capture_period/4 || frame>r.capture_last) return;
    if(r.captured==r.captures.size()) return;
    // Snapshot while the app owns this image. A read to a pixel pack buffer
    // here can stall the frame long enough for the compositor to skip it.
    auto &sample=r.captures[r.captured++];
    sample.frame=frame; sample.eye=eye;
    // Keep the selected array layer attached to the read framebuffer. Some
    // mobile drivers copy layer zero when using glCopyTexSubImage2D here.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,r.capture_fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,sample.texture,0);
    glBlitFramebuffer(0,0,r.width,r.height,0,0,r.width,r.height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,r.fbo);
    if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("Source snapshot failed");
}
void write_captures(Resources &r,const std::string &directory) {
    if(!r.captured) return;
    std::vector<uint8_t> pixels(size_t(r.width)*r.height*4), row(r.width*3);
    glBindFramebuffer(GL_FRAMEBUFFER,r.fbo);
    for(size_t i=0;i<r.captured;++i) {
        const auto &capture=r.captures[i];
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,capture.texture,0);
        glReadPixels(0,0,r.width,r.height,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("Source readback failed");
        std::ofstream file(directory+"/source-"+std::to_string(capture.frame)+"-eye-"+std::to_string(capture.eye)+".ppm",std::ios::binary);
        file<<"P6\n"<<r.width<<' '<<r.height<<"\n255\n";
        for(int y=r.height-1;y>=0;--y) {
            const auto *src=pixels.data()+size_t(y)*r.width*4;
            for(int x=0;x<r.width;++x) std::copy_n(src+x*4,3,row.data()+x*3);
            file.write(reinterpret_cast<const char*>(row.data()),row.size());
        }
        if(!file) throw std::runtime_error("Source capture failed");
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0);
}
// For the dedicated image check only. A full-resolution snapshot can miss
// its display slot. Leave time after *submission* for that exact source to
// be latched before the next frame replaces it. Never use this run for FPS.
void hold_sample(const Resources &r,uint64_t frame) {
    if(r.captured && r.captures[r.captured-1].frame==static_cast<int>(frame) &&
       std::getenv("POCKETXR_SCENE_IMAGE_CHECK"))
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
}
std::string run(JNIEnv *env,jobject activity,const std::string &directory,int seconds,bool offline,bool array,int connection_seconds) {
    Resources r; std::string stage="loader initialization"; uint64_t frames=0,rendered=0,valid_poses=0;
    if(seconds>6) { r.capture_period=std::max(48,((seconds*72/16+47)/48)*48); r.capture_last=seconds*72-1; }
    uint64_t controller_frames[2]{},input_changes=0,haptic_requests=0; bool running=false;
    XrSessionState session_state=XR_SESSION_STATE_UNKNOWN;
    if(capture_enabled) setenv("POCKETXR_CODEC_OUTPUT_DIR",directory.c_str(),1);
    else unsetenv("POCKETXR_CODEC_OUTPUT_DIR");
    setenv("POCKETXR_SCENE_INFO_DIR",directory.c_str(),1);
    if(offline) setenv("POCKETXR_OFFLINE_TEST","1",1); else unsetenv("POCKETXR_OFFLINE_TEST");
    try {
        std::filesystem::create_directories(directory);
        JavaVM *vm=nullptr; env->GetJavaVM(&vm);
        PFN_xrInitializeLoaderKHR init=nullptr;
        check(xrGetInstanceProcAddr(XR_NULL_HANDLE,"xrInitializeLoaderKHR",reinterpret_cast<PFN_xrVoidFunction*>(&init)),"get xrInitializeLoaderKHR");
        XrLoaderInitInfoAndroidKHR loader{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR}; loader.applicationVM=vm; loader.applicationContext=activity;
        check(init(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader)),"xrInitializeLoaderKHR");
        const char *extensions[]={XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME};
        XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR}; android.applicationVM=vm; android.applicationActivity=activity;
        XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO}; create.next=&android;
        std::snprintf(create.applicationInfo.applicationName,sizeof(create.applicationInfo.applicationName),"PocketXR Scene");
        create.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0); create.enabledExtensionCount=3; create.enabledExtensionNames=extensions;
        check(xrCreateInstance(&create,&r.instance),"xrCreateInstance"); stage="system";
        XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES}; check(xrGetInstanceProperties(r.instance,&properties),"xrGetInstanceProperties");
        XrSystemGetInfo get_system{XR_TYPE_SYSTEM_GET_INFO}; get_system.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId system=XR_NULL_SYSTEM_ID;
        auto connection_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(connection_seconds);
        for(;;) {
            XrResult result=xrGetSystem(r.instance,&get_system,&system);
            if(!offline && !scene_stop && result==XR_ERROR_FORM_FACTOR_UNAVAILABLE && std::chrono::steady_clock::now()<connection_deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50)); continue;
            }
            check(result,"xrGetSystem"); break;
        }
        PFN_xrGetOpenGLESGraphicsRequirementsKHR requirements=nullptr; PFN_xrConvertTimeToTimespecTimeKHR convert=nullptr;
        check(xrGetInstanceProcAddr(r.instance,"xrGetOpenGLESGraphicsRequirementsKHR",reinterpret_cast<PFN_xrVoidFunction*>(&requirements)),"get GLES requirements");
        check(xrGetInstanceProcAddr(r.instance,"xrConvertTimeToTimespecTimeKHR",reinterpret_cast<PFN_xrVoidFunction*>(&convert)),"get time conversion");
        XrGraphicsRequirementsOpenGLESKHR graphics{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR}; check(requirements(r.instance,system,&graphics),"GLES requirements");
        XrViewConfigurationView config[2]{{XR_TYPE_VIEW_CONFIGURATION_VIEW},{XR_TYPE_VIEW_CONFIGURATION_VIEW}};
        uint32_t config_count=0;
        check(xrEnumerateViewConfigurationViews(r.instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,2,&config_count,config),
              "xrEnumerateViewConfigurationViews");
        if(config_count!=2) throw std::runtime_error("Expected two stereo views");
        const int width=config[0].recommendedImageRectWidth, height=config[0].recommendedImageRectHeight;
        r.graphics(width,height,array); stage="session";
        XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR}; binding.display=r.display; binding.config=r.config; binding.context=r.context;
        XrSessionCreateInfo session{XR_TYPE_SESSION_CREATE_INFO}; session.next=&binding; session.systemId=system;
        check(xrCreateSession(r.instance,&session,&r.session),"xrCreateSession");
        XrReferenceSpaceCreateInfo reference{XR_TYPE_REFERENCE_SPACE_CREATE_INFO}; reference.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_STAGE; reference.poseInReferenceSpace.orientation.w=1;
        check(xrCreateReferenceSpace(r.session,&reference,&r.space),"xrCreateReferenceSpace");
        setup_controls(r);
        std::array<std::vector<XrSwapchainImageOpenGLESKHR>,2> images;
        int count=array?1:2;
        for(int eye=0;eye<count;++eye) {
            XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO}; sc.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            sc.format=GL_RGBA8; sc.sampleCount=1; sc.width=width; sc.height=height; sc.faceCount=1; sc.arraySize=array?2:1; sc.mipCount=1;
            check(xrCreateSwapchain(r.session,&sc,&r.swapchains[eye]),"xrCreateSwapchain");
            uint32_t size=0; check(xrEnumerateSwapchainImages(r.swapchains[eye],0,&size,nullptr),"swapchain image count");
            images[eye].resize(size,{XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            check(xrEnumerateSwapchainImages(r.swapchains[eye],size,&size,reinterpret_cast<XrSwapchainImageBaseHeader*>(images[eye].data())),"swapchain images");
        }
        auto poll_events=[&] {
            for(;;) {
                XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER}; XrResult result=xrPollEvent(r.instance,&event);
                if(result==XR_EVENT_UNAVAILABLE) return;
                check(result,"xrPollEvent");
                if(event.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) throw std::runtime_error("Runtime instance lost");
                if(event.type!=XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
                session_state=reinterpret_cast<XrEventDataSessionStateChanged*>(&event)->state;
                __android_log_print(ANDROID_LOG_INFO,"PocketXRScene","Session state: %d",session_state);
                if(session_state==XR_SESSION_STATE_READY && !running) {
                    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO}; begin.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    check(xrBeginSession(r.session,&begin),"xrBeginSession"); running=true;
                } else if(session_state==XR_SESSION_STATE_STOPPING && running) {
                    check(xrEndSession(r.session),"xrEndSession"); running=false;
                } else if(session_state==XR_SESSION_STATE_LOSS_PENDING) throw std::runtime_error("Runtime session lost");
            }
        };
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(!running && !scene_stop && std::chrono::steady_clock::now()<deadline) {
            poll_events();
            if(!running) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if(!running) throw std::runtime_error("Session did not become READY"); stage="frame loop";
        const bool slow_source = capture_enabled && !offline && std::getenv("POCKETXR_SCENE_10FPS");
        std::ofstream journal;
        if(capture_enabled) journal.open(directory+"/application-frames.jsonl");
        auto started=std::chrono::steady_clock::now(); auto finish=started+std::chrono::seconds(seconds);
        while(!scene_stop && std::chrono::steady_clock::now()<finish) {
            poll_events();
            if(!running) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
            XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO}; XrFrameState frame{XR_TYPE_FRAME_STATE}; check(xrWaitFrame(r.session,&wait,&frame),"xrWaitFrame");
            XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO}; check(xrBeginFrame(r.session,&begin),"xrBeginFrame");
            auto controls=read_controls(r,frame.predictedDisplayTime);
            for(int hand=0;hand<2;++hand) controller_frames[hand]+=controls.pose_valid[hand];
            input_changes+=controls.changes; haptic_requests+=controls.haptics;
            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO}; locate.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; locate.displayTime=frame.predictedDisplayTime; locate.space=r.space;
            XrViewState state{XR_TYPE_VIEW_STATE}; std::array<XrView,2> views{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}}; uint32_t view_count=0;
            check(xrLocateViews(r.session,&locate,&state,2,&view_count,views.data()),"xrLocateViews");
            if(view_count!=2) throw std::runtime_error("Expected two views");
            if((state.viewStateFlags&(XR_VIEW_STATE_ORIENTATION_VALID_BIT|XR_VIEW_STATE_POSITION_VALID_BIT))==(XR_VIEW_STATE_ORIENTATION_VALID_BIT|XR_VIEW_STATE_POSITION_VALID_BIT)) ++valid_poses;
            std::array<XrCompositionLayerProjectionView,2> projections{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
            uint32_t indices[2]{};
            if(frame.shouldRender) {
                for(int eye=0;eye<count;++eye) {
                    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO}; check(xrAcquireSwapchainImage(r.swapchains[eye],&acquire,&indices[eye]),"xrAcquireSwapchainImage");
                    XrSwapchainImageWaitInfo image_wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; image_wait.timeout=XR_INFINITE_DURATION;
                    check(xrWaitSwapchainImage(r.swapchains[eye],&image_wait),"xrWaitSwapchainImage");
                }
                for(int eye=0;eye<2;++eye) {
                    int chain=array?0:eye; GLuint texture=images[chain][indices[chain]].image;
                    if(r.focus_chart) draw_chart(r,texture,eye);
                    else {
                        glBindFramebuffer(GL_FRAMEBUFFER,r.fbo);
                        if(array) glFramebufferTextureLayer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,texture,0,eye);
                        else glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
                        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,r.depth);
                        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("Swapchain framebuffer incomplete");
                        draw(r,views[eye],static_cast<int>(frames),eye,width,height,controls);
                    }
                    capture(r,static_cast<int>(frames),eye);
                    auto &p=projections[eye]; p.pose=views[eye].pose; p.fov=views[eye].fov; p.subImage.swapchain=r.swapchains[chain];
                    p.subImage.imageArrayIndex=array?eye:0; p.subImage.imageRect={{0,0},{width,height}};
                }
                glBindFramebuffer(GL_FRAMEBUFFER,0); glFlush();
                for(int eye=0;eye<count;++eye) { XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; check(xrReleaseSwapchainImage(r.swapchains[eye],&release),"xrReleaseSwapchainImage"); }
                ++rendered;
            }
            XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION}; layer.space=r.space; layer.viewCount=2; layer.views=projections.data();
            const XrCompositionLayerBaseHeader *layers[]={reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO}; end.displayTime=frame.predictedDisplayTime; end.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end.layerCount=frame.shouldRender?1:0; end.layers=layers; check(xrEndFrame(r.session,&end),"xrEndFrame");
            hold_sample(r,frames);
            timespec time{}; check(convert(r.instance,frame.predictedDisplayTime,&time),"convert display time");
            if(capture_enabled) {
                journal<<"{\"frame\":"<<frames<<",\"display_time_ns\":"<<static_cast<int64_t>(time.tv_sec)*1000000000+time.tv_nsec
                       <<",\"should_render\":"<<(frame.shouldRender?"true":"false")<<",\"view_state_flags\":"<<state.viewStateFlags
                       <<",\"session_state\":"<<session_state<<",\"left_eye_pose\":["<<views[0].pose.position.x<<','<<views[0].pose.position.y<<','<<views[0].pose.position.z
                       <<','<<views[0].pose.orientation.x<<','<<views[0].pose.orientation.y<<','<<views[0].pose.orientation.z<<','<<views[0].pose.orientation.w<<']';
                write_controls(journal,controls); journal<<"}\n";
                if(!journal) throw std::runtime_error("Application journal write failed");
            }
            ++frames;
            // Pace only the synthetic game. The phone compositor and headset keep
            // their own clocks, including when the same image is reprojected.
            if (slow_source)
                std::this_thread::sleep_until(started + std::chrono::milliseconds(100 * frames));
        }
        if (scene_stop) throw std::runtime_error("Scene test was cancelled");
        if (rendered == 0 || valid_poses == 0) throw std::runtime_error("Scene produced no rendered frames or valid poses");
        auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        stage="source readback"; write_captures(r,directory);
        stage="shutdown"; if(running) check(xrRequestExitSession(r.session),"xrRequestExitSession");
        deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(running && std::chrono::steady_clock::now()<deadline) {
            poll_events();
            if(running) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if(running) throw std::runtime_error("Session did not become STOPPING");
        std::string runtime=properties.runtimeName; r.destroy_xr();
        return "{\"success\":true,\"api\":\"openxr\",\"mode\":"+quote(offline?"offline_test":"remote")+",\"runtime\":"+quote(runtime)+",\"array_swapchain\":"+(array?"true":"false")+
            ",\"render_width\":"+std::to_string(width)+",\"render_height\":"+std::to_string(height)+
            ",\"frames\":"+std::to_string(frames)+",\"rendered\":"+std::to_string(rendered)+",\"valid_pose_frames\":"+std::to_string(valid_poses)
            +",\"requested_seconds\":"+std::to_string(seconds)+",\"elapsed_seconds\":"+std::to_string(elapsed)
            +",\"valid_controller_frames\":["+std::to_string(controller_frames[0])+","+std::to_string(controller_frames[1])+"]"
            +",\"input_changes\":"+std::to_string(input_changes)+",\"haptic_requests\":"+std::to_string(haptic_requests)
            +",\"session_stopped\":true,\"runtime_destroyed\":true}\n";
    } catch(const std::exception &error) {
        __android_log_print(ANDROID_LOG_ERROR,"PocketXRScene","%s: %s",stage.c_str(),error.what());
        return "{\"success\":false,\"stage\":"+quote(stage)+",\"error\":"+quote(error.what())+",\"frames\":"+std::to_string(frames)
            +",\"rendered\":"+std::to_string(rendered)+",\"valid_pose_frames\":"+std::to_string(valid_poses)+"}\n";
    }
}
namespace vr = venture::hle::vrapi::abi;
struct VrapiApi {
    int32_t (*Initialize)(const vr::Init *){};
    void (*Shutdown)(){};
    const char *(*GetVersionString)(){};
    int32_t (*GetSystemPropertyInt)(const vr::Java *,int32_t){};
    vr::Mobile *(*EnterVrMode)(const vr::Mode *){};
    void (*LeaveVrMode)(vr::Mobile *){};
    vr::TextureSwapChain *(*CreateTextureSwapChain3)(int32_t,int64_t,int32_t,int32_t,int32_t,int32_t){};
    int32_t (*GetTextureSwapChainLength)(vr::TextureSwapChain *){};
    uint32_t (*GetTextureSwapChainHandle)(vr::TextureSwapChain *,int32_t){};
    void (*DestroyTextureSwapChain)(vr::TextureSwapChain *){};
    int32_t (*WaitFrame)(vr::Mobile *,uint64_t){};
    int32_t (*BeginFrame)(vr::Mobile *,uint64_t){};
    double (*GetPredictedDisplayTime)(vr::Mobile *,int64_t){};
    vr::Tracking (*GetPredictedTracking2)(vr::Mobile *,double){};
    int32_t (*SubmitFrame2)(vr::Mobile *,const vr::Submit *){};
    int32_t (*SetTrackingSpace)(vr::Mobile *,int32_t){};
    int32_t (*EnumerateInputDevices)(vr::Mobile *,uint32_t,vr::InputHeader *){};
    int32_t (*GetInputDeviceCapabilities)(vr::Mobile *,vr::InputHeader *){};
    int32_t (*GetCurrentInputState)(vr::Mobile *,uint32_t,vr::InputStateHeader *){};
    int32_t (*GetInputTrackingState)(vr::Mobile *,uint32_t,double,vr::TrackingHead *){};
    int32_t (*SetHapticVibrationSimple)(vr::Mobile *,uint32_t,float){};
    VrapiApi() {
        // Keep the adapter loaded for the process lifetime, just as a game's
        // DT_NEEDED dependency does. Shutdown still destroys its runtime.
        static void *library=dlopen("libvrapi.so",RTLD_NOW|RTLD_LOCAL);
        if(!library) { const char *error=dlerror(); throw std::runtime_error(error?error:"Cannot load libvrapi.so"); }
#define LOAD_VRAPI(name) name=reinterpret_cast<decltype(name)>(dlsym(library,"vrapi_" #name)); \
        if(!name) throw std::runtime_error("Missing VrApi export: " #name)
        LOAD_VRAPI(Initialize); LOAD_VRAPI(Shutdown); LOAD_VRAPI(GetVersionString);
        LOAD_VRAPI(GetSystemPropertyInt);
        LOAD_VRAPI(EnterVrMode); LOAD_VRAPI(LeaveVrMode); LOAD_VRAPI(CreateTextureSwapChain3);
        LOAD_VRAPI(GetTextureSwapChainLength); LOAD_VRAPI(GetTextureSwapChainHandle); LOAD_VRAPI(DestroyTextureSwapChain);
        LOAD_VRAPI(WaitFrame); LOAD_VRAPI(BeginFrame); LOAD_VRAPI(GetPredictedDisplayTime);
        LOAD_VRAPI(GetPredictedTracking2); LOAD_VRAPI(SubmitFrame2); LOAD_VRAPI(SetTrackingSpace);
        LOAD_VRAPI(EnumerateInputDevices); LOAD_VRAPI(GetInputDeviceCapabilities); LOAD_VRAPI(GetCurrentInputState);
        LOAD_VRAPI(GetInputTrackingState); LOAD_VRAPI(SetHapticVibrationSimple);
#undef LOAD_VRAPI
    }
};
void vrapi_check(int32_t result,const char *call) {
    if(result<0) throw std::runtime_error(std::string(call)+": "+std::to_string(result));
}
struct VrapiSession {
    VrapiApi &api; JNIEnv *env; jobject owner{};
    vr::Mobile *mobile{}; vr::TextureSwapChain *chains[2]{}; bool initialized=false;
    VrapiSession(VrapiApi &a,JNIEnv *e,jobject activity):api(a),env(e),owner(env->NewGlobalRef(activity)) {
        if(!owner) throw std::runtime_error("Cannot retain VrApi activity");
    }
    void close() {
        for(auto &chain:chains) if(chain) { api.DestroyTextureSwapChain(chain); chain=nullptr; }
        if(mobile) { api.LeaveVrMode(mobile); mobile=nullptr; }
        if(initialized) { api.Shutdown(); initialized=false; }
    }
    ~VrapiSession() { close(); if(owner) env->DeleteGlobalRef(owner); }
};
Matrix vrapi_matrix(const vr::Matrix &matrix) {
    Matrix result{}; for(int row=0;row<4;++row) for(int col=0;col<4;++col) result[4*col+row]=matrix.m[row][col]; return result;
}
Controls read_vrapi_controls(VrapiSession &session,double time,Controls &previous) {
    Controls result; auto &api=session.api;
    for(uint32_t index=0;index<4;++index) {
        vr::InputHeader device{};
        if(api.EnumerateInputDevices(session.mobile,index,&device)<0) break;
        if(device.type!=4) continue;
        vr::RemoteCapabilities caps{}; caps.header=device;
        if(api.GetInputDeviceCapabilities(session.mobile,&caps.header)<0) continue;
        const int hand=(caps.capabilities&4)?0:1;
        vr::RemoteState input{}; input.header.type=4;
        if(api.GetCurrentInputState(session.mobile,device.id,&input.header)<0) continue;
        vr::TrackingHead tracking{};
        if(api.GetInputTrackingState(session.mobile,device.id,time,&tracking)==0) {
            result.pose_valid[hand]=(tracking.status&3)==3;
            auto &p=tracking.head.pose;
            result.aim[hand]={{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},{p.position.x,p.position.y,p.position.z}};
        }
        result.trigger[hand]=input.trigger; result.stick[hand]={input.joystick.x,input.joystick.y};
        result.select[hand]=(input.buttons&(hand?1u:0x100u))!=0;
        result.changes+=(result.trigger[hand]!=previous.trigger[hand])+(result.select[hand]!=previous.select[hand])
            +(result.stick[hand].x!=previous.stick[hand].x || result.stick[hand].y!=previous.stick[hand].y);
        if((result.select[hand] && !previous.select[hand]) || (result.trigger[hand]>0.75f && previous.trigger[hand]<=0.75f)) {
            vrapi_check(api.SetHapticVibrationSimple(session.mobile,device.id,0.4f),"vrapi_SetHapticVibrationSimple");
            ++result.haptics;
        } else if(previous.select[hand] || previous.trigger[hand]>0.75f)
            vrapi_check(api.SetHapticVibrationSimple(session.mobile,device.id,0.f),"vrapi_StopHapticVibration");
    }
    previous=result; return result;
}
std::string run_vrapi(JNIEnv *env,jobject activity,const std::string &directory,int seconds,bool offline,int connection_seconds) {
    Resources graphics; std::string stage="VrApi library";
    if(seconds>6) { graphics.capture_period=std::max(48,((seconds*72/16+47)/48)*48); graphics.capture_last=seconds*72-1; }
    uint64_t frames=0,valid_poses=0,controller_frames[2]{},input_changes=0,haptic_requests=0;
    if(capture_enabled) setenv("POCKETXR_CODEC_OUTPUT_DIR",directory.c_str(),1);
    else unsetenv("POCKETXR_CODEC_OUTPUT_DIR");
    setenv("POCKETXR_SCENE_INFO_DIR",directory.c_str(),1);
    setenv("POCKETXR_CONNECT_TIMEOUT_SECONDS",std::to_string(connection_seconds).c_str(),1);
    if(offline) setenv("POCKETXR_OFFLINE_TEST","1",1); else unsetenv("POCKETXR_OFFLINE_TEST");
    try {
        std::filesystem::create_directories(directory);
        VrapiApi api; VrapiSession session(api,env,activity); stage="vrapi_Initialize";
        JavaVM *vm=nullptr; env->GetJavaVM(&vm);
        vr::Java java{reinterpret_cast<uintptr_t>(vm),reinterpret_cast<uintptr_t>(env),reinterpret_cast<uintptr_t>(session.owner)};
        // The declarations are the Mobile SDK 1.42 ABI, with two Touch
        // controllers. SDK 1.1 selects the older single-controller contract.
        vr::Init initialize{1,1,1,42,0,0x10300,java}; session.initialized=true;
        vrapi_check(api.Initialize(&initialize),"vrapi_Initialize");
        // Mobile SDK 1.42 VRAPI_SYS_PROP_SUGGESTED_EYE_TEXTURE_WIDTH / HEIGHT.
        const int width=api.GetSystemPropertyInt(&java,5), height=api.GetSystemPropertyInt(&java,6);
        graphics.graphics(width,height); stage="vrapi_EnterVrMode";
        vr::Mode mode{2,0x80000000u,java,reinterpret_cast<uintptr_t>(graphics.display),0,reinterpret_cast<uintptr_t>(graphics.context)};
        session.mobile=api.EnterVrMode(&mode);
        if(!session.mobile) throw std::runtime_error("vrapi_EnterVrMode returned no session");
        vrapi_check(api.SetTrackingSpace(session.mobile,3),"vrapi_SetTrackingSpace");
        int lengths[2]{};
        for(int eye=0;eye<2;++eye) {
            session.chains[eye]=api.CreateTextureSwapChain3(0,GL_RGBA8,width,height,1,3);
            if(!session.chains[eye]) throw std::runtime_error("vrapi_CreateTextureSwapChain3 failed");
            lengths[eye]=api.GetTextureSwapChainLength(session.chains[eye]);
            if(lengths[eye]<=0) throw std::runtime_error("Invalid VrApi swapchain length");
        }
        Controls previous; std::ofstream journal;
        if(capture_enabled) journal.open(directory+"/application-frames.jsonl");
        stage="VrApi frame loop"; auto started=std::chrono::steady_clock::now();
        auto finish=started+std::chrono::seconds(seconds);
        while(!scene_stop && std::chrono::steady_clock::now()<finish) {
            uint64_t index=frames+1;
            vrapi_check(api.WaitFrame(session.mobile,index),"vrapi_WaitFrame");
            vrapi_check(api.BeginFrame(session.mobile,index),"vrapi_BeginFrame");
            double time=api.GetPredictedDisplayTime(session.mobile,static_cast<int64_t>(index));
            if(!std::isfinite(time) || time<=0) throw std::runtime_error("Invalid VrApi predicted time");
            auto tracking=api.GetPredictedTracking2(session.mobile,time); valid_poses+=(tracking.status&3)==3;
            auto controls=read_vrapi_controls(session,time,previous);
            for(int hand=0;hand<2;++hand) controller_frames[hand]+=controls.pose_valid[hand];
            input_changes+=controls.changes; haptic_requests+=controls.haptics;
            vr::Projection layer{}; layer.header.type=1; layer.header.color_scale={1,1,1,1}; layer.header.src_blend=1;
            layer.head=tracking.head;
            for(int eye=0;eye<2;++eye) {
                auto &texture=layer.textures[eye]; texture.chain=session.chains[eye];
                texture.index=static_cast<int32_t>(frames%static_cast<uint64_t>(lengths[eye])); texture.rect={0,0,1,1};
                const auto &p=tracking.eye[eye].projection.m; auto &m=texture.tan_angles.m;
                m[0][0]=0.5f*p[0][0]; m[1][1]=0.5f*p[1][1]; m[0][2]=0.5f*p[0][2]-0.5f; m[1][2]=0.5f*p[1][2]-0.5f; m[2][2]=-1;
                GLuint name=api.GetTextureSwapChainHandle(session.chains[eye],texture.index);
                if(!name) throw std::runtime_error("Invalid VrApi texture handle");
                if(graphics.focus_chart) draw_chart(graphics,name,eye);
                else {
                    glBindFramebuffer(GL_FRAMEBUFFER,graphics.fbo);
                    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,name,0);
                    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,graphics.depth);
                    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("VrApi framebuffer incomplete");
                    draw_view(graphics,multiply(vrapi_matrix(tracking.eye[eye].projection),vrapi_matrix(tracking.eye[eye].view)),
                        static_cast<int>(frames),eye,width,height,controls);
                }
                capture(graphics,static_cast<int>(frames),eye);
            }
            glBindFramebuffer(GL_FRAMEBUFFER,0); glFlush();
            const vr::LayerHeader *header=&layer.header; vr::Submit submit{0,1,index,time,0,1,&header};
            vrapi_check(api.SubmitFrame2(session.mobile,&submit),"vrapi_SubmitFrame2");
            hold_sample(graphics,frames);
            const auto &p=tracking.head.pose;
            // VrApi exposes seconds as a double. Round back to nanoseconds to
            // recover the runtime prediction instead of truncating it by 1 ns.
            if(capture_enabled) {
                journal<<"{\"frame\":"<<frames<<",\"vrapi_frame\":"<<index<<",\"display_time_ns\":"<<std::llround(time*1e9)
                    <<",\"should_render\":true,\"tracking_status\":"<<tracking.status<<",\"head_pose\":["<<p.position.x<<','<<p.position.y<<','<<p.position.z
                    <<','<<p.orientation.x<<','<<p.orientation.y<<','<<p.orientation.z<<','<<p.orientation.w<<']';
                write_controls(journal,controls); journal<<"}\n";
                if(!journal) throw std::runtime_error("VrApi application journal write failed");
            }
            ++frames;
        }
        if(scene_stop) throw std::runtime_error("VrApi scene test was cancelled");
        if(!frames || !valid_poses) throw std::runtime_error("VrApi scene has no rendered frames or valid poses");
        auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        stage="VrApi source readback"; write_captures(graphics,directory);
        stage="vrapi_Shutdown"; session.close();
        return "{\"success\":true,\"api\":\"vrapi\",\"mode\":"+quote(offline?"offline_test":"remote")+",\"adapter\":"+quote(api.GetVersionString())+
            ",\"render_width\":"+std::to_string(width)+",\"render_height\":"+std::to_string(height)+
            ",\"array_swapchain\":false,\"frames\":"+std::to_string(frames)+",\"rendered\":"+std::to_string(frames)
            +",\"valid_pose_frames\":"+std::to_string(valid_poses)+",\"requested_seconds\":"+std::to_string(seconds)
            +",\"elapsed_seconds\":"+std::to_string(elapsed)+",\"valid_controller_frames\":["+std::to_string(controller_frames[0])+","+std::to_string(controller_frames[1])+"]"
            +",\"input_changes\":"+std::to_string(input_changes)+",\"haptic_requests\":"+std::to_string(haptic_requests)
            +",\"session_stopped\":true,\"runtime_destroyed\":true}\n";
    } catch(const std::exception &error) {
        __android_log_print(ANDROID_LOG_ERROR,"PocketXRScene","%s: %s",stage.c_str(),error.what());
        return "{\"success\":false,\"api\":\"vrapi\",\"stage\":"+quote(stage)+",\"error\":"+quote(error.what())
            +",\"frames\":"+std::to_string(frames)+",\"rendered\":"+std::to_string(frames)+",\"valid_pose_frames\":"+std::to_string(valid_poses)+"}\n";
    }
}
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_scene_SceneActivity_nativeRun(
        JNIEnv *env,jclass,jobject activity,jstring path,jint seconds,jboolean offline,jboolean array,jint connection_seconds,jboolean vrapi,jboolean diagnostics,jboolean tags) {
    capture_enabled=diagnostics;
    frame_ids=diagnostics && tags;
    const char *chars=env->GetStringUTFChars(path,nullptr); if(!chars) return nullptr;
    std::string directory=chars; env->ReleaseStringUTFChars(path,chars);
    auto result=vrapi?run_vrapi(env,activity,directory,seconds,offline,connection_seconds)
        :run(env,activity,directory,seconds,offline,array,connection_seconds);
    unsetenv("POCKETXR_SCENE_INFO_DIR");
    unsetenv("POCKETXR_CODEC_OUTPUT_DIR");
    return env->NewStringUTF(result.c_str());
}
extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_scene_SceneActivity_nativePrepare(JNIEnv*,jclass) { scene_stop=false; }
extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_scene_SceneActivity_nativeStop(JNIEnv*,jclass) { scene_stop=true; }
