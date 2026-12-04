# ENet transport: client link (game DLL, later OpenCMR2) and server host.
add_library(cmr2_net STATIC enet_link.cpp enet_server.cpp)
target_include_directories(cmr2_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cmr2_net PUBLIC cmr2_core enet)
find_package(Threads REQUIRED)
target_link_libraries(cmr2_net PUBLIC Threads::Threads)
if(MSVC)
    target_compile_options(cmr2_net PRIVATE /W4)
endif()
