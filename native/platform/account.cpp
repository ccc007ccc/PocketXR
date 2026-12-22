// SPDX-License-Identifier: GPL-3.0-or-later
// Meta credentials stay in PocketXR's private Android Keystore-backed vault.
// Game SDK calls receive only the provider's genuine app-scoped results.
#include <jni.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <memory>
#include <string>
#include "common/json.h"
#include "common/meta/accounts.h"
#include "common/meta/auth.h"
#include "common/meta/store.h"
#include "common/http/client.h"
#include "common/platform/android/jni.h"
#include "hle/ovrplatform/provider.h"

namespace {
using namespace venture;
namespace sdk=venture::ovrplatform;
std::mutex auth_mutex, provider_mutex;
std::mutex store_mutex;
std::unique_ptr<meta::Auth> auth;
std::shared_ptr<sdk::Provider> provider;
std::string provider_account;
std::string cache_root;
constexpr const char *app_id="1856672347794301";
constexpr const char *package="com.vrchat.oculus.quest";
constexpr std::int64_t version=1016070;

Json error(sdk::Error value) {
    return Json{{"error",static_cast<int>(value.code)},
                {"sdk_error",value.sdk_code()},{"message",value.message}};
}
Json result(const sdk::Result &value) {
    auto reply=error(value.error);
    if (!value.error) {
        reply["text"]=value.text;
        reply["user"]={{"id",value.user.id},{"alias",value.user.alias},{"display_name",value.user.display_name}};
    }
    return reply;
}
std::string active_account() {
    auto index=meta::AccountVault(paths::data_dir()).index();
    auto account=index.find(index.active);
    return account && account->signed_in && !account->needs_reauth?account->key:std::string{};
}
std::string active_token() {
    meta::AccountVault vault(paths::data_dir());
    auto index=vault.index();
    const auto *account=index.find(index.active);
    if (!account || !account->signed_in || account->needs_reauth)
        throw std::runtime_error("Sign in to the Quest account first.");
    auto session=vault.load(account->key);
    if (!session || session->access_token.empty())
        throw std::runtime_error("Sign in to the Quest account again.");
    return session->access_token;
}
bool store_id(std::string_view value) {
    return value.size()>=5 && value.size()<=24 &&
        value.find_first_not_of("0123456789")==value.npos;
}
Json store_plan_json(const meta::Plan &plan) {
    Json files=Json::array();
    uint64_t bytes=0;
    std::size_t assets=0;
    for (const auto &file:plan.files) {
        if (file.kind=="asset") { ++assets; continue; }
        if ((file.kind!="apk" && file.kind!="obb") || !file.required ||
            !store_id(file.id) || !paths::safe_name(file.name) || !file.size ||
            file.size>(1ULL<<40) || bytes>(1ULL<<40)-file.size)
            throw std::runtime_error("Meta returned an unsupported Quest file plan.");
        bytes+=file.size;
        files.push_back({{"id",file.id},{"name",file.name},{"kind",file.kind},
                         {"size",file.size}});
    }
    if (files.empty() || !std::ranges::any_of(files,[](const Json &file) {
            return str(file,"kind")=="apk"; }))
        throw std::runtime_error("Meta did not return a usable Quest APK.");
    return {{"app_id",plan.app_id},{"binary_id",plan.binary_id},{"package",plan.package},
            {"version_code",plan.version_code},{"assets_complete",plan.assets_complete},
            {"unsupported_asset_files",assets},{"files",std::move(files)}};
}
std::shared_ptr<sdk::Provider> selected_provider() {
    auto key=active_account();
    if (key.empty()) { provider.reset(); provider_account.clear(); return {}; }
    if (!provider || key!=provider_account) {
        provider=sdk::owned_library_provider(sdk::AppIdentity{app_id,package,{},version,{}},
            sdk::runtime_secret_store(key),sdk::meta_http_transport());
        provider_account=key;
    }
    return provider;
}
}

extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_PlatformAccount_initialize(
        JNIEnv *env,jclass,jobject context,jstring files,jstring cache,jint api) {
    auto root=android::utf8(env,files);
    cache_root=android::utf8(env,cache);
    android::attach(env,context,{root,cache_root,{},api});
    setenv("VENTURE_DATA_DIR",root.c_str(),1);
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_status(JNIEnv *env,jclass) {
    try {
        std::lock_guard lock(provider_mutex);
        return android::java_string(env,Json{{"signed_in",!active_account().empty()}}.dump());
    } catch (...) { return android::java_string(env,"{\"signed_in\":false,\"error\":\"vault\"}"); }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_beginSignIn(JNIEnv *env,jclass) {
    try {
        std::lock_guard lock(auth_mutex);
        auto next=std::make_unique<meta::Auth>();
        auto url=next->begin();
        auth=std::move(next);
        return android::java_string(env,Json{{"url",url}}.dump());
    } catch (...) {
        return android::java_string(env,"{\"error\":\"无法获取 Meta 登录链接，请稍后重试。\"}");
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_finishSignIn(JNIEnv *env,jclass,jstring callback) {
    try {
        std::lock_guard lock(auth_mutex);
        auto url=android::utf8(env,callback);
        if (!auth || !auth->accepts(url))
            return android::java_string(env,"{\"error\":\"登录回调已过期或不属于本次登录。\"}");
        auto session=auth->complete(url);
        auto identity=meta::Store(session.access_token).identity();
        if (identity.account_id.empty()) throw std::runtime_error("Missing authenticated identity");
        session.account_id=identity.account_id;
        session.alias=identity.alias; session.display_name=identity.display_name;
        std::lock_guard provider_lock(provider_mutex);
        meta::AccountVault(paths::data_dir()).upsert(session);
        provider.reset(); provider_account.clear(); auth.reset();
        return android::java_string(env,"{\"signed_in\":true}");
    } catch (...) {
        return android::java_string(env,"{\"error\":\"Meta 登录未完成。请重新登录。\"}");
    }
}
extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_PlatformAccount_signOut(JNIEnv *,jclass) {
    try {
        std::lock_guard lock(provider_mutex);
        auto key=active_account();
        if (!key.empty()) meta::AccountVault(paths::data_dir()).sign_out(key);
        provider.reset(); provider_account.clear();
    } catch (...) {}
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_request(JNIEnv *env,jclass,jstring input) {
    try {
        auto query=parse_json(android::utf8(env,input));
        if (str(query,"app_id")!=app_id)
            return android::java_string(env,error(sdk::failure(sdk::ErrorCode::identity_mismatch)).dump());
        std::lock_guard lock(provider_mutex);
        auto current=selected_provider();
        if (!current)
            return android::java_string(env,error(sdk::failure(sdk::ErrorCode::unauthenticated)).dump());
        const auto operation=str(query,"operation");
        Json reply;
        if (operation=="prepare") reply=error(current->prepare());
        else if (operation=="entitlement") reply=result(current->entitlement({}));
        else if (operation=="logged_in_user") reply=result(current->logged_in_user({}));
        else if (operation=="access_token") reply=result(current->access_token({}));
        else if (operation=="user_proof") reply=result(current->user_proof({}));
        else if (operation=="heartbeat") reply=result(current->heartbeat(str(query,"presence"),{}));
        else reply=error(sdk::failure(sdk::ErrorCode::unsupported));
        return android::java_string(env,reply.dump());
    } catch (...) {
        return android::java_string(env,error(sdk::failure(sdk::ErrorCode::unavailable)).dump());
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_storeLibrary(JNIEnv *env,jclass) {
    try {
        std::lock_guard lock(store_mutex);
        meta::Store store(active_token());
        auto snapshot=store.library();
        if (!snapshot.complete)
            throw std::runtime_error("Meta returned an incomplete Quest library. Refresh and try again.");
        Json games=Json::array();
        for (const auto &game:snapshot.games) {
            if (!game.owned || game.system || game.trial_seconds || game.trial_expires || !store_id(game.id)) continue;
            games.push_back({{"id",game.id},{"name",game.name},{"package",game.package},
                             {"version_code",game.live_version_code}});
        }
        return android::java_string(env,Json{{"games",std::move(games)}}.dump());
    } catch (...) {
        return android::java_string(env,"{\"error\":\"Quest Store request failed.\"}");
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_storePlan(
        JNIEnv *env,jclass,jstring app_id) {
    try {
        const auto id=android::utf8(env,app_id);
        if (!store_id(id)) throw std::runtime_error("Invalid Quest Store application.");
        std::lock_guard lock(store_mutex);
        meta::Store store(active_token());
        return android::java_string(env,store_plan_json(store.owned_plan(id)).dump());
    } catch (...) {
        return android::java_string(env,"{\"error\":\"Quest Store plan failed.\"}");
    }
}
extern "C" JNIEXPORT jboolean JNICALL Java_org_pocketxr_PlatformAccount_downloadStoreFile(
        JNIEnv *env,jclass,jstring app_id,jstring binary_id,jstring file_id,jstring filename,jlong expected,
        jobject progress) {
    try {
        const auto app=android::utf8(env,app_id), binary=android::utf8(env,binary_id);
        const auto id=android::utf8(env,file_id), name=android::utf8(env,filename);
        if (!store_id(app) || !store_id(binary) || !store_id(id) ||
            name.find_first_of("/\\:")!=name.npos || !paths::safe_name(name))
            throw std::runtime_error("Invalid Quest Store download.");
        const auto destination_dir=(paths::from_utf8(cache_root)/"quest-import").lexically_normal();
        std::filesystem::create_directories(destination_dir);
        auto destination=destination_dir/paths::from_utf8(name);
        std::lock_guard lock(store_mutex);
        meta::Store store(active_token());
        const auto plan=store.owned_plan(app);
        if (plan.app_id!=app || plan.binary_id!=binary)
            throw std::runtime_error("Meta changed the selected Quest build.");
        const auto file=std::ranges::find(plan.files,id,&meta::File::id);
        if (file==plan.files.end() || !file->base() || expected<=0 || file->size!=uint64_t(expected) ||
            (file->kind!="apk" && file->kind!="obb") || file->name!=name)
            throw std::runtime_error("The file is not part of the entitled Quest build.");
        jclass type=env->GetObjectClass(progress);
        jmethodID update=type?env->GetMethodID(type,"onProgress","(JJ)V"):nullptr;
        if (!update || env->ExceptionCheck()) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            throw std::runtime_error("Download progress receiver unavailable.");
        }
        auto next=std::chrono::steady_clock::now();
        http::download(store.download_url(*file),destination,file->size,{},
            [&](uint64_t done,uint64_t total) {
                const auto now=std::chrono::steady_clock::now();
                if (done!=total && now<next) return;
                next=now+std::chrono::milliseconds(120);
                env->CallVoidMethod(progress,update,static_cast<jlong>(done),static_cast<jlong>(total));
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    throw std::runtime_error("Download cancelled.");
                }
            });
        if (type) env->DeleteLocalRef(type);
        return JNI_TRUE;
    } catch (...) {
        // Network errors may include authenticated delivery URLs. Never log or forward them.
        if (env->ExceptionCheck()) env->ExceptionClear();
        return JNI_FALSE;
    }
}
