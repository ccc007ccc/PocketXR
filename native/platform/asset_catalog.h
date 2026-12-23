// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "platform_rpc.h"
#include <filesystem>
#include <set>

namespace pocketxr::assets {
using venture::Json;
namespace sdk=venture::ovrplatform;
namespace fs=std::filesystem;
inline constexpr std::size_t max_files=2048, max_bytes=2*1024*1024;

inline bool valid_offset(const Json &offset) {
    return offset.is_number_unsigned() && offset.get<std::uint64_t>()<max_files;
}

// The controller reads a private installation record only after verifying the
// caller and current entitlement. An absent catalog differs from an empty one.
inline Json page(std::string_view saved,std::size_t offset) {
    auto incomplete=[] { return rpc::encode_error(sdk::failure(sdk::ErrorCode::incomplete)); };
    if(saved.empty() || saved.size()>max_bytes) return incomplete();
    const auto files=venture::parse_json(saved);
    if(!files.is_array() || files.size()>max_files) return incomplete();
    if(offset && offset>=files.size()) return rpc::encode_error(sdk::failure(sdk::ErrorCode::invalid_argument));
    // Leave headroom for UTF-16 Binder strings and the response envelope.
    Json rows=Json::array();
    std::size_t bytes=0;
    for(auto i=offset;i<files.size();++i) {
        bytes+=files[i].dump().size()+1;
        if(bytes>128*1024) {
            if(rows.empty()) return incomplete();
            break;
        }
        rows.push_back(files[i]);
    }
    return {{"error",0},{"offset",offset},{"total",files.size()},{"files",std::move(rows)}};
}

// Revalidate access on every request. A registration revision saves repeated
// catalog transfers while games poll individual files. It grants no access.
template<class Load>
Json response(const Json &query,const std::string &revision,Load load) {
    if(revision.empty()) return rpc::encode_error(sdk::failure(sdk::ErrorCode::incomplete));
    const auto offset=query.at("offset").get<std::size_t>();
    if(offset==0 && venture::field(query,"known")==revision)
        return {{"error",0},{"unchanged",true},{"revision",revision}};
    auto result=page(load(),offset);
    if(result.at("error")==0) result["revision"]=revision;
    return result;
}

struct Asset {
    sdk::Id id;
    std::uint64_t size;
    std::string name,type,metadata,tag,english,native;
};

// Only the game knows its Android OBB directory. Never take a directory,
// relative path or installed status from a caller or the controller.
inline Asset decode(const Json &row) {
    const auto text=[&](const char *key) {
        auto value=row.at(key).get<std::string>();
        rpc::require(value.find('\0')==value.npos);
        return value;
    };
    rpc::require(sdk::valid_id(text("id")));
    Asset file{venture::number(row,"id"),rpc::integer<std::uint64_t>(row.at("size")),text("name"),
               text("type"),text("metadata"),text("tag"),text("english"),text("native")};
    constexpr std::string_view first="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    rpc::require(file.size && file.size<=(1ULL<<40) && !file.name.empty() && file.name.size()<=255 &&
        first.contains(file.name.front()) && file.name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")==file.name.npos &&
        (file.type=="default" || file.type=="language_pack"));
    return file;
}

inline std::string language(std::string tag,bool primary=false) {
    if(primary) tag=tag.substr(0,tag.find_first_of("-_"));
    for(char &c:tag) {
        if(c=='_') c='-';
        if(c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
    }
    return tag;
}

struct Catalog {
    std::string revision;
    std::vector<Asset> files;
    std::size_t total=0,bytes=0;
    std::set<sdk::Id> ids;
    std::set<std::string> names;

    bool append(const Json &reply) {
        const auto key=reply.at("revision").get<std::string>();
        rpc::require(!key.empty() && key.size()<=64 && (revision.empty() || key==revision));
        revision=key;
        const auto &rows=reply.at("files");
        const auto count=rpc::integer<std::size_t>(reply.at("total"));
        rpc::require(rows.is_array() && count<=max_files && (files.empty() || total==count) &&
            rpc::integer<std::size_t>(reply.at("offset"))==files.size() &&
            files.size()+rows.size()<=count && (!rows.empty() || count==0));
        total=count;
        for(const auto &row:rows) {
            bytes+=row.dump().size();
            rpc::require(bytes<=max_bytes);
            auto file=decode(row);
            rpc::require(ids.insert(file.id).second && names.insert(file.name).second);
            files.push_back(std::move(file));
        }
        return files.size()<total;
    }
};

inline bool installed(const Asset &file,const fs::path &root) {
    std::error_code ec;
    const auto path=root/file.name;
    return fs::is_regular_file(fs::symlink_status(path,ec)) && !ec && fs::file_size(path,ec)==file.size && !ec;
}
inline sdk::Model details(const Asset &file,const fs::path &root) {
    sdk::Model result{"AssetDetails",{{"AssetId",file.id},{"AssetType",file.type},
        {"DownloadStatus",std::string(installed(file,root)?"installed":"available")},
        {"Filepath",(root/file.name).string()},{"IapStatus",std::string("free")},{"Metadata",file.metadata}}};
    if(!file.tag.empty()) result.fields["Language"]=std::make_shared<const sdk::Model>(
        sdk::Model{"LanguagePackInfo",{{"Tag",file.tag},{"EnglishName",file.english},{"NativeName",file.native}}});
    return result;
}

// Register the complete asset request family even while the phone-side
// controller does not expose the asynchronous launcher queue.  Returning a
// stable SDK error is safer than leaving an entry point unregistered, which
// would make the HLE layer return a null handle with no result model.
inline constexpr std::string_view reads[]={
    "ovr_AssetFile_GetList","ovr_AssetFile_Status","ovr_AssetFile_StatusById",
    "ovr_AssetFile_StatusByName","ovr_AssetFile_Download","ovr_AssetFile_DownloadById",
    "ovr_AssetFile_DownloadByName","ovr_AssetFile_DownloadCancel",
    "ovr_AssetFile_DownloadCancelById","ovr_AssetFile_DownloadCancelByName",
    "ovr_AssetFile_Delete","ovr_AssetFile_DeleteById","ovr_AssetFile_DeleteByName",
    "ovr_LanguagePack_GetCurrent","ovr_LanguagePack_SetCurrent"};
inline constexpr std::string_view implemented_reads[]={
    "ovr_AssetFile_GetList","ovr_AssetFile_Status","ovr_AssetFile_StatusById",
    "ovr_AssetFile_StatusByName","ovr_LanguagePack_GetCurrent"};

inline constexpr std::string_view model_for(std::string_view name) {
    if(name=="ovr_AssetFile_GetList") return "AssetDetailsArray";
    if(name.contains("Status") || name=="ovr_LanguagePack_GetCurrent") return "AssetDetails";
    if(name.contains("DownloadCancel")) return "AssetFileDownloadCancelResult";
    if(name.contains("Delete")) return "AssetFileDeleteResult";
    return "AssetFileDownloadResult";
}

inline sdk::Result read(const std::vector<Asset> &files,const fs::path &root,std::string_view name,
                        const sdk::RequestArgs &args,std::string_view locale) {
    using enum sdk::ErrorCode;
    if(args.error) return {args.error};
    if(std::ranges::find(reads,name)==std::end(reads) ||
       std::ranges::find(implemented_reads,name)==std::end(implemented_reads))
        return {sdk::failure(unsupported)};
    const bool list=name=="ovr_AssetFile_GetList", current=name=="ovr_LanguagePack_GetCurrent";
    if(args.values.size()!=(list || current ? 0u : 1u)) return {sdk::failure(invalid_argument)};
    std::error_code ec;
    if(!root.is_absolute() || !fs::is_directory(fs::symlink_status(root,ec)) || ec)
        return {sdk::failure(unavailable)};
    if(list) {
        sdk::Model array{"AssetDetailsArray"};
        for(const auto &file:files) array.elements.push_back(details(file,root));
        return {{},{},{},std::move(array)};
    }
    auto match=files.end();
    if(current) {
        // Venture matches an exact language tag first, then the primary language.
        for(bool primary:{false,true}) {
            auto want=language(std::string(locale),primary);
            if(want.empty()) break;
            match=std::ranges::find_if(files,[&](const Asset &f){return language(f.tag,primary)==want;});
            if(match!=files.end()) break;
        }
    } else if(name.ends_with("ByName")) {
        auto value=std::get_if<std::string>(&args.values.front());
        if(!value) return {sdk::failure(invalid_argument)};
        match=std::ranges::find(files,*value,&Asset::name);
    } else {
        auto value=std::get_if<sdk::Id>(&args.values.front());
        if(!value) return {sdk::failure(invalid_argument)};
        match=std::ranges::find(files,*value,&Asset::id);
    }
    if(match==files.end()) return {sdk::failure(not_entitled)};
    if(current && !installed(*match,root)) return {sdk::failure(unavailable)};
    return {{},{},{},details(*match,root)};
}
} // namespace pocketxr::assets
