# M0: dinput.dll that logs every DirectPlay call of the game and forwards it
# to the real DirectPlay. Built into bin/m0 (bin/ holds the M1 dinput.dll).
add_library(cmr2net_m0 SHARED
    dllmain.cpp
    probe_dplay.cpp
    probe_lobby.cpp
)
set_target_properties(cmr2net_m0 PROPERTIES
    OUTPUT_NAME dinput
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/m0
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/m0
)
target_compile_options(cmr2net_m0 PRIVATE /W4 /wd4100)
target_link_libraries(cmr2net_m0 PRIVATE cmr2_win ole32)
