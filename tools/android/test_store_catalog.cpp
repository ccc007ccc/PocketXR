// SPDX-License-Identifier: GPL-3.0-or-later
// Compile against the same Venture store parser as the phone. No network, Android or account.
#include "../../native/platform/store_catalog.h"
#include "common/log.h"
#include <cassert>
#include <iostream>
using namespace venture;

namespace venture::log {
Level level() { return Level::error; }
void write(Level, std::string_view, std::string_view) {}
}
namespace venture::meta {
Json post(std::string_view, const http::Fields &, std::stop_token, const http::Fields &) {
    throw std::logic_error("Unexpected external request in store test");
}
}

int main() {
    meta::Plan plan;
    meta::File file{"987654","language.pak","private","asset",3};
    file.asset_type="language_pack";
    file.language_tag="zh-Hans";
    file.language_native_name="中文";
    auto info=pocketxr::catalog::asset_info(file);
    assert(info.at("tag")=="zh-Hans" && info.at("native")=="中文" && !info.dump().contains("private"));
    assert(pocketxr::catalog::base_asset(plan,file));
    for(int mode=0;mode<8;++mode) {
        auto other=plan;
        auto excluded=file;
        switch(mode) {
            case 0: other.assets_complete=false; break;
            case 1: excluded.sku="extra"; break;
            case 2: excluded.iap_id="12345"; break;
            case 3: excluded.offer_id="12345"; break;
            case 4: excluded.asset_type="store"; break;
            case 5: excluded.required=false; break;
            case 6: excluded.kind="obb"; break;
            case 7: excluded.asset_type="unknown"; break;
        }
        assert(!pocketxr::catalog::base_asset(other,excluded));
    }
    auto primary=parse_json(R"({"data":{"viewer":{"user":{"id":"222222","active_entitlements":{
        "nodes":[{"item":{"id":"123456","platform":"ANDROID_6DOF","name":"Game"}},
                 {"item":{"id":"999999","platform":"OTHER"}}],
        "page_info":{"has_next_page":false}}}}}})");
    auto &list=primary["data"]["viewer"]["user"]["active_entitlements"];
    const auto old=meta::parse_library(primary);
    assert(!old.complete && old.games.size()==1); // previously discarded by JNI
    int pages=0, status=0, second_status=0;
    bool stop_cursor=false;
    meta::Store store("fixture",{},[&](std::string_view url,const http::Fields &fields) -> Json {
        if(url.ends_with("/me")) return Json{{"id","222222"}};
        std::map<std::string,std::string> params(fields.begin(),fields.end());
        if(params.contains("doc_id")) {
            if(status) throw meta::RequestError(status,"Fixture error");
            return primary;
        }
        ++pages;
        if(second_status) throw meta::RequestError(second_status,"Network unavailable");
        auto cursor=parse_json(params.at("variables")).at("cursorID");
        auto result=parse_json(R"({"data":{"entitlements":{"active_android_entitlements":{
            "edges":[{"node":{"item":{"id":"123456","name":"Game","platform":"ANDROID_6DOF","package_name":"com.example.game"}}}],
            "page_info":{"has_next_page":true,"end_cursor":"second"}}}}})");
        auto &page=result["data"]["entitlements"]["active_android_entitlements"];
        if(!cursor.is_null()) {
            assert(cursor=="second");
            page["page_info"]["has_next_page"]=stop_cursor;
            page["edges"][0]["node"]["item"]["id"]="567890";
            page["edges"][0]["node"]["item"]["allowed_play_time"]=1800;
            page["edges"][0]["node"]["grant_reason"]="TRIAL_OFFER";
        }
        return result;
    });
    auto recovered=pocketxr::catalog::read(store);
    assert(pages==2 && recovered.complete && recovered.games.size()==2);
    assert(recovered.games[1].trial_seconds==1800);
    list.erase("page_info");
    assert(pocketxr::catalog::read(store).complete);
    stop_cursor=true;
    auto partial=pocketxr::catalog::read(store);
    assert(!partial.complete && partial.games.size()==2 && partial.games.back().trial_seconds==1800);
    stop_cursor=false;
    list["nodes"].push_back(nullptr);
    assert(pocketxr::catalog::read(store).complete);
    for(int http:{200,400,404,422,500}) {
        status=http;
        assert(pocketxr::catalog::read(store).complete);
    }
    for(int http:{401,403,429}) {
        pages=0;
        status=http;
        try { pocketxr::catalog::read(store); assert(false); }
        catch(const meta::RequestError &e) { assert(e.status==http && pages==0); }
    }
    status=0;
    list["nodes"].erase(2);
    second_status=503;
    auto usable=pocketxr::catalog::read(store);
    assert(!usable.complete && usable.games.size()==1);
    second_status=403;
    try { pocketxr::catalog::read(store); assert(false); }
    catch(const meta::RequestError &e) { assert(e.status==403); }
    second_status=0;
    list["nodes"].erase(1);
    list["page_info"]={{"has_next_page",false}};
    auto full=pocketxr::catalog::read(store);
    assert(full.complete && full.games.size()==1 && full.games[0].package=="com.example.game");
    std::cout<<"Quest library pagination, mixed platforms, trials, failures and partial fallback passed\n";
}
