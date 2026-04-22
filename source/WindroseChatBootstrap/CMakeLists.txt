cmake_minimum_required(VERSION 3.22)

project(APO_WindroseChatBootstrap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(WindroseChatBootstrap SHARED
    src/bootstrap_main.cpp
    src/bootstrap_version.def
)

set_target_properties(WindroseChatBootstrap PROPERTIES
    OUTPUT_NAME version
)

target_compile_definitions(WindroseChatBootstrap PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(WindroseChatBootstrap PRIVATE /utf-8)
endif()
