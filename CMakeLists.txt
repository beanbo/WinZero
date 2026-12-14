cmake_minimum_required(VERSION 3.25)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" WINZERO_SEMVER LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
string(REGEX MATCH "^[0-9]+[.][0-9]+[.][0-9]+" WINZERO_NUMERIC "${WINZERO_SEMVER}")
project(WinZero VERSION "${WINZERO_NUMERIC}" LANGUAGES C CXX RC)

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "WinZero requires MSVC-compatible x64 or ARM64")
endif()
# Directory scope only. Consumers keep their own optimization and runtime flags.
string(REPLACE "/O2" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
configure_file(cmake/sdk_version.h.in include/winzero/version.h @ONLY)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
set(WINZERO_STRICT ON)
include(WinZeroApp)
_wz_version("${WINZERO_SEMVER}")
winzero_init_toolchain()

set(_WZ_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_WZ_IS_TOP_LEVEL ON)
endif()

option(WINZERO_BUILD_EXAMPLES "Build WinZero minimal template and showcase app" ${_WZ_IS_TOP_LEVEL})
option(WINZERO_BUILD_SETUP "Build self-extracting Setup.exe for showcase app" ${_WZ_IS_TOP_LEVEL})

if(_WZ_IS_TOP_LEVEL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

# ==============================================================================
# Core library (Hot path: /O2) — Window, DirectWrite->GDI Canvas, UI, Platform
# ==============================================================================
add_library(winzero_base STATIC core/src/blocks.cpp core/src/base.cpp core/src/runtime.cpp)
add_library(winzero::base ALIAS winzero_base)
winzero_apply_compile_options(winzero_base HOT)
target_include_directories(winzero_base PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/include>")
target_include_directories(winzero_base PUBLIC "$<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>")
target_link_libraries(winzero_base PUBLIC bcrypt delayimp)
target_link_options(winzero_base INTERFACE /DELAYLOAD:bcrypt.dll)

add_library(winzero_core STATIC
    core/src/platform.cpp
    core/src/canvas.cpp
    core/src/ui.cpp
    core/src/window.cpp
    core/src/region.cpp
    core/src/table.cpp
    core/src/accessibility.cpp
    core/src/dialogs.cpp
)
add_library(winzero::core ALIAS winzero_core)
# Optimize window management and controls for size while keeping the rasterizer hot.
winzero_apply_compile_options(winzero_core COLD)
set_property(SOURCE core/src/canvas.cpp APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:/Ot>")
target_include_directories(winzero_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/include>"
)
target_link_libraries(winzero_core PUBLIC
    winzero::base user32 gdi32 comctl32 dwmapi dwrite ole32 shell32 imm32 advapi32 uxtheme bcrypt delayimp
)
if(MSVC)
    target_link_options(winzero_core INTERFACE
        /DELAYLOAD:comctl32.dll
        /DELAYLOAD:advapi32.dll
        /DELAYLOAD:dwrite.dll
        /DELAYLOAD:ole32.dll
        /DELAYLOAD:shell32.dll
        /DELAYLOAD:imm32.dll
        /DELAYLOAD:uxtheme.dll
        /DELAYLOAD:bcrypt.dll
    )
endif()

# ==============================================================================
# Optional Modules (Cold path: /O1 — linked only when selected)
# ==============================================================================

# 1. tray — System tray icon, popup menu, global hotkeys
set(_optional "")
if(NOT PROJECT_IS_TOP_LEVEL)
    set(_optional EXCLUDE_FROM_ALL)
endif()
add_library(winzero_tray STATIC ${_optional}
    modules/tray/src/tray.cpp
)
add_library(winzero::tray ALIAS winzero_tray)
winzero_apply_compile_options(winzero_tray COLD)
target_include_directories(winzero_tray PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/modules/tray/include>")
target_link_libraries(winzero_tray PUBLIC winzero::core shell32 user32)
if(MSVC)
    target_link_options(winzero_tray INTERFACE /DELAYLOAD:shell32.dll)
endif()

# 2. images — Delay-loaded WIC image decode/encode + CPU area/bilinear resize
# Keep WIC glue small and compile just the verified area/bilinear loops for speed.
add_library(winzero_resize OBJECT ${_optional} modules/images/src/resize.cpp)
winzero_apply_compile_options(winzero_resize HOT)
target_link_libraries(winzero_resize PRIVATE winzero::core)
target_include_directories(winzero_resize PRIVATE modules/images/include)
add_library(winzero_images STATIC ${_optional}
    $<TARGET_OBJECTS:winzero_resize>
    modules/images/src/images.cpp
    modules/images/src/preview.cpp
)
add_library(winzero::images ALIAS winzero_images)
winzero_apply_compile_options(winzero_images COLD)
target_include_directories(winzero_images PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/modules/images/include>")
target_link_libraries(winzero_images PUBLIC winzero::core windowscodecs ole32)
if(MSVC)
    target_link_options(winzero_images INTERFACE /DELAYLOAD:windowscodecs.dll /DELAYLOAD:ole32.dll)
endif()

# 3. settings — Zero-dep UTF-8 INI store, HKCU registry, Windows autostart, CPU/RAM stats
add_library(winzero_settings STATIC ${_optional}
    modules/settings/src/settings.cpp
    modules/settings/src/decimal.cpp
)
add_library(winzero::settings ALIAS winzero_settings)
winzero_apply_compile_options(winzero_settings COLD)
target_include_directories(winzero_settings PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/modules/settings/include>")
target_link_libraries(winzero_settings PUBLIC winzero::core advapi32)

# 4. updater — WinHTTP GitHub Releases checker + SHA-256 verification + manual notifications
add_library(winzero_updater STATIC ${_optional}
    modules/updater/src/updater.cpp
)
add_library(winzero::updater ALIAS winzero_updater)
winzero_apply_compile_options(winzero_updater COLD)
target_include_directories(winzero_updater PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/modules/updater/include>")
target_link_libraries(winzero_updater PUBLIC winzero::core winhttp bcrypt shell32)
if(MSVC)
    target_link_options(winzero_updater INTERFACE /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll /DELAYLOAD:shell32.dll)
endif()

# 5. net_lan — Zero-dep WinSock2 HTTP/1.1 + RFC6455 WebSocket server, LAN IP, Firewall status, QR
add_library(winzero_net_lan STATIC ${_optional}
    modules/net_lan/src/http_server.cpp
    modules/net_lan/src/lan_firewall.cpp
    modules/net_lan/src/qr.cpp
    third_party/qrcodegen/qrcodegen.cpp
)
add_library(winzero::net_lan ALIAS winzero_net_lan)
winzero_apply_compile_options(winzero_net_lan COLD)
set_source_files_properties(third_party/qrcodegen/qrcodegen.cpp PROPERTIES COMPILE_OPTIONS "/wd4244;/wd4267;/wd4146")
target_include_directories(winzero_net_lan
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/modules/net_lan/include>"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/qrcodegen"
)
target_link_libraries(winzero_net_lan PUBLIC winzero::core ws2_32 iphlpapi ole32 oleaut32 shell32 bcrypt)
if(MSVC)
    target_link_options(winzero_net_lan INTERFACE
        /DELAYLOAD:ws2_32.dll
        /DELAYLOAD:iphlpapi.dll
        /DELAYLOAD:ole32.dll
        /DELAYLOAD:oleaut32.dll
        /DELAYLOAD:shell32.dll
        /DELAYLOAD:bcrypt.dll
    )
endif()

# Convenience umbrella target linking every optional module
add_library(winzero_all INTERFACE)
add_library(winzero::all ALIAS winzero_all)
target_link_libraries(winzero_all INTERFACE
    winzero::core
    winzero::tray
    winzero::images
    winzero::settings
    winzero::updater
    winzero::net_lan
)

# ==============================================================================
# Examples & Templates (only built when WinZero is the top-level project)
# ==============================================================================
if(WINZERO_BUILD_EXAMPLES)
    winzero_add_headless(WinZeroHeadless templates/headless/main.cpp VERSION "${WINZERO_SEMVER}")
    option(WINZERO_REALTIME "SDL3 GPU preview" OFF)
    if(WINZERO_REALTIME)
        winzero_add_realtime(WinZeroRealtime templates/realtime/main.cpp VERSION "${WINZERO_SEMVER}")
        target_include_directories(WinZeroRealtime PRIVATE templates/headless)
    endif()
    winzero_add_app(WinZeroLogViewer NAME "Log viewer" VERSION "${WINZERO_SEMVER}"
        HOT_SOURCES examples/log_viewer/main.cpp MODULES images)
    winzero_add_app(WinZeroDialogs VERSION "${WINZERO_SEMVER}" HOT_SOURCES examples/dialogs/main.cpp)
    winzero_add_app(WinZeroMinimal
        NAME "WinZeroMinimal"
        VERSION "${WINZERO_SEMVER}"
        DESCRIPTION "Minimal WinZero starter template (core only)"
        PUBLISHER "beanbo"
        HOT_SOURCES templates/starter/src/main.cpp
    )

    winzero_add_app(WinZeroShowcase
        NAME "WinZeroShowcase"
        VERSION "${WINZERO_SEMVER}"
        DESCRIPTION "WinZero full-module showcase (core + tray + images + settings + updater + net_lan)"
        PUBLISHER "beanbo"
        HOT_SOURCES examples/showcase/src/main.cpp
        MODULES tray images settings updater net_lan
    )

    target_link_options(WinZeroShowcase PRIVATE "/MAP:${CMAKE_BINARY_DIR}/Showcase-$<CONFIG>.map")
    if(WINZERO_BUILD_SETUP)
        winzero_add_setup(WinZeroShowcase-Setup
            APP_TARGET WinZeroShowcase
            NAME "WinZeroShowcase"
            VERSION "${WINZERO_SEMVER}"
            PUBLISHER "beanbo"
            HOMEPAGE "https://github.com/beanbo/WinZero"
            DESCRIPTION "WinZero Showcase Application"
        )
    endif()
endif()
if(PROJECT_IS_TOP_LEVEL AND WINZERO_BUILD_EXAMPLES)
    include(CTest)
    if(BUILD_TESTING)
        include(tests/tests.cmake)
    endif()
endif()

if(PROJECT_IS_TOP_LEVEL)
    include(cmake/install.cmake)
endif()
