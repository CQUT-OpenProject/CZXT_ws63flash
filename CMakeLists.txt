cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0091 NEW)
project(ws63flash VERSION 0.4.1 LANGUAGES C)

if(DEFINED WS63_RELEASE_TAG AND NOT WS63_RELEASE_TAG STREQUAL "v${PROJECT_VERSION}")
  message(FATAL_ERROR "Expected tag v${PROJECT_VERSION}, got ${WS63_RELEASE_TAG}")
endif()
add_compile_definitions(WS63_VERSION="${PROJECT_VERSION}")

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
  src/firmware/fwpkg.c
  src/platform/serial.c
  src/crypto/sha256_min.c
)
target_include_directories(ws63core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(ws63flash
  src/app/ws63flash.c src/cli/ws63sign.c src/cli/ws63fwpkg.c src/cli/inspect.c
  src/blob/ws63_loaderboot_signed.c
)
target_link_libraries(ws63flash PRIVATE ws63core)
if(APPLE)
  target_link_libraries(ws63flash PRIVATE "-framework IOKit" "-framework CoreFoundation")
elseif(WIN32)
  target_link_libraries(ws63flash PRIVATE setupapi advapi32)
endif()

install(TARGETS ws63flash RUNTIME DESTINATION bin)
install(FILES LICENSE DESTINATION share/doc/ws63flash)
if(UNIX)
  install(FILES man/ws63flash.1 DESTINATION share/man/man1)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(test_core tests/test_core.c)
  target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(test_core PRIVATE ws63core)
  add_test(NAME core COMMAND test_core)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME integration COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_integration.py $<TARGET_FILE:ws63flash>)
  endif()
  add_test(NAME cli
    COMMAND ${CMAKE_COMMAND}
      -DWS63FLASH=$<TARGET_FILE:ws63flash>
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-test
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.cmake)
endif()
