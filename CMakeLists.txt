cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(NYAUSB_IS_TOP_LEVEL ON)
else()
    set(NYAUSB_IS_TOP_LEVEL OFF)
endif()

project(nyausb VERSION 0.1.0 LANGUAGES C)

option(NYAUSB_BUILD_TESTS "Build host-side tests" ${NYAUSB_IS_TOP_LEVEL})
option(NYAUSB_BUILD_EXAMPLES "Build examples" OFF)

set(NYAUSB_CONFIG_HEADER "" CACHE FILEPATH
    "Optional application-provided nyausb configuration header")

# Common warning settings for library targets (never propagated to consumers).
function(nyausb_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes)
    endif()
endfunction()

add_subdirectory(src)

if(NYAUSB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(NYAUSB_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
