// SPDX-License-Identifier: GPL-3.0-or-later
#include <android/log.h>
#include <jni.h>
#include <atomic>

namespace {
#include "quest_java.inc"
// Each client library can run first. A later library finds the classes already
// present and retains them. Never expose the private bootstrap loader to games.
std::atomic_flag started = ATOMIC_FLAG_INIT;

bool install(JNIEnv *env, jobject context) {
    auto java_context = env->FindClass("android/content/Context");
    if (!java_context || !env->IsInstanceOf(context, java_context)) return false;
    auto cls = env->FindClass("java/lang/ClassLoader");
    if (!cls) return false;
    auto system = env->GetStaticMethodID(cls, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (!system) return false;
    auto parent = env->CallStaticObjectMethod(cls, system);
    if (env->ExceptionCheck() || !parent) return false;
    auto memory = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!memory) return false;
    auto ctor = env->GetMethodID(memory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!ctor) return false;
    auto buffer = env->NewDirectByteBuffer(const_cast<unsigned char *>(bootstrap_dex), sizeof(bootstrap_dex));
    if (!buffer) return false;
    auto loader = env->NewObject(memory, ctor, buffer, parent);
    if (env->ExceptionCheck() || !loader) return false;
    auto load = env->GetMethodID(cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (!load) return false;
    auto name = env->NewStringUTF("org.pocketxr.compat.QuestJava");
    if (!name) return false;
    auto entry = static_cast<jclass>(env->CallObjectMethod(loader, load, name));
    if (env->ExceptionCheck() || !entry) return false;
    auto method = env->GetStaticMethodID(entry, "install", "(Landroid/content/Context;[B)V");
    if (!method) return false;
    auto bytes = env->NewByteArray(sizeof(quest_dex));
    if (!bytes) return false;
    env->SetByteArrayRegion(bytes, 0, sizeof(quest_dex), reinterpret_cast<const jbyte *>(quest_dex));
    if (env->ExceptionCheck()) return false;
    env->CallStaticVoidMethod(entry, method, context, bytes);
    return !env->ExceptionCheck();
}
}

extern "C" void pocketxr_prepare_java(JavaVM *vm, jobject context) {
    if (!vm || !context || started.test()) return;
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK ||
        env->ExceptionCheck() || started.test_and_set()) return;
    bool frame = env->PushLocalFrame(24) == JNI_OK;
    bool ready = frame && install(env, context);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (frame) env->PopLocalFrame(nullptr);
    if (!ready) {
        __android_log_print(ANDROID_LOG_WARN, "PocketXRJava", "Java compatibility unavailable, retaining native XR");
        started.clear();
    }
}
