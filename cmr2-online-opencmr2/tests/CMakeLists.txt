# OpenCMR2's own LAN session (GPLv3, copied from OpenCMR2 for the tests only;
# see third_party/opencmr2-net/SKAD.md) plays the game in the tests.
find_package(Threads REQUIRED)
set(OPENCMR2_NET ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/opencmr2-net)
add_library(opencmr2_net_for_tests STATIC ${OPENCMR2_NET}/net/net_session.cpp)
target_include_directories(opencmr2_net_for_tests PUBLIC ${OPENCMR2_NET})
target_link_libraries(opencmr2_net_for_tests PUBLIC enet Threads::Threads)
if(MSVC)
    target_compile_options(opencmr2_net_for_tests PRIVATE /W0)
else()
    target_compile_options(opencmr2_net_for_tests PRIVATE -w)
endif()

add_executable(bridge_test bridge_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../bridge/bridge.cpp)
target_include_directories(bridge_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../bridge)
target_link_libraries(bridge_test PRIVATE cmr2_net opencmr2_net_for_tests)
set_target_properties(bridge_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
add_test(NAME bridge COMMAND bridge_test)
set_tests_properties(bridge PROPERTIES TIMEOUT 180)

# The macOS installer with stand-ins for osascript / launchctl (tests/installer_check.sh),
# with the bridge just built. On macOS this also runs it under the system's bash 3.2 and
# BSD awk / sed. Not on Windows: there "bash" may be WSL's launcher.
if(UNIX)
    add_test(NAME installer
             COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/installer_check.sh $<TARGET_FILE:cmr2online-bridge>)
    set_tests_properties(installer PROPERTIES TIMEOUT 120)
endif()
