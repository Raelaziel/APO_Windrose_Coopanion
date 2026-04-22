cmake_minimum_required(VERSION 3.22)

project(APO_WindroseVoiceClient LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(WindroseVoiceClient SHARED
    src/dllmain.cpp
)

target_compile_definitions(WindroseVoiceClient PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(WindroseVoiceClient PRIVATE /utf-8)
endif()
