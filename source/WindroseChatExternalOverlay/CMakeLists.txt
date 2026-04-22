cmake_minimum_required(VERSION 3.22)

project(APO_WindroseChatExternalOverlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(WindroseChatOverlay WIN32
    src/main.cpp
)

target_compile_definitions(WindroseChatOverlay PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(WindroseChatOverlay PRIVATE
    user32
    gdi32
    winhttp
)
