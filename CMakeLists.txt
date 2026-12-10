cmake_minimum_required(VERSION 3.25)
project(WinZero VERSION 0.1.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(WinZeroApp)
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
add_library(winzero_core STATIC
    core/src/platform.cpp
    core/src/canvas.cpp
    core/src/ui.cpp
    core/src/window.cpp
)
add_library(winzero::core ALIAS winzero_core)
winzero_apply_compile_options(winzero_core HOT)
target_include_directories(winzero_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/core/include"
)
target_link_libraries(winzero_core PUBLIC
    user32 gdi32 dwmapi dwrite ole32 shell32 imm32 advapi32 uxtheme bcrypt delayimp
)
if(MSVC)
    target_link_options(winzero_core INTERFACE
        /DELAYLOAD:dwrite.dll
        /DELAYLOAD:ole32.dll
        /DELAYLOAD:shell32.dll
        /DELAYLOAD:imm32.dll
        /DELAYLOAD:uxtheme.dll
        /DELAYLOAD:bcrypt.dll
    )
endif()

# ==============================================================================
# Optional Modules (Cold path: /O1 — zero cost unless explicitly linked!)
# ==============================================================================

# 1. tray — System tray icon, popup menu, global hotkeys
add_library(winzero_tray STATIC EXCLUDE_FROM_ALL
    modules/tray/src/tray.cpp
)
add_library(winzero::tray ALIAS winzero_tray)
winzero_apply_compile_options(winzero_tray COLD)
target_include_directories(winzero_tray PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/modules/tray/include")
target_link_libraries(winzero_tray PUBLIC winzero::core shell32 user32)
if(MSVC)
    target_link_options(winzero_tray INTERFACE /DELAYLOAD:shell32.dll)
endif()

# 2. images — Delay-loaded WIC image decode/encode + CPU area/bilinear resize
add_library(winzero_images STATIC EXCLUDE_FROM_ALL
    modules/images/src/images.cpp
)
add_library(winzero::images ALIAS winzero_images)
winzero_apply_compile_options(winzero_images COLD)
target_include_directories(winzero_images PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/modules/images/include")
target_link_libraries(winzero_images PUBLIC winzero::core windowscodecs ole32)
if(MSVC)
    target_link_options(winzero_images INTERFACE /DELAYLOAD:windowscodecs.dll /DELAYLOAD:ole32.dll)
endif()

# 3. settings — Zero-dep UTF-8 INI store, HKCU registry, Windows autostart, CPU/RAM stats
add_library(winzero_settings STATIC EXCLUDE_FROM_ALL
    modules/settings/src/settings.cpp
)
add_library(winzero::settings ALIAS winzero_settings)
winzero_apply_compile_options(winzero_settings COLD)
target_include_directories(winzero_settings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/modules/settings/include")
target_link_libraries(winzero_settings PUBLIC winzero::core advapi32 psapi)

# 4. updater — WinHTTP GitHub Releases checker + SHA-256 verification + silent installer launch
add_library(winzero_updater STATIC EXCLUDE_FROM_ALL
    modules/updater/src/updater.cpp
)
add_library(winzero::updater ALIAS winzero_updater)
winzero_apply_compile_options(winzero_updater COLD)
target_include_directories(winzero_updater PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/modules/updater/include")
target_link_libraries(winzero_updater PUBLIC winzero::core winhttp bcrypt shell32)
if(MSVC)
    target_link_options(winzero_updater INTERFACE /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll /DELAYLOAD:shell32.dll)
endif()

# 5. net_lan — Zero-dep WinSock2 HTTP/1.1 + RFC6455 WebSocket server, LAN IP, Firewall COM/UAC, QR
add_library(winzero_net_lan STATIC EXCLUDE_FROM_ALL
    modules/net_lan/src/http_server.cpp
    modules/net_lan/src/lan_firewall.cpp
    modules/net_lan/src/qr.cpp
    third_party/qrcodegen/qrcodegen.cpp
)
add_library(winzero::net_lan ALIAS winzero_net_lan)
winzero_apply_compile_options(winzero_net_lan COLD)
set_source_files_properties(third_party/qrcodegen/qrcodegen.cpp PROPERTIES COMPILE_OPTIONS "/wd4244;/wd4267;/wd4146")
target_include_directories(winzero_net_lan
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/modules/net_lan/include"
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
    winzero_add_app(WinZeroMinimal
        NAME "WinZeroMinimal"
        VERSION ${PROJECT_VERSION}
        DESCRIPTION "Minimal WinZero starter template (core only)"
        PUBLISHER "beanbo"
        HOT_SOURCES templates/starter/src/main.cpp
    )

    winzero_add_app(WinZeroShowcase
        NAME "WinZeroShowcase"
        VERSION ${PROJECT_VERSION}
        DESCRIPTION "WinZero full-module showcase (core + tray + images + settings + updater + net_lan)"
        PUBLISHER "beanbo"
        HOT_SOURCES examples/showcase/src/main.cpp
        MODULES tray images settings updater net_lan
    )

    if(WINZERO_BUILD_SETUP)
        winzero_add_setup(WinZeroShowcase-Setup
            APP_TARGET WinZeroShowcase
            NAME "WinZeroShowcase"
            VERSION ${PROJECT_VERSION}
            PUBLISHER "beanbo"
            HOMEPAGE "https://github.com/beanbo/WinZero"
            DESCRIPTION "WinZero Showcase Application"
        )
    endif()
endif()
