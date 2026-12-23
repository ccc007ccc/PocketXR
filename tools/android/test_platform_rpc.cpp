// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../native/platform/asset_catalog.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <set>
using namespace pocketxr::rpc;
using namespace venture::ovrplatform;

// Keep the real request builders and response parsers. Only the transport and
// the durable purchase cache are fixtures. No vault or account is opened.
struct OfflineProvider final : Provider {
    Error prepare() override { return failure(ErrorCode::unsupported); }
    Result entitlement(std::stop_token) override { return {failure(ErrorCode::unsupported)}; }
    Result service(std::string_view name,const RequestArgs &args,std::stop_token) override {
        if (name=="ovr_IAP_GetViewerPurchasesDurableCache") return {{},{},{},{"PurchaseArray"}};
        auto request=identity_iap_request(name,args);
        assert(request.endpoint!="iap-consume");
        Json body;
        if (request.endpoint=="identity-age") body={{"age_category","AD"}};
        else if (request.endpoint=="identity-user") body={{"id",request.id},{"org_scoped_id","21"}};
        else if (request.endpoint=="iap-products")
            body=Json::parse(R"({"data":[{"sku":"A","type":"DURABLE","current_offer":{"name":"测试","price":{"currency":"USD","amount_in_hundredths":50,"formatted":"0.50"}}}]})");
        else {
            assert(request.endpoint=="iap-purchases");
            body=Json::parse(R"({"data":[{"id":"test-item","grant_time":123,"item":{"sku":"A","type":"DURABLE"}}]})");
        }
        if (name.contains("GetNext")) assert(!request.next_url.empty());
        return {{},{},{},identity_iap_model(name,body)};
    }
    bool unranked=false;
    HttpResponse graph_request(HttpRequest req,std::stop_token) override {
        if (req.endpoint=="social-friends" || req.endpoint=="social-invitable")
            return {200,R"({"data":[{"id":"77","alias":"读者😀"}]})",{}};
        if (req.endpoint=="social-destinations")
            return {200,R"({"data":[{"api_name":"start"}]})",{}};
        if (req.endpoint=="achievement-definitions")
            return {200,R"({"data":[{"api_name":"A","achievement_type":"COUNT","target":"9","bitfield_length":0}]})",{}};
        if (req.endpoint=="achievement-progress")
            return {200,R"({"data":[{"definition":{"api_name":"A"},"count_progress":3,"is_unlocked":false,"unlock_time":0}]})",{}};
        assert(req.endpoint=="leaderboard-entries");
        if (unranked) return {400,R"({"error":{"code":12074,"message":"do not forward"}})",{}};
        return {200,R"({"data":[{"rank":7,"score":"-9223372036854775808","timestamp":30,"extra_data_base64":"AP8=","user":{"id":"77"}}],"summary":{"total_count":"9"}})",{}};
    }
};

template<class Action> void rejected(Action action) {
    try { action(); } catch(const std::exception &) { return; }
    assert(false);
}
static void asset_reads(const std::filesystem::path &root) {
    namespace assets=pocketxr::assets;
    Json row={{"id","123456"},{"size",3},{"name","en.pak"},{"type","language_pack"},
              {"metadata",std::string(67000,'x')},{"tag","en"},{"english","English"},{"native","English"}};
    auto regional=row;
    regional["name"]="us.pak"; regional["id"]="18446744073709551615"; regional["tag"]="en_US";
    const auto saved=Json::array({row,regional}).dump();
    int loads=0;
    auto load=[&] { ++loads; return saved; };
    auto first=assets::response({{"offset",0}},"first",load);
    auto second=assets::response({{"offset",1}},"first",load);
    assert(assets::response({{"offset",0},{"known","first"}},"first",load).at("unchanged")==true);
    assert(loads==2);
    assert(assets::response({{"offset",0},{"known","first"}},"next",load).contains("files") && loads==3);
    assert(assets::valid_offset(Json::parse("0")) && !assets::valid_offset(-1) &&
        !assets::valid_offset(Json::parse("2048")) && !assets::valid_offset(1.5));
    assert(decode_error(assets::page("",0)).code==ErrorCode::incomplete);
    assert(decode_error(assets::page(saved,2)).code==ErrorCode::invalid_argument);
    assert(!decode_error(assets::page("[]",0)));
    assets::Catalog catalog;
    assert(catalog.append(first) && !catalog.append(second));
    assert(catalog.files.size()==2 && catalog.files[1].id==UINT64_MAX);
    for(int mode=0;mode<7;mode++) {
        auto broken=second;
        switch(mode) {
            case 0: broken["files"]=Json::array(); break;
            case 1: broken["files"][0]["id"]="123456"; break;
            case 2: broken["offset"]=0; break;
            case 3: broken["total"]=3; break;
            case 4: broken["files"][0]["type"]="store"; break;
            case 5: broken["files"][0]["name"]="../us.pak"; break;
            case 6: broken["revision"]="next"; break;
        }
        rejected([&]{assets::Catalog c; c.append(first); c.append(broken);});
    }
    std::ofstream(root/"en.pak")<<"abc";
    std::filesystem::create_symlink(root/"en.pak",root/"us.pak");
    auto read=[&](std::string_view name,RequestArgs args={},std::string_view locale="EN-us") {
        return assets::read(catalog.files,root,name,args,locale);
    };
    assert(read("ovr_LanguagePack_GetCurrent").error.code==ErrorCode::unavailable);
    std::filesystem::remove(root/"us.pak");
    std::ofstream(root/"us.pak")<<"123";
    assert(std::get<Id>(read("ovr_LanguagePack_GetCurrent").model.fields.at("AssetId"))==UINT64_MAX);
    assert(std::get<Id>(read("ovr_LanguagePack_GetCurrent",{},"en-GB").model.fields.at("AssetId"))==123456);
    assert(read("ovr_LanguagePack_GetCurrent",{},"fr").error.code==ErrorCode::not_entitled);
    assert(read("ovr_AssetFile_GetList").model.elements.size()==2);
    assert(read("ovr_AssetFile_StatusByName",{{std::string("unknown")}}).error.code==ErrorCode::not_entitled);
    assert(read("ovr_AssetFile_StatusById",{{Id{123456}}}).model.kind=="AssetDetails");
    assert(read("ovr_AssetFile_Status",{{Id{UINT64_MAX}}}).model.kind=="AssetDetails");
    for(auto name:assets::reads) {
        auto result=read(name, name=="ovr_AssetFile_GetList" || name=="ovr_LanguagePack_GetCurrent"
            ? RequestArgs{} : RequestArgs{{Id{123456}}});
        if(std::ranges::find(assets::implemented_reads,name)==std::end(assets::implemented_reads))
            assert(result.error.code==ErrorCode::unsupported);
    }
    assert(read("ovr_AssetFile_DeleteById",{{Id{123456}}}).error.code==ErrorCode::unsupported);
    std::cout<<"Asset pages, file checks, language selection and read-only selectors passed offline\n";
}
int main(int argc,char **argv) {
    assert(argc==2);
    asset_reads(argv[1]);
    OfflineProvider provider;
    Pages pages,other;
    std::set<std::string_view> seen;
    const std::string url="https://graph.oculus.com/v1.20/me/friends?after=example";
    for(auto &read:reads) {
        assert(seen.emplace(read.name).second && lookup(read.name)==&read);
        auto specs=request_argument_specs();
        auto spec=std::ranges::find_if(specs,[&](auto &s){return read.name==s.name;});
        assert(spec!=specs.end());
        RequestArgs original;
        for(const auto &d:spec->arguments) {
            auto &v=original.values;
            switch(d.kind) {
            case ArgKind::id: v.emplace_back(Id{UINT64_MAX}); break;
            case ArgKind::string: v.emplace_back(std::string("测试"));break;
            case ArgKind::enumeration: v.emplace_back(EnumValue{1}); break;
            case ArgKind::u32: v.emplace_back(std::uint32_t{1}); break;
            case ArgKind::i32: v.emplace_back(std::int32_t{1}); break;
            case ArgKind::string_array: v.emplace_back(std::vector<std::string>{"A"}); break;
            case ArgKind::id_array: v.emplace_back(std::vector<Id>{99}); break;
            case ArgKind::options: v.emplace_back(OptionsSnapshot{std::string(d.tag),{{"SuggestedUsers",{"99"}}}});break;
            case ArgKind::model: {
                bool prev=read.name.contains("Previous");
                auto handle=pages.save(read.model,url,prev);
                v.emplace_back(PageSnapshot{std::string(d.tag),prev?"":handle,prev?handle:""});
                break;
            }
            default: assert(false);
            }
        }
        auto wire=Json::parse(encode_args(read,original).dump());
        auto decoded=decode_args(read,wire,pages);
        if(read.name.contains("GetNext") || read.name.contains("GetPrevious")) {
            rejected([&]{decode_args(read,wire,other);});
            auto page=std::get<PageSnapshot>(decoded.values.front());
            assert(page.next_url+page.previous_url==url);
        } else assert(encode_args(read,decoded)==wire);
        auto result=dispatch_read(provider,read,decoded);
        assert(!result.error && result.model.kind==read.model);
        auto payload=encode(result.model,pages);
        auto model=decode(Json::parse(payload.dump()));
        assert(encode(model,pages)==payload);
        if (read.model=="LeaderboardEntryArray") {
            const auto &entry=model.elements.at(0).fields;
            assert(std::get<std::int64_t>(entry.at("Score"))==INT64_MIN);
            assert((std::get<Blob>(entry.at("ExtraData"))==Blob{std::byte{0},std::byte{255}}));
            provider.unranked=true;
            auto error=dispatch_read(provider,read,decoded).error;
            provider.unranked=false;
            auto reply=encode_error(error);
            assert(!reply.contains("message"));
            auto restored=decode_error(Json::parse(reply.dump()));
            assert(restored.code==ErrorCode::unavailable && restored.http_status==400 && restored.sdk_code()==12074);
        }
        wire.push_back(nullptr);
        rejected([&]{decode_args(read,wire,pages);});
    }
    for(auto name:{"ovr_IAP_LaunchCheckoutFlow","ovr_IAP_ConsumePurchase","ovr_GroupPresence_SendInvites",
                   "ovr_Achievements_Unlock","ovr_Leaderboard_WriteEntry",""}) assert(!lookup(name));
    auto invalid=[&](auto name,Json args){rejected([&]{decode_args(*lookup(name),args,pages);});};
    assert(seen.size()==24);
    assert(decode_error(Json{{"error",1ULL<<32}}).code==ErrorCode::invalid_response);
    assert(decode_error(Json{{"error",0},{"http_status",600}}).code==ErrorCode::invalid_response);
    assert(!decode_error(Json{{"error",0}})); // older phone broker
    const auto &products=*lookup("ovr_IAP_GetProductsBySKU");
    RequestArgs sparse{{std::vector<std::string>{"A"},std::int32_t{2}}};
    assert(encode_args(products,sparse)==Json::array({Json::array({"A"}),1}));
    sparse.values[1]=std::int32_t{0};
    rejected([&]{encode_args(products,sparse);});
    invalid("ovr_User_Get",{-1});
    invalid("ovr_IAP_GetProductsBySKU",Json::array({Json::array({"X"}),2}));
    invalid("ovr_GroupPresence_GetInvitableUsers",Json::array({Json{{"Ignored",true}}}));
    invalid("ovr_Leaderboard_GetEntriesByIds",Json::array({"a",1,0,Json::array({-1}),1}));
    invalid("ovr_Leaderboard_GetEntries",Json::array({"a",UINT64_MAX,0,0}));
    invalid("ovr_User_GetNextUserArrayPage",Json::array({Json::array({url,""})}));
    Model model{"UserArray",{{"NextUrl",url},{"PreviousUrl",std::string()}},
        {{"User",{{"ID",UINT64_MAX},{"Alias",std::string("测试😀")},{"N",std::int64_t{-73}},
                  {"Flag",true},{"Ids",std::vector<Id>{17,18}},{"S",std::vector<std::string>{"x"}},
                  {"Blob",Blob{std::byte{0},std::byte{255}}},{"Child",std::make_shared<const Model>(Model{"Inner"})}}}}};
    auto serial=encode(model,pages).dump(-1,' ',true);
    assert(serial.find("graph.oculus.com")==std::string::npos);
    auto saved=decode(Json::parse(serial));
    assert(std::get<Id>(saved.elements[0].fields.at("ID"))==UINT64_MAX);
    auto handle=std::get<std::string>(saved.fields.at("NextUrl"));
    assert(pages.resolve("UserArray",handle,false)==url);
    rejected([&]{pages.resolve("UserArray",handle,true);});
    rejected([&]{pages.resolve("ProductArray",handle,false);});
    saved.fields["NextUrl"]=url;
    Pages fresh;
    auto again=encode(saved,fresh);
    assert(again[2]==Json::parse(serial)[2]);
    again[2][0][1]["Ids"][1][0]=-1;
    rejected([&]{decode(again);});
    for (int i=0;i<64;++i) pages.save("UserArray",url,false);
    rejected([&]{pages.resolve("UserArray",handle,false);});
    std::cout<<seen.size()<<" Platform reads, parsers, scoped paging and numeric errors passed offline\n";
}
