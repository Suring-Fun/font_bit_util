cmake_minimum_required(VERSION 3.20)
project(wr_font_bit_util LANGUAGES CXX)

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

if(NOT TARGET msdf-atlas-gen::msdf-atlas-gen)
    add_subdirectory(vendor/msdf-atlas-gen)
endif()

if(NOT TARGET CLI11::CLI11)
    add_subdirectory(vendor/CLI11 EXCLUDE_FROM_ALL)
endif()

if(NOT COMMAND wr_register_asset_uid)
    add_subdirectory(vendor/wr_cmake_utils EXCLUDE_FROM_ALL)
endif()


# Header-only target so your Engine can #include "FontBinaryFormat.hpp" cleanly
add_library(wr_font_bit_format INTERFACE)
target_include_directories(wr_font_bit_format INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/format_opened"
)

# CLI asset packer executable
add_executable(wr_font_bit_util
    src/font_packer.cpp
    src/main.cpp
)

target_include_directories(wr_font_bit_util PRIVATE 
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(wr_font_bit_util PRIVATE
    wr_font_bit_format
    msdf-atlas-gen::msdf-atlas-gen
    CLI11::CLI11
)

# ==============================================================================
# Helper function for parent engine CMakeLists.txt
# Usage:
#   wr_add_font_export_target(
#       TARGET ExportFonts
#       SCAN_DIRS "${CMAKE_SOURCE_DIR}/assets/fonts"
#       OUT_TEXTURE_DIR "${CMAKE_BINARY_DIR}/textures"
#       OUT_FONT_DIR "${CMAKE_BINARY_DIR}/fonts"
#       ATLAS_SIZE 512
#   )
# ==============================================================================
function(wr_add_font_export_target)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "TARGET;OUT_TEXTURE_DIR;OUT_FONT_DIR;ATLAS_SIZE" "SCAN_DIRS")

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "[wr_font_bit_util] Unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    if(NOT ARG_ATLAS_SIZE)
        set(ARG_ATLAS_SIZE 512)
    endif()

    set(ALL_EXPORTED_FONT_OUTPUTS "")

    foreach(DIR ${ARG_SCAN_DIRS})
        if(NOT EXISTS "${DIR}")
            continue()
        endif()

        file(GLOB_RECURSE CANDIDATES CONFIGURE_DEPENDS "${DIR}/*")
        foreach(SRC_FILE ${CANDIDATES})
            if(IS_DIRECTORY "${SRC_FILE}")
                continue()
            endif()

            get_filename_component(FNAME "${SRC_FILE}" NAME)
            string(TOLOWER "${FNAME}" FNAME_LOWER)

            # Match <font_uuid>_<texture_uuid>_<custom-name>.ttf
            if(NOT FNAME_LOWER MATCHES "^([0-9]+)_([0-9]+)_(.+)\\.ttf$")
                message(STATUS "[wr_font_bit_util] Ignoring unexportable asset file: ${SRC_FILE}")
                continue()
            endif()

            set(FONT_UID "${CMAKE_MATCH_1}")
            set(TEX_UID  "${CMAKE_MATCH_2}")

            # Register BOTH UUIDs globally
            wr_register_asset_uid("${FONT_UID}" "${SRC_FILE}")
            wr_register_asset_uid("${TEX_UID}"  "${SRC_FILE}")

            set(OUT_FNTB "${ARG_OUT_FONT_DIR}/${FONT_UID}.fntb")
            set(OUT_PNG  "${ARG_OUT_TEXTURE_DIR}/${TEX_UID}.png")
            list(APPEND ALL_EXPORTED_FONT_OUTPUTS "${OUT_FNTB}" "${OUT_PNG}")

            add_custom_command(
                OUTPUT "${OUT_FNTB}" "${OUT_PNG}"
                COMMAND $<TARGET_FILE:wr_font_bit_util>
                        --input "${SRC_FILE}"
                        --out-texture-dir "${ARG_OUT_TEXTURE_DIR}"
                        --out-font-dir "${ARG_OUT_FONT_DIR}"
                        --atlas-size "${ARG_ATLAS_SIZE}"
                DEPENDS "${SRC_FILE}" wr_font_bit_util
                COMMENT "Packing MSDF font ${FNAME} -> ${FONT_UID}.fntb + ${TEX_UID}.png"
                VERBATIM
            )
        endforeach()
    endforeach()

    add_custom_target(${ARG_TARGET} ALL DEPENDS ${ALL_EXPORTED_FONT_OUTPUTS})
endfunction()