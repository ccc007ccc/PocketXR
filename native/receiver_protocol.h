// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol_version.h"

namespace pocketxr {
// Receiver v1 shares the pinned packet layout. Distinguish it before PIN
// negotiation and keep the two clients' pairing records independent.
inline constexpr uint64_t receiver_version = wivrn::serialization_type_hash<wivrn::protocol>(0x50585201);
static_assert(receiver_version != wivrn::serialization_type_hash<wivrn::protocol>(wivrn::protocol_revision));
}
