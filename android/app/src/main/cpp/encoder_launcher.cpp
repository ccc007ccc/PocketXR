// SPDX-License-Identifier: GPL-3.0-or-later
#include <android/log.h>
#include <jni.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cerrno>
#include <cstring>
#include <string>
#include <thread>

namespace {
std::mutex helper_mutex;
std::condition_variable helper_exited;
bool running=false;
void release_helper() {
    { std::lock_guard lock(helper_mutex); running=false; }
    helper_exited.notify_one();
}
void launch(std::string command,int pipe) {
    // Use stdin as a full-duplex socket. Some su implementations close all
    // descriptors above 2. KernelSU's -W preserves SCM_RIGHTS on the socket.
    char su[]="/system/bin/su",option[]="-W",shell[]="-c";
    char *args[]={su,option,shell,command.data(),nullptr};
    char path[]="PATH=/system/bin:/system/xbin",*environment[]={path,nullptr};
    posix_spawn_file_actions_t actions;
    int error=posix_spawn_file_actions_init(&actions);
    pid_t child=-1;
    if(!error) {
        error=posix_spawn_file_actions_adddup2(&actions,pipe,STDIN_FILENO);
        if(!error) error=posix_spawn(&child,su,&actions,nullptr,args,environment);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pipe);
    int status=0;
    if(error) __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","su launch: %s",strerror(error));
    else if(TEMP_FAILURE_RETRY(waitpid(child,&status,0))<0)
        __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","waitpid: %s",strerror(errno));
    else if(WIFSIGNALED(status))
        __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Helper terminated by signal %d",WTERMSIG(status));
    else if(WIFEXITED(status) && WEXITSTATUS(status))
        __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","su or helper exited with code %d. Check PocketXR root access and KernelSU -W support.",WEXITSTATUS(status));
    release_helper();
}
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_pocketxr_VideoProducer_launchEncoder(JNIEnv *env,jclass,jstring path,jint pipe) {
    int type=0,domain=0;
    socklen_t length=sizeof(int);
    if(getsockopt(pipe,SOL_SOCKET,SO_TYPE,&type,&length) || type!=SOCK_SEQPACKET ||
       getsockopt(pipe,SOL_SOCKET,SO_DOMAIN,&domain,&length) || domain!=AF_UNIX) return false;
    const char *text=env->GetStringUTFChars(path,nullptr);
    if(!text) return false;
    std::string command="exec '"+std::string(text)+"'";
    env->ReleaseStringUTFChars(path,text);
    // The encoder signals Done before the driver and su have finished exiting.
    // Wait only on reconfiguration, never on a frame submission.
    {
        std::unique_lock lock(helper_mutex);
        if(!helper_exited.wait_for(lock,std::chrono::milliseconds(400),[]{ return !running; })) {
            __android_log_print(ANDROID_LOG_WARN,"PocketXRV4L2","Previous helper still running");
            return false;
        }
        running=true;
    }
    int copy=fcntl(pipe,F_DUPFD_CLOEXEC,3);
    if(copy>=0) {
        try { std::thread(launch,std::move(command),copy).detach(); return true; }
        catch(...) { close(copy); }
    }
    release_helper();
    return false;
}
