cmake_minimum_required(VERSION 3.21)
project(cmr2-online LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the game folder gets one DLL and the server one exe, with no
# Visual C++ runtime to install.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# 32-bit build (windows-x86): everything, including the game extension (CMR2.exe
# is 32-bit) and the updater. 64-bit build (windows-x64): the server and the
# portable tests only.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(CMR2_GAME_DLLS ON)
else()
    set(CMR2_GAME_DLLS OFF)
endif()

enable_testing()
add_subdirectory(common)                          # protocol, rooms, ENet transport
add_subdirectory(CMR2-server)                     # cmr2-server.exe (+ console version)
if(CMR2_GAME_DLLS)
    add_subdirectory(CMR2-multiplayer-extension)  # dinput.dll for CMR2.exe + updater
endif()
# OpenCMR2-multiplayer-extension: planned (M5), see its README.md.
