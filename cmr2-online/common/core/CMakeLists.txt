# Portable protocol, server room logic and client session (no Windows headers):
# shared by the game DLL, cmr2-server and later OpenCMR2.
add_library(cmr2_core STATIC
    protocol.cpp
    game_messages.cpp
    server_core.cpp
    direct_paths.cpp
    client_session.cpp
    local_link.cpp
)
target_include_directories(cmr2_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
    target_compile_options(cmr2_core PRIVATE /W4)
else()
    target_compile_options(cmr2_core PRIVATE -Wall -Wextra)
endif()
