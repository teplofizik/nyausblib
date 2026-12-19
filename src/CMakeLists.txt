add_library(nyausb_core STATIC
    core/control.c
    core/descriptor.c
    core/device.c
    core/endpoint.c
    core/rom.c
)
add_library(nyausb::core ALIAS nyausb_core)

target_include_directories(nyausb_core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_include_directories(nyausb_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/core
)
target_compile_features(nyausb_core PUBLIC c_std_11)
set_target_properties(nyausb_core PROPERTIES
    C_EXTENSIONS OFF
    OUTPUT_NAME nyausb_core
)

if(NYAUSB_CONFIG_HEADER)
    target_compile_definitions(nyausb_core PUBLIC
        NYAUSB_CONFIG_HEADER="${NYAUSB_CONFIG_HEADER}")
endif()

nyausb_enable_warnings(nyausb_core)

add_subdirectory(functions)
