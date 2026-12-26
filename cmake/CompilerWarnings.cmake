# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

include_guard(GLOBAL)

add_library(qlogg_warnings INTERFACE)

target_compile_options(qlogg_warnings
    INTERFACE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            $<$<BOOL:${QLOGG_WARNINGS_AS_ERRORS}>:-Werror>
        >
)

# Ensure imported third-party C/C++ library headers are treated as SYSTEM
# includes so external header warnings do not fail -Werror builds (CMake 3.25+).
function(qlogg_mark_target_system target_name)
    if(NOT TARGET "${target_name}")
        return()
    endif()

    get_target_property(_aliased "${target_name}" ALIASED_TARGET)
    if(_aliased)
        set(resolved_target "${_aliased}")
    else()
        set(resolved_target "${target_name}")
    endif()

    get_target_property(_is_imported "${resolved_target}" IMPORTED)
    if(_is_imported)
        set_target_properties("${resolved_target}" PROPERTIES
            IMPORTED_NO_SYSTEM FALSE
        )
    endif()

    get_target_property(_includes "${resolved_target}" INTERFACE_INCLUDE_DIRECTORIES)
    if(_includes)
        set_target_properties("${resolved_target}" PROPERTIES
            INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_includes}"
        )
    endif()
endfunction()
