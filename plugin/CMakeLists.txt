cmake_minimum_required(VERSION 3.20)
project(BetterMTX VERSION 1.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "MTX.exe is 32-bit: configure with -A Win32")
endif()

# SDL3 3.4.22 for Visual C++ (SDL3-devel-3.4.22-VC.zip from github.com/libsdl-org/SDL/releases), unpacked into deps/
set(SDL3_ROOT "${CMAKE_SOURCE_DIR}/../deps/SDL3-3.4.22")

add_library(BetterMTX SHARED
  src/main.cpp
  src/log.cpp
  src/config.cpp
  src/pads.cpp
  src/haptics.cpp
  src/dinput_wrap.cpp
  src/patches.cpp
  src/audio_hook.cpp
  src/bikecolor.cpp src/terrain.cpp src/brightness.cpp src/settings_menu.cpp src/discord.cpp src/display.cpp
  src/ds4_speaker.cpp src/ds5_haptics.cpp src/watchdog.cpp src/unplug.cpp src/perf.cpp src/keys.cpp src/test.cpp src/throttle.cpp src/intro.cpp src/psp_music.cpp
  src/camera.cpp src/photo_mode.cpp src/photo_engine.cpp src/photo_fx.cpp src/photo_ui.cpp src/photo_save.cpp
  src/photo_logo.cpp src/ride_blur.cpp src/shadows.cpp src/vignette.cpp
    src/rider_mask.cpp
    res/plugin.rc
)

# google/libsbc (Apache-2.0): SBC encoder for the DualShock 4 speaker
set(LIBSBC_ROOT "${CMAKE_SOURCE_DIR}/../third_party/libsbc")   # vendored, with a local change (see VENDORED.txt)
add_library(sbc STATIC "${LIBSBC_ROOT}/src/sbc.c" "${LIBSBC_ROOT}/src/bits.c")
target_include_directories(sbc PUBLIC "${LIBSBC_ROOT}/include")
set_property(TARGET sbc PROPERTY C_STANDARD 11)
target_compile_options(sbc PRIVATE /experimental:c11atomics "/FI${CMAKE_SOURCE_DIR}/src/sbc_msvc.h")
# xiph/opus 1.4 (BSD-3-Clause): Opus encoder for the DualSense speaker over Bluetooth (see VENDORED.txt)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # its CMakeLists asks for 3.1, which CMake 4 no longer accepts
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)    # same static C runtime as the plugin
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_SOURCE_DIR}/../third_party/opus" opus EXCLUDE_FROM_ALL)
target_include_directories(BetterMTX PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(BetterMTX PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib" dxguid winmm setupapi hid sbc opus
  gdiplus windowscodecs ole32 shell32)   # photo mode: overlay text, PNG writer, Pictures folder
target_compile_definitions(BetterMTX PRIVATE MTXE_VERSION="${PROJECT_VERSION}" WIN32_LEAN_AND_MEAN NOMINMAX DIRECTINPUT_VERSION=0x0800 _CRT_SECURE_NO_WARNINGS)
target_compile_options(BetterMTX PRIVATE /W4 /permissive-)
set_target_properties(BetterMTX PROPERTIES SUFFIX ".asi")

add_custom_command(TARGET BetterMTX POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDL3_ROOT}/lib/x86/SDL3.dll" "$<TARGET_FILE_DIR:BetterMTX>/SDL3.dll")

add_executable(harness test/harness.cpp)
target_link_libraries(harness PRIVATE dinput8 dxguid)



add_executable(speaker_test test/speaker_test.cpp src/ds4_speaker.cpp src/log.cpp)
target_link_libraries(speaker_test PRIVATE setupapi hid winmm sbc)
target_compile_definitions(speaker_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(ds5_haptics_test test/ds5_haptics_test.cpp src/ds5_haptics.cpp src/log.cpp)
target_link_libraries(ds5_haptics_test PRIVATE setupapi hid winmm opus)
target_compile_definitions(ds5_haptics_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(sbctest test/sbctest.cpp)
target_link_libraries(sbctest PRIVATE sbc)

add_executable(sbcbisect test/sbcbisect.c "${LIBSBC_ROOT}/src/bits.c")
target_include_directories(sbcbisect PRIVATE "${LIBSBC_ROOT}/include" "${LIBSBC_ROOT}/src")
set_property(TARGET sbcbisect PROPERTY C_STANDARD 11)
target_compile_options(sbcbisect PRIVATE /experimental:c11atomics "/FI${CMAKE_SOURCE_DIR}/src/sbc_msvc.h")


# Setup program shipped with the release
add_executable(setup setup/setup.cpp src/config.cpp)
set_target_properties(setup PROPERTIES OUTPUT_NAME "BetterMTX-Setup")
target_compile_definitions(setup PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(setup PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(setup PRIVATE bcrypt shell32 ole32 uuid advapi32 user32 comdlg32 opus)

add_executable(led_test test/led_test.cpp)
target_link_libraries(led_test PRIVATE setupapi hid)

add_executable(xbox_test test/xbox_test.cpp)
target_include_directories(xbox_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(xbox_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib")

add_executable(padlist test/padlist.cpp)
target_include_directories(padlist PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(padlist PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib")

# Optional local additions (not part of the project): plugin/local.cmake
include("${CMAKE_SOURCE_DIR}/local.cmake" OPTIONAL)

# ATRAC3plus decoder for the PSP import (setup): FFmpeg's decoder as separated out by PPSSPP (ext/at3_standalone,
# LGPL-2.1-or-later, unmodified; see VENDORED.txt), built as its own DLL with small stand-in headers for PPSSPP's.
set(AT3_ROOT "${CMAKE_SOURCE_DIR}/../third_party/at3_standalone")
add_library(at3dec SHARED "${CMAKE_SOURCE_DIR}/../third_party/at3_standalone_glue/at3dec.cpp"
    "${AT3_ROOT}/atrac.cpp" "${AT3_ROOT}/atrac3.cpp" "${AT3_ROOT}/atrac3plus.cpp" "${AT3_ROOT}/atrac3plusdec.cpp"
    "${AT3_ROOT}/atrac3plusdsp.cpp" "${AT3_ROOT}/get_bits.cpp" "${AT3_ROOT}/compat.cpp" "${AT3_ROOT}/fft.cpp" "${AT3_ROOT}/mem.cpp")
set_target_properties(at3dec PROPERTIES OUTPUT_NAME "BetterMTX-at3")
target_include_directories(at3dec PRIVATE "${AT3_ROOT}" "${CMAKE_SOURCE_DIR}/../third_party/at3_standalone_glue")
target_compile_definitions(at3dec PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
target_compile_options(at3dec PRIVATE /W0)

# Version information (Properties > Details) on the binaries that ship: name, description, version, author
function(bettermtx_version_info target filename filetype description)
  set(VI_NAME "${target}")
  set(VI_FILENAME "${filename}")
  set(VI_FILETYPE "${filetype}")
  set(VI_DESCRIPTION "${description}")
  configure_file("${CMAKE_SOURCE_DIR}/version.rc.in" "${CMAKE_BINARY_DIR}/version_${target}.rc" @ONLY)
  target_sources(${target} PRIVATE "${CMAKE_BINARY_DIR}/version_${target}.rc")
endfunction()
bettermtx_version_info(BetterMTX "BetterMTX.asi" VFT_DLL "Better MTX plugin for MTX Mototrax")
bettermtx_version_info(setup "BetterMTX-Setup.exe" VFT_APP "Better MTX setup")
bettermtx_version_info(at3dec "BetterMTX-at3.dll" VFT_DLL "Better MTX audio decoder for the PSP import (FFmpeg ATRAC3plus)")
# Also against antivirus false positives: a real PE checksum (the linker leaves 0 without /RELEASE) and, for setup,
# a manifest naming it and the Windows versions it supports (merged with the linker's asInvoker one).
foreach(t BetterMTX setup at3dec)
  target_link_options(${t} PRIVATE /RELEASE)
endforeach()
target_sources(setup PRIVATE setup/setup.manifest)

# Decodes a Better MTX song file (PSP import) to WAV, for checks
add_executable(songcheck test/songcheck.cpp)
target_link_libraries(songcheck PRIVATE opus)
