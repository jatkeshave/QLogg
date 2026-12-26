# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

if(NOT QLOGG_BUILD_BENCHMARKS)
    return()
endif()

qt_add_executable(bench_4gb_log
    bench_4gb_log.cpp
)

target_link_libraries(bench_4gb_log
    PRIVATE
        qlogg_core
        qlogg_app
        Qt6::Quick
        qlogg_warnings
)

if(TARGET qlogg_appplugin)
    target_link_libraries(bench_4gb_log
        PRIVATE
            qlogg_appplugin
    )
endif()
