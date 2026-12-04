# Shared by the server and the game extensions: protocol, room logic, client
# session (core, portable) and the ENet transport (net).
add_subdirectory(third_party)
add_subdirectory(core)
add_subdirectory(net)

# Interface language (Polish / English) of the Windows programs; header only.
add_library(cmr2_ui INTERFACE)
target_include_directories(cmr2_ui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/ui)

# Protocol + server rooms + client sessions, without DirectPlay.
add_executable(core_test tests/core_test.cpp)
set_target_properties(core_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(core_test PRIVATE cmr2_core)
add_test(NAME core COMMAND core_test)

# The same over UDP: a real ENet server on localhost and ENet clients.
add_executable(net_test tests/net_test.cpp)
set_target_properties(net_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(net_test PRIVATE cmr2_net)
add_test(NAME net COMMAND net_test)

# Protection of a server open to the internet: message filter, limits, blocking.
add_executable(security_test tests/security_test.cpp)
set_target_properties(security_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(security_test PRIVATE cmr2_net)
add_test(NAME security COMMAND security_test)

# "Host checks" rooms (OpenCMR2 bridge): the host keeps the password.
add_executable(host_check_test tests/host_check_test.cpp)
set_target_properties(host_check_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(host_check_test PRIVATE cmr2_net)
add_test(NAME host_check COMMAND host_check_test)

# Direct connections between players (car states without the server).
add_executable(direct_test tests/direct_test.cpp)
set_target_properties(direct_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
target_link_libraries(direct_test PRIVATE cmr2_net)
add_test(NAME direct COMMAND direct_test)
set_tests_properties(direct PROPERTIES TIMEOUT 120)
