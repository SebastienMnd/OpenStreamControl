cmake_minimum_required(VERSION 3.24)
project(OpenStreamControl
  VERSION 0.5.0
  DESCRIPTION "OpenStream Control — Phase 5 (Cross-Platform Windows / Linux / macOS + JSON-RPC 2.0 Plugins)"
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for IDE / clangd support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# ---------------------------------------------------------------------------
# Third-party: nlohmann/json (header-only JSON serialization for config.json)
# ---------------------------------------------------------------------------
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# ---------------------------------------------------------------------------
# Third-party: Blend2D (100% C++ 2D vector renderer for 480x272 LCD Tiles)
# ---------------------------------------------------------------------------
set(BLEND2D_STATIC ON CACHE BOOL "" FORCE)
set(BLEND2D_NO_JIT ON CACHE BOOL "" FORCE)
set(BLEND2D_TEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  blend2d
  GIT_REPOSITORY https://github.com/blend2d/blend2d.git
  GIT_TAG        master
  GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(blend2d)

# ---------------------------------------------------------------------------
# Third-party: Microsoft WebView2 SDK (static loader, zero extra DLLs)
# ---------------------------------------------------------------------------
if (WIN32)
  FetchContent_Declare(
    webview2
    URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(webview2)
endif()

# ---------------------------------------------------------------------------
# Library: libhsm_usb (Pure Native USB HAL — WinUSB on Windows, libusb-1.0 on Linux/macOS)
# ---------------------------------------------------------------------------
if (WIN32)
  set(HSM_USB_BACKEND_SRC src/stream200_xlr_winusb.cpp)
else()
  set(HSM_USB_BACKEND_SRC src/stream200_xlr_libusb.cpp)
endif()

add_library(hsm_usb STATIC
  ${HSM_USB_BACKEND_SRC}
  src/gesture_detector.cpp
  src/mic_dsp.cpp
  src/device_service.cpp
)

target_include_directories(hsm_usb
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if (WIN32)
  target_compile_definitions(hsm_usb PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  target_link_libraries(hsm_usb PUBLIC winusb setupapi)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
  target_link_libraries(hsm_usb PUBLIC PkgConfig::LIBUSB pthread)
endif()

if (MSVC)
  target_compile_options(hsm_usb PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(hsm_usb PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Tool: hsm_probe (Phase 1 live diagnostic & bit-mapping CLI)
# ---------------------------------------------------------------------------
add_executable(hsm_probe
  tools/hsm_probe/main.cpp
)

target_link_libraries(hsm_probe PRIVATE hsm_usb osc_core)

if (MSVC)
  target_compile_options(hsm_probe PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
  target_compile_options(hsm_probe PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Tool: hsm_meters (Live WASAPI multi-channel VU-meter for Stream 200 XLR)
# ---------------------------------------------------------------------------
add_executable(hsm_meters
  tools/hsm_meters/main.cpp
)

if (WIN32)
  target_link_libraries(hsm_meters PRIVATE ole32 uuid)
endif()

if (MSVC)
  target_compile_options(hsm_meters PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(hsm_meters PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Library: osc_core (Cross-platform Core — AppPaths, ConfigStore, Tiles, Audio & Plugins)
# ---------------------------------------------------------------------------
if (WIN32)
  set(OSC_AUDIO_BACKEND_SRC src/core/wasapi_audio.cpp)
else()
  set(OSC_AUDIO_BACKEND_SRC src/core/posix_audio.cpp)
endif()

add_library(osc_core STATIC
  src/core/app_paths.cpp
  src/core/config_store.cpp
  src/core/tile_compositor.cpp
  ${OSC_AUDIO_BACKEND_SRC}
  src/core/hercules_xml.cpp
  src/core/media_control.cpp
  src/core/system_monitor.cpp
  src/core/updater.cpp
  src/core/store_manager.cpp
  src/core/plugin_manager.cpp
  src/core/engine.cpp
  src/core/ipc_bridge.cpp
)

target_include_directories(osc_core
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(osc_core
  PUBLIC
    hsm_usb
    nlohmann_json::nlohmann_json
    blend2d::blend2d
)

if (WIN32)
  target_compile_definitions(osc_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  target_link_libraries(osc_core PUBLIC shell32 ole32 uuid user32 gdi32 iphlpapi comdlg32 winhttp bcrypt runtimeobject version)
endif()

if (MSVC)
  target_compile_options(osc_core PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
  target_compile_options(osc_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Desktop App: OpenStreamControl.exe (Phase 3 — Win32 + Edge WebView2 + Bento UI)
# ---------------------------------------------------------------------------
if (WIN32)
  add_executable(OpenStreamControl WIN32
    apps/desktop/main.cpp
    apps/desktop/resources/app.rc
  )
  target_compile_definitions(OpenStreamControl PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_include_directories(OpenStreamControl PRIVATE
    ${webview2_SOURCE_DIR}/build/native/include
  )
  target_link_libraries(OpenStreamControl PRIVATE
    osc_core
    ${webview2_SOURCE_DIR}/build/native/x64/WebView2LoaderStatic.lib
    dwmapi
    shlwapi
    version
  )
  if (MSVC)
    target_compile_options(OpenStreamControl PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
  endif()
  add_custom_command(TARGET OpenStreamControl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:OpenStreamControl>/ui
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/apps/desktop/ui/index.html
      $<TARGET_FILE_DIR:OpenStreamControl>/ui/index.html
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/store
      $<TARGET_FILE_DIR:OpenStreamControl>/store
  )

  # ---------------------------------------------------------------------------
  # Official Native C++20 Plugins (zero external runtime, ~3 MB RAM each)
  # ---------------------------------------------------------------------------
  function(add_osc_native_plugin target_name plugin_id)
    add_executable(${target_name}
      plugins/${plugin_id}/main.cpp
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/sdk/cpp)
    target_link_libraries(${target_name} PRIVATE nlohmann_json::nlohmann_json winhttp bcrypt user32)
    target_compile_definitions(${target_name} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    if (MSVC)
      target_compile_options(${target_name} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    endif()
    set_target_properties(${target_name} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/${plugin_id}"
    )
    add_custom_command(TARGET ${target_name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/plugins/${plugin_id}/manifest.json
        "${CMAKE_BINARY_DIR}/plugins/${plugin_id}/manifest.json"
    )
  endfunction()

  add_osc_native_plugin(osc-plugin-weather    com.osc.weather)
  add_osc_native_plugin(osc-plugin-webhook    com.osc.webhook)
  add_osc_native_plugin(osc-plugin-proxmox    com.osc.proxmox)
  add_osc_native_plugin(osc-plugin-uptimekuma com.osc.uptimekuma)
  add_osc_native_plugin(osc-plugin-obs        com.osc.obs)
  add_osc_native_plugin(osc-plugin-discord    com.osc.discord)
  add_osc_native_plugin(osc-plugin-twitch     com.osc.twitch)
  add_osc_native_plugin(osc-plugin-spotify    com.osc.spotify)

  add_dependencies(OpenStreamControl
    osc-plugin-weather
    osc-plugin-webhook
    osc-plugin-proxmox
    osc-plugin-uptimekuma
    osc-plugin-obs
    osc-plugin-discord
    osc-plugin-twitch
    osc-plugin-spotify
  )
elseif (APPLE)
  enable_language(OBJCXX)
  add_executable(OpenStreamControl
    apps/desktop/main_macos.mm
  )
  target_link_libraries(OpenStreamControl PRIVATE
    osc_core
    "-framework Cocoa"
    "-framework WebKit"
  )
  add_custom_command(TARGET OpenStreamControl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:OpenStreamControl>/ui
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/apps/desktop/ui/index.html
      $<TARGET_FILE_DIR:OpenStreamControl>/ui/index.html
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/store
      $<TARGET_FILE_DIR:OpenStreamControl>/store
  )
elseif (UNIX)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
  pkg_check_modules(WEBKIT2 REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
  add_executable(OpenStreamControl
    apps/desktop/main_linux.cpp
  )
  target_link_libraries(OpenStreamControl PRIVATE
    osc_core
    PkgConfig::GTK3
    PkgConfig::WEBKIT2
  )
  add_custom_command(TARGET OpenStreamControl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:OpenStreamControl>/ui
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/apps/desktop/ui/index.html
      $<TARGET_FILE_DIR:OpenStreamControl>/ui/index.html
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/store
      $<TARGET_FILE_DIR:OpenStreamControl>/store
  )
endif()

# ---------------------------------------------------------------------------
# Unit Tests: hsm_tests & osc_core_tests (run offline without hardware)
# ---------------------------------------------------------------------------
enable_testing()
add_executable(hsm_tests
  tests/test_hsm_usb.cpp
)
target_link_libraries(hsm_tests PRIVATE hsm_usb)
if (MSVC)
  target_compile_options(hsm_tests PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(hsm_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME hsm_usb_unit_tests COMMAND hsm_tests)

add_executable(osc_core_tests
  tests/test_osc_core.cpp
)
target_link_libraries(osc_core_tests PRIVATE osc_core)
if (MSVC)
  target_compile_options(osc_core_tests PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
  target_compile_options(osc_core_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME osc_core_unit_tests COMMAND osc_core_tests)
