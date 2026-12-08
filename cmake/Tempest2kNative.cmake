# Native Tempest 2000 (t2k_native.exe): Frogacuda's reconstruction of the Jaguar game in C++ (src/t2k_runtime/game,
# received 2026-12-08), with his collection front end (src/t2k_runtime/app) on the collection's shared menu /
# settings / controls (src/). The cartridge image supplies the game's data; no emulator is involved.
# Its own Direct3D 11 renderer (Enhanced graphics) is Windows-only; elsewhere SDL's renderer shows Original.
file(GLOB T2KN_GAME_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/t2k_runtime/game/*.cpp")
add_library(t2kn_game STATIC ${T2KN_GAME_SOURCES})
target_include_directories(t2kn_game PUBLIC "${CMAKE_SOURCE_DIR}/src/t2k_runtime/game")
target_compile_definitions(t2kn_game PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)

add_executable(t2k_native WIN32 src/t2k_runtime/app/collection/main.cpp src/t2k_runtime/app/collection/collection_menu.cpp
  src/settings.cpp src/volume.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp
  src/remaster.cpp src/perf.cpp src/crt.cpp src/crt_menu.cpp src/t2kn_remaster.cpp src/t2kn_view.cpp src/t2kn_gpu.cpp
  src/t2kn_sampler.cpp res/t2k.rc)
# Debug information in a .pdb beside the exe (no cost when running; the packaging copies the exe only): names for
# the test sampler (T2KN_SAMPLE, src/t2kn_sampler.cpp) and for crash reports.
if(WIN32)
  target_compile_options(t2kn_game PRIVATE -g -gcodeview)
  target_compile_options(t2k_native PRIVATE -g -gcodeview)
  target_link_options(t2k_native PRIVATE -g)
endif()
# Graphics: Remaster = our renderer (remaster.cpp, built without the emulator: REMASTER_NATIVE; t2kn_remaster.h).
# app/collection first: its t2k_menu.h-free headers; src/ supplies menu.h, settings.h, t2k_menu.h (identical to his).
target_include_directories(t2k_native PRIVATE "${CMAKE_SOURCE_DIR}/src/t2k_runtime/app/collection"
  "${CMAKE_SOURCE_DIR}/src/t2k_runtime/app" "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(t2k_native PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES REMASTER_NATIVE)
target_link_libraries(t2k_native PRIVATE t2kn_game SDL3::SDL3-static)
if(WIN32)
  target_link_libraries(t2k_native PRIVATE d3d11 d3dcompiler winmm)
endif()

# Save states replay exactly (skips without the cartridge beside the sources).
add_executable(t2kn_state_test tests/t2kn_state.cpp)
target_link_libraries(t2kn_state_test PRIVATE t2kn_game)
target_compile_definitions(t2kn_state_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(BUILD_TESTING)
  add_test(NAME t2kn_state COMMAND t2kn_state_test "${CMAKE_SOURCE_DIR}/Tempest 2000 (1994).jag")
endif()

# Frogacuda's pictures unchanged: every picture's hash with our game sources (t2kn_pictures_test) and, configured
# with -DT2KN_REFERENCE=<his game sources as received>, with his (t2kn_pictures_ref). tools/t2kn_pictures_check.py.
add_executable(t2kn_pictures_test tests/t2kn_pictures.cpp)
target_link_libraries(t2kn_pictures_test PRIVATE t2kn_game)
target_compile_definitions(t2kn_pictures_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES T2KN_ROLES)
set(T2KN_REFERENCE "" CACHE PATH "Frogacuda's native T2K game sources as received (a checkout), for t2kn_pictures_ref")
if(T2KN_REFERENCE)
  file(GLOB T2KN_REF_SOURCES CONFIGURE_DEPENDS "${T2KN_REFERENCE}/*.cpp")
endif()
if(T2KN_REF_SOURCES)   # (the checkout may be gone: logs\ cleaned)
  add_library(t2kn_game_ref STATIC ${T2KN_REF_SOURCES})
  target_include_directories(t2kn_game_ref PUBLIC "${T2KN_REFERENCE}")
  target_compile_definitions(t2kn_game_ref PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  add_executable(t2kn_pictures_ref tests/t2kn_pictures.cpp)
  target_link_libraries(t2kn_pictures_ref PRIVATE t2kn_game_ref)
  target_compile_definitions(t2kn_pictures_ref PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
endif()
