cmake_minimum_required(VERSION 3.16)
project(CSVBuilderGUI LANGUAGES C CXX)

# aSWMultiplexer CSV Builder (GUI). Shares the core sources with the DLL.
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../../Plugin/aSWMultiplexer)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB ZLIB_SOURCES ${CORE}/extern/zlib/*.c)

add_executable(csvbuilder_gui WIN32
    main.cpp builder.cpp mo2.cpp gui_globals.cpp app.rc
    ${CORE}/autoroute.cpp
    ${CORE}/compiler.cpp
    ${CORE}/config.cpp
    ${CORE}/csv.cpp
    ${CORE}/csv_loader.cpp
    ${CORE}/diagnostics.cpp
    ${CORE}/identity.cpp
    ${CORE}/loadorder.cpp
    ${CORE}/log.cpp
    ${CORE}/mapping.cpp
    ${CORE}/recorddefs.cpp
    ${CORE}/scanner.cpp
    ${CORE}/setup.cpp
    ${CORE}/utils.cpp
    ${ZLIB_SOURCES}
)
target_include_directories(csvbuilder_gui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CORE} ${CORE}/extern/zlib)
target_compile_definitions(csvbuilder_gui PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_link_libraries(csvbuilder_gui PRIVATE comctl32 shell32 ole32 uuid advapi32)
if(MSVC)
    target_compile_options(csvbuilder_gui PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus /utf-8 /EHsc>)
    set_target_properties(csvbuilder_gui PROPERTIES LINK_FLAGS "/MANIFEST:NO")
endif()
