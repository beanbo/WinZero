include(CMakePackageConfigHelpers)
if(WINZERO_BOOST_ROOT)
    install(FILES "${WINZERO_BOOST_ROOT}/LICENSE_1_0.txt" DESTINATION share/WinZero/licenses/boost)
endif()
if(WINZERO_LLVM_LTO)
    install(CODE [[
        if(CMAKE_INSTALL_CONFIG_NAME STREQUAL "Release")
            message(FATAL_ERROR "Build a separate SDK without LLVM LTO (-DWINZERO_LLVM_LTO=OFF).")
        endif()
    ]])
endif()
set(_package lib/cmake/WinZero)
file(STRINGS "${PROJECT_SOURCE_DIR}/cmake/modules.txt" _modules)
set(_exports "")
foreach(component IN ITEMS base core all ${_modules})
    set_target_properties(winzero_${component} PROPERTIES EXPORT_NAME "${component}" DEBUG_POSTFIX "_d")
    list(APPEND _exports winzero_${component})
endforeach()
install(TARGETS ${_exports} EXPORT WinZeroTargets ARCHIVE DESTINATION lib INCLUDES DESTINATION include)
install(EXPORT WinZeroTargets NAMESPACE winzero:: DESTINATION ${_package})
install(DIRECTORY core/include/ DESTINATION include)
install(FILES "${PROJECT_BINARY_DIR}/include/winzero/version.h" DESTINATION include/winzero)
foreach(module IN LISTS _modules)
    install(DIRECTORY "modules/${module}/include/" DESTINATION include)
endforeach()
configure_package_config_file(cmake/WinZeroConfig.cmake.in "${PROJECT_BINARY_DIR}/WinZeroConfig.cmake"
    INSTALL_DESTINATION ${_package})
write_basic_package_version_file("${PROJECT_BINARY_DIR}/WinZeroConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY SameMajorVersion)
if(WINZERO_SEMVER MATCHES "-")
    file(APPEND "${PROJECT_BINARY_DIR}/WinZeroConfigVersion.cmake"
        "\n# A development build cannot satisfy a stable-version request.\n"
        "if(PACKAGE_FIND_VERSION)\n  set(PACKAGE_VERSION_UNSUITABLE TRUE)\nendif()\n")
endif()
install(FILES "${PROJECT_BINARY_DIR}/WinZeroConfig.cmake" "${PROJECT_BINARY_DIR}/WinZeroConfigVersion.cmake"
    DESTINATION ${_package})
install(DIRECTORY cmake templates tools DESTINATION share/WinZero
    PATTERN "__pycache__" EXCLUDE PATTERN "*.pyc" EXCLUDE)
install(FILES scripts/new-app.ps1 scripts/remove-installed.ps1 scripts/migrate-v01.ps1 DESTINATION share/WinZero/scripts)
install(FILES VERSION DESTINATION share/WinZero)
install(DIRECTORY modules/installer DESTINATION share/WinZero/modules)
install(FILES LICENSE .gitignore README.md README.ru.md CHANGELOG.md SECURITY.md CONTRIBUTING.md
    AGENT_GUIDE.md DESTINATION share/WinZero)
install(FILES docs/log-viewer.md docs/api.md docs/architecture.md docs/migration.md docs/limits.md docs/recipes.md
    docs/skill-update.md docs/release.md docs/minimal-startup-2026-12-13.ru.md docs/acceptance-1.0.0-rc.3.ru.md DESTINATION share/WinZero/docs)
install(FILES bench/baseline-v1.0.json bench/README.md bench/bench.py bench/logrun.py bench/logdata.py bench/pe.py bench/realtime.py bench/present.py DESTINATION share/WinZero/bench)
install(FILES tests/compat.cmake tests/plugin.cpp tests/desktop.cpp tests/ime_scenario.cpp
    tests/screen_reader.py tests/keyboard.cpp tests/controls_uia.cpp tests/tray_recovery.cpp
    DESTINATION share/WinZero/tests)
install(DIRECTORY examples/showcase examples/dialogs examples/log_viewer examples/motion_studio DESTINATION share/WinZero/examples)
install(FILES third_party/qrcodegen/qrcodegen.hpp DESTINATION share/WinZero/licenses/qrcodegen)
