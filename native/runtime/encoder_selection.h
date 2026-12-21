// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "video_codec.h"

namespace pocketxr {
VideoEncoder select_encoder(int width,int height,int preference,int wivrn_decoders);
}
