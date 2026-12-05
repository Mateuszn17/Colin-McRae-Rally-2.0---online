cmake_minimum_required(VERSION 3.21)
project(cmr2-online-opencmr2 LANGUAGES C CXX)

# CMR2 Online for OpenCMR2: the bridge that connects OpenCMR2 (official or
# the version with a lobby, github.com/prbartosh/cmr2) to a CMR2 Online server,
# plus its macOS installer.
# Builds on macOS (the target), Linux and Windows (development and tests).

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

enable_testing()

# Protocol, client session and ENet: a copy of cmr2-online/common (see
# third_party/cmr2-online-common/SKAD.md); the server is in cmr2-online.
set(COMMON ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cmr2-online-common)
add_subdirectory(${COMMON}/third_party common/third_party)
add_subdirectory(${COMMON}/core common/core)
add_subdirectory(${COMMON}/net common/net)

add_executable(cmr2online-bridge bridge/main.cpp bridge/bridge.cpp)
target_include_directories(cmr2online-bridge PRIVATE bridge)
target_link_libraries(cmr2online-bridge PRIVATE cmr2_net)
set_target_properties(cmr2online-bridge PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(MSVC)
    target_compile_options(cmr2online-bridge PRIVATE /W4 /utf-8)
else()
    target_compile_options(cmr2online-bridge PRIVATE -Wall -Wextra)
endif()

add_subdirectory(tests)
