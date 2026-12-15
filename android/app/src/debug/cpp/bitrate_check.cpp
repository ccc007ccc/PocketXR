#include "codec_probe.h"
#include <GLES3/gl3.h>
#include <jni.h>
#include <chrono>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {
void expect(bool ok,const char *reason) {
    if(!ok) throw std::runtime_error(reason);
}
GLuint shader(GLenum type,const char *source) {
    auto id=glCreateShader(type);
    glShaderSource(id,1,&source,nullptr);
    glCompileShader(id);
    GLint status=0;
    glGetShaderiv(id,GL_COMPILE_STATUS,&status);
    expect(status,"test shader");
    return id;
}
// Flat colors do not stress a rate controller. Use the same sequence of changing
// textured frames in each interval. Measure actual output in the second second.
std::string measure(bool stereo) {
    constexpr int fps=60,period=2*fps,frames=3*period;
    uint64_t bytes[2][3]{};
    PocketXRCodecHooks hooks;
    hooks.encoded=[&](const PocketXRCodecPacket &p){
        if(p.frame>=0 && p.frame<frames && p.frame%period>=fps && !(p.flags&2))
            bytes[p.eye][p.frame/period]+=p.bytes;
    };
    PocketXRSurfaceEncoder encoder(864,864,fps,&hooks,nullptr,6000000,stereo);
    using Rate=PocketXRSurfaceEncoder::RateUpdate;
    expect(encoder.set_total_bitrate(9)==Rate::Rejected && encoder.set_total_bitrate(201)==Rate::Rejected,"limits");
    GLint seed=-1;
    encoder.with_context([&] {
        auto vert=shader(GL_VERTEX_SHADER,R"(#version 300 es
void main() {
    vec2 p=vec2(gl_VertexID==1?3.0:-1.0,gl_VertexID==2?3.0:-1.0);
    gl_Position=vec4(p,0,1);
})");
        auto frag=shader(GL_FRAGMENT_SHADER,R"(#version 300 es
precision highp float;
precision highp int;
uniform uint seed;
out vec4 outColor;
void main() {
    uvec2 p=uvec2(gl_FragCoord.xy)/4u;
    uint v=p.x*31337u+p.y*213993u+seed*7919u;
    v=(v^(v>>16))*2246822519u;
    v=(v^(v>>13))*3266489917u;
    outColor=vec4(vec3(float((v^(v>>16))&255u)/255.),1.);
})");
        auto program=glCreateProgram();
        glAttachShader(program,vert); glAttachShader(program,frag);
        glDeleteShader(vert);glDeleteShader(frag);
        glLinkProgram(program);glUseProgram(program);
        seed=glGetUniformLocation(program,"seed");
        glDeleteProgram(program);
        expect(seed>=0,"test shader link");
    });
    using namespace std::chrono;
    auto start=steady_clock::now();
    for(int i=0;i<frames;++i) {
        std::this_thread::sleep_until(start+nanoseconds(i*1000000000LL/fps));
        if(i==period || i==2*period)
            expect(encoder.set_total_bitrate(i==period?40:12)==Rate::Applied,"MediaCodec rejected live request");
        encoder.submit(i,[&](int eye) {
            glUniform1ui(seed,i%period+eye);
            glDrawArrays(GL_TRIANGLES,0,3);
        });
    }
    expect(encoder.finish(),"drain");
    auto stats=encoder.statistics();
    std::ostringstream report;
    report<<R"({"layout":")"<<(stereo?"side_by_side":"independent_eyes")
          <<R"(","target_mbps":[12,40,12],"frames_per_stream":)"<<frames<<R"(,"measured_mbps":[)";
    for(int i=0;i<(stereo?1:2);++i) {
        expect(stats.submitted[i]==frames && stats.output[i]==frames && !stats.unmatched[i] && stats.eos[i],"lost output");
        auto &b=bytes[i];
        if(i) report<<',';
        report<<'['<<b[0]*8e-6<<','<<b[1]*8e-6<<','<<b[2]*8e-6<<']';
    }
    report<<"]}";
    return report.str();
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_pocketxr_BitrateCheck_measure(JNIEnv *env,jclass,jboolean stereo) {
    try { return env->NewStringUTF(measure(stereo).c_str()); }
    catch(const std::exception &e) {env->ThrowNew(env->FindClass("java/lang/IllegalStateException"),e.what());return nullptr;}
}

#include "preview.h"
#include <android/native_window_jni.h>
#include <vector>
#include <algorithm>
#include <numeric>

namespace {
// One live encoder for all modes. Match the current phone's 75% Quest 3 preset.
// Reversed order in the second half reduces warm-up and temperature bias.
std::string preview_check(JNIEnv *env,bool stereo,jobject right,jobject both) {
    using namespace std::chrono;
    for(int rate:{72,80,90,120}) {
        PreviewPacing pacing;
        auto window=[&](int misses,int expected) {
            for(int i=0;i<rate;++i) pacing.sample(i<misses?20000000:2000000,rate);
            expect(pacing.fps()==expected,"unexpected preview pacing");
        };
        window(2,24); window(3,12); window(3,6); window(rate,6);
        window(0,6); window(1,6); window(0,6); window(0,12); window(0,12); window(0,24);
    }
    constexpr int w=1548,h=1656,hz=72,period=108;
    constexpr int modes[]={0,1,2,2,1,0};
    constexpr int frames=period*6;
    PhoneOutput outputs[3];
    for(int i=1;i<=2;++i) {
        auto &output=outputs[i];
        output=PhoneOutput::scaled(i,w,h);
        auto *surface=ANativeWindow_fromSurface(env,i==1?right:both);
        expect(surface && ANativeWindow_getWidth(surface)==output.width*i &&
            ANativeWindow_getHeight(surface)==output.height,"preview dimensions");
        output.window.reset(surface,ANativeWindow_release);
    }
    PocketXRCodecHooks hooks;
    int encoded[2][3]{};
    hooks.encoded=[&](const PocketXRCodecPacket &p) {
        if(p.frame>=0 && p.frame<frames && !(p.flags&2)) ++encoded[p.eye][modes[p.frame/period]];
    };
    PocketXRSurfaceEncoder encoder(w,h,hz,&hooks,nullptr,20000000,stereo);
    std::unique_ptr<PhonePreview> preview;
    std::vector<double> elapsed[3];
    int counts[3]{},late[3]{};
    auto start=steady_clock::now();
    for(int i=0;i<frames;++i) {
        int mode=modes[i/period];
        bool measure=i%period>=period-hz;
        auto due=start+nanoseconds(i*1000000000LL/hz);
        std::this_thread::sleep_until(due);
        auto begin=steady_clock::now();
        // A suspended background process cannot submit the missed frames
        // retroactively. Avoid bursting a backlog into MediaCodec.
        if(begin-due>nanoseconds(1000000000LL/hz)) { start+=begin-due; due=begin; }
        bool copy=false;
        encoder.submit(i,[&](int eye) {
            // Red left, green right, upper blue stripe, moving lower marker.
            int x=stereo?w*eye:0;
            glEnable(GL_SCISSOR_TEST);
            glScissor(x,0,w,h);
            glClearColor(eye?0.f:1.f,eye?1.f:0.f,0.f,1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            glScissor(x,h*3/4,w,h/4);
            glClearColor(0,0,1,1);glClear(GL_COLOR_BUFFER_BIT);
            glScissor(x+((i%period)*11)%(w-128),0,128,128);
            glClearColor(1,1,1,1);glClear(GL_COLOR_BUFFER_BIT);
            if(mode) {
                if(!eye) {
                    if(!preview) preview=std::make_unique<PhonePreview>();
                    copy=preview->begin(outputs[mode]);
                }
                if(copy) preview->copy_eye(eye,w,h,stereo);
            }
        });
        encoder.with_context([&]{
            glFinish();
            if(copy) preview->publish();
            if(preview && (!mode || i%period==period-1)) {
                if(mode) counts[mode]+=int(preview->presented());
                preview.reset();
            }
        });
        auto done=steady_clock::now();
        if(measure && i%period!=period-1) {
            elapsed[mode].push_back(duration<double,std::micro>(done-begin).count());
            late[mode]+=done>due+nanoseconds(1000000000LL/hz);
        }
    }
    bool complete=encoder.finish();
    auto stats=encoder.statistics();

    std::ostringstream out;
    out<<R"({"layout":")"<<(stereo?"side_by_side":"independent_eyes")
        <<R"(","frames_per_stream":)"<<frames<<R"(,"complete":)"<<(complete?"true":"false")
        <<R"(,"output":[)"<<stats.output[0]<<','<<stats.output[1]<<R"(],"unmatched":[)"<<stats.unmatched[0]<<','<<stats.unmatched[1]
        <<R"(],"modes":[)";
    for(int i=0;i<3;++i) {
        auto &samples=elapsed[i];
        std::sort(samples.begin(),samples.end());
        if(i) out<<',';
        out<<R"({"mode":)"<<i<<R"(,"submitted":)"<<counts[i]<<R"(,"late":)"<<late[i]
           <<R"(,"encoded":[)"<<encoded[0][i]<<','<<encoded[1][i]<<']'
           <<R"(,"samples":)"<<samples.size()<<R"(,"mean_us":)"<<std::accumulate(samples.begin(),samples.end(),0.)/samples.size()
           <<R"(,"p50_us":)"<<samples[samples.size()/2]<<R"(,"p95_us":)"<<samples[samples.size()*95/100]<<'}';
    }
    out<<"]}";
    return out.str();
}
}
extern "C" JNIEXPORT jstring JNICALL
Java_org_pocketxr_BitrateCheck_preview(JNIEnv *env,jclass,jboolean stereo,jobject right,jobject both) {
    try { return env->NewStringUTF(preview_check(env,stereo,right,both).c_str()); }
    catch(const std::exception &e) {env->ThrowNew(env->FindClass("java/lang/IllegalStateException"),e.what());return nullptr;}
}
