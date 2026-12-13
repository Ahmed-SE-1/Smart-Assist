# Host-side tests for local_control_engine.hpp (no ESP32 hardware needed).
#
# Needs a HOST C++17 compiler (MSVC, MinGW-w64 GCC or clang); the Xtensa
# cross-compiler cannot run these tests. mbedTLS is built from the copy
# bundled with ESP-IDF and ArduinoJson comes from the pinned managed component.
#
#   cmake -S firmware/main_controller/test -B .tmp/host_tests -DIDF_PATH=%IDF_PATH%
#   cmake --build .tmp/host_tests --config Release
#   ctest --test-dir .tmp/host_tests -C Release --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(smartassist_local_control_host_tests CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT IDF_PATH)
  set(IDF_PATH "$ENV{IDF_PATH}")
endif()
set(MBEDTLS_DIR "${IDF_PATH}/components/mbedtls/mbedtls")
if(NOT EXISTS "${MBEDTLS_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "mbedTLS source not found; pass -DIDF_PATH=<esp-idf-v5.1.4>")
endif()
set(ARDUINOJSON_DIR "${CMAKE_CURRENT_LIST_DIR}/../idf_project/managed_components/bblanchon__arduinojson/src")
if(NOT EXISTS "${ARDUINOJSON_DIR}/ArduinoJson.h")
  message(FATAL_ERROR "Pinned ArduinoJson component is missing")
endif()

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory("${MBEDTLS_DIR}" mbedtls EXCLUDE_FROM_ALL)

enable_testing()
add_executable(local_control_test local_control_test.cpp)
target_include_directories(local_control_test PRIVATE
  "${CMAKE_CURRENT_LIST_DIR}/.."
  "${ARDUINOJSON_DIR}")
target_link_libraries(local_control_test PRIVATE mbedcrypto)
# assert() must stay active in every configuration.
target_compile_options(local_control_test PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
add_test(NAME local_control_test COMMAND local_control_test)
