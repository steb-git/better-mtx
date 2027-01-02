cmake_minimum_required(VERSION 3.20)
project(BetterMTX VERSION 1.6.0 LANGUAGES C CXX)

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
  src/haptics.cpp src/hid_rumble.cpp src/joycon2.cpp
  src/dinput_wrap.cpp
  src/patches.cpp
  src/audio_hook.cpp
  src/bikecolor.cpp src/terrain.cpp src/brightness.cpp src/settings_menu.cpp src/discord.cpp src/display.cpp
  src/ds4_speaker.cpp src/ds5_haptics.cpp src/usb_pad.cpp src/watchdog.cpp src/unplug.cpp src/mapper.cpp src/mapper_scan.cpp src/steam_haptics.cpp src/perf.cpp src/keys.cpp src/konami.cpp src/test.cpp src/throttle.cpp src/intro.cpp src/psp_music.cpp src/ps2_movie.cpp src/mpeg2.cpp
  src/camera.cpp src/photo_mode.cpp src/photo_engine.cpp src/photo_fx.cpp src/photo_ui.cpp src/photo_save.cpp
  src/photo_logo.cpp src/ride_blur.cpp src/shadows.cpp src/lighting.cpp src/sun.cpp src/sun_map.cpp src/lamps.cpp src/surface.cpp src/map_cache.cpp src/water.cpp src/tracks.cpp src/ruts.cpp src/jobs.cpp src/litter.cpp src/world_draw.cpp src/looks.cpp src/flip.cpp src/fog.cpp src/gpu_prof.cpp src/dirt.cpp src/vignette.cpp src/sharpen.cpp src/lens.cpp src/rain_lens.cpp src/net_riders.cpp src/arms.cpp src/units.cpp src/mouse.cpp src/ps2_palette.cpp src/ps2_particles.cpp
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
  gdiplus windowscodecs ole32 shell32   # photo mode: overlay text, PNG writer, Pictures folder
  oleaut32)   # joycon2.cpp (C++/WinRT loads combase.dll itself, only when it is used)
target_compile_definitions(BetterMTX PRIVATE MTXE_VERSION="${PROJECT_VERSION}" WIN32_LEAN_AND_MEAN NOMINMAX DIRECTINPUT_VERSION=0x0800 _CRT_SECURE_NO_WARNINGS)
target_compile_options(BetterMTX PRIVATE /W4 /permissive-)
set_target_properties(BetterMTX PROPERTIES SUFFIX ".asi")

add_custom_command(TARGET BetterMTX POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDL3_ROOT}/lib/x86/SDL3.dll" "$<TARGET_FILE_DIR:BetterMTX>/SDL3.dll")

add_executable(harness test/harness.cpp)
target_link_libraries(harness PRIVATE dinput8 dxguid)



add_executable(speaker_test test/speaker_test.cpp src/ds4_speaker.cpp src/usb_pad.cpp src/log.cpp)
target_link_libraries(speaker_test PRIVATE setupapi hid winmm sbc ole32)
target_compile_definitions(speaker_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(ds5_haptics_test test/ds5_haptics_test.cpp src/ds5_haptics.cpp src/usb_pad.cpp src/log.cpp)
target_link_libraries(ds5_haptics_test PRIVATE setupapi hid winmm opus ole32)
target_compile_definitions(ds5_haptics_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

# A wired DualSense: how much it shakes (its own accelerometer) with the plain rumble and with the waveform, and its speaker
add_executable(wired_test test/wired_test.cpp src/ds5_haptics.cpp src/usb_pad.cpp src/log.cpp)
target_include_directories(wired_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(wired_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib" setupapi hid winmm opus ole32)
target_compile_definitions(wired_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(ps2_palette_test test/ps2_palette_test.cpp src/ps2_palette.cpp)
target_compile_definitions(ps2_palette_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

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

# The backup of the player's controller settings, and setup putting them back (a registry of its own, never the real one)
add_executable(padbackup_test test/padbackup_test.cpp src/config.cpp)
target_compile_definitions(padbackup_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(padbackup_test PRIVATE /utf-8)
target_include_directories(padbackup_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(padbackup_test PRIVATE bcrypt shell32 ole32 uuid advapi32 user32 comdlg32 opus)

# Setup against damaged and tampered disc images, songs and qb.pre files
add_executable(import_test test/import_test.cpp src/config.cpp)
target_compile_definitions(import_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(import_test PRIVATE /utf-8)
target_link_libraries(import_test PRIVATE bcrypt shell32 ole32 uuid advapi32 user32 comdlg32 opus)

add_executable(rumble_test test/rumble_test.cpp src/hid_rumble.cpp src/log.cpp)
target_link_libraries(rumble_test PRIVATE setupapi hid winmm)
target_compile_definitions(rumble_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(haptics_test test/haptics_test.cpp src/haptics.cpp src/hid_rumble.cpp src/log.cpp)
target_include_directories(haptics_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(haptics_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib" setupapi hid winmm)
target_compile_definitions(haptics_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

add_executable(lock_test test/lock_test.cpp src/mapper_scan.cpp)
target_include_directories(lock_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(lock_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib")
target_compile_definitions(lock_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
add_executable(mapper_test test/mapper_test.cpp src/mapper_scan.cpp)
target_compile_definitions(mapper_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
add_executable(steam_test test/steam_test.cpp src/steam_haptics.cpp src/haptics.cpp src/hid_rumble.cpp src/log.cpp)
target_include_directories(steam_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(steam_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib" setupapi hid winmm)
target_compile_definitions(steam_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
add_executable(joycon2_test test/joycon2_test.cpp src/joycon2.cpp src/log.cpp)
target_include_directories(joycon2_test PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(joycon2_test PRIVATE "${SDL3_ROOT}/lib/x86/SDL3.lib" ole32 oleaut32)
target_compile_definitions(joycon2_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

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

# Opus names its source files in its checks: without the folder they were built in
get_filename_component(REPO_DIR "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
file(TO_NATIVE_PATH "${REPO_DIR}/" REPO_DIR)
target_compile_options(opus PRIVATE "/d1trimfile:${REPO_DIR}")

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
add_executable(ps2movie_test test/ps2movie_test.cpp src/mpeg2.cpp)
target_compile_definitions(ps2movie_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
add_executable(songcheck test/songcheck.cpp)
target_link_libraries(songcheck PRIVATE opus)
