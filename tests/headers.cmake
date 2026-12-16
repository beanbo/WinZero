# Two independent translation units for every public include. Keep them out of the shipped binaries.
set(header_tests "")
file(GLOB public_headers CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/core/include/winzero/*.h"
    "${PROJECT_SOURCE_DIR}/modules/*/include/winzero/*.h")
list(APPEND public_headers "${PROJECT_BINARY_DIR}/include/winzero/version.h")
foreach(path IN LISTS public_headers)
    get_filename_component(name "${path}" NAME)
    set(file "${PROJECT_BINARY_DIR}/headers/${name}")
    file(GENERATE OUTPUT "${file}.cpp" CONTENT "#include <winzero/${name}>\n")
    file(GENERATE OUTPUT "${file}.sdk.cpp" CONTENT "#include <windows.h>\n#include <winzero/${name}>\n")
    list(APPEND header_tests "${file}.cpp" "${file}.sdk.cpp")
endforeach()
foreach(standard IN ITEMS 20 23)
    set(target wz_headers_${standard})
    add_library(${target} OBJECT ${header_tests})
    target_link_libraries(${target} PRIVATE winzero::all)
    set_target_properties(${target} PROPERTIES CXX_STANDARD ${standard}
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endforeach()
