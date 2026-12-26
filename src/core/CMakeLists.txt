# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

add_library(qlogg_core STATIC
    ChunkCacheCoordinator.cpp
    FileWatchService.cpp
    LineIndexer.cpp
    LineMarks.cpp
    PreadByteSource.cpp
    StagingDir.cpp
    StdinSpooler.cpp
)

target_include_directories(qlogg_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(qlogg_core
    PUBLIC
        cxx_std_20
)

target_compile_definitions(qlogg_core
    PRIVATE
        PCRE2_CODE_UNIT_WIDTH=8
        QLOGG_HAS_VECTORSCAN=$<BOOL:${QLOGG_HAS_VECTORSCAN}>
)

if(NOT DEFINED QLOGG_ROARING_TARGET)
    if(TARGET roaring::roaring)
        set(QLOGG_ROARING_TARGET roaring::roaring)
    else()
        set(QLOGG_ROARING_TARGET PkgConfig::ROARING)
    endif()
endif()

target_link_libraries(qlogg_core
    PUBLIC
        ${QLOGG_ROARING_TARGET}
    PRIVATE
        Threads::Threads
        PkgConfig::PCRE2_8
        PkgConfig::LibArchive
        PkgConfig::UCHARDET
        ZLIB::ZLIB
        qlogg_warnings
        qlogg_sanitizers
)

if(QLOGG_HAS_VECTORSCAN AND TARGET PkgConfig::HS)
    target_link_libraries(qlogg_core
        PRIVATE
            PkgConfig::HS
    )
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/search.cmake" OPTIONAL)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/phase2.cmake" OPTIONAL)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/phase3.cmake" OPTIONAL)

# Enforce strictly Qt-free linkage on qlogg_core.
set(_qlogg_core_all_links)
get_target_property(_qlogg_core_priv_links qlogg_core LINK_LIBRARIES)
if(_qlogg_core_priv_links)
    list(APPEND _qlogg_core_all_links ${_qlogg_core_priv_links})
endif()
get_target_property(_qlogg_core_iface_links qlogg_core INTERFACE_LINK_LIBRARIES)
if(_qlogg_core_iface_links)
    list(APPEND _qlogg_core_all_links ${_qlogg_core_iface_links})
endif()
foreach(qlogg_link IN LISTS _qlogg_core_all_links)
    if(qlogg_link MATCHES "^Qt6::")
        message(FATAL_ERROR
            "Target 'qlogg_core' must remain Qt-free, but links '${qlogg_link}'."
        )
    endif()
endforeach()
