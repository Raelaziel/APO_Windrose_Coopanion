cmake_minimum_required(VERSION 3.22)

set(TARGET WindroseChatServerCpp)

add_library(${TARGET} SHARED
    dllmain.cpp
)

target_include_directories(${TARGET} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(${TARGET} PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(${TARGET} PRIVATE
    ws2_32
)

set_target_properties(${TARGET} PROPERTIES
    OUTPUT_NAME "main"
)
