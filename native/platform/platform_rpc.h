// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// One protocol for the native SDK and Horizon. The controller selects the
// operation and its argument types from a local table. No raw HTTP requests,
// request headers, user-supplied endpoints or native pointers cross Binder.
#include <algorithm>
#include <atomic>
#include <deque>
#include <limits>
#include <stdexcept>
#include "common/json.h"
#include "hle/ovrplatform/identity_iap.h"

namespace pocketxr::rpc {
using venture::Json;
namespace sdk = venture::ovrplatform;

enum class Route { identity, social, progression };
struct Read { std::string_view name, model; Route route; };
inline constexpr Read reads[] = {
    {"ovr_UserAgeCategory_Get", "UserAccountAgeCategory", Route::identity},
    {"ovr_User_Get", "User", Route::identity},
    {"ovr_User_GetOrgScopedID", "OrgScopedID", Route::identity},
    {"ovr_IAP_GetProductsBySKU", "ProductArray", Route::identity},
    {"ovr_IAP_GetNextProductArrayPage", "ProductArray", Route::identity},
    {"ovr_IAP_GetViewerPurchases", "PurchaseArray", Route::identity},
    {"ovr_IAP_GetNextPurchaseArrayPage", "PurchaseArray", Route::identity},
    {"ovr_IAP_GetViewerPurchasesDurableCache", "PurchaseArray", Route::identity},
    {"ovr_User_GetLoggedInUserFriends", "UserArray", Route::social},
    {"ovr_User_GetNextUserArrayPage", "UserArray", Route::social},
    {"ovr_RichPresence_GetDestinations", "DestinationArray", Route::social},
    {"ovr_RichPresence_GetNextDestinationArrayPage", "DestinationArray", Route::social},
    {"ovr_GroupPresence_GetInvitableUsers", "UserArray", Route::social},
    {"ovr_Leaderboard_GetEntries", "LeaderboardEntryArray", Route::progression},
    {"ovr_Leaderboard_GetEntriesAfterRank", "LeaderboardEntryArray", Route::progression},
    {"ovr_Leaderboard_GetEntriesByIds", "LeaderboardEntryArray", Route::progression},
    {"ovr_Leaderboard_GetNextEntries", "LeaderboardEntryArray", Route::progression},
    {"ovr_Leaderboard_GetPreviousEntries", "LeaderboardEntryArray", Route::progression},
    {"ovr_Achievements_GetAllDefinitions", "AchievementDefinitionArray", Route::progression},
    {"ovr_Achievements_GetDefinitionsByName", "AchievementDefinitionArray", Route::progression},
    {"ovr_Achievements_GetNextAchievementDefinitionArrayPage", "AchievementDefinitionArray", Route::progression},
    {"ovr_Achievements_GetAllProgress", "AchievementProgressArray", Route::progression},
    {"ovr_Achievements_GetProgressByName", "AchievementProgressArray", Route::progression},
    {"ovr_Achievements_GetNextAchievementProgressArrayPage", "AchievementProgressArray", Route::progression},
};
inline const Read *lookup(std::string_view name) {
    for (const auto &r : reads) if (r.name == name) return &r;
    return nullptr;
}
// Implemented only on the controller, after caller and entitlement checks.
sdk::Result dispatch_read(sdk::Provider &provider, const Read &read, const sdk::RequestArgs &args);
inline void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid Platform SDK data");
}
// Paging URLs can carry private data. Keep them in the controller, scoped
// to the verified application, account and result type. Only return handles.
class Pages {
    struct Cursor { std::string handle, model, url; bool previous; };
    std::deque<Cursor> cursors;
public:
    std::string save(std::string_view model, const std::string &url, bool previous) {
        if (url.empty()) return {};
        require(url.size() <= 8192 && sdk::valid_next_page_url(url));
        static std::atomic<std::uint64_t> next{1};
        if (cursors.size() >= 64) cursors.pop_front();
        cursors.push_back({"px-" + std::to_string(next++), std::string(model), url, previous});
        return cursors.back().handle;
    }
    std::string resolve(std::string_view model, const std::string &handle, bool previous) const {
        for (const auto &entry : cursors)
            if (entry.handle == handle && entry.model == model && entry.previous == previous) return entry.url;
        throw std::invalid_argument("Unknown Platform SDK cursor");
    }
};

template<class T> T integer(const Json &v) {
    require(v.is_number_integer());
    if (v.is_number_unsigned()) {
        auto n = v.get<std::uint64_t>();
        require(n <= static_cast<std::uint64_t>(std::numeric_limits<T>::max()));
        return static_cast<T>(n);
    }
    auto n = v.get<std::int64_t>();
    require(std::in_range<T>(n));
    return static_cast<T>(n);
}
inline Json encode_error(const sdk::Error &value) {
    return Json{{"error",static_cast<int>(value.code)}, {"sdk_error",value.sdk_code()},
                {"http_status",value.http_status}};
}
inline sdk::Error decode_error(const Json &reply) {
    try {
        const auto code=integer<int>(reply.at("error"));
        require(code==0 || (code>=-20009 && code<=-20000));
        auto result=sdk::failure(static_cast<sdk::ErrorCode>(code));
        if (reply.contains("sdk_error")) {
            const auto service=integer<int>(reply.at("sdk_error"));
            if (service>0 && result) result.service_code=service;
        }
        if (reply.contains("http_status")) {
            const auto status=integer<int>(reply.at("http_status"));
            require(status==0 || (status>=100 && status<=599));
            result.http_status=status;
        }
        return result;
    } catch (...) { return sdk::failure(sdk::ErrorCode::invalid_response); }
}
inline Json encode_args(const Read &read, const sdk::RequestArgs &args) {
    Json out = Json::array();
    for (const auto &arg : args.values) {
        std::visit([&](const auto &v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T,sdk::EnumValue>) out.push_back(v.value);
            else if constexpr (std::is_same_v<T,sdk::OptionsSnapshot>) out.push_back(v.fields);
            else if constexpr (std::is_same_v<T,sdk::PageSnapshot>) out.push_back(Json::array({v.next_url,v.previous_url}));
            else if constexpr (std::is_same_v<T,sdk::Blob>) require(false);
            else out.push_back(v);
        },arg);
    }
    // Venture skips null SKU pointers when reading the native array but keeps
    // its original count. Send the compacted list with an exact wire count.
    if (read.name=="ovr_IAP_GetProductsBySKU") {
        require(out.size()==2 && out[0].is_array());
        const auto count=integer<std::uint32_t>(out[1]);
        require(count>=out[0].size() && count<=4096);
        out[1]=out[0].size();
    }
    return out;
}
inline sdk::RequestArgs decode_args(const Read &read, const Json &args, const Pages &pages) {
    using namespace venture::ovrplatform;
    auto specs = request_argument_specs();
    auto spec = std::ranges::find_if(specs,[&](const auto &s){return s.name == read.name;});
    require(spec != specs.end() && args.is_array() && args.size() == spec->arguments.size());
    RequestArgs result;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto &v = args[i];
        const auto &desc = spec->arguments[i];
        auto &values = result.values;
        switch (desc.kind) {
        case ArgKind::string: values.emplace_back(v.get<std::string>()); break;
        case ArgKind::id: values.emplace_back(integer<Id>(v)); break;
        case ArgKind::i32: values.emplace_back(integer<std::int32_t>(v)); break;
        case ArgKind::u32: values.emplace_back(integer<std::uint32_t>(v)); break;
        case ArgKind::enumeration: values.emplace_back(EnumValue{integer<std::int32_t>(v)}); break;
        case ArgKind::options: {
            OptionsSnapshot options{std::string(desc.tag),{}};
            require(v.is_object() && v.size() <= 1 && (v.empty() || v.contains("SuggestedUsers")));
            v.get_to(options.fields);
            values.emplace_back(std::move(options));
            break;
        }
        case ArgKind::id_array:
        case ArgKind::string_array: {
            require(v.is_array() && v.size() <= 4096 && desc.count_index >= 0 &&
                    integer<std::uint32_t>(args.at(desc.count_index)) == v.size());
            if (desc.kind == ArgKind::string_array) values.emplace_back(v.get<std::vector<std::string>>());
            else {
                std::vector<Id> ids;
                for (const auto &id : v) ids.push_back(integer<Id>(id));
                values.emplace_back(std::move(ids));
            }
            break;
        }
        case ArgKind::model: {
            require(v.is_array() && v.size()==2 && desc.tag == read.model);
            bool prev = read.name == "ovr_Leaderboard_GetPreviousEntries";
            PageSnapshot page{std::string(read.model),{}, {}};
            (prev ? page.previous_url : page.next_url) = pages.resolve(read.model,v.at(prev?1:0).get<std::string>(),prev);
            values.emplace_back(std::move(page));
            break;
        }
        default: require(false);
        }
    }
    return result;
}

// Preserve integer widths, nested models, typed arrays and byte blobs. The
// protocol is local to one version of the controller and its bundled loader.
inline Json encode(const sdk::Model &model, Pages &pages, unsigned depth=0) {
    require(depth < 16);
    Json fields=Json::object(), elements=Json::array();
    for (const auto &[key,value] : model.fields) {
        Json field;
        std::visit([&](const auto &v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T,std::shared_ptr<const sdk::Model>>) {
                if (v) field=encode(*v,pages,depth+1);
            } else if constexpr (std::is_same_v<T,std::string>) {
                field=(key=="NextUrl" || key=="PreviousUrl") ? pages.save(model.kind,v,key=="PreviousUrl") : v;
            } else if constexpr (std::is_same_v<T,sdk::Blob>) {
                field=Json::array();
                for (auto b:v) field.push_back(std::to_integer<unsigned>(b));
            } else field=v;
        },value);
        fields[key]=Json::array({value.index(),std::move(field)});
    }
    for (const auto &item : model.elements) elements.push_back(encode(item,pages,depth+1));
    return Json::array({model.kind,std::move(fields),std::move(elements)});
}
inline sdk::Model decode(const Json &data, unsigned depth=0) {
    require(depth < 16 && data.is_array() && data.size()==3 && data[1].is_object() && data[2].is_array());
    sdk::Model model{data[0].get<std::string>()};
    for (const auto &[key,entry] : data[1].items()) {
        require(entry.is_array() && entry.size()==2);
        auto &out=model.fields[key];
        const auto &v=entry[1];
        switch (integer<unsigned>(entry[0])) {
        case 0: out=integer<std::uint64_t>(v); break;
        case 1: out=integer<std::int64_t>(v); break;
        case 2: out=integer<std::uint32_t>(v); break;
        case 3: out=integer<std::int32_t>(v); break;
        case 4: out=v.get<bool>(); break;
        case 5: out=v.get<float>(); break;
        case 6: out=v.get<double>(); break;
        case 7: out=v.get<std::string>(); break;
        case 8: {
            require(v.is_array());
            sdk::Blob bytes;
            for (const auto &b:v) bytes.push_back(static_cast<std::byte>(integer<unsigned char>(b)));
            out=std::move(bytes);
            break;
        }
        case 9: {
            require(v.is_array());
            std::vector<sdk::Id> ids;
            for (const auto &id:v) ids.push_back(integer<sdk::Id>(id));
            out=std::move(ids);
            break;
        }
        case 10: out=v.is_null()?std::shared_ptr<const sdk::Model>{}:std::make_shared<const sdk::Model>(decode(v,depth+1)); break;
        case 11: out=v.get<std::vector<std::string>>(); break;
        default: require(false);
        }
    }
    for (const auto &item:data[2]) model.elements.push_back(decode(item,depth+1));
    return model;
}
}
