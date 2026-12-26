# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst_phase0_bootstrap
    phase0/tst_phase0_bootstrap.cpp
)

target_link_libraries(tst_phase0_bootstrap
    PRIVATE
        Qt6::Core
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

target_compile_definitions(tst_phase0_bootstrap
    PRIVATE
        QLOGG_EXECUTABLE_PATH="$<TARGET_FILE:qlogg>"
)

add_dependencies(tst_phase0_bootstrap qlogg)

add_test(
    NAME tst_phase0_bootstrap
    COMMAND tst_phase0_bootstrap
)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt")
    add_subdirectory(core)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
    add_subdirectory(app)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/qml/CMakeLists.txt")
    add_subdirectory(qml)
endif()
