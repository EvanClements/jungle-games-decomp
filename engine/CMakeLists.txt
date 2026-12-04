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
  src/res/res.c
  src/script/stream.c
  src/script/expr.c
  src/script/runtime.c
  src/script/scene.c
)
target_include_directories(jungle PUBLIC include)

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
jg_add_test(test_sprite)
jg_add_test(test_res)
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

# --- player executable (needs SDL3; auto-skips if absent) ---
find_package(SDL3 QUIET)
if(SDL3_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.c" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/sdl3.c")
  add_executable(jungle_player src/main.c src/platform/sdl3.c)
  target_link_libraries(jungle_player PRIVATE jungle SDL3::SDL3)
  set_target_properties(jungle_player PROPERTIES OUTPUT_NAME jungle)
else()
  message(STATUS "SDL3 not found (or player sources not yet added) - skipping the jungle player executable")
endif()
