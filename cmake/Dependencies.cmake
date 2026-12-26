# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

include_guard(GLOBAL)

enable_language(C)
include(CheckCSourceRuns)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(ZLIB 1.2.11 REQUIRED)

pkg_check_modules(PCRE2_8 REQUIRED IMPORTED_TARGET "libpcre2-8>=10.40")
qlogg_mark_target_system(PkgConfig::PCRE2_8)

# Prefer CRoaring's CMake config package when installed; fall back to pkg-config.
find_package(roaring CONFIG QUIET)
if(TARGET roaring::roaring)
    set(QLOGG_ROARING_TARGET roaring::roaring)
    qlogg_mark_target_system(roaring::roaring)
else()
    pkg_check_modules(ROARING REQUIRED IMPORTED_TARGET "roaring>=4.0.0")
    set(QLOGG_ROARING_TARGET PkgConfig::ROARING)
    qlogg_mark_target_system(PkgConfig::ROARING)
endif()

pkg_check_modules(LibArchive REQUIRED IMPORTED_TARGET "libarchive>=3.6.0")
qlogg_mark_target_system(PkgConfig::LibArchive)

pkg_check_modules(UCHARDET REQUIRED IMPORTED_TARGET "uchardet>=0.0.8")
qlogg_mark_target_system(PkgConfig::UCHARDET)

# Verify libarchive has native gzip/bzip2/xz/zstd filter support returning
# ARCHIVE_OK (not ARCHIVE_WARN, which indicates external-command fallback).
if(CMAKE_CROSSCOMPILING)
    message(STATUS
        "Cross-compiling: skipping runtime libarchive filter probe."
    )
else()
    set(_saved_req_includes "${CMAKE_REQUIRED_INCLUDES}")
    set(_saved_req_libraries "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES ${LibArchive_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${LibArchive_LINK_LIBRARIES})
    check_c_source_runs(
        "
        #include <archive.h>
        int main(void) {
            struct archive *a = archive_read_new();
            if (!a) return 1;
            int ok = 1;
            ok = ok && (archive_read_support_filter_gzip(a) == ARCHIVE_OK);
            ok = ok && (archive_read_support_filter_bzip2(a) == ARCHIVE_OK);
            ok = ok && (archive_read_support_filter_xz(a) == ARCHIVE_OK);
            ok = ok && (archive_read_support_filter_zstd(a) == ARCHIVE_OK);
            archive_read_free(a);
            return ok ? 0 : 2;
        }
        "
        QLOGG_LIBARCHIVE_FILTERS_OK
    )
    set(CMAKE_REQUIRED_INCLUDES "${_saved_req_includes}")
    set(CMAKE_REQUIRED_LIBRARIES "${_saved_req_libraries}")

    if(NOT QLOGG_LIBARCHIVE_FILTERS_OK)
        message(FATAL_ERROR
            "libarchive must return ARCHIVE_OK for gzip, bzip2, xz, and zstd filters."
        )
    endif()
endif()

# Initialize unconditionally so downstream targets always see a defined boolean.
set(QLOGG_HAS_VECTORSCAN OFF)
if(QLOGG_ENABLE_VECTORSCAN)
    pkg_check_modules(HS QUIET IMPORTED_TARGET "libhs>=5.4.11")
    if(HS_FOUND)
        qlogg_mark_target_system(PkgConfig::HS)
        set(QLOGG_HAS_VECTORSCAN ON)
        message(STATUS "Vectorscan found: ${HS_VERSION} (QLOGG_HAS_VECTORSCAN=ON)")
    else()
        message(STATUS
            "Vectorscan (libhs>=5.4.11) not found; falling back to libpcre2-8 only."
        )
    endif()
else()
    message(STATUS "Vectorscan disabled by QLOGG_ENABLE_VECTORSCAN=OFF.")
endif()
