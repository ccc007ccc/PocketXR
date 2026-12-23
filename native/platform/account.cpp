// SPDX-License-Identifier: GPL-3.0-or-later
// Meta credentials stay in PocketXR's private Android Keystore-backed vault.
// Game SDK calls receive only the provider's genuine app-scoped results.
#include <jni.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <memory>
#include <map>
#include <tuple>
#include <string>
#include "common/json.h"
#include "common/meta/accounts.h"
#include "common/meta/auth.h"
#include "store_catalog.h"
#include "common/http/client.h"
#include "common/platform/android/jni.h"
#include "hle/ovrplatform/provider.h"
#include "platform_rpc.h"
#include "asset_catalog.h"

namespace {
using namespace venture;
namespace sdk=venture::ovrplatform;
std::mutex auth_mutex, provider_mutex;
std::unique_ptr<meta::Auth> auth;
struct Client {
    std::shared_ptr<sdk::Provider> provider;
    std::chrono::steady_clock::time_point entitled_until{};
    pocketxr::rpc::Pages pages;
};
using Identity=std::tuple<std::string,std::string,std::string,std::int64_t>;
std::map<Identity,Client> clients;
std::string provider_account;
std::filesystem::path store_root;

using pocketxr::rpc::encode_error;
Json result(const sdk::Result &value) {
    auto reply=encode_error(value.error);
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
std::string active_token(const std::string &owner) {
    std::lock_guard lock(provider_mutex);
    meta::AccountVault vault(paths::data_dir());
    auto index=vault.index();
    const auto *account=index.find(index.active);
    if (!account || owner!=account->key || !meta::valid_account_key(owner) || !account->signed_in || account->needs_reauth)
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
using pocketxr::catalog::base_asset;
// Translate failures to fixed codes. Never forward HTTP text or delivery URLs.
enum class StoreStep { Library, Plan, Download };
const char *store_error(std::string_view message,StoreStep step) {
    if (pocketxr::catalog::limited(message)) return "throttled";
    if (pocketxr::catalog::auth_failure(message)) return "login";
    if (message.contains("HTTP 404") && step==StoreStep::Download) return "ownership";
    if (message.contains("HTTP 5")) return "unavailable";
    if (message.contains("HTTP ")) return "query";
    if (message.contains("invalid list") || message.contains("incomplete list") ||
            message.contains("pagination") || message.contains("incomplete entitlements")) return "library_format";
    if (message.contains("reply could not be read") || message.contains("Invalid JSON")) return "response";
    if (message.contains("invalid account identity") || message.contains("Account index")) return "account";
    if (message.contains("no Quest game") || message.contains("No downloadable") ||
            message.contains("live release response")) return "no_build";
    if (message.contains("changed the selected")) return "changed";
    if (message.contains("asset list") || message.contains("file plan") ||
            message.contains("file details") || message.contains("Android build") ||
            message.contains("usable Quest APK") || message.contains("build.")) return "plan_format";
    for (auto hint:{"code 190","OAuthException","Sign in","sign in","signed in","expired","HTTP 401","HTTP 403","authenticat","log in"})
        if (message.contains(hint)) return "login";
    for (auto hint:{"does not own","ownership","entitled"})
        if (message.contains(hint)) return "ownership";
    for (auto hint:{"Network","network","connect","timeout","timed out","resolve host","TLS","offline"})
        if (message.contains(hint)) return "network";
    return step==StoreStep::Library?"library":step==StoreStep::Plan?"plan":"transfer";
}
Json store_plan_json(const meta::Plan &plan) {
    Json files=Json::array();
    uint64_t bytes=0;
    std::size_t assets=0;
    for (const auto &file:plan.files) {
        if (file.kind=="asset" && !base_asset(plan,file)) { ++assets; continue; }
        if ((file.kind!="apk" && file.kind!="obb" && !base_asset(plan,file)) || !file.base() ||
            !store_id(file.id) || !paths::safe_name(file.name) || !file.size ||
            file.size>(1ULL<<40) || bytes>(1ULL<<40)-file.size)
            throw std::runtime_error("Meta returned an unsupported Quest file plan.");
        bytes+=file.size;
        files.push_back({{"id",file.id},{"name",file.name},{"kind",file.kind},
                         {"size",file.size}});
        if(file.kind=="asset") files.back()["info"]=pocketxr::catalog::asset_info(file);
    }
    if (files.empty() || !std::ranges::any_of(files,[](const Json &file) {
            return str(file,"kind")=="apk"; }))
        throw std::runtime_error("Meta did not return a usable Quest APK.");
    return {{"app_id",plan.app_id},{"binary_id",plan.binary_id},{"package",plan.package},
            {"version_code",plan.version_code},{"assets_complete",plan.assets_complete},
            {"unsupported_asset_files",assets},{"files",std::move(files)}};
}
Json sdk_request(const Json &query,const sdk::AppIdentity &app,const std::string &owner,
                 const std::function<Json()> &catalog) {
    const bool fixed=app.package=="com.vrchat.oculus.quest";
    if(str(query,"app_id")!=app.app_id || !store_id(app.app_id) || app.package.empty() || app.version_code<=0 ||
       (fixed ? (app.app_id!="1856672347794301" || app.version_code!=1016070 || !owner.empty() || !app.binary_id.empty()) :
                (!store_id(app.binary_id) || !meta::valid_account_key(owner))))
        return encode_error(sdk::failure(sdk::ErrorCode::identity_mismatch));
    const auto operation=str(query,"operation");
    const bool assets=operation=="assets" && !fixed;
    auto *read=operation=="read" ? pocketxr::rpc::lookup(str(query,"method")) : nullptr;
    if(operation!="prepare" && operation!="entitlement" && operation!="logged_in_user" && operation!="graph" &&
       operation!="access_token" && operation!="user_proof" && operation!="heartbeat" && !read && !assets)
        return encode_error(sdk::failure(sdk::ErrorCode::unsupported));
    if(assets && !pocketxr::assets::valid_offset(field(query,"offset")))
        return encode_error(sdk::failure(sdk::ErrorCode::invalid_argument));
    std::lock_guard lock(provider_mutex);
    auto key=active_account();
    if(key!=provider_account) { clients.clear(); provider_account=key; }
    if(key.empty() || (!fixed && key!=owner)) return encode_error(sdk::failure(sdk::ErrorCode::unauthenticated));
    auto &client=clients[{app.package,app.app_id,app.binary_id,app.version_code}];
    if(!client.provider) client.provider=sdk::owned_library_provider(app,sdk::runtime_secret_store(key),sdk::meta_http_transport());
    auto &current=*client.provider;
    // Preparation only opens the matching account locally. A Store install is
    // identity evidence, never proof of present entitlement. A direct SDK call
    // cannot skip the online check by omitting the entitlement request.
    if(operation=="prepare") {
        client.entitled_until={};
        return encode_error(current.prepare());
    }
    sdk::RequestArgs args;
    if(read) {
        try { args=pocketxr::rpc::decode_args(*read,field(query,"args"),client.pages); }
        catch(...) { return encode_error(sdk::failure(sdk::ErrorCode::invalid_argument)); }
    }
    if(operation=="entitlement" || operation=="graph" || ((!fixed || read) && std::chrono::steady_clock::now()>=client.entitled_until)) {
        client.entitled_until={};
        auto proof=current.entitlement({});
        if(proof.error) return encode_error(proof.error);
        client.entitled_until=std::chrono::steady_clock::now()+std::chrono::minutes(1);
        if(operation=="entitlement") return result(proof);
    }
    if(operation=="graph") {
        const auto endpoint=str(query,"endpoint");
        const auto next=str(query,"next_url");
        const auto &values=field(query,"parameters");
        if(endpoint.empty() || endpoint.size()>128 || (!next.empty() && next.size()>8192) ||
           !values.is_array() || values.size()>64)
            return encode_error(sdk::failure(sdk::ErrorCode::invalid_argument));
        sdk::HttpRequest request;
        request.endpoint=endpoint; request.next_url=next;
        request.retry_reads=query.value("retry_reads",true);
        try {
            for(const auto &item:values) {
                if(!item.is_array() || item.size()!=2 || !item[0].is_string() || !item[1].is_string())
                    return encode_error(sdk::failure(sdk::ErrorCode::invalid_argument));
                request.parameters.emplace_back(item[0].get<std::string>(),item[1].get<std::string>());
            }
            auto response=current.graph_request(std::move(request),{});
            auto reply=encode_error(response.error);
            reply["status"]=response.status;
            if(!response.error) reply["body"]=response.body;
            return reply;
        } catch(...) { return encode_error(sdk::failure(sdk::ErrorCode::invalid_response)); }
    }
    if(assets) return catalog();
    if(read) {
        auto response=pocketxr::rpc::dispatch_read(current,*read,args);
        if(response.error) return encode_error(response.error);
        if(response.model.kind!=read->model) return encode_error(sdk::failure(sdk::ErrorCode::invalid_response));
        auto reply=encode_error(response.error);
        reply["model"]=pocketxr::rpc::encode(response.model,client.pages);
        return reply;
    }
    if(operation=="logged_in_user") return result(current.logged_in_user({}));
    if(operation=="access_token") return result(current.access_token({}));
    if(operation=="user_proof") return result(current.user_proof({}));
    return result(current.heartbeat(str(query,"presence"),{}));
}
}

extern "C" JNIEXPORT void JNICALL Java_org_pocketxr_PlatformAccount_initialize(
        JNIEnv *env,jclass,jobject context,jstring files,jstring cache,jint api) {
    auto root=android::utf8(env,files);
    store_root=paths::from_utf8(root).parent_path()/"quest-store";
    android::attach(env,context,{root,android::utf8(env,cache),{},api});
    setenv("VENTURE_DATA_DIR",root.c_str(),1);
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_status(JNIEnv *env,jclass) {
    try {
        std::lock_guard lock(provider_mutex);
        const auto key=active_account();
        return android::java_string(env,Json{{"signed_in",!key.empty()},{"library_key",key}}.dump());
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
        clients.clear(); provider_account.clear(); auth.reset();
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
        clients.clear(); provider_account.clear();
    } catch (...) {}
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_request(
        JNIEnv *env,jclass,jstring input,jstring game,jlong version,jstring id,jstring binary,jstring owner,
        jstring revision,jstring assets) {
    try {
        const sdk::AppIdentity app{android::utf8(env,id),android::utf8(env,game),android::utf8(env,binary),version,{}};
        const auto query=parse_json(android::utf8(env,input));
        const auto reply=sdk_request(query,app,android::utf8(env,owner),[&]{
            return pocketxr::assets::response(query,android::utf8(env,revision),
                [&]{ return android::utf8(env,assets); });
        });
        const auto text=reply.dump();
        if(text.size()>256*1024) return android::java_string(env,encode_error(sdk::failure(sdk::ErrorCode::incomplete)).dump());
        return android::java_string(env,text);
    } catch (...) {
        return android::java_string(env,encode_error(sdk::failure(sdk::ErrorCode::unavailable)).dump());
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_storeLibrary(JNIEnv *env,jclass,jstring owner) {
    try {
        meta::Store store(active_token(android::utf8(env,owner)));
        auto snapshot=pocketxr::catalog::read(store);
        if (active_account()!=android::utf8(env,owner)) throw std::runtime_error("Sign in again.");
        Json games=Json::array();
        for (const auto &game:snapshot.games) {
            if (!game.owned || game.system || game.trial_seconds || game.trial_expires || !store_id(game.id)) continue;
            games.push_back({{"id",game.id},{"name",game.name},{"package",game.package},
                             {"version_code",game.live_version_code},{"art",game.image.empty()?game.icon:game.image}});
        }
        if (!snapshot.complete && games.empty())
            return android::java_string(env,R"({"error":"incomplete"})");
        return android::java_string(env,Json{{"games",std::move(games)},{"complete",snapshot.complete}}.dump());
    } catch (const std::exception &e) {
        return android::java_string(env,Json{{"error",store_error(e.what(),StoreStep::Library)}}.dump());
    } catch (...) {
        return android::java_string(env,"{\"error\":\"library\"}");
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_storePlan(
        JNIEnv *env,jclass,jstring owner,jstring app_id) {
    try {
        const auto id=android::utf8(env,app_id);
        if (!store_id(id)) throw std::runtime_error("Invalid Quest Store application.");
        meta::Store store(active_token(android::utf8(env,owner)));
        return android::java_string(env,store_plan_json(store.owned_plan(id)).dump());
    } catch (const std::exception &e) {
        return android::java_string(env,Json{{"error",store_error(e.what(),StoreStep::Plan)}}.dump());
    } catch (...) {
        return android::java_string(env,"{\"error\":\"plan\"}");
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_pocketxr_PlatformAccount_downloadStoreFile(
        JNIEnv *env,jclass,jstring owner,jstring app_id,jstring binary_id,jstring file_id,jstring filename,jlong expected,
        jobject progress) {
    try {
        const auto app=android::utf8(env,app_id), binary=android::utf8(env,binary_id);
        const auto id=android::utf8(env,file_id), name=android::utf8(env,filename);
        if (!store_id(app) || !store_id(binary) || !store_id(id) ||
            name.find_first_of("/\\:")!=name.npos || !paths::safe_name(name))
            throw std::runtime_error("Invalid Quest Store download.");
        const auto key=android::utf8(env,owner);
        if (!meta::valid_account_key(key)) throw std::runtime_error("Sign in again.");
        const auto destination_dir=store_root/key/app/binary;
        std::filesystem::create_directories(destination_dir);
        auto destination=destination_dir/paths::from_utf8(name);
        meta::Store store(active_token(android::utf8(env,owner)));
        const auto plan=store.owned_plan(app);
        if (plan.app_id!=app || plan.binary_id!=binary)
            throw std::runtime_error("Meta changed the selected Quest build.");
        const auto file=std::ranges::find(plan.files,id,&meta::File::id);
        if (file==plan.files.end() || !file->base() || expected<=0 || file->size!=uint64_t(expected) ||
            (file->kind!="apk" && file->kind!="obb" && !base_asset(plan,*file)) || file->name!=name)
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
        return nullptr;
    } catch (const std::exception &e) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return android::java_string(env,store_error(e.what(),StoreStep::Download));
    } catch (...) {
        // Network errors may include authenticated delivery URLs. Never log or forward them.
        if (env->ExceptionCheck()) env->ExceptionClear();
        return android::java_string(env,"service");
    }
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_org_pocketxr_PlatformAccount_storeArtwork(
        JNIEnv *env,jclass,jstring address) {
    try {
        auto url=android::utf8(env,address);
        if (!http::allowed_delivery(url) || http::secure_binary(url)) return nullptr;
        auto image=http::get_image(url);
        if (image.empty() || image.size()>4*1024*1024) return nullptr;
        auto out=env->NewByteArray(image.size());
        if (out) env->SetByteArrayRegion(out,0,image.size(),reinterpret_cast<const jbyte *>(image.data()));
        return out;
    } catch (...) { return nullptr; }
}
