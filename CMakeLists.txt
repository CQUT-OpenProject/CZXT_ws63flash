cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0091 NEW)
project(ws63flash VERSION 0.4.0 LANGUAGES C)

add_compile_definitions(WS63_VERSION="${PROJECT_VERSION}-dev")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(MSVC)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  add_compile_options(/W4 /permissive-)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(ws63core STATIC
  src/serial.c
  src/sha256_min.c
)
target_include_directories(ws63core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(ws63flash
  src/ws63flash.c
  src/blob/ws63_loaderboot_signed.c
)
target_link_libraries(ws63flash PRIVATE ws63core)

add_executable(ws63fwpkg src/ws63fwpkg.c)
target_include_directories(ws63fwpkg PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(ws63sign
  src/ws63sign.c
  src/sha256_min.c
)
target_include_directories(ws63sign PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

install(TARGETS ws63flash ws63fwpkg ws63sign RUNTIME DESTINATION bin)

install(FILES LICENSE DESTINATION share/doc/ws63flash)
if(UNIX)
  install(FILES man/ws63flash.1 man/ws63fwpkg.1 man/ws63sign.1 DESTINATION share/man/man1)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(test_core tests/test_core.c src/sha256_min.c)
  target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME core COMMAND test_core)
  add_test(NAME cli
    COMMAND ${CMAKE_COMMAND}
      -DWS63FWPKG=$<TARGET_FILE:ws63fwpkg>
      -DWS63SIGN=$<TARGET_FILE:ws63sign>
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-test
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.cmake)
endif()
