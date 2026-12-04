# cmr2online-updater.exe: one exe with all the files inside (resources).
# Optional server address pre-filled in the window:
#   cmake --preset windows-x86 -DCMR2_DEFAULT_SERVER=serwer.example.com
set(CMR2_DEFAULT_SERVER "" CACHE STRING "Server address pre-filled in the updater")

set(UPDATER_DIR ${CMAKE_CURRENT_SOURCE_DIR})
get_filename_component(EXT_DIR ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
set(DINPUT_DLL ${CMAKE_BINARY_DIR}/bin/dinput.dll)
configure_file(payload.rc.in ${CMAKE_CURRENT_BINARY_DIR}/payload.rc @ONLY)
set(CMR2_UPDATER_RC ${CMAKE_CURRENT_BINARY_DIR}/payload.rc PARENT_SCOPE)
# The resource compiler reads the built dinput.dll and the third-party files:
# rebuild the resources when any of them changes.
file(GLOB THIRD_PARTY_FILES ${EXT_DIR}/third_party/*/*)
set(CMR2_UPDATER_RC_DEPENDS ${DINPUT_DLL} ${EXT_DIR}/dinput/cmr2net.ini ${UPDATER_DIR}/res/updater.ico
    ${THIRD_PARTY_FILES})
set(CMR2_UPDATER_RC_DEPENDS "${CMR2_UPDATER_RC_DEPENDS}" PARENT_SCOPE)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/payload.rc PROPERTIES OBJECT_DEPENDS "${CMR2_UPDATER_RC_DEPENDS}")

add_executable(cmr2online-updater WIN32
    updater_main.cpp
    installer.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/payload.rc
    res/updater.manifest
)
set_target_properties(cmr2online-updater PROPERTIES
    OUTPUT_NAME cmr2online-updater
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_include_directories(cmr2online-updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cmr2online-updater PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    "CMR2_DEFAULT_SERVER=L\"${CMR2_DEFAULT_SERVER}\"")
target_compile_options(cmr2online-updater PRIVATE /W4 /utf-8)
target_link_libraries(cmr2online-updater PRIVATE cmr2_ui comctl32 shell32 ole32 advapi32 user32)
add_dependencies(cmr2online-updater cmr2net)
