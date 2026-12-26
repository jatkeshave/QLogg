# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

target_sources(
    qlogg_core
    PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/../ArchiveExtractor.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../HighlighterEngine.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../ScratchpadDecoders.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Sha256.cpp"
)
