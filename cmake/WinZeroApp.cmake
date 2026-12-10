# WinZero CMake helpers — enforces FastMD startup-engineering laws automatically:
#   - Static CRT (/MT): zero VC++ Redistributable DLLs to ship or load
#   - Hot (/O2) vs Cold (/O1) split: shrinks .exe image (~1.2-1.9 ms Defender tax per MB)
#   - /LTCG /OPT:REF /OPT:ICF + /GS /guard:cf
#   - /DELAYLOAD for every Windows DLL not needed before frame 0
#   - Embedded PerMonitorV2 + longPathAware manifest and generated version header
#   - Optional lazy DLL helper and zero-admin per-user self-extracting C++ setup builder

include_guard(GLOBAL)

set(WINZERO_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "WinZero root directory")

# Strip CMake's default Release /O2 so each target/group explicitly selects /O2 (hot) or /O1 (cold).
macro(winzero_init_toolchain)
    if(MSVC)
        string(REPLACE "/O2" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
        string(REPLACE "/O2" "" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endmacro()

function(winzero_apply_compile_options target mode)
    # mode = HOT (/O2) or COLD (/O1)
    if(mode STREQUAL "COLD")
        set(_opt "/O1")
    else()
        set(_opt "/O2")
    endif()

    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /utf-8 /W3 /permissive- /Zc:__cplusplus /EHsc /GS /guard:cf
            $<$<CONFIG:Release>:${_opt} /Oi /GL /Gy /DNDEBUG>
        )
    endif()
endfunction()

function(winzero_add_app target)
    set(options NO_COMCTL6)
    set(oneValueArgs NAME VERSION DESCRIPTION PUBLISHER ICON)
    set(multiValueArgs HOT_SOURCES COLD_SOURCES MODULES)
    cmake_parse_arguments(WZ "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT WZ_NAME)
        set(WZ_NAME "${target}")
    endif()
    if(NOT WZ_VERSION)
        if(PROJECT_VERSION)
            set(WZ_VERSION "${PROJECT_VERSION}")
        else()
            set(WZ_VERSION "0.1.0")
        endif()
    endif()
    if(NOT WZ_DESCRIPTION)
        set(WZ_DESCRIPTION "${WZ_NAME} — Instant Native Windows App (WinZero)")
    endif()
    if(NOT WZ_PUBLISHER)
        set(WZ_PUBLISHER "${WZ_NAME}")
    endif()

    # Parse MAJOR.MINOR.PATCH
    string(REPLACE "." ";" _ver_list "${WZ_VERSION}")
    list(LENGTH _ver_list _ver_len)
    set(WZ_APP_VER_MAJOR 0)
    set(WZ_APP_VER_MINOR 1)
    set(WZ_APP_VER_PATCH 0)
    if(_ver_len GREATER 0)
        list(GET _ver_list 0 WZ_APP_VER_MAJOR)
    endif()
    if(_ver_len GREATER 1)
        list(GET _ver_list 1 WZ_APP_VER_MINOR)
    endif()
    if(_ver_len GREATER 2)
        list(GET _ver_list 2 WZ_APP_VER_PATCH)
    endif()

    set(WZ_APP_NAME "${WZ_NAME}")
    set(WZ_APP_DESCRIPTION "${WZ_DESCRIPTION}")
    set(WZ_APP_PUBLISHER "${WZ_PUBLISHER}")
    set(WZ_APP_VERSION_STR "${WZ_APP_VER_MAJOR}.${WZ_APP_VER_MINOR}.${WZ_APP_VER_PATCH}")

    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/${target}")
    file(MAKE_DIRECTORY "${_gen_dir}")

    # 1. Version header
    set(_ver_h "${_gen_dir}/winzero_app_version.h")
    configure_file("${WINZERO_ROOT_DIR}/cmake/version.h.in" "${_ver_h}" @ONLY)

    # 2. Manifest (PerMonitorV2 + longPathAware + optional ComCtl6)
    set(WZ_MANIFEST_NAME "${WZ_NAME}")
    set(WZ_MANIFEST_VERSION "${WZ_APP_VERSION_STR}.0")
    set(WZ_MANIFEST_DESC "${WZ_DESCRIPTION}")
    if(WZ_NO_COMCTL6)
        set(WZ_MANIFEST_COMCTL6 "")
    else()
        set(WZ_MANIFEST_COMCTL6
            "  <dependency>\n    <dependentAssembly>\n      <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>\n    </dependentAssembly>\n  </dependency>")
    endif()
    set(_manifest "${_gen_dir}/${target}.manifest")
    configure_file("${WINZERO_ROOT_DIR}/cmake/app.manifest.in" "${_manifest}" @ONLY)

    # 3. Resource script (version info + optional icon ID=1)
    if(WZ_ICON)
        file(TO_CMAKE_PATH "${WZ_ICON}" _icon_cmake)
        set(WZ_RC_ICON_LINE "1 ICON \"${_icon_cmake}\"")
    else()
        set(WZ_RC_ICON_LINE "// No custom icon provided")
    endif()
    set(_rc "${_gen_dir}/${target}.rc")
    configure_file("${WINZERO_ROOT_DIR}/cmake/app.rc.in" "${_rc}" @ONLY)
    set(_rc_deps "${_ver_h}")
    if(WZ_ICON)
        list(APPEND _rc_deps "${WZ_ICON}")
    endif()
    set_source_files_properties("${_rc}" PROPERTIES OBJECT_DEPENDS "${_rc_deps}")

    # 4. Main WIN32 executable (hot sources at /O2)
    add_executable(${target} WIN32 ${WZ_HOT_SOURCES} "${_rc}")
    winzero_apply_compile_options(${target} HOT)
    target_include_directories(${target} PRIVATE "${_gen_dir}")

    # 5. Cold sources object library (/O1 for minimal EXE size)
    if(WZ_COLD_SOURCES)
        set(_cold_tgt "${target}_cold")
        add_library(${_cold_tgt} OBJECT ${WZ_COLD_SOURCES})
        winzero_apply_compile_options(${_cold_tgt} COLD)
        target_include_directories(${_cold_tgt} PRIVATE "${_gen_dir}")
        target_link_libraries(${_cold_tgt} PRIVATE winzero::core)
        foreach(_m IN LISTS WZ_MODULES)
            if(TARGET "winzero::${_m}")
                target_link_libraries(${_cold_tgt} PRIVATE "winzero::${_m}")
            endif()
        endforeach()
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:${_cold_tgt}>)
    endif()

    # 6. Link WinZero core + selected optional modules
    target_link_libraries(${target} PRIVATE winzero::core)
    foreach(_m IN LISTS WZ_MODULES)
        if(TARGET "winzero::${_m}")
            target_link_libraries(${target} PRIVATE "winzero::${_m}")
        else()
            message(FATAL_ERROR "winzero_add_app(${target}): unknown WinZero module '${_m}'")
        endif()
    endforeach()

    # 7. Linker flags: embedded manifest, LTCG, dead-code elimination, CFG, quiet unused delay-load
    if(MSVC)
        target_link_options(${target} PRIVATE
            "/MANIFEST:EMBED"
            "/MANIFESTINPUT:${_manifest}"
            "/INCREMENTAL:NO"
            "/IGNORE:4199"
            "/guard:cf"
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        )
    endif()
endfunction()

# Offload heavy optional subsystems (SVG, CV, parsers, ML, Rust crates) to a lazy-loaded DLL
# so CreateProcessW Defender scanning never taxes the main .exe launch.
function(winzero_add_lazy_dll target)
    set(oneValueArgs OUTPUT_NAME OPT)
    set(multiValueArgs SOURCES LINK_LIBS)
    cmake_parse_arguments(WZD "" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    add_library(${target} SHARED ${WZD_SOURCES})
    if(WZD_OUTPUT_NAME)
        set_target_properties(${target} PROPERTIES OUTPUT_NAME "${WZD_OUTPUT_NAME}")
    endif()
    if(WZD_OPT STREQUAL "COLD" OR WZD_OPT STREQUAL "O1")
        winzero_apply_compile_options(${target} COLD)
    else()
        winzero_apply_compile_options(${target} HOT)
    endif()
    if(WZD_LINK_LIBS)
        target_link_libraries(${target} PRIVATE ${WZD_LINK_LIBS})
    endif()
    if(MSVC)
        target_link_options(${target} PRIVATE
            /INCREMENTAL:NO /guard:cf
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        )
    endif()
endfunction()

# Build a zero-admin per-user self-extracting C++ Setup.exe (FastMD pattern).
# Installs to %LOCALAPPDATA%\Programs\<Name>, adds Start Menu shortcut + HKCU Uninstall entry.
function(winzero_add_setup setup_target)
    set(oneValueArgs APP_TARGET NAME VERSION PUBLISHER HOMEPAGE DESCRIPTION ICON)
    set(multiValueArgs EXTRA_FILES)
    cmake_parse_arguments(WZS "" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT WZS_APP_TARGET)
        message(FATAL_ERROR "winzero_add_setup(${setup_target}): APP_TARGET is required")
    endif()
    if(NOT WZS_NAME)
        set(WZS_NAME "${WZS_APP_TARGET}")
    endif()
    if(NOT WZS_VERSION)
        if(PROJECT_VERSION)
            set(WZS_VERSION "${PROJECT_VERSION}")
        else()
            set(WZS_VERSION "0.1.0")
        endif()
    endif()
    if(NOT WZS_PUBLISHER)
        set(WZS_PUBLISHER "${WZS_NAME}")
    endif()
    if(NOT WZS_HOMEPAGE)
        set(WZS_HOMEPAGE "")
    endif()
    if(NOT WZS_DESCRIPTION)
        set(WZS_DESCRIPTION "${WZS_NAME}")
    endif()

    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/${setup_target}")
    file(MAKE_DIRECTORY "${_gen_dir}")

    set(_app_exe "$<TARGET_FILE:${WZS_APP_TARGET}>")
    set(_app_exe_name "$<TARGET_FILE_NAME:${WZS_APP_TARGET}>")

    # Build payload header & resource script at build time (supports generator expressions cleanly)
    set(_payload_h "${_gen_dir}/wz_setup_payload.h")
    set(_payload_rc "${_gen_dir}/wz_setup_payload.rc")

    # Resolve primary exe path using RUNTIME_OUTPUT_DIRECTORY or CMAKE_CURRENT_BINARY_DIR
    get_target_property(_out_dir ${WZS_APP_TARGET} RUNTIME_OUTPUT_DIRECTORY)
    if(NOT _out_dir)
        set(_out_dir "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    set(_exe_file "${_out_dir}/${WZS_APP_TARGET}.exe")

    set(_h_lines "#pragma once\n\n")
    string(APPEND _h_lines "#define WZ_SETUP_APP_NAME        L\"${WZS_NAME}\"\n")
    string(APPEND _h_lines "#define WZ_SETUP_EXE_NAME        L\"${WZS_APP_TARGET}.exe\"\n")
    string(APPEND _h_lines "#define WZ_SETUP_VERSION_W       L\"${WZS_VERSION}\"\n")
    string(APPEND _h_lines "#define WZ_SETUP_PUBLISHER_W     L\"${WZS_PUBLISHER}\"\n")
    string(APPEND _h_lines "#define WZ_SETUP_HOMEPAGE_W      L\"${WZS_HOMEPAGE}\"\n")
    string(APPEND _h_lines "#define WZ_SETUP_DESCRIPTION_W   L\"${WZS_DESCRIPTION}\"\n\n")
    string(APPEND _h_lines "struct WzPayloadItem { int id; const wchar_t* name; };\n")
    string(APPEND _h_lines "inline constexpr WzPayloadItem kWzPayload[] = {\n")

    set(_rc_lines "#include <winver.h>\n")
    if(WZS_ICON)
        file(TO_CMAKE_PATH "${WZS_ICON}" _icon_cmake)
        string(APPEND _rc_lines "1 ICON \"${_icon_cmake}\"\n")
    endif()

    set(_all_files "${_exe_file}" ${WZS_EXTRA_FILES})
    set(_rid 101)
    set(_deps "${_exe_file}")
    foreach(_f IN LISTS _all_files)
        get_filename_component(_fname "${_f}" NAME)
        file(TO_CMAKE_PATH "${_f}" _f_cmake)
        string(APPEND _h_lines "    { ${_rid}, L\"${_fname}\" },\n")
        string(APPEND _rc_lines "${_rid} RCDATA \"${_f_cmake}\"\n")
        list(APPEND _deps "${_f}")
        math(EXPR _rid "${_rid} + 1")
    endforeach()
    string(APPEND _h_lines "};\n")

    file(WRITE "${_payload_h}" "${_h_lines}")
    file(WRITE "${_payload_rc}" "${_rc_lines}")

    set(WZ_MANIFEST_NAME "${WZS_NAME}-Setup")
    set(WZ_MANIFEST_VERSION "${WZS_VERSION}.0")
    set(WZ_MANIFEST_DESC "${WZS_NAME} Setup")
    set(WZ_MANIFEST_COMCTL6
        "  <dependency>\n    <dependentAssembly>\n      <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>\n    </dependentAssembly>\n  </dependency>")
    set(_manifest "${_gen_dir}/${setup_target}.manifest")
    configure_file("${WINZERO_ROOT_DIR}/cmake/app.manifest.in" "${_manifest}" @ONLY)

    set_source_files_properties("${_payload_rc}" PROPERTIES OBJECT_DEPENDS "${_deps}")

    add_executable(${setup_target} WIN32
        "${WINZERO_ROOT_DIR}/modules/installer/self_extract/setup.cpp"
        "${_payload_rc}"
    )
    add_dependencies(${setup_target} ${WZS_APP_TARGET})
    winzero_apply_compile_options(${setup_target} COLD)
    target_include_directories(${setup_target} PRIVATE "${_gen_dir}")
    target_link_libraries(${setup_target} PRIVATE user32 shell32 ole32 comctl32 shlwapi advapi32)
    if(MSVC)
        target_link_options(${setup_target} PRIVATE
            "/MANIFEST:EMBED"
            "/MANIFESTINPUT:${_manifest}"
            "/INCREMENTAL:NO"
            "/guard:cf"
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        )
    endif()
endfunction()
