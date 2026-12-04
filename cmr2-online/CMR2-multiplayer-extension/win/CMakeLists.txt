# Windows-only helpers shared by the game DLLs: DirectPlay declarations and the log.
add_library(cmr2_win STATIC log.cpp safe_mem.cpp)
target_include_directories(cmr2_win PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cmr2_win PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(cmr2_win PRIVATE /W4 /wd4100)
