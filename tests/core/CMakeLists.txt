# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

set(_qlogg_core_test_names
    tst_pread_byte_source
    tst_line_indexer
    tst_search_pcre2_and_croaring
    tst_file_watch_rotation
    tst_stdin_spooler
    tst_encoding_detector
    tst_vectorscan_parity
    tst_archive_and_scratchpad_limits
)

foreach(test_name IN LISTS _qlogg_core_test_names)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${test_name}.cpp")
        qt_add_executable(${test_name}
            "${test_name}.cpp"
            "${CMAKE_SOURCE_DIR}/tests/helpers/SyntheticLogGenerator.cpp"
        )
        target_include_directories(${test_name}
            PRIVATE
                "${CMAKE_SOURCE_DIR}/tests/helpers"
        )
        target_link_libraries(${test_name}
            PRIVATE
                qlogg_core
                Qt6::Core
                Qt6::Test
                qlogg_warnings
                qlogg_sanitizers
        )
        add_test(
            NAME ${test_name}
            COMMAND ${test_name}
        )
        set_tests_properties(${test_name} PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()

if(TARGET tst_archive_and_scratchpad_limits)
    target_link_libraries(tst_archive_and_scratchpad_limits
        PRIVATE
            PkgConfig::LibArchive
            ZLIB::ZLIB
    )
endif()
