// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in phone diagnostics. Timestamp queries do not nest the game's own
// elapsed-time queries; results are read only after they become available.
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <unistd.h>
#include <time.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>

namespace {
std::int64_t clock_ns(clockid_t kind) {
    timespec value{};
    return clock_gettime(kind,&value)==0?static_cast<std::int64_t>(value.tv_sec)*1'000'000'000+value.tv_nsec:0;
}
struct Query { std::uint64_t frame; GLuint names[2]; };
struct Profile {
    EGLContext context=EGL_NO_CONTEXT;
    std::uint64_t frame=0;
    std::int64_t begin_wall=0,begin_cpu=0;
    bool active=false;
    GLuint names[2]{};
    std::deque<Query> pending;
};
std::mutex mutex;
std::map<int,Profile> profiles;
std::ofstream journal;
std::string selected_directory;
struct Functions {
    PFNGLQUERYCOUNTEREXTPROC counter=nullptr;
    PFNGLGETQUERYOBJECTUI64VEXTPROC result=nullptr;
    PFNGLGETQUERYOBJECTUIVEXTPROC available=nullptr;
};
Functions functions;
bool select() {
    const char *directory=std::getenv("POCKETXR_FRAME_TIMING_DIR");
    if (!directory || !*directory) return false;
    if (selected_directory!=directory) {
        journal.close(); profiles.clear(); selected_directory=directory;
        std::filesystem::create_directories(selected_directory);
        journal.open(selected_directory+"/vrapi-frame-timing.jsonl",std::ios::app);
        __android_log_print(ANDROID_LOG_INFO,"PocketXRProfile","Render-thread frame timing capture enabled");
    }
    return bool(journal);
}
bool gpu_available() {
    if (eglGetCurrentContext()==EGL_NO_CONTEXT) return false;
    auto *extensions=reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (!extensions || !std::strstr(extensions,"GL_EXT_disjoint_timer_query")) return false;
    if (!functions.counter) {
        functions.counter=reinterpret_cast<PFNGLQUERYCOUNTEREXTPROC>(eglGetProcAddress("glQueryCounterEXT"));
        functions.result=reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
        functions.available=reinterpret_cast<PFNGLGETQUERYOBJECTUIVEXTPROC>(eglGetProcAddress("glGetQueryObjectuivEXT"));
    }
    return functions.counter && functions.result && functions.available;
}
void drain(Profile &profile,int tid) {
    if (profile.context!=eglGetCurrentContext() || !functions.available) return;
    while (!profile.pending.empty()) {
        auto &query=profile.pending.front();
        GLuint ready=0; functions.available(query.names[1],GL_QUERY_RESULT_AVAILABLE_EXT,&ready);
        if (!ready) break;
        GLuint64EXT begin=0,end=0;
        functions.result(query.names[0],GL_QUERY_RESULT_EXT,&begin);
        functions.result(query.names[1],GL_QUERY_RESULT_EXT,&end);
        GLint disjoint=0; glGetIntegerv(GL_GPU_DISJOINT_EXT,&disjoint);
        journal<<"{\"kind\":\"gpu_interval\",\"frame\":"<<query.frame<<",\"thread\":"<<tid<<",\"gpu_interval_ns\":";
        if (!disjoint && end>=begin) journal<<end-begin; else journal<<"null";
        journal<<",\"disjoint\":"<<(disjoint?"true":"false")<<"}\n";
        glDeleteQueries(2,query.names); profile.pending.pop_front();
    }
}
}
extern "C" void pocketxr_profile_frame_begin(std::uint64_t frame) noexcept {
    if (!std::getenv("POCKETXR_FRAME_TIMING_DIR")) return;
    try {
        std::lock_guard lock(mutex);
        if (!select()) return;
        int tid=gettid(); auto &profile=profiles[tid];
        auto context=eglGetCurrentContext();
        if (profile.context!=context) { profile.pending.clear(); profile.names[0]=profile.names[1]=0; profile.context=context; }
        if (profile.names[0] && context!=EGL_NO_CONTEXT) glDeleteQueries(2,profile.names);
        profile.names[0]=profile.names[1]=0;
        drain(profile,tid);
        profile.frame=frame; profile.active=true;
        profile.begin_wall=clock_ns(CLOCK_MONOTONIC); profile.begin_cpu=clock_ns(CLOCK_THREAD_CPUTIME_ID);
        if (profile.pending.size()<16 && gpu_available()) {
            glGenQueries(2,profile.names);
            if (profile.names[0] && profile.names[1]) functions.counter(profile.names[0],GL_TIMESTAMP_EXT);
        }
    } catch (...) {}
}
extern "C" void pocketxr_profile_frame_end(std::uint64_t frame) noexcept {
    if (!std::getenv("POCKETXR_FRAME_TIMING_DIR")) return;
    try {
        auto wall=clock_ns(CLOCK_MONOTONIC),cpu=clock_ns(CLOCK_THREAD_CPUTIME_ID);
        std::lock_guard lock(mutex);
        if (!select()) return;
        int tid=gettid(); auto found=profiles.find(tid);
        if (found==profiles.end() || !found->second.active || found->second.frame!=frame) return;
        auto &profile=found->second; profile.active=false;
        journal<<"{\"kind\":\"render_thread\",\"frame\":"<<frame<<",\"thread\":"<<tid
            <<",\"end_monotonic_ns\":"<<wall<<",\"frame_wall_ns\":"<<wall-profile.begin_wall
            <<",\"render_thread_cpu_ns\":"<<cpu-profile.begin_cpu<<"}\n";
        if (profile.names[0] && profile.names[1] && profile.context==eglGetCurrentContext()) {
            functions.counter(profile.names[1],GL_TIMESTAMP_EXT);
            profile.pending.push_back(Query{frame,{profile.names[0],profile.names[1]}});
        }
        profile.names[0]=profile.names[1]=0; drain(profile,tid);
    } catch (...) {}
}
extern "C" void pocketxr_profile_shutdown() noexcept {
    try {
        std::lock_guard lock(mutex);
        auto context=eglGetCurrentContext();
        for (auto &[tid,profile]:profiles) if (profile.context==context && context!=EGL_NO_CONTEXT) {
            drain(profile,tid);
            if (profile.names[0]) glDeleteQueries(2,profile.names);
            for (auto &query:profile.pending) glDeleteQueries(2,query.names);
        }
        profiles.clear(); journal.close(); selected_directory.clear();
    } catch (...) {}
}
