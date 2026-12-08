cmake_minimum_required(VERSION 3.20)
project(jungle C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /WX)
else()
  add_compile_options(-Wall -Wextra -Werror)
endif()

# --- engine library (SDL-free) ---
add_library(jungle STATIC
  src/error.c
  src/res/lzw.c
  src/res/rle.c
  src/res/blit.c
  src/res/palette.c
  src/res/audio.c
  src/res/mixer.c
  src/res/container.c
  src/res/sprite.c
  src/res/json.c
  src/res/png.c
  src/res/assets.c
  src/res/res.c
  src/res/residency.c
  src/script/stream.c
  src/script/expr.c
  src/script/runtime.c
  src/script/scene.c
)
target_include_directories(jungle PUBLIC include)

# zlib is for one thing: the paletted PNGs that the archival export writes
# (jungle/png.h). Optional, because the engine is useful without converted
# assets -- every test that does not ask for them passes either way. When it is
# missing, jg_png_supported() is false and jg_assets_open() fails with the
# reason; tests/assets_gate.py skips.
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  target_link_libraries(jungle PUBLIC ZLIB::ZLIB)
  target_compile_definitions(jungle PUBLIC JG_HAVE_ZLIB=1)
  message(STATUS "zlib ${ZLIB_VERSION_STRING} found - converted-asset (PNG) loading enabled")
else()
  message(STATUS "zlib NOT found - converted-asset (PNG) loading disabled")
endif()

# The trig/geometry builtins use libm (sqrt, atan2, cos, sin). glibc needs it
# linked explicitly; MSVC and macOS do not have a separate libm.
if(NOT WIN32 AND NOT APPLE)
  find_library(JG_MATH_LIBRARY m)
  if(JG_MATH_LIBRARY)
    target_link_libraries(jungle PUBLIC ${JG_MATH_LIBRARY})
  endif()
endif()

# --- tests ---
enable_testing()
add_library(jungle_testsupport STATIC tests/lzw_encode.c)
target_include_directories(jungle_testsupport PUBLIC include tests)

function(jg_add_test name)
  add_executable(${name} tests/${name}.c)
  target_link_libraries(${name} PRIVATE jungle jungle_testsupport)
  target_include_directories(${name} PRIVATE tests)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

jg_add_test(test_smoke)
jg_add_test(test_blit)
jg_add_test(test_lzw)
jg_add_test(test_runs)
jg_add_test(test_rle)
jg_add_test(test_palette)
jg_add_test(test_container)
jg_add_test(test_assets)
# 77 = "json passed, but this build has no zlib so PNG/manifest could not run"
set_tests_properties(test_assets PROPERTIES SKIP_RETURN_CODE 77)
jg_add_test(test_sprite)
jg_add_test(test_res)
jg_add_test(test_residency)
jg_add_test(test_corpus)
set_tests_properties(test_corpus PROPERTIES SKIP_RETURN_CODE 77)
jg_add_test(test_stream)
jg_add_test(test_expr)
jg_add_test(test_runtime)
jg_add_test(test_scene)
set_tests_properties(test_scene PROPERTIES SKIP_RETURN_CODE 77)
jg_add_test(test_audio)
set_tests_properties(test_audio PROPERTIES SKIP_RETURN_CODE 77)
jg_add_test(test_walk_corpus)
set_tests_properties(test_walk_corpus PROPERTIES SKIP_RETURN_CODE 77)

# --- headless frame dump (oracle comparison harness) ---
add_executable(jg_dump_frame tools/dump_frame.c)
target_link_libraries(jg_dump_frame PRIVATE jungle)

find_package(Python3 COMPONENTS Interpreter QUIET)

add_executable(jg_dump_audio tools/dump_audio.c)
target_link_libraries(jg_dump_audio PRIVATE jungle)

# --- converted-asset gate: manifest+PNG render vs container render ---
# Exports each container, renders it both ways and requires byte-identical
# frames (tests/assets_gate.py). Exits 77 without the containers, python3 or a
# zlib-enabled build.
if(Python3_FOUND)
  add_test(NAME assets_gate
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/assets_gate.py
            $<TARGET_FILE:jg_dump_frame>
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/assets7l.py
            $<TARGET_FILE:jg_dump_audio>)
  set_tests_properties(assets_gate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
endif()

# --- script-pack gate: a scene rendered from the pack must be identical ---
# tools/pack7l.py strips the media, the export supplies it, and the frame plus
# the scene statistics have to match the original container exactly
# (tests/pack_gate.py).
if(Python3_FOUND)
  add_test(NAME pack_gate
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pack_gate.py
            $<TARGET_FILE:jg_dump_frame>
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/pack7l.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/assets7l.py)
  set_tests_properties(pack_gate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
endif()

# --- oracle gate: engine frame vs a capture of the original game ---
# Needs the shipped containers (JUNGLE_DATA), a captured reference frame
# (JUNGLE_ORACLE_REF) and Pillow; exits 77 so ctest reports it as skipped when
# any of those is missing. See engine/tests/oracle_gate.py and
# findings/oracle.md.
if(Python3_FOUND)
  add_test(NAME oracle_menu
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/oracle_gate.py
            $<TARGET_FILE:jg_dump_frame>
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/compare_frames.py)
  set_tests_properties(oracle_menu PROPERTIES SKIP_RETURN_CODE 77)
endif()

# --- player executable (needs SDL3; auto-skips if absent) ---
find_package(SDL3 QUIET)
if(SDL3_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.c" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/sdl3.c")
  add_executable(jungle_player src/main.c src/platform/sdl3.c)
  target_link_libraries(jungle_player PRIVATE jungle SDL3::SDL3)
  set_target_properties(jungle_player PROPERTIES OUTPUT_NAME jungle)
else()
  message(STATUS "SDL3 not found (or player sources not yet added) - skipping the jungle player executable")
endif()

# --- player gate: the SDL window presents what the headless renderer draws ---
# Runs build/jungle on a private 640x480 Xvfb display, grabs the window
# (ImageMagick `import`), inverts it back to palette indices and requires the
# best jg_dump_frame tick in a 1 s window to agree on >= 95% of pixels
# (tools/player_shot.py --compare). This is the only test of the present path:
# palette LUT, texture upload, window size and the audio pump. Exits 77 when
# Xvfb/import/Pillow/the SDL player are missing or JUNGLE_DATA is unset.
if(Python3_FOUND AND TARGET jungle_player)
  add_test(NAME player_gate
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/player_shot.py
            --scene JUNGMAIN.BIN --ms 1200 --compare --window-ms 500
            --out ${CMAKE_CURRENT_BINARY_DIR}/player_gate.png)
  set_tests_properties(player_gate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
