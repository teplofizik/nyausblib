add_library(nyausb_conformance_device STATIC
    conformance_device.c
)
add_library(nyausb::conformance_device ALIAS nyausb_conformance_device)

target_include_directories(nyausb_conformance_device PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(nyausb_conformance_device PUBLIC nyausb::core)
target_compile_features(nyausb_conformance_device PUBLIC c_std_11)
set_target_properties(nyausb_conformance_device PROPERTIES
    C_EXTENSIONS OFF
    OUTPUT_NAME nyausb_conformance_device
)
nyausb_enable_warnings(nyausb_conformance_device)
