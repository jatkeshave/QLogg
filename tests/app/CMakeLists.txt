# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst_single_instance_ipc
    tst_single_instance_ipc.cpp
)

target_link_libraries(tst_single_instance_ipc
    PRIVATE
        qlogg_app
        qlogg_appplugin
        Qt6::Core
        Qt6::Network
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_single_instance_ipc
    COMMAND tst_single_instance_ipc
)

qt_add_executable(tst_log_viewport_64bit
    tst_log_viewport_64bit.cpp
)

target_link_libraries(tst_log_viewport_64bit
    PRIVATE
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_log_viewport_64bit
    COMMAND tst_log_viewport_64bit
)

set_tests_properties(tst_single_instance_ipc tst_log_viewport_64bit
    PROPERTIES
        RUN_SERIAL TRUE
)
