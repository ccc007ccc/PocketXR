// SPDX-License-Identifier: GPL-3.0-or-later
// Meta credentials stay in PocketXR's private Android Keystore-backed vault.
// Game SDK calls receive only the provider's genuine app-scoped results.
#include <jni.h>
#include <mutex>
#include <memory>
#include <string>
#include "common/json.h"
#include "common/meta/accounts.h"
#include "common/meta/auth.h"
#include "common/meta/store.h"
#include "common/platform/android/jni.h"
#include "hle/ovrplatform/provider.h"

namespace {
using namespace venture;
namespace sdk=venture::ovrplatform;
std::mutex auth_mutex, provider_mutex;
std::unique_ptr<meta::Auth> auth;
std::shared_ptr<sdk::Provider> provider;
std::string provider_account;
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
    android::attach(env,context,{android::utf8(env,files),android::utf8(env,cache),{},api});
    setenv("VENTURE_DATA_DIR",android::utf8(env,files).c_str(),1);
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
