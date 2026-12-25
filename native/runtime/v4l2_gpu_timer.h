// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "v4l2_encoder.h"
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>

namespace pocketxr {
// The encoder owns a private GL context. Reuse six queries in that context,
// reading them only after BOTH existing waits and both DMA-BUF submissions.
class V4L2GpuTimer {
    std::ofstream journal;
    PFNGLQUERYCOUNTEREXTPROC counter=nullptr;
    PFNGLGETQUERYOBJECTUI64VEXTPROC result=nullptr;
    std::array<GLuint,6> names{};
    GLint64 issue=0;
    bool compare=false;
    const char *disabled="unsupported";

    bool error() {
        if(glGetError()==GL_NO_ERROR) return false;
        disabled="error";
        return true;
    }
public:
    void open(const std::string &directory,std::string_view mode) {
        if(mode!="1" && mode!="compare") return;
        compare=mode=="compare";
        journal.open(directory+"/v4l2-gpu.jsonl");
        if(!journal) return;
        GLint count=0;
        glGetIntegerv(GL_NUM_EXTENSIONS,&count);
        bool supported=false;
        for(GLint i=0;i<count;++i) {
            auto ext=reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS,i));
            if(ext && std::string_view(ext)=="GL_EXT_disjoint_timer_query") { supported=true; break; }
        }
        if(error() || !supported) return;
        counter=reinterpret_cast<PFNGLQUERYCOUNTEREXTPROC>(eglGetProcAddress("glQueryCounterEXT"));
        result=reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
        auto query=reinterpret_cast<PFNGLGETQUERYIVEXTPROC>(eglGetProcAddress("glGetQueryivEXT"));
        if(!counter || !result || !query) return;
        GLint bits=0;
        query(GL_TIMESTAMP_EXT,GL_QUERY_COUNTER_BITS_EXT,&bits);
        if(error() || bits<32) return;
        glGenQueries(names.size(),names.data());
        if(!error()) disabled=nullptr;
    }
    bool enabled(bool alternate) const {
        return !disabled && (!compare || alternate);
    }
    void mark(unsigned index) {
        if(disabled) return;
        // Preserve the encoder's error handling for preceding drawing commands.
        if(glGetError()!=GL_NO_ERROR) throw EncoderDisconnected("GPU NV12 conversion failed");
        if(!index) {
            GLint previous=0;
            glGetIntegerv(GL_GPU_DISJOINT_EXT,&previous);
            glGetInteger64v(GL_TIMESTAMP_EXT,&issue);
        }
        // On Adreno a timestamp inside an open batch can be recorded before
        // its draws or dispatches. Submit each measured pass before marking
        // its end. Never wait here or replace the encoder's real fences.
        if(index%3) glFlush();
        counter(names[index],GL_TIMESTAMP_EXT);
        error();
    }
    void record(int frame,bool alternate) {
        if(!journal.is_open()) return;
        const char *state=compare && !alternate ? "off" : disabled;
        std::array<GLuint64EXT,6> times{};
        if(!state) {
            for(size_t i=0;i<names.size();++i) {
                GLuint ready=0;
                glGetQueryObjectuiv(names[i],GL_QUERY_RESULT_AVAILABLE,&ready);
                if(!ready) { state="unavailable"; break; }
                result(names[i],GL_QUERY_RESULT_EXT,&times[i]);
            }
            GLint disjoint=0;
            glGetIntegerv(GL_GPU_DISJOINT_EXT,&disjoint);
            if(error()) state=disabled;
            else if(disjoint) state="disjoint";
            else if(!state && (issue<=0 || times.front()<GLuint64EXT(issue) ||
                    !std::is_sorted(times.begin(),times.end()) || times.back()==times.front())) state="invalid";
        }
        journal<<"{\"frame\":"<<frame<<",\"state\":\""<<(state ? state : "ok")<<'"';
        // Only differences within the GPU clock domain are meaningful.
        if(!state) {
            journal<<",\"offsets_ns\":[";
            for(size_t i=0;i<times.size();++i) journal<<(i ? "," : "")<<times[i]-GLuint64EXT(issue);
            journal<<']';
        }
        journal<<"}\n";
    }
};
} // namespace pocketxr
