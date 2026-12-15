#include <jni.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>
#include "codec_probe.h"
#include "resolution.h"

extern "C" JNIEXPORT jint JNICALL
Java_org_pocketxr_StreamProfiles_videoScale(JNIEnv*, jclass, jint width, jint height, jint scale, jint hz) {
    return pocketxr::video_scale(width, height, scale, hz);
}

static std::mutex probe_mutex;

extern "C" JNIEXPORT jint JNICALL
Java_org_pocketxr_ProbeService_runProbe(JNIEnv* env, jclass, jstring directory, jstring mime,
                                      jint width, jint height, jint fps, jint seconds, jint streams, jboolean capture) {
    const char* output_chars = env->GetStringUTFChars(directory, nullptr);
    if (!output_chars) return 2;
    std::string output(output_chars);
    env->ReleaseStringUTFChars(directory, output_chars);
    const char* mime_chars = env->GetStringUTFChars(mime, nullptr);
    if (!mime_chars) return 2;
    std::string format(mime_chars);
    env->ReleaseStringUTFChars(mime, mime_chars);
    std::lock_guard<std::mutex> lock(probe_mutex);
    std::ofstream result(output + "/output.jsonl"), errors(output + "/stderr.txt");
    if (!result || !errors) return 2;
    auto* old_output = std::cout.rdbuf(result.rdbuf());
    auto* old_errors = std::cerr.rdbuf(errors.rdbuf());
    if (capture) setenv("POCKETXR_CODEC_OUTPUT_DIR", output.c_str(), 1);
    std::vector<std::string> arguments = {"pocketxr-apk-probe", format, std::to_string(width),
        std::to_string(height), std::to_string(fps), std::to_string(seconds), std::to_string(streams)};
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    int status = pocketxr_run_codec_probe(static_cast<int>(argv.size()), argv.data(), false);
    unsetenv("POCKETXR_CODEC_OUTPUT_DIR");
    std::cout.flush();
    std::cerr.flush();
    std::cout.rdbuf(old_output);
    std::cerr.rdbuf(old_errors);
    return status;
}
