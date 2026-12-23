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

add_library(nyausb_hid STATIC
    hid/hid.c
)
add_library(nyausb::hid ALIAS nyausb_hid)

target_link_libraries(nyausb_hid PUBLIC nyausb::core)
target_compile_features(nyausb_hid PUBLIC c_std_11)
set_target_properties(nyausb_hid PROPERTIES
    C_EXTENSIONS OFF
    OUTPUT_NAME nyausb_hid
)
nyausb_enable_warnings(nyausb_hid)

add_library(nyausb_msc STATIC
    msc/msc.c
)
add_library(nyausb::msc ALIAS nyausb_msc)

target_link_libraries(nyausb_msc PUBLIC nyausb::core)
target_compile_features(nyausb_msc PUBLIC c_std_11)
set_target_properties(nyausb_msc PROPERTIES
    C_EXTENSIONS OFF
    OUTPUT_NAME nyausb_msc
)
nyausb_enable_warnings(nyausb_msc)

add_library(nyausb_midi STATIC midi/midi.c)
add_library(nyausb::midi ALIAS nyausb_midi)
target_link_libraries(nyausb_midi PUBLIC nyausb::core)
target_compile_features(nyausb_midi PUBLIC c_std_11)
set_target_properties(nyausb_midi PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_midi)
nyausb_enable_warnings(nyausb_midi)

add_library(nyausb_avrisp STATIC avrisp/avrisp.c)
add_library(nyausb::avrisp ALIAS nyausb_avrisp)
target_link_libraries(nyausb_avrisp PUBLIC nyausb::core)
target_compile_features(nyausb_avrisp PUBLIC c_std_11)
set_target_properties(nyausb_avrisp PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_avrisp)
nyausb_enable_warnings(nyausb_avrisp)

add_library(nyausb_usbasp STATIC usbasp/usbasp.c)
add_library(nyausb::usbasp ALIAS nyausb_usbasp)
target_link_libraries(nyausb_usbasp PUBLIC nyausb::core)
target_compile_features(nyausb_usbasp PUBLIC c_std_11)
set_target_properties(nyausb_usbasp PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_usbasp)
nyausb_enable_warnings(nyausb_usbasp)

add_library(nyausb_audio STATIC audio/audio.c)
add_library(nyausb::audio ALIAS nyausb_audio)
target_link_libraries(nyausb_audio PUBLIC nyausb::core)
target_compile_features(nyausb_audio PUBLIC c_std_11)
set_target_properties(nyausb_audio PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_audio)
nyausb_enable_warnings(nyausb_audio)

add_library(nyausb_rndis STATIC rndis/rndis.c)
add_library(nyausb::rndis ALIAS nyausb_rndis)
target_link_libraries(nyausb_rndis PUBLIC nyausb::core)
target_compile_features(nyausb_rndis PUBLIC c_std_11)
set_target_properties(nyausb_rndis PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_rndis)
nyausb_enable_warnings(nyausb_rndis)

add_library(nyausb_ncm STATIC ncm/ncm.c)
add_library(nyausb::ncm ALIAS nyausb_ncm)
target_link_libraries(nyausb_ncm PUBLIC nyausb::core)
target_compile_features(nyausb_ncm PUBLIC c_std_11)
set_target_properties(nyausb_ncm PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_ncm)
nyausb_enable_warnings(nyausb_ncm)

add_library(nyausb_ecm STATIC ecm/ecm.c)
add_library(nyausb::ecm ALIAS nyausb_ecm)
target_link_libraries(nyausb_ecm PUBLIC nyausb::core)
target_compile_features(nyausb_ecm PUBLIC c_std_11)
set_target_properties(nyausb_ecm PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_ecm)
nyausb_enable_warnings(nyausb_ecm)

add_library(nyausb_cmsis_dap STATIC
    cmsis_dap/cmsis_dap.c
)
add_library(nyausb::cmsis_dap ALIAS nyausb_cmsis_dap)
target_link_libraries(nyausb_cmsis_dap PUBLIC nyausb::core)
target_compile_features(nyausb_cmsis_dap PUBLIC c_std_11)
set_target_properties(nyausb_cmsis_dap PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME nyausb_cmsis_dap)
nyausb_enable_warnings(nyausb_cmsis_dap)
