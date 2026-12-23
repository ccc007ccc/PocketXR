#!/usr/bin/env python3
"""Generate small Android integration changes without modifying the pinned Venture checkout."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / '.cache/deps/venture/src/android_game/vrapi'
OUTPUT = ROOT / '.cache/stage/compat-src'


def replace_once(text, original, replacement):
    if text.count(original) != 1:
        raise RuntimeError(f'Venture source changed; cannot apply integration at {original[:90]!r}')
    return text.replace(original, replacement, 1)


def write_if_changed(path, text):
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)


def main():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    vrapi_root = SOURCE.parents[1] / 'runtime/hle/vrapi'
    state = (vrapi_root / 'state.h').read_text()
    state = replace_once(state, '  std::uint32_t recenter_count = 0;\n',
        '  std::uint32_t recenter_count = 0;\n'
        '  std::uint32_t user_recenter_count = 0;\n'
        '  XrTime last_user_recenter_time = 0;\n')
    state = replace_once(state, '  XrAction touch_trigger{},',
        '  XrAction thumb_near{}, index_near{};\n  XrAction touch_trigger{},')
    state_output = OUTPUT / 'include/hle/vrapi/state.h'
    state_output.parent.mkdir(parents=True, exist_ok=True)
    write_if_changed(state_output, state)
    # Keep Venture's existing click, analog and touch bindings. Extend only
    # the Touch profile with the optional near sensors and VrApi pose flags.
    inputs = (vrapi_root / 'input.cpp').read_text()
    inputs = '#include "touch.h"\n' + inputs
    inputs = replace_once(inputs, '      {&input.touch_trigger,', '''      {&input.thumb_near, "thumb_near", XR_ACTION_TYPE_BOOLEAN_INPUT, nullptr, nullptr},
      {&input.index_near, "index_near", XR_ACTION_TYPE_BOOLEAN_INPUT, nullptr, nullptr},
      {&input.touch_trigger,''')
    inputs = replace_once(inputs, '    XrInteractionProfileSuggestedBinding bi{', '''    if (profile == "/interaction_profiles/oculus/touch_controller" &&
        host_xr().enabled_extensions.contains("XR_FB_touch_controller_proximity")) {
      for (const char *root : {"/user/hand/left", "/user/hand/right"}) {
        auto bind_near = [&](XrAction action, const char *suffix) {
          XrPath path{};
          if (XR_SUCCEEDED(::xrStringToPath(instance, (std::string(root) + suffix).c_str(), &path)))
            bindings.push_back({action, path});
        };
        bind_near(input.thumb_near, "/input/thumb_fb/proximity_fb");
        bind_near(input.index_near, "/input/trigger/proximity_fb");
      }
    }
    XrInteractionProfileSuggestedBinding bi{''')
    inputs = replace_once(inputs, '    caps->touches = 0x40 | 0x20 | (id == 1 ? 4 | 8 : 1 | 2);',
        '    caps->touches = pocketxr::touch_capabilities(id == 2);')
    inputs = replace_once(inputs, '    if (!internal_input_read && gear_vr_era())', '''    if (!gear_vr_era())
      remote->touches = pocketxr::touch_poses(remote->touches, hand != 0, button(i.thumb_near, hand),
          button(i.index_near, hand), a || b || click, remote->trigger);
    if (!internal_input_read && gear_vr_era())''')
    write_if_changed(OUTPUT / 'input.cpp', inputs)
    # The game advances its own ring on every submission, including the
    # initial non-visible OpenXR frame. Skipping image handoff for that frame
    # leaves the adapter one slot behind and the next draw overwrites a
    # submitted image. Rotate the ring but submit zero layers while hidden.
    submit = (vrapi_root / 'submit.h').read_text()
    # While a phone waits for first tracking, xrLocateViews may leave the
    # two poses undefined. Use the same neutral values as VrApi prediction,
    # without asserting validity or changing a tracked frame.
    submit = replace_once(submit, '#include "hle/vrapi/state.h"',
                          '#include "hle/vrapi/state.h"\n#include "xr/sanitize.h"')
    submit = replace_once(submit, '  for (std::uint32_t i = 0; i < frame->layer_count && session().frame.shouldRender; ++i) {',
        '  if (!(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))\n'
        '    venture::xr::sanitize_views(vs, count, eye_offsets);\n'
        '  for (std::uint32_t i = 0; i < frame->layer_count && session().frame.shouldRender; ++i) {')
    submit = replace_once(submit, 'i < frame->layer_count && session().frame.shouldRender;',
                          'i < frame->layer_count;')
    submit = replace_once(submit, 'end.layerCount = std::uint32_t(layers.size());',
                          'end.layerCount = session().frame.shouldRender ? std::uint32_t(layers.size()) : 0;')
    write_if_changed(OUTPUT / 'include/hle/vrapi/submit.h', submit)
    vrapi = (vrapi_root / 'vrapi.cpp').read_text()
    vrapi = replace_once(vrapi, '#include "xr/reference_spaces.h"\n',
                        '#include "xr/reference_spaces.h"\n#include "recenter.h"\n')
    vrapi = replace_once(vrapi, '    if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {\n', '''    if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
      const auto &e = reinterpret_cast<const XrEventDataReferenceSpaceChangePending &>(event);
      if (pocketxr_note_user_recenter(e, s.handle, state().recenter_count,
              state().user_recenter_count, state().last_user_recenter_time)) {
        venture::xr::forget_reference_spaces(s.handle);
        log::info("xr", "Quest user recenter count={}", state().user_recenter_count);
      }
    }
    if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
''')
    vrapi = replace_once(vrapi, '  if (!state().initialized) invalidate_host_procedures();\n', '''  if (!state().initialized) {
    invalidate_host_procedures();
    state().recenter_count = state().user_recenter_count = 0;
    state().last_user_recenter_time = 0;
  }
''')
    write_if_changed(OUTPUT / 'vrapi.cpp', vrapi)
    properties = (vrapi_root / 'properties.cpp').read_text()
    properties = replace_once(properties, '    return 0; // USER_RECENTER_COUNT; application recenter is separate.\n',
                              '    return int(state().user_recenter_count); // USER_RECENTER_COUNT\n')
    write_if_changed(OUTPUT / 'properties.cpp', properties)
    clock = (SOURCE.parents[1] / 'runtime/platform/posix/xr_clock.cpp').read_text()
    clock = replace_once(clock, '''  auto before = venture::monotonic_ns();
  timespec now{};
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    return XR_ERROR_RUNTIME_FAILURE;
  auto after = venture::monotonic_ns();
  *monotonic = before + (after - before) / 2;
''', '''  timespec now{};
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    return XR_ERROR_RUNTIME_FAILURE;
  // Convert the exact timestamp passed to OpenXR. A midpoint of two
  // different clock reads introduces an artificial runtime clock offset.
  *monotonic = static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
''')
    write_if_changed(OUTPUT / 'xr_clock.cpp', clock)
    runtime_clock = (SOURCE.parents[1] / 'runtime/xr/clock.cpp').read_text()
    runtime_clock = replace_once(runtime_clock, '#include <limits>\n',
        '#include <limits>\n#include <memory>\n#include <mutex>\n#include "xr/host_xr.h"\n')
    runtime_clock = replace_once(runtime_clock, 'ClockOffset clock_offset;\n', '''std::mutex clock_mutex;
std::shared_ptr<ClockOffset> clock_offset;
std::uint64_t clock_generation = 0;
''')
    runtime_clock = replace_once(runtime_clock, '  return XrResult(clock_offset.get(monotonic_ns(),', '''  std::shared_ptr<ClockOffset> selected;
  {
    std::lock_guard lock(clock_mutex);
    auto generation = host_procedure_generation();
    if (!clock_offset || clock_generation != generation) {
      clock_offset = std::make_shared<ClockOffset>();
      clock_generation = generation;
    }
    selected = clock_offset;
  }
  return XrResult(selected->get(monotonic_ns(),''')
    write_if_changed(OUTPUT / 'clock.cpp', runtime_clock)
    menu = (SOURCE.parents[1] / 'runtime/xr/menu_chord.cpp').read_text()
    menu += '''
namespace venture::xr {
// Called after the instance has been destroyed: its action handles and path
// identifiers are no longer usable, even when the adapter stays loaded.
void pocketxr_reset_menu_instance() {
  std::lock_guard lock(mutex);
  chord_set = {}; sources = {}; hands = {};
  plans.clear(); parents.clear(); menus.clear(); menu_paths.clear();
  stick_profiles.clear(); sessions.clear(); conflict_warned = false;
}
}
'''
    write_if_changed(OUTPUT / 'menu_chord.cpp', menu)
    host = (SOURCE / 'host_xr.cpp').read_text()
    host = replace_once(host, '    for (auto wanted : kHostExtensions)',
        '    usable |= name == "XR_FB_touch_controller_proximity";\n    for (auto wanted : kHostExtensions)')
    # Keep logs and settings out of third-party games' OBB directories.
    host = replace_once(host, "  // This library's records for the Venture app's debug report.\n"
        '  JNIEnv *env = nullptr;\n'
        '  if (g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_OK ||\n'
        '      g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK)\n'
        '    android_game::start_log(android_game::obb_dir(env, g_activity), "vrapi");\n', '')
    host = replace_once(host, '#include <atomic>\n', '#include <atomic>\n#include <chrono>\n#include <cstdlib>\n#include <thread>\n')
    host = replace_once(host, '#include "xr/host_xr.h"\n',
        '#include "xr/host_xr.h"\nnamespace venture::xr { void pocketxr_reset_menu_instance(); }\n'
        'extern "C" void pocketxr_vrapi_prepare_java(const venture::hle::vrapi::abi::Java *);\n')
    host = replace_once(host, '  g_activity = reinterpret_cast<jobject>(java->activity);\n',
        '  g_activity = reinterpret_cast<jobject>(java->activity);\n'
        '  pocketxr_vrapi_prepare_java(java);\n')
    host = replace_once(host, '  if (g_vm) return;\n',
                        '  if (g_vm == reinterpret_cast<JavaVM *>(java->vm) &&\n'
                        '      g_activity == reinterpret_cast<jobject>(java->activity)) return;\n')
    host = replace_once(host, '  result = xrGetSystem(h.instance, &system, &h.system);\n', '''  // A phone starts listening when the runtime instance is created. Give the
  // user time to connect WiVRn before the game's first headset query fails.
  long wait_seconds = 90;
  if (const char *value = std::getenv("POCKETXR_CONNECT_TIMEOUT_SECONDS")) {
    char *end = nullptr;
    long parsed = std::strtol(value, &end, 10);
    if (end && *end == '\\0' && parsed >= 1 && parsed <= 90) wait_seconds = parsed;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wait_seconds);
  do {
    result = xrGetSystem(h.instance, &system, &h.system);
    if (result != XR_ERROR_FORM_FACTOR_UNAVAILABLE || std::chrono::steady_clock::now() >= deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  } while (true);
''')
    start = host.index('HostXr &host_xr() {\n')
    end = host.index('std::uint64_t host_procedure_generation()', start)
    host = host[:start] + '''namespace {
HostXr host_state;
std::mutex host_mutex;
bool host_started = false;
}
HostXr &host_xr() {
  std::lock_guard lock(host_mutex);
  if (!host_started) {
    if (auto *vm = vrapi_native::java_vm()) {
      host_started = true;
      initialize(host_state, vm, vrapi_native::activity());
      if (!host_state.available) log::warn("xr", "VR is unavailable: {}", host_state.error);
    }
  }
  return host_state;
}
bool shutdown_host_xr() {
  std::lock_guard lock(host_mutex);
  if (host_state.instance && XR_FAILED(xrDestroyInstance(host_state.instance))) return false;
  pocketxr_reset_menu_instance();
  host_state = {};
  host_started = false;
  invalidate_host_procedures();
  return true;
}
''' + host[end:]
    write_if_changed(OUTPUT / 'host_xr.cpp', host)
    exports = (SOURCE / 'exports.cpp').read_text()
    exports = replace_once(exports, '#include "hle/vrapi/vrapi.h"\n',
                           '#include "hle/vrapi/vrapi.h"\n#include "hle/vrapi/state.h"\n#include "xr/host_xr.h"\n')
    exports = replace_once(exports, '#include "xr/host_xr.h"\n',
        '#include "xr/host_xr.h"\n'
        'extern "C" void pocketxr_profile_frame_begin(std::uint64_t) noexcept;\n'
        'extern "C" void pocketxr_profile_frame_end(std::uint64_t) noexcept;\n'
        'extern "C" void pocketxr_profile_shutdown() noexcept;\n'
        'extern "C" void pocketxr_record_controller_state(unsigned, const venture::hle::vrapi::abi::InputStateHeader *, int) noexcept;\n')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_GetCurrentInputState(Mobile * a0, std::uint32_t a1, InputStateHeader * a2) { return guest::vrapi_GetCurrentInputState(a0, a1, a2); }',
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_GetCurrentInputState(Mobile * a0, std::uint32_t a1, InputStateHeader * a2) {\n'
        '  auto result=guest::vrapi_GetCurrentInputState(a0,a1,a2);\n'
        '  pocketxr_record_controller_state(a1,a2,result);\n'
        '  return result;\n}')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_BeginFrame(Mobile * a0, std::uint64_t a1) { return guest::vrapi_BeginFrame(a0, a1); }',
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_BeginFrame(Mobile * a0, std::uint64_t a1) {\n'
        '  auto result=guest::vrapi_BeginFrame(a0,a1);\n'
        '  if(result>=0) pocketxr_profile_frame_begin(a1);\n'
        '  return result;\n}')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_SubmitFrame2(Mobile * a0, const Submit * a1) { return guest::vrapi_SubmitFrame2(a0, a1); }',
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_SubmitFrame2(Mobile * a0, const Submit * a1) {\n'
        '  if(a1) pocketxr_profile_frame_end(a1->frame_index);\n'
        '  return guest::vrapi_SubmitFrame2(a0,a1);\n}')
    exports = replace_once(exports, '#define VENTURE_VRAPI_EXPORT',
        '#include <android/log.h>\n'
        '#define VENTURE_VRAPI_EXPORT')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_Initialize(const Init * a0) {\n',
        'VENTURE_VRAPI_EXPORT std::int32_t vrapi_Initialize(const Init * a0) {\n'
        '  __android_log_print(ANDROID_LOG_INFO, "PocketXRCompat", "vrapi_Initialize entered");\n')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT Mobile * vrapi_EnterVrMode(const Mode * a0) {\n',
        'VENTURE_VRAPI_EXPORT Mobile * vrapi_EnterVrMode(const Mode * a0) {\n'
        '  __android_log_print(ANDROID_LOG_INFO, "PocketXRCompat", "vrapi_EnterVrMode entered");\n')
    exports = replace_once(exports, '  return guest::vrapi_Initialize(a0);\n',
        '  auto result = guest::vrapi_Initialize(a0);\n'
        '  __android_log_print(ANDROID_LOG_INFO, "PocketXRCompat", "vrapi_Initialize result=%d", result);\n'
        '  return result;\n')
    exports = replace_once(exports,
        'VENTURE_VRAPI_EXPORT void vrapi_Shutdown() { guest::vrapi_Shutdown(); }', '''VENTURE_VRAPI_EXPORT void vrapi_Shutdown() {
  pocketxr_profile_shutdown();
  guest::vrapi_Shutdown();
  std::lock_guard lock(state().mutex);
  if (!state().mobile && !venture::xr::shutdown_host_xr())
    log::warn("vrapi", "OpenXR runtime did not complete shutdown");
}''')
    write_if_changed(OUTPUT / 'exports.cpp', exports)


if __name__ == '__main__':
    main()
