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
patch('client/scenes/stream_gui.cpp', ('display the WiVRn window','display the PocketXR window'))
patch('client/scenes/gui_settings.cpp', ('to the PC.', 'to the phone.'), ("WiVRn can't directly", "PocketXR can't directly"))
patch('client/scenes/app_launcher.cpp', ('on the PC.', 'on the phone.'))
po='locale/zh_CN/wivrn.po'
text=(upstream/po).read_text()
for old,(new,zh) in labels.items():
    text,n=re.subn('msgid "'+re.escape(old)+'"\nmsgstr "[^\n]*"',lambda _:f'msgid "{new}"\nmsgstr "{zh}"',text)
    if not n: raise ValueError(old)
for en,zh in [('Device check','设备自检'),('Local rendering and tracking only. Streaming latency is not measured.','仅检查本地渲染和追踪，不测量串流延迟。'),
              ('Headset','头显'),('Left grip','左手柄'),('Right grip','右手柄'),('Pose unavailable','暂无追踪数据')]:
    if f'\nmsgid "{en}"\n' not in text: text+=f'\nmsgid "{en}"\nmsgstr "{zh}"\n'
text=text.replace('the PC.', 'the phone.').replace('电脑', '手机').replace('在 PC 上','在手机上')
text=text.replace('display the WiVRn window','display the PocketXR window').replace('显示 WiVRn 窗口','显示 PocketXR 窗口')
text=text.replace("WiVRn can't directly", "PocketXR can't directly").replace('WiVRn 无法直接','PocketXR 无法直接')
write(po,text)

# The render loop is forked only in the private receiver tree. Keep the original
# checkout and the phone's stock WiVRn backend unchanged.
write('client/scenes/stereo_frames.h', (root/'receiver/stereo_frames.h').read_text())
patch('client/scenes/stream.h',
      ('common_frame(XrTime display_time);', 'common_frame();\n\tbool reset_stereo = true;'))
stream = (upstream/'client/scenes/stream.cpp').read_text()
start = stream.index('std::array<std::shared_ptr<shard_accumulator::blit_handle>, 3> scenes::stream::common_frame(')
end = stream.index('std::shared_ptr<shard_accumulator::blit_handle> scenes::stream::accumulator_images::frame(',start)
stream = stream[:start] + (root/'receiver/stream_frame.cpp.inc').read_text() + stream[end:]

def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError('Review pinned client change: '+old)
    return source.replace(old, new)

stream = replace_once(stream, '#include "stream.h"', '#include "stream.h"\n#include "stereo_frames.h"')
stream = replace_once(stream, 'video_stream_description = description;', 'video_stream_description = description;\n\treset_stereo = true;')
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
write('client/scenes/stream.cpp',stream)

patch('client/decoder/android/android_decoder.cpp',
      ('#include <android/hardware_buffer.h>', '#include <android/hardware_buffer.h>\n#include <android/api-level.h>'),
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
