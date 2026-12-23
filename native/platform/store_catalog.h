// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "common/meta/store.h"
#include <unordered_map>
#include <string_view>

namespace pocketxr::catalog {
using namespace venture;

// A reduced catalog cannot distinguish required files from paid content.
inline bool base_asset(const meta::Plan &plan,const meta::File &file) {
    return plan.assets_complete && file.kind=="asset" && file.base() && file.offer_id.empty() &&
        (file.asset_type.empty() || file.asset_type=="default" || file.asset_type=="language_pack") &&
        !file.name.ends_with(".apk");
}

// Only these fields accompany a verified, required asset into the SDK.
inline Json asset_info(const meta::File &file) {
    return {{"type",file.asset_type.empty() ? (file.language_tag.empty()?"default":"language_pack") : file.asset_type},
            {"metadata",file.metadata},{"tag",file.language_tag},{"english",file.language_english_name},
            {"native",file.language_native_name}};
}

inline bool auth_failure(std::string_view message) {
    return message.contains("code 190") || message.contains("OAuthException") ||
           message.contains("HTTP 401") || message.contains("HTTP 403");
}
inline bool limited(std::string_view message) {
    return message.contains("limiting requests") || message.contains("HTTP 429");
}

// A display list never authorizes an install. The download path still calls
// Store::owned_plan for the exact account, app, build and file.
inline meta::Snapshot read(const meta::Store &store) {
    meta::Snapshot primary;
    try {
        primary=meta::parse_library(store.query("4850747515044496"));
    } catch(const meta::RequestError &e) {
        // A persisted query may no longer be available even with HTTP 200.
        if (auth_failure(e.what()) || limited(e.what()) || e.status==401 ||
            e.status==403 || e.status==429) throw;
        if (e.status!=200 && e.status!=400 && e.status!=404 && e.status!=422 &&
            !(e.status>=500 && e.status<600)) throw;
    } catch(const std::runtime_error &e) {
        const std::string_view reason=e.what();
        if (!reason.contains("invalid list") && !reason.contains("incomplete list") &&
            !reason.contains("incomplete entitlements") && !reason.contains("invalid pagination")) throw;
    }

    // Venture already requests this list for trial status. Reuse the entire
    // result when the first list has unknown platforms or missing pagination.
    meta::Snapshot pages;
    try {
        pages=store.paged_library();
    } catch(const meta::RequestError &e) {
        if (auth_failure(e.what()) || limited(e.what()) || e.status==401 || e.status==403 ||
            e.status==429 || (!primary.complete && primary.games.empty())) throw;
        return primary;
    } catch(const std::runtime_error &) {
        // Preserve a usable primary response if the optional grant lookup failed.
        if (!primary.complete && primary.games.empty()) throw;
        return primary;
    }
    if (!primary.account_id.empty() && primary.account_id!=pages.account_id)
        throw std::runtime_error("Quest account changed. Sign in again.");
    if (!primary.complete && pages.complete && (!pages.games.empty() || primary.games.empty())) return pages;
    if (primary.games.empty() && !pages.games.empty()) return pages;
    std::unordered_map<std::string_view,const meta::Game *> by_id;
    for (const auto &entry:pages.games) by_id.emplace(entry.id,&entry);
    for (auto &game:primary.games) {
        auto found=by_id.find(game.id);
        if (found==by_id.end()) continue;
        auto other=found->second;
        by_id.erase(found);
        game.trial_seconds=other->trial_seconds;
        game.trial_expires=other->trial_expires;
        if (game.package.empty()) game.package=other->package;
        if (game.live_version_code.empty()) game.live_version_code=other->live_version_code;
        if (game.image.empty()) game.image=other->image;
    }
    if (!primary.complete) {
        for (const auto &entry:pages.games)
            if (by_id.contains(entry.id)) primary.games.push_back(entry);
    }
    primary.trials_known=pages.complete;
    return primary;
}
}
