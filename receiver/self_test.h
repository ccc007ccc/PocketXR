// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>

static void pocketxr_self_test(XrTime display_time)
{
    wivrn::ui::page_header(_S("Device check"), _S("Local rendering and tracking only. Streaming latency is not measured."));
    ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);
    const auto pose = [display_time](const char * label, xr::spaces space) {
        const auto location = application::locate_controller(application::space(space),
            application::space(xr::spaces::world), display_time);
        if (location) {
            const auto & pos = location->first;
            ImGui::Text("%-10s   X %+.2f    Y %+.2f    Z %+.2f m", label, pos.x, pos.y, pos.z);
        } else {
            ImGui::Text("%s    %s", label, _S("Pose unavailable"));
        }
    };
    pose(_S("Headset"), xr::spaces::view);
    pose(_S("Left grip"), xr::spaces::grip_left);
    pose(_S("Right grip"), xr::spaces::grip_right);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = std::min(320.f, ImGui::GetContentRegionAvail().y - 10.f);
    if (w < 100 || h < 80) return;
    auto * draw = ImGui::GetWindowDrawList();
    constexpr ImU32 bars[] = {IM_COL32_WHITE, IM_COL32(255,220,0,255), IM_COL32(30,233,255,255),
        IM_COL32(0,240,64,255), IM_COL32(255,0,190,255), IM_COL32(255,36,36,255), IM_COL32(30,66,255,255), IM_COL32_BLACK};
    for (int i = 0; i < 8; ++i)
        draw->AddRectFilled({origin.x + w*i/8,origin.y}, {origin.x + w*(i+1)/8,origin.y+h/4}, bars[i]);
    for (int y=0; y<6; ++y)
        for (int x=0; x<24; ++x)
            draw->AddRectFilled({origin.x+w*x/24,origin.y+h*(2+y)/8}, {origin.x+w*(x+1)/24,origin.y+h*(3+y)/8},
                ((x+y)&1) ? IM_COL32(65,75,90,255) : IM_COL32(24,28,40,255));
    const float x = origin.x + w/2 + (w/2-20)*std::sin(ImGui::GetTime()*2.0);
    draw->AddCircleFilled({x,origin.y+h*.625f},16,IM_COL32(80,255,220,255));
    ImGui::Dummy({w,h});
}
