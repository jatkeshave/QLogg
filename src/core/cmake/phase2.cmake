# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

target_sources(
    qlogg_core
    PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../EncodingDetector.cpp"
)

target_compile_definitions(
    qlogg_core
    INTERFACE "QLOGG_HAS_VECTORSCAN=$<BOOL:${QLOGG_HAS_VECTORSCAN}>"
)

if(QLOGG_HAS_VECTORSCAN)
    target_sources(
        qlogg_core
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../VectorscanSearchBackend.cpp"
    )
endif()
