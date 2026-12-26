# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.25)

project(QLogg
    VERSION 0.1.0
    DESCRIPTION "Read-only Linux Material 3 large log viewer"
    LANGUAGES CXX
)

if(APPLE)
    message(FATAL_ERROR
        "macOS is not supported at this moment (Linux only in v0.1.x). "
        "See ROADMAP.md and README.md#roadmap for planned macOS support."
    )
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(QLOGG_ENABLE_VECTORSCAN "Enable optional Vectorscan SIMD search backend" ON)
option(QLOGG_FLATPAK_BUILD "Configure desktop integration and install rules for Flatpak" OFF)
option(QLOGG_BUILD_TESTS "Build QLogg automated tests" ON)
option(QLOGG_BUILD_BENCHMARKS "Build QLogg benchmark executables" ON)
option(QLOGG_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# Collect required Qt 6.8 components based on which project phases exist.
set(_qlogg_qt_components Core)
if(EXISTS "${CMAKE_SOURCE_DIR}/src/app/CMakeLists.txt")
    list(APPEND _qlogg_qt_components
        Gui
        Qml
        Quick
        QuickControls2
        QuickDialogs2
        QmlIntegration
        Svg
        Network
    )
endif()
if(QLOGG_BUILD_TESTS)
    list(APPEND _qlogg_qt_components Test)
    if(EXISTS "${CMAKE_SOURCE_DIR}/tests/qml")
        list(APPEND _qlogg_qt_components QuickTest)
    endif()
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS ${_qlogg_qt_components})
qt_standard_project_setup(REQUIRES 6.8)

enable_testing()

include("${CMAKE_SOURCE_DIR}/cmake/CompilerWarnings.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/Sanitizers.cmake")

if(EXISTS "${CMAKE_SOURCE_DIR}/src/core/CMakeLists.txt")
    include("${CMAKE_SOURCE_DIR}/cmake/Dependencies.cmake")
endif()

# Embed absolute DT_RUNPATH entries in build-tree binaries so direct execution
# and `ldd` work in the build tree without LD_LIBRARY_PATH. Install-tree RPATH
# remains $ORIGIN-relative via qt_standard_project_setup().
if(UNIX AND NOT APPLE)
    set(CMAKE_SKIP_BUILD_RPATH FALSE)
    set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
    set(CMAKE_BUILD_RPATH_USE_ORIGIN FALSE)
    add_link_options("LINKER:--enable-new-dtags")

    set(_qlogg_build_rpaths "$<TARGET_FILE_DIR:Qt6::Core>")
    foreach(qlogg_dep_dir IN LISTS
        PCRE2_8_LIBRARY_DIRS
        ROARING_LIBRARY_DIRS
        LibArchive_LIBRARY_DIRS
        UCHARDET_LIBRARY_DIRS
        HS_LIBRARY_DIRS
    )
        if(qlogg_dep_dir)
            get_filename_component(_qlogg_dep_abs "${qlogg_dep_dir}" ABSOLUTE)
            if(NOT _qlogg_dep_abs IN_LIST CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES)
                list(APPEND _qlogg_build_rpaths "${_qlogg_dep_abs}")
            endif()
        endif()
    endforeach()

    if(TARGET roaring::roaring)
        get_target_property(_qlogg_roaring_type roaring::roaring TYPE)
        if(_qlogg_roaring_type STREQUAL "SHARED_LIBRARY")
            list(APPEND _qlogg_build_rpaths "$<TARGET_FILE_DIR:roaring::roaring>")
        endif()
    endif()

    list(APPEND CMAKE_BUILD_RPATH ${_qlogg_build_rpaths})
    list(REMOVE_DUPLICATES CMAKE_BUILD_RPATH)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/src/core/CMakeLists.txt")
    add_subdirectory(src/core)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/src/app/CMakeLists.txt")
    add_subdirectory(src/app)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/src/ui/QLogg/Ui/CMakeLists.txt")
    add_subdirectory(src/ui/QLogg/Ui)
endif()

qt_add_executable(qlogg
    src/main.cpp
)

target_link_libraries(qlogg
    PRIVATE
        Qt6::Core
        qlogg_warnings
        qlogg_sanitizers
)

if(TARGET qlogg_ui AND TARGET qlogg_app)
    target_link_libraries(qlogg
        PRIVATE
            qlogg_ui
            qlogg_uiplugin
            qlogg_app
            qlogg_appplugin
    )
endif()

# Embed legal notices under :/legal/ when present in the repository root.
set(_qlogg_legal_files)
foreach(legal_file IN ITEMS THIRD_PARTY_NOTICES.md LICENSE NOTICE)
    if(EXISTS "${CMAKE_SOURCE_DIR}/${legal_file}")
        list(APPEND _qlogg_legal_files "${legal_file}")
    endif()
endforeach()
if(_qlogg_legal_files)
    qt_add_resources(qlogg "legal_notices"
        PREFIX "/legal"
        FILES ${_qlogg_legal_files}
    )
endif()

if(QLOGG_BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(QLOGG_BUILD_BENCHMARKS AND EXISTS "${CMAKE_SOURCE_DIR}/benchmarks/CMakeLists.txt")
    add_subdirectory(benchmarks)
endif()

# Enforce GPLv3-only Qt module denylist across QLogg executable and library targets.
set(_qlogg_gpl_qt_denylist
    Qt6::Charts
    Qt6::DataVisualization
    Qt6::Quick3D
    Qt6::VirtualKeyboard
    Qt6::NetworkAuth
    Qt6::WaylandCompositor
)
foreach(target_name IN ITEMS qlogg qlogg_app qlogg_ui)
    if(NOT TARGET "${target_name}")
        continue()
    endif()
    set(_all_links)
    get_target_property(_priv_links "${target_name}" LINK_LIBRARIES)
    if(_priv_links)
        list(APPEND _all_links ${_priv_links})
    endif()
    get_target_property(_iface_links "${target_name}" INTERFACE_LINK_LIBRARIES)
    if(_iface_links)
        list(APPEND _all_links ${_iface_links})
    endif()
    foreach(denied_module IN LISTS _qlogg_gpl_qt_denylist)
        if(denied_module IN_LIST _all_links)
            message(FATAL_ERROR
                "Target '${target_name}' links forbidden GPLv3-only Qt module '${denied_module}'."
            )
        endif()
    endforeach()
endforeach()

include(GNUInstallDirs)

install(TARGETS qlogg
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

# Configure and install Freedesktop integration files when Phase 4 assets exist.
set(_desktop_in "${CMAKE_SOURCE_DIR}/packaging/linux/io.github.jatkeshave.QLogg.desktop.in")
if(EXISTS "${_desktop_in}")
    # Both host/AppImage and Flatpak source desktop files must use standard
    # "qlogg %F": Flatpak's exporter rejects literal "@@" arguments in source
    # files/share/applications/*.desktop and wraps %F into
    # "--file-forwarding ... @@ %F @@" automatically at install/export time.
    if(QLOGG_FLATPAK_BUILD)
        message(STATUS "Configuring Flatpak desktop integration (Exec=qlogg %F)")
    endif()
    set(QLOGG_DESKTOP_EXEC "qlogg %F")
    set(_desktop_out "${CMAKE_CURRENT_BINARY_DIR}/io.github.jatkeshave.QLogg.desktop")
    configure_file("${_desktop_in}" "${_desktop_out}" @ONLY)
    install(FILES "${_desktop_out}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
    )
endif()

set(_metainfo "${CMAKE_SOURCE_DIR}/packaging/linux/io.github.jatkeshave.QLogg.metainfo.xml")
if(EXISTS "${_metainfo}")
    install(FILES "${_metainfo}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo"
    )
endif()

set(_icon_svg "${CMAKE_SOURCE_DIR}/packaging/linux/icons/io.github.jatkeshave.QLogg.svg")
if(EXISTS "${_icon_svg}")
    install(FILES "${_icon_svg}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    )
endif()
