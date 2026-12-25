cmake_minimum_required(VERSION 3.19)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

project(amber LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB sources CONFIGURE_DEPENDS
    "source/*.cpp"
    "source/*.hpp"
    "source/engine/*.cpp"
    "source/engine/*.hpp"
    "source/audio/*.cpp"
    "source/audio/*.hpp"
)

add_executable(amber WIN32 ${sources})

if(APPLE)
    target_link_libraries(amber PRIVATE "-framework AudioToolbox")
elseif(WIN32)
    target_link_libraries(amber PRIVATE winmm)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(ALSA QUIET)
    if(ALSA_FOUND)
        target_compile_definitions(amber PRIVATE AMBER_ALSA)
        target_link_libraries(amber PRIVATE ALSA::ALSA)
    else()
        message(STATUS "ALSA development files unavailable, building Amber without sound")
    endif()
endif()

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

find_package(mango REQUIRED)
find_package(iris 0.1 CONFIG REQUIRED)
target_link_libraries(amber PRIVATE mango::mango iris::iris)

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
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package.cmake"
        DEPENDS amber
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        COMMENT "Packaging Amber (${action})"
        VERBATIM
    )
endforeach()

message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "Build: ${CMAKE_BUILD_TYPE}")
