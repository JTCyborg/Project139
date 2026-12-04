cmake_minimum_required(VERSION 3.21)

project(Project139 VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Project139 currently targets Windows only.")
endif()

add_executable(Project139 WIN32
    src/main.cpp
)

target_compile_features(Project139 PRIVATE cxx_std_17)
target_compile_definitions(Project139 PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(Project139 PRIVATE /W4 /permissive- /utf-8)
endif()
