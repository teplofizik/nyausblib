add_library(nyausb_cdc_acm STATIC
    cdc_acm/cdc_acm.c
)
add_library(nyausb::cdc_acm ALIAS nyausb_cdc_acm)

target_link_libraries(nyausb_cdc_acm PUBLIC nyausb::core)
target_compile_features(nyausb_cdc_acm PUBLIC c_std_11)
set_target_properties(nyausb_cdc_acm PROPERTIES
    C_EXTENSIONS OFF
    OUTPUT_NAME nyausb_cdc_acm
)
nyausb_enable_warnings(nyausb_cdc_acm)
