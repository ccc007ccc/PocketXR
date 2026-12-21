// SPDX-License-Identifier: GPL-3.0-or-later
#include "encoder_selection.h"
#include <vector>
#include "android/android_globals.h"
#include "android/android_load_class.hpp"
#include <jnipp.h>
#include <android/log.h>
#include <stdexcept>

namespace pocketxr {
// Called on the negotiation thread once the headset's actual eye size is known.
// Look up the same hardware components as the console, in the game's process.
VideoEncoder select_encoder(int width,int height,int preference,int wivrn_decoders) {
    auto *env=jni::env();
    auto context=static_cast<jobject>(android_globals_get_context());
    if(!context) context=static_cast<jobject>(android_globals_get_activity());
    if(!context || env->PushLocalFrame(32)!=JNI_OK) throw std::runtime_error("No Android codec context");
    struct Frame {
        JNIEnv *env;
        ~Frame() {
            if(env->ExceptionCheck()) env->ExceptionClear();
            env->PopLocalFrame(nullptr);
        }
    } frame{env};
    auto loaded=xrt::auxiliary::android::loadClassFromRuntimeApk(context,"org.pocketxr.VideoCodecs");
    if(loaded.isNull()) throw std::runtime_error("Missing VideoCodecs");
    auto type=static_cast<jclass>(loaded.object().getHandle());
    auto find=env->GetStaticMethodID(type,"find","(IIZ)[Ljava/lang/String;");
    const bool packed=!wivrn_decoders;
    auto names=find ? static_cast<jobjectArray>(env->CallStaticObjectMethod(type,find,
        packed ? 2*width : width,height,static_cast<jboolean>(packed))) : nullptr;
    if(env->ExceptionCheck() || !names || env->GetArrayLength(names)<=bit(Codec::AV1))
        throw std::runtime_error("Cannot enumerate hardware video encoders");
    int mask=0;
    for(auto codec:{Codec::HEVC,Codec::AVC,Codec::AV1})
        if(env->GetObjectArrayElement(names,bit(codec))) mask|=bit(codec);
    const int decoders=packed ? bit(Codec::HEVC) : wivrn_decoders;
    const auto codec=choose_codec(preference,mask,decoders);
    if(codec==Codec::Auto) throw std::runtime_error("No compatible hardware encoder for headset and resolution");
    auto name=static_cast<jstring>(env->GetObjectArrayElement(names,bit(codec)));
    auto chars=env->GetStringUTFChars(name,nullptr);
    if(!chars) throw std::runtime_error("Cannot read video encoder name");
    VideoEncoder selected{codec,chars};
    env->ReleaseStringUTFChars(name,chars);
    __android_log_print(ANDROID_LOG_INFO,"PocketXRStream","Encoder %s (%s), requested=%d hardware=%d peer=%d",
        selected.name.c_str(),selected.mime(),preference,mask,decoders);
    return selected;
}
}
