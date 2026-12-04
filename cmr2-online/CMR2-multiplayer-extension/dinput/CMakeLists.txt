# dinput.dll for CMR2.exe with the DirectPlay imitation (copy next to CMR2.exe).
add_library(cmr2net SHARED
    dllmain.cpp
    config.cpp
    address_dialog.cpp
    net_dplay.cpp
    net_lobby.cpp
)
set_target_properties(cmr2net PROPERTIES
    OUTPUT_NAME dinput
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
)
target_compile_options(cmr2net PRIVATE /W4 /wd4100 /utf-8)
target_link_libraries(cmr2net PRIVATE cmr2_net cmr2_win cmr2_ui ole32 advapi32 user32)
