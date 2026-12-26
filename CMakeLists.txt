cmake_minimum_required(VERSION 3.20)
project(font_bit_util LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Configure vendored msdf-atlas-gen before adding it
set(MSDF_ATLAS_BUILD_STANDALONE OFF CACHE BOOL "" FORCE)
set(MSDF_ATLAS_USE_VCPKG OFF CACHE BOOL "" FORCE)
set(MSDF_ATLAS_USE_SKIA OFF CACHE BOOL "" FORCE)
set(MSDF_ATLAS_NO_ARTERY_FONT ON CACHE BOOL "" FORCE)
set(MSDF_ATLAS_MSDFGEN_EXTERNAL OFF CACHE BOOL "" FORCE)

# Assume msdf-atlas-gen is cloned inside vendored/font_bit_util/vendored/msdf-atlas-gen
add_subdirectory(vendor/msdf-atlas-gen)

# Header-only target so your Engine can #include "FontBinaryFormat.h" cleanly
add_library(font_bit_format INTERFACE)
target_include_directories(font_bit_format INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# CLI asset packer executable
add_executable(font_bit_util
    src/main.cpp
)

target_link_libraries(font_bit_util PRIVATE
    font_bit_format
    msdf-atlas-gen::msdf-atlas-gen
)

