cmake_minimum_required(VERSION 3.24)
project(OpenStreamControl
  VERSION 0.1.0
  DESCRIPTION "OpenStream Control — Socle USB Natif Pur (Phase 1)"
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for IDE / clangd support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Library: libhsm_usb (Pure Native USB HAL — zero Hercules SDK dependency)
# ---------------------------------------------------------------------------
add_library(hsm_usb STATIC
  src/stream200_xlr_winusb.cpp
  src/stream100_win.cpp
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
  message(FATAL_ERROR "Phase 1 v0.1 cible Windows (WinUSB). Le backend libusb-1.0 Linux/macOS sera ajoute en Phase 2+.")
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

target_link_libraries(hsm_probe PRIVATE hsm_usb)

if (MSVC)
  target_compile_options(hsm_probe PRIVATE /W4 /permissive- /utf-8)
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
# Unit Tests: hsm_tests (runs offline without hardware plugged in)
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
