cmake_minimum_required(VERSION 3.25)
project(MyWinZeroApp VERSION 0.1.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Consume WinZero either from a local checkout (-DWINZERO_DIR=C:/Main/Projects/WinZero)
# or automatically via FetchContent from GitHub.
set(WINZERO_DIR "" CACHE PATH "Optional path to local WinZero checkout")
set(WINZERO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WINZERO_BUILD_SETUP OFF CACHE BOOL "" FORCE)

if(WINZERO_DIR AND EXISTS "${WINZERO_DIR}/CMakeLists.txt")
    add_subdirectory("${WINZERO_DIR}" "${CMAKE_BINARY_DIR}/_winzero")
else()
    include(FetchContent)
    FetchContent_Declare(
        winzero
        GIT_REPOSITORY https://github.com/beanbo/WinZero.git
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(winzero)
endif()

winzero_init_toolchain()

winzero_add_app(MyWinZeroApp
    NAME "MyWinZeroApp"
    VERSION ${PROJECT_VERSION}
    DESCRIPTION "Instant native Windows 11 app powered by WinZero"
    PUBLISHER "beanbo"
    HOT_SOURCES
        src/main.cpp
    # Add cold-path .cpp files here (compiled at /O1 to minimize .exe size):
    # COLD_SOURCES
    #     src/settings_dialog.cpp
    # Opt-in WinZero modules (tray, images, settings, updater, net_lan):
    # MODULES
    #     tray settings
)
