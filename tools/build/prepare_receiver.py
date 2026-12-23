#!/usr/bin/env python3
"""Prepare the PocketXR Quest fork without modifying the shared WiVRn checkout."""
from pathlib import Path
import json, re, subprocess, shutil

root = Path(__file__).resolve().parents[2]
base = root/'.cache/receiver'
src = base/'src'
upstream = root/'.cache/deps/wivrn'
revision = json.loads((root/'third_party/sources.json').read_text())['wivrn']['revision']
if subprocess.check_output(['git','-C',upstream,'rev-parse','HEAD'],text=True).strip()!=revision:
    raise SystemExit('Incorrect WiVRn revision')
if not (src/'.revision').exists() or (src/'.revision').read_text()!=revision:
    if src.exists(): shutil.rmtree(src)
    src.mkdir(parents=True)
    with subprocess.Popen(['git','-C',upstream,'archive',revision],stdout=subprocess.PIPE) as archive:
        subprocess.run(['tar','-x','-C',src],stdin=archive.stdout,check=True)
        if archive.wait(): raise SystemExit('WiVRn archive failed')
    (src/'.revision').write_text(revision)

def write(path,content):
    out=src/path
    if not out.exists() or out.read_bytes()!=content.encode():
        out.write_text(content)

def patch(path,*changes):
    text=(upstream/path).read_text()
    for old,new in changes:
        if old not in text: raise RuntimeError(f'{path}: cannot locate {old}')
        text=text.replace(old,new)
    write(path,text)

cmake=(upstream/'CMakeLists.txt').read_text()
def local_url(match):
    name,url=match.group(2),match.group(3)
    if name=='libktx': return match[0]
    return match[1]+'"'+str(base/'archives'/(name+'-'+url.split('/')[-1]))+'"'
cmake=re.sub(r'(FetchContent_Declare\((\S+)\s+EXCLUDE_FROM_ALL SYSTEM URL )(https://\S+)',local_url,cmake)
cmake=cmake.replace('include(AndroidNdkModules)\n    android_ndk_import_module_native_app_glue()', '''set(glue "${ANDROID_NDK}/sources/android/native_app_glue")
    add_library(native_app_glue STATIC "${glue}/android_native_app_glue.c")
    target_include_directories(native_app_glue PUBLIC "${glue}")''')
write('CMakeLists.txt',cmake)
write('cmake/android/FindOpenSSL.cmake',(root/'receiver/FindOpenSSL.cmake').read_text())
write('common/receiver_protocol.h',(root/'native/receiver_protocol.h').read_text())
for logo in ('wivrn','wivrn-pride','wivrn-christmas'):
    write('images/'+logo+'.svg',(root/'receiver/logo.svg').read_text())
for path in ('client/wivrn_client.cpp','client/scenes/lobby.cpp'):
    patch(path,('#include "protocol_version.h"','#include "receiver_protocol.h"'),('wivrn::protocol_version','pocketxr::receiver_version'),
          *([('\t\t\tspdlog::info("Using pin \\"{}\\"", pin);','')] if path.endswith('wivrn_client.cpp') else []))
patch('client/application.cpp',('scheme == "wivrn','scheme == "pocketxr'),
      ('XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,', 'XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,\n\t        XR_FB_COLOR_SPACE_EXTENSION_NAME,'),
      ('\tspaces[size_t(xr::spaces::view)] = xr_session.create_reference_space(XR_REFERENCE_SPACE_TYPE_VIEW);',
       '''\t// The decoded SDR stream uses Rec.709 primaries. Leave the headset
\t// default in place on runtimes without the optional color space.
\tif (xr_instance.has_extension(XR_FB_COLOR_SPACE_EXTENSION_NAME))
\t{
\t\tauto set_color = xr_instance.get_proc<PFN_xrSetColorSpaceFB>("xrSetColorSpaceFB");
\t\tif (XR_FAILED(set_color(xr_session, XR_COLOR_SPACE_REC709_FB)))
\t\t\tspdlog::warn("Headset declined Rec.709, retaining default color space");
\t\telse
\t\t\tspdlog::info("Headset color space: Rec.709");
\t}

\tspaces[size_t(xr::spaces::view)] = xr_session.create_reference_space(XR_REFERENCE_SPACE_TYPE_VIEW);'''),
      ('application::instance().set_server_uri(data_string);','try { application::instance().set_server_uri(data_string); } catch (const std::exception &) { spdlog::warn("Invalid PocketXR intent"); }'),
      ('spdlog::info("Received intent {}", (std::string)data_string);',''),
      ('spdlog::info("Started with intent {}", (std::string)data_string);',''))
patch('AndroidManifest.xml',('android:scheme="wivrn','android:scheme="pocketxr'),
      ('android:allowBackup="false"', 'android:allowBackup="false" android:fullBackupContent="false" android:dataExtractionRules="@xml/data_extraction_rules"'),
      ('@mipmap/ic_wivrn_launcher','@drawable/ic_pocketxr'))
patch('client/main.cpp',
      ('Starting WiVRn version {} ({})','Starting PocketXR Receiver (WiVRn {}) ({})'),
      ('Starting WiVRn version {}','Starting PocketXR Receiver (WiVRn {})'),
      ('info.name = "WiVRn";','info.name = "PocketXR Receiver";'),
      ('android_logger_mt("WiVRn", "WiVRn")','android_logger_mt("PocketXR", "PocketXR")'),
      ('stdout_color_mt("WiVRn")','stdout_color_mt("PocketXR")'))

write('client/scenes/self_test.h',(root/'receiver/self_test.h').read_text())
patch('client/scenes/lobby.h', ('\n\t\tserver_list,','\n\t\tserver_list,\n\t\tself_test,'))
labels={
    'Input the PIN displayed on the dashboard': ('Enter the pairing code shown on your phone','输入手机上显示的配对码'),
    'Computers': ('Phones','手机'),
    'My gaming PC': ('My phone','我的手机'),
    'Pick a PC running the WiVRn server to stream from.': ('Start a game in PocketXR on your phone.','请在手机 PocketXR 中启动游戏。'),
    'Start a WiVRn server on your local network.': ('Add the address shown on your phone. Use the same Wi-Fi.','请连接同一 Wi-Fi，添加手机上显示的地址。'),
    'Add server': ('Add phone','添加手机'), 'Edit server': ('Edit phone','编辑手机'),
    'Delete server': ('Remove phone','移除手机'),
    'Remove \\"{}\\" from your saved computers?': ('Remove \\"{}\\" from your saved phones?','从已保存的手机中移除「{}」吗？'),
    'Welcome to WiVRn': ('Welcome to PocketXR','欢迎使用 PocketXR'),
    'Open-source components bundled with WiVRn.': ('Open-source components bundled with PocketXR.','PocketXR 集成的开源组件。'),
}
patch('client/scenes/lobby_gui.cpp',
      ('using namespace std::chrono_literals;', 'using namespace std::chrono_literals;\n#include "self_test.h"'),
      ('case tab::server_list:', 'case tab::self_test:\n\t\t\t\tpocketxr_self_test(predicted_display_time);\n\t\t\t\tbreak;\n\t\t\tcase tab::server_list:'),
      ('if (wivrn::ui::nav_item(ICON_FA_IMAGE, _cS("tab label", "Video")',
       'if (wivrn::ui::nav_item(ICON_FA_EYE, _S("Device check"), current_tab == tab::self_test))\n\t\t\t\tcurrent_tab = tab::self_test;\n\t\t\tif (wivrn::ui::nav_item(ICON_FA_IMAGE, _cS("tab label", "Video")'),
      ('std::string("WiVRn ")', 'std::string("PocketXR Receiver · WiVRn ")'),
      *((f'"{old}"',f'"{new}"') for old,(new,_) in labels.items()))
# The phone owns encoding, display cadence and launching games. Keep OpenXR
# post-processing and tracking local. Do not load legacy sender overrides.
def between(text, start, end, replacement=''):
    i=text.index(start)
    return text[:i]+replacement+text[text.index(end,i+len(start)):]

config=(upstream/'client/configuration.cpp').read_text()
for key in ('resolution_scale','bitrate_bps','fps_divider','stream_scale','codec','bit_depth',
            'preferred_refresh_rate','minimum_refresh_rate','override_foveation_enable',
            'forward_mouse','forward_keyboard','forward_gamepad','emulated_gamepad'):
    config,n=re.subn(r'^.*scalar\("'+key+r'",.*\n','',config,flags=re.M)
    if n!=1: raise ValueError(key)
config=config.replace("bool configuration::check_feature(feature f) const\n{",
                      """bool configuration::check_feature(feature f) const
{
    if (f == feature::eye_gaze || f == feature::face_tracking || f == feature::body_tracking) return false;""")
write('client/configuration.cpp',config)
lobby=(src/'client/scenes/lobby_gui.cpp').read_text()
for tab in ('video','streaming','devices'):
    lobby,n=re.subn(r'^.*nav_item.*current_tab == tab::'+tab+r'\)\)\n.*\n','',lobby,flags=re.M)
    if n!=1: raise ValueError(tab)
lobby=between(lobby,'if (next_scene->apps.draw_gui','next_scene->exit();',"""
    ImGui::SetCursorPos({50, 60});
    ImGui::TextWrapped("%s", _S("Waiting for video. Start or resume the game on your phone."));
    ImGui::SetCursorPos({50, 150});
    if (wivrn::ui::button(ICON_FA_DOOR_OPEN, _("Disconnect"), wivrn::ui::button_style::secondary, {400, 82}))
    {
        """)
lobby=between(lobby,'item{\n\t                .f = feature::eye_gaze,','\n\t};')
lobby=between(lobby,'if (application::get_eye_gaze_supported())','if (auto bat = wivrn::gui::battery_status_indicator')
write('client/scenes/lobby_gui.cpp',lobby)
gui=(upstream/'client/scenes/gui_settings.cpp').read_text()
# Keep the confirmation attached to the System page that opens it.
modal=gui[gui.index('if (wivrn::ui::confirm_modal('):gui.index('\n}\n\nvoid settings_post_processing')]
gui=between(gui,'void settings_video(', 'void settings_post_processing(', """
void settings_video(const settings_context &) {}
void settings_streaming(const settings_context &) {}
""")
gui=between(gui,'void settings_devices(', 'bool settings_tracking(', 'void settings_devices(const settings_context &) {}\n')
gui=between(gui,'if (application::get_eye_gaze_supported())','render_settings(ctx, "##tracking"',
            'ui::page_header(_cS("page header title", "Tracking"), _S("Hand tracking, posture and height."));\n\t')
gui=gui.replace('return changed;\n}\n\nvoid settings_system','return false;\n}\n\nvoid settings_system')
gui=between(gui,'list.push_back({\n\t        .id = "##extended"','if (ctx.instance.has_extension(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME))')
gui=gui.replace('ImGui::OpenPopup("confirm disable in stream gui");','ImGui::OpenPopup("confirm disable in stream gui");\n\t'+modal)
write('client/scenes/gui_settings.cpp',gui.replace('to the PC','to the phone'))
menu=(upstream/'client/scenes/stream_gui.cpp').read_text().replace('display the WiVRn window','display the PocketXR window')
menu=between(menu,'static void send_settings_changed_packet(', 'void scenes::stream::gui_settings(')
menu=between(menu,'.on_streaming_changed =','\n\t};')
menu=between(menu,'if (wivrn::gui::settings_tracking(ctx))','break;','wivrn::gui::settings_tracking(ctx);\n\t\t\t')
menu=between(menu,'void scenes::stream::gui_bitrate_settings(', 'void scenes::stream::gui_toasts()',
             'void scenes::stream::gui_foveation_settings(float) { next_gui_status = stream_tab::stats; }\n')
menu=between(menu,'if (wivrn::ui::nav_item(ICON_FA_LIST,','if (wivrn::ui::nav_item(ICON_FA_COMPUTER,')
menu=between(menu,'ImGui::TextWrapped("%s", _S("The following applications','ImGui::PopStyleColor();')
menu=between(menu,'if (button(kill_apps,','if (button(disconnect_only,')
menu=menu.replace(' + kill_apps_w + 2 * gap',' + gap')
menu=re.sub(r'^.*(?:const .*kill_apps|settings_item.*settings_page::(?:video|streaming|devices)\);).*\n','',menu,flags=re.M)
menu=between(menu,'case stream_tab::applications:\n\t\t\tImGui::SetCursorPos', '\n\t}\n\n\tImGui::PopStyleVar(2);',
             'case stream_tab::applications:\n\t\tcase stream_tab::application_launcher:\n\t\t\tnext_gui_status = stream_tab::stats;\n\t\t\tbreak;')
menu=menu.replace('network_session->send_control(from_headset::get_running_applications{});\n\t\t\tImGui::OpenPopup','ImGui::OpenPopup')
menu=menu.replace('''void scenes::stream::gui_toasts()
{
\tauto toast = gui_toast.lock();

\tif (!toast->has_value())
\t{
\t\tImGui::Text("%s", _S("Press both thumbsticks to display the PocketXR window"));
\t\treturn;
\t}

\tImGui::Text("%s", (*toast)->content.c_str());
}''', '''void scenes::stream::gui_toasts()
{
\tauto toast = gui_toast.lock();

\tif (!toast->has_value())
\t{
\t\tImGui::Text("%s", _S("Press both thumbsticks to display the PocketXR window"));
\t\treturn;
\t}

\tauto &current = **toast;
\tif (notification_icon_key != current.notification_icon_key)
\t{
\t\tif (notification_icon_texture) imgui_ctx->free_texture(notification_icon_texture);
\t\tnotification_icon_texture = 0;
\t\tif (!current.notification_icon.empty())
\t\t{
\t\t\ttry { notification_icon_texture = imgui_ctx->load_texture(std::span<const std::byte>(current.notification_icon.data(), current.notification_icon.size()), current.notification_icon_key); }
\t\t\tcatch (const std::exception &error) { spdlog::warn("Unable to load notification icon: {}", error.what()); }
\t\t}
\t\tnotification_icon_key = current.notification_icon_key;
\t}
\tif (notification_icon_texture)
\t{
\t\tImGui::Image(notification_icon_texture, {48, 48});
\t\tImGui::SameLine();
\t}
\tImGui::TextWrapped("%s", current.content.c_str());
\tif (!current.notification_package.empty())
\t{
\t\tif (wivrn::ui::button(_S("Open on phone"), wivrn::ui::button_style::primary))
\t\t{
\t\t\tstart_application("pocketxr.notify." + current.notification_package);
\t\t\tnotification_pending = false;
\t\t\ttoast->reset();
\t\t}
\t}
}''')
menu=menu.replace('''\t\tcase stream_tab::hidden:
\t\tcase stream_tab::foveation_settings:
\t\tcase stream_tab::overlay_only:
\t\tcase stream_tab::compact:
\t\t\tinteractable = false;
\t\t\tbreak;''', '''\t\tcase stream_tab::hidden:
\t\t\tinteractable = notification_pending;
\t\t\tbreak;
\t\tcase stream_tab::foveation_settings:
\t\tcase stream_tab::overlay_only:
\t\tcase stream_tab::compact:
\t\t\tinteractable = false;
\t\t\tbreak;''')
menu=menu.replace('''\t\tif (alpha == 0)
\t\t{
\t\t\ttoast->reset();
\t\t\treturn;
\t\t}''', '''\t\tif (alpha == 0)
\t\t{
\t\t\tnotification_pending = false;
\t\t\ttoast->reset();
\t\t\treturn;
\t\t}''')
write('client/scenes/stream_gui.cpp',menu)
patch('client/scenes/app_launcher.cpp', ('on the PC.', 'on the phone.'))
po='locale/zh_CN/wivrn.po'
text=(upstream/po).read_text()
for old,(new,zh) in labels.items():
    text,n=re.subn('msgid "'+re.escape(old)+'"\nmsgstr "[^\n]*"',lambda _:f'msgid "{new}"\nmsgstr "{zh}"',text)
    if not n: raise ValueError(old)
for en,zh in [('Hand tracking, posture and height.','手部追踪、姿势与高度。'),('Waiting for video. Start or resume the game on your phone.','正在等待画面。请在手机上启动或继续游戏。'),('Device check','设备自检'),('Local rendering and tracking only. Streaming latency is not measured.','仅检查本地渲染和追踪，不测量串流延迟。'),
              ('Headset','头显'),('Left grip','左手柄'),('Right grip','右手柄'),('Pose unavailable','暂无追踪数据'),('Open on phone','在手机打开')]:
    if f'\nmsgid "{en}"\n' not in text: text+=f'\nmsgid "{en}"\nmsgstr "{zh}"\n'
text=text.replace('the PC when','the phone when').replace('the PC.', 'the phone.').replace('电脑', '手机').replace('在 PC 上','在手机上')
text=text.replace('display the WiVRn window','display the PocketXR window').replace('显示 WiVRn 窗口','显示 PocketXR 窗口')
text=text.replace("WiVRn can't directly", "PocketXR can't directly").replace('WiVRn 无法直接','PocketXR 无法直接')
write(po,text)

# The render loop is forked only in the private receiver tree. Keep the original
# checkout and the phone's stock WiVRn backend unchanged.
write('client/scenes/stereo_frames.h', (root/'receiver/stereo_frames.h').read_text())
patch('client/scenes/stream.h',
      ('settings_page current_settings_page = settings_page::video;', 'settings_page current_settings_page = settings_page::post_processing;'),
      ('stored_gui_status = stream_tab::applications;', 'stored_gui_status = stream_tab::stats;'),
      ('void gui_bitrate_settings(float predicted_display_period);',''),
      ('ImTextureID wivrn_logo = 0;', 'ImTextureID wivrn_logo = 0;\n\tImTextureID notification_icon_texture = 0;\n\tstd::string notification_icon_key;'),
      ('\t\tstd::string content;\n\t\tbool is_urgent = false;', '\t\tstd::string content;\n\t\tbool is_urgent = false;\n\t\tstd::string notification_package;\n\t\tstd::vector<std::byte> notification_icon;\n\t\tstd::string notification_icon_key;'),
      ('thread_safe<std::optional<gui_toast>> gui_toast;', 'thread_safe<std::optional<gui_toast>> gui_toast;\n\tstd::atomic<bool> notification_pending = false;'),
      # Destroy the Vulkan image views before their OpenXR swapchain.
      ('\tstd::optional<stream_defoveator> defoveator;\n',''),
      ('\txr::swapchain swapchain;', '\txr::swapchain swapchain;\n\tstd::unique_ptr<stream_defoveator> defoveator;'),
      ('common_frame(XrTime display_time);', 'common_frame();\n\tbool reset_stereo = true;\n\tbool shrink_stream_swapchain = false;'))
patch('client/scenes/stream_network.cpp',
      ('#include <spdlog/spdlog.h>', '''#include <spdlog/spdlog.h>
#include <optional>
#include <string_view>

namespace
{
int notification_base64_value(char c)
{
\tif (c >= 'A' && c <= 'Z') return c - 'A';
\tif (c >= 'a' && c <= 'z') return c - 'a' + 26;
\tif (c >= '0' && c <= '9') return c - '0' + 52;
\tif (c == '-' || c == '+') return 62;
\tif (c == '_' || c == '/') return 63;
\treturn -1;
}
std::string notification_decode(std::string_view input)
{
\tstd::string output;
\tuint32_t value = 0;
\tint bits = 0;
\tfor (char c : input)
\t{
\t\tif (c == '=') break;
\t\tconst int part = notification_base64_value(c);
\t\tif (part < 0) return {};
\t\tvalue = (value << 6) | uint32_t(part);
\t\tbits += 6;
\t\tif (bits >= 8)
\t\t{
\t\t\tbits -= 8;
\t\t\toutput.push_back(char((value >> bits) & 0xff));
\t\t}
\t}
\treturn output;
}
struct notification_data
{
\tstd::string package;
\tstd::string content;
\tstd::vector<std::byte> icon;
};
std::optional<notification_data> parse_notification(std::string_view message)
{
\tif (!message.starts_with("PXN1\\t")) return std::nullopt;
\tstd::array<std::string_view, 4> fields{};
\tsize_t begin = 5;
\tfor (size_t index = 0; index < fields.size(); ++index)
\t{
\t\tconst size_t end = message.find('\\t', begin);
\t\tif (index == fields.size() - 1)
\t\t{
\t\t\tfields[index] = message.substr(begin);
\t\t\tbreak;
\t\t}
\t\tif (end == std::string_view::npos) return std::nullopt;
\t\tfields[index] = message.substr(begin, end - begin);
\t\tbegin = end + 1;
\t}
\tif (fields[0].empty() || fields[1].empty()) return std::nullopt;
\tconst auto icon_string = notification_decode(fields[3]);
\tstd::vector<std::byte> icon(icon_string.size());
\tstd::transform(icon_string.begin(), icon_string.end(), icon.begin(), [](char value) { return std::byte(static_cast<unsigned char>(value)); });
\treturn notification_data{std::string(fields[0]), std::string(fields[1]) + (fields[2].empty() ? "" : "\\n" + std::string(fields[2])), std::move(icon)};
}
} // namespace'''),
      ('''\t\tcase to_headset::server_message::kind::toast:
\t\tcase to_headset::server_message::kind::toast_urgent: {
\t\t\tauto toast = gui_toast.lock();
\t\t\ttoast->emplace(message.msg, message.kind == to_headset::server_message::kind::toast_urgent);

\t\t\tgui_status_last_change = instance.now();
\t\t\tbreak;
\t\t}''', '''\t\tcase to_headset::server_message::kind::toast:
\t\tcase to_headset::server_message::kind::toast_urgent: {
\t\t\tauto toast = gui_toast.lock();
\t\t\tif (auto notification = parse_notification(message.msg))
\t\t\t{
\t\t\t\ttoast->reset();
\t\t\t\ttoast->emplace();
\t\t\t\ttoast->value().content = std::move(notification->content);
\t\t\t\ttoast->value().is_urgent = true;
\t\t\t\ttoast->value().notification_package = std::move(notification->package);
\t\t\t\ttoast->value().notification_icon = std::move(notification->icon);
\t\t\t\ttoast->value().notification_icon_key = message.msg.substr(0, message.msg.rfind('\\t'));
\t\t\t\tnotification_pending = true;
\t\t\t}
\t\t\telse
\t\t\t{
\t\t\t\tnotification_pending = false;
\t\t\t\ttoast->emplace(message.msg, message.kind == to_headset::server_message::kind::toast_urgent);
\t\t\t}

\t\t\tgui_status_last_change = instance.now();
\t\t\tbreak;
\t\t}'''))
stream = (upstream/'client/scenes/stream.cpp').read_text()
start = stream.index('std::array<std::shared_ptr<shard_accumulator::blit_handle>, 3> scenes::stream::common_frame(')
end = stream.index('std::shared_ptr<shard_accumulator::blit_handle> scenes::stream::accumulator_images::frame(',start)
stream = stream[:start] + (root/'receiver/stream_frame.cpp.inc').read_text() + stream[end:]

def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError('Review pinned client change: '+old)
    return source.replace(old, new)

stream = replace_once(stream, '#include "stream.h"', '#include "stream.h"\n#include "stereo_frames.h"')
stream = replace_once(stream, 'video_stream_description = description;', '''shrink_stream_swapchain = swapchain && (swapchain.width() > description.width || swapchain.height() > description.height);
\tvideo_stream_description = description;
\treset_stereo = true;''')
stream = replace_once(stream, 'setup_reprojection_swapchain(width, height, foveation_center.use_meta_swapchain(cropped));',
                      'shrink_stream_swapchain = false; // A failed shrink leaves the larger swapchain usable.\n\t\t\tsetup_reprojection_swapchain(width, height, foveation_center.use_meta_swapchain(cropped));')
stream = replace_once(stream, 'not frame_state.shouldRender or decoders[0].empty() or decoders[1].empty() or state_ == state::shutdown',
                      'not frame_state.shouldRender or state_ == state::shutdown')
stream = replace_once(stream, "\t// We don't need those after vkWaitForFences\n\tcurrent_blit_handles.fill(nullptr);\n\n", '')
stream = replace_once(stream, '\tsession.begin_frame();\n\n#if WIVRN_FEATURE_RENDERDOC', '#if WIVRN_FEATURE_RENDERDOC')
start = stream.index('\t// Search for frame with desired display time')
end = stream.index('\tstd::array<XrPosef, view_count> pose;',start)
stream = stream[:start] + '''\t// Sample only after xrBeginFrame and the previous GPU work have completed.
    session.begin_frame();
    current_blit_handles = common_frame();
    if (!current_blit_handles[0])
    {
        session.end_frame(frame_state.predictedDisplayTime, {});
        return;
    }
''' + stream[end:]
# Re-submit the last released projection on repeats instead of abandoning the
# OpenXR frame. The original pose and FOV must accompany the released image.
# Retire the previous pipelines only on the rendering thread, after waiting
# for its fence. A decoder change can otherwise free an in-flight pipeline.
stream = replace_once(stream, '\n\tif (defoveator)\n\t\tdefoveator->reset_pipelines();', '')
# PocketXR describes a constant viewport for each configuration. Match it
# once on a downshift, without reallocating on a transient cropped view.
stream = replace_once(stream, 'swapchain.width() < width or swapchain.height() < height',
                      'swapchain.width() < width or swapchain.height() < height or shrink_stream_swapchain')
stream = replace_once(stream, '\tswapchain = xr::swapchain(', '\tauto next_swapchain = xr::swapchain(')
# Build both resources before switching. If either allocation fails, the old
# swapchain must still have a valid reprojector for the next frame.
stream = between(stream, '\tspdlog::info("Initializing reprojector");', '\n}\n\nvoid scenes::stream::ensure_swapchain', '')
stream = replace_once(stream, '\t        foveation);\n\tspdlog::info(',
                      '''\t        foveation);
\tvk::Extent2D extent{swapchain_width, swapchain_height};
\tdefoveator = std::make_unique<stream_defoveator>(
\t        device, physical_device, next_swapchain.images(), extent, next_swapchain.format());
\tswapchain = std::move(next_swapchain);
\tspdlog::info(''')
stream = replace_once(stream, 'spdlog::warn("failed to create swapchain");',
                      'spdlog::warn("Failed to create {}x{} stream swapchain: {}", width, height, e.what());')
stream = replace_once(stream, '\tif (max_width > 0 and max_height > 0)',
                      '\tconst XrSwapchain previous_swapchain = swapchain;\n\tif (max_width > 0 and max_height > 0)')
start = stream.index('#if WIVRN_FEATURE_RENDERDOC\n\trenderdoc_begin')
end = stream.index('\tbool use_alpha = false;',start)
record = stream[start:end]
stream = stream[:start] + '''    if (!swapchain)
    {
        session.end_frame(frame_state.predictedDisplayTime, {});
        return;
    }
    const auto &left = current_blit_handles[0];
    const bool reuse = pocketxr::reuse_projection(
        left->feedback.times_displayed != 0, previous_swapchain == XrSwapchain(swapchain),
        left->view_info.alpha, gui_status == stream_tab::hidden && next_gui_status == stream_tab::hidden,
        dimming != 0, foveation_center.supports_meta());
    if (!reuse)
    {
''' + record + '''    }
''' + stream[end:]
stream = replace_once(stream, '\t\tuse_alpha = blit_handle->view_info.alpha;',
    '''        use_alpha = blit_handle->view_info.alpha;
        if (reuse)
        {
            pose[i] = blit_handle->view_info.pose[i];
            continue;
        }''')
start = stream.index('\t// Allow the headset to time warp')
end = stream.index('\t\tfoveation_center.update(', start)
stream = stream[:start] + '''    for (auto &extent : extents)
    {
        extent.width = std::min(extent.width, swapchain.width());
        extent.height = std::min(extent.height, swapchain.height());
    }

    if (!reuse)
    {
''' + stream[end:]
stream = replace_once(stream, '\t\tswapchain.release();',
    '''        swapchain.release();
    }
    {
        // Keep submitting and polling inputs at the headset cadence, even for a 10 FPS game.''')
stream = replace_once(stream, '\tquery_pool_filled = true;', '\tquery_pool_filled = !reuse;')
stream=between(stream,'network_session->send_control(from_headset::get_application_list{','next_gui_status = stream_tab::hidden;')
stream=between(stream,'if (config.codec)', 'return info;', 'info.supported_codecs = decoder::supported_codecs();\n\t\t')
stream=stream.replace('next_gui_status = stream_tab::applications;', 'next_gui_status = stream_tab::stats;')
stream=stream.replace('return is_interactable(gui_status);', 'return notification_pending.load() || is_interactable(gui_status);')
stream=stream.replace(' * config.resolution_scale;', ';').replace('auto scale = config.get_stream_scale();','constexpr float scale = 1.f;')
write('client/scenes/stream.cpp',stream)

patch('client/decoder/android/android_decoder.cpp',
      ('#include <android/hardware_buffer.h>', '#include <android/hardware_buffer.h>\n#include <android/api-level.h>'),
      # Both phone encoders send BT.709 limited-range video. Imported Android
      # buffers need an explicit Vulkan conversion before the sRGB shader.
      ('ycbcrRange = vk::SamplerYcbcrRange::eItuFull;',
       'ycbcrRange = vk::SamplerYcbcrRange::eItuNarrow;'),
      ('\t\t// AMediaFormat_setInt32(format.get(), "vendor.qti-ext-dec-low-latency.enable", 1); // Qualcomm low\n\t\t// latency mode\n',''),
      ('check(AMediaCodec_start(media_codec.get()), "AMediaCodec_start");',
       '''check(AMediaCodec_start(media_codec.get()), "AMediaCodec_start");
        // Request the standard Android 11+ parameter on the running decoder.
        // An unsupported hint must never prevent codec startup.
        if (android_get_device_api_level() >= 30)
        {
            AMediaFormat_ptr options(AMediaFormat_new());
            AMediaFormat_setInt32(options.get(), "low-latency", 1);
            auto result = AMediaCodec_setParameters(media_codec.get(), options.get());
            spdlog::info("PocketXR decoder {} low-latency request status {}", stream_index, int(result));
        }'''))
