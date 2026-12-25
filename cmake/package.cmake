# Invoked from the build directory by the pack and Windows zip targets.
if(NOT EXISTS "${AMBER_EXE}" OR NOT IS_DIRECTORY "${AMBER_SOURCE}/data"
   OR NOT ACTION MATCHES "^(pack|zip)$")
    message(FATAL_ERROR "Invalid Amber packaging inputs")
endif()
find_program(MANGO_COMPRESS NAMES mango-compress REQUIRED)
get_filename_component(bin "${AMBER_EXE}" DIRECTORY)
set(work "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/amber-${ACTION}")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")

# Filter desktop metadata and start fresh so renamed/deleted assets disappear.
file(COPY "${AMBER_SOURCE}/data" DESTINATION "${work}"
    PATTERN ".DS_Store" EXCLUDE PATTERN "._*" EXCLUDE
    PATTERN "Thumbs.db" EXCLUDE PATTERN "desktop.ini" EXCLUDE)
execute_process(
    COMMAND "${MANGO_COMPRESS}" --method zstd --level 10 --store
            --output "${work}/amber.hbs" "${work}/data"
    COMMAND_ERROR_IS_FATAL ANY
)
if(NOT EXISTS "${work}/amber.hbs")
    message(FATAL_ERROR "mango-compress did not produce amber.hbs")
endif()

if(ACTION STREQUAL "pack")
    file(RENAME "${work}/amber.hbs" "${bin}/amber.hbs")
    message(STATUS "Wrote ${bin}/amber.hbs")
else()
    file(GLOB dlls "${bin}/*.dll")
    if(NOT dlls)
        message(FATAL_ERROR "No runtime DLLs found beside ${AMBER_EXE}")
    endif()
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/zip")
    file(REMOVE_RECURSE "${stage}")
    file(MAKE_DIRECTORY "${stage}")
    file(COPY "${AMBER_EXE}" ${dlls} "${AMBER_SOURCE}/license" DESTINATION "${stage}")
    file(RENAME "${work}/amber.hbs" "${stage}/amber.hbs")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar cf "${work}/amber.zip" --format=zip .
        WORKING_DIRECTORY "${stage}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    file(RENAME "${work}/amber.zip" "${CMAKE_CURRENT_BINARY_DIR}/amber.zip")
    message(STATUS "Wrote ${CMAKE_CURRENT_BINARY_DIR}/amber.zip")
endif()
file(REMOVE_RECURSE "${work}")
