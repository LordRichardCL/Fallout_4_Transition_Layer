cmake_minimum_required(VERSION 3.16)

project(aSWMultiplexer LANGUAGES C CXX)

# ------------------------------------------------------------------
# This mirrors aSWMultiplexer.vcxproj (the primary build).
#
# No F4SE source tree or CommonLibF4 is needed: the F4SE plugin interface
# is declared in f4se_abi.hpp. The only dependency is zlib:
#   extern/zlib/*.c|*.h            zlib sources
# ------------------------------------------------------------------

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "aSWMultiplexer must be built for x64.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(EXTERN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/extern)

set(ZLIB_SOURCES
    ${EXTERN_DIR}/zlib/adler32.c
    ${EXTERN_DIR}/zlib/compress.c
    ${EXTERN_DIR}/zlib/crc32.c
    ${EXTERN_DIR}/zlib/deflate.c
    ${EXTERN_DIR}/zlib/inffast.c
    ${EXTERN_DIR}/zlib/inflate.c
    ${EXTERN_DIR}/zlib/inftrees.c
    ${EXTERN_DIR}/zlib/trees.c
    ${EXTERN_DIR}/zlib/uncompr.c
    ${EXTERN_DIR}/zlib/zutil.c
)

add_library(aSWMultiplexer SHARED
    Plugin.cpp
    autoroute.cpp
    compiler.cpp
    config.cpp
    csv.cpp
    csv_loader.cpp
    detour.cpp
    diagnostics.cpp
    iat.cpp
    identity.cpp
    injector.cpp
    loadorder.cpp
    log.cpp
    mapping.cpp
    runtime_hooks.cpp
    recorddefs.cpp
    scanner.cpp
    setup.cpp
    utils.cpp
    visibility.cpp
    ${ZLIB_SOURCES}
)

target_include_directories(aSWMultiplexer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${EXTERN_DIR}/zlib
)

target_compile_definitions(aSWMultiplexer PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    BOOST_ALL_NO_LIB
)

if(MSVC)
    target_compile_options(aSWMultiplexer PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus /utf-8 /EHsc /W3>
    )
endif()

# PCH for C++ sources only (zlib compiles without it).
target_precompile_headers(aSWMultiplexer PRIVATE $<$<COMPILE_LANGUAGE:CXX>:pch.h>)
set_source_files_properties(${ZLIB_SOURCES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

target_link_libraries(aSWMultiplexer PRIVATE shell32 ole32)

set_target_properties(aSWMultiplexer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin/F4SE/Plugins
)
