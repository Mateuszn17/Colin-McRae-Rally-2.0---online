# CMR2 multiplayer extension: everything that goes into the folder of the
# original game (32-bit, like CMR2.exe).
#   win/           - DirectPlay declarations, log, safe memory access (shared by the DLLs)
#   dinput/        - dinput.dll: DirectPlay imitation talking to cmr2-server
#   updater/       - cmr2online-updater.exe: installs the extension, SilentPatch and dgVoodoo
#   third_party/   - SilentPatch CMR2 and dgVoodoo 2 files (see SKAD.md in each)
#   tools/m0-probe - M0 research DLL (logs the game's DirectPlay calls)
add_subdirectory(win)
add_subdirectory(dinput)
add_subdirectory(tools/m0-probe)
add_subdirectory(updater)

# M0 probe: loads bin/m0/dinput.dll like the game does.
add_executable(m0_probe_test tests/m0_probe_test.cpp)
set_target_properties(m0_probe_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/m0)
target_link_libraries(m0_probe_test PRIVATE cmr2_win ole32)
add_dependencies(m0_probe_test cmr2net_m0)
add_test(NAME m0_probe COMMAND m0_probe_test WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/bin/m0)
set_tests_properties(m0_probe PROPERTIES SKIP_RETURN_CODE 77)

# The DirectPlay imitation through bin/dinput.dll, called through raw vtable
# offsets like CMR2.exe, against a real ENet server on 127.0.0.1.
add_executable(cmr2net_test tests/cmr2net_test.cpp)
set_target_properties(cmr2net_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(cmr2net_test PRIVATE cmr2_win cmr2_net ole32)
add_dependencies(cmr2net_test cmr2net)
add_test(NAME cmr2net COMMAND cmr2net_test WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# The updater's install / restore on a made-up game folder (same resources).
# Source file properties are per directory: repeat the dependencies here.
set_source_files_properties(${CMR2_UPDATER_RC} PROPERTIES OBJECT_DEPENDS "${CMR2_UPDATER_RC_DEPENDS}")
add_executable(updater_test tests/updater_test.cpp updater/installer.cpp ${CMR2_UPDATER_RC})
set_target_properties(updater_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_include_directories(updater_test PRIVATE updater)
target_compile_definitions(updater_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(updater_test PRIVATE /W4 /utf-8)
target_link_libraries(updater_test PRIVATE cmr2_ui advapi32)
add_dependencies(updater_test cmr2net)
add_test(NAME updater COMMAND updater_test)
