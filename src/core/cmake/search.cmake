# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

target_sources(
    qlogg_core
    PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../MatchSet.cpp"
            "${CMAKE_CURRENT_LIST_DIR}/../Pcre2SearchBackend.cpp"
            "${CMAKE_CURRENT_LIST_DIR}/../SearchCoordinator.cpp"
)
