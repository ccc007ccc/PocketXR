# Venture ships the Quest API layer as a library plus a manifest in APK assets.
# PocketXR can embed both in the shared loader, keeping the installed APK intact.
function(pocketxr_quest_layer)
    set(PROJECT_SOURCE_DIR "${V}")
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/quest-layer")
    add_subdirectory("${V}/src/quest_layer" quest-layer EXCLUDE_FROM_ALL)
endfunction()
pocketxr_quest_layer()
target_link_libraries(pocketxr_game_loader PRIVATE venture_quest_layer_core)

# Reuse the pinned layer's extension list and original loader manifest parser.
# The copy of the static loader inside VrApi has no manifest provider.
get_directory_property(manifest DIRECTORY "${V}/src/quest_layer" DEFINITION implicit)
string(REPLACE "$<TARGET_FILE_NAME:venture_quest_layer>" "libopenxr_loader.so" manifest "${manifest}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/quest_manifest.cpp" CONTENT [=[
extern "C" const char *pocketxr_quest_manifest() {
    return R"manifest(@manifest@)manifest";
}
]=] @ONLY)
target_sources(pocketxr_game_loader PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/quest_manifest.cpp")

function(pocketxr_local_source target directory filename)
    set(input "${directory}/${filename}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" modified)
    set(index 3)
    while(index LESS ARGC)
        math(EXPR next "${index}+1")
        set(original "${modified}")
        string(REPLACE "${ARGV${index}}" "${ARGV${next}}" modified "${original}")
        if(modified STREQUAL original OR next GREATER_EQUAL ARGC)
            message(FATAL_ERROR "Review pinned source change in ${filename} at argument ${index}")
        endif()
        math(EXPR index "${index}+2")
    endwhile()
    get_target_property(sources ${target} SOURCES)
    list(FIND sources "${filename}" index)
    if(index LESS 0)
        message(FATAL_ERROR "Cannot replace ${filename} in ${target}")
    endif()
    list(REMOVE_AT sources ${index})
    set(output "${CMAKE_CURRENT_BINARY_DIR}/pocketxr_${filename}")
    file(CONFIGURE OUTPUT "${output}" CONTENT "@modified@" @ONLY)
    set_property(TARGET ${target} PROPERTY SOURCES ${sources} "${output}")
endfunction()

# The Android initialization entry is shared by the standalone loader and
# VrApi's embedded loader. Use only the supplied game's Context and JavaVM.
pocketxr_local_source(openxr_loader "${POCKETXR_DEPS}/openxr-sdk/src/loader" loader_init_data.cpp
    [=[#include "loader_properties.hpp"]=]
    [=[#include "loader_properties.hpp"
extern "C" void pocketxr_prepare_java(JavaVM *, jobject);]=]
    [=[            _android_native_library_path = applicationInfo.get<std::string>("nativeLibraryDir");]=]
    [=[            _android_native_library_path = applicationInfo.get<std::string>("nativeLibraryDir");
            pocketxr_prepare_java(static_cast<JavaVM *>(_platform_info.applicationVM),
                                  static_cast<jobject>(_platform_info.applicationContext));]=])

pocketxr_local_source(openxr_loader "${POCKETXR_DEPS}/openxr-sdk/src/loader" manifest_file.cpp
    [=[#include "loader_init_data.hpp"]=]
    [=[#include "loader_init_data.hpp"
extern "C" const char *pocketxr_quest_manifest() __attribute__((weak));]=]
    [=[    AAssetManager *assetManager = (AAssetManager *)GetAndroidAssetManager();]=]
    [=[    if (type == MANIFEST_TYPE_IMPLICIT_API_LAYER && pocketxr_quest_manifest) {
        std::istringstream embedded(pocketxr_quest_manifest());
        CreateIfValid(type, "pocketxr_quest.json", embedded, &ApiLayerManifestFile::LocateLibraryInAssets, manifest_files);
    }
    AAssetManager *assetManager = (AAssetManager *)GetAndroidAssetManager();]=])

# Some mobile clients pass zero-initialized stereo output structures. Leave
# nonzero tags and extension chains alone so validation still catches errors.
pocketxr_local_source(venture_quest_layer_core "${V}/src/quest_layer" layer.cpp
    [=[if (name == "xrEnumerateViewConfigurationViews" && instance.display.resizes())]=]
    [=[if (name == "xrEnumerateViewConfigurationViews")]=]
    [=[  const auto result = next(handle, system, type, capacity, count, views);]=]
    [=[  if (type == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO && views && capacity >= 2 && count) {
    for (unsigned i = 0; i < 2; ++i)
      if (views[i].type == XR_TYPE_UNKNOWN && !views[i].next) views[i].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
  }
  const auto result = next(handle, system, type, capacity, count, views);
  if (!instance->display.resizes()) return result;]=])

# Keep diagnostics in Android logcat, with no new files in a game's OBB folder.
pocketxr_local_source(venture_quest_layer_core "${V}/src/quest_layer" records.cpp
    "void start(const XrInstanceCreateInfo& info) {"
    "void start(const XrInstanceCreateInfo& info) {\n  (void)info;\n  return;")
