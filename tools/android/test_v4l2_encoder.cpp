// SPDX-License-Identifier: GPL-3.0-or-later
// Android-only hardware probe. Run locally with access to the Qualcomm device.
// Only the launcher differs from the app. Use the real GPU and helper protocol.
#include "../../native/runtime/v4l2_encoder.h"
#include "../../native/runtime/surface_client.h"
#include "../../native/runtime/layer_program.h"
#include <chrono>
#include <cstdio>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace pocketxr;
static char *helper;
static pid_t child=-1;
bool pocketxr::launch_v4l2_helper(int pipe) {
    posix_spawn_file_actions_t actions;
    if(posix_spawn_file_actions_init(&actions)) return false;
    char *args[]{helper,nullptr};
    int error=posix_spawn_file_actions_adddup2(&actions,pipe,STDIN_FILENO);
    if(!error) error=posix_spawn(&child,helper,&actions,nullptr,args,environ);
    posix_spawn_file_actions_destroy(&actions);
    return !error;
}
int main(int argc,char **argv) try {
    if(argc!=4 && argc!=5) { std::fprintf(stderr,"usage: probe HELPER EMPTY_DIRECTORY FRAMES [array|burst|recovery]\n"); return 2; }
    const bool array=argc==5 && std::string(argv[4])=="array";
    const bool burst=argc==5 && std::string(argv[4])=="burst";
    const bool recovery=argc==5 && std::string(argv[4])=="recovery";
    if(argc==5 && !array && !burst && !recovery) return 2;
    const GLenum target=array ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    helper=argv[1];
    const int frames=std::stoi(argv[3]);
    if(frames<2 || frames>2000) return 2;
    pocketxr_stream_profile profile{};
    profile.eye_width=2064; profile.eye_height=2208; profile.refresh_hz=72;
    profile.total_bitrate_mbps=29; profile.keyframe_seconds=1;
    PocketXRCodecHooks hooks{};
    auto encoder=create_v4l2_encoder(profile,hooks,argv[2],true);
    constexpr int width=3104,height=3312;
    GLuint texture{};
    LayerProgram p{};
    encoder->with_context([&]{
        p=program(array);
        std::vector<unsigned char> data(width*height*4);
        for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
            auto pixel=&data[(y*width+x)*4];
            pixel[0]=x*255/width; pixel[1]=y*255/height;
            pixel[2]=((x/31)^(y/32))&1 ? 192 : 48;
            pixel[3]=array ? 64+128*x/width : 255;
        }
        glGenTextures(1,&texture); glBindTexture(target,texture);
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        if(array) {
            glTexStorage3D(target,1,GL_RGBA8,width,height,2);
            glTexSubImage3D(target,0,0,0,0,width,height,1,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
            for(size_t i=0;i<data.size();i+=4) data[i]=255-data[i];
            glTexSubImage3D(target,0,0,0,1,width,height,1,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
        } else glTexImage2D(target,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
        glFinish();
    });
    using namespace std::chrono;
    auto start=steady_clock::now();
    int busy=0;
    for(int frame=0;frame<frames;++frame) {
        if(recovery) {
            if(frame>=frames/2) std::this_thread::sleep_for(milliseconds(30));
        } else if(!burst) std::this_thread::sleep_until(start+nanoseconds(frame*1'000'000'000LL/72));
        if(!encoder->can_submit(frame)) ++busy;
        encoder->submit(frame,[&](int eye){
            V4L2VideoEncoder::Projection input{.texture=texture,.slice=unsigned(eye),.array=array,
                .flip=bool(eye),.gamma=array,.alpha=array,.straight=array && eye==1,
                .rect={float(frame%8)/width,0,3096.f/width,1}};
            if(array) { input.scale={.8f,.85f,.9f,1}; input.bias={.02f,.01f,0,0}; }
            if(encoder->projection(input)) return;
            const GLfloat corners[]{-1,-1,0,1, 1,-1,0,1, -1,1,0,1, 1,1,0,1};
            glUseProgram(p.id); glBindTexture(target,texture);
            if(array) {
                glUniform1f(p.slice,eye); glUniform1f(p.gamma,1); glUniform1f(p.use_alpha,1);
                glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
                glEnable(GL_BLEND); glBlendFunc(eye ? GL_SRC_ALPHA : GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
            }
            glUniform4fv(p.corners,4,corners);
            glUniform4f(p.rectangle,float(frame%8)/width,0,3096.f/width,1);
            glUniform2f(p.output_size,profile.eye_width,profile.eye_height);
            glUniform1f(p.flip,float(eye));
            glUniform4fv(p.color_scale,1,input.scale.data()); glUniform4fv(p.color_bias,1,input.bias.data());
            glDrawArrays(GL_TRIANGLES,0,6);
        });
    }
    bool ok=encoder->finish();
    auto stats=encoder->statistics();
    int status=0;
    ok=ok && waitpid(child,&status,0)==child && status==0;
    std::printf("frames=%d/%d busy=%d seconds=%.3f eos=%d\n",stats.output[0],stats.output[1],busy,
                duration<double>(steady_clock::now()-start).count(),int(ok));
    return ok && stats.output[0]==frames && stats.output[1]==frames ? 0 : 1;
} catch(const std::exception &e) {
    std::fprintf(stderr,"V4L2 probe: %s\n",e.what()); return 1;
}
