cmake_minimum_required(VERSION 3.24)
project(LlamasoftJaguar VERSION 0.1.0 LANGUAGES C CXX)
if(WIN32)
  enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# SDL3, static (same source tree as the ST ports: 3.4.16).
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(TEMPEST_SDL_SOURCE_DIR "${CMAKE_SOURCE_DIR}/third_party/SDL" CACHE PATH "SDL3 source directory")
if(NOT EXISTS "${TEMPEST_SDL_SOURCE_DIR}/CMakeLists.txt" AND NOT WIN32)
  # (macOS) no local clone: fetch the same SDL release
  include(FetchContent)
  FetchContent_Declare(SDL3 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-3.4.16 GIT_SHALLOW ON
    SOURCE_SUBDIR no-cmake)   # (download only: added below with our options)
  FetchContent_MakeAvailable(SDL3)
  set(TEMPEST_SDL_SOURCE_DIR "${sdl3_SOURCE_DIR}")
endif()
add_subdirectory("${TEMPEST_SDL_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/sdl" EXCLUDE_FROM_ALL)
include(cmake/Tempest3k.cmake)
# TEMPEST JUKEBOX (src/jukebox*.cpp, in the launcher): TxK's ATRAC9 music decoded by LibAtrac9 (MIT, vendored from
# the Vita3K core's external/LibAtrac9 at 82767fe), Tempest 2000's tunes by native T2K's tracker (t2kn_game)
file(GLOB ATRAC9_SOURCES "${CMAKE_SOURCE_DIR}/third_party/LibAtrac9/*.c")
add_library(atrac9 STATIC ${ATRAC9_SOURCES})
target_include_directories(atrac9 PUBLIC "${CMAKE_SOURCE_DIR}/third_party/LibAtrac9")
set(JUKEBOX_SOURCES src/jukebox.cpp src/jukebox_sources.cpp src/jukebox_t2k.cpp)
# macOS: the launcher, native Tempest 2000 and Tempest 3000 (MACOS.md); the other games are Windows programs.
if(APPLE)
  include(cmake/Tempest2kNative.cmake)
  add_executable(tempest src/launcher.cpp src/launcher_view.cpp src/pixfont.cpp src/menu.cpp src/controls.cpp
    src/launcher_sound.cpp src/steam_shortcut.cpp src/settings.cpp src/t3k_compress.cpp src/t3k_runtime/stb_vorbis.c
    ${JUKEBOX_SOURCES})
  target_include_directories(tempest PRIVATE src/t3k_runtime)
  target_link_libraries(tempest PRIVATE SDL3::SDL3-static t2kn_game atrac9)
  # Tempest (1981 arcade): MAME's libretro core built by tools/build_mame.sh -> tempest_libretro.dylib, copied
  # beside t81 when it is there
  add_executable(t81 src/t81_main.cpp src/volume.cpp src/t81_menu.cpp src/t81_vectors.cpp src/lr_host.cpp
    src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp src/crt.cpp src/crt_menu.cpp)
  target_link_libraries(t81 PRIVATE SDL3::SDL3-static)
  target_compile_definitions(t81 PRIVATE _USE_MATH_DEFINES)
  set(T81_CORE "${CMAKE_SOURCE_DIR}/third_party/mame-libretro/tempest_libretro.dylib")
  add_custom_target(t81_runtime ALL
    COMMAND test ! -f "${T81_CORE}" || ${CMAKE_COMMAND} -E copy_if_different "${T81_CORE}" "${CMAKE_BINARY_DIR}"
    DEPENDS t81 VERBATIM)
  # TxK (PS Vita): the Vita3K libretro core built by tools/build_vita3k.sh, drawing with Vulkan through MoltenVK
  # (lr_vulkan.cpp; brew install molten-vk). Both copied beside txk.
  set(VITA3K_SRC "${CMAKE_SOURCE_DIR}/third_party/vita3k-libretro")
  if(EXISTS "${VITA3K_SRC}/vita3k/libretro/libretro_vulkan.h")
    add_executable(txk src/txk_main.cpp src/txk_timing.cpp src/volume.cpp src/txk_menu.cpp src/lr_host.cpp
      src/lr_vulkan.cpp src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp)
    target_link_libraries(txk PRIVATE SDL3::SDL3-static)
    target_compile_definitions(txk PRIVATE _USE_MATH_DEFINES LR_VULKAN)
    # Vulkan's headers: the core's submodule, else Homebrew's vulkan-headers (the release job, with a cached core)
    find_path(TXK_VULKAN_INCLUDE vulkan/vulkan.h
      PATHS "${VITA3K_SRC}/external/VulkanMemoryAllocator-Hpp/Vulkan-Headers/include" /opt/homebrew/include /usr/local/include
      NO_DEFAULT_PATH)
    target_include_directories(txk PRIVATE "${TXK_VULKAN_INCLUDE}")
    set(TXK_CORE "${CMAKE_SOURCE_DIR}/build_vita3k/lib/vita3k_libretro.dylib")
    find_file(MOLTENVK_LIB libMoltenVK.dylib PATHS /opt/homebrew/lib /usr/local/lib NO_DEFAULT_PATH)
    add_custom_target(txk_runtime ALL
      COMMAND test ! -f "${TXK_CORE}" || ${CMAKE_COMMAND} -E copy_if_different "${TXK_CORE}" "${CMAKE_BINARY_DIR}"
      COMMAND test ! -f "${MOLTENVK_LIB}" || ${CMAKE_COMMAND} -E copy_if_different "${MOLTENVK_LIB}" "${CMAKE_BINARY_DIR}"
      DEPENDS txk VERBATIM)
  endif()
  return()
endif()
option(TEMPEST_T3K_ONLY "Build only native Tempest 3000" OFF)
if(TEMPEST_T3K_ONLY)
  return()
endif()

# The Virtual Jaguar core (our local branch llamasoft-jaguar), built by its own CMake module.
set(VJ_LTO_ENABLED OFF)
function(vj_optimise target)
endfunction()
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/third_party/virtualjaguar/app/cmake")
include(VJCore)
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
  target_compile_options(vj_core PRIVATE -w)
  target_compile_options(vj_libchdr PRIVATE -w)
endif()

add_executable(t2k WIN32 src/main.cpp src/host.cpp src/settings.cpp src/volume.cpp src/audio_pace.cpp src/runlog.cpp src/t2k.cpp src/menu.cpp src/pixfont.cpp src/t2k_menu.cpp src/controls.cpp src/pads.cpp src/traps.cpp src/gpulog.cpp src/jagsurvey.cpp src/remaster.cpp src/perf.cpp src/xbr.cpp src/crt.cpp src/crt_menu.cpp src/t2k_native/collie.cpp src/t2k_native/flipper.cpp src/t2k_native/oracle.cpp res/t2k.rc)
target_link_libraries(t2k PRIVATE vj_core SDL3::SDL3-static)
target_compile_definitions(t2k PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(WIN32)
  target_link_libraries(t2k PRIVATE ws2_32 iphlpapi winmm)
endif()
# Tempest Collection launcher (tempest.exe): picks a game and starts its program (t2k.exe, t3k.exe) or Steam.
add_executable(tempest WIN32 src/launcher.cpp src/launcher_view.cpp src/pixfont.cpp src/menu.cpp src/controls.cpp src/launcher_sound.cpp src/steam_shortcut.cpp src/settings.cpp src/t3k_compress.cpp src/t3k_runtime/stb_vorbis.c ${JUKEBOX_SOURCES} res/t2k.rc)
target_include_directories(tempest PRIVATE src/t3k_runtime)   # stb_vorbis.c (the compression's check)
# libsndfile (LGPL) for the T3K disc compression's Vorbis encoder, loaded at run time: next to the launcher
add_custom_command(TARGET tempest POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/libsndfile/libsndfile_x64.dll"
          "${CMAKE_SOURCE_DIR}/third_party/libsndfile/COPYING" $<TARGET_FILE_DIR:tempest>)
target_link_libraries(tempest PRIVATE SDL3::SDL3-static t2kn_game atrac9)   # (t2kn_game: cmake/Tempest2kNative.cmake)
target_compile_definitions(tempest PRIVATE _CRT_SECURE_NO_WARNINGS)
if(WIN32)
  target_link_libraries(tempest PRIVATE winmm advapi32)
endif()

# TxK (PS Vita): the Vita3K libretro core is a separate DLL (tools\build_vita3k.bat -> build_vita3k\bin\Release\),
# loaded at run time. Firmware comes from vita_firmware\ (txk.exe links it into system\vita3k\ on first start).
add_executable(txk WIN32 src/txk_main.cpp src/txk_timing.cpp src/volume.cpp src/txk_menu.cpp src/lr_host.cpp src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp)
target_link_libraries(txk PRIVATE SDL3::SDL3-static opengl32)
target_compile_definitions(txk PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(WIN32)
  target_link_libraries(txk PRIVATE winmm)
endif()
add_custom_target(txk_runtime ALL
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/build_vita3k/bin/Release/vita3k_libretro.dll"
          "${CMAKE_BINARY_DIR}"
  DEPENDS txk)

# Tempest (1981 arcade): MAME's libretro core with the Tempest driver only (tools/build_mame.sh, MinGW gcc from the
# portable Strawberry Perl -> third_party/mame-libretro/tempest_libretro.dll), loaded at run time.
add_executable(t81 WIN32 src/t81_main.cpp src/volume.cpp src/t81_menu.cpp src/t81_vectors.cpp src/lr_host.cpp src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp src/crt.cpp src/crt_menu.cpp)
target_link_libraries(t81 PRIVATE SDL3::SDL3-static opengl32)
target_compile_definitions(t81 PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(WIN32)
  target_link_libraries(t81 PRIVATE winmm)
endif()
add_custom_target(t81_runtime ALL
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/mame-libretro/tempest_libretro.dll"
          "${CMAKE_BINARY_DIR}"
  DEPENDS t81)

include(cmake/Tempest2kNative.cmake)
