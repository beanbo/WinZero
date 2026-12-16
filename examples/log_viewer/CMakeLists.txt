cmake_minimum_required(VERSION 3.25)
project(WinZeroLogViewer VERSION 1.2.0 LANGUAGES CXX RC)
find_package(WinZero CONFIG REQUIRED COMPONENTS core images)
winzero_init_toolchain()
include("${WinZero_SCRIPTS_DIR}/../cmake/WinZeroCpp23.cmake")
winzero_add_app(WinZeroLogViewer NAME "Log viewer" VERSION "1.2.0"
    HOT_SOURCES main.cpp MODULES images)
enable_testing()
add_test(NAME log-action COMMAND WinZeroLogViewer --bench-phase2 --bench-out=log-frame.json)
