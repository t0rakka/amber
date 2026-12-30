cmake_minimum_required(VERSION 3.19)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(STANDALONE "Build pinned Mango and Iris from source" OFF)
if(STANDALONE)
    include(cmake/standalone.cmake)
endif()

project(amber LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB sources CONFIGURE_DEPENDS
    "source/*.cpp"
    "source/*.hpp"
    "source/audio/*.cpp"
    "source/audio/*.hpp"
)

add_executable(amber WIN32 ${sources})

target_include_directories(amber PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)

if(MSVC)
    target_compile_options(amber PRIVATE
        /utf-8 /W3
        $<$<CONFIG:Release>:/Ox>
    )
    target_compile_definitions(amber PRIVATE UNICODE _UNICODE)
else()
    target_compile_options(amber PRIVATE
        -Wall
        $<$<CONFIG:Release>:-O3>
    )
    if(NOT WIN32)
        target_compile_options(amber PRIVATE -Wno-switch)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i[3-6]86)$")
        target_compile_options(amber PRIVATE -mavx)
    endif()
endif()

if(STANDALONE)
    add_standalone_libraries(ON)
    set(compressor_arg "-DMANGO_COMPRESS=$<TARGET_FILE:mango-compress>")
else()
    find_package(mango REQUIRED)
    find_package(iris 0.1 CONFIG REQUIRED)
endif()
if(NOT TARGET mango::audio)
    message(FATAL_ERROR "Amber requires Mango built with MANGO_BUILD_AUDIO=ON")
endif()
file(GLOB engine_sources CONFIGURE_DEPENDS "source/engine/*.cpp" "source/engine/*.hpp")
add_library(amber_engine STATIC ${engine_sources})
target_include_directories(amber_engine PUBLIC source)
target_link_libraries(amber_engine PUBLIC mango::mango)
# amber_engine already exposes mango::audio through the Mango aggregate.
target_link_libraries(amber PRIVATE amber_engine iris::iris)

add_executable(tester tests/tester.cpp)
add_executable(amber_archive_tests EXCLUDE_FROM_ALL tests/archives.cpp)
foreach(target IN ITEMS tester amber_archive_tests)
    target_link_libraries(${target} PRIVATE amber_engine)
endforeach()
foreach(target IN ITEMS amber_engine tester amber_archive_tests)
    target_compile_options(${target} PRIVATE $<TARGET_PROPERTY:amber,COMPILE_OPTIONS>)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE)
    endif()
endforeach()
add_custom_target(check-archives COMMAND amber_archive_tests DEPENDS amber_archive_tests)

# Keep the normal edit/build cycle independent of mango-compress.
foreach(action IN ITEMS pack zip)
    if(action STREQUAL "zip" AND NOT WIN32)
        continue()
    endif()
    add_custom_target(${action}
        COMMAND "${CMAKE_COMMAND}"
            "-DAMBER_EXE=$<TARGET_FILE:amber>"
            "-DAMBER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DACTION=${action}"
            ${compressor_arg}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package.cmake"
        DEPENDS amber
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        COMMENT "Packaging Amber (${action})"
        VERBATIM
    )
endforeach()

message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "Build: ${CMAKE_BUILD_TYPE}")
