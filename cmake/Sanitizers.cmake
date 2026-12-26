# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

include_guard(GLOBAL)

option(QLOGG_ENABLE_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(QLOGG_ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(QLOGG_ENABLE_ASAN_UBSAN AND QLOGG_ENABLE_TSAN)
    message(FATAL_ERROR
        "QLOGG_ENABLE_ASAN_UBSAN and QLOGG_ENABLE_TSAN are mutually exclusive."
    )
endif()

add_library(qlogg_sanitizers INTERFACE)

if(QLOGG_ENABLE_ASAN_UBSAN)
    target_compile_options(qlogg_sanitizers
        INTERFACE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
                -fsanitize=address,undefined
                -fno-omit-frame-pointer
            >
    )
    target_link_options(qlogg_sanitizers
        INTERFACE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
                -fsanitize=address,undefined
            >
    )
elseif(QLOGG_ENABLE_TSAN)
    target_compile_options(qlogg_sanitizers
        INTERFACE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
                -fsanitize=thread
                -fno-omit-frame-pointer
            >
    )
    target_link_options(qlogg_sanitizers
        INTERFACE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
                -fsanitize=thread
            >
    )
endif()
