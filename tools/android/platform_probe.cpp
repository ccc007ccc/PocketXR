// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual public SDK ABI, asynchronous error delivery, and handle
// cleanup without any Meta account or network connection.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <stdexcept>
#include <thread>

namespace {
template<class T> T symbol(void *library,const char *name) {
    auto function=reinterpret_cast<T>(dlsym(library,name));
    if (!function) throw std::runtime_error(name);
    return function;
}
}
int main(int argc,char **argv) {
    try {
        if (argc!=2) return 2;
        void *library=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);
        if (!library) throw std::runtime_error(dlerror());
        auto initialize=symbol<std::uint64_t (*)(const char *,void *,void *)>(library,"ovr_UnityInitWrapperAsynchronous");
        auto pop=symbol<void *(*)()>(library,"ovr_PopMessage");
        auto request_id=symbol<std::uint64_t (*)(void *)>(library,"ovr_Message_GetRequestID");
        auto message_type=symbol<std::uint32_t (*)(void *)>(library,"ovr_Message_GetType");
        auto is_error=symbol<bool (*)(void *)>(library,"ovr_Message_IsError");
        auto error=symbol<void *(*)(void *)>(library,"ovr_Message_GetError");
        auto code=symbol<std::int32_t (*)(void *)>(library,"ovr_Error_GetCode");
        auto free_message=symbol<void (*)(void *)>(library,"ovr_FreeMessage");
        auto ready=symbol<bool (*)()>(library,"ovr_IsPlatformInitialized");
        auto create_mic=symbol<std::uint64_t (*)()>(library,"ovr_Microphone_Create");
        auto start_mic=symbol<void (*)(std::uint64_t)>(library,"ovr_Microphone_Start");
        auto available_mic=symbol<std::size_t (*)(std::uint64_t)>(library,"ovr_Microphone_GetNumSamplesAvailable");
        auto destroy_mic=symbol<void (*)(std::uint64_t)>(library,"ovr_Microphone_Destroy");
        bool passed=true;
        std::uint64_t previous=0;
        for (int round=0;round<2;++round) {
            auto request=initialize("123456789",nullptr,nullptr);
            if (!request || request==previous) throw std::runtime_error("Request IDs are invalid or reused");
            previous=request;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
            void *message=nullptr;
            while (!message && std::chrono::steady_clock::now()<deadline) {
                message=pop();
                if (!message) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (!message) throw std::runtime_error("Async initialization did not complete");
            const bool valid=request_id(message)==request && message_type(message)==0x1ad307b4
                && is_error(message) && code(error(message))==-20003 && !ready();
            passed=passed && valid;
            free_message(message);
            if (pop()) throw std::runtime_error("Duplicate initialization completion");
            auto microphone=create_mic();
            if (!microphone) throw std::runtime_error("Microphone handle was not created");
            start_mic(microphone);
            passed=passed && available_mic(microphone)==0;
            const auto closing=std::chrono::steady_clock::now();
            destroy_mic(microphone);
            passed=passed && std::chrono::steady_clock::now()-closing<std::chrono::seconds(1);
        }
        dlclose(library);
        std::printf("{\"success\":%s,\"async_error_rounds\":2,\"error_code\":-20003,\"account_authenticated\":false}\n",passed?"true":"false");
        return passed?0:1;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"Platform ABI probe: %s\n",error.what());
        return 1;
    }
}
