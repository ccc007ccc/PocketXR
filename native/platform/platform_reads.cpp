// SPDX-License-Identifier: GPL-3.0-or-later
// The pinned implementation normally registers the parsed handlers on a
// headset Session. Keep the same parsers in the phone process, beside the
// verified provider. No Graph endpoint or response is exposed to the game.
#include "platform_rpc.h"
#include "hle/ovrplatform/social.h"
#include "hle/ovrplatform/progression.cpp"

namespace pocketxr::rpc {
sdk::Result dispatch_read(sdk::Provider &provider, const Read &read, const sdk::RequestArgs &args) {
    switch (read.route) {
        case Route::identity: return provider.service(read.name,args,{});
        case Route::social: return sdk::social_request(provider,read.name,args,{});
        case Route::progression:
            for (const auto &op : sdk::operations) {
                if (op.name == read.name)
                    return sdk::execute(provider, op, args, {.leaderboard_writes=false, .achievement_writes=false}, {});
            }
    }
    return {sdk::failure(sdk::ErrorCode::unsupported)};
}
}
